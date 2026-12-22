#include "veyra/ui/CompanionView.h"
#include "veyra/Log.h"

#include <QCoreApplication>
#include <QHoverEvent>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QWheelEvent>
#include <rhi/qrhi.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

namespace veyra::ui {
namespace {
constexpr int kMaxFailures = 3;
constexpr int kPointerIdleMs = 10000;      // reading a description takes longer than the controls' 1.6 s

// Pointer grabs belong to the device. The panel's scene needs its own, or a button
// pressed there takes the grab from the view and the release never comes through it.
const QPointingDevice* panelPointer() {
    static const QPointingDevice device(QStringLiteral("companion panel"), 0x434f4d50, QInputDevice::DeviceType::Mouse,
        QPointingDevice::PointerType::Generic,
        QInputDevice::Capability::Position | QInputDevice::Capability::Scroll | QInputDevice::Capability::Hover, 1, 3);
    return &device;
}

// Tells Qt which real window the offscreen scene is seen in, so its focus and
// global positions work.
class PanelRenderControl final : public QQuickRenderControl {
public:
    explicit PanelRenderControl(QQuickItem* owner) : owner_(owner) {}
    QWindow* renderWindow(QPoint* offset) override {
        if (offset) *offset = owner_->mapToScene({}).toPoint();
        return owner_->window();
    }
private:
    QQuickItem* owner_;
};
} // namespace

engine::GpuOverlayMailbox* CompanionView::mailbox_ = nullptr;
void CompanionView::setMailbox(engine::GpuOverlayMailbox* mailbox) { mailbox_ = mailbox; }

struct CompanionView::Scene {
    // The window must go before its render control, and the content before the window.
    std::unique_ptr<QQuickRenderControl> control;
    std::unique_ptr<QQuickWindow> window;
    std::unique_ptr<QQuickItem> root;
    std::unique_ptr<QRhiTexture> texture;
    std::unique_ptr<QRhiRenderBuffer> depth;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    QImage painting;
    QRhiReadbackResult readback;
    QSize pixels;
    double ratio = 0;
    bool lost = false;

    void clearTarget() {
        if (window) window->setRenderTarget(QQuickRenderTarget());
        target.reset();
        pass.reset();
        depth.reset();
        texture.reset();
        painting = {};
        pixels = {};
    }
    ~Scene() {
        if (control) control->disconnect();
        if (window) window->disconnect();
        clearTarget();
        root.reset();
        if (control && window) control->invalidate();
        window.reset();
        control.reset();
    }

    bool resize(QSize size, QSizeF logical, double dpr) {
        if (pixels == size && ratio == dpr && root->size() == logical) return true;
        clearTarget();
        window->setGeometry(0, 0, std::max(1, int(std::ceil(logical.width()))), std::max(1, int(std::ceil(logical.height()))));
        root->setSize(logical);
        QQuickRenderTarget out;
        if (auto* rhi = control->rhi()) {
            if (rhi->isDeviceLost()) return false;
            texture.reset(rhi->newTexture(QRhiTexture::RGBA8, size, 1,
                QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
            depth.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size));
            if (!texture->create() || !depth->create()) return false;
            target.reset(rhi->newTextureRenderTarget(
                QRhiTextureRenderTargetDescription(QRhiColorAttachment(texture.get()), depth.get())));
            pass.reset(target->newCompatibleRenderPassDescriptor());
            target->setRenderPassDescriptor(pass.get());
            if (!target->create()) return false;
            out = QQuickRenderTarget::fromRhiRenderTarget(target.get());
        } else {
            painting = QImage(size, QImage::Format_RGBA8888_Premultiplied);
            if (painting.isNull()) return false;
            painting.setDevicePixelRatio(dpr);
            painting.fill(Qt::transparent);
            out = QQuickRenderTarget::fromPaintDevice(&painting);
        }
        out.setDevicePixelRatio(dpr);
        window->setRenderTarget(out);
        pixels = size;
        ratio = dpr;
        return true;
    }

