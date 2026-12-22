#include "veyra/ui/CompanionPickup.h"
#include "veyra/Log.h"

#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace veyra::ui {
namespace {
using Rule = CompanionPickup::Rule;
constexpr double kAlike = 0.82;          // OCR may miss a letter or two of a label
constexpr qint64 kMessageGoneMs = 3000;  // a message is a new one after this long without it
constexpr int kCardSet = -1;             // card sets have 12, 24 or 36 cards

// Wording from fan guides, December 2026 (docs/GTA6_COMPANION_2026-12-22.md).
constexpr Rule kRules[] = {
    {"Cocaine Flamingos", 125, "f", "Cocaine flamingo", "", "flamingos"},
    {"Magazines, Books & Comics", 27, "m", "Magazine|Comic", "", "magazines"},
    {"Underwater Discoveries", 33, "u", "Underwater discovery", "", "underwater"},
    {"Ahol Street Art", 112, "a", "Ahol street art"},
    {"Luxury Watches", 34, "s", "Luxury watch"},
    {"Magazine Tattoos", 17, "s", "Tattoo magazine"},
    {"WAiNK Landmarks", 31, "w", "WAiNK landmark"},
    {"WAiNK Curiosities", 35, "w", "WAiNK curiosity"},
    {"WAiNK Sculptures", 23, "w", "WAiNK sculpture"},
    {"Stunt Jumps", 130, "j", "Stunt jump"},
    {"Knife Flights", 40, "j", "Knife flight"},
    {"Base Jumps", 25, "j", "BASE jump"},
    {"Variants", 130, "x", "Unique weapon"},
    {"N.S. de la Noche", 7, "o", "Treasure", "Nuestra Señora de la Noche"},
    {"Vice City Narcos", kCardSet, "c", "Vice City Narcos card"},
    {"Los Santos Pounders", kCardSet, "c", "Los Santos Pounders card"},
    {"The Legends of Ratface", kCardSet, "c", "Legends Of Ratface card"},
    {"Los Santos Corkers", kCardSet, "c", "Los Santos Corkers card"},
    {"Vice City Manatees", kCardSet, "c", "Vice City Manatees card"},
    {"Vice City Flamingos", kCardSet, "c", "Vice City Flamingos card"},
    {"Delights Dancers", kCardSet, "c", "Delights card"},
    {"NINE1NINE Dancers", kCardSet, "c", "Nine1nine card|Nine1Nine card"},
    {"Los Santos Panic", kCardSet, "c", "Los Santos Panic card"},
    {"Jack of Hearts Dancers", kCardSet, "c", "Jack Of Hearts card|Jack of Hearts card"},
    {"Right Wing: America's Hero", kCardSet, "c", "Right Wing card"},
    {"ED Comics Universe", kCardSet, "c", "Ed Comics card"},
    {"America's Next Top Hooker", kCardSet, "c", "Americas Next Top Hooker card"},
    {"Backyard Wrestling", kCardSet, "c", "Backyard Wrestling card"},
    {"Vice City Club de Fútbol", kCardSet, "c", "Vice City Club De Futbol card"},
    {"Liberty City Penetrators", kCardSet, "c", "Liberty City Penetrators card"},
    {"Liberty City Wrath", kCardSet, "c", "Liberty City Wrath card"},
    {"Liberty City Swingers", kCardSet, "c", "Liberty City Swingers card"},
    {"Under the Bridge complete", 0, "j", "Under the bridge"},
    {"Knife Flight complete", 0, "j", "Knife flight"},
    {"Base Jump complete", 0, "j", "BASE jump"},
};

bool totalFits(const Rule& rule, int total) {
    return rule.total == kCardSet ? total == 12 || total == 24 || total == 36 : rule.total == total;
}

struct Row { QStringList words; QString text; double x = 0, y = 0, h = 0; };

// The words as rows of the picture, whatever lines the OCR made of them: a counter is
// often set apart from its label.
std::vector<Row> rowsOf(const CompanionPickup::Words& words) {
    std::vector<const engine::screentext::Word*> order;
    for (const auto& w : words) order.push_back(&w);
    const auto middle = [](const auto* w) { return w->rect.y + w->rect.h / 2.0; };
    std::stable_sort(order.begin(), order.end(), [&](auto* a, auto* b) { return middle(a) < middle(b); });
    std::vector<std::vector<const engine::screentext::Word*>> groups;
    for (const auto* w : order) {
        auto* row = groups.empty() ? nullptr : &groups.back();
        if (row && std::abs(middle(row->front()) - middle(w)) < 0.5 * std::max<double>(row->front()->rect.h, w->rect.h)) row->push_back(w);
        else groups.push_back({w});
    }
    std::vector<Row> rows;
    for (auto& group : groups) {
        std::sort(group.begin(), group.end(), [](auto* a, auto* b) { return a->rect.x < b->rect.x; });
        Row row;
        row.x = group.front()->rect.x;
        row.y = group.front()->rect.y;
        for (const auto* w : group) {
            row.h = std::max<double>(row.h, w->rect.h);
            row.words += QString::fromStdWString(w->text).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        }
        row.text = row.words.join(QLatin1Char(' '));
        rows.push_back(std::move(row));
    }
    return rows;
}

int digits(QString text) {
    text.replace(QRegularExpression("[Oo]"), "0").replace(QRegularExpression("[Il|]"), "1");
    return text.toInt();
}

// How well the end of `text` spells `label`: there may be scenery read as words before it.
double endsLike(const QString& text, const QString& label) {
    const auto words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    double best = 0;
    for (qsizetype from = std::max<qsizetype>(0, words.size() - 7); from < words.size(); ++from)
        best = std::max(best, CompanionPickup::similarity(words.mid(from).join(QLatin1Char(' ')), label));
    // Only its end was read, over a bright picture; the total still has to fit.
    const QString end = CompanionPickup::plain(text).section(QLatin1Char(' '), -1);
    if (end.size() >= 5 && CompanionPickup::plain(label).endsWith(end)) best = std::max(best, 0.83);
    return best;
}
} // namespace

