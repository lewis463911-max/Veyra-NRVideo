#include "veyra/ui/CompanionModel.h"
#include "veyra/Log.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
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
constexpr qint64 kSameTickMs = 20'000;   // ticked by hand, then its counter appears: one pickup
constexpr qint64 kKeyGuardMs = 6'000;    // the key right after an automatic tick
constexpr int kShownMs = 15'000;
constexpr size_t kChoices = 6;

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
    {"gang", "Gang operations", 39, "g", "", 0},
    {"bank", "Bank jobs", 22, "", "", 0},
    {"payday", "Payday loan jobs", 7, "p", "", 0},
    {"smash", "Smash 'n' Grabs", 34, "b", "", 0},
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
    {"targets", "Bret's target decks", 15, "t", "", 2},
    {"range", "Shooting range gold medals", 42, "", "", 2},
    {"drones", "Drone time trials", 42, "d", "", 2},
    {"races", "Unique races won", 30, "r", "", 2},
    {"racegold", "Race challenge gold medals", 10, "", "", 2},
    {"hoops", "Basketball hoops", 90, "h", "", 2},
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
    pickupTimer_.setSingleShot(true);
    pickupTimer_.setInterval(kShownMs);
    connect(&pickupTimer_, &QTimer::timeout, this, &CompanionModel::dismissPickup);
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
        typeIndex_.insert(o["id"].toString(), int(categories_.size()));
        categories_.push_back({o["id"].toString(), o["name"].toString(), o["single"].toString(), o["need"].toInt(),
                               o["group"].toInt(), QColor(o["color"].toString())});
    }
    const auto list = root["items"].toArray();
    items_.reserve(size_t(list.size()));
    for (const auto& value : list) {
        const auto o = value.toObject();
        Item item{o["id"].toString(), o["c"].toString(), o["k"].toString(), o["a"].toString(),
                  o["t"].toString(), o["h"].toString(), o["n"].toString(), o["x"].toDouble(), o["y"].toDouble()};
        if (item.id.isEmpty() || index_.contains(item.id) || !typeIndex_.contains(item.category)) continue;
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
    // Goals that have a list of places since the second version of the panel: the number
    // typed before stays, now as the part collected without a tick.
    for (const auto& goal : kGoals)
        if (const QString id = QString::fromLatin1(goal.id); goal.category[0] && typed_.contains(id)) {
            const QString list = QString::fromLatin1(goal.category);
            if (!before_.contains(list)) before_.insert(list, typed_.value(id));
            typed_.remove(id);
        }
    autoTick_ = root["autoTick"].toBool(true);
    const auto counts = root["counts"].toObject();
    for (auto it = counts.begin(); it != counts.end(); ++it) reader_.counts().insert(it.key(), it.value().toInt());
    const auto view = root["view"].toObject();
    everything_ = view["everything"].toBool();
    wide_ = view["wide"].toBool();
    for (const auto& value : view["hidden"].toArray())
        if (typeIndex_.contains(value.toString())) hidden_.insert(value.toString());
    const auto category = view["category"].toString();
    if (typeIndex_.contains(category))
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
    QJsonObject counts;
    for (auto it = reader_.counts().begin(); it != reader_.counts().end(); ++it) counts.insert(it.key(), it.value());
    QJsonArray hidden;
    for (const auto& type : categories_)
        if (hidden_.contains(type.id)) hidden.append(type.id);
    const QJsonObject root{{"version", 1}, {"game", "gta6"}, {"done", done}, {"before", before}, {"goals", typed},
        {"autoTick", autoTick_}, {"counts", counts},
        {"view", QJsonObject{{"category", category_}, {"tab", tab_}, {"hideDone", hideDone_}, {"open", open_},
                             {"everything", everything_}, {"wide", wide_}, {"hidden", hidden},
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
    return entry(current_);
}

QVariantMap CompanionModel::entry(int i) const {
    if (i < 0 || i >= int(items_.size())) return {};
    const auto& item = items_[size_t(i)];
    return {{"id", item.id}, {"kind", item.kind}, {"area", item.area}, {"title", item.title}, {"how", item.how},
            {"need", item.need}, {"x", item.x}, {"y", item.y}, {"done", done_.contains(item.id)},
            {"color", categories_[size_t(typeIndex_.value(item.category))].color}};
}

std::vector<CompanionModel::Pin> CompanionModel::pins() const {
    std::vector<Pin> out;
    for (int i = 0; i < int(items_.size()); ++i) {
        const auto& item = items_[size_t(i)];
        if (everything_ ? hidden_.contains(item.category) && i != current_ : item.category != category_) continue;
        out.push_back({i, item.x, item.y, typeIndex_.value(item.category), done_.contains(item.id)});
    }
    return out;
}

void CompanionModel::setEverything(bool everything) {
    if (everything == everything_ || !ready()) return;
    everything_ = everything;
    // The Collect tab has a button for the eight lists only.
    if (!everything && categories_[size_t(typeIndex_.value(category_))].group != 0) setCategory(categories_.front().id);
    touched();
    emit legendChanged();
    emit pinsChanged();
}

void CompanionModel::setWide(bool wide) {
    if (wide == wide_) return;
    wide_ = wide;
    touched();
    emit wideChanged();
}

QVariantList CompanionModel::legend() const {
    constexpr const char* names[] = {"Collectibles", "Activities", "Extras"};
    QVariantList out;
    for (int group = 0; group < int(std::size(names)); ++group) {
        QVariantList types;
        bool shown = false;
        for (const auto& type : categories_) {
            if (type.group != group) continue;
            const bool on = !hidden_.contains(type.id);
            shown |= on;
            types.push_back(QVariantMap{{"id", type.id}, {"name", type.name}, {"color", type.color}, {"on", on}});
        }
        out.push_back(QVariantMap{{"name", names[group]}, {"group", group}, {"on", shown}, {"types", types}});
    }
    return out;
}

void CompanionModel::toggleType(const QString& type) {
    if (!typeIndex_.contains(type)) return;
    if (!hidden_.remove(type)) hidden_.insert(type);
    touched();
    emit legendChanged();
    emit pinsChanged();
}

void CompanionModel::toggleGroup(int group) {
    const bool shown = std::any_of(categories_.begin(), categories_.end(),
        [&](const Type& type) { return type.group == group && !hidden_.contains(type.id); });
    for (const auto& type : categories_) {
        if (type.group != group) continue;
        if (shown) hidden_.insert(type.id);
        else hidden_.remove(type.id);
    }
    touched();
    emit legendChanged();
    emit pinsChanged();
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
    if (everything_ || item.category == category_) emit pinsChanged();
    if (i == current_ || hideDone_) emit currentChanged();
}

bool CompanionModel::toggle(const QString& id) {
    const int i = index_.value(id, -1);
    if (i < 0) return false;
    setDone(i, !done_.contains(id));
    if (done_.contains(id)) manualTick(i);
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
    manualTick(i);
    setCurrent(nextLeft(i));
}

void CompanionModel::collectCurrent() {
    if (current_ < 0) return;
    if (screenMs_ - tickedMs_ < kKeyGuardMs && !pickups_.empty() && pickups_.front().item >= 0
        && items_[size_t(pickups_.front().item)].kind == items_[size_t(current_)].kind) {
        emit notice(QStringLiteral("Already ticked: ") + items_[size_t(pickups_.front().item)].title);
        return;
    }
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
        if (c.group == 0)
            out.push_back(QVariantMap{{"id", c.id}, {"name", c.name}, {"single", c.single}, {"need", c.need}, {"color", c.color},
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

// --- pickups read from the picture ---------------------------------------------------

namespace {
// How well a line of the picture names an entry, 0..1: shared words, weighed towards the
// entry's own ones. The list adds remarks in brackets that the game does not show.
double names(const QString& line, const QString& title) {
    static const QRegularExpression remark(QStringLiteral(R"(\s*\([^)]*\))"));
    const auto wanted = CompanionPickup::plain(QString(title).remove(remark)).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    auto have = CompanionPickup::plain(line).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (wanted.isEmpty() || have.isEmpty()) return 0;
    const auto count = have.size();
    int shared = 0, letters = 0;
    for (const auto& word : wanted) {
        const auto hit = std::find_if(have.begin(), have.end(), [&](const QString& h) {
            return h == word || (word.size() >= 5 && CompanionPickup::similarity(h, word) >= 0.79);
        });
        if (hit == have.end()) continue;
        have.erase(hit);
        ++shared;
        letters += int(word.size());
    }
    return letters < 5 ? 0 : 0.7 * shared / double(wanted.size()) + 0.3 * shared / double(count);
}
} // namespace

void CompanionModel::setAutoTick(bool on) {
    if (on == autoTick_) return;
    autoTick_ = on;
    if (!on) { reader_.reset(); pickups_.clear(); emit pickupChanged(); }
    touched();
    emit autoTickChanged();
}

std::vector<int> CompanionModel::leftOf(const CompanionPickup::Rule& rule) const {
    const auto kinds = QString::fromUtf8(rule.kinds).split(QLatin1Char('|'));
    const QString category = QString::fromLatin1(rule.category), place = QString::fromUtf8(rule.place);
    std::vector<int> out;
    for (int i = 0; i < int(items_.size()); ++i) {
        const auto& item = items_[size_t(i)];
        if (item.category == category && kinds.contains(item.kind) && !done_.contains(item.id)
            && (place.isEmpty() || item.title.contains(place))) out.push_back(i);
    }
    return out;
}

void CompanionModel::orderByDistance(std::vector<int>& items) const {
    const int from = lastPickup_ >= 0 ? lastPickup_ : current_;
    if (from < 0) return;
    const auto away = [&](int i) {
        return std::hypot(items_[size_t(i)].x - items_[size_t(from)].x, items_[size_t(i)].y - items_[size_t(from)].y);
    };
    std::stable_sort(items.begin(), items.end(), [&](int a, int b) { return away(a) < away(b); });
}

void CompanionModel::takeGameCount(const CompanionPickup::Rule& rule) {
    if (!rule.goal[0]) return;
    if (const int count = reader_.counts().value(QString::fromUtf8(rule.label)); count > 0)
        setGoal(QString::fromLatin1(rule.goal), count);
}

// Ticked by hand: the counter of the same pickup must not tick another one, and a
// question about this kind is answered.
void CompanionModel::manualTick(int i) {
    const auto& item = items_[size_t(i)];
    lastPickup_ = i;
    if (!pickups_.empty() && pickups_.front().item < 0) {
        const auto& asked = pickups_.front();
        if (QString::fromUtf8(asked.rule->kinds).split(QLatin1Char('|')).contains(item.kind)) {
            takeGameCount(*asked.rule);
            dismissPickup();
            return;
        }
    }
    byHand_.insert(item.kind, screenMs_);
}

void CompanionModel::readScreen(const std::vector<CompanionPickup::Words>& passes, qint64 now) {
    if (!autoTick_ || !ready()) return;
    screenMs_ = now;
    const auto events = reader_.feed(passes, now);
    for (const auto& event : events) pickedUp(event, now);
    if (!events.empty()) touched();
}

void CompanionModel::pickedUp(const CompanionPickup::Event& event, qint64 now) {
    const auto& rule = *event.rule;
    const auto done = [&](const char* how, int item) {
        log::info("companion", std::format("pickup \"{}\" {}/{} {} {}", rule.label, event.count, rule.total, how,
            item >= 0 ? items_[size_t(item)].id.toStdString() : std::string("-")));
    };
    if (!event.pickup) {
        // The Progress menu: take over the number, never downwards.
        const QString category = QString::fromLatin1(rule.category);
        if (rule.goal[0] && event.count > before_.value(category) + ticked(category)) takeGameCount(rule);
        done("number only", -1);
        return;
    }
    const auto kinds = QString::fromUtf8(rule.kinds).split(QLatin1Char('|'));
    for (const auto& kind : kinds) {
        const auto hand = byHand_.constFind(kind);
        if (hand == byHand_.constEnd() || now - *hand > kSameTickMs) continue;
        byHand_.erase(hand);
        takeGameCount(rule);
        done("ticked by hand", -1);
        return;
    }
    auto left = leftOf(rule);
    if (left.empty()) { takeGameCount(rule); done("nothing left", -1); return; }

    // The item's own name in the notice decides; then the entry that is selected.
    std::vector<std::pair<double, int>> named;
    for (const int i : left) {
        double best = 0;
        for (const auto& line : event.names) best = std::max(best, names(line, items_[size_t(i)].title));
        if (best >= 0.6) named.emplace_back(best, i);
    }
    if (!named.empty()) {
        const double best = std::max_element(named.begin(), named.end())->first;
        std::erase_if(named, [&](const auto& n) { return n.first < best - 0.05; });
        left.clear();
        for (const auto& n : named) left.push_back(n.second);
    }
    Pickup pickup{&rule, event.count};
    if (left.size() == 1) pickup.item = left.front();
    else if (std::find(left.begin(), left.end(), current_) != left.end()) pickup.item = current_;
    if (pickup.item >= 0) {
        const int i = pickup.item;
        setDone(i, true);
        if (i == current_) setCurrent(nextLeft(i));
        lastPickup_ = i;
        tickedMs_ = now;
        takeGameCount(rule);
        done("ticked", i);
        if (!open_) emit notice(QStringLiteral("Ticked: ") + items_[size_t(i)].title);
    } else {
        orderByDistance(left);
        if (left.size() > kChoices) left.resize(kChoices);
        pickup.choices = std::move(left);
        takeGameCount(rule);
        done("asks which", -1);
        if (!open_) emit notice(items_[size_t(pickup.choices.front())].kind + QStringLiteral(" found. Open the companion to pick which one."));
    }
    show(std::move(pickup));
}

void CompanionModel::show(Pickup pickup) {
    // A question stays until it is answered; a tick makes room for whatever comes next.
    if (!pickups_.empty() && pickups_.front().item >= 0) pickups_.erase(pickups_.begin());
    if (pickup.item >= 0) pickups_.insert(pickups_.begin(), std::move(pickup));
    else if (pickups_.size() < 20) pickups_.push_back(std::move(pickup));
    if (pickups_.front().item >= 0) pickupTimer_.start();
    else pickupTimer_.stop();
    emit pickupChanged();
}

QVariantMap CompanionModel::pickup() const {
    if (pickups_.empty()) return {};
    const auto& p = pickups_.front();
    if (p.item >= 0) {
        const auto& item = items_[size_t(p.item)];
        return {{"state", "ticked"}, {"title", item.title}, {"kind", item.kind}, {"count", p.count}};
    }
    QVariantList choices;
    for (const int i : p.choices)
        if (const auto& item = items_[size_t(i)]; !done_.contains(item.id))
            choices.push_back(QVariantMap{{"id", item.id}, {"title", item.title}, {"area", item.area}});
    return {{"state", "ask"}, {"kind", items_[size_t(p.choices.front())].kind}, {"count", p.count}, {"choices", choices}};
}

void CompanionModel::undoPickup() {
    if (pickups_.empty() || pickups_.front().item < 0) return;
    auto pickup = pickups_.front();
    const int wrong = std::exchange(pickup.item, -1);
    pickups_.erase(pickups_.begin());
    setDone(wrong, false);
    takeGameCount(*pickup.rule);
    pickup.choices = leftOf(*pickup.rule);
    std::erase(pickup.choices, wrong);
    orderByDistance(pickup.choices);
    if (pickup.choices.size() > kChoices) pickup.choices.resize(kChoices);
    tickedMs_ = -1'000'000;
    pickupTimer_.stop();
    if (!pickup.choices.empty()) pickups_.insert(pickups_.begin(), std::move(pickup));
    emit pickupChanged();
}

void CompanionModel::choosePickup(const QString& id) {
    const int i = index_.value(id, -1);
    if (i < 0 || pickups_.empty() || pickups_.front().item >= 0) return;
    const auto* rule = pickups_.front().rule;
    setDone(i, true);
    if (i == current_) setCurrent(nextLeft(i));
    lastPickup_ = i;
    takeGameCount(*rule);
    dismissPickup();
}

void CompanionModel::dismissPickup() {
    pickupTimer_.stop();
    if (pickups_.empty()) return;
    pickups_.erase(pickups_.begin());
    emit pickupChanged();
}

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
        if (done) manualTick(i);
        if (done && wasCurrent) setCurrent(nextLeft(i));
        return true;
    }
    if (action == "select") return select(id);
    if (action == "goal") return change["value"].isDouble() && setGoal(id, change["value"].toDouble());
    return false;
}

} // namespace veyra::ui
