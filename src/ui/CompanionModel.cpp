#include "veyra/ui/CompanionModel.h"
#include "veyra/Log.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iterator>
#include <utility>

namespace veyra::ui {
namespace {
constexpr qint64 kMaxTyped = 999'999'999;

struct Goal {
    const char* id;
    const char* name;
    qint64 need;
    const char* category;   // the location list it counts, or ""
    const char* unit;       // "%", "$" or ""
    int group;
};
constexpr std::array kGroups{"Story and crime", "Collecting", "Activities", "Discovery"};
// The 35 requirements for 100 % (gta6.university, compared with openleonida.com, 2026-12-22).
constexpr Goal kGoals[] = {
    {"story", "Story", 100, "", "%", 0},
    {"optional", "Optional tasks", 100, "", "", 0},
    {"gang", "Gang operations", 39, "", "", 0},
    {"bank", "Bank jobs", 22, "", "", 0},
    {"payday", "Payday loan jobs", 7, "", "", 0},
    {"smash", "Smash 'n' Grabs", 34, "", "", 0},
    {"stickup", "Stick ups", 50, "", "", 0},
    {"vault", "Vaults", 8, "", "", 0},
    {"narcotics", "Narcotics fenced", 100000, "", "$", 0},
    {"jewelry", "Jewelry fenced", 100000, "", "$", 0},
    {"bills", "Marked bills fenced", 250000, "", "$", 0},
    {"vehicles", "Vehicles fenced", 200000, "", "$", 0},
    {"flamingos", "Cocaine flamingos", 100, "f", "", 1},
    {"cardsets", "Complete card sets", 15, "", "", 1},
    {"waink", "WAiNK locations", 100, "w", "", 1},
    {"underwater", "Underwater discoveries", 33, "u", "", 1},
    {"treasure", "Kenton's treasure sets", 5, "", "", 1},
    {"magazines", "Magazines, books and comics", 30, "m", "", 1},
    {"styles", "Styles", 70, "s", "", 1},
    {"meditations", "Meditations", 15, "e", "", 1},
    {"playlists", "Unique playlists", 2, "", "", 1},
    {"stunts", "Stunts", 300, "j", "", 2},
    {"challenges", "Challenges", 70, "", "", 2},
    {"targets", "Bret's target decks", 15, "", "", 2},
    {"range", "Shooting range gold medals", 42, "", "", 2},
    {"drones", "Drone time trials", 42, "", "", 2},
    {"races", "Unique races won", 30, "", "", 2},
    {"racegold", "Race challenge gold medals", 10, "", "", 2},
    {"hoops", "Basketball hoops", 90, "", "", 2},
    {"pool", "Pool opponents", 5, "", "", 2},
    {"golf", "Mini golf locations", 2, "", "", 2},
    {"arcade", "Video games", 4, "", "", 2},
    {"scans", "Vehicle models scanned", 200, "", "", 3},
    {"weapons", "Weapons", 50, "", "", 3},
    {"animals", "Animals studied", 100, "", "", 3},
};
static_assert(std::size(kGoals) == 35);

qint64 clampTyped(double value) {
    return std::isfinite(value) ? std::clamp<qint64>(qint64(std::floor(value)), 0, kMaxTyped) : 0;
}
} // namespace

CompanionModel::CompanionModel(const QString& dataFile, QString progressFile, QObject* parent)
    : QAbstractListModel(parent), progressFile_(std::move(progressFile)) {
    saveTimer_.setSingleShot(true);
    saveTimer_.setInterval(400);
    connect(&saveTimer_, &QTimer::timeout, this, &CompanionModel::save);
    if (!loadData(dataFile)) return;
    category_ = categories_.front().id;
    loadProgress();
    if (current_ < 0) current_ = firstLeft(category_);
    rebuildRows();
}

CompanionModel::~CompanionModel() {
    if (dirty_) save();
}

bool CompanionModel::loadData(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        log::error("companion", std::format("location list missing: {}", path.toStdString()));
        return false;
    }
    const auto root = QJsonDocument::fromJson(file.readAll()).object();
    for (const auto& value : root["categories"].toArray()) {
        const auto o = value.toObject();
        categories_.push_back({o["id"].toString(), o["name"].toString(), o["single"].toString(), o["need"].toInt()});
    }
    const auto list = root["items"].toArray();
    items_.reserve(size_t(list.size()));
    for (const auto& value : list) {
        const auto o = value.toObject();
        Item item{o["id"].toString(), o["c"].toString(), o["k"].toString(), o["a"].toString(),
                  o["t"].toString(), o["h"].toString(), o["n"].toString(), o["x"].toDouble(), o["y"].toDouble()};
        if (item.id.isEmpty() || index_.contains(item.id)) continue;
        index_.insert(item.id, int(items_.size()));
        items_.push_back(std::move(item));
    }
    if (categories_.empty() || items_.empty()) {
        log::error("companion", "location list is empty or damaged");
        categories_.clear();
        items_.clear();
        index_.clear();
        return false;
    }
    map_ = {{"width", root["width"].toInt()}, {"height", root["height"].toInt()},
            {"land", root["land"].toArray().toVariantList()}, {"towns", root["towns"].toArray().toVariantList()},
            {"credit", root["credit"].toString()}};
    log::info("companion", std::format("locations={} categories={}", items_.size(), categories_.size()));
    return true;
}

