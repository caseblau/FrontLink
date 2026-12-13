#include "clock_system.h"
#include "chat_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>
#include <cmath>

namespace fl {

double ClockSystem::host_time(double now) const
{
    if (!have_clock_) return 0;
    return clock_host_time_ + (paused_ ? 0 : (now - clock_received_at_) * speed_);
}

void ClockSystem::on_player_joined(Session &s, int slot, bool)
{
    lost_.erase(slot);
    asked_dirty_ = true;
    if (s.is_client()) fresh_ = false;           // back with the host: its clock is the one of before until it says
}

void ClockSystem::on_player_left(Session &s, int slot)
{
    wishes_.erase(slot);
    times_.erase(slot);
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
    if (m.type == MSG_PLAYER_TIME && s.is_host()) {
        PlayerTimeMsg t;
        if (!decode(m.data, t)) return true;
        Connection *conn = s.connection(from);
        times_[from] = { t.ms / 1000.0 + (paused_ || !conn ? 0 : conn->stats().rtt / 2 * speed_), s.now(), t.fps };
        return true;
    }
    if (m.type == MSG_CLOCK_WISHES && s.is_client()) {
        ClockWishesMsg w;
        if (decode(m.data, w)) asked_ = w;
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
        have_clock_ = fresh_ = true;
        if (c.phase == Phase::Battle && !c.paused && c.host_time > 0) play_.hear(c.host_time, c.speed, s.now());
        s.set_phase(c.phase);
        return true;
    }
    return false;
}

void ClockSystem::net_tick(Session &s, double)
{
    if (s.is_host()) {
        paused_ = local_.want_pause && !ending_;
        send_wishes(s);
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
        const double dt = last_tick_ >= 0 ? now - last_tick_ : 0;
        if (waiting_) waited_ += dt;
        last_tick_ = now;
        waiting_ = (u32)lost_.size();
        wait_left_ = left;
        waiting_text_ = waiting_ ? "Waiting for " + names + " to come back (" + std::to_string(left) + " s)" : "";
        paused_ = paused_ || waiting_ > 0;
        work_up(s, dt);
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
        if (driven_at_ >= 0 && s.now() - driven_at_ < 1) {       // (only a game whose clock follows: the host waits for it)
            PlayerTimeMsg t;
            t.ms = (u32)(driven_time_ * 1000.0 + 0.5);
            t.fps = (u32)clamp(fps_, 0, 255);
            s.send_msg(kHostSlot, CH_LATEST, MSG_PLAYER_TIME, t);
        }
    }
}

// Each step of speed makes every frame carry more of the battle: the frames a second tell when a PC has had enough.
void ClockSystem::work_up(Session &s, double dt)
{
    const float want = clamp(local_.want_speed, 0.1f, 8.0f);
    if (want <= 1 || want <= speed_) {              // slower, or normal: at once
        speed_ = want;
        held_ = false;
        return;
    }
    if (speed_ < 1) speed_ = 1;
    if (paused_ || !(dt > 0)) return;
    auto few = [](u32 fps) { return fps > 0 && fps <= 30; };
    bool hold = few((u32)(std::max)(fps_, 0));
    std::string who = hold ? "this game" : "";
    for (int slot : s.remote_slots()) {
        auto it = times_.find(slot);
        if (hold || it == times_.end() || s.now() - it->second.heard > 3 || !few(it->second.fps)) continue;
        hold = true;
        who = "the game of " + s.player_name(slot);
    }
    if (hold != held_) {
        held_ = hold;
        if (hold) FL_INFO("clock: speed held at x%.2f on the way to x%.1f - %s draws 30 frames a second or fewer", speed_, want, who.c_str());
        else FL_INFO("clock: working up to x%.1f again from x%.2f", want, speed_);
    }
    if (hold) return;
    speed_ += 0.25f * (want - speed_) * (float)(std::min)(dt, 0.25);
    if (want - speed_ < 0.02f) speed_ = want;
}

void ClockSystem::send_wishes(Session &s)
{
    const float set = clamp(local_.want_speed, 0.1f, 8.0f);
    ClockWishesMsg w;
    auto note = [&w, set](int slot, const PlayerWishMsg &p) {
        if (slot < 0 || slot > 63) return;
        const u64 bit = 1ull << slot;
        w.players |= bit;
        if (p.want_pause) w.pausing |= bit;
        if (std::fabs(p.want_speed - 1) > 0.02f && std::fabs(p.want_speed - set) > 0.02f) w.speeding |= bit;     // (not the one the host has set)
    };
    note(kHostSlot, local_);
    for (int slot : s.remote_slots()) {
        auto it = wishes_.find(slot);
        note(slot, it != wishes_.end() ? it->second : PlayerWishMsg());
    }
    if (!asked_dirty_ && w == asked_) return;
    asked_ = w;
    asked_dirty_ = false;
    s.broadcast_msg(CH_EVENTS, MSG_CLOCK_WISHES, w);
}

// a little faster or slower until this game's battle time meets the host's (at most 4x, at least 0.25x)
float ClockSystem::catch_up(double error) const { return (float)clamp(1.0 + error * 0.5, 0.25, 4.0); }

bool ClockSystem::drive(Session &s, double sim_time, ClockDrive &out)
{
    bool shared = s.is_host() ? drive_host(s, sim_time, out) : s.is_client() && drive_client(s, sim_time, out);
    if (out.speed < 0.1f) out.speed = 0.1f;
    driven_at_ = shared ? s.now() : -1;
    driven_time_ = s.world() ? s.world()->sim_time() : sim_time;
    return shared;
}

bool ClockSystem::drive_host(Session &s, double sim_time, ClockDrive &out)
{
    std::vector<int> players = s.remote_slots();
    if (players.empty() && lost_.empty()) return false;
    const double now = s.now(), unit = (std::max)(1.0, (double)speed_);
    double scale = 1;
    int slow = -1;
    for (int slot : players) {
        auto it = times_.find(slot);
        if (it == times_.end() || now - it->second.heard > 3) continue;        // still loading, or an older FrontLink
        double lead = sim_time - it->second.at;
        if (lead > 20 * unit) continue;                                        // he takes this game's time over instead
        double k = clamp(1.0 - (lead - 0.4 * unit) / (0.5 * unit), 0.0, 1.0);
        if (k < scale) { scale = k; slow = slot; }
    }
    if (scale >= 0.5 || paused_) slow_since_ = -1;
    else if (slow_since_ < 0) slow_since_ = now;
    slow_slot_ = slow;
    out.speed = speed_;
    out.paused = paused_;
    out.scale = (float)scale;
    return true;
}

bool ClockSystem::drive_client(Session &s, double sim_time, ClockDrive &out)
{
    if (!have_clock_) return false;
    const double now = s.now();
    out.speed = speed_;
    out.most = 0.25f;                              // (it decides nothing: it catches up, the host's game would run late)
    if (!s.connected()) {
        if (wait_for_lost <= 0 || !s.client() || s.client()->state() == ClientState::Rejected) return false;
        if (host_lost_at_ < 0) {
            host_lost_at_ = now;
            FL_INFO("clock: the host is lost - this battle waits for it at most %.0f s", wait_for_lost);
        }
        out.paused = true;
        return now - host_lost_at_ < wait_for_lost;
    }
    host_lost_at_ = -1;
    if (s.authority().phase != Phase::Battle) return false;
    if (!fresh_) { out.paused = true; return true; }
    const double host = host_time(now);
    double error = host - sim_time;
    if (!adopted_ || std::fabs(error) > 20 * (std::max)(1.0, (double)speed_)) {
        if (s.world() && s.world()->set_sim_time(host)) {
            if (std::fabs(error) > 2) FL_INFO("clock: taking over the host's battle time (%.1f s, was %.1f s)", host, sim_time);
            error = 0;
        }
        adopted_ = true;
    }
    catchup_ = catch_up(error);
    out.paused = paused_;
    out.scale = catchup_;
    return true;
}

std::string ClockSystem::status(Session &s) const
{
    if (host_lost_at_ >= 0 && s.is_client() && driven_at_ >= 0)
        return "The host is lost - this battle waits for it (" + std::to_string((int)std::ceil((std::max)(0.0, wait_for_lost - (s.now() - host_lost_at_)))) + " s)";
    if (driven_at_ < 0 || s.local_slot() < 0 || s.local_slot() > 63) return "";
    const u64 me = 1ull << s.local_slot();
    auto names = [&s](u64 slots) {
        std::string t;
        for (int slot = 0; slot < 64; slot++) if (slots >> slot & 1) t += (t.empty() ? "" : ", ") + shown_name(s, slot);
        return t;
    };
    auto asks = [](u64 slots) { return (slots & (slots - 1)) ? " ask" : " asks"; };
    const u64 players = asked_.players, pausing = asked_.pausing & players, speeding = asked_.speeding & players;
    const bool host = s.is_host();
    if (pausing & 1) return host ? "You paused the battle for everyone - press pause to go on" : names(1) + " paused the battle";
    if (host && pausing) return names(pausing) + asks(pausing) + " for a pause - it is yours to give";
    if (pausing & me) return "You asked " + names(1) + " for a pause";
    if (slow_since_ >= 0 && s.now() - slow_since_ > 1 && slow_slot_ > 0)
        return "Slowed down: the game of " + shown_name(s, slow_slot_) + " cannot keep up";
    if (host && speeding) return names(speeding) + asks(speeding) + " for another speed - it is yours to set";
    if (speeding & me) return "You asked " + names(1) + " for another speed";
    return "";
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
    catchup_ = catch_up(host_time(s.now()) - sim_time);
    w->set_time_scale(speed_ * catchup_, paused_);
}

}  // namespace fl
