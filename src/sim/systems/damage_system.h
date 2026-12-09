// Vehicle damage between games (damage.h).
//   Host: four times a second reads every vehicle; the first time one differs from how the battle began it is sent
//         whole, then only its changes (reliable, in order). Track breaks (from the break hook, any thread) go out at
//         each tick, before the damage that shows them. A player who joins gets every vehicle sent so far, whole.
//   Joining game, before every step: the host's breaks made through the engine's routine; then per vehicle the tracks
//         reconciled with the host's (repair progress taken, kept short of done; a repair the host finished done here;
//         a break that never came made after 2 s at the first wheel - as after joining late); the modules, the second
//         list and the hatches put in when new ones came and every half second (nothing here changes them otherwise:
//         this game's own hits are dropped).
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../damage.h"
#include <atomic>
#include <map>
#include <mutex>
#include <unordered_map>

namespace fl {

class DamageSystem : public ISystem {
public:
    struct Stats {
        u64 vehicles_sent = 0, full_sent = 0, bytes = 0, breaks_sent = 0;
        u64 updates_in = 0, updates_refused = 0, values_put = 0, mismatched = 0, breaks_made = 0, breaks_late = 0;
        u64 repairs_done = 0, progress_set = 0, not_from_host = 0;
    };

    const char *name() const override { return "damage"; }
    void on_start(Session &s) override { refresh(s); }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_phase(Session &s, Phase) override { refresh(s); }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;

    void set_access(IVehicleDamage *a) { access_ = a; }
    // the break hook, any thread
    Verdict verdict() const { return (Verdict)verdict_.load(std::memory_order_relaxed); }
    void record_break(const TrackBreak &b);
    void note_dropped_break() { dropped_breaks_.fetch_add(1, std::memory_order_relaxed); }

    const Stats &stats() const { return stats_; }
    u64 dropped_breaks() const { return dropped_breaks_.load(); }
    bool has_host_state(EntityKey k) const { return want_.count(k) != 0; }

    double scan_every = 0.25, put_every = 0.5, missing_break_after = 2, repair_fallback_after = 0.5;
    double report_every = 10;

private:
    struct Want {
        VehicleDamage d;
        bool fresh = true;
        double put_at = -1;
    };
    void refresh(Session &s);
    void scan(Session &s);
    void reconcile_tracks(Session &s, EntityKey key, Want &w);

    std::atomic<int> verdict_{ (int)Verdict::RunLocal };
    std::atomic<u64> dropped_breaks_{ 0 };
    std::mutex lock_;
    std::vector<TrackBreak> breaks_out_;                       // under lock_
    std::vector<TrackBreak> breaks_in_;
    std::unordered_map<EntityKey, VehicleDamage> start_;       // host: each vehicle as the battle began (never sent)
    std::map<EntityKey, VehicleDamage> sent_;                  // host: as last sent to everybody
    std::unordered_map<EntityKey, Want> want_;                 // joining game: the host's
    std::unordered_map<u64, double> missing_since_, finishing_since_;     // (vehicle, track) timers, joining game
    IVehicleDamage *access_ = nullptr;
    Stats stats_, reported_;
    double next_scan_ = 0, next_report_ = 0;
};

}  // namespace fl
