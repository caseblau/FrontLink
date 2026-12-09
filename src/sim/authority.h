// Who decides what. One object answers it for every system, so the rules live in one place.
//
// MiusPlayer's rule (kept, it is right): the host's game is the only simulation that counts; a joining game keeps running
// but each outcome it would compute itself is dropped at the engine routine that makes it, and the host's outcome is
// replayed through the same routine. Exception: in versus deployment each game places its own player's units.
//
// Every hook asks the same question:
//     switch (authority.gate(subject)) {
//     case Verdict::RunAndReplicate: run the original, then queue the outcome for the others
//     case Verdict::RunLocal:        run the original only (offline, or replaying a remote outcome)
//     case Verdict::Drop:            return without running it - the owner's outcome will arrive
//     }
// and a remote outcome is replayed inside `Authority::Injecting guard;` so the hook lets it through.
#pragma once
#include "../game/world.h"
#include <functional>
#include <map>

namespace fl {

enum class Role : u8 { Offline, Host, Client };
enum class Verdict : u8 { RunAndReplicate, RunLocal, Drop };

static const int kHostSlot = 0;
static const int kNoSlot = -1;

class Authority {
public:
    Role role = Role::Offline;
    Phase phase = Phase::Menu;
    int local_slot = kHostSlot;
    bool versus = false;

    // Who commands what, by side (as in MiusPlayer: the battle description's side of each unit's squad).
    //   co-op:  every player commands the host's side (user_side)
    //   versus: the host commands user_side, the joining players enemy_side
    // A unit whose side is not known may be ordered by a joining player only in co-op: refusing is the safe default.
    std::map<int, u32> side_of_slot;
    std::function<u32(EntityKey)> side_of_unit;

    void assign_sides(u32 user_side, u32 enemy_side, const std::vector<int> &slots)
    {
        side_of_slot.clear();
        side_of_slot[kHostSlot] = user_side;
        for (int s : slots) if (s != kHostSlot) side_of_slot[s] = versus ? enemy_side : user_side;
    }
    bool commands(int slot, EntityKey key) const
    {
        auto it = side_of_slot.find(slot);
        if (it == side_of_slot.end()) return false;
        u32 unit_side = side_of_unit ? side_of_unit(key) : 0;
        if (!unit_side || !it->second) return slot == kHostSlot || !versus;
        return unit_side == it->second;
    }
    // the player who commands a unit, for versus deployment; kNoSlot for nobody (or more than one: co-op)
    int commander_of(EntityKey key) const
    {
        int found = kNoSlot;
        for (auto &s : side_of_slot)
            if (commands(s.first, key)) {
                if (found != kNoSlot) return kNoSlot;
                found = s.first;
            }
        return found;
    }

    // the game whose simulation decides this unit now
    int owner_of(EntityKey key) const
    {
        if (role == Role::Offline) return local_slot;
        if (phase == Phase::Deployment && versus) {
            int c = commander_of(key);
            if (c != kNoSlot) return c;
        }
        return kHostSlot;
    }
    bool is_local(EntityKey key) const { return owner_of(key) == local_slot; }
    bool is_host() const { return role == Role::Host; }

    // a world-level outcome (no particular unit: off-map fire, a map object, the end of the battle)
    Verdict gate() const
    {
        if (role == Role::Offline || injecting_depth() > 0) return Verdict::RunLocal;
        return role == Role::Host ? Verdict::RunAndReplicate : Verdict::Drop;
    }
    Verdict gate(EntityKey subject) const
    {
        if (role == Role::Offline || injecting_depth() > 0) return Verdict::RunLocal;
        return is_local(subject) ? Verdict::RunAndReplicate : Verdict::Drop;
    }

    // An outcome only the host's game makes (a shot, a hit). Unlike gate(), a replay does not make a joining game's own
    // ones local: those that follow inside a replayed outcome (a fragment, a crew member struck through the armour)
    // come from the host as events of their own - the executor calls the engine past its hook for the replayed one
    // itself, so a hook that sees a call while replaying sees a consequence, which the host sends too.
    // A joining game that has lost its host goes on by itself rather than going quiet.
    Verdict host_outcome(bool connected) const
    {
        if (role == Role::Offline) return Verdict::RunLocal;
        if (role == Role::Client) return connected ? Verdict::Drop : Verdict::RunLocal;
        return Verdict::RunAndReplicate;
    }

    // RAII: a remote outcome is being replayed through the engine's own routine on this thread
    struct Injecting {
        Injecting() { injecting_depth()++; }
        ~Injecting() { injecting_depth()--; }
    };
    static int &injecting_depth()
    {
        static thread_local int depth = 0;
        return depth;
    }
};

}  // namespace fl
