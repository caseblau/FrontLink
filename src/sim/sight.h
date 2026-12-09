// What each player sees of the enemy (MiusPlayer sight.cpp; 0BSD, VampyrCat).
//
// Each game works out its own spotting: sight rays cast with a random generator of its own, through smoke each game makes
// with its own random numbers, on its own timing. A joining game's units stand where the host's do, yet its spotting
// agreed with the host's in 0 to 6% of samples during contact (the Mius Framework research): a player could see enemies
// his units on the host had not spotted, or miss the ones they fired at.
//
// So the host's spotting decides for everyone. The game's visibility manager builds, from the contacts of its player's
// side, a list of the enemies that side has spotted: {unit, level a, level b}. The host builds that list for each joining
// player's side (its own side in co-op, the other in versus) whenever its own manager rebuilds its lists, and sends it.
// The joining game puts it in place of its own side list. Everything after that - levels, states, what is drawn - is the
// game's own.
//
// MiusPlayer sent the whole list again every second in up to 32 unreliable parts, and a joining game used a list only once
// every part had arrived. Here each player gets, on the reliable channel, only what changed in his side's list since what
// he was sent. Levels go as the game keeps them (thousandths in a u16), so the joining game holds exactly the host's list.
#pragma once
#include "event_codec.h"
#include <vector>

namespace fl {

struct SightEntry {
    EntityKey unit = 0;
    u16 a = 0, b = 0;             // the side's highest levels for it, x1000 (0 and 0: no longer in the list)
    bool operator==(const SightEntry &o) const { return unit == o.unit && a == o.a && b == o.b; }
};

struct SightMsg {
    u32 list = 0;                 // the host's list number
    bool whole = false;           // the receiver drops what it holds first
    std::vector<SightEntry> entries;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.varuint(list));
        FL_SER(s.boolean(whole));
        u32 n = (u32)entries.size();
        FL_SER(s.uint(n, 0, 1024));
        if (S::reading) entries.resize(n);
        for (auto &e : entries) {
            FL_SER(ser_key(s, e.unit));
            if (key_kind(e.unit) != ENTITY_SOLDIER && key_kind(e.unit) != ENTITY_VEHICLE) return false;
            FL_SER(s.uint(e.a, 0, 65535));
            FL_SER(s.uint(e.b, 0, 65535));
        }
        return n > 0 || whole;
    }
};

// A game's visibility manager: the engine's (EngineSight) or a test's.
class ISight {
public:
    virtual ~ISight() {}
    // host: how many times this game's own spotting has rebuilt its lists (new lists are due when it changes); 0: not in
    // a battle
    virtual u32 generation() = 0;
    // host: the enemies a side's units have spotted - this game's player's side (own) or the other one
    virtual bool build(bool own_side, std::vector<SightEntry> &out) = 0;
    // joining game: what its player's side has spotted is this list from now on; null: its own spotting again
    virtual void use(const std::vector<SightEntry> *list) = 0;
};

}  // namespace fl
