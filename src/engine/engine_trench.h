// Trenches and craters on the real engine (ported from MiusPlayer trench.cpp; 0BSD, VampyrCat).
//
// The trench manager (i_trencher:trencher, adv_game):
//   dig (code.trench_dig): dig(trencher, squad id, place or null) - every squad's digging in;
//   generator (code.trench_gen): gen(trencher, template pack, tile, cell, kind, direction, variant, flags, squad record
//     or null, flag) - stamps a trench onto the map; called from inside a dig, and through the manager's slot
//     trench.slot_stamp(tile, cell, kind, direction, variant, flags) for the trenches a battle is built with;
//   crater (code.trench_crater): crater(trencher, context, place, kind, vector, flags, size[, variant on 2026]) -
//     reached through slot trench.slot_crater without the context; its random numbers come from trench.seed.
// The squad's record (trench.divisions -> slot trench.div_slot_record(squad)): squad.dig_* (kind, direction, cell, tile,
// dig-in settings, cover, the two switches), squad.user ("this game's player commands it"), squad.leader.
// A dig carried out for another game that its own tests stop short of stamping is stamped all the same, with the
// template pack the dig has loaded (trench.pack, its one-slot table code.trench_pack_vtable).
#pragma once
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/trench.h"

namespace fl {

class EngineTrenches : public ITrenches {
public:
    EngineTrenches(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineTrenches();
    bool ok() const;

    void set_policy(ITrenchPolicy *p) override;
    void made(std::vector<DigRecord> &digs, std::vector<Stamp> &stamps, std::vector<Crater> &craters) override;
    GroundDone dig(const DigRecord &d) override;
    GroundDone stamp(const Stamp &s) override;
    GroundDone crater(const Crater &c) override;

private:
    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
};

}  // namespace fl
