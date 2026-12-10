#include "clock_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>
#include <cmath>

namespace fl {

void ClockSystem::decide(const std::vector<PlayerWishMsg> &wishes, float &speed, bool &paused)
{
    paused = !wishes.empty();
    bool all_faster = !wishes.empty(), all_slower = !wishes.empty();
    float fastest_common = 8, slowest_common = 0;
    for (const auto &w : wishes) {
        paused = paused && w.want_pause;
        all_faster = all_faster && w.want_speed > 1.001f;
        all_slower = all_slower && w.want_speed < 0.999f;
        fastest_common = (std::min)(fastest_common, w.want_speed);
        slowest_common = (std::max)(slowest_common, w.want_speed);
    }
    speed = all_faster ? fastest_common : all_slower ? slowest_common : 1.0f;
}

bool ClockSystem::everyone_ready(Phase phase) const
{
    if (local_.ready_phase <= (u8)phase) return false;
    for (const auto &w : wishes_) if (w.second.ready_phase <= (u8)phase) return false;
    return true;
}

double ClockSystem::host_time(double now) const
{
    if (!have_clock_) return 0;
    return clock_host_time_ + (paused_ ? 0 : (now - clock_received_at_) * speed_);
}

void ClockSystem::on_player_left(Session &s, int slot)
{
    wishes_.erase(slot);
    Phase ph = s.authority().phase;
    // only someone lost, whose slot the host keeps (not one who left on purpose: his slot is gone)
    if (!s.is_host() || wait_for_lost <= 0 || (ph != Phase::InitialOrders && ph != Phase::Battle)) return;
    const Peer *p = s.server() ? s.server()->peer(slot) : nullptr;
    if (!p || p->connected) return;
    lost_[slot] = s.now();
    waits_++;
    FL_INFO("clock: %s lost - the battle waits for him at most %.0f s", s.player_name(slot).c_str(), wait_for_lost);
}

bool ClockSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type == MSG_PLAYER_WISH && s.is_host()) {
        PlayerWishMsg w;
        if (decode(m.data, w)) wishes_[from] = w;
        return true;
    }
    if (m.type == MSG_CLOCK && s.is_client()) {
        ClockMsg c;
        if (!decode(m.data, c)) return true;
        Connection *conn = s.connection(kHostSlot);
        double half_rtt = conn ? conn->stats().rtt / 2 : 0;
        speed_ = c.speed;
        paused_ = c.paused;
        waiting_ = c.waiting;
        wait_left_ = c.wait_left;
        waiting_text_ = c.waiting ? (c.waiting == 1 ? std::string("Waiting for a player to come back") : "Waiting for " +
                                     std::to_string(c.waiting) + " players to come back") + " (" + std::to_string(c.wait_left) + " s)" : "";
        clock_host_time_ = c.host_time + (c.paused ? 0 : half_rtt * c.speed);
        clock_received_at_ = s.now();
        have_clock_ = true;
        s.set_phase(c.phase);
        return true;
    }
    return false;
}

void ClockSystem::net_tick(Session &s, double)
{
    if (s.is_host()) {
        std::vector<PlayerWishMsg> all{ local_ };
        for (int slot : s.remote_slots()) {
            auto it = wishes_.find(slot);
            all.push_back(it != wishes_.end() ? it->second : PlayerWishMsg());
        }
        decide(all, speed_, paused_);
        // waiting for the lost: those back, gone for good, or waited for long enough drop out
        double now = s.now();
        u32 left = 0;
        std::string names;
        for (auto it = lost_.begin(); it != lost_.end();) {
            const Peer *p = s.server() ? s.server()->peer(it->first) : nullptr;
            if (!p || p->connected || now - it->second >= wait_for_lost) {
                if (p && !p->connected) FL_WARN("clock: waited %.0f s for %s - the battle goes on", wait_for_lost, s.player_name(it->first).c_str());
                it = lost_.erase(it);
                continue;
            }
            left = (std::max)(left, (u32)std::ceil(wait_for_lost - (now - it->second)));
            names += (names.empty() ? "" : ", ") + s.player_name(it->first);
            ++it;
        }
        if (waiting_ && last_tick_ >= 0) waited_ += now - last_tick_;
        last_tick_ = now;
        waiting_ = (u32)lost_.size();
        wait_left_ = left;
        waiting_text_ = waiting_ ? "Waiting for " + names + " to come back (" + std::to_string(left) + " s)" : "";
        paused_ = paused_ || waiting_ > 0;
        ClockMsg c;
        c.waiting = waiting_;
        c.wait_left = wait_left_;
        c.host_time = s.world() ? s.world()->sim_time() : 0;
        c.speed = speed_;
        c.paused = paused_;
        c.phase = s.authority().phase;
        s.broadcast_msg(CH_LATEST, MSG_CLOCK, c);
    } else if (s.connected()) {
        s.send_msg(kHostSlot, CH_LATEST, MSG_PLAYER_WISH, local_);
    }
}

void ClockSystem::pre_step(Session &s, double sim_time)
{
    IWorld *w = s.world();
    if (!w) return;
    if (s.is_host()) {
        w->set_time_scale(speed_, paused_);
        return;
    }
    if (!have_clock_) return;
    // run a little faster or slower until this game's battle time meets the host's (at most 4x, at least 0.25x)
    double error = host_time(s.now()) - sim_time;
    catchup_ = (float)clamp(1.0 + error * 0.5, 0.25, 4.0);
    w->set_time_scale(speed_ * catchup_, paused_);
}

}  // namespace fl
