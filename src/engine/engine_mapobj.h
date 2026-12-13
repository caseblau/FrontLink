// The map's objects on the real engine (ported from MiusPlayer mapobj.cpp; 0BSD, VampyrCat).
//
// i_orender:orender (basic_game; code.orender_vtable) keeps every object of the map in a pool (or.pool: pointer, +12 the
// count) of obj.size-byte records: obj.matrix its matrix (row 3 its place), obj.owner the orender and obj.index the index
// its hit callback is given, obj.hitfn the callback (the game's object hit, code.orender_hit: (orender, index, hit) ->
// double), obj.type its type, obj.id an id from its place (the same in every game), obj.cell its map cell, obj.level its
// damage level, obj.health, obj.state (8 changed, 0x0c destroyed, 0x20 burning), obj.scene its model's handle; 2026:
// obj.body (a kind 3 object with one breaks like a building). The type: otype.strength / strength_blast against other
// hits / blasts, otype.health0 its health at the start, otype.kind (1 bends, 2 building, 4 breaks), otype.destructible,
// otype.blast_only. Hits too weak to do damage, and the energy left after a collapse, are stored (or.stored, entries of
// or.stored_size, the object's index first) and replayed through the hit. The orender's slot or.slot_active (index, on)
// and or.slot_destroyed (index); its scene manager (or.scene) slot scene.slot_place places a model (handle, matrix);
// code.orender_bounds works an object's bounds out again.
// Following: the hit is detoured and this game's own hits are dropped.
#pragma once
#include "gamedb.h"
#include "manager_search.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/mapobj.h"
#include <unordered_map>

namespace fl {

class EngineMapObjects : public IMapObjects {
public:
    EngineMapObjects(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineMapObjects();
    void update();                         // (from the frame: hooks the orender once it exists)
    bool ok() const;

    u32 count() override;
    int read(u32 index, ObjectState &s) override;
    void hits(std::vector<u32> &out) override;
    void follow(bool on) override;
    bool find(u8 cell, u32 id, u32 &index) override;
    u32 apply(u32 index, const ObjectState &host) override;

private:
    void install();
    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    ManagerSearch search_;
    std::unordered_map<u64, u32> index_;   // (id, cell) -> index
    u32 index_n_ = 0;
    double index_at_ = -1;
};

}  // namespace fl
