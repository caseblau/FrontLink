// Fires on the real engine (ported from MiusPlayer fires.cpp; 0BSD, VampyrCat).
//
// The fire manager (i_fireman:fireman, adv_game; code.fireman_vtable) starts every fire through its slot fire.slot_start
// (code.fireman_start): start(manager, description, flame effect, smoke effect, float) -> fire number (-1: none). The
// description (fire.desc_size bytes): vec4 place, +0x10 flags, four numbers, fire.desc_tie_number a number (-1) and
// fire.desc_tie a pointer (0) - both unset: a fire on open ground (a shell's, the spread's); set: tied to something (a
// burning vehicle's). The slot is hooked: on the host a fire on open ground it starts is noted (from any thread); on a
// following game its own are dropped.
#pragma once
#include "gamedb.h"
#include "manager_search.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/fires.h"

namespace fl {

class EngineFires : public IFires {
public:
    EngineFires(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineFires();
    void update();                         // (from the frame: hooks the fire manager once it exists)
    bool ok() const;

    void started(std::vector<FireStart> &out) override;
    void follow(bool on) override;
    bool start(const FireStart &f) override;

private:
    void install();
    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    ManagerSearch search_;
};

}  // namespace fl
