#include "veyra/ui/CompanionMapItem.h"
#include "veyra/Log.h"

#include <QCoreApplication>
#include <QFile>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QPainterPath>
#include <QQuickWindow>
#include <QThreadPool>
#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace veyra::ui {
namespace {
QString groundFile;
constexpr double kMargin = 0.35;            // painted beyond each edge of the view
constexpr double kReach = 18;               // how far from a pin a click may land

struct Shape { std::vector<QPointF> points; QRectF box; };
using Layer = std::vector<Shape>;
struct Name { QString text; QPointF at; int rank = 0; };

struct Inks {
    QColor water, shallow, land, coast, urban, park, sand, paved, building, minor, street, main, highway, rail, text, halo, done;
};
const Inks& inks(bool light) {
    static const Inks night{"#0F2233", "#17354A", "#2D3138", "#53606E", "#363A44", "#273D31", "#4F4735", "#444955", "#4A505D",
                            "#5B5A55", "#656C7C", "#969DB0", "#D1A45C", "#7A6F86", "#F1F2F5", "#14181F", "#8B909C"};
    static const Inks day{"#A9C8DF", "#C3DBEA", "#F3F2EE", "#7F98AB", "#E5E4E1", "#CFE3C8", "#F1E3B7", "#D5D6DA", "#D0CFCC",
                          "#C9C0AE", "#B9BCC4", "#8F95A3", "#DE9A34", "#A493B5", "#1F2530", "#FFFFFF", "#6D7380"};
    return light ? day : night;
}

QFont font(double pixels, int weight) {
    QFont f(QStringLiteral("Segoe UI"));
    f.setStyleHint(QFont::SansSerif);
    f.setPixelSize(int(std::lround(pixels)));
    f.setWeight(QFont::Weight(weight));
    return f;
}

void drawText(QPainter& p, const QRectF& box, const QString& text, const QColor& ink, const QColor& halo) {
    QPainterPath path;
    const QFontMetricsF m(p.font());
    path.addText(box.left(), box.top() + m.ascent(), p.font(), text);
    p.strokePath(path, QPen(halo, 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.fillPath(path, ink);
}

// Round for the lists, diamond for the other goals, square for the extras.
void drawPin(QPainter& p, int group, QPointF at, double r) {
    if (group == 0) p.drawEllipse(at, r, r);
    else if (group == 1) p.drawPolygon(QPolygonF({at + QPointF(0, -r * 1.25), at + QPointF(r * 1.25, 0), at + QPointF(0, r * 1.25), at + QPointF(-r * 1.25, 0)}));
    else p.drawRect(QRectF(at.x() - r * 0.85, at.y() - r * 0.85, r * 1.7, r * 1.7));
}
} // namespace

struct CompanionMapItem::Ground {
    double width = 1, height = 1;
    Layer land, shallow, urban, park, sand, paved, building, highway, main, street, minor, rail;
    std::vector<Name> districts, towns, routes, places;

    Ground() {
        QFile file(groundFile);
        if (!file.open(QIODevice::ReadOnly)) {
            log::error("companion", std::format("map file missing: {}", groundFile.toStdString()));
            return;
        }
        const auto root = QJsonDocument::fromJson(file.readAll()).object();
        width = std::max(1.0, root["width"].toDouble());
        height = std::max(1.0, root["height"].toDouble());
        const double unit = 1.0 / std::max(1.0, root["scale"].toDouble());
        const auto read = [&](const char* name, Layer& out) {
            const auto shapes = root[QLatin1String(name)].toArray();
            out.reserve(size_t(shapes.size()));
            for (const auto& value : shapes) {
                const auto steps = value.toArray();
                Shape shape;
                double x = 0, y = 0;
                for (qsizetype i = 0; i + 1 < steps.size(); i += 2) {
                    x += steps[i].toDouble() * unit;
                    y += steps[i + 1].toDouble() * unit;
                    shape.points.emplace_back(x, y);
                }
                if (shape.points.size() < 2) continue;
                shape.box = QPolygonF(QList<QPointF>(shape.points.begin(), shape.points.end())).boundingRect();
                out.push_back(std::move(shape));
            }
        };
        read("land", land); read("shallow", shallow); read("urban", urban); read("park", park);
        read("sand", sand); read("paved", paved); read("building", building); read("highway", highway);
        read("main", main); read("street", street); read("minor", minor); read("rail", rail);
        const auto names = [&](const char* key, std::vector<Name>& out) {
            for (const auto& value : root[QLatin1String(key)].toArray()) {
                const auto o = value.toObject();
                out.push_back({o["n"].toString(), {o["x"].toDouble(), o["y"].toDouble()}, o["k"].toString() == "nature" ? 0 : 1});
            }
        };
        names("districts", districts); names("towns", towns); names("routes", routes); names("places", places);
    }
};

void CompanionMapItem::setGroundFile(const QString& file) { groundFile = file; }
const CompanionMapItem::Ground& CompanionMapItem::ground() {
    static const Ground ground;             // read when the map is first shown
    return ground;
}

CompanionMapItem::CompanionMapItem(QQuickItem* parent) : QQuickPaintedItem(parent) {
    setOpaquePainting(true);
    center_ = {ground().width / 2, ground().height / 2};
    sharpen_.setSingleShot(true);
    sharpen_.setInterval(110);
    connect(&sharpen_, &QTimer::timeout, this, [this] { update(); });
}

void CompanionMapItem::setModel(CompanionModel* model) {
    if (model == model_) return;
    if (model_) model_->disconnect(this);
    model_ = model;
    pins_.clear();
    if (model_) {
        const auto reload = [this] { pins_ = model_->pins(); leave(); update(); };
        connect(model_, &CompanionModel::pinsChanged, this, reload);
        connect(model_, &CompanionModel::currentChanged, this, &CompanionMapItem::currentMoved);
        pins_ = model_->pins();
        shownItem_ = model_->currentItem();
    }
    emit modelChanged();
    update();
}

void CompanionMapItem::setLight(bool light) {
    if (light == light_) return;
    light_ = light;
    emit viewChanged();
    update();
}

// --- view ---------------------------------------------------------------------------

double CompanionMapItem::scale() const {
    return std::max(0.01, std::min(width() / ground().width, height() / ground().height)) * zoom_;
}

QPointF CompanionMapItem::place(double x, double y) const {
    return {(x - center_.x()) * scale() + width() / 2, (y - center_.y()) * scale() + height() / 2};
}

void CompanionMapItem::settle(QPointF center) {
    // The middle of the view stays on the map, so the island is never lost.
    const double s = scale();
    const double hx = std::min(ground().width / 2, width() / 2 / s), hy = std::min(ground().height / 2, height() / 2 / s);
    center_ = {std::clamp(center.x(), hx, ground().width - hx), std::clamp(center.y(), hy, ground().height - hy)};
    leave();
    emit viewChanged();
    update();
}

void CompanionMapItem::geometryChange(const QRectF& now, const QRectF& before) {
    QQuickPaintedItem::geometryChange(now, before);
    if (now.width() <= 0 || now.height() <= 0 || now.size() == before.size()) return;
    const auto at = model_ ? model_->current() : QVariantMap();
    if (!viewed_ && !at.isEmpty()) settle({at["x"].toDouble(), at["y"].toDouble()});
    else settle(center_);
    viewed_ = true;
}

void CompanionMapItem::setZoom(qreal zoom) {
    zoom = std::clamp<qreal>(zoom, 1, kMaxZoom);
    if (zoom == zoom_) return;
    zoom_ = zoom;
    settle(center_);
}
void CompanionMapItem::setCenter(QPointF center) { settle(center); }

void CompanionMapItem::zoomAt(qreal factor, qreal x, qreal y) {
    const double before = scale();
    const QPointF from((x - width() / 2) / before, (y - height() / 2) / before);
    zoom_ = std::clamp<qreal>(zoom_ * factor, 1, kMaxZoom);
    sharpen_.start();
    settle(center_ + from * (1 - before / scale()));
}

void CompanionMapItem::drag(qreal dx, qreal dy) { settle(center_ - QPointF(dx, dy) / scale()); }

void CompanionMapItem::showAll() {
    zoom_ = 1;
    settle({ground().width / 2, ground().height / 2});
}

void CompanionMapItem::showCurrent() {
    if (!model_ || model_->currentItem() < 0) return;
    const auto at = model_->current();
    zoom_ = std::max<qreal>(zoom_, 7);
    settle({at["x"].toDouble(), at["y"].toDouble()});
}

void CompanionMapItem::currentMoved() {
    if (model_->currentItem() != shownItem_) {
        shownItem_ = model_->currentItem();
        const auto at = model_->current();
        const QPointF p = place(at["x"].toDouble(), at["y"].toDouble());
        const double edge = std::min(width(), height()) * 0.2;
        if (p.x() < edge || p.y() < edge || p.x() > width() - edge || p.y() > height() - edge)
            settle({at["x"].toDouble(), at["y"].toDouble()});
    }
    update();
}

// --- pointer ------------------------------------------------------------------------

int CompanionMapItem::pinAt(qreal x, qreal y) const {
    int best = -1;
    double nearest = kReach;
    for (int i = 0; i < int(pins_.size()); ++i) {
        const QPointF p = place(pins_[size_t(i)].x, pins_[size_t(i)].y) - QPointF(x, y);
        // Of two pins on one spot the one that is left wins.
        const double d = std::hypot(p.x(), p.y()) + (pins_[size_t(i)].done ? 4 : 0);
        if (d < nearest) { nearest = d; best = i; }
    }
    return best;
}

void CompanionMapItem::hover(qreal x, qreal y) {
    const int i = model_ ? pinAt(x, y) : -1;
    const int item = i < 0 ? -1 : pins_[size_t(i)].item;
    if (item == hoveredItem_) return;
    hoveredItem_ = item;
    hovered_ = item < 0 ? QVariantMap() : model_->entry(item);
    if (item >= 0) {
        const QPointF p = place(pins_[size_t(i)].x, pins_[size_t(i)].y);
        hovered_.insert(QStringLiteral("px"), p.x());
        hovered_.insert(QStringLiteral("py"), p.y());
    }
    emit hoveredChanged();
}

void CompanionMapItem::leave() {
    if (hoveredItem_ < 0) return;
    hoveredItem_ = -1;
    hovered_.clear();
    emit hoveredChanged();
}

bool CompanionMapItem::pick(qreal x, qreal y) {
    const int i = model_ ? pinAt(x, y) : -1;
    return i >= 0 && model_->select(model_->entry(pins_[size_t(i)].item)["id"].toString());
}

// --- painting -----------------------------------------------------------------------

CompanionMapItem::Sheet CompanionMapItem::wanted(double dpr) const {
    const double s = scale();
    const QSizeF size(width() * (1 + 2 * kMargin), height() * (1 + 2 * kMargin));
    return {{}, {}, QRectF(center_ - QPointF(size.width(), size.height()) / 2 / s, size / s), s, dpr, light_};
}

void CompanionMapItem::paintLater(Sheet sheet) {
    painting_ = true;
    QThreadPool::globalInstance()->start([item = QPointer<CompanionMapItem>(this), sheet = std::move(sheet)]() mutable {
        paintSheet(sheet);
        // The item is only touched on its own thread, where it cannot vanish meanwhile.
        QMetaObject::invokeMethod(QCoreApplication::instance(), [item, sheet = std::move(sheet)]() mutable {
            if (!item) return;
            item->painting_ = false;
            item->sheet_ = std::move(sheet);
            item->update();
        }, Qt::QueuedConnection);
    });
}

void CompanionMapItem::paintSheet(Sheet& sheet) {
    const auto& g = ground();
    const auto& ink = inks(sheet.light);
    const double s = sheet.scale, dpr = sheet.ratio;
    const QRectF& imageMap = sheet.map;
    const QSize pixels((imageMap.size() * s * dpr).toSize());
    sheet.land = QImage(pixels, QImage::Format_RGB32);
    sheet.names = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
    sheet.land.fill(ink.water);
    sheet.names.fill(Qt::transparent);
    const double k = s * dpr;
    const auto path = [&](const Layer& layer) {
        QPainterPath out;
        out.setFillRule(Qt::OddEvenFill);
        for (const auto& shape : layer) {
            if (!shape.box.adjusted(-1, -1, 1, 1).intersects(imageMap)) continue;
            if (std::max(shape.box.width(), shape.box.height()) * k < 1.5) continue;
            QPointF last;
            const size_t count = shape.points.size();
            for (size_t i = 0; i < count; ++i) {
                const QPointF p = (shape.points[i] - imageMap.topLeft()) * k;
                if (i == 0) out.moveTo(p);
                else if (i + 1 < count && std::abs(p.x() - last.x()) + std::abs(p.y() - last.y()) < 0.9) continue;
                else out.lineTo(p);
                last = p;
            }
            out.closeSubpath();
        }
        return out;
    };
    QPainter p(&sheet.land);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillPath(path(g.shallow), ink.shallow);
    p.fillPath(path(g.land), ink.land);
    p.fillPath(path(g.urban), ink.urban);
    p.fillPath(path(g.park), ink.park);
    p.fillPath(path(g.sand), ink.sand);
    p.fillPath(path(g.paved), ink.paved);
    if (s >= 5) p.fillPath(path(g.building), ink.building);
    // Line by line: one path of all of them is many times slower to stroke.
    QPolygonF line;
    const auto stroke = [&](const Layer& layer, const QPen& pen, bool closed) {
        p.setPen(pen);
        for (const auto& shape : layer) {
            if (!shape.box.adjusted(-1, -1, 1, 1).intersects(imageMap)
                || std::max(shape.box.width(), shape.box.height()) * k < 1.5) continue;
            line.clear();
            const size_t count = shape.points.size();
            for (size_t i = 0; i < count; ++i) {
                const QPointF at = (shape.points[i] - imageMap.topLeft()) * k;
                if (i > 0 && i + 1 < count && std::abs(at.x() - line.back().x()) + std::abs(at.y() - line.back().y()) < 1.2) continue;
                line.push_back(at);
            }
            if (closed) line.push_back(line.front());
            p.drawPolyline(line);
        }
    };
    stroke(g.land, QPen(ink.coast, dpr), true);
    const auto road = [&](const Layer& layer, QColor color, double width, double least, double most) {
        stroke(layer, QPen(color, std::clamp(width * s, least, most) * dpr, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin), false);
    };
    if (s >= 2.2) road(g.minor, ink.minor, 0.12, 0.7, 3);
    if (s >= 1.8) road(g.street, ink.street, 0.17, 0.6, 4);
    if (s >= 2.2) stroke(g.rail, QPen(ink.rail, dpr * 1.2, Qt::DashLine), false);
    road(g.main, ink.main, 0.24, 0.8, 6);
    road(g.highway, ink.highway, 0.3, 1.1, 7);
    p.end();

    QPainter names(&sheet.names);
    names.setRenderHint(QPainter::Antialiasing);
    names.scale(dpr, dpr);
    paintNames(names, sheet);
}

void CompanionMapItem::paintNames(QPainter& p, const Sheet& sheet) {
    const auto& g = ground();
    const auto& ink = inks(sheet.light);
    const QRectF& map = sheet.map;
    const double s = sheet.scale;
    std::vector<QRectF> taken;
    const auto put = [&](const std::vector<Name>& list, double size, int weight, bool shield, int rank) {
        p.setFont(font(size, weight));
        const QFontMetricsF m(p.font());
        for (const auto& name : list) {
            if ((rank >= 0 && name.rank != rank) || !map.contains(name.at)) continue;
            QRectF box(QPointF(), QSizeF(m.horizontalAdvance(name.text), m.height()));
            box.moveCenter((name.at - map.topLeft()) * s);
            const QRectF room = box.adjusted(-5, -2, 5, 2);
            if (std::any_of(taken.begin(), taken.end(), [&](const QRectF& t) { return t.intersects(room); })) continue;
            taken.push_back(room);
            if (shield) {
                p.setPen(QPen(ink.halo, 1));
                p.setBrush(ink.highway);
                p.drawRoundedRect(box.adjusted(-4, 0, 4, 0), 4, 4);
                p.setPen(QColor("#1B1406"));
                p.drawText(QPointF(box.left(), box.top() + m.ascent()), name.text);
            } else {
                drawText(p, box, name.text, ink.text, ink.halo);
            }
        }
    };
    if (s < 9) put(g.districts, s < 2 ? 13 : 17, QFont::DemiBold, false, -1);
    put(g.towns, s < 2 ? 12 : 14, QFont::DemiBold, false, -1);
    if (s >= 1.8) put(g.routes, 11, QFont::DemiBold, true, -1);
    if (s >= 3) put(g.places, 12, QFont::Medium, false, 0);
    if (s >= 6.5) put(g.places, 12, QFont::Normal, false, 1);
}

double CompanionMapItem::pinRadius() const {
    const double s = scale();
    return pins_.size() > 1000 ? std::clamp(1.8 + s * 0.55, 2.4, 8.0) : std::clamp(3.4 + s * 0.4, 3.8, 8.0);
}

void CompanionMapItem::buildSprites(double dpr) {
    spriteRadius_ = pinRadius();
    spriteRatio_ = dpr;
    spriteLight_ = light_;
    sprites_.clear();
    const auto& ink = inks(light_);
    const double half = std::ceil(spriteRadius_ * 1.25 + 2);
    for (const auto& type : model_->types()) {
        std::array<QImage, 2> pair;
        for (int done = 0; done < 2; ++done) {
            QImage image((QSizeF(half * 2, half * 2) * dpr).toSize(), QImage::Format_ARGB32_Premultiplied);
            image.setDevicePixelRatio(dpr);
            image.fill(Qt::transparent);
            QPainter p(&image);
            p.setRenderHint(QPainter::Antialiasing);
            // A collected one is only a grey outline.
            p.setPen(QPen(done ? ink.done : QColor("#101216"), done ? 1.3 : 1.0));
            p.setBrush(done ? QBrush(ink.halo) : QBrush(type.color));
            drawPin(p, type.group, {half, half}, spriteRadius_ * (done ? 0.75 : 1));
            p.end();
            pair[size_t(done)] = image;
        }
        sprites_.push_back(std::move(pair));
    }
}

void CompanionMapItem::paint(QPainter* painter) {
    const auto& ink = inks(light_);
    const QRectF view(0, 0, width(), height());
    painter->fillRect(view, ink.water);
    if (!model_ || width() < 1 || height() < 1) return;
    const double dpr = window() ? window()->effectiveDevicePixelRatio() : 1;
    const double s = scale();
    const QRectF seen(center_ - QPointF(width(), height()) / 2 / s, QSizeF(width(), height()) / s);
    if (sheet_.land.isNull()) {
        sheet_ = wanted(dpr);
        paintSheet(sheet_);
    } else if (!painting_ && !sharpen_.isActive()) {
        // Before the edge of the sheet comes into view.
        const QRectF soon = seen.adjusted(-seen.width() * 0.12, -seen.height() * 0.12, seen.width() * 0.12, seen.height() * 0.12);
        if (std::abs(sheet_.scale / s - 1) > 1e-6 || sheet_.ratio != dpr || sheet_.light != light_ || !sheet_.map.contains(soon))
            paintLater(wanted(dpr));
    }
    const QRectF target(place(sheet_.map.left(), sheet_.map.top()), sheet_.map.size() * s);
    const bool exact = std::abs(sheet_.scale / s - 1) < 1e-6;
    painter->setRenderHint(QPainter::SmoothPixmapTransform, !exact);
    const auto draw = [&](const QImage& image) {
        if (exact) {
            // On whole pixels, so that nothing is blurred.
            const QPointF at(std::round(target.left() * dpr) / dpr, std::round(target.top() * dpr) / dpr);
            painter->drawImage(QRectF(at, QSizeF(image.size()) / dpr), image, QRectF(QPointF(), QSizeF(image.size())));
        } else {
            painter->drawImage(target, image, QRectF(QPointF(), QSizeF(image.size())));
        }
    };
    draw(sheet_.land);

    if (spriteRadius_ != pinRadius() || spriteRatio_ != dpr || spriteLight_ != light_ || sprites_.size() != model_->types().size())
        buildSprites(dpr);
    const int current = model_->currentItem();
    const auto& types = model_->types();
    std::vector<const CompanionModel::Pin*> visible;
    // Collected ones lie lowest, the eight lists on top.
    for (int pass = 0; pass < 4; ++pass)
        for (const auto& pin : pins_) {
            const int group = types[size_t(pin.type)].group;
            if (pin.item == current || (pin.done ? 0 : 3 - group) != pass) continue;
            const QPointF at = place(pin.x, pin.y);
            if (!view.adjusted(-10, -10, 10, 10).contains(at)) continue;
            const auto& image = sprites_[size_t(pin.type)][pin.done ? 1 : 0];
            painter->drawImage(at - QPointF(image.width(), image.height()) / image.devicePixelRatio() / 2, image);
            if (view.contains(at)) visible.push_back(&pin);
        }
    draw(sheet_.names);
    painter->setRenderHint(QPainter::Antialiasing);

    const auto now = model_->current();
    const QPointF at = place(now["x"].toDouble(), now["y"].toDouble());
    // Close up, with few pins in view, each one has its name.
    if (s >= 6 && visible.size() <= 30) {
        painter->setFont(font(12, QFont::DemiBold));
        const QFontMetricsF m(painter->font());
        std::vector<QRectF> taken{QRectF(at.x() - 16, at.y() - 42, 32, 46)};
        for (const auto* pin : visible) {
            const QString text = m.elidedText(model_->entry(pin->item)["title"].toString(), Qt::ElideRight, 190);
            const QPointF p = place(pin->x, pin->y);
            QRectF box(p + QPointF(spriteRadius_ + 5, -m.height() / 2), QSizeF(m.horizontalAdvance(text), m.height()));
            if (box.right() > width() - 4) box.moveRight(p.x() - spriteRadius_ - 5);
            if (std::any_of(taken.begin(), taken.end(), [&](const QRectF& t) { return t.intersects(box); })) continue;
            taken.push_back(box);
            drawText(*painter, box, text, pin->done ? ink.done : ink.text, ink.halo);
        }
    }
    if (current >= 0) {
        QPainterPath drop;
        const double r = 12;
        drop.moveTo(at);
        drop.cubicTo(at + QPointF(-3, -10), at + QPointF(-r, -14), at + QPointF(-r, -24));
        drop.arcTo(QRectF(at.x() - r, at.y() - 24 - r, 2 * r, 2 * r), 180, -180);
        drop.cubicTo(at + QPointF(r, -14), at + QPointF(3, -10), at);
        const QColor color = now["color"].value<QColor>();
        painter->strokePath(drop, QPen(QColor("#101216"), 5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->fillPath(drop, Qt::white);
        painter->setPen(Qt::NoPen);
        painter->setBrush(now["done"].toBool() ? ink.done : color);
        painter->drawEllipse(at + QPointF(0, -24), r - 3.5, r - 3.5);
    }
    if (zoom_ >= 1.6) paintInset(*painter);
}

// Where on the island the close-up is.
void CompanionMapItem::paintInset(QPainter& p) const {
    const auto& g = ground();
    const auto& ink = inks(light_);
    const double wide = std::min(110.0, width() * 0.26), k = wide / g.width;
    const QRectF box(10, height() - g.height * k - 10, wide, g.height * k);
    p.setPen(QPen(ink.coast, 1));
    p.setBrush(ink.water);
    p.drawRoundedRect(box, 6, 6);
    QPainterPath land;
    land.setFillRule(Qt::OddEvenFill);
    for (const auto& shape : g.land) {
        if (std::max(shape.box.width(), shape.box.height()) * k < 3) continue;
        QPointF last;
        for (size_t i = 0; i < shape.points.size(); ++i) {
            const QPointF at = box.topLeft() + shape.points[i] * k;
            if (i == 0) land.moveTo(at);
            else if (std::abs(at.x() - last.x()) + std::abs(at.y() - last.y()) < 1) continue;
            else land.lineTo(at);
            last = at;
        }
        land.closeSubpath();
    }
    p.fillPath(land, ink.building);
    const double s = scale();
    const QRectF seen(center_ - QPointF(width(), height()) / 2 / s, QSizeF(width(), height()) / s);
    p.setPen(QPen(ink.text, 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawRect(QRectF(box.topLeft() + seen.topLeft() * k, seen.size() * k).intersected(box.adjusted(1, 1, -1, -1)));
    const auto now = model_->current();
    if (now.isEmpty()) return;
    p.setPen(QPen(QColor("#101216"), 1));
    p.setBrush(now["color"].value<QColor>());
    p.drawEllipse(box.topLeft() + QPointF(now["x"].toDouble(), now["y"].toDouble()) * k, 3.5, 3.5);
}

} // namespace veyra::ui
