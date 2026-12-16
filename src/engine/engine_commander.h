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
//
// code.soldier_ai (found by us too): what a soldier on foot does next, every step. A gun's crew under heavy fire runs from
// the gun in it; in versus they stay (keep_at_gun) - their suppression is held just under that before it runs.
//
// code.aicol_deploy (found by us): the commander's deployment of one part of a formation, called for every part when
// deployment ends - not from its step. It places the squads, orders some to conceal, and switches "AI control" and "AI
// maneuver" on for their units (unit settings 0x13 and 0x26: the bytes at +0x778 and +0x779 of a unit). Only for
// the formations the commander leads (sim/commander.h): another player's units stay as he set them.
#pragma once
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/commander.h"
#include <string>
#include <unordered_map>

namespace fl {

class Session;

class EngineCommander {
public:
    EngineCommander(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineCommander();
    void install();
    void update(Session &s, double now);
    bool hold_crews = true;                        // [session] crews_hold

private:
    u32 own_groups();
    void report_crews();
    std::string guns_text(const std::unordered_map<const void *, const void *> &men);
    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    size_t groups_ = 0, groups_count_ = 0, group_size_ = 0;
    engine::Object *colonel_ = nullptr;
    bool step_ok_ = false, groups_ok_ = false, deploy_ok_ = false, said_ = false, crews_ok_ = false, said_hold_ = false;
    double next_ = 0, next_report_ = 0;
    u32 reported_squads_ = 0, reported_deploys_ = 0;
};

}  // namespace fl
