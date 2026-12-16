#include "hit_system.h"
#include "number_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <cmath>

namespace fl {

const char *hit_result_text(IHitExecutor::Result r)
{
    switch (r) {
    case IHitExecutor::Result::Done: return "carried out";
    case IHitExecutor::Result::NoSuchUnit: return "the unit struck is not in this game";
    case IHitExecutor::Result::NoSuchDescription: return "its ammunition is not the same here";
    case IHitExecutor::Result::NoSuchPart: return "the part struck is not the same here";
    case IHitExecutor::Result::NotPossibleHere: return "this game cannot carry it out";
    default: return "?";
    }
}

void HitSystem::refresh(Session &s)
{
    verdict_.store((int)s.authority().host_outcome(s.connected()), std::memory_order_relaxed);
}

void HitSystem::record(const HitEvent &h)
{
    std::lock_guard<std::mutex> g(lock_);
    stats_.made++;
    if (verdict() == Verdict::RunAndReplicate) outbox_.push_back(h);
}

// ---------------------------------------------------------------- host
void HitSystem::send_conditions(Session &s, int slot, bool all)
{
    IWorld *w = s.world();
    if (!w) return;
    std::vector<UnitInfo> units;
    w->list_units(units);
    ConditionsMsg msg;
    for (const UnitInfo &u : units) {
        float c;
        if (key_kind(u.key) != ENTITY_SOLDIER || !w->read_condition(u.key, c) || !std::isfinite(c)) continue;
        auto it = sent_.find(u.key);
        bool changed = it == sent_.end() || condition_band(it->second) != condition_band(c) || std::fabs(it->second - c) >= 0.02f;
        if (!all && !changed) continue;
        if (!all) sent_[u.key] = c;          // (everything for one new player: the others still get a change next look)
        msg.entries.push_back({ u.key, c });
    }
    for (size_t at = 0; at < msg.entries.size(); at += 4096) {
        ConditionsMsg part;
        part.entries.assign(msg.entries.begin() + at, msg.entries.begin() + (std::min)(msg.entries.size(), at + 4096));
        if (slot == kNoSlot) s.broadcast_msg(CH_EVENTS, MSG_CONDITIONS, part);
        else s.send_msg(slot, CH_EVENTS, MSG_CONDITIONS, part);
        stats_.conditions_sent += part.entries.size();
    }
}

void HitSystem::on_player_joined(Session &s, int slot, bool)
{
    refresh(s);
    if (s.is_host()) send_conditions(s, slot, true);
}

void HitSystem::net_tick(Session &s, double now)
{
    refresh(s);
    if (s.is_host()) {
        std::vector<HitEvent> out;
        {
            std::lock_guard<std::mutex> g(lock_);
            out.swap(outbox_);
        }
        for (size_t at = 0; at < out.size(); at += 256) {
            HitsMsg msg;
            msg.hits.assign(out.begin() + at, out.begin() + (std::min)(out.size(), at + 256));
            std::vector<u8> bytes = encode(msg);
            if (bytes.empty()) continue;
            for (int slot : s.remote_slots()) s.send(slot, CH_EVENTS, MSG_HITS, bytes);
            stats_.sent_hits += msg.hits.size();
            stats_.sent_bytes += bytes.size();
            // (the player's game lets go of the condition it had: it gets the one after the hit, changed or not)
            for (const HitEvent &h : msg.hits) if (!h.vehicle) sent_.erase(h.unit);
        }
        // conditions after the hits that changed them: the same channel keeps that order
        if (now >= next_conditions_ && !s.remote_slots().empty()) {
            next_conditions_ = now + condition_every;
            send_conditions(s, kNoSlot, false);
        }
    }
    if (now < next_report_) return;
    next_report_ = now + report_every;
    u64 dropped = dropped_.load();
    const Stats &a = stats_, &b = reported_;
    if (a.made == b.made && a.received == b.received && dropped == reported_dropped_ && a.conditions_set == b.conditions_set) return;
    u64 refused = 0;
    std::string why;
    for (int i = 1; i < (int)IHitExecutor::Result::Count; i++) {
        const u64 n = a.refused[i] - b.refused[i];
        refused += n;
        if (n) why += (why.empty() ? " (" : "; ") + std::to_string(n) + ": " + hit_result_text((IHitExecutor::Result)i);
    }
    if (!why.empty()) why += ")";
    if (s.is_host())
        FL_INFO("hits: %.0f s: %llu worked out here and sent (%.1f KB/s), %llu soldiers' conditions sent", report_every,
                a.made - b.made, (a.sent_bytes - b.sent_bytes) / 1024.0 / report_every, a.conditions_sent - b.conditions_sent);
    else
        FL_INFO("hits: %.0f s: %llu of the host's carried out here, %llu refused%s, %llu of this game's own dropped; %llu conditions set to the host's",
                report_every, a.applied - b.applied, refused, why.c_str(), dropped - reported_dropped_, a.conditions_set - b.conditions_set);
    reported_ = stats_;
    reported_dropped_ = dropped;
}

// ---------------------------------------------------------------- joining game
bool HitSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type != MSG_HITS && m.type != MSG_CONDITIONS) return false;
    if (!s.is_client() || from != kHostSlot) {       // only the host's game decides hits
        stats_.not_from_host++;
        return true;
    }
    if (m.type == MSG_HITS) {
        HitsMsg msg;
        if (!decode(m.data, msg)) {
            FL_WARN("hits: a message from the host could not be read (%zu bytes)", m.data.size());
            return true;
        }
        for (HitEvent &h : msg.hits) {
            if (inbox_.size() >= max_waiting) {
                inbox_.pop_front();
                stats_.overflow++;
            }
            inbox_.push_back({ h, ++order_ });
            stats_.received++;
        }
    } else {
        ConditionsMsg msg;
        if (!decode(m.data, msg)) return true;
        ++order_;
        for (auto &e : msg.entries) want_[e.key] = { e.condition, order_ };
    }
    return true;
}

