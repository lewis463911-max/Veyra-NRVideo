#pragma once
// Pickup counters of GTA 6 read from the picture ("Cocaine Flamingos 71 / 125"): finds
// them among the words of a screen reading and says when one is new. No Qt object, no
// Windows: the words come from ScreenTextCapture (wordsOnly).
#include "veyra/engine/ScreenText.h"

#include <QHash>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <vector>

namespace veyra::ui {

class CompanionPickup {
public:
    using Words = std::vector<engine::screentext::Word>;
    // What the game writes and the entries of the location list it stands for.
    struct Rule {
        const char* label;       // before the count, or the whole message of a rule without one
        int total;               // 0: no count, the message itself is the pickup
        const char* category;
        const char* kinds;       // '|'-separated kinds of the list
        const char* place = "";  // the entry's title names this (treasure of one wreck)
        const char* goal = "";   // the 100 % goal whose whole number is this count
    };
    struct Event {
        const Rule* rule = nullptr;
        int count = 0;           // the game's number, 0 without one
        bool pickup = false;     // false: only the number is news (the Progress menu is open)
        QStringList names;       // lines around the counter; one may be the item's name
    };

    // One reading: the same picture, read once per preparation. Call for every reading.
    std::vector<Event> feed(const std::vector<Words>& passes, qint64 nowMs);
    // The last number seen for each label, kept with the progress.
    QHash<QString, int>& counts() { return counts_; }
    void reset();                // another picture source

    static double similarity(const QString& a, const QString& b);   // 0..1, letters and digits only
    static QString plain(const QString& text);                      // lower case, no accents or signs
private:
    struct Seen { const Rule* rule; int count; bool menu; QStringList names; };
    std::vector<Seen> read(const Words& words);

    QHash<QString, int> counts_;
    std::vector<Seen> before_;           // counters of the reading before
    QHash<QString, int> messages_;       // messages without a count: how many are on screen
    QHash<QString, int> messagesBefore_;
    QHash<QString, qint64> messageAt_;
    QStringList reported_;               // unknown counters already in the log
};

} // namespace veyra::ui