    // Tightly packed premultiplied RGBA8 of the whole panel; empty on failure.
    std::vector<uint8_t> draw() {
        const size_t row = size_t(pixels.width()) * 4u;
        std::vector<uint8_t> out(row * size_t(pixels.height()));
        control->polishItems();
        auto* rhi = control->rhi();
        const uint8_t* source = nullptr;
        size_t stride = row;
        bool flip = false;
        if (!rhi) {
            control->sync();
            control->render();
            source = painting.constBits();
            stride = size_t(painting.bytesPerLine());
        } else {
            if (rhi->isDeviceLost()) return {};
            control->beginFrame();
            if (!rhi->isRecordingFrame() || !control->commandBuffer()) return {};
            control->sync();
            control->render();
            // Only this panel's own small texture is read back, never the video.
            readback.data.clear();
            auto* updates = rhi->nextResourceUpdateBatch();
            updates->readBackTexture(QRhiReadbackDescription(texture.get()), &readback);
            control->commandBuffer()->resourceUpdate(updates);
            control->endFrame();
            if (readback.pixelSize != pixels || size_t(readback.data.size()) != out.size()) return {};
            source = reinterpret_cast<const uint8_t*>(readback.data.constData());
            flip = rhi->isYUpInFramebuffer();
        }
        const int height = pixels.height();
        for (int y = 0; y < height; ++y)
            std::memcpy(out.data() + row * size_t(y), source + stride * size_t(flip ? height - 1 - y : y), row);
        return out;
    }
};

CompanionView::CompanionView(QQuickItem* parent) : QQuickItem(parent) {
    setAcceptedMouseButtons(Qt::LeftButton);
    setAcceptHoverEvents(true);
    timer_.setSingleShot(true);
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setInterval(16);
    connect(&timer_, &QTimer::timeout, this, &CompanionView::render);
    pointerIdle_.setSingleShot(true);
    pointerIdle_.setInterval(kPointerIdleMs);
    connect(&pointerIdle_, &QTimer::timeout, this, [this] { setPointerActive(false); });
}

CompanionView::~CompanionView() { clear(); }

QQuickItem* CompanionView::contentRoot() const { return scene_ ? scene_->root.get() : nullptr; }

void CompanionView::setContent(QQmlComponent* content) {
    if (content == content_) return;
    clear();
    content_ = content;
    emit contentChanged();
    schedule();
}

void CompanionView::setCanvas(QQuickItem* canvas) {
    if (canvas == canvas_) return;
    if (canvas_) canvas_->disconnect(this);
    canvas_ = canvas;
    if (canvas_) {
        connect(canvas_, &QQuickItem::widthChanged, this, &CompanionView::schedule);
        connect(canvas_, &QQuickItem::heightChanged, this, &CompanionView::schedule);
        connect(canvas_, &QQuickItem::xChanged, this, &CompanionView::schedule);
        connect(canvas_, &QQuickItem::yChanged, this, &CompanionView::schedule);
    }
    emit canvasChanged();
    schedule();
}

void CompanionView::setActive(bool active) {
    if (active == active_) return;
    active_ = active;
    failures_ = 0;
    if (active) {
        schedule();
    } else {
        // Closing comes from a click inside the scene, which must outlive its own handler.
        timer_.stop();
        retired_ = std::move(scene_);
        QTimer::singleShot(0, this, [this] { retired_.reset(); });
        if (hasActiveFocus()) setFocus(false);
        setPointerActive(false);
        clear();
    }
    emit activeChanged();
}

void CompanionView::clear() {
    timer_.stop();
    scene_.reset();
    if (mailbox_ && mailbox_->serial() != 0) mailbox_->publish({});
}

void CompanionView::schedule() {
    if (active_ && failures_ < kMaxFailures && !timer_.isActive()) timer_.start();
}

void CompanionView::geometryChange(const QRectF& now, const QRectF& before) {
    QQuickItem::geometryChange(now, before);
    schedule();
}

void CompanionView::itemChange(ItemChange change, const ItemChangeData& value) {
    QQuickItem::itemChange(change, value);
    if (change == ItemDevicePixelRatioHasChanged || change == ItemSceneChange) schedule();
}

void CompanionView::render() {
    if (!active_ || !content_ || !canvas_ || !window() || !mailbox_) return;
    const double dpr = window()->effectiveDevicePixelRatio();
    const QRectF place(mapToItem(canvas_, QPointF()), size());
    const QSize canvasPixels(int(std::lround(canvas_->width() * dpr)), int(std::lround(canvas_->height() * dpr)));
    // Whole pixels, and inside the canvas: the overlay is copied 1:1.
    const QRect rect = QRect(QPoint(int(std::lround(place.left() * dpr)), int(std::lround(place.top() * dpr))),
                             QSize(int(std::lround(place.width() * dpr)), int(std::lround(place.height() * dpr))))
                           .intersected(QRect(QPoint(), canvasPixels));
    if (rect.width() < 1 || rect.height() < 1) {
        if (mailbox_->serial() != 0) mailbox_->publish({});
        return;
    }
    const auto fail = [this](const char* what) {
        scene_.reset();
        mailbox_->publish({});
        ++failures_;
        log::warn("companion", std::format("panel {} failed ({}/{})", what, failures_, kMaxFailures));
        if (failures_ >= kMaxFailures) emit failed();
        else schedule();
    };
    if (scene_ && scene_->lost) scene_.reset();
    if (!scene_) {
        auto scene = std::make_unique<Scene>();
        scene->control = std::make_unique<PanelRenderControl>(this);
        scene->window = std::make_unique<QQuickWindow>(scene->control.get());
        scene->window->setColor(Qt::transparent);
        std::unique_ptr<QObject> object(content_->create(content_->creationContext()));
        auto* root = qobject_cast<QQuickItem*>(object.get());
        if (!root) {
            log::error("companion", content_->errorString().toStdString());
            failures_ = kMaxFailures - 1;    // the same file fails the same way again
            return fail("load");
        }
        scene->root.reset(static_cast<QQuickItem*>(object.release()));
        QQmlEngine::setObjectOwnership(root, QQmlEngine::CppOwnership);
        root->setParentItem(scene->window->contentItem());
        if (scene->window->rendererInterface()->graphicsApi() != QSGRendererInterface::Software
            && !scene->control->initialize())
            return fail("graphics start");
        connect(scene->control.get(), &QQuickRenderControl::sceneChanged, this, &CompanionView::schedule);
        connect(scene->control.get(), &QQuickRenderControl::renderRequested, this, &CompanionView::schedule);
        connect(scene->window.get(), &QQuickWindow::sceneGraphInvalidated, this, [this] {
            if (scene_) scene_->lost = true;
            schedule();
        });
        scene_ = std::move(scene);
        // To its own scene the panel always has the keyboard; keys only arrive while a
        // number is edited (keyPressEvent).
        QFocusEvent focus(QEvent::FocusIn, Qt::OtherFocusReason);
        QCoreApplication::sendEvent(scene_->window.get(), &focus);
    }
    if (!scene_->resize(rect.size(), QSizeF(rect.size()) / dpr, dpr)) return fail("resize");
    auto pixels = scene_->draw();
    if (pixels.empty()) return fail("render");
    failures_ = 0;

    auto image = std::make_shared<engine::GpuOverlayImage>();
    image->serial = engine::GpuOverlayMailbox::nextSerial();
    image->canvasWidth = uint32_t(canvasPixels.width());
    image->canvasHeight = uint32_t(canvasPixels.height());
    image->rectX = uint32_t(rect.x());
    image->rectY = uint32_t(rect.y());
    image->rectW = uint32_t(rect.width());
    image->rectH = uint32_t(rect.height());
    image->format = engine::OverlayPixelFormat::Rgba8Premultiplied;
    image->pixels = std::move(pixels);
    mailbox_->publish(std::move(image));
    ++framesPublished_;
}

// --- input ------------------------------------------------------------------------

void CompanionView::setPointerActive(bool active) {
    if (!active) pointerIdle_.stop();
    if (active == pointerActive_) return;
    pointerActive_ = active;
    emit pointerActiveChanged();
}

void CompanionView::pointerUsed(QPointF at) {
    // Hover is sent again for a still pointer whenever something below it changes.
    if (pointerActive_ && (at - pointerAt_).manhattanLength() < 1) return;
    pointerAt_ = at;
    pointerIdle_.start();
    setPointerActive(true);
}

bool CompanionView::editing() const {
    const QQuickItem* focus = scene_ && scene_->window ? scene_->window->activeFocusItem() : nullptr;
    return focus && (focus->inherits("QQuickTextInput") || focus->inherits("QQuickTextEdit"));
}

void CompanionView::endEditing() {
    if (editing()) scene_->window->activeFocusItem()->setFocus(false);   // the field commits its number
}

void CompanionView::forwardMouse(QMouseEvent* event, QEvent::Type type) {
    pointerUsed(event->position());
    if (!scene_) return;
    const auto at = event->position();
    QMouseEvent copy(type, at, at, event->globalPosition(), event->button(), event->buttons(), event->modifiers(),
                     panelPointer());
    copy.setTimestamp(event->timestamp());
    QCoreApplication::sendEvent(scene_->window.get(), &copy);
}

void CompanionView::mousePressEvent(QMouseEvent* event) {
    // The keyboard goes to a number field only while one is being edited.
    endEditing();
    forwardMouse(event, QEvent::MouseButtonPress);
    event->accept();
}
void CompanionView::mouseMoveEvent(QMouseEvent* event) { forwardMouse(event, QEvent::MouseMove); event->accept(); }
void CompanionView::mouseReleaseEvent(QMouseEvent* event) {
    forwardMouse(event, QEvent::MouseButtonRelease);
    event->accept();
    if (editing()) forceActiveFocus(Qt::MouseFocusReason);
    else if (hasActiveFocus()) setFocus(false);
}
void CompanionView::mouseDoubleClickEvent(QMouseEvent* event) { forwardMouse(event, QEvent::MouseButtonDblClick); event->accept(); }
void CompanionView::mouseUngrabEvent() {
    if (!scene_) return;
    QEvent ungrab(QEvent::UngrabMouse);
    QCoreApplication::sendEvent(scene_->window.get(), &ungrab);
}

void CompanionView::wheelEvent(QWheelEvent* event) {
    pointerAt_ = {-1, -1};
    pointerUsed(event->position());
    if (scene_) {
        QWheelEvent copy(event->position(), event->globalPosition(), event->pixelDelta(), event->angleDelta(),
                         event->buttons(), event->modifiers(), event->phase(), event->inverted(), event->source(),
                         panelPointer());
        copy.setTimestamp(event->timestamp());
        QCoreApplication::sendEvent(scene_->window.get(), &copy);
    }
    event->accept();   // never the volume or zoom of the picture below
}

void CompanionView::forwardHover(QPointF at) {
    if (QRectF(QPointF(), size()).contains(at)) pointerUsed(at);
    if (!scene_) return;
    QMouseEvent move(QEvent::MouseMove, at, at, mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier, panelPointer());
    QCoreApplication::sendEvent(scene_->window.get(), &move);
}
void CompanionView::hoverEnterEvent(QHoverEvent* event) { forwardHover(event->position()); }
void CompanionView::hoverMoveEvent(QHoverEvent* event) { forwardHover(event->position()); }
void CompanionView::hoverLeaveEvent(QHoverEvent*) {
    setPointerActive(false);
    if (!scene_) return;
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(scene_->window.get(), &leave);
}

bool CompanionView::event(QEvent* event) {
    // While a number is typed, no key is a Veyra shortcut.
    if (event->type() == QEvent::ShortcutOverride && editing()) {
        event->accept();
        return true;
    }
    return QQuickItem::event(event);
}

void CompanionView::keyPressEvent(QKeyEvent* event) {
    if (!editing()) { event->ignore(); return; }
    if (event->key() == Qt::Key_Escape) {
        endEditing();
        setFocus(false);
        return;
    }
    QKeyEvent copy(event->type(), event->key(), event->modifiers(), event->text(), event->isAutoRepeat(), quint16(event->count()));
    QCoreApplication::sendEvent(scene_->window.get(), &copy);
    event->accept();
    if (!editing()) setFocus(false);    // Enter finished the edit
}
void CompanionView::keyReleaseEvent(QKeyEvent* event) {
    if (!editing()) { event->ignore(); return; }
    QKeyEvent copy(event->type(), event->key(), event->modifiers(), event->text(), event->isAutoRepeat(), quint16(event->count()));
    QCoreApplication::sendEvent(scene_->window.get(), &copy);
    event->accept();
}
void CompanionView::focusOutEvent(QFocusEvent* event) {
    QQuickItem::focusOutEvent(event);
    endEditing();
}

} // namespace veyra::ui
