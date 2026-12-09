// Full unit state on the real engine (ported from MiusPlayer state.cpp and xlate.cpp, 0BSD, VampyrCat).
//
// save / load: the unit's "save" / "load" commands with a message whose +0x10 points at a byte stream
//   {begin, end, capacity end, u32 read position, u32 bytes asked for beyond the end}.
// What a load from another game keeps of this game's own (all fields from the layout, state.* / techn.* / human.*):
//   the rigid body (unit.rot, state.motion bytes - the transform stream has it, and a state is always a little older);
//   a soldier's animation instance and second render handle (human.anim);
//   a vehicle's model points' node handles, its seats' render handles, what it is fitted with (description pointers
//     that may be the other game's) and its ammunition crates (numbers in this game's own crate store);
//   in the battle, its wheels' place and motion and its tracks' run (a loaded state put the wheels metres behind a
//     moving body: vehicles thrown about);
//   versus: what this game's player sees of the unit (its place in his force, the "seen" countdown, "is drawn").
// Render handles are process-local; drawn through another game's a unit crashes the renderer. So:
//   a state is loaded only when its part list's handles are this game's (else the unit goes by position alone - as
//     MiusPlayer; its experimental handle rewriting is not ported);
//   the base load routine(s) (code.state_base_load*) are wrapped: each physical object's part handles are noted
//     before and put back after, and parts the other game has in addition are dropped;
//   the renderer's node look-up and node matrix (code.render_node_*) are guarded: an access violation inside them
//     ends the call, not the game. The game's crash reporter takes an exception before any __except of ours, so the
//     guard is a vectored handler put first, acting only while a guarded call runs on its thread.
// Numbers: while a state is being loaded, the object manager's two look-ups the savegame code uses (description by
// number, object by place: objman vtable slots) get this game's number for the one the sender meant.
#pragma once
#include "abi.h"
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/state.h"

namespace fl {

class EngineState : public IUnitState {
public:
    EngineState(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineState();
    bool install();                    // false: states are not loaded here (saving still works when mapped())
    bool mapped() const { return mapped_; }

    bool save(EntityKey unit, Blob &out) override;
    LoadResult load(EntityKey unit, const Blob &state, const LoadOptions &opt) override;
    size_t motion_bytes() const override { return motion_; }

    // the base load wrapped (hooks)
    void base_load(int which, char *object, void *msg);
    bool handles_match(const engine::Object *o, const Blob &state) const;

private:
    struct Fitted { size_t list = 0, size = 0, keep = 0; };
    void keep_lists_before(char *u, bool techn, bool battle);
    void keep_lists_after(char *u, bool techn);

    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    bool mapped_ = false, guarded_ = false, numbers_ok_ = false;
    size_t rot_ = 0, motion_ = 0, fixed_ = 0, list4_ = 0, parts_ = 0, parts_n_ = 0;
    size_t view_[7] = {}, view_bytes_[2] = {}, human_drawn_ = 0, techn_drawn_ = 0, human_anim_ = 0;
    size_t points_ = 0, seats_ = 0, seat_size_ = 0;
    Fitted fitted_[3];
    size_t wheels_ = 0, wheel_size_ = 0, tracks_ = 0, track_size_ = 0, track_run_ = 0, track_total_ = 0;
    u8 *scratch_ = nullptr;
    size_t scratch_cap_ = 0;

    // what keep_lists_before took
    std::vector<u8> points_copy_, seats_copy_, fitted_copy_[3], wheels_copy_;
    std::vector<float> runs_;
    char *wheels_at_ = nullptr, *tracks_at_ = nullptr;
    u32 wheels_n_ = 0, tracks_n_ = 0;
};

}  // namespace fl
