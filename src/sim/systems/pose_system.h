// Soldiers' animation and vehicles' gun angles between games (pose.h).
//   The deciding game (Authority::owner_of) reads its soldiers' animation records and its vehicles' guns at every
//   network tick and sends each player what is due for him, most needed first, within budget_share of the line's rate:
//     a soldier - what he is asked to do when it changes, numbers that drift when they have moved enough (drift_every
//       apart at most), anything not exactly as sent after a second, all of it every three seconds;
//     a vehicle's guns - when they have turned (0.0005 rad), and every second.
//   (Unsent because the budget ran out stays due, longest-waiting first next tick.) The host sends every unit to every player but
//   the one who decides it; a joining game sends its own (versus deployment) to the host.
//   The receiving game holds back its own soldier code's orders for every soldier it does not decide (IPoses::follow),
//   writes the newest values it has into each before every step, and turns each vehicle's guns from the angles before to
//   the newest over the time between two messages.
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../pose.h"
#include <map>
#include <unordered_map>

namespace fl {

class PoseSystem : public ISystem {
public:
    struct Stats {
        u64 soldiers_sent = 0, guns_sent = 0, messages = 0, bytes = 0, budget_stops = 0, lost = 0;
        u64 received = 0, older = 0, not_owner = 0, poses_put = 0, guns_put = 0, follow_lists = 0;
    };

    const char *name() const override { return "poses"; }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &, int slot) override { sent_.erase(slot); }
    void on_phase(Session &, Phase) override { follow_due_ = true; }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;
    // a lost message (or one the line had no room for this tick): what it carried is due again at once
    void on_delivery(Session &s, int slot, u32 token, bool delivered) override;

    void set_access(IPoses *a) { access_ = a; follow_due_ = true; }
    const Stats &stats() const { return stats_; }
    size_t followed() const { return followed_; }

    double resend_inexact = 1, resend_all = 3, guns_every = 1, drift_every = 1.0 / 15;
    double budget_share = 0.3;          // of the line's rate for a tick (the transforms have the rest)
    double report_every = 10;

private:
    struct SentPose { SoldierPose p; double at = -1e9; bool unseen = false; };
    struct SentGuns { GunAngles g; double at = -1e9; bool unseen = false; };
    struct Peer {
        std::unordered_map<EntityKey, SentPose> poses;
        std::unordered_map<EntityKey, SentGuns> guns;
        struct Flight { double at; std::vector<EntityKey> soldiers, vehicles; };
        std::unordered_map<u32, Flight> flight;      // sent, fate not known yet (by delivery token)
        double allowance = 0;                        // bytes he may still be sent; below zero: a message paid back
    };
    struct WantPose { SoldierPose p; u32 stamp = 0; int from = kNoSlot; };
    struct WantGuns { GunAngles prev, cur; double at = 0, interval = 0; u32 stamp = 0; int from = kNoSlot; };
    bool sends_to(Session &s, int slot, EntityKey key) const;
    void refresh_follow(Session &s);

    IPoses *access_ = nullptr;
    std::map<int, Peer> sent_;
    std::unordered_map<EntityKey, WantPose> poses_;
    std::unordered_map<EntityKey, WantGuns> guns_;
    bool follow_due_ = true, was_connected_ = false;
    size_t followed_ = 0, units_seen_ = 0;
    double next_follow_ = 0, next_report_ = 0;
    Stats stats_, reported_;
};

}  // namespace fl
