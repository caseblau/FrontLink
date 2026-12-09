#include "damage_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <cmath>
#include <cstring>

namespace fl {

// ---------------------------------------------------------------- diff and apply
static float finite_or_zero(float f) { return std::isfinite(f) ? f : 0.0f; }
static bool same_bits(float a, float b) { return !memcmp(&a, &b, 4); }

DamageUpdate damage_diff(EntityKey key, const VehicleDamage *was, const VehicleDamage &now)
{
    DamageUpdate u;
    u.key = key;
    u.n_modules = (u32)now.modules.size();
    u.n_second = (u32)now.left.size();
    u.buttoned = now.buttoned;
    u.tracks = now.tracks;
    for (auto &t : u.tracks) t.repair = finite_or_zero(t.repair);
    u.full = !was || was->modules.size() != now.modules.size() || was->left.size() != now.left.size();
    for (u32 i = 0; i < u.n_modules; i++)
        if (u.full || !same_bits(was->modules[i], now.modules[i])) u.modules.push_back({ i, finite_or_zero(now.modules[i]) });
    for (u32 i = 0; i < u.n_second; i++) {
        u8 gone = i < now.gone.size() ? now.gone[i] : 0;
        if (u.full || !same_bits(was->left[i], now.left[i]) || (i < was->gone.size() ? was->gone[i] : 0) != gone)
            u.second.push_back({ i, finite_or_zero(now.left[i]), gone });
    }
    return u;
}

bool damage_apply(VehicleDamage &d, const DamageUpdate &u)
{
    if (u.full) {
        d.modules.assign(u.n_modules, 0.0f);
        d.left.assign(u.n_second, 0.0f);
        d.gone.assign(u.n_second, 0);
    } else if (d.modules.size() != u.n_modules || d.left.size() != u.n_second) {
        return false;
    }
    for (auto &m : u.modules) d.modules[m.first] = m.second;
    for (auto &e : u.second) {
        d.left[e.index] = e.left;
        d.gone[e.index] = e.gone;
    }
    d.buttoned = u.buttoned;
    d.tracks = u.tracks;
    return true;
}

static bool differs(const VehicleDamage &a, const VehicleDamage &b)
{
    return a.buttoned != b.buttoned || a.tracks.size() != b.tracks.size() || a.modules.size() != b.modules.size() ||
           a.left.size() != b.left.size() || !std::equal(a.tracks.begin(), a.tracks.end(), b.tracks.begin()) ||
           memcmp(a.modules.data(), b.modules.data(), a.modules.size() * 4) || memcmp(a.left.data(), b.left.data(), a.left.size() * 4) ||
           a.gone != b.gone;
}

static u64 track_id(EntityKey k, u32 track) { return k ^ ((u64)track << 56); }

// ---------------------------------------------------------------- both
void DamageSystem::refresh(Session &s)
{
    verdict_.store((int)s.authority().host_outcome(s.connected()), std::memory_order_relaxed);
}

void DamageSystem::record_break(const TrackBreak &b)
{
    std::lock_guard<std::mutex> g(lock_);
    if (verdict() == Verdict::RunAndReplicate) breaks_out_.push_back(b);
}

// ---------------------------------------------------------------- host
void DamageSystem::on_player_joined(Session &s, int slot, bool)
{
    refresh(s);
    if (!s.is_host() || sent_.empty()) return;
    DamageMsg msg;
    for (auto &kv : sent_) {
        msg.vehicles.push_back(damage_diff(kv.first, nullptr, kv.second));
        if (msg.vehicles.size() == 32) {
            s.send_msg(slot, CH_EVENTS, MSG_DAMAGE, msg);
            msg.vehicles.clear();
        }
    }
    if (!msg.vehicles.empty()) s.send_msg(slot, CH_EVENTS, MSG_DAMAGE, msg);
}

void DamageSystem::scan(Session &s)
{
    IWorld *w = s.world();
    if (!w || !access_) return;
    std::vector<UnitInfo> units;
    w->list_units(units);
    DamageMsg msg;
    auto flush = [&] {
        if (msg.vehicles.empty()) return;
        std::vector<u8> bytes = encode(msg);
        if (!bytes.empty()) {
            for (int slot : s.remote_slots()) s.send(slot, CH_EVENTS, MSG_DAMAGE, bytes);
            stats_.bytes += bytes.size();
        }
        msg.vehicles.clear();
    };
    VehicleDamage now;
    for (const UnitInfo &u : units) {
        if (key_kind(u.key) != ENTITY_VEHICLE || !access_->read(u.key, now)) continue;
        auto st = start_.find(u.key);
        if (st == start_.end()) {                           // as the battle began: both games have it so
            start_[u.key] = now;
            continue;
        }
        auto it = sent_.find(u.key);
        const VehicleDamage *was = it != sent_.end() ? &it->second : nullptr;
        if (!differs(was ? *was : st->second, now)) continue;
        DamageUpdate up = damage_diff(u.key, was, now);
        if (up.full) stats_.full_sent++;
        stats_.vehicles_sent++;
        msg.vehicles.push_back(std::move(up));
        sent_[u.key] = now;
        if (msg.vehicles.size() == 32) flush();
    }
    flush();
}

void DamageSystem::net_tick(Session &s, double now)
{
    refresh(s);
    if (s.is_host()) {
        std::vector<TrackBreak> out;
        {
            std::lock_guard<std::mutex> g(lock_);
            out.swap(breaks_out_);
        }
        for (size_t at = 0; at < out.size(); at += 256) {          // before the damage that shows them
            TrackBreaksMsg msg;
            msg.breaks.assign(out.begin() + at, out.begin() + (std::min)(out.size(), at + 256));
            s.broadcast_msg(CH_EVENTS, MSG_TRACK_BREAKS, msg);
            stats_.breaks_sent += msg.breaks.size();
        }
        // (also with nobody connected: what changed is kept in sent_, which a player who joins later gets whole)
        if (now >= next_scan_ && s.authority().phase == Phase::Battle) {
            next_scan_ = now + scan_every;
            scan(s);
        }
    }
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (s.is_host() && (a.vehicles_sent != b.vehicles_sent || a.breaks_sent != b.breaks_sent))
        FL_INFO("damage: %.0f s: %llu vehicle changes sent (%llu whole, %.1f KB/s), %llu track breaks", report_every,
                a.vehicles_sent - b.vehicles_sent, a.full_sent - b.full_sent, (a.bytes - b.bytes) / 1024.0 / report_every, a.breaks_sent - b.breaks_sent);
    if (s.is_client() && (a.updates_in != b.updates_in || a.values_put != b.values_put || a.breaks_made != b.breaks_made))
        FL_INFO("damage: %.0f s: %llu of the host's values put into %zu vehicles, %llu vehicles not matched (another model here); "
                "tracks: %llu of the host's breaks made, %llu late ones, %llu repairs finished as the host's, %llu progress values taken",
                report_every, a.values_put - b.values_put, want_.size(), a.mismatched - b.mismatched, a.breaks_made - b.breaks_made,
                a.breaks_late - b.breaks_late, a.repairs_done - b.repairs_done, a.progress_set - b.progress_set);
    reported_ = stats_;
}

// ---------------------------------------------------------------- joining game
bool DamageSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type != MSG_DAMAGE && m.type != MSG_TRACK_BREAKS) return false;
    if (!s.is_client() || from != kHostSlot) {
        stats_.not_from_host++;
        return true;
    }
    if (m.type == MSG_TRACK_BREAKS) {
        TrackBreaksMsg msg;
        if (decode(m.data, msg)) breaks_in_.insert(breaks_in_.end(), msg.breaks.begin(), msg.breaks.end());
        return true;
    }
    DamageMsg msg;
    if (!decode(m.data, msg)) {
        FL_WARN("damage: a message from the host could not be read (%zu bytes)", m.data.size());
        return true;
    }
    for (const DamageUpdate &u : msg.vehicles) {
        Want &w = want_[u.key];
        if (!damage_apply(w.d, u)) {
            stats_.updates_refused++;
            continue;
        }
        w.fresh = true;
        stats_.updates_in++;
    }
    return true;
}