QString CompanionPickup::plain(const QString& text) {
    QString out;
    for (const QChar c : text.normalized(QString::NormalizationForm_KD))
        if (c.isLetterOrNumber()) out += c.toLower();
        else if (!c.isMark() && !out.isEmpty() && !out.endsWith(QLatin1Char(' ')) && c != QLatin1Char('\'') && c != QChar(0x2019)) out += QLatin1Char(' ');
    return out.trimmed();
}

double CompanionPickup::similarity(const QString& first, const QString& second) {
    const QString a = plain(first).remove(QLatin1Char(' ')), b = plain(second).remove(QLatin1Char(' '));
    const qsizetype longest = std::max(a.size(), b.size());
    if (a.isEmpty() || b.isEmpty() || std::abs(a.size() - b.size()) > longest / 3) return 0;
    std::vector<qsizetype> row(size_t(b.size()) + 1);
    for (size_t j = 0; j < row.size(); ++j) row[j] = qsizetype(j);
    for (qsizetype i = 1; i <= a.size(); ++i) {
        qsizetype corner = std::exchange(row[0], i);
        for (qsizetype j = 1; j <= b.size(); ++j)
            corner = std::exchange(row[size_t(j)], std::min({row[size_t(j)] + 1, row[size_t(j) - 1] + 1,
                                                             corner + (a[i - 1] != b[j - 1])}));
    }
    return 1.0 - double(row.back()) / double(longest);
}

