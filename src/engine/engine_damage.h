// Vehicle damage on the real engine (ported from MiusPlayer vdamage.cpp, 0BSD, VampyrCat).
//
// A vehicle (i_techn), fields from the layout (techn.*, track.*):
//   techn.modules   an MSVC std::map of module groups; each node's value is a list of module records (0x78 bytes; node
//                   +0x28 the records, +0x34 their count), a module's damage the float at +0x5c
//   techn.second    a list of 0x24-byte records (count +0xc): +0x1c what is left, +0x20 gone
//   techn.tracks    track records of track.size bytes (count +0xc): track.flags (4 bytes), track.repair (float)
//   techn.buttoned  the hatches
// A track breaks only through the break routine (code.track_break; adv_physic): a hit on a track part or a road wheel
// destroyed breaks it at that wheel - the link most tied to the wheel in the track's contacts (from the link manager,
// code.link_manager, slot 12 with the track's link set) becomes the break point. It is detoured: the host records each
// break, a connected joining game breaks no track itself. make_break() calls it past the detour.
// Module pointers are cached per vehicle and walked again once a second (MiusPlayer: walking every vehicle's map every
// step was most of the joining game's time there).
#pragma once
#include "abi.h"
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/damage.h"
#include <mutex>
#include <unordered_map>

namespace fl {

class DamageSystem;

class EngineDamage : public IVehicleDamage {
public:
    EngineDamage(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineDamage();
    void bind(DamageSystem *damage);
    void install();

    bool read(EntityKey vehicle, VehicleDamage &out) override;
    bool read_tracks(EntityKey vehicle, std::vector<TrackState> &out) override;
    bool write(EntityKey vehicle, const VehicleDamage &want) override;
    void set_buttoned(EntityKey vehicle, u8 buttoned) override;
    float repair_time(EntityKey vehicle) override;
    bool set_repair(EntityKey vehicle, u32 track, float progress) override;
    bool make_break(EntityKey vehicle, u32 track, u32 wheel) override;
    bool finish_repair(EntityKey vehicle, u32 track) override;

    u64 on_break(char *track, char *wheel, void *contacts);

private:
    char *vehicle(EntityKey key) const;
    bool module_list(char *v, std::vector<float *> &out) const;
    bool second_list(char *v, char *&recs, u32 &count) const;
    bool track_list(char *v, char *&recs, u32 &count) const;
    bool wheels(char *track, char *&list, u32 &count) const;
    void note_tracks(EntityKey key, char *recs, u32 count);

    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    DamageSystem *damage_ = nullptr;
    bool ok_ = false, tracks_ok_ = false;
    size_t modules_ = 0, second_ = 0, buttoned_ = 0, end_ = 0, tracks_ = 0, repair_time_ = 0;
    size_t trk_size_ = 0, trk_flags_ = 0, trk_repair_ = 0, trk_wheels_ = 0, trk_linkset_ = 0, wheel_links_on_ = 0;
    size_t flag1_ = 0, flag2_ = 0, trk_phase_ = 0, trk_phase_from_ = 0, trk_repair_display_ = 0;
    void **link_manager_ = nullptr;

    struct ModuleCache { char *v = nullptr; std::vector<float *> at; bool ok = false; u64 when = 0; };
    std::unordered_map<EntityKey, ModuleCache> modules_at_;
    // which vehicle a track record belongs to, for the break hook on any thread
    struct TrackOwner { EntityKey key; char *recs; u32 count; };
    std::mutex owners_lock_;
    std::unordered_map<EntityKey, TrackOwner> owners_;
};

}  // namespace fl
