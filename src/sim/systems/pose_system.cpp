#include "pose_system.h"
#include "sight_system.h"
#include "../session.h"
#include "../../core/log.h"
#include "../../net/connection.h"
#include <algorithm>
#include <functional>

namespace fl {

static const size_t kMaxMessageBytes = 1000;       // one message fits one packet with room for headers

// a pose's size when encoded, at most (for packing)
static size_t pose_bound(const SoldierPose &p) { return 5 * 5 + 6 * 4 + 4 + p.group.size() + 2 + 5 * 4 + 6; }

void PoseSystem::on_player_joined(Session &s, int slot, bool)
{
    sent_.erase(slot);                             // everything to him again
    if (s.is_client()) {
        poses_.clear();
        guns_.clear();
    }
    follow_due_ = true;
}

bool PoseSystem::sends_to(Session &s, int slot, EntityKey key) const
{
    const Authority &auth = s.authority();
    int owner = auth.owner_of(key);
    if (owner == slot) return false;
    if (s.is_host()) return true;
    return slot == kHostSlot && owner == auth.local_slot;
}

// ---------------------------------------------------------------- the deciding game
void PoseSystem::net_tick(Session &s, double now)
{
    IWorld *w = s.world();
    if (access_ && w && w->in_battle() && !s.remote_slots().empty()) {
        std::vector<UnitInfo> units;
        w->list_units(units);
        // each unit read once a tick, whoever it goes to
        std::unordered_map<EntityKey, SoldierPose> pose_now;
        std::unordered_map<EntityKey, GunAngles> guns_now;
        u32 stamp = (u32)(s.now() * 1000.0);
        for (int slot : s.remote_slots()) {
            Connection *c = s.connection(slot);
            if (!c) continue;
            // a share of the line's rate for one tick, whatever the transforms have left of the tokens: they adapt to what is
            // spent, and the connection's pacing holds the sum to the rate
            // (saved up over the ticks, a message at a time: on a slow line a tick's share is less than one message)
            Peer &peer = sent_[slot];
            const double share = c->stats().rate / s.config().net_hz * budget_share;
            peer.allowance = (std::min)(peer.allowance + share, (std::max)(share, 2.0 * kMaxMessageBytes));
            PosesMsg msg;
            msg.stamp = stamp;
            std::vector<std::function<void()>> commit;
            size_t packed = 8;
            bool stop = false;
            auto flush = [&]() -> bool {
                if (msg.soldiers.empty() && msg.guns.empty()) return true;
                std::vector<u8> bytes = encode(msg);
                u32 token = !bytes.empty() && peer.allowance > 0 ? s.send_tracked(slot, CH_STATE, MSG_POSES, bytes) : 0;
                bool ok = token != 0;
                if (ok) {
                    peer.allowance -= (double)bytes.size();
                    for (auto &f : commit) f();
                    Peer::Flight fl;
                    fl.at = now;
                    for (auto &e : msg.soldiers) fl.soldiers.push_back(e.first);
                    for (auto &e : msg.guns) fl.vehicles.push_back(e.first);
                    if (peer.flight.size() > 512) peer.flight.clear();
                    peer.flight[token] = std::move(fl);
                    stats_.messages++;
                    stats_.bytes += bytes.size();
                    stats_.soldiers_sent += msg.soldiers.size();
                    stats_.guns_sent += msg.guns.size();
                } else {
                    stats_.budget_stops++;
                }
                msg.soldiers.clear();
                msg.guns.clear();
                commit.clear();
                packed = 8;
                return ok;
            };
            // what is due for him, most needed first: a soldier asked to do something else (or never sent), then turned guns
            // and drifted numbers (at most drift_every apart), then what is not exactly as sent after a second and the repeat
            // - within a rank the longest waiting first, so that a line too slow for everything still serves every unit
            struct Due { int rank; double since; EntityKey key; bool unseen; };
            SightSystem *sight = s.system<SightSystem>();
            std::vector<Due> due;
            for (const UnitInfo &u : units) {
                if (!sends_to(s, slot, u.key)) continue;
                if (key_kind(u.key) == ENTITY_SOLDIER) {
                    auto pn = pose_now.find(u.key);
                    if (pn == pose_now.end()) {
                        SoldierPose p;
                        if (!access_->read_pose(u.key, p)) continue;
                        p.sanitize();
                        pn = pose_now.emplace(u.key, p).first;
                    }
                    const SoldierPose &p = pn->second;
                    // (a soldier the player has not spotted is not drawn in his game: what he is asked to do goes at once, the
                    // rest with the repeat - and everything at once when he is spotted)
                    bool unseen = sight && sight->other_sees(s, slot, u.key) == 0;
                    auto it = peer.poses.find(u.key);
                    if (it == peer.poses.end()) { due.push_back({ 0, 1e9, u.key, unseen }); continue; }
                    const SentPose &was = it->second;
                    double since = now - was.at;
                    if (p.asked_differs(was.p) || (was.unseen && !unseen && !p.same(was.p))) due.push_back({ 0, since, u.key, unseen });
                    else if (!unseen && p.drifted(was.p) && since >= drift_every) due.push_back({ 1, since, u.key, unseen });
                    else if ((!unseen && !p.same(was.p) && since >= resend_inexact) || since >= resend_all + (key_id(u.key) % 32) * 0.04)
                        due.push_back({ 2, since, u.key, unseen });
                    else if (was.unseen != unseen) peer.poses[u.key].unseen = unseen;
                } else if (key_kind(u.key) == ENTITY_VEHICLE) {
                    auto gn = guns_now.find(u.key);
                    if (gn == guns_now.end()) {
                        GunAngles g;
                        if (!access_->read_guns(u.key, g) || !g.n) continue;
                        bool finite = true;
                        for (u32 k = 0; k < g.n; k++) finite = finite && std::isfinite(g.a[k][0]) && std::isfinite(g.a[k][1]);
                        if (!finite) continue;
                        gn = guns_now.emplace(u.key, g).first;
                    }
                    bool unseen = sight && sight->other_sees(s, slot, u.key) == 0;
                    auto it = peer.guns.find(u.key);
                    if (it == peer.guns.end()) { due.push_back({ 1, 1e9, u.key, unseen }); continue; }
                    double since = now - it->second.at;
                    bool moved = gn->second.moved(it->second.g);
                    if (moved && (!unseen || it->second.unseen != unseen)) due.push_back({ 1, since, u.key, unseen });
                    else if (since >= (unseen ? resend_all : guns_every)) due.push_back({ 2, since, u.key, unseen });
                }
            }
            std::sort(due.begin(), due.end(), [](const Due &a, const Due &b) { return a.rank != b.rank ? a.rank < b.rank : a.since > b.since; });
            for (const Due &d : due) {
                if (key_kind(d.key) == ENTITY_SOLDIER) {
                    const SoldierPose &p = pose_now[d.key];
                    if (packed + pose_bound(p) > kMaxMessageBytes && (stop = !flush())) break;
                    msg.soldiers.push_back({ d.key, p });
                    packed += pose_bound(p);
                    EntityKey k = d.key;
                    bool unseen = d.unseen;
                    commit.push_back([&peer, k, p, now, unseen] { SentPose &sp = peer.poses[k]; sp.p = p; sp.at = now; sp.unseen = unseen; });
                } else {
                    const GunAngles &g = guns_now[d.key];
                    if (packed + 6 + g.n * 8 > kMaxMessageBytes && (stop = !flush())) break;
                    msg.guns.push_back({ d.key, g });
                    packed += 6 + g.n * 8;
                    EntityKey k = d.key;
                    bool unseen = d.unseen;
                    commit.push_back([&peer, k, g, now, unseen] { SentGuns &sg = peer.guns[k]; sg.g = g; sg.at = now; sg.unseen = unseen; });
                }
            }
            if (!stop) flush();
            else if (peer.allowance <= 0) c->want_more();
        }
    }
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.messages != b.messages || a.received != b.received)
        FL_INFO("poses: %.0f s: %llu soldiers' animation and %llu vehicles' guns sent (%.1f KB/s, %llu waits for the line); "
                "%llu received, %llu older ones dropped; %zu soldiers followed here", report_every, a.soldiers_sent - b.soldiers_sent,
                a.guns_sent - b.guns_sent, (a.bytes - b.bytes) / 1024.0 / report_every, a.budget_stops - b.budget_stops,
                a.received - b.received, a.older - b.older, followed_);
    reported_ = stats_;
}

