#include "trench_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>

namespace fl {

static const size_t kMaxIn = 1 << 16, kMaxCraters = 60000, kMaxStamps = 8192, kMaxDigs = 4096;

void TrenchSystem::set_access(ITrenches *a)
{
    if (access_ && access_ != a) access_->set_policy(nullptr);
    access_ = a;
    if (a) a->set_policy(this);
    in_digs_.clear();
    in_stamps_.clear();
    in_craters_.clear();
}

// While this game builds its battle (its engine has not yet said which phase it is in) it digs for every squad itself:
// the battle is the same everywhere then, and a game that connects before it has finished building would otherwise
// leave the host's squads undug. (Not the session's phase: a joining game takes the host's, which may be further on.)
bool TrenchSystem::building(Session &s) const
{
    IWorld *w = s.world();
    return !w || !w->in_battle();
}

// A member of the squad this game knows (its up to 32 members are numbered after it).
EntityKey TrenchSystem::squad_key(Session &s, u32 squad) const
{
    IWorld *w = s.world();
    Transform t;
    for (u32 kind = ENTITY_VEHICLE; kind <= ENTITY_SOLDIER; kind++)
        for (u32 i = 0; i < 32; i++) {
            EntityKey k = make_key(kind, (squad & 0x7fffffe0u) | i);
            if (w && w->read_transform(k, t)) return k;
        }
    return 0;
}

// ---------------------------------------------------------------- the engine's questions
Verdict TrenchSystem::dig(u32 squad)
{
    Session *s = session_;
    if (!s || s->authority().role == Role::Offline || building(*s) || !s->connected()) return Verdict::RunLocal;
    if (Authority::injecting_depth() > 0) return Verdict::RunLocal;
    EntityKey k = squad_key(*s, squad);
    if (!k) return s->is_host() ? Verdict::RunAndReplicate : Verdict::Drop;   // (a squad this game cannot place: the host's word)
    return s->authority().gate(k);
}

Verdict TrenchSystem::crater()
{
    Session *s = session_;
    if (!s || s->authority().role == Role::Offline) return Verdict::RunLocal;
    if (s->is_host()) return Verdict::RunAndReplicate;
    return s->connected() && !building(*s) ? Verdict::Drop : Verdict::RunLocal;
}

// ---------------------------------------------------------------- sending
template <class M, class T>
void TrenchSystem::send_list(Session &s, int slot, u16 type, const std::vector<T> &list, size_t per, int except)
{
    for (size_t at = 0; at < list.size(); at += per) {
        M m;
        m.list.assign(list.begin() + at, list.begin() + std::min(list.size(), at + per));
        size_t bytes = encode(m).size();
        if (slot == kNoSlot) {
            s.broadcast_msg(CH_EVENTS, type, m, except);
            stats_.bytes += bytes * s.remote_slots().size();
        } else {
            s.send_msg(slot, CH_EVENTS, type, m);
            stats_.bytes += bytes;
        }
    }
}

void TrenchSystem::on_player_joined(Session &s, int slot, bool)
{
    if (s.is_host()) {                              // what the ground has had done to it so far
        const std::vector<DigRecord> &digs = digs_;
        send_list<DigsMsg>(s, slot, MSG_DIGS, digs, 64);
        send_list<StampsMsg>(s, slot, MSG_STAMPS, stamps_, 512);
        send_list<CratersMsg>(s, slot, MSG_CRATERS, craters_, 256);
        if (!digs.empty() || !stamps_.empty() || !craters_.empty())
            FL_INFO("trench: player %d is told of %zu squads' digs, %zu trenches stamped outside a dig and %zu craters", slot,
                    digs.size(), stamps_.size(), craters_.size());
        return;
    }
    // (connected again: the host gets this player's own digs once more)
    send_list<DigsMsg>(s, kHostSlot, MSG_DIGS, digs_, 64);
}

// ---------------------------------------------------------------- receiving
bool TrenchSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type == MSG_DIGS) {
        DigsMsg msg;
        if (!decode(m.data, msg)) return true;
        if (s.is_client() && from != kHostSlot) { stats_.not_host++; return true; }
        stats_.digs_received += msg.list.size();
        for (DigRecord &d : msg.list)
            if (in_digs_.size() < kMaxIn) in_digs_.push_back({ from, d });
        return true;
    }
    if (m.type == MSG_STAMPS) {
        StampsMsg msg;
        if (!decode(m.data, msg)) return true;
        if (from != kHostSlot || !s.is_client()) { stats_.not_host++; return true; }
        if (in_stamps_.size() < kMaxIn) in_stamps_.insert(in_stamps_.end(), msg.list.begin(), msg.list.end());
        return true;
    }
    if (m.type == MSG_CRATERS) {
        CratersMsg msg;
        if (!decode(m.data, msg)) return true;
        if (from != kHostSlot || !s.is_client()) { stats_.not_host++; return true; }
        if (in_craters_.size() < kMaxIn) in_craters_.insert(in_craters_.end(), msg.list.begin(), msg.list.end());
        return true;
    }
    return false;
}

