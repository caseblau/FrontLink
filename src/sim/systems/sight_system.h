// What each player sees of the enemy: the host's spotting (sight.h).
//   Host: when its own spotting has rebuilt its lists (ISight::generation), builds the list for each side a joining
//   player plays (its own side in co-op, the other in versus) and sends each player what changed in it since what he was
//   sent (a player who joins: all of it). It also remembers when each unit was last in a player's list: other_sees().
//   Joining game: holds the host's list and has its game use it in place of its own; without a host it spots for itself.
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../sight.h"
#include <map>
#include <unordered_map>

namespace fl {

class Session;

class SightSystem : public ISystem {
public:
    struct Stats {
        u64 lists_built = 0, sent = 0, entries_sent = 0, received = 0, not_host = 0, used = 0, own_again = 0;
    };

    const char *name() const override { return "sight"; }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &, int slot) override { sent_.erase(slot); seen_.erase(slot); listed_.erase(slot); }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;

    void set_access(ISight *a);
    const Stats &stats() const { return stats_; }

    // Host: whether the player in this slot has spotted the unit - his own side's units always; an enemy while it is in
    // his side's list and for keep_seen seconds after (the game goes on drawing an enemy a while after its units lost
    // sight of it). -1: not known (not the host, or no list for him yet).
    int other_sees(Session &s, int slot, EntityKey key) const;
    // joining game: the host's list as held now
    const std::unordered_map<EntityKey, SightEntry> &held() const { return held_; }

    double keep_seen = 20, report_every = 10;

private:
    void send_list(Session &s, int slot, const std::vector<SightEntry> &list);

    ISight *access_ = nullptr;
    // host
    u32 generation_ = 0, list_ = 0;
    std::map<int, std::unordered_map<EntityKey, SightEntry>> sent_;      // per player: his side's list as he has it
    std::map<int, std::unordered_map<EntityKey, double>> seen_;           // per player: when each enemy was last in it
    std::map<int, bool> listed_;
    // joining game
    std::unordered_map<EntityKey, SightEntry> held_;
    bool have_ = false, dirty_ = false, using_ = false;
    double next_report_ = 0;
    Stats stats_, reported_;
};

}  // namespace fl
