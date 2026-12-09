// Description numbers between games (MiusPlayer xlate.cpp, 0BSD, VampyrCat).
//
// The engine names an ammunition, weapon or equipment description by the number the object manager gave it when it was
// registered. Two games of one skirmish register everything in the same order, so the numbers agree; two games of one
// operation battle do not (MiusPlayer saw 1432 of 2697 descriptions under other numbers in Saur-Mogila). A shot sent with
// the host's numbers would then be fired with the wrong ammunition, or refused.
//
// So the host sends its table - number and a fingerprint of the contents, per description - and each joining game
// matches it with its own: the game registers its things in runs (everything one kind of unit needs, then the next),
// the runs in another order, inside a run the same order. A fingerprint found exactly once in each table is an anchor;
// the rest are placed by their distance from the nearest anchor before them, failing that the one after.
// (A fingerprint alone does not do: about half the descriptions hold values in their first bytes that differ by game.)
#pragma once
#include "../net/serialize.h"
#include "../game/world.h"
#include <unordered_map>
#include <vector>

namespace fl {

static const u32 kMaxDescriptions = 60000;

struct DescTableMsg {
    u32 generation = 0;              // the host's count when it was read (a newer table replaces an older one)
    std::vector<DescEntry> entries;  // sorted by number
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(generation));
        u32 n = (u32)entries.size();
        FL_SER(s.uint(n, 0, kMaxDescriptions));
        if (S::reading) entries.resize(n);
        u32 prev = 0;
        for (auto &e : entries) {
            u32 gap = S::writing ? e.id - prev : 0;          // numbers ascend: a gap of 1 is one byte
            FL_SER(s.varuint(gap));
            if (S::reading) e.id = prev + gap;
            prev = e.id;
            FL_SER(s.u32_(e.fingerprint));
        }
        return true;
    }
};

struct MatchStats {
    u32 same = 0, moved = 0, lost = 0;      // the same number here, another number, not placed
    u32 anchors = 0, by_place = 0, by_place_alike = 0;
};

// theirs -> mine: the number here of each of their descriptions that could be placed
std::unordered_map<u32, u32> match_numbers(const std::vector<DescEntry> &theirs, const std::vector<DescEntry> &mine, MatchStats *stats = nullptr);

}  // namespace fl
