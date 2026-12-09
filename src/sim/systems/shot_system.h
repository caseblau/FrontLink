// Shots between games (shots.h).
//   Engine hooks ask verdict() at each launch, explosion and flare:
//     RunAndReplicate (host)       run it, then record() it - it goes to every player at the next network tick
//     Drop (connected joining game) the host's own will arrive: count it with note_dropped() and return
//     RunLocal                     offline, or a joining game that has lost the host (its battle goes on)
//   (Authority::host_outcome: what follows inside a replayed shot - fragments - is dropped too; the host sends those.)
//   Joining game: what arrives is replayed before the next simulation step, in the host's order, through the executor
//   (the engine's own routines) inside Authority::Injecting, with the host's description numbers turned into this game's.
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../shots.h"
#include <deque>

namespace fl {

class ShotSystem : public ISystem {
public:
    struct Stats {
        u64 made = 0, sent_events = 0, sent_bytes = 0, dropped_local = 0;
        u64 received = 0, replayed = 0, overflow = 0, not_from_host = 0;
        u64 refused[(int)IShotExecutor::Result::Count] = {};
        u64 by_kind[(int)ShotKind::Count] = {};
    };

    const char *name() const override { return "shots"; }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;
    void on_phase(Session &, Phase p) override { if (p == Phase::Menu) inbox_.clear(); }

    void set_executor(IShotExecutor *e) { executor_ = e; }
    // subject: the unit whose shot it is, 0 for none (off-map fire, a flare, an explosion of no vehicle)
    Verdict verdict(Session &s, EntityKey subject) const;
    void record(Session &s, ShotEvent e);
    void note_dropped() { stats_.dropped_local++; }
    const Stats &stats() const { return stats_; }
    size_t waiting() const { return inbox_.size(); }

    size_t max_waiting = 20000;      // a joining game that takes no steps (paused): the oldest go first
    size_t per_message = 256;        // events in one message
    double report_every = 10;        // seconds between log lines (when anything happened)

private:
    std::vector<ShotEvent> outbox_;
    std::deque<ShotEvent> inbox_;
    IShotExecutor *executor_ = nullptr;
    Stats stats_, reported_;
    double next_report_ = 0;
};

}  // namespace fl
