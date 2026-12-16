#include "seat_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>
#include <cstdio>

namespace fl {

void SeatSystem::on_player_joined(Session &s, int slot, bool)
{
    sent_.erase(slot);                             // every seat to him again at the next scan
    attempts_.clear();
    next_scan_ = 0;
    if (s.is_client()) look_now_ = true;
}

// Host, versus deployment over: the joining player's soldiers are the host's from now on - put where his game had them.
void SeatSystem::on_phase(Session &s, Phase p)
{
    Phase was = phase_;
    phase_ = p;
    seen_.clear();
    deployed_.clear();
    keep_until_ = -1;
    if (!s.is_host() || !access_ || was != Phase::Deployment || p == Phase::Deployment) return;
    Authority::Injecting replaying;
    const bool keep = p == Phase::InitialOrders && keep_deploy_seconds > 0;
    for (auto it = want_.begin(); it != want_.end();) {
        if (it->second.from != kHostSlot && s.authority().is_local(it->first)) {
            SeatResult r = access_->seat_to(it->first, it->second.seat);
            if (r == SeatResult::Moved) stats_.put_back++;
            else if (r == SeatResult::Failed) stats_.failed++;
            if (keep) deployed_[it->first] = it->second.seat;
            it = want_.erase(it);
        } else {
            ++it;
        }
    }
    if (!deployed_.empty()) keep_until_ = s.now() + keep_deploy_seconds;
}

void SeatSystem::net_tick(Session &s, double now)
{
    IWorld *w = s.world();
    if (access_ && w && w->in_battle() && now >= next_scan_ && !s.remote_slots().empty()) {
        next_scan_ = now + scan_every;
        const Authority &auth = s.authority();
        std::vector<UnitInfo> units;
        w->list_units(units);
        std::map<int, SeatsMsg> out;
        std::string moves;
        u32 moved = 0;
        for (const UnitInfo &u : units) {
            if (key_kind(u.key) != ENTITY_SOLDIER) continue;
            int owner = auth.owner_of(u.key);
            if (s.is_client() && owner != auth.local_slot) continue;      // a joining game sends only its own
            Seat seat;
            if (!access_->read(u.key, seat) || seat.station >= (int)kMaxStations) continue;
            if (s.is_host() && phase_ == Phase::Battle) {
                auto was = seen_.emplace(u.key, seat);
                if (!was.second && was.first->second != seat) {
                    const Seat old = was.first->second;
                    was.first->second = seat;
                    if (moved++ < 8) {
                        char t[96];
                        sprintf_s(t, "%s%x (player %d) %s %x", moved > 1 ? ", " : "", key_id(u.key), auth.commander_of(u.key),
                                  !seat.vehicle ? "out of" : old.vehicle == seat.vehicle ? "to another place in" : "into",
                                  key_id(seat.vehicle ? seat.vehicle : old.vehicle));
                        moves += t;
                    }
                }
            }
            for (int slot : s.remote_slots()) {
                if (slot == owner) continue;                               // never a player's own soldiers back to him
                auto &sent = sent_[slot];
                auto it = sent.find(u.key);
                if (it != sent.end() && it->second == seat) continue;
                out[slot].entries.push_back({ u.key, seat });
            }
        }
        if (moved) FL_INFO("seats: %u soldiers changed places: %s%s", moved, moves.c_str(), moved > 8 ? " ..." : "");
        for (auto &kv : out)
            for (size_t at = 0; at < kv.second.entries.size(); at += 1024) {
                SeatsMsg m;
                m.entries.assign(kv.second.entries.begin() + at, kv.second.entries.begin() + (std::min)(kv.second.entries.size(), at + 1024));
                if (!s.send_msg(kv.first, CH_EVENTS, MSG_SEATS, m)) continue;             // (tried again at the next scan)
                stats_.sent += m.entries.size();
                for (auto &e : m.entries) sent_[kv.first][e.soldier] = e.seat;
            }
    }
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.sent != b.sent || a.seated != b.seated || a.taken_out != b.taken_out || a.failed != b.failed || a.held != b.held)
        FL_INFO("seats: %.0f s: %llu seats sent; here %llu soldiers seated and %llu taken out as their deciding game has them, "
                "%llu could not be (%llu given up), %llu kept from leaving a vehicle they ride there", report_every, a.sent - b.sent,
                a.seated - b.seated, a.taken_out - b.taken_out, a.failed - b.failed, a.gave_up - b.gave_up, a.held - b.held);
    reported_ = stats_;
}

