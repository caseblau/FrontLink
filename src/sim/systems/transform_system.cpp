#include "transform_system.h"
#include "clock_system.h"
#include "sight_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>

namespace fl {

static const size_t kMaxMessageBytes = 1000;       // one transforms message fits one packet with room for headers
static const size_t kEntryEstimate = 26;           // bytes, for planning; the real size is measured when encoding

void TransformSystem::on_start(Session &s)
{
    clock_ = s.system<ClockSystem>();
    phase_ = s.authority().phase;
    if (s.is_host() && s.world() && s.world()->in_battle()) build_manifest(s);
}

void TransformSystem::on_phase(Session &s, Phase p)
{
    Phase was = phase_;
    phase_ = p;
    if (p != Phase::Deployment) {
        if (!placed_.empty()) FL_INFO("transforms: deployment over - %zu units placed here go to the host's game", placed_.size());
        placed_.clear();
        written_.clear();
    }
    // the unit list is taken when the battle scene exists; a new battle gets a new list
    if (s.is_host() && p == Phase::Deployment) {
        deployed_.clear();
        keep_until_ = -1;
        build_manifest(s);
    }
    if (s.is_host() && was == Phase::Deployment && p != Phase::Deployment && !deployed_.empty() && keep_deploy_seconds > 0) {
        keep_until_ = s.now() + keep_deploy_seconds;
        FL_INFO("transforms: deployment over - %zu of the joining players' units are kept where they placed them for %.0f s",
                deployed_.size(), keep_deploy_seconds);
    }
}

void TransformSystem::keep_deployment(Session &s, IWorld &w)
{
    if (s.now() > keep_until_) {
        FL_INFO("transforms: deployment kept - %llu times a unit was put back", (unsigned long long)deploy_put_back_);
        keep_until_ = -1;
        deployed_.clear();
        return;
    }
    for (auto &kv : deployed_) {
        if (kv.first >= keys_.size()) continue;
        Transform cur, want = kv.second;
        if (!w.read_transform(keys_[kv.first], cur)) continue;
        if ((cur.pos - want.pos).length() <= keep_deploy_distance && quat_angle(cur.rot, want.rot) <= 0.1f) continue;
        want.lin = Transform().lin;              // placed, standing
        want.ang = Transform().ang;
        if (w.write_transform(keys_[kv.first], want)) deploy_put_back_++;
    }
}


void TransformSystem::build_manifest(Session &s)
{
    std::vector<UnitInfo> units;
    s.world()->list_units(units);
    keys_.clear();
    for (const UnitInfo &u : units) keys_.push_back(u.key);
    std::sort(keys_.begin(), keys_.end());
    epoch_++;
    index_of_.clear();
    for (u32 i = 0; i < keys_.size(); i++) index_of_[keys_[i]] = i;
    buffers_.assign(keys_.size(), InterpBuffer());
    current_.assign(keys_.size(), Transform());
    have_current_.assign(keys_.size(), false);
    for (auto &p : peers_) p.second = PeerState();
    FL_INFO("transforms: manifest %u with %zu units", epoch_, keys_.size());
    for (int slot : s.remote_slots()) send_manifest(s, slot);
}

void TransformSystem::send_manifest(Session &s, int slot)
{
    if (keys_.empty()) return;
    EntityManifestMsg m;
    m.epoch = epoch_;
    m.keys = keys_;
    PeerState &p = peers_[slot];
    p.manifest_sent = s.send_msg(slot, CH_BULK, MSG_ENTITY_MANIFEST, m);
    p.priority.assign(keys_.size(), 1.0f);
    p.last_sent.assign(keys_.size(), Transform());
    p.last_sent_at.assign(keys_.size(), -1.0);
    p.flight.clear();
}

void TransformSystem::on_player_joined(Session &s, int slot, bool)
{
    if (s.is_host()) {
        peers_[slot] = PeerState();
        send_manifest(s, slot);        // a resumed player starts again from the manifest too
    } else {
        peers_.clear();                // the client's only peer is the host; it starts over when the manifest comes
    }
}

bool TransformSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type == MSG_ENTITY_MANIFEST) {
        if (s.is_host()) return true;              // only the host makes manifests
        EntityManifestMsg man;
        if (!decode(m.data, man)) return true;
        keys_ = man.keys;
        epoch_ = man.epoch;
        index_of_.clear();
        for (u32 i = 0; i < keys_.size(); i++) index_of_[keys_[i]] = i;
        buffers_.assign(keys_.size(), InterpBuffer());
        current_.assign(keys_.size(), Transform());
        have_current_.assign(keys_.size(), false);
        placed_.clear();
        written_.clear();
        PeerState &p = peers_[kHostSlot];
        p = PeerState();
        p.manifest_sent = true;
        p.priority.assign(keys_.size(), 1.0f);
        p.last_sent.assign(keys_.size(), Transform());
        p.last_sent_at.assign(keys_.size(), -1.0);
        FL_INFO("transforms: manifest %u with %zu units from the host", epoch_, keys_.size());
        return true;
    }
    if (m.type == MSG_TRANSFORMS) {
        TransformsMsg msg;
        if (!decode(m.data, msg) || msg.epoch != epoch_) return true;
        const Authority &auth = s.authority();
        for (const TransformEntry &e : msg.entries) {
            if (e.index >= keys_.size()) continue;
            EntityKey key = keys_[e.index];
            // accept a unit only from the game that decides it (a client may send only the units it owns) - or, co-op
            // deployment, a placement from a player who commands it
            if (auth.owner_of(key) != from || auth.is_local(key)) {
                bool placement = s.is_host() && phase_ == Phase::Deployment && !auth.versus && from != kHostSlot && auth.commands(from, key);
                if (!placement) continue;
                Transform t = e.t;
                t.lin = Transform().lin;                 // placed, standing
                t.ang = Transform().ang;
                if (s.world() && s.world()->write_transform(key, t)) {
                    if (!deployed_.count(e.index)) placements_taken_++;
                    deployed_[e.index] = t;
                }
                continue;
            }
            buffers_[e.index].push(msg.host_time, e.t);
            if (s.is_host() && phase_ == Phase::Deployment) deployed_[e.index] = e.t;
        }
        return true;
    }
    return false;
}