void CompanionModel::loadProgress() {
    QFile file(progressFile_);
    if (!file.exists()) return;
    if (!file.open(QIODevice::ReadOnly)) {
        log::warn("companion", "progress file cannot be read");
        return;
    }
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    file.close();
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        // Never overwrite what may still be rescued by hand.
        const QString kept = progressFile_ + QStringLiteral(".damaged-")
            + QString::number(QDateTime::currentSecsSinceEpoch());
        const bool moved = QFile::rename(progressFile_, kept);
        log::warn("companion", std::format("progress file is damaged; kept={}", moved ? kept.toStdString() : "no"));
        return;
    }
    const auto root = document.object();
    const auto done = root["done"].toObject();
    for (auto it = done.begin(); it != done.end(); ++it) {
        // Ids that this list does not have stay in the file: an older or newer list may.
        done_.insert(it.key(), qint64(it.value().toDouble()));
        if (const int item = index_.value(it.key(), -1); item >= 0) ++ticked_[items_[size_t(item)].category];
    }
    const auto before = root["before"].toObject();
    for (auto it = before.begin(); it != before.end(); ++it) before_.insert(it.key(), clampTyped(it.value().toDouble()));
    const auto typed = root["goals"].toObject();
    for (auto it = typed.begin(); it != typed.end(); ++it) typed_.insert(it.key(), clampTyped(it.value().toDouble()));
    const auto view = root["view"].toObject();
    const auto category = view["category"].toString();
    if (std::any_of(categories_.begin(), categories_.end(), [&](const Category& c) { return c.id == category; }))
        category_ = category;
    const auto tab = view["tab"].toString();
    if (tab == "map" || tab == "goals") tab_ = tab;
    hideDone_ = view["hideDone"].toBool();
    open_ = view["open"].toBool();
    const int item = index_.value(view["current"].toString(), -1);
    if (item >= 0 && items_[size_t(item)].category == category_) current_ = item;
}

bool CompanionModel::save() {
    saveTimer_.stop();
    if (!ready()) return false;
    QJsonObject done, before, typed;
    for (auto it = done_.begin(); it != done_.end(); ++it) done.insert(it.key(), double(it.value()));
    for (auto it = before_.begin(); it != before_.end(); ++it) before.insert(it.key(), double(it.value()));
    for (auto it = typed_.begin(); it != typed_.end(); ++it) typed.insert(it.key(), double(it.value()));
    const QJsonObject root{{"version", 1}, {"game", "gta6"}, {"done", done}, {"before", before}, {"goals", typed},
        {"view", QJsonObject{{"category", category_}, {"tab", tab_}, {"hideDone", hideDone_}, {"open", open_},
                             {"current", current_ >= 0 ? items_[size_t(current_)].id : QString()}}}};
    QDir().mkpath(QFileInfo(progressFile_).path());
    QSaveFile file(progressFile_);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(root).toJson()) < 0 || !file.commit()) {
        log::warn("companion", std::format("progress not saved: {}", file.errorString().toStdString()));
        return false;
    }
    dirty_ = false;
    return true;
}

void CompanionModel::touched() {
    ++revision_;
    dirty_ = true;
    saveTimer_.start();
}

// --- list model ---------------------------------------------------------------

int CompanionModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(rows_.size()); }

QHash<int, QByteArray> CompanionModel::roleNames() const {
    return {{HeaderRole, "header"}, {IdRole, "itemId"}, {TitleRole, "title"},
            {DoneRole, "done"}, {CurrentRole, "isCurrent"}, {LeftRole, "remaining"}};
}

QVariant CompanionModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= int(rows_.size())) return {};
    const auto& row = rows_[size_t(index.row())];
    const bool header = row.item < 0;
    switch (role) {
    case HeaderRole: return header;
    case IdRole: return header ? QString() : items_[size_t(row.item)].id;
    case Qt::DisplayRole:
    case TitleRole: return header ? row.area : items_[size_t(row.item)].title;
    case DoneRole: return !header && done_.contains(items_[size_t(row.item)].id);
    case CurrentRole: return !header && row.item == current_;
    case LeftRole: return row.left;
    default: return {};
    }
}

