// The AI commander on the real engine (sim/commander.h says when it leads whom; addresses from MiusPlayer session.cpp,
// 0BSD, VampyrCat), and the gun crews' own minds.
//
// i_aicolonel:aicolonel (adv_game). Its step leads its formations one by one - records at aicol.groups, the side at +4 -
// with one of two routines, then looks after the "enemy" side's formations and after the squads (which retreat, which tow
// their gun away). code.aicol_step is that step; code.aicol_group_a / _b, aicol_enemy_groups and aicol_squads the four.
//
// code.crew_watch (found by us, not in MiusPlayer): for every gun and vehicle the game watches whether an able man is near.
// After 60 s without one it CANCELS THE ORDERS of the crew and walks them back - only for squads its own player does not
// lead. In versus those are the other player's: his crews dropped what he had told them to do. The time each such squad has
// been without a man (crew.timer) is kept at zero, so they are treated as a player's squads are.
#pragma once
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/commander.h"

namespace fl {

class Session;

class EngineCommander {
public:
    EngineCommander(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineCommander();
    void install();
    void update(Session &s, double now);

private:
    u32 own_groups();
    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    size_t groups_ = 0, groups_count_ = 0, group_size_ = 0;
    engine::Object *colonel_ = nullptr;
    bool step_ok_ = false, groups_ok_ = false, said_ = false;
    double next_ = 0, next_report_ = 0;
    u32 reported_squads_ = 0;
};

}  // namespace fl
