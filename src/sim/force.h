// A skirmish's other side picked by the player who commands it. The game fills that side's squads at random as the host
// starts the battle (adv_opgame: the "AI list" of out\ccombat.log), from a table that is laid out exactly as the one the
// Skirmish screen keeps the player's own picks in. So the joining player picks on his own Skirmish screen, set to his
// side and the host's date and size; his picks go to the host as names; and the host's game has them in the table instead
// of the drawn ones before it builds the battle (engine/engine_force.h). Names, not numbers: the host's game looks each
// one up among what that side has at that date, and leaves out what it does not know.
#pragma once
#include "../core/types.h"
#include "battle_setup.h"
#include <string>
#include <vector>

namespace fl {

// The game's table: 32 entries of 0x84 bytes. 0..29 squads (how many count depends on the battle size), 30 and 31 supports.
// An entry: u16 length and the squad's name, at +0x40 the same for its gun or vehicle (empty: none), at +0x80 the
// experience 0..2 (0 green, 1 regular, 2 veteran).
static const size_t kForceEntry = 0x84, kForceTable = 32 * 0x84;
static const u32 kForceSupports = 30, kForceSlots = 32;
static const size_t kForceName = 0x3d;

struct ForcePick {
    u32 slot = 0;
    std::string squad, gear;
    u32 level = 1;
    bool operator==(const ForcePick &o) const { return slot == o.slot && squad == o.squad && gear == o.gear && level == o.level; }
};

// The battle a force is for: the sides, the date (positions in the Skirmish screen's lists) and the size.
struct ForceBattle {
    u32 side = 0, enemy = 0;         // the side the joining players command, and the host's
    u32 year = 0, season = 0, size = 0;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(side));
        FL_SER(s.u32_(enemy));
        FL_SER(s.uint(year, 0, 255));
        FL_SER(s.uint(season, 0, 255));
        FL_SER(s.uint(size, 0, 3));
        return true;
    }
    bool same_lists(const ForceBattle &o) const { return side == o.side && enemy == o.enemy && year == o.year && season == o.season; }
    bool operator==(const ForceBattle &o) const { return same_lists(o) && size == o.size; }
};

struct Force {
    ForceBattle battle;
    u32 cost = 0;                    // the game's points, as the player's screen counts them
    std::vector<ForcePick> picks;
    template <class S> bool serialize(S &s)
    {
        if (!battle.serialize(s)) return false;
        FL_SER(s.uint(cost, 0, 1000000));
        u32 n = (u32)picks.size();
        FL_SER(s.uint(n, 0, kForceSlots));
        if (S::reading) picks.resize(n);
        for (u32 i = 0; i < n; i++) {
            ForcePick &p = picks[i];
            FL_SER(s.uint(p.slot, 0, kForceSlots - 1));
            FL_SER(s.string(p.squad, kForceName));
            FL_SER(s.string(p.gear, kForceName));
            FL_SER(s.uint(p.level, 0, 2));
        }
        return true;
    }
};

// squads the Skirmish screen gives a side at that battle size: 6, 10, 14, 18 (the game's own table)
u32 force_slots(u32 size);
// the picks in a table of the game's (kForceTable bytes) that count at that size
std::vector<ForcePick> read_force(const u8 *table, u32 size);
// a whole table with these picks in it and nothing else
void write_force(u8 *table, const std::vector<ForcePick> &picks);
// May this force be used in that battle? why: if not, in words for the player; if it may, what of it stays out ("": nothing).
// Only other sides, or no squads, turn it away. A date or size the host changed afterwards does not: squads past the size's
// room stay out, and so do those the side does not have at the new date (the host's game leaves them out by name).
bool force_fits(const Force &f, const ForceBattle &b, std::string &why);
// the picks that have room at that size
std::vector<ForcePick> picks_for(const Force &f, u32 size);
// the battle as the profile's Skirmish setup (ccombat.cfgpack) and the lobby's options have it; false: not set up yet
bool force_battle(const std::vector<u8> &ccombat, const SkirmishChoice &c, ForceBattle &out);
// "14 squads, 3310 points"
std::string force_label(const Force &f);

}  // namespace fl
