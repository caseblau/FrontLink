// Shots on the real engine (ported from MiusPlayer shots.cpp, 0BSD, VampyrCat).
//
// Four detours, each in its own Feature (a build where the flare moved keeps the shots):
//   shellphys_launch     basic_physic  i_shellphys slot 3: every projectile
//   shellphys_explode    basic_physic  i_shellphys slot 4: ammunition going off without a flight
//   vehicle_detonate     adv_physic    a crew's countdown to blowing up its vehicle: marks whose explosion slot 4 makes
//   divisions_flare      adv_game      flares (2026: with a 7th argument, the flare's own numbers - layout field flare.params)
// Each asks ShotSystem::verdict: the host runs and records, a connected joining game drops (the host's will come).
// replay() calls the engine past the hooks. Only calls on the simulation's thread are judged; a launch asked for from another thread (flags bit 1)
// comes back through the same function on that thread.
//
// replay() turns an event back into the engine's arguments: description numbers into this game's descriptions (checked
// against the ammunition's own numbers), unit keys into this game's objects.
#pragma once
#include "abi.h"
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/shots.h"

namespace fl {

class Session;
class ShotSystem;

class EngineShots : public IShotExecutor {
public:
    EngineShots(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineShots();
    void bind(Session *session, ShotSystem *shots);
    void install();
    void on_sim_step();              // the simulation's thread: the one whose calls are judged
    Result replay(const ShotEvent &e) override;

    // hook bodies
    bool judged() const;
    void launch(char *sp, char *rec, u64 flags, float *pos, void *obj5, u32 arg6);
    void explode(char *sp, char *rec);
    void flare(char *div, float *pos, u32 kind, float *dir, u32 side, int arg6, const void *params);
    bool flare_has_params() const { return flare_params_; }

private:
    u32 now_ms() const { return (u32)(world_.sim_time() * 1000.0 + 0.5); }
    void desc_and_check(void *ammo, u32 &id, AmmoCheck &check);
    char *shellphys();
    char *divisions();

    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    Session *session_ = nullptr;
    ShotSystem *shots_ = nullptr;
    unsigned long main_thread_ = 0;
    bool flare_params_ = false;
    char *shellphys_ = nullptr, *divisions_ = nullptr;
};

}  // namespace fl