void TransformSystem::pre_step(Session &s, double)
{
    if (keys_.empty() || !s.world()) return;
    // playout delay: one send interval + 2x jitter + 20 ms, between 60 and 500 ms. It rises fast when the line gets worse
    // (units would be drawn guessing ahead) and falls slowly (a quiet second is not a quiet line).
    Connection *c = s.connection(s.is_host() ? (s.remote_slots().empty() ? kNoSlot : s.remote_slots()[0]) : kHostSlot);
    double target = 1.0 / s.config().net_hz + (c ? 2 * c->stats().jitter : 0) + 0.02;
    target = clamp(target, 0.06, 0.5);
    // (by time, not by frame: 0.15 s to rise most of the way, 8 s to fall)
    double dt = last_playout_at_ < 0 ? 0 : clamp(s.now() - last_playout_at_, 0.0, 0.5);
    last_playout_at_ = s.now();
    playout_delay_ += (target - playout_delay_) * (1 - std::exp(-dt / (target > playout_delay_ ? 0.15 : 8.0)));
    double now_host = clock_ && s.is_client() ? clock_->host_time(s.now()) : s.world()->sim_time();
    double show = now_host - playout_delay_;
    const Authority &auth = s.authority();
    bool coop_deploy = s.is_client() && phase_ == Phase::Deployment && !auth.versus;
    for (u32 i = 0; i < keys_.size(); i++) {
        if (buffers_[i].empty() || auth.is_local(keys_[i]) || placed_.count(keys_[i])) continue;
        // co-op deployment: a unit of this player's that is no longer where the host's place was last written was placed
        // here (the deployment screen moves it at once) - before the host's place goes over it again
        if (coop_deploy && auth.commands(auth.local_slot, keys_[i])) {
            auto it = written_.find(i);
            Transform cur;
            if (it != written_.end() && s.world()->read_transform(keys_[i], cur) &&
                ((cur.pos - it->second.pos).length() > place_distance || quat_angle(cur.rot, it->second.rot) > 0.2f)) {
                placed_.insert(keys_[i]);
                FL_DEBUG("transforms: unit %08x placed here in deployment - sent to the host", (unsigned)key_id(keys_[i]));
                continue;
            }
        }
        Transform t;
        bool ahead = false;
        if (!buffers_[i].sample(show, t, 0.25, &ahead)) continue;
        s.world()->write_transform(keys_[i], t);
        if (coop_deploy) {
            Transform now_there;                        // (what the game made of it: compared from here on)
            written_[i] = s.world()->read_transform(keys_[i], now_there) ? now_there : t;
        }
        if (t.lin.length() > 0.05f) {
            drawn_moving_++;
            extrapolated_ += ahead;
        }
    }
}

void TransformSystem::on_delivery(Session &, int slot, u32 token, bool delivered)
{
    auto pit = peers_.find(slot);
    if (pit == peers_.end()) return;
    PeerState &p = pit->second;
    auto it = p.flight.find(token);
    if (it == p.flight.end()) return;
    if (!delivered)
        for (u32 i : it->second.index)
            // only what nothing newer has gone for since: the receiver's picture of it is older than we thought
            if (i < p.last_sent_at.size() && p.last_sent_at[i] == it->second.at) {
                p.last_sent_at[i] = -1;
                resent_lost_++;
            }
    p.flight.erase(it);
}

