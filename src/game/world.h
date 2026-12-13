// What the multiplayer systems need from the game, and nothing more. Systems talk to IWorld, never to engine memory, so:
//   * EngineWorld (engine_world.cpp) is the only code that knows object layouts, and it reads them from the address database;
//   * MockWorld (tests) lets every system run headless, two or more "games" in one process, in milliseconds.
// MiusPlayer's systems read and wrote engine fields directly from wherever they were, which is why a game update touched
// files all over the source.
#pragma once
#include "../net/quant.h"
#include <vector>

namespace fl {

enum class Phase : u8 { Menu = 0xff, Deployment = 0, InitialOrders = 1, Battle = 2, Over = 3 };

struct UnitInfo {
    EntityKey key = 0;
    u32 side = 0;             // side code of the commanding side ('GER', 'USSR', ...), 0 unknown
    bool seated = false;      // a soldier riding in a vehicle: moves with it, has no transform of its own to send
};

// A description (ammunition, weapon, equipment ...) as the object manager numbered it, and a fingerprint of what it is.
// The numbers differ between two games of one operation battle; the fingerprints say which is which (numbers.h).
struct DescEntry {
    u32 id = 0;
    u32 fingerprint = 0;
};

class IWorld {
public:
    virtual ~IWorld() {}
    virtual bool in_battle() const = 0;
    virtual void list_units(std::vector<UnitInfo> &out) = 0;
    virtual bool read_transform(EntityKey key, Transform &out) = 0;
    virtual bool write_transform(EntityKey key, const Transform &t) = 0;
    virtual double sim_time() const = 0;          // battle seconds so far
    // sides from this game's battle description: the side its own player commands, the other one, and a unit's.
    // (A versus joiner's description is mirrored, so his user_side is his own.) 0: not known.
    virtual u32 user_side() const { return 0; }
    virtual u32 enemy_side() const { return 0; }
    virtual u32 unit_side(EntityKey) const { return 0; }
    // this game's descriptions, sorted by number; false when they cannot be read here
    virtual bool descriptions(std::vector<DescEntry> & /*out*/) { return false; }
    virtual u32 description_count() { return 0; }
    // the object manager's list of objects as a saved state names them (by place), with a hash of each one's name
    virtual bool object_places(std::vector<DescEntry> & /*out*/) { return false; }
    virtual u32 object_place_count() { return 0; }
    // a soldier's condition: 1 unhurt, below 0.95 lightly hurt, below 0.5 wounded, below 0.1 dead. The battle's result
    // and the soldier's own update (his death or wound the step after it drops) go by it alone.
    virtual bool read_condition(EntityKey, float & /*out*/) { return false; }
    virtual bool write_condition(EntityKey, float) { return false; }
    // clock control: the host's clock decides, a client follows (catching up a little faster or slower). Set before each
    // simulation step; the real engine asks ClockSystem::drive itself, every frame (a paused battle has no steps)
    virtual void set_time_scale(float scale, bool paused) = 0;
    // a client far from the host's battle time takes it over; false: not possible here
    virtual bool set_sim_time(double /*seconds*/) { return false; }
};

}  // namespace fl
