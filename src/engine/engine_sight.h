// What each player sees of the enemy, on the real engine (ported from MiusPlayer sight.cpp; 0BSD, VampyrCat).
//
// The visibility manager (i_visman:visman, adv_game; code.visman_vtable) keeps a record per unit (visman.records, an
// array of visman.record_size bytes, count +0xc): the unit (vrec.unit), its side code (vrec.side), whether it is the
// enemy's / this player's own (vrec.enemy / vrec.own), not an observer (vrec.noobs). From the contacts of its player's
// side it builds a side list (visman.side_list) and a list of the selected units' contacts (visman.sel_list):
// {entries, count +12, room +16} of 24-byte entries {unit, unit, level a, level b} sorted by unit, grown with the CRT's
// _aligned_malloc. The contacts: observers are the side's records, alive (unit slot 47 > 0), not marked, with a targeting
// index (unit slot 49); the targeting manager (visman +0xf8) slot 4 gives an observer's contacts, 48-byte entries whose
// +24 is a pair {unit +0, flags +8, levels u16 +0x1a / +0x1c}; a pair counts at level a >= 1000, or b >= 1000 without
// flags 0xf000; per unit the highest levels.
//   2024: the lists are rebuilt every 5 s (visman.timer) and every tick (code.visman_tick) sets the records' levels from
//         them - the host's list goes in before it (and the selected units' list is emptied: every level from it).
//   2026: every 0.5 s its step (code.visman_step) builds the lists, works out each enemy's state from the side list and
//         shows the records, all within one call: on a joining game the step is carried out here with the host's list
//         put in between the build and the states (the game's code, written out by MiusPlayer from IDA).
#pragma once
#include "gamedb.h"
#include "manager_search.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/sight.h"

namespace fl {

class EngineSight : public ISight {
public:
    EngineSight(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineSight();
    void update();                       // (from the frame: hooks the manager once it exists)
    bool ok() const;

    u32 generation() override;
    bool build(bool own_side, std::vector<SightEntry> &out) override;
    void use(const std::vector<SightEntry> *list) override;

private:
    void install();
    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    ManagerSearch search_;
    float timer_seen_ = 0;
    u32 generation_ = 0;
};

}  // namespace fl