bool TransformSystem::shown_to(Session &s, int slot, EntityKey key) const
{
    const Authority &auth = s.authority();
    int owner = auth.owner_of(key);
    if (!s.is_host()) return (owner == auth.local_slot && owner != slot) || placed_.count(key);   // its own, and its placements
    if (owner == slot) return false;                      // never send a player his own units
    if (auth.versus && slot != kHostSlot && hold_back_unseen) {
        auto *sight = s.system<SightSystem>();
        if (sight && sight->other_sees(s, slot, key) == 0) { held_back_++; return false; }   // (-1: no list yet - sent)
    }
    return true;                                          // the host sends (or relays) everything else
}

void TransformSystem::net_tick(Session &s, double)
{
    IWorld *w = s.world();
    if (!w || !w->in_battle()) return;
    if (epoch_ == 0 && s.is_host()) build_manifest(s);
    if (keep_until_ >= 0) keep_deployment(s, *w);
    if (keys_.empty()) return;
    double t_now = s.is_client() && clock_ ? clock_->host_time(s.now()) : w->sim_time();
    double dt = last_tick_time_ < 0 ? 1.0 / s.config().net_hz : clamp(t_now - last_tick_time_, 0.0, 0.5);
    last_tick_time_ = t_now;

    // read every unit once per tick, whoever it goes to
    for (u32 i = 0; i < keys_.size(); i++) have_current_[i] = w->read_transform(keys_[i], current_[i]);

    for (int slot : s.remote_slots()) {
        auto pit = peers_.find(slot);
        if (pit == peers_.end() || !pit->second.manifest_sent) continue;
        PeerState &p = pit->second;
        if (p.priority.size() != keys_.size()) continue;

        // 1. accumulate priority by how wrong the receiver's picture of each unit is becoming
        std::vector<u32> candidates;
        for (u32 i = 0; i < keys_.size(); i++) {
            if (!have_current_[i] || !shown_to(s, slot, keys_[i])) continue;
            const Transform &cur = current_[i];
            double since = p.last_sent_at[i] < 0 ? 1e9 : t_now - p.last_sent_at[i];
            bool moving = cur.lin.length() > 0.05f || cur.ang.length() > 0.02f;
            float err_pos = 1e3f, err_ang = 1e3f;
            if (p.last_sent_at[i] >= 0) {
                const Transform &ls = p.last_sent[i];
                float e = (float)(std::min)(since, 0.25);       // the receiver extrapolates at most 250 ms
                err_pos = (cur.pos - (ls.pos + ls.lin * e)).length();
                err_ang = quat_angle(cur.rot, integrate(ls.rot, ls.ang, e));
            }
            bool predicted = err_pos < position_tolerance && err_ang < angle_tolerance;
            bool overdue = since >= (moving ? moving_max_interval : resting_max_interval);
            if (predicted && !overdue) continue;
            float kind_weight = key_kind(keys_[i]) == ENTITY_VEHICLE ? 1.5f : 1.0f;
            float error_weight = 1.0f + (std::min)(err_pos * 10.0f + err_ang * 20.0f, 50.0f);
            p.priority[i] += kind_weight * error_weight * (float)dt * (moving ? 2.0f : 1.0f);
            candidates.push_back(i);
        }
        if (candidates.empty()) continue;

        // 2. spend this tick's byte budget on the highest priorities
        size_t budget = s.send_budget(slot);
        size_t max_units = budget / kEntryEstimate;
        if (max_units == 0) continue;
        if (candidates.size() > max_units) {
            std::nth_element(candidates.begin(), candidates.begin() + max_units, candidates.end(),
                             [&](u32 a, u32 b) { return p.priority[a] > p.priority[b]; });
            candidates.resize(max_units);
        }
        std::sort(candidates.begin(), candidates.end());      // ascending index: the gap coding needs it

        // 3. pack into packet-sized messages
        TransformsMsg msg;
        msg.epoch = epoch_;
        msg.host_time = t_now;
        auto flush = [&]() {
            if (msg.entries.empty()) return;
            u32 token = s.send_msg_tracked(slot, CH_STATE, MSG_TRANSFORMS, msg);
            if (token) {
                PeerState::Flight f;
                f.at = t_now;
                for (const TransformEntry &e : msg.entries) {
                    p.priority[e.index] = 0;
                    p.last_sent[e.index] = e.t;
                    p.last_sent_at[e.index] = t_now;
                    f.index.push_back(e.index);
                    units_sent_++;
                }
                if (resend_lost) {
                    if (p.flight.size() > 512) p.flight.clear();      // (deliveries not read: never grows without bound)
                    p.flight[token] = std::move(f);
                }
            }
            msg.entries.clear();
        };
        for (u32 i : candidates) {
            msg.entries.push_back({ i, current_[i] });
            if (msg.entries.size() * kEntryEstimate + 16 >= kMaxMessageBytes) flush();
        }
        flush();
    }
}

}  // namespace fl
