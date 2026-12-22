#pragma once

#include "veyra/ui/CompanionModel.h"

#include <QImage>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QTimer>
#include <array>

namespace veyra::ui {

// The map of the collectibles companion: coastline, roads, parks and names from
// qml/Veyra/companion/leonida-map.json, with the model's pins on top. The ground is painted
// once per zoom step, on another thread, into an image somewhat larger than the view;
// dragging only moves it, and until a new one is ready the last one is shown stretched.
class CompanionMapItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(veyra::ui::CompanionModel* model READ model WRITE setModel NOTIFY modelChanged)
    Q_PROPERTY(bool light MEMBER light_ WRITE setLight NOTIFY viewChanged)
    Q_PROPERTY(qreal zoom READ zoom WRITE setZoom NOTIFY viewChanged)
    Q_PROPERTY(QPointF center READ center WRITE setCenter NOTIFY viewChanged)
    // The pin under the pointer: title, kind, color, done, and its place in the view (px, py).
    Q_PROPERTY(QVariantMap hovered READ hovered NOTIFY hoveredChanged)
public:
    static constexpr qreal kMaxZoom = 24;

    explicit CompanionMapItem(QQuickItem* parent = nullptr);
    static void setGroundFile(const QString& file);

    CompanionModel* model() const { return model_; }
    void setModel(CompanionModel* model);
    void setLight(bool light);
    qreal zoom() const { return zoom_; }
    void setZoom(qreal zoom);
    QPointF center() const { return center_; }
    void setCenter(QPointF center);
    QVariantMap hovered() const { return hovered_; }

    Q_INVOKABLE void zoomAt(qreal factor, qreal x, qreal y);
    Q_INVOKABLE void drag(qreal dx, qreal dy);
    Q_INVOKABLE void showAll();
    Q_INVOKABLE void showCurrent();         // close up, in the middle
    Q_INVOKABLE void hover(qreal x, qreal y);
    Q_INVOKABLE void leave();
    Q_INVOKABLE bool pick(qreal x, qreal y);

    void paint(QPainter* painter) override;

signals:
    void modelChanged();
    void viewChanged();
    void hoveredChanged();

protected:
    void geometryChange(const QRectF& now, const QRectF& before) override;

private:
    struct Ground;
    static const Ground& ground();

    double scale() const;                   // view pixels per map unit
    QPointF place(double x, double y) const;
    void settle(QPointF center);
    void currentMoved();
    int pinAt(qreal x, qreal y) const;
    // The ground and the names of one part of the map at one scale.
    struct Sheet {
        QImage land, names;
        QRectF map;
        double scale = 0, ratio = 0;
        bool light = false;
    };
    Sheet wanted(double dpr) const;         // what the view needs now, without its images
    static void paintSheet(Sheet& sheet);
    static void paintNames(QPainter& painter, const Sheet& sheet);
    void paintLater(Sheet sheet);
    void buildSprites(double dpr);
    void paintInset(QPainter& painter) const;
    double pinRadius() const;

    QPointer<CompanionModel> model_;
    std::vector<CompanionModel::Pin> pins_;
    bool light_ = false, viewed_ = false;
    qreal zoom_ = 1;
    QPointF center_;
    QVariantMap hovered_;
    int hoveredItem_ = -1, shownItem_ = -1;

    Sheet sheet_;
    bool painting_ = false;                 // the next sheet is being painted on another thread
    QTimer sharpen_;                        // repaints the ground once zooming stops
    std::vector<std::array<QImage, 2>> sprites_;   // type -> left, collected
    double spriteRadius_ = 0, spriteRatio_ = 0;
    bool spriteLight_ = false;
};

} // namespace veyra::ui