bool SeatSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type != MSG_SEATS) return false;
    SeatsMsg msg;
    if (!decode(m.data, msg)) return true;
    const Authority &auth = s.authority();
    for (const auto &e : msg.entries) {
        if (auth.owner_of(e.soldier) != from || auth.is_local(e.soldier)) {
            stats_.not_owner++;
            continue;
        }
        Want &w = want_[e.soldier];
        w.seat = e.seat;
        w.from = from;
        stats_.received++;
    }
    look_now_ = true;
    return true;
}

// true: look at him again next step
bool SeatSystem::visit(Session &s, EntityKey key, const Want &w, bool forgive, double now)
{
    const Authority &auth = s.authority();
    if (auth.is_local(key) || auth.owner_of(key) != w.from) return false;
    Seat here;
    bool known = access_->read(key, here);
    if (known && here == w.seat) {
        if (hold_riders && w.seat.vehicle && access_->cancel_leave(key)) stats_.held++;
        if (forgive) attempts_.erase(key);                 // (once a second: he has stayed there)
        return w.seat.vehicle != 0;
    }
    Attempt &a = attempts_[key];
    if (a.n && a.seat != w.seat) a.n = 0;
    if (a.n >= max_tries) return false;
    if (a.n && now - a.at < retry_after) return true;
    a.seat = w.seat;
    a.at = now;
    a.n++;
    SeatResult r = access_->seat_to(key, w.seat);
    if (r == SeatResult::Failed) stats_.failed++;
    else if (r == SeatResult::Moved) (w.seat.vehicle ? stats_.seated : stats_.taken_out)++;
    // (the engine can take a boarding into the vehicle's stations before the soldier's own fields show it: tried again
    // a second later, three times at most. One who sits right for a moment and is put elsewhere again at once counts too:
    // only the look at everyone, once a second, forgives)
    Seat after;
    if (a.n >= max_tries && !(access_->read(key, after) && after == w.seat)) stats_.gave_up++;
    return true;
}

void SeatSystem::pre_step(Session &s, double)
{
    IWorld *w = s.world();
    if (!access_ || !w || !w->in_battle()) return;
    double now = s.now();
    if (first_step_ < 0) first_step_ = now;
    if (keep_until_ >= 0) {
        Authority::Injecting replaying;
        for (auto it = deployed_.begin(); it != deployed_.end();) {
            Seat here;
            if (!access_->read(it->first, here) || here == it->second) { ++it; continue; }
            if (access_->seat_to(it->first, it->second) == SeatResult::Moved) stats_.put_back++;
            it = deployed_.erase(it);              // (once: after that he is his player's to order, or the game has a reason)
        }
        if (now > keep_until_ || deployed_.empty()) {
            FL_INFO("seats: deployment kept - %llu soldiers were put back where their player had them", stats_.put_back);
            deployed_.clear();
            keep_until_ = -1;
        }
    }
    if (want_.empty() || now - first_step_ < settle_seconds) return;
    const bool second = now >= next_all_, all_now = look_now_ || second;
    if (second) next_all_ = now + check_all_every;
    look_now_ = false;
    Authority::Injecting replaying;
    if (all_now) {
        watch_.clear();
        for (auto &kv : want_)
            if (visit(s, kv.first, kv.second, second, now)) watch_.push_back(kv.first);
    } else {
        size_t k = 0;
        for (EntityKey key : watch_) {
            auto it = want_.find(key);
            if (it != want_.end() && visit(s, key, it->second, false, now)) watch_[k++] = key;
        }
        watch_.resize(k);
    }
}

}  // namespace fl
