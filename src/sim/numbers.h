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
// (A fingerprint alone does not do: about half the descriptions hold values in their first bytes that differ by game.
//  On the builds of late 2026 nearly all do: 13 anchors for 5690 descriptions in an operation battle, so most shots and hits
//  named something else in the other game and were refused.)
// So the host also sends each description in pieces (MSG_DESC_WORDS), and match_words first finds the pieces that mean the
// same in both games: those that together pair up the most descriptions whose other pieces agree too.
#pragma once
#include "../net/serialize.h"
#include "../game/world.h"
#include <unordered_map>
#include <unordered_set>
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

// (more than this: not sent, the fingerprints have to do)
static const u32 kMaxDescWords = 20000;
static const u32 kDescWordsPerMessage = 2000;      // (about 100 KB at most: one message holds less than 300)

struct DescWordsMsg {
    u32 generation = 0;              // the table's they belong to
    u32 first = 0, total = 0;        // which of them these are
    std::vector<DescWords> entries;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(generation));
        u32 n = (u32)entries.size();
        FL_SER(s.uint(total, 1, kMaxDescWords));
        FL_SER(s.uint(first, 0, total - 1));
        FL_SER(s.uint(n, 1, kDescWordsPerMessage) && first + n <= total);
        if (S::reading) entries.resize(n);
        u32 prev = 0;
        for (auto &e : entries) {
            u32 gap = S::writing ? e.id - prev : 0, held = 0;
            FL_SER(s.varuint(gap));
            if (S::reading) e.id = prev + gap;
            prev = e.id;
            if (S::writing)
                for (int c = 0; c < kDescPieces; c++) held |= e.w[c] ? 1u << c : 0;
            FL_SER(s.bits(held, kDescPieces));
            for (int c = 0; c < kDescPieces; c++)
                if (held >> c & 1) FL_SER(s.uint(e.w[c], 1, 0xffff));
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
// the same from their pieces; pieces: which were used (a bit each)
std::unordered_map<u32, u32> match_words(const std::vector<DescWords> &theirs, const std::vector<DescWords> &mine, MatchStats *stats = nullptr,
                                         u32 *pieces = nullptr);
// Of a match, the host's numbers whose description here has the same contents in those pieces: it is the same thing, or one
// that looks just like it. (One placed only by its distance from others may be something else altogether.)
std::unordered_set<u32> same_contents(const std::unordered_map<u32, u32> &match, const std::vector<DescWords> &theirs,
                                      const std::vector<DescWords> &mine, u32 pieces);

}  // namespace fl
