#include "mapobj_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>

namespace fl {

static const size_t kMaxIn = 1 << 20;

void MapObjectSystem::set_access(IMapObjects *a)
{
    if (access_ && following_ && a != access_) access_->follow(false);
    access_ = a;
    following_ = false;
    sig_.clear();
    watch_.clear();
    waiting_.clear();
    in_.clear();
    pass_at_ = 0;
}

void MapObjectSystem::on_player_joined(Session &s, int slot, bool)
{
    if (s.is_host()) catching_up_[slot] = 0;        // every damaged object
}

// ---------------------------------------------------------------- host
void MapObjectSystem::send(Session &s, std::vector<ObjectState> &out, int slot)
{
    for (size_t at = 0; at < out.size(); at += kMaxObjectsPerMessage) {
        ObjectsMsg m;
        m.list.assign(out.begin() + at, out.begin() + std::min(out.size(), at + kMaxObjectsPerMessage));
        size_t bytes = encode(m).size();
        if (slot == kNoSlot) {
            s.broadcast_msg(CH_EVENTS, MSG_OBJECTS, m);
            size_t players = s.remote_slots().size();
            stats_.bytes += bytes * players;
            stats_.sent += m.list.size() * players;
        } else {
            s.send_msg(slot, CH_EVENTS, MSG_OBJECTS, m);
            stats_.bytes += bytes;
            stats_.sent += m.list.size();
        }
        stats_.messages++;
    }
    out.clear();
}

void MapObjectSystem::look_at(u32 i, std::vector<ObjectState> &out)
{
    ObjectState o;
    int r = access_->read(i, o);
    if (r < 0) return;
    stats_.looked++;
    if (r == 0) { sig_[i] = 0; return; }
    u32 sig = o.signature();
    if (sig == sig_[i]) return;
    sig_[i] = sig;
    out.push_back(o);
}

void MapObjectSystem::host_step(Session &s, double now)
{
    u32 n = access_->count();
    if (!n) return;
    if (sig_.size() != n) {                         // (another pool: everything again)
        sig_.assign(n, 0);
        watch_.clear();
        pass_at_ = 0;
        for (auto &c : catching_up_) c.second = 0;
    }
    std::vector<ObjectState> out;
    hit_list_.clear();
    access_->hits(hit_list_);
    stats_.hits += hit_list_.size();
    for (u32 i : hit_list_)
        if (i < n) watch_[i] = now + watch_for;
    if (!watch_.empty() && now >= next_watch_) {
        next_watch_ = now + watch_every;
        for (auto it = watch_.begin(); it != watch_.end();) {
            look_at(it->first, out);
            if (now >= it->second) it = watch_.erase(it);
            else ++it;
        }
    }
    if (pass_at_ || now >= next_pass_) {
        if (!pass_at_) next_pass_ = now + pass_every;
        u32 end = std::min(n, pass_at_ + pass_chunk);
        for (u32 i = pass_at_; i < end; i++) look_at(i, out);
        pass_at_ = end < n ? end : 0;
    }
    if (!out.empty() && !s.remote_slots().empty()) send(s, out, kNoSlot);
    out.clear();

    // a player who joined: every damaged object, as it is now
    for (auto it = catching_up_.begin(); it != catching_up_.end();) {
        u32 end = std::min(n, it->second + catch_up_chunk);
        for (u32 i = it->second; i < end; i++) {
            if (!sig_[i]) continue;
            ObjectState o;
            if (access_->read(i, o) == 1) out.push_back(o);
        }
        if (!out.empty()) send(s, out, it->first);
        if (end >= n) it = catching_up_.erase(it);
        else { it->second = end; ++it; }
    }
}

// ---------------------------------------------------------------- joining game
bool MapObjectSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type != MSG_OBJECTS) return false;
    ObjectsMsg msg;
    if (!decode(m.data, msg)) return true;
    if (from != kHostSlot || !s.is_client()) { stats_.not_host++; return true; }
    stats_.received += msg.list.size();
    if (in_.size() < kMaxIn) in_.insert(in_.end(), msg.list.begin(), msg.list.end());
    return true;
}

void MapObjectSystem::take(Session &, u32 index, const ObjectState &host, double now)
{
    u32 did = access_->apply(index, host);
    stats_.collapsed += (did & kObjCollapsed) != 0;
    stats_.hidden += (did & kObjHidden) != 0;
    stats_.moved += (did & kObjMoved) != 0;
    stats_.damaged += (did & kObjHealth) != 0;
    ObjectState here;
    if (access_->read(index, here) == 1 && here.caught_up(host)) { waiting_.erase(index); return; }
    double wait = did & kObjCollapsed ? collapse_settle : retry_every;     // (a ruin takes a moment: not hit twice)
    auto it = waiting_.find(index);
    if (it == waiting_.end() || it->second.host.signature() != host.signature()) {
        waiting_[index] = { host, now + wait, 1 };
    } else if (++it->second.tries > tries) {        // (its game will not take it further: left as it is)
        stats_.gave_up++;
        waiting_.erase(it);
    } else {
        it->second.next = now + wait;
    }
}

void MapObjectSystem::client_step(Session &s, double now)
{
    if (!in_.empty()) {
        std::vector<ObjectState> in;
        in.swap(in_);
        for (const ObjectState &o : in) {
            u32 index;
            if (!access_->find(o.cell, o.id, index)) { stats_.unknown++; continue; }
            take(s, index, o, now);
        }
    }
    std::vector<std::pair<u32, ObjectState>> due;
    for (auto &w : waiting_)
        if (now >= w.second.next) due.push_back({ w.first, w.second.host });
    for (auto &d : due) {
        stats_.retried++;
        take(s, d.first, d.second, now);
    }
}

void MapObjectSystem::pre_step(Session &s, double)
{
    if (!access_) return;
    IWorld *w = s.world();
    bool battle = w && w->in_battle();
    double now = s.now();
    if (s.is_host()) {
        if (battle) host_step(s, now);
        return;
    }
    bool follow = s.connected() && battle;          // (without a host this game hits its own objects again)
    if (follow != following_) {
        access_->follow(follow);
        following_ = follow;
        if (!follow) { waiting_.clear(); in_.clear(); }
    }
    if (follow) client_step(s, now);
}

void MapObjectSystem::net_tick(Session &, double now)
{
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.sent != b.sent)
        FL_INFO("objects: %.0f s: %llu objects hit, %llu looked at; %llu objects' states sent (%llu bytes)", report_every,
                a.hits - b.hits, a.looked - b.looked, a.sent - b.sent, a.bytes - b.bytes);
    if (a.received != b.received || a.retried != b.retried)
        FL_INFO("objects: %.0f s: %llu taken from the host (%llu collapsed, %llu hidden, %llu moved, %llu damaged, %llu not found, "
                "%llu tried again, %llu left), %zu not yet as on the host", report_every, a.received - b.received,
                a.collapsed - b.collapsed, a.hidden - b.hidden, a.moved - b.moved, a.damaged - b.damaged, a.unknown - b.unknown,
                a.retried - b.retried, a.gave_up - b.gave_up, waiting_.size());
    reported_ = stats_;
}

}  // namespace fl
