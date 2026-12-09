// Battle statistics on the real engine (ported from MiusPlayer stats.cpp; 0BSD, VampyrCat).
//
// The statistics object (i_statistic:statistic, adv_game; its function table code.statistic_vtable) is told of the
// battle through its slots:
//   stat.slot_hit    (stat, hit record, number)          a hit; the record (stat.hit_size bytes) is copied: its
//                                                         ammunition (stat.hit_ammo) and second description
//                                                         (stat.hit_desc2) pointers, the part struck (stat.hit_part, a
//                                                         render handle) of the victim (stat.hit_victim, an id)
//   stat.slot_flags  (stat, key, unit, flags)            stat.flags_size bytes OR-ed into a record
//   stat.slot_count  (stat, key, which)                  one more of a kind
//   stat.slot_kill   (stat, killer, victim, which)       a kill
//   stat.slot_count2 (stat, key, which)                  one more of another kind
// The slots are hooked in the table (each only if it holds this build's function, code.statistic_*): the host's game
// notes each call (from any thread), a following game drops its own.
#pragma once
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/stats.h"

namespace fl {

class EngineStats : public IStatistics {
public:
    EngineStats(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineStats();
    bool ok() const;

    void taken(std::vector<StatEvent> &out) override;
    void follow(bool on) override;
    StatDone apply(const StatEvent &e) override;

private:
    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
};

}  // namespace fl
