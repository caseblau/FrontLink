// Who holds the ground between games (ground.h).
//   Host: reads its cells four times a second and sends each player what changed since what he was sent (a player who
//   joins: all of it); flush() sends what is due at once (before the end of the battle).
//   Joining game: holds the host's cells and has its game make each change through the capture before every step (and
//   at once from apply_now(), before its result is worked out); its own captures are left to the host while connected.
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../ground.h"
#include <map>

namespace fl {

class GroundSystem : public ISystem {
public:
    struct Stats { u64 scans = 0, changes_sent = 0, messages = 0, received = 0, not_host = 0, taken = 0, other_map = 0; };

    const char *name() const override { return "ground"; }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &, int slot) override { sent_.erase(slot); }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;

    void set_access(IGround *a);
    const Stats &stats() const { return stats_; }
    void flush(Session &s);                // host: what changed goes now
    void apply_now(Session &s);            // joining game: the host's cells now
    const std::vector<u32> &held() const { return held_; }

    double scan_every = 0.25, report_every = 10;

private:
    void send_changes(Session &s, const std::vector<u32> &now);

    IGround *access_ = nullptr;
    std::map<int, std::vector<u32>> sent_;          // host: each player's cells as he has them (empty: nothing yet)
    std::vector<u32> held_;                         // joining game: the host's cells
    bool following_ = false, dirty_ = false;
    double next_scan_ = 0, next_report_ = 0;
    Stats stats_, reported_;
};

}  // namespace fl
