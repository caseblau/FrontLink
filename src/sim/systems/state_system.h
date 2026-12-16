// Full unit state between games (state.h).
//   The game that decides a unit (Authority::owner_of: the host; a versus player for his own units while deploying)
//   saves it - a vehicle every 0.7 s, a soldier every 0.4 s, either every 1.6 s while it stands still - and when the
//   bytes (its motion blanked) differ from what it last sent a player, sends that player the difference. The host sends
//   every unit to every player but the one who decides it; a joining game sends only its own, to the host - and only
//   while every number it saves means the same in the host's game (a skirmish), else its units go by position alone.
//   A player's states are taken only while its bulk channel has few messages waiting, within a share of its connection's
//   rate: the connection's controller paces them with everything else.
//   A state is loaded only once this game has simulated the battle for settle_seconds (a battle that has only just
//   appeared is still setting its units up: loading one then crashed the renderer, MiusPlayer) and knows what the host's
//   numbers mean here; until then the newest of each unit is kept. Supply trucks go without (IWorld::position_only).
//   The receiving game loads each newest state into its unit before the next step, inside Authority::Injecting, with
//   the host's numbers made its own (NumberSystem) and what is its own kept (IUnitState::load).
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../state.h"
#include <map>
#include <unordered_map>

namespace fl {

class NumberSystem;

class StateSystem : public ISystem {
public:
    struct Stats {
        u64 versions_sent = 0, full_sent = 0, bytes = 0, raw_bytes = 0, saves = 0, unchanged = 0, too_big = 0;
        u64 held_back = 0, numbers_differ = 0, resyncs_sent = 0, resyncs_got = 0;
        u64 received = 0, bad = 0, not_owner = 0, wrong_base = 0, loads = 0;
        u64 same_sent = 0, same_got = 0, put_back = 0;      // units checked still the same; put back here after drifting
        u64 results[(size_t)LoadResult::Count] = {};
    };

    const char *name() const override { return "state"; }
    void on_start(Session &s) override;
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &s, int slot) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;

    void set_access(IUnitState *a) { access_ = a; }
    const Stats &stats() const { return stats_; }
    bool waits_for_numbers() const;            // joining game: no state is loaded before the host's numbers are known here
    // the newest state held here of a unit decided elsewhere (tests)
    const Blob *held(EntityKey k) const
    {
        auto it = in_.find(k);
        return it == in_.end() || !it->second.version ? nullptr : &it->second.have;
    }

    double vehicle_every = 0.7, soldier_every = 0.4, still_every = 1.6;
    double unseen_every = 3;                   // a unit the player has not spotted (SightSystem::other_sees): not drawn there
    double still_speed = 0.3;                  // m/s
    size_t max_queued = 24;                    // bulk messages waiting on a connection beyond which no state is taken
    double rate_share = 0.6;                   // of the connection's rate
    double report_every = 10;
    double settle_seconds = 0;                 // (the plugin: 12)

private:
    struct Out {
        Blob sent;
        u32 version = 0;
        double checked = -1e9;
        float pos[3] = {};
        bool whole = true;                     // the next one against nothing
        bool unseen = false;
    };
    struct Peer {
        std::unordered_map<EntityKey, Out> units;
        double allowance = 0;
    };
    struct In {
        Blob have;
        u32 version = 0;
        int from = kNoSlot;
        bool fresh = false, asked = false;
        Blob after;                            // what this game saved of it right after the load (motion blanked)
        bool check = false;                    // the sender says it is still `version`: compare with `after`
    };
    void blank_motion(Blob &b) const;
    bool sends_to(Session &s, int slot, EntityKey key) const;
    void send_state(Session &s, int slot, EntityKey key, Out &o, const Blob &now, float *pos);

    IUnitState *access_ = nullptr;
    NumberSystem *numbers_ = nullptr;
    std::map<int, Peer> peers_;
    std::unordered_map<EntityKey, In> in_;
    std::vector<EntityKey> order_;
    size_t cursor_ = 0;
    double last_tick_ = -1, next_report_ = 0, first_step_ = -1;
    Stats stats_, reported_;
    Blob scratch_, delta_;
};

}  // namespace fl
