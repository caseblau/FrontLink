// Hits and soldiers' conditions between games (hits.h).
//   Engine hooks ask verdict() at each hit - from any thread: the engine strikes from worker threads too, so the answer
//   is kept ready (refreshed on the simulation's thread) and record() takes the lock.
//     RunAndReplicate (host)  record() it, then run it
//     Drop (connected joining game) note_dropped() and return: the host's arrives
//     RunLocal                offline, or a joining game that has lost its host
//   Host: sends the recorded hits each network tick; looks at its soldiers' conditions four times a second and sends
//         those that changed (another band, or by 0.02), that of every soldier just hit, and all of them to a player who
//         joins.
//   Joining game: carries out the host's hits before the next simulation step, in order, with description numbers made
//         this game's; then puts the host's condition back into every soldier whose condition it has (after a hit: the one
//         the host sends after it).
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../hits.h"
#include <atomic>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace fl {

class HitSystem : public ISystem {
public:
    struct Stats {
        u64 made = 0, sent_hits = 0, sent_bytes = 0, received = 0, applied = 0, overflow = 0, not_from_host = 0;
        u64 refused[(int)IHitExecutor::Result::Count] = {};
        u64 conditions_sent = 0, conditions_set = 0;
    };

    const char *name() const override { return "hits"; }
    void on_start(Session &s) override { refresh(s); }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_phase(Session &s, Phase) override { refresh(s); }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;

    void set_executor(IHitExecutor *e) { executor_ = e; }
    // any thread
    Verdict verdict() const { return (Verdict)verdict_.load(std::memory_order_relaxed); }
    void record(const HitEvent &h);
    void note_dropped() { dropped_.fetch_add(1, std::memory_order_relaxed); }

    const Stats &stats() const { return stats_; }
    u64 dropped_local() const { return dropped_.load(); }
    size_t waiting() const { return inbox_.size(); }

    double condition_every = 0.25;   // host: seconds between looks at the soldiers
    size_t max_waiting = 16384;
    double wait_for_numbers = 0;     // joining game: seconds the first hits wait for the host's number tables (the plugin: 10)
    double report_every = 10;

private:
    void refresh(Session &s);
    void send_conditions(Session &s, int slot, bool all);

    std::atomic<int> verdict_{ (int)Verdict::RunLocal };
    std::atomic<u64> dropped_{ 0 };
    std::mutex lock_;
    std::vector<HitEvent> outbox_;              // under lock_
    struct Incoming { HitEvent hit; u64 order; };
    struct Want { float condition = 0; u64 order = 0; };
    std::deque<Incoming> inbox_;
    u64 order_ = 0;                              // joining game: hits and conditions in the order they came
    double waiting_since_ = -1;
    std::unordered_map<EntityKey, float> sent_;  // host: the condition last sent of each soldier
    std::unordered_map<EntityKey, Want> want_;   // joining game: the host's condition of each soldier
    IHitExecutor *executor_ = nullptr;
    Stats stats_, reported_;
    u64 reported_dropped_ = 0;
    double next_conditions_ = 0, next_report_ = 0;
};

}  // namespace fl
