// Battle statistics between games (stats.h).
//   Host: every network tick, the events its statistics were told go to every player, numbered; it keeps all of them
//   for a player who joins: he gets them a few at a time on the channel of files, so that a long battle's do not hold up
//   the shots and orders of now (he makes them in number order, whichever way they came, and skips those he has had).
//   Joining game: while connected and in the battle it makes no statistics of its own; it makes the host's in their
//   order, each once, with the descriptions in its own numbers. Without a host it counts its own again.
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../stats.h"
#include <unordered_map>

namespace fl {

class StatsSystem : public ISystem {
public:
    struct Stats { u64 sent = 0, messages = 0, bytes = 0, received = 0, applied = 0, missing = 0, had = 0, not_host = 0; };

    const char *name() const override { return "stats"; }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &s, int slot) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;
    void flush(Session &s);                       // host: what was taken so far goes out now (the battle is ending)

    void set_access(IStatistics *a);
    const Stats &stats() const { return stats_; }
    u32 last() const { return last_; }

    double report_every = 10;

private:
    struct Sent { size_t at = 0; bool catching_up = true; };
    void send(Session &s, int slot, Sent &to);

    IStatistics *access_ = nullptr;
    std::vector<StatEvent> log_;            // host: every event, the first numbered 1
    std::unordered_map<int, Sent> sent_;    // host: how much of it each player was sent
    std::vector<std::pair<u32, StatEvent>> in_;     // joining game: the host's, by number
    u32 last_ = 0;                          // joining game: the last of the host's made here
    bool following_ = false;
    double next_report_ = 0;
    Stats stats_, reported_;
};

}  // namespace fl
