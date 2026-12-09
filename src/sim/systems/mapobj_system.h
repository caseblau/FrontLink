// The map's objects between games (mapobj.h).
//   Host: an object hit is looked at every 0.1 s for 3 s (a collapse, a ruin follow a hit a moment later); the whole pool
//   is passed over every 2 s, a part each step (what changes without a hit: a tank bending a tree). A damaged object
//   that changed goes to every player; a player who joins gets every damaged one.
//   Joining game: hits no object itself while connected and makes each of the host's states; an object not yet as far
//   as the host's (a building collapses one damage level per hit) is tried again every 0.25 s (1 s after a collapse).
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../mapobj.h"
#include <map>
#include <unordered_map>

namespace fl {

class MapObjectSystem : public ISystem {
public:
    struct Stats {
        u64 hits = 0, looked = 0, sent = 0, messages = 0, bytes = 0, received = 0, not_host = 0, unknown = 0;
        u64 collapsed = 0, hidden = 0, moved = 0, damaged = 0, retried = 0, gave_up = 0;
    };

    const char *name() const override { return "objects"; }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &, int slot) override { catching_up_.erase(slot); }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;

    void set_access(IMapObjects *a);
    const Stats &stats() const { return stats_; }
    size_t waiting() const { return waiting_.size(); }

    double watch_for = 3, watch_every = 0.1, pass_every = 2, retry_every = 0.25, collapse_settle = 1, report_every = 10;
    u32 pass_chunk = 4096, catch_up_chunk = 16384, tries = 12;

private:
    struct Waiting { ObjectState host; double next; u32 tries; };
    void host_step(Session &s, double now);
    void look_at(u32 i, std::vector<ObjectState> &out);
    void send(Session &s, std::vector<ObjectState> &out, int slot);
    void take(Session &s, u32 index, const ObjectState &host, double now);
    void client_step(Session &s, double now);

    IMapObjects *access_ = nullptr;
    // host
    std::vector<u32> sig_;                          // what was sent of each object (0: undamaged)
    std::unordered_map<u32, double> watch_;         // objects hit lately, until when
    std::map<int, u32> catching_up_;                // a joining player: how far through the pool he has been sent
    u32 pass_at_ = 0;
    double next_pass_ = 0, next_watch_ = 0;
    std::vector<u32> hit_list_;
    // joining game
    std::vector<ObjectState> in_;
    std::unordered_map<u32, Waiting> waiting_;
    bool following_ = false;

    double next_report_ = 0;
    Stats stats_, reported_;
};

}  // namespace fl
