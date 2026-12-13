#include "stats_system.h"
#include "number_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>

namespace fl {

static const size_t kMaxLog = 200000, kMaxIn = 1 << 18;

void StatsSystem::set_access(IStatistics *a)
{
    if (access_ && following_ && a != access_) access_->follow(false);
    access_ = a;
    following_ = false;
    log_.clear();
    in_.clear();
    last_ = 0;
}

// ---------------------------------------------------------------- host
void StatsSystem::send(Session &s, int slot, u32 from_seq)
{
    for (size_t at = from_seq - 1; at < log_.size(); at += kMaxStatsPerMessage) {
        StatsMsg m;
        m.first = (u32)at + 1;
        m.events.assign(log_.begin() + at, log_.begin() + std::min(log_.size(), at + kMaxStatsPerMessage));
        size_t bytes = encode(m).size();
        if (slot == kNoSlot) {
            size_t players = s.remote_slots().size();
            s.broadcast_msg(CH_EVENTS, MSG_STATS, m);
            stats_.bytes += bytes * players;
            stats_.sent += m.events.size() * players;
        } else {
            s.send_msg(slot, CH_EVENTS, MSG_STATS, m);
            stats_.bytes += bytes;
            stats_.sent += m.events.size();
        }
        stats_.messages++;
    }
}

void StatsSystem::on_player_joined(Session &s, int slot, bool)
{
    // (each game keeps what it has had: the whole log, it takes those it has not)
    if (s.is_host() && !log_.empty()) send(s, slot, 1);
}

void StatsSystem::flush(Session &s)
{
    if (!access_ || !s.is_host()) return;
    std::vector<StatEvent> out;
    access_->taken(out);
    if (out.empty() || log_.size() >= kMaxLog) return;
    u32 first = (u32)log_.size() + 1;
    out.resize(std::min(out.size(), kMaxLog - log_.size()));
    log_.insert(log_.end(), out.begin(), out.end());
    if (!s.remote_slots().empty()) send(s, kNoSlot, first);
}

void StatsSystem::net_tick(Session &s, double now)
{
    flush(s);
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.sent != b.sent || a.received != b.received)
        FL_INFO("stats: %.0f s: %llu statistics events sent (%llu bytes); %llu received, %llu made here, %llu for units not here, "
                "%llu had already", report_every, a.sent - b.sent, a.bytes - b.bytes, a.received - b.received,
                a.applied - b.applied, a.missing - b.missing, a.had - b.had);
    reported_ = stats_;
}

// ---------------------------------------------------------------- joining game
bool StatsSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type != MSG_STATS) return false;
    StatsMsg msg;
    if (!decode(m.data, msg)) return true;
    if (from != kHostSlot || !s.is_client()) { stats_.not_host++; return true; }
    stats_.received += msg.events.size();
    for (size_t i = 0; i < msg.events.size() && in_.size() < kMaxIn; i++) {
        u32 seq = msg.first + (u32)i;
        if (seq <= last_) { stats_.had++; continue; }
        in_.push_back({ seq, std::move(msg.events[i]) });
    }
    return true;
}

void StatsSystem::pre_step(Session &s, double)
{
    if (!access_ || !s.is_client()) return;
    IWorld *w = s.world();
    bool follow = s.connected() && w && w->in_battle();
    if (follow != following_) {
        access_->follow(follow);
        following_ = follow;
    }
    if (!follow || in_.empty()) return;
    // (in number order; one sent twice - the whole log after a new connection - is made once)
    std::stable_sort(in_.begin(), in_.end(), [](const std::pair<u32, StatEvent> &a, const std::pair<u32, StatEvent> &b) { return a.first < b.first; });
    NumberSystem *numbers = s.system<NumberSystem>();
    size_t k = 0;
    for (; k < in_.size(); k++) {
        u32 seq = in_[k].first;
        if (seq <= last_) { stats_.had++; continue; }
        if (seq != last_ + 1) break;               // (one before it is still on its way)
        StatEvent e = in_[k].second;
        if (e.kind == StatKind::Hit && numbers) {
            if (e.ammo != kNoDesc) e.ammo = numbers->to_local(e.ammo);
            if (e.desc2 != kNoDesc) e.desc2 = numbers->to_local(e.desc2);
        }
        StatDone r;
        {
            Authority::Injecting replaying;
            r = access_->apply(e);
        }
        if (r == StatDone::NotReady) break;
        if (r == StatDone::Missing) stats_.missing++;
        else stats_.applied++;
        last_ = seq;
    }
    in_.erase(in_.begin(), in_.begin() + k);
}

}  // namespace fl
