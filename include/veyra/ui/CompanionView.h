#pragma once

#include "veyra/engine/GpuOverlay.h"

#include <QPointer>
#include <QQmlComponent>
#include <QQuickItem>
#include <QTimer>
#include <memory>

namespace veyra::ui {

// The companion panel over the picture.
//
// The native video window covers the QML window, and anything cut out of it or placed
// above it ends the direct flip of fullscreen video. So the panel's scene is rendered
// offscreen, and its pixels are handed to the presenter, which draws them inside the
// swapchain (GpuOverlay.h) like subtitles. It is rendered again only when it changes.
// This item sits under the video window, where the panel is seen: the video window lets
// the pointer through, and every event that lands here is passed on to the scene.
class CompanionView : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QQmlComponent* content READ content WRITE setContent NOTIFY contentChanged)
    // The item the native video window covers; the overlay canvas is this rectangle.
    Q_PROPERTY(QQuickItem* canvas READ canvas WRITE setCanvas NOTIFY canvasChanged)
    Q_PROPERTY(bool active READ isActive WRITE setActive NOTIFY activeChanged)
    // The pointer is being used on the panel. The window's own handlers get no hover from
    // here, so without this the fullscreen idle timer hides the cursor under the user's hand.
    Q_PROPERTY(bool pointerActive READ pointerActive NOTIFY pointerActiveChanged)
public:
    explicit CompanionView(QQuickItem* parent = nullptr);
    ~CompanionView() override;

    // The presenter's overlay slot. It must outlive every view.
    static void setMailbox(engine::GpuOverlayMailbox* mailbox);

    QQmlComponent* content() const { return content_; }
    void setContent(QQmlComponent* content);
    QQuickItem* canvas() const { return canvas_; }
    void setCanvas(QQuickItem* canvas);
    bool isActive() const { return active_; }
    void setActive(bool active);
    bool pointerActive() const { return pointerActive_; }

    QQuickItem* contentRoot() const;   // tests
    int framesPublished() const { return framesPublished_; }

signals:
    void contentChanged();
    void canvasChanged();
    void activeChanged();
    void pointerActiveChanged();
    void failed();

protected:
    void geometryChange(const QRectF& now, const QRectF& before) override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;
    bool event(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseUngrabEvent() override;
    void wheelEvent(QWheelEvent* event) override;
    void hoverEnterEvent(QHoverEvent* event) override;
    void hoverMoveEvent(QHoverEvent* event) override;
    void hoverLeaveEvent(QHoverEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    struct Scene;
    void schedule();
    void render();
    void clear();
    bool editing() const;          // a text field of the panel has the caret
    void endEditing();
    void forwardMouse(QMouseEvent* event, QEvent::Type type);
    void forwardHover(QPointF at);
    void pointerUsed(QPointF at);
    void setPointerActive(bool active);

    static engine::GpuOverlayMailbox* mailbox_;
    QPointer<QQmlComponent> content_;
    QPointer<QQuickItem> canvas_;
    bool active_ = false;
    std::unique_ptr<Scene> scene_, retired_;
    QTimer timer_, pointerIdle_;
    QPointF pointerAt_{-1, -1};
    bool pointerActive_ = false;
    int failures_ = 0;
    int framesPublished_ = 0;
};

} // namespace veyra::ui
