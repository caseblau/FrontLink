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
// The same description in pieces: its first bytes as 24 values of four bytes, each as a short hash (0: nothing there). What
// a value holds that only this run of the game has (a handle, a counter) spoils the fingerprint, but only its own piece here.
static const int kDescPieces = 24;
struct DescWords {
    u32 id = 0;
    u16 w[kDescPieces] = {};
};

class IWorld {
public:
    virtual ~IWorld() {}
    virtual bool in_battle() const = 0;
    virtual void list_units(std::vector<UnitInfo> &out) = 0;
    virtual bool read_transform(EntityKey key, Transform &out) = 0;
    // false: not there, or a soldier seated on a vehicle here (his seat places him - written over, the game crashed)
    virtual bool write_transform(EntityKey key, const Transform &t) = 0;
    // the same for a unit put somewhere else at once (deployment): a vehicle's wheels go with it
    virtual bool place_unit(EntityKey key, const Transform &t) { return write_transform(key, t); }
    virtual bool rides(EntityKey) { return false; }          // a soldier seated on a vehicle in this game
    // a vehicle another game drives: its wheels and tracks turned for dt battle seconds by the speed it has
    virtual void turn_running_gear(EntityKey, float /*dt*/) {}
    virtual double sim_time() const = 0;          // battle seconds so far
    // sides from this game's battle description: the side its own player commands, the other one, and a unit's.
    // (A versus joiner's description is mirrored, so his user_side is his own.) 0: not known.
    virtual u32 user_side() const { return 0; }
    virtual u32 enemy_side() const { return 0; }
    virtual u32 unit_side(EntityKey) const { return 0; }
    // its saved state must not be loaded from another game (supply trucks: battle_file.h): its place and motion only
    virtual bool position_only(EntityKey) const { return false; }
    // this game's descriptions, sorted by number; false when they cannot be read here
    virtual bool descriptions(std::vector<DescEntry> & /*out*/) { return false; }
    virtual u32 description_count() { return 0; }
    virtual bool description_words(std::vector<DescWords> & /*out*/) { return false; }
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
