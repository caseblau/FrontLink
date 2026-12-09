// Battle statistics: what the lower part of the end screen shows - who hit whom, with what, who destroyed what
// (MiusPlayer stats.cpp; 0BSD, VampyrCat).
//
// The statistics object keeps a record per squad and per unit and is told of the battle through five routines: a hit
// (its record: the hit's own numbers), flags OR-ed into a record (84 bytes: what the hit did), two counters (one more of
// a kind), and a kill (the victim's record marked killed by the killer, the killer's listing the victim). Each game's own
// hits fed them, following what its own hit did to the unit: in a skirmish 9 of 43 records ended up different. So they
// are the host's: its game's calls go to every player, numbered, and a joining game makes none of its own and makes the
// host's instead. A player who joins (or comes back) gets those he has not had.
#pragma once
#include "event_codec.h"
#include "hits.h"
#include <vector>

namespace fl {

enum class StatKind : u8 { Hit = 3, Flags = 4, Count = 6, Kill = 7, Count2 = 8 };

static const size_t kStatFlagsSize = 0x54, kStatHitMax = 0xd0;

struct StatEvent {
    StatKind kind = StatKind::Count;
    u32 key = 0;                           // Flags, Count, Count2: the squad's or unit's number (the same in every game)
    u32 arg = 0;                           // Flags: the unit; Count, Count2, Kill: which; Hit: its number
    EntityKey killer = 0, victim = 0;      // Kill
    std::vector<u8> bytes;                 // Flags: the 84 bytes; Hit: its record, the description pointers zeroed
    u32 ammo = kNoDesc, desc2 = kNoDesc;   // Hit: the record's descriptions, by number
    PartRef part = PartRef::None;          // Hit: the part struck, of the victim (as hits.h)
    u32 part_index = 0, part_value = 0;

    template <class S> bool serialize(S &s)
    {
        u32 k = (u32)kind;
        FL_SER(s.uint(k, 3, 8));
        if (k == 5) return false;
        kind = (StatKind)k;
        switch (kind) {
        case StatKind::Hit: {
            u32 n = (u32)bytes.size();
            FL_SER(s.uint(n, 4, (u32)kStatHitMax));
            if (n % 4) return false;
            if (S::reading) bytes.resize(n);
            FL_SER(ser_sparse(s, bytes.data(), n));
            FL_SER(s.u32_(arg));
            FL_SER(s.u32_(ammo));
            FL_SER(s.u32_(desc2));
            u32 p = (u32)part;
            FL_SER(s.uint(p, 0, 2));
            part = (PartRef)p;
            if (part == PartRef::Index) {
                FL_SER(s.uint(part_index, 0, 4095));
                FL_SER(s.uint(part_value, 0, 0x3ff));
            } else if (part == PartRef::Raw) {
                FL_SER(s.u32_(part_value));
            }
            return true;
        }
        case StatKind::Flags:
            if (S::reading) bytes.resize(kStatFlagsSize);
            if (bytes.size() != kStatFlagsSize) return false;
            FL_SER(s.u32_(key));
            FL_SER(s.u32_(arg));
            return ser_sparse(s, bytes.data(), kStatFlagsSize);
        case StatKind::Kill:
            FL_SER(ser_key(s, killer));
            FL_SER(ser_key(s, victim));
            return s.uint(arg, 0, 255);
        default:
            FL_SER(s.u32_(key));
            return s.uint(arg, 0, 255);
        }
    }
};

static const u32 kMaxStatsPerMessage = 256;

// The host's events numbered first, first + 1, ...
struct StatsMsg {
    u32 first = 1;
    std::vector<StatEvent> events;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.varuint(first));
        u32 n = (u32)events.size();
        FL_SER(s.uint(n, 1, kMaxStatsPerMessage));
        if (S::reading) events.resize(n);
        for (StatEvent &e : events) FL_SER(e.serialize(s));
        return first != 0;
    }
};

enum class StatDone : u8 { Done, Missing, NotReady };

// A game's statistics object: the engine's (EngineStats) or a test's.
class IStatistics {
public:
    virtual ~IStatistics() {}
    virtual void taken(std::vector<StatEvent> &out) = 0;    // what this game's statistics were told since the last call
    virtual void follow(bool on) = 0;                       // on: this game's own events are dropped
    virtual StatDone apply(const StatEvent &e) = 0;         // (descriptions already in this game's numbers)
};

}  // namespace fl
