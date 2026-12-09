// Soldiers' animation and vehicles' gun angles on the real engine (ported from MiusPlayer anim.cpp, guns.cpp; 0BSD,
// VampyrCat).
//
// The animation manager (i_animch:animch, adv_game; code.anim_vtable) holds a record per soldier (anim.records: an array
// of anim.record_size bytes; the soldier's instance number at human.anim). A soldier's own code sets it through the
// manager's setters (layout anim.slot<n>, named by their 2024 slot number; code.anim_fn<n> the functions):
//     4 state to be in -> +0xa8                       11 choose a group of extra animations by name -> +0x70
//     12 / 13 play one of the group / stop -> +0x104, +0x10c
//     14 a flag and three numbers, 8, 16, 20 a number each, 10, 21, 26 values -> +0x136, +0x11c, +0x120, +0x124, +0xd4,
//        +0x128, +0x12c, +0x100, +0x114, +0x139
// The setters (all but 11, whose result the caller uses - it is put right from the name afterwards) are hooked in the
// manager's vtable: for a soldier another game decides they do nothing. On a layout with anim.own_pose_rate (2026) slot
// 8 - how often the figure is posed, set by how far this game's camera is - stays each game's own (MiusPlayer: with the
// host's camera deciding, a joining game's infantry was posed twice a second).
// How a soldier is turned: human.dir8, human.lie (three floats), human.heading1, human.heading2.
// A vehicle's weapons: techn.weapons (count +0xc), weapon.size bytes each, the two angles at weapon.angles.
#pragma once
#include "abi.h"
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/pose.h"
#include <chrono>

namespace fl {

class EnginePoses : public IPoses {
public:
    EnginePoses(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EnginePoses();
    void install();
    void update();                       // (from the frame: hooks the animation manager once it exists)
    bool soldiers_ok() const { return anim_ok_; }
    bool guns_ok() const { return guns_ok_; }

    bool read_pose(EntityKey soldier, SoldierPose &out) override;
    bool write_pose(EntityKey soldier, const SoldierPose &p) override;
    void follow(const std::vector<EntityKey> &soldiers) override;
    bool read_guns(EntityKey vehicle, GunAngles &out) override;
    bool write_guns(EntityKey vehicle, const GunAngles &g) override;

private:
    char *record(u32 handle) const;
    bool soldier(EntityKey key, char *&o, u32 &handle) const;
    bool weapons(EntityKey key, char *&arr, u32 &n) const;

    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    bool anim_ok_ = false, guns_ok_ = false;
    int tries_ = 0;
    std::chrono::steady_clock::time_point next_try_;
    char *mgr_ = nullptr;
    size_t records_ = 0, record_size_ = 0, handle_ = 0, dir8_ = 0, lie_ = 0, heading1_ = 0, heading2_ = 0;
    size_t weapons_ = 0, weapon_size_ = 0, weapon_angles_ = 0;
    std::vector<u32> followed_;           // handles marked in the hooks' table
};

}  // namespace fl
