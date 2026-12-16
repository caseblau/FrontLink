#include "drift_system.h"
#include "state_system.h"
#include "transform_system.h"
#include "../session.h"
#include "../../core/log.h"

namespace fl {

void DriftSystem::on_player_left(Session &, int slot)
{
    probes_.erase(slot);
    words_.erase(slot);
    tell_at_ = -1;
}

void DriftSystem::take_word(int slot, const SyncMsg &m)
{
    Word &w = words_[slot];
    w.m = m;
    w.bad = m.off + m.missing ? w.bad + 1 : 0;
}

const SyncMsg *DriftSystem::sync(int slot) const
{
    auto it = words_.find(slot);
    return it == words_.end() ? nullptr : &it->second.m;
}

std::string DriftSystem::sync_text(const SyncMsg &m)
{
    std::string t = m.off + m.missing ? std::to_string(m.off + m.missing) + " of " + std::to_string(m.checked) + " standing units checked are not in place"
                                      : "all " + std::to_string(m.checked) + " standing units checked are in place";
    if (!m.states) t += "; damage and crews are not taken over yet";
    return t;
}

std::string DriftSystem::trouble(Session &s) const
{
    for (auto &kv : words_) {
        if (kv.second.bad < 2) continue;
        const u32 n = kv.second.m.off + kv.second.m.missing;
        return (s.is_host() ? s.player_name(kv.first) + "'s game: " : std::string()) + std::to_string(n) +
               (n == 1 ? " unit is" : " units are") + " not where the host has " + (n == 1 ? "it" : "them") + " (F8 sends a report)";
    }
    return std::string();
}

void DriftSystem::sample(Session &s)
{
    auto *ts = s.system<TransformSystem>();
    IWorld *w = s.world();
    if (!ts || !w) return;
    const std::vector<EntityKey> &keys = ts->keys();
    if (ts->epoch() != epoch_ || last_.size() != keys.size()) {
        epoch_ = ts->epoch();
        last_.assign(keys.size(), Vec3());
        still_.assign(keys.size(), 0);
    }
    for (size_t i = 0; i < keys.size(); i++) {
        Transform t;
        // (a soldier seated on a vehicle is parked somewhere off the map: his seat says where he is)
        if (w->rides(keys[i]) || !w->read_transform(keys[i], t)) { still_[i] = 0; continue; }
        still_[i] = (t.pos - last_[i]).length() < 0.05f ? still_[i] + 1 : 0;
        last_[i] = t.pos;
    }
}

void DriftSystem::send_probes(Session &s)
{
    auto *ts = s.system<TransformSystem>();
    if (!ts || ts->keys().size() != still_.size()) return;
    const std::vector<EntityKey> &keys = ts->keys();
    const Authority &auth = s.authority();
    for (int slot : s.remote_slots()) {
        Probe p;
        p.id = next_id_;
        DriftProbeMsg msg;
        msg.epoch = epoch_;
        msg.probe = p.id;
        std::map<u32, DriftGroup> groups;
        for (u32 i = 0; i < keys.size(); i++) {
            if (still_[i] < still_samples || auth.owner_of(keys[i]) != kHostSlot || !ts->shown_to(s, slot, keys[i])) continue;
            auto gi = groups.find(i / 32);
            if (gi == groups.end()) {
                DriftGroup ng;
                ng.group = i / 32;
                ng.hash = 2166136261u;
                gi = groups.emplace(i / 32, ng).first;
            }
            DriftGroup &g = gi->second;
            g.mask |= 1u << (i % 32);
            g.hash = drift_mix(g.hash, i, last_[i].x, last_[i].y, last_[i].z);
            auto &kept = p.groups[i / 32];
            kept.first |= 1u << (i % 32);
            kept.second.insert(kept.second.end(), { last_[i].x, last_[i].y, last_[i].z });
        }
        if (groups.empty()) continue;
        for (auto &kv : groups) msg.groups.push_back(kv.second);
        if (!s.send_msg(slot, CH_EVENTS, MSG_DESYNC_PROBE, msg)) continue;
        auto &list = probes_[slot];
        list.push_back(std::move(p));
        while (list.size() > 3) list.pop_front();
    }
    next_id_++;
}

void DriftSystem::net_tick(Session &s, double now)
{
    if (s.is_client() && tell_at_ >= 0 && now >= tell_at_) {
        tell_at_ = -1;
        auto *st = s.system<StateSystem>();
        round_.states = !st || !st->waits_for_numbers();
        take_word(kHostSlot, round_);
        s.send_msg(kHostSlot, CH_EVENTS, MSG_SYNC, round_);
    }
    if (!s.is_host() || !s.world() || !s.world()->in_battle()) return;
    if (now >= next_sample_) {
        next_sample_ = now + sample_every;
        sample(s);
    }
    if (now >= next_probe_) {
        next_probe_ = now + probe_every;
        Phase ph = s.authority().phase;
        if (ph == Phase::InitialOrders || ph == Phase::Battle) send_probes(s);
    }
}

void DriftSystem::compare(Session &s, const DriftDetailMsg &d)
{
    auto *ts = s.system<TransformSystem>();
    if (!ts || d.epoch != ts->epoch() || !s.world()) return;
    const bool now = d.probe == round_id_ && tell_at_ >= 0;
    const std::vector<EntityKey> &keys = ts->keys();
    size_t k = 0;
    for (u32 b = 0; b < 32; b++) {
        if (!(d.mask & (1u << b))) continue;
        if (k + 3 > d.xyz.size()) break;
        Vec3 host = { d.xyz[k], d.xyz[k + 1], d.xyz[k + 2] };
        k += 3;
        u32 i = d.group * 32 + b;
        if (i >= keys.size()) continue;
        Transform t;
        if (!s.world()->read_transform(keys[i], t)) {
            stats_.units_missing++;
            round_.missing += now;
            FL_WARN("drift: unit %08llx is not in this game (the host has it at %.1f, %.1f, %.1f)", (unsigned long long)keys[i],
                    host.x, host.y, host.z);
            continue;
        }
        float off = (t.pos - host).length();
        if (off <= tolerance || s.world()->rides(keys[i])) continue;
        stats_.units_off++;
        round_.off += now;
        FL_WARN("drift: unit %08llx is %.1f m from the host's place (host %.1f, %.1f, %.1f; here %.1f, %.1f, %.1f)",
                (unsigned long long)keys[i], off, host.x, host.y, host.z, t.pos.x, t.pos.y, t.pos.z);
        reports_.push_back({ keys[i], host, t.pos, off });
        while (reports_.size() > 32) reports_.pop_front();
    }
}

bool DriftSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type == MSG_DESYNC_PROBE) {
        DriftProbeMsg p;
        auto *ts = s.system<TransformSystem>();
        if (s.is_host() || from != kHostSlot || !decode(m.data, p) || !ts || p.epoch != ts->epoch() || !s.world()) return true;
        stats_.probes++;
        const std::vector<EntityKey> &keys = ts->keys();
        DriftAskMsg ask;
        ask.epoch = p.epoch;
        ask.probe = p.probe;
        round_ = SyncMsg();
        round_id_ = p.probe;
        tell_at_ = s.now() + tell_after;
        for (const DriftGroup &g : p.groups) {
            stats_.groups_checked++;
            u32 h = 2166136261u;
            for (u32 b = 0; b < 32; b++) {
                if (!(g.mask & (1u << b))) continue;
                round_.checked++;
                u32 i = g.group * 32 + b;
                Transform t;
                if (i >= keys.size() || !s.world()->read_transform(keys[i], t)) { h = 0; continue; }
                h = drift_mix(h, i, t.pos.x, t.pos.y, t.pos.z);
            }
            if (h != g.hash && ask.groups.size() < 16) {
                stats_.groups_differ++;
                ask.groups.push_back(g.group);
            }
        }
        if (!ask.groups.empty()) s.send_msg(kHostSlot, CH_EVENTS, MSG_DRIFT_ASK, ask);
        return true;
    }
    if (m.type == MSG_DRIFT_ASK) {
        DriftAskMsg a;
        if (!s.is_host() || !decode(m.data, a) || a.epoch != epoch_) return true;
        auto it = probes_.find(from);
        if (it == probes_.end()) return true;
        for (const Probe &p : it->second) {
            if (p.id != a.probe) continue;
            for (u32 g : a.groups) {
                auto gi = p.groups.find(g);
                if (gi == p.groups.end()) continue;
                DriftDetailMsg d;
                d.epoch = epoch_;
                d.probe = p.id;
                d.group = g;
                d.mask = gi->second.first;
                d.xyz = gi->second.second;
                s.send_msg(from, CH_EVENTS, MSG_DRIFT_DETAIL, d);
            }
        }
        return true;
    }
    if (m.type == MSG_SYNC) {
        SyncMsg w;
        if (s.is_host() && from != kHostSlot && decode(m.data, w)) take_word(from, w);
        return true;
    }
    if (m.type == MSG_DRIFT_DETAIL) {
        DriftDetailMsg d;
        if (s.is_host() || from != kHostSlot || !decode(m.data, d)) return true;
        compare(s, d);
        return true;
    }
    return false;
}

}  // namespace fl
