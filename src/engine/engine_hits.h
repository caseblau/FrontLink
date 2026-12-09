// Hits on the real engine (ported from MiusPlayer hits.cpp, 0BSD, VampyrCat).
//
// The "I was hit" routine is a virtual method of both unit classes (adv_physic: i_techn and i_human, slot 81, 82 in
// 2026; layout field unit.on_hit_slot). Both class vtables' slots are swapped in one Feature, each checked to hold the
// function this build has there (code.techn_on_hit / code.human_on_hit).
//
// The hook asks HitSystem::verdict (any thread). The host records the hit - place, direction and normal in the unit's
// own frame, the part struck as its place in the unit's part list, the unit's random state - then runs it; a connected
// joining game drops it. apply() carries out the host's: the random state put back, the numbers put into this game's
// world by the unit as this game has it, the descriptions and units made this game's, then the routine itself (past the
// hook), guarded: a hit that faults is counted, not fatal.
#pragma once
#include "abi.h"
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/hits.h"

namespace fl {

class HitSystem;

class EngineHits : public IHitExecutor {
public:
    EngineHits(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineHits();
    void bind(HitSystem *hits);
    void install();
    Result apply(const HitEvent &h) override;

    typedef void (*OnHit)(engine::Object *unit, float *hit, u32 kind, void *attacker, u32 number, char quiet);
    void hit(OnHit engine_fn, bool vehicle, engine::Object *unit, float *hit, u32 kind, void *attacker, u32 number, char quiet);

private:
    bool part_ref(const engine::Object *unit, u32 handle, HitEvent &h) const;
    bool part_here(const engine::Object *unit, const HitEvent &h, u32 &handle) const;

    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    HitSystem *hits_ = nullptr;
    size_t seed_vehicle_ = 0, seed_soldier_ = 0;
};

}  // namespace fl
