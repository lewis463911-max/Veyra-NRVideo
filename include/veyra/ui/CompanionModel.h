#pragma once

#include <QAbstractListModel>
#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QTimer>
#include <QVariantList>
#include <vector>

namespace veyra::ui {

// GTA 6 collectibles companion: the bundled location list (qml/Veyra/companion/leonida.json),
// what the player has ticked off, and the 35 goals of 100 %. The game panel, the plain
// window panel and the phone page all read and change this one object.
//
// As a list model it is the Collect tab: rows of the chosen category, grouped by area
// (a header row, then its entries).
class CompanionModel final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready CONSTANT)
    Q_PROPERTY(bool open READ isOpen WRITE setOpen NOTIFY openChanged)
    Q_PROPERTY(QString tab READ tab WRITE setTab NOTIFY tabChanged)
    Q_PROPERTY(QString category READ category WRITE setCategory NOTIFY categoryChanged)
    Q_PROPERTY(bool hideDone READ hideDone WRITE setHideDone NOTIFY hideDoneChanged)
    Q_PROPERTY(QVariantMap current READ current NOTIFY currentChanged)
    Q_PROPERTY(int currentRow READ currentRow NOTIFY currentChanged)
    Q_PROPERTY(QVariantList categories READ categories NOTIFY progressChanged)
    Q_PROPERTY(QVariantList goalGroups READ goalGroups NOTIFY progressChanged)
    Q_PROPERTY(int goalsDone READ goalsDone NOTIFY progressChanged)
    Q_PROPERTY(int goalsAll READ goalsAll CONSTANT)
    // Map tab: one category, or every type at once with the hidden ones left out.
    Q_PROPERTY(bool everything READ everything WRITE setEverything NOTIFY legendChanged)
    Q_PROPERTY(QVariantList legend READ legend NOTIFY legendChanged)
    Q_PROPERTY(bool wide READ wide WRITE setWide NOTIFY wideChanged)
public:
    enum Role { HeaderRole = Qt::UserRole + 1, IdRole, TitleRole, DoneRole, CurrentRole, LeftRole };

    CompanionModel(const QString& dataFile, QString progressFile, QObject* parent = nullptr);
    ~CompanionModel() override;

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool ready() const { return !items_.empty(); }
    bool isOpen() const { return open_; }
    void setOpen(bool open);
    QString tab() const { return tab_; }
    void setTab(const QString& tab);
    QString category() const { return category_; }
    void setCategory(const QString& category);
    bool hideDone() const { return hideDone_; }
    void setHideDone(bool hide);
    QVariantMap current() const;
    int currentRow() const;
    QVariantList categories() const;
    QVariantList goalGroups() const;
    int goalsDone() const;
    int goalsAll() const;
    bool everything() const { return everything_; }
    void setEverything(bool everything);
    QVariantList legend() const;
    bool wide() const { return wide_; }
    void setWide(bool wide);

    // For the map drawing.
    struct Pin { int item; double x, y; int type; bool done; };
    struct Type { QString id, name, single; int need = 0, group = 0; QColor color; };
    std::vector<Pin> pins() const;
    const std::vector<Type>& types() const { return categories_; }
    int currentItem() const { return current_; }
    QVariantMap entry(int item) const;

    Q_INVOKABLE void toggleType(const QString& type);
    Q_INVOKABLE void toggleGroup(int group);
    Q_INVOKABLE bool toggle(const QString& id);
    Q_INVOKABLE bool select(const QString& id);
    // Ticks the current entry and moves on to the next one that is left. On an entry
    // that is already ticked it takes the tick back instead.
    Q_INVOKABLE void gotIt();
    // The keyboard key: like gotIt(), but never takes a tick back.
    Q_INVOKABLE void collectCurrent();
    Q_INVOKABLE void skip();
    // The number shown in the game's Progress menu. For a goal with a list it is the
    // whole count, ticked entries included.
    Q_INVOKABLE bool setGoal(const QString& goal, double value);

    // Phone page: progress only, and one validated change.
    QJsonObject state() const;
    bool apply(const QJsonObject& change);
    quint64 revision() const { return revision_; }
    bool save();

signals:
    void openChanged();
    void tabChanged();
    void categoryChanged();
    void hideDoneChanged();
    void currentChanged();
    void progressChanged();
    void pinsChanged();
    void legendChanged();
    void wideChanged();
    // A tick made with the keyboard key, to confirm it while the panel is closed.
    void collected(const QString& title, const QString& kind);

private:
    struct Item { QString id, category, kind, area, title, how, need; double x = 0, y = 0; };
    struct Row { int item = -1; QString area; int left = 0; };   // item -1: area header

    bool loadData(const QString& file);
    void loadProgress();
    void rebuildRows();
    void refreshAreaCounts();
    int nextLeft(int from) const;      // next entry of the category that is not ticked, or from
    int firstLeft(const QString& category) const;
    void setCurrent(int item);
    void setDone(int item, bool done);
    int ticked(const QString& category) const;
    qint64 goalValue(int goal) const;
    void touched();

    QString progressFile_;
    std::vector<Item> items_;
    QHash<QString, int> index_;
    std::vector<Type> categories_;
    QHash<QString, int> typeIndex_;
    std::vector<Row> rows_;

    QHash<QString, qint64> done_;      // id -> when (Unix seconds)
    QHash<QString, int> ticked_;       // category -> ticked entries of the current list
    QHash<QString, qint64> before_;    // category -> collected before using the companion
    QHash<QString, qint64> typed_;     // goal -> typed number
    int current_ = -1;
    QString category_, tab_ = QStringLiteral("list");
    bool hideDone_ = false, open_ = false, everything_ = false, wide_ = false;
    QSet<QString> hidden_;             // types left out of the everything map
    quint64 revision_ = 1;
    bool dirty_ = false;
    QTimer saveTimer_;
};

} // namespace veyra::ui