std::vector<CompanionPickup::Seen> CompanionPickup::read(const Words& words) {
    static const QRegularExpression counter(
        QStringLiteral(R"((?:^|(?<=\s))([0-9OoIl|]{1,3})\s*(?:[)\],.]?\s*/{1,3}|\bof\b)\s*([0-9OoIl|]{1,3})(?=$|[^0-9A-Za-z]))"));
    static const QRegularExpression menuWord(QStringLiteral(R"(\b(found|scanned|made|completed|discovered|sold)\s*$)"),
                                             QRegularExpression::CaseInsensitiveOption);
    const auto rows = rowsOf(words);
    std::vector<Seen> out;
    for (size_t r = 0; r < rows.size(); ++r) {
        const auto& row = rows[r];
        // Lines close to this one, the nearest first, without the signs around a name.
        const auto around = [&] {
            std::vector<std::pair<double, QString>> lines;
            for (size_t o = 0; o < rows.size(); ++o) {
                const double away = std::abs(rows[o].y - row.y) / std::max(1.0, row.h);
                if (o != r && away < 5 && !counter.match(rows[o].text).hasMatch()) lines.emplace_back(away, rows[o].text);
            }
            std::stable_sort(lines.begin(), lines.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            QStringList names;
            for (const auto& line : lines) names += line.second;
            return names;
        };
        if (row.words.size() >= 3)
            for (const auto& rule : kRules)
                if (!rule.total && endsLike(row.text, QString::fromUtf8(rule.label)) >= 0.86) out.push_back({&rule, 0, false, around()});
        const auto match = counter.match(row.text);
        if (!match.hasMatch()) continue;
        const int count = digits(match.captured(1)), total = digits(match.captured(2));
        if (total < 1 || count > total) continue;
        QString label = row.text.left(match.capturedStart()).trimmed();
        if (plain(label).size() < 3 && r > 0 && row.y - rows[r - 1].y < 3 * row.h) label = rows[r - 1].text;
        const bool menu = menuWord.match(label).hasMatch();
        if (menu) label.remove(menuWord);
        const Rule* best = nullptr;
        double alike = kAlike;
        bool tied = false;      // "... Dancers" ends three card sets
        for (const auto& rule : kRules)
            if (rule.total && totalFits(rule, total))
                if (const double s = endsLike(label, QString::fromUtf8(rule.label)); best ? s > alike : s >= alike) { alike = s; best = &rule; tied = false; }
                else if (best && s == alike) tied = true;
        if (best && !tied) out.push_back({best, count, menu, around()});
        else if (reported_.size() < 60 && plain(label).size() >= 4) {
            // A counter with other words than expected: the log says which, so it can be added.
            const QString text = label.right(60) + QStringLiteral(" / ") + QString::number(total);
            if (!reported_.contains(text)) {
                reported_ += text;
                log::info("companion", std::format("unknown counter \"{}\"", text.toStdString()));
            }
        }
    }
    return out;
}

std::vector<CompanionPickup::Event> CompanionPickup::feed(const std::vector<Words>& passes, qint64 now) {
    std::vector<std::vector<Seen>> readings;
    for (const auto& words : passes) readings.push_back(read(words));
    // A counter counts once it was read alike twice: in both passes, or in two readings.
    std::vector<Seen> all, sure;
    const auto same = [](const Seen& a, const Seen& b) { return a.rule == b.rule && a.count == b.count; };
    QHash<QString, int> messages;
    for (const auto& reading : readings) {
        QHash<QString, int> here;
        for (const auto& seen : reading) {
            if (!seen.rule->total) { ++here[QString::fromUtf8(seen.rule->label)]; }
            const auto twin = std::find_if(all.begin(), all.end(), [&](const Seen& o) { return same(o, seen); });
            if (twin == all.end()) { all.push_back(seen); continue; }
            twin->names += seen.names;
            twin->menu |= seen.menu;
            if (seen.rule->total && std::none_of(sure.begin(), sure.end(), [&](const Seen& o) { return same(o, seen); })) sure.push_back(seen);
        }
        for (auto it = here.begin(); it != here.end(); ++it) messages[it.key()] = std::max(messages.value(it.key()), it.value());
    }
    for (const auto& seen : all)
        if (seen.rule->total && std::none_of(sure.begin(), sure.end(), [&](const Seen& o) { return same(o, seen); })
            && std::any_of(before_.begin(), before_.end(), [&](const Seen& o) { return same(o, seen); })) sure.push_back(seen);
    for (auto& seen : sure) seen = *std::find_if(all.begin(), all.end(), [&](const Seen& o) { return same(o, seen); });

    std::vector<Event> events;
    // Several counters at once are the Progress menu, not a pickup: only the numbers are news.
    QStringList labels;
    for (const auto& seen : all)
        if (seen.rule->total && !labels.contains(QString::fromUtf8(seen.rule->label))) labels += QString::fromUtf8(seen.rule->label);
    const bool menu = labels.size() > 1;
    for (const auto& seen : sure) {
        const QString key = QString::fromUtf8(seen.rule->label);
        const auto known = counts_.constFind(key);
        if (known != counts_.constEnd() && *known == seen.count) continue;
        const bool more = known == counts_.constEnd() ? seen.count > 0 : seen.count > *known;
        counts_.insert(key, seen.count);
        events.push_back({seen.rule, seen.count, more && !menu && !seen.menu, seen.names});
    }
    for (const auto& rule : kRules) {
        if (rule.total) continue;
        const QString key = QString::fromUtf8(rule.label);
        const int shown = std::min(messages.value(key), messagesBefore_.value(key));
        if (now - messageAt_.value(key, -kMessageGoneMs) >= kMessageGoneMs) messages_.remove(key);
        if (messages.contains(key)) messageAt_.insert(key, now);
        const auto seen = std::find_if(all.begin(), all.end(), [&](const Seen& o) { return o.rule == &rule; });
        for (int n = messages_.value(key); n < shown && seen != all.end(); ++n) events.push_back({&rule, 0, true, seen->names});
        messages_.insert(key, std::max(messages_.value(key), shown));
    }
    before_ = std::move(all);
    messagesBefore_ = std::move(messages);
    return events;
}

void CompanionPickup::reset() {
    before_.clear();
    messages_.clear();
    messagesBefore_.clear();
}

} // namespace veyra::ui