void TrenchSystem::pre_step(Session &s, double)
{
    if (!access_) return;
    bool host = s.is_host();
    // what this game made
    std::vector<DigRecord> digs;
    std::vector<Stamp> stamps;
    std::vector<Crater> craters;
    access_->made(digs, stamps, craters);
    for (const DigRecord &d : digs)
        if (d.has_pos && digs_.size() < kMaxDigs) digs_.push_back(d);
    if (!digs.empty()) {
        stats_.digs_sent += digs.size();
        send_list<DigsMsg>(s, host ? kNoSlot : kHostSlot, MSG_DIGS, digs, 64);
    }
    if (host) {
        for (const Stamp &st : stamps)
            if (stamps_.size() < kMaxStamps) stamps_.push_back(st);
        for (const Crater &c : craters)
            if (craters_.size() < kMaxCraters) craters_.push_back(c);
        if (!s.remote_slots().empty()) {
            stats_.stamps_sent += stamps.size();
            stats_.craters_sent += craters.size();
            send_list<StampsMsg>(s, kNoSlot, MSG_STAMPS, stamps, 512);
            send_list<CratersMsg>(s, kNoSlot, MSG_CRATERS, craters, 256);
        }
    }

    // what the others made, in their order - once this game's battle is built (its own digs while it builds would
    // undo them; until then they wait)
    if (building(s)) return;
    if (!in_digs_.empty()) {
        std::vector<InDig> in;
        in.swap(in_digs_);
        std::map<int, std::vector<DigRecord>> pass_on;     // host: by who dug (each player skips his own)
        size_t k = 0;
        for (; k < in.size(); k++) {
            const InDig &d = in[k];
            if (host) {                             // a joining game's dig: one of its own squads, in its deployment
                EntityKey key = squad_key(s, d.d.squad);
                if (!key || s.authority().owner_of(key) != d.from) { stats_.digs_refused++; continue; }
            }
            GroundDone r;
            {
                Authority::Injecting replaying;
                r = access_->dig(d.d);
            }
            if (r == GroundDone::NotReady) break;
            if (r == GroundDone::Missing) { stats_.digs_missing++; continue; }
            stats_.digs_done++;
            if (host) {
                if (d.d.has_pos && digs_.size() < kMaxDigs) digs_.push_back(d.d);
                pass_on[d.from].push_back(d.d);
            }
        }
        in_digs_.insert(in_digs_.begin(), in.begin() + k, in.end());
        for (auto &b : pass_on) {
            stats_.digs_passed_on += b.second.size();
            send_list<DigsMsg>(s, kNoSlot, MSG_DIGS, b.second, 64, b.first);
        }
    }
    if (!in_stamps_.empty()) {
        size_t k = 0;
        for (; k < in_stamps_.size(); k++) {
            GroundDone r = access_->stamp(in_stamps_[k]);
            if (r == GroundDone::NotReady) break;
            if (r == GroundDone::Had) stats_.stamps_had++;
            else if (r == GroundDone::Done) stats_.stamped++;
        }
        in_stamps_.erase(in_stamps_.begin(), in_stamps_.begin() + k);
    }
    if (!in_craters_.empty()) {
        size_t k = 0;
        for (; k < in_craters_.size(); k++) {
            GroundDone r = access_->crater(in_craters_[k]);
            if (r == GroundDone::NotReady) break;
            if (r == GroundDone::Had) stats_.craters_had++;
            else if (r == GroundDone::Done) stats_.craters_made++;
        }
        in_craters_.erase(in_craters_.begin(), in_craters_.begin() + k);
    }
}

void TrenchSystem::net_tick(Session &, double now)
{
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.digs_sent != b.digs_sent || a.digs_received != b.digs_received)
        FL_INFO("trench: %.0f s: %llu digs of this game's sent, %llu received: %llu carried out here, %llu for squads not here, "
                "%llu refused (not the sender's), %llu passed on", report_every, a.digs_sent - b.digs_sent,
                a.digs_received - b.digs_received, a.digs_done - b.digs_done, a.digs_missing - b.digs_missing,
                a.digs_refused - b.digs_refused, a.digs_passed_on - b.digs_passed_on);
    if (a.craters_sent != b.craters_sent || a.craters_made != b.craters_made || a.stamped != b.stamped || a.stamps_sent != b.stamps_sent)
        FL_INFO("trench: %.0f s: %llu craters and %llu stamps sent; %llu of the host's craters made here (%llu had already), %llu "
                "stamps made (%llu had)", report_every, a.craters_sent - b.craters_sent, a.stamps_sent - b.stamps_sent,
                a.craters_made - b.craters_made, a.craters_had - b.craters_had, a.stamped - b.stamped, a.stamps_had - b.stamps_had);
    reported_ = stats_;
}

}  // namespace fl
