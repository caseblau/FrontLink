#include "clock_system.h"
#include "../session.h"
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
        ClockMsg c;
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