void CompanionModel::rebuildRows() {
    beginResetModel();
    rows_.clear();
    int header = -1;
    for (int i = 0; i < int(items_.size()); ++i) {
        const auto& item = items_[size_t(i)];
        if (item.category != category_) continue;
        const bool done = done_.contains(item.id);
        if (hideDone_ && done) continue;
        if (header < 0 || rows_[size_t(header)].area != item.area) {
            header = int(rows_.size());
            rows_.push_back({-1, item.area, 0});
        }
        if (!done) ++rows_[size_t(header)].left;
        rows_.push_back({i, item.area, 0});
    }
    endResetModel();
}

void CompanionModel::refreshAreaCounts() {
    for (size_t h = 0; h < rows_.size();) {
        int left = 0;
        size_t i = h + 1;
        for (; i < rows_.size() && rows_[i].item >= 0; ++i)
            left += !done_.contains(items_[size_t(rows_[i].item)].id);
        if (rows_[h].left != left) {
            rows_[h].left = left;
            emit dataChanged(index(int(h)), index(int(h)), {LeftRole});
        }
        h = i;
    }
}

int CompanionModel::currentRow() const {
    for (size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].item >= 0 && rows_[i].item == current_) return int(i);
    return -1;
}

// --- view state ----------------------------------------------------------------

void CompanionModel::setOpen(bool open) {
    if (open == open_ || !ready()) return;
    open_ = open;
    touched();
    emit openChanged();
}

void CompanionModel::setTab(const QString& tab) {
    if (tab == tab_ || (tab != "list" && tab != "map" && tab != "goals")) return;
    tab_ = tab;
    touched();
    emit tabChanged();
}

void CompanionModel::setCategory(const QString& category) {
    if (category == category_ || firstLeft(category) < 0) return;
    category_ = category;
    current_ = firstLeft(category);
    rebuildRows();
    touched();
    emit categoryChanged();
    emit currentChanged();
    emit pinsChanged();
}

void CompanionModel::setHideDone(bool hide) {
    if (hide == hideDone_) return;
    hideDone_ = hide;
    rebuildRows();
    touched();
    emit hideDoneChanged();
    emit currentChanged();   // its row moved
}

int CompanionModel::firstLeft(const QString& category) const {
    int first = -1;
    for (int i = 0; i < int(items_.size()); ++i) {
        if (items_[size_t(i)].category != category) continue;
        if (!done_.contains(items_[size_t(i)].id)) return i;
        if (first < 0) first = i;
    }
    return first;
}

int CompanionModel::nextLeft(int from) const {
    const int count = int(items_.size());
    for (int step = 1; step < count; ++step) {
        const int i = (from + step) % count;
        const auto& item = items_[size_t(i)];
        if (item.category == category_ && !done_.contains(item.id)) return i;
    }
    return from;
}

void CompanionModel::setCurrent(int item) {
    if (item < 0 || item == current_) return;
    const int before = currentRow();
    current_ = item;
    const int after = currentRow();
    if (before >= 0) emit dataChanged(index(before), index(before), {CurrentRole});
    if (after >= 0) emit dataChanged(index(after), index(after), {CurrentRole});
    touched();
    emit currentChanged();
}

QVariantMap CompanionModel::current() const {
    if (current_ < 0) return {};
    const auto& item = items_[size_t(current_)];
    return {{"id", item.id}, {"kind", item.kind}, {"area", item.area}, {"title", item.title}, {"how", item.how},
            {"need", item.need}, {"x", item.x}, {"y", item.y}, {"done", done_.contains(item.id)}};
}

QVariantList CompanionModel::pins() const {
    QVariantList out;
    for (const auto& item : items_)
        if (item.category == category_)
            out.push_back(QVariantMap{{"id", item.id}, {"x", item.x}, {"y", item.y}, {"done", done_.contains(item.id)}});
    return out;
}

// --- progress --------------------------------------------------------------------

int CompanionModel::ticked(const QString& category) const { return ticked_.value(category); }

void CompanionModel::setDone(int i, bool done) {
    const auto& item = items_[size_t(i)];
    if (done == done_.contains(item.id)) return;
    if (done) done_.insert(item.id, QDateTime::currentSecsSinceEpoch());
    else done_.remove(item.id);
    ticked_[item.category] += done ? 1 : -1;
    if (hideDone_) {
        rebuildRows();
    } else {
        for (size_t r = 0; r < rows_.size(); ++r)
            if (rows_[r].item == i) { emit dataChanged(index(int(r)), index(int(r)), {DoneRole}); break; }
        refreshAreaCounts();
    }
    touched();
    emit progressChanged();
    if (item.category == category_) emit pinsChanged();
    if (i == current_ || hideDone_) emit currentChanged();
}