void HitSystem::pre_step(Session &s, double)
{
    refresh(s);
    if (!s.is_client()) return;
    NumberSystem *numbers = s.system<NumberSystem>();
    if (inbox_.empty()) waiting_since_ = -1;
    else if (waiting_since_ < 0) waiting_since_ = s.now();
    // (with the host's numbers not known yet a hit would be refused, or be another shell's)
    if (!inbox_.empty() && (!numbers || numbers->ready() || s.now() - waiting_since_ >= wait_for_numbers)) {
        Authority::Injecting replaying;
        while (!inbox_.empty()) {
            HitEvent h = inbox_.front().hit;
            const u64 order = inbox_.front().order;
            inbox_.pop_front();
            if (numbers) {
                h.by_look = numbers->sure(h.desc2);
                h.ammo = numbers->to_local(h.ammo);
                h.desc2 = numbers->to_local(h.desc2);
            }
            IHitExecutor::Result r = executor_ ? executor_->apply(h) : IHitExecutor::Result::NotPossibleHere;
            if (r == IHitExecutor::Result::Done) {
                stats_.applied++;
                // the hit has just changed this soldier: the host's value from before it would undo the wound
                auto w = h.vehicle ? want_.end() : want_.find(h.unit);
                if (w != want_.end() && w->second.order < order) want_.erase(w);
            } else if ((u32)r < (u32)IHitExecutor::Result::Count) {
                stats_.refused[(int)r]++;
            }
        }
    }
    // the host's word on each soldier's condition, before every step
    if (want_.empty() || verdict() != Verdict::Drop) return;
    IWorld *w = s.world();
    if (!w) return;
    // (not yet for one whose hit still waits: its condition here would be hurt a second time)
    std::unordered_set<EntityKey> hit_waits;
    for (const Incoming &in : inbox_) if (!in.hit.vehicle) hit_waits.insert(in.hit.unit);
    for (auto &kv : want_) {
        if (hit_waits.count(kv.first)) continue;
        float c;
        if (w->read_condition(kv.first, c) && c != kv.second.condition && w->write_condition(kv.first, kv.second.condition)) stats_.conditions_set++;
    }
}

}  // namespace fl