void DamageSystem::reconcile_tracks(Session &s, EntityKey key, Want &w)
{
    std::vector<TrackState> here;
    if (!access_->read_tracks(key, here) || here.size() != w.d.tracks.size()) return;
    double now = s.now();
    float need = access_->repair_time(key);
    for (u32 k = 0; k < here.size(); k++) {
        const TrackState &there = w.d.tracks[k];
        u64 id = track_id(key, k);
        if (there.broken() && here[k].broken()) {
            // the host's progress, kept just short of done: only the host's word finishes a repair here
            float host = there.repair;
            if (need > 1.0f && host > need - 1.0f) host = need - 1.0f;
            if (!same_bits(here[k].repair, host) && access_->set_repair(key, k, host)) stats_.progress_set++;
            finishing_since_.erase(id);
            missing_since_.erase(id);
        } else if (!there.broken() && here[k].broken()) {
            // repaired there: the progress made full so that this game's own step repairs it; failing that (a wheel
            // lost here and not there), the repair's own writes
            missing_since_.erase(id);
            auto f = finishing_since_.find(id);
            if (f == finishing_since_.end()) {
                finishing_since_[id] = now;
                access_->set_repair(key, k, need);
            } else if (now - f->second >= repair_fallback_after) {
                if (access_->finish_repair(key, k)) stats_.repairs_done++;
                finishing_since_.erase(f);
            }
        } else if (there.broken() && !here[k].broken()) {
            // broken there, whole here: a break that never came (a player who joined late) - made at the first wheel
            finishing_since_.erase(id);
            auto m = missing_since_.find(id);
            if (m == missing_since_.end()) missing_since_[id] = now;
            else if (now - m->second >= missing_break_after) {
                if (access_->make_break(key, k, 0)) stats_.breaks_late++;
                missing_since_.erase(m);
            }
        } else {
            finishing_since_.erase(id);
            missing_since_.erase(id);
        }
    }
}

void DamageSystem::pre_step(Session &s, double)
{
    refresh(s);
    if (!s.is_client() || !access_ || verdict() != Verdict::Drop) return;
    Authority::Injecting replaying;
    for (const TrackBreak &b : breaks_in_) {
        std::vector<TrackState> here;
        if (access_->read_tracks(b.vehicle, here) && b.track < here.size() && here[b.track].broken()) continue;   // (already)
        if (!access_->make_break(b.vehicle, b.track, b.wheel)) continue;
        stats_.breaks_made++;
        // the host has it broken: its next damage state says so too, until then this is the host's word
        auto it = want_.find(b.vehicle);
        if (it != want_.end() && b.track < it->second.d.tracks.size()) {
            TrackState &t = it->second.d.tracks[b.track];
            if (!t.broken()) {
                t.flags[0] = 1;
                t.repair = 0;
            }
        }
    }
    breaks_in_.clear();
    double now = s.now();
    for (auto &kv : want_) {
        Want &w = kv.second;
        reconcile_tracks(s, kv.first, w);
        if (!w.fresh && now - w.put_at < put_every) continue;
        w.fresh = false;
        w.put_at = now;
        if (access_->write(kv.first, w.d)) stats_.values_put++;
        else stats_.mismatched++;
    }
}

}  // namespace fl