bool CompanionModel::toggle(const QString& id) {
    const int i = index_.value(id, -1);
    if (i < 0) return false;
    setDone(i, !done_.contains(id));
    return true;
}

bool CompanionModel::select(const QString& id) {
    const int i = index_.value(id, -1);
    if (i < 0) return false;
    if (items_[size_t(i)].category != category_) setCategory(items_[size_t(i)].category);
    setCurrent(i);
    return true;
}

void CompanionModel::gotIt() {
    if (current_ < 0) return;
    const int i = current_;
    if (done_.contains(items_[size_t(i)].id)) { setDone(i, false); return; }
    setDone(i, true);
    setCurrent(nextLeft(i));
}

void CompanionModel::collectCurrent() {
    if (current_ < 0) return;
    const auto item = items_[size_t(current_)];
    if (done_.contains(item.id)) { skip(); return; }
    gotIt();
    emit collected(item.title, item.kind);
}

void CompanionModel::skip() {
    if (current_ >= 0) setCurrent(nextLeft(current_));
}

qint64 CompanionModel::goalValue(int goal) const {
    const auto& g = kGoals[goal];
    const QString category = QString::fromLatin1(g.category);
    if (!category.isEmpty()) return before_.value(category) + ticked(category);
    return typed_.value(QString::fromLatin1(g.id));
}

bool CompanionModel::setGoal(const QString& id, double value) {
    for (int g = 0; g < int(std::size(kGoals)); ++g) {
        if (id != QLatin1String(kGoals[g].id)) continue;
        const qint64 number = clampTyped(value);
        const QString category = QString::fromLatin1(kGoals[g].category);
        if (!category.isEmpty()) before_[category] = std::max<qint64>(0, number - ticked(category));
        else typed_[id] = number;
        touched();
        emit progressChanged();
        return true;
    }
    return false;
}

QVariantList CompanionModel::categories() const {
    QVariantList out;
    for (const auto& c : categories_)
        out.push_back(QVariantMap{{"id", c.id}, {"name", c.name}, {"single", c.single}, {"need", c.need},
                                  {"have", before_.value(c.id) + ticked(c.id)}});
    return out;
}

QVariantList CompanionModel::goalGroups() const {
    QVariantList out;
    for (int group = 0; group < int(kGroups.size()); ++group) {
        QVariantList rows;
        for (int g = 0; g < int(std::size(kGoals)); ++g)
            if (kGoals[g].group == group)
                rows.push_back(QVariantMap{{"id", kGoals[g].id}, {"name", kGoals[g].name}, {"need", kGoals[g].need},
                                           {"unit", kGoals[g].unit}, {"have", goalValue(g)}});
        out.push_back(QVariantMap{{"name", kGroups[size_t(group)]}, {"rows", rows}});
    }
    return out;
}

int CompanionModel::goalsDone() const {
    int done = 0;
    for (int g = 0; g < int(std::size(kGoals)); ++g) done += goalValue(g) >= kGoals[g].need;
    return done;
}
int CompanionModel::goalsAll() const { return int(std::size(kGoals)); }

// --- phone page --------------------------------------------------------------------

QJsonObject CompanionModel::state() const {
    QJsonArray done;
    for (const auto& item : items_)
        if (done_.contains(item.id)) done.append(item.id);
    return {{"revision", double(revision_)}, {"done", done},
            {"category", category_}, {"current", current_ >= 0 ? items_[size_t(current_)].id : QString()},
            {"categories", QJsonArray::fromVariantList(categories())},
            {"goals", QJsonArray::fromVariantList(goalGroups())},
            {"goalsDone", goalsDone()}, {"goalsAll", goalsAll()}};
}

bool CompanionModel::apply(const QJsonObject& change) {
    const auto action = change["action"].toString();
    const auto id = change["id"].toString();
    if (action == "tick") {
        const int i = index_.value(id, -1);
        if (i < 0 || !change["done"].isBool()) return false;
        const bool done = change["done"].toBool(), wasCurrent = i == current_;
        setDone(i, done);
        if (done && wasCurrent) setCurrent(nextLeft(i));
        return true;
    }
    if (action == "select") return select(id);
    if (action == "goal") return change["value"].isDouble() && setGoal(id, change["value"].toDouble());
    return false;
}

} // namespace veyra::ui
