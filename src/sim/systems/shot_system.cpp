#include "shot_system.h"
#include "number_system.h"
#include "../session.h"
#include "../../core/log.h"

namespace fl {

const char *shot_kind_name(ShotKind k)
{
    static const char *const names[] = { "launch", "explosion", "flare" };
    return (u32)k < sizeof names / sizeof *names ? names[(u32)k] : "?";
}

const char *shot_result_text(IShotExecutor::Result r)
{
    switch (r) {
    case IShotExecutor::Result::Done: return "fired";
    case IShotExecutor::Result::NoSuchUnit: return "its unit is not in this game";
    case IShotExecutor::Result::NoSuchDescription: return "its ammunition is not the same here";
    case IShotExecutor::Result::NotPossibleHere: return "this game cannot fire it";
    default: return "?";
    }
}

Verdict ShotSystem::verdict(Session &s, EntityKey) const
{
    return s.authority().host_outcome(s.connected());
}

void ShotSystem::record(Session &s, ShotEvent e)
{
    stats_.made++;
    if ((u32)e.kind < (u32)ShotKind::Count) stats_.by_kind[(u32)e.kind]++;
    if (!s.is_host() || s.remote_slots().empty()) return;      // nobody to tell
    outbox_.push_back(e);
}

void ShotSystem::net_tick(Session &s, double now)
{
    if (!outbox_.empty()) {
        for (size_t at = 0; at < outbox_.size(); at += per_message) {
            ShotsMsg msg;
            size_t n = outbox_.size() - at < per_message ? outbox_.size() - at : per_message;
            msg.events.assign(outbox_.begin() + at, outbox_.begin() + at + n);
            std::vector<u8> bytes = encode(msg);
            if (bytes.empty()) continue;
            for (int slot : s.remote_slots()) s.send(slot, CH_EVENTS, MSG_SHOTS, bytes);
            stats_.sent_events += n;
            stats_.sent_bytes += bytes.size();
        }
        outbox_.clear();
    }
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.made == b.made && a.received == b.received && a.dropped_local == b.dropped_local) return;
    u64 refused = 0;
    std::string why;
    for (int i = 1; i < (int)IShotExecutor::Result::Count; i++) {
        const u64 n = a.refused[i] - b.refused[i];
        refused += n;
        if (n) why += (why.empty() ? " (" : "; ") + std::to_string(n) + ": " + shot_result_text((IShotExecutor::Result)i);
    }
    if (!why.empty()) why += ")";
    if (s.is_host())
        FL_INFO("shots: %.0f s: %llu made here and sent (%llu launches, %llu explosions, %llu flares; %.1f KB/s)", report_every,
                a.made - b.made, a.by_kind[0] - b.by_kind[0], a.by_kind[1] - b.by_kind[1], a.by_kind[2] - b.by_kind[2],
                (a.sent_bytes - b.sent_bytes) / 1024.0 / report_every);
    else
        FL_INFO("shots: %.0f s: %llu of the host's replayed here, %llu refused%s, %llu of this game's own dropped, %zu waiting", report_every,
                a.replayed - b.replayed, refused, why.c_str(), a.dropped_local - b.dropped_local, inbox_.size());
    reported_ = stats_;
}

bool ShotSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type != MSG_SHOTS) return false;
    if (!s.is_client() || from != kHostSlot) {       // only the host's game decides shots
        stats_.not_from_host++;
        return true;
    }
    ShotsMsg msg;
    if (!decode(m.data, msg)) {
        FL_WARN("shots: a message from the host could not be read (%zu bytes)", m.data.size());
        return true;
    }
    for (ShotEvent &e : msg.events) {
        if (inbox_.size() >= max_waiting) {
            inbox_.pop_front();
            stats_.overflow++;
        }
        inbox_.push_back(e);
        stats_.received++;
    }
    return true;
}

void ShotSystem::pre_step(Session &s, double)
{
    if (inbox_.empty() || !s.is_client()) return;
    if (!executor_) {
        stats_.refused[(int)IShotExecutor::Result::NotPossibleHere] += inbox_.size();
        inbox_.clear();
        return;
    }
    NumberSystem *numbers = s.system<NumberSystem>();
    Authority::Injecting replaying;
    while (!inbox_.empty()) {
        ShotEvent e = inbox_.front();
        inbox_.pop_front();
        if (numbers) {
            e.by_look = numbers->sure(e.weapon) && numbers->sure(e.desc3);
            e.ammo = numbers->to_local(e.ammo);
            e.weapon = numbers->to_local(e.weapon);
            e.desc3 = numbers->to_local(e.desc3);
        }
        IShotExecutor::Result r = executor_->replay(e);
        if (r == IShotExecutor::Result::Done) stats_.replayed++;
        else if ((u32)r < (u32)IShotExecutor::Result::Count) stats_.refused[(int)r]++;
    }
}

}  // namespace fl