void PoseSystem::on_delivery(Session &, int slot, u32 token, bool delivered)
{
    auto pit = sent_.find(slot);
    if (pit == sent_.end()) return;
    Peer &peer = pit->second;
    auto it = peer.flight.find(token);
    if (it == peer.flight.end()) return;
    if (!delivered) {
        // what he has of these is unknown now: as if never sent (unless something newer went since)
        for (EntityKey k : it->second.soldiers) {
            auto p = peer.poses.find(k);
            if (p != peer.poses.end() && p->second.at == it->second.at) { peer.poses.erase(p); stats_.lost++; }
        }
        for (EntityKey k : it->second.vehicles) {
            auto g = peer.guns.find(k);
            if (g != peer.guns.end() && g->second.at == it->second.at) { peer.guns.erase(g); stats_.lost++; }
        }
    }
    peer.flight.erase(it);
}

// ---------------------------------------------------------------- the receiving game
bool PoseSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type != MSG_POSES) return false;
    PosesMsg msg;
    if (!decode(m.data, msg)) return true;
    const Authority &auth = s.authority();
    auto newer = [](u32 a, u32 b) { return (i32)(a - b) >= 0; };
    for (auto &e : msg.soldiers) {
        if (auth.owner_of(e.first) != from || auth.is_local(e.first)) { stats_.not_owner++; continue; }
        WantPose &w = poses_[e.first];
        if (w.from == from && !newer(msg.stamp, w.stamp)) { stats_.older++; continue; }
        w.p = e.second;
        w.stamp = msg.stamp;
        w.from = from;
        stats_.received++;
    }
    double now = s.now();
    for (auto &e : msg.guns) {
        if (auth.owner_of(e.first) != from || auth.is_local(e.first)) { stats_.not_owner++; continue; }
        WantGuns &w = guns_[e.first];
        bool first = w.from != from || w.cur.n != e.second.n;
        if (!first && !newer(msg.stamp, w.stamp)) { stats_.older++; continue; }
        if (!first) {
            double gap = now - w.at;
            if (gap > 0.005 && gap < 1.5) w.interval = w.interval > 0 ? w.interval + 0.2 * (gap - w.interval) : gap;
            w.prev = w.cur;
        }
        w.cur = e.second;
        if (first) w.prev = w.cur;
        w.at = now;
        w.stamp = msg.stamp;
        w.from = from;
        stats_.received++;
    }
    return true;
}

