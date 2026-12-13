// The end of a battle on the real engine (ported from MiusPlayer endgame.cpp; 0BSD, VampyrCat).
//
// The trigger manager (i_trigman:trigman, adv_game; code.trigman_vtable). Its routines, hooked in its vtable (each only
// when the slot holds this build's function): trig.slot_ai_truce (the computer side's ceasefire word), trig.slot_user_truce
// (the player's), trig.slot_flee (a side leaves). Detoured: code.trigman_evaluate (works out the result and ends the battle
// when the countdown or the battle's time runs out), code.trigman_end (the verdict on its way to the statistics),
// code.trigman_sums (adds the sides up). Its fields: layout trig.*. The two sides as the game-spec object keeps them
// (its vtable slot trig.slot_sides): two records of 0x30 bytes, this player's first - begin +0, end +0x10, flags +0x20
// (bit 25: has left the battle) - then the two side codes at +0x90 / +0x94.
#pragma once
#include "gamedb.h"
#include "manager_search.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/endgame.h"

namespace fl {

class EndgameSystem;

class EngineEndgame : public IEndgame {
public:
    EngineEndgame(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineEndgame();
    void bind(EndgameSystem *system);
    void update();                         // (from the frame: hooks the trigger manager once it exists)
    bool ok() const;
    // a menu's Withdraw button is about to call the flee routine: it counts as this player's own press
    static void set_manual(bool on);

    bool ready() override;
    u32 side(int which) override;
    bool fled(u32 side) override;
    float countdown() override;
    bool truce(u32 side) override;
    bool numbers(u32 side, SideNumbers &out) override;
    bool over() override;
    void flee(u32 side, float countdown) override;
    void set_truce(u32 side, bool want) override;
    void shorten(float seconds) override;
    void use_numbers(const SideNumbers &n) override;
    void forget_numbers() override;
    void end_now(const EndOver &host) override;

private:
    void install();
    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    ManagerSearch search_;
};

}  // namespace fl
