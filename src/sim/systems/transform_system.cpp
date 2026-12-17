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
    if (s.world()) s.world()->set_crews_by_place(crews_by_place && phase_ == Phase::Battle);
    if (s.is_host() && s.world() && s.world()->in_battle()) build_manifest(s);
}

void TransformSystem::on_phase(Session &s, Phase p)
{
    Phase was = phase_;
    phase_ = p;
    if (s.world()) s.world()->set_crews_by_place(crews_by_place && p == Phase::Battle);
    if (p != Phase::Deployment) {
        if (!placed_.empty()) FL_INFO("transforms: deployment over - %zu units placed here go to the host's game", placed_.size());
        placed_.clear();
        written_.clear();
    }
    // the unit list is taken when the battle scene exists; a new battle gets a new list
    if (s.is_host() && p == Phase::Deployment) {
        deployed_.clear();
        kept_.clear();
        keep_until_ = -1;
        build_manifest(s);
    }
    if (s.is_host() && was == Phase::Deployment && p == Phase::InitialOrders && !deployed_.empty() && keep_deploy_seconds > 0) {
        keep_until_ = s.now() + keep_deploy_seconds;
        FL_INFO("transforms: deployment over - %zu of the joining players' units are kept where they placed them for %.0f s",
                deployed_.size(), keep_deploy_seconds);
    } else if (p != Phase::Deployment && p != Phase::InitialOrders) {
        deployed_.clear();                    // the battle: from here on they move
        keep_until_ = -1;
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
        int &tries = kept_[kv.first];
        // (a soldier seated in his game stands far off the map there, and one seated here goes with his vehicle)
        if (tries >= keep_deploy_tries || std::fabs(want.pos.x) > 15000 || std::fabs(want.pos.z) > 15000 || w.rides(keys_[kv.first])) continue;
        if (!w.read_transform(keys_[kv.first], cur)) continue;
        if ((cur.pos - want.pos).length() <= keep_deploy_distance && quat_angle(cur.rot, want.rot) <= 0.1f) continue;
        want.lin = Transform().lin;              // placed, standing
        want.ang = Transform().ang;
        tries++;
        if (w.place_unit(keys_[kv.first], want)) deploy_put_back_++;
    }
}

void TransformSystem::take_units()
{
    index_of_.clear();
    for (u32 i = 0; i < keys_.size(); i++) index_of_[keys_[i]] = i;
    buffers_.assign(keys_.size(), InterpBuffer());
    rest_.assign(keys_.size(), RestRule());
    ground_.assign(keys_.size(), Ground());
    current_.assign(keys_.size(), Transform());
    have_current_.assign(keys_.size(), false);
}

void TransformSystem::start_peer(PeerState &p) const
{
    p.priority.assign(keys_.size(), 1.0f);
    p.last_sent.assign(keys_.size(), Transform());
    p.last_sent_at.assign(keys_.size(), -1.0);
    p.last_sent_sim.assign(keys_.size(), 0.0);
    p.flight.clear();
}

// How long a unit goes on past its newest place, in battle seconds: until the next one is due (max_interval of real time
// apart at most) and as much longer as messages wander.
double TransformSystem::run_on(double rate, double interval, double dev, double max_interval)
{
    return (std::max)(0.25, max_interval * (std::max)(rate, 1.0) + 2 * interval + 2 * dev + 0.05);
}

void TransformSystem::build_manifest(Session &s)
{
    std::vector<UnitInfo> units;
    s.world()->list_units(units);
    keys_.clear();
    for (const UnitInfo &u : units) keys_.push_back(u.key);
    std::sort(keys_.begin(), keys_.end());
    epoch_++;
    take_units();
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
    start_peer(p);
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
        take_units();
        placed_.clear();
        written_.clear();
        PeerState &p = peers_[kHostSlot];
        p = PeerState();
        p.manifest_sent = true;
        start_peer(p);
        FL_INFO("transforms: manifest %u with %zu units from the host", epoch_, keys_.size());
        return true;
    }
    if (m.type == MSG_TRANSFORMS) {
        TransformsMsg msg;
        if (!decode(m.data, msg) || msg.epoch != epoch_) return true;
        const Authority &auth = s.authority();
        // in the running battle a place counts by its battle time, otherwise by its arrival
        const double sim = s.is_client() && phase_ == Phase::Battle && clock_ && !clock_->paused() && msg.host_time > 0 ? msg.host_time : -1;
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
                if (s.world() && s.world()->place_unit(key, t)) {
                    if (!deployed_.count(e.index)) placements_taken_++;
                    deployed_[e.index] = t;
                }
                continue;
            }
            buffers_[e.index].push(sim, s.now(), e.t);
            if (s.is_host() && phase_ == Phase::Deployment) deployed_[e.index] = e.t;
        }
        return true;
    }
    return false;
}