void PoseSystem::refresh_follow(Session &s)
{
    std::vector<EntityKey> follow;
    IWorld *w = s.world();
    bool on = s.connected() && s.authority().role != Role::Offline && w && w->in_battle();
    if (on) {
        std::vector<UnitInfo> units;
        w->list_units(units);
        units_seen_ = units.size();
        for (const UnitInfo &u : units)
            if (key_kind(u.key) == ENTITY_SOLDIER && !s.authority().is_local(u.key)) follow.push_back(u.key);
    }
    access_->follow(follow);
    followed_ = follow.size();
    stats_.follow_lists++;
}

void PoseSystem::pre_step(Session &s, double)
{
    if (!access_) return;
    double now = s.now();
    bool connected = s.connected();
    if (connected != was_connected_ || now >= next_follow_) follow_due_ = true;
    was_connected_ = connected;
    if (follow_due_) {                             // (whose a soldier is changes as deployment ends; new ones arrive)
        follow_due_ = false;
        next_follow_ = now + 1;
        refresh_follow(s);
    }
    IWorld *w = s.world();
    if (!connected || !w || !w->in_battle()) return;
    const Authority &auth = s.authority();
    Authority::Injecting replaying;
    for (auto &kv : poses_) {
        if (auth.is_local(kv.first) || auth.owner_of(kv.first) != kv.second.from) continue;
        if (access_->write_pose(kv.first, kv.second.p)) stats_.poses_put++;
    }
    for (auto &kv : guns_) {
        const WantGuns &g = kv.second;
        if (auth.is_local(kv.first) || auth.owner_of(kv.first) != g.from) continue;
        double span = g.interval > 0.03 ? g.interval : 1.0 / s.config().net_hz;
        float k = (float)std::min(1.0, std::max(0.0, (now - g.at) / span));
        GunAngles at = g.cur;
        for (u32 i = 0; i < at.n; i++)
            for (int j = 0; j < 2; j++) at.a[i][j] = angle_toward(g.prev.a[i][j], g.cur.a[i][j], k);
        if (access_->write_guns(kv.first, at)) stats_.guns_put++;
    }
}

}  // namespace fl