void TransformSystem::pre_step(Session &s, double sim_time)
{
    if (keys_.empty() || !s.world()) return;
    IWorld &w = *s.world();
    const Authority &auth = s.authority();
    InterpTimes q;
    q.now = s.now();
    q.battle = s.is_client() && phase_ == Phase::Battle && clock_ && clock_->play_clock().have();
    if (q.battle) {
        const PlayClock &c = clock_->play_clock();
        q.play = shown_.step(c, s.now(), sim_time);
        // (in battle seconds: they grow with the battle's speed)
        q.interval = c.interval();
        q.run_on = run_on(c.rate(), c.interval(), c.dev(), moving_max_interval);
        q.gap = (std::max)((std::max)(0.6, 4 * c.interval()), q.run_on);
    } else {
        shown_.stop();
    }
    // running gear turns by the battle time this step covers
    const float gear_dt = last_step_sim_ < 0 || sim_time < last_step_sim_ ? 0.0f : (float)(std::min)(sim_time - last_step_sim_, 0.1);
    last_step_sim_ = sim_time;
    const bool coop_deploy = s.is_client() && phase_ == Phase::Deployment && !auth.versus;
    for (u32 i = 0; i < keys_.size(); i++) {
        const EntityKey key = keys_[i];
        if (buffers_[i].empty() || auth.is_local(key) || placed_.count(key)) continue;
        // co-op deployment: a unit of this player's that is no longer where the host's place was last written was placed
        // here (the deployment screen moves it at once) - before the host's place goes over it again
        if (coop_deploy && auth.commands(auth.local_slot, key) && !w.rides(key)) {
            auto it = written_.find(i);
            Transform cur;
            if (it != written_.end() && w.read_transform(key, cur) &&
                ((cur.pos - it->second.pos).length() > place_distance || quat_angle(cur.rot, it->second.rot) > 0.2f)) {
                placed_.insert(key);
                FL_DEBUG("transforms: unit %08x placed here in deployment - sent to the host", (unsigned)key_id(key));
                continue;
            }
        }
        InterpShown shown;
        if (!buffers_[i].sample(q, shown)) continue;
        const bool vehicle = key_kind(key) == ENTITY_VEHICLE;
        bool written = false;
        Transform here;
        const bool have_here = vehicle && w.read_transform(key, here);
        if (have_here && shown.still && rest_[i].leave(here, shown.t)) {
            left_resting_++;
        } else {
            if (!shown.still) rest_[i].moved();
            // a long way at once (a player who has just joined, a line that was gone): left behind, its wheels would pull
            // the vehicle back or throw it about
            const bool carry = have_here && (here.pos - shown.t.pos).length() > carry_distance;
            written = carry ? w.place_unit(key, shown.t) : w.write_transform(key, shown.t);
            carried_ += carry && written;
        }
        if (written && vehicle && phase_ == Phase::Battle) w.turn_running_gear(key, gear_dt);
        if (coop_deploy) {
            Transform now_there;                        // (what the game made of it: compared from here on)
            written_[i] = w.read_transform(key, now_there) ? now_there : shown.t;
        }
        if (shown.moving && shown.t.lin.length() > 0.05f) {
            drawn_moving_++;
            extrapolated_ += shown.ahead;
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
    // battle time, for guessing a place ahead; how often a unit goes is by this PC's time (the battle's stands still in
    // deployment, the initial orders and a pause)
    const double t_now = s.is_client() && clock_ ? clock_->host_time(s.now()) : w->sim_time(), real = s.now();
    const double dt = last_tick_time_ < 0 ? 1.0 / s.config().net_hz : clamp(real - last_tick_time_, 0.0, 0.5);
    last_tick_time_ = real;
    const double rate = clock_ ? clock_->speed() : 1.0;
    const double guessed = run_on(rate, (std::max)(rate, 1.0) / s.config().net_hz, 0, moving_max_interval);

    // read every unit once per tick, whoever it goes to
    for (u32 i = 0; i < keys_.size(); i++) {
        have_current_[i] = w->read_transform(keys_[i], current_[i]);
        if (!have_current_[i] || phase_ != Phase::Battle || key_kind(keys_[i]) != ENTITY_SOLDIER) continue;
        Ground &g = ground_[i];
        const double passed = t_now - g.at;
        if (g.at < 0 || passed < 0 || passed > 1.0) {
            g.have = false;
            g.pos = current_[i].pos;
            g.at = t_now;
        } else if (passed >= 0.06) {
            g.speed = (current_[i].pos - g.pos) * (float)(1.0 / passed);
            g.have = g.speed.length() < 12.0f;       // (faster: he was put somewhere, into or out of a seat)
            g.pos = current_[i].pos;
            g.at = t_now;
        }
        if (g.have) current_[i].lin = g.speed;
    }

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
            double since = p.last_sent_at[i] < 0 ? 1e9 : real - p.last_sent_at[i];
            bool moving = cur.lin.length() > 0.05f || cur.ang.length() > 0.02f;
            float err_pos = 1e3f, err_ang = 1e3f;
            if (p.last_sent_at[i] >= 0) {
                const Transform &ls = p.last_sent[i];
                float e = (float)clamp(t_now - p.last_sent_sim[i], 0.0, guessed);     // the receiver guesses on for so long
                err_pos = (cur.pos - (ls.pos + ls.lin * e)).length();
                err_ang = quat_angle(cur.rot, ls.rot);          // (turning is not guessed)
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
        if (candidates.size() > max_units) {
            if (Connection *line = s.connection(slot)) line->want_more();
        }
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
                f.at = real;
                for (const TransformEntry &e : msg.entries) {
                    p.priority[e.index] = 0;
                    p.last_sent[e.index] = e.t;
                    p.last_sent_at[e.index] = real;
                    p.last_sent_sim[e.index] = t_now;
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
