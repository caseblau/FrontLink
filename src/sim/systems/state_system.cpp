#include "state_system.h"
#include "number_system.h"
#include "sight_system.h"
#include "../session.h"
#include "../../core/log.h"
#include "../../net/connection.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace fl {

// ---------------------------------------------------------------- delta coding (MiusPlayer's)
static void put_varint(Blob &out, u32 v)
{
    while (v >= 0x80) {
        out.push_back((u8)(v | 0x80));
        v >>= 7;
    }
    out.push_back((u8)v);
}

static bool get_varint(const u8 *&p, const u8 *end, u32 &v)
{
    v = 0;
    for (int shift = 0; p < end && shift < 35; shift += 7) {
        u8 b = *p++;
        v |= (u32)(b & 0x7f) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

void encode_delta(const Blob &base, const Blob &cur, Blob &out)
{
    out.clear();
    size_t n = cur.size(), i = 0;
    auto same = [&](size_t k) { return cur[k] == (k < base.size() ? base[k] : 0); };
    while (i < n) {
        size_t z = i;
        while (z < n && same(z)) z++;
        if (z == n) break;                         // (the rest unchanged: nothing more to say)
        size_t l = z;
        // a changed run ends at four or more unchanged bytes (shorter gaps are cheaper sent as data)
        for (size_t gap = 0; l < n; l++) {
            if (same(l)) {
                if (++gap >= 4) {
                    l -= gap - 1;
                    break;
                }
            } else {
                gap = 0;
            }
        }
        if (l > n) l = n;
        while (l > z && same(l - 1)) l--;
        put_varint(out, (u32)(z - i));
        put_varint(out, (u32)(l - z));
        for (size_t k = z; k < l; k++) out.push_back(cur[k] ^ (k < base.size() ? base[k] : 0));
        i = l;
    }
}

bool decode_delta(const Blob &base, const u8 *p, size_t len, u32 raw_size, Blob &out)
{
    if (raw_size > kMaxStateBytes) return false;
    out.assign(raw_size, 0);
    memcpy(out.data(), base.data(), (std::min)(base.size(), (size_t)raw_size));
    const u8 *end = p + len;
    size_t i = 0;
    while (p < end) {
        u32 z, l;
        if (!get_varint(p, end, z) || !get_varint(p, end, l)) return false;
        if ((u64)i + z + l > raw_size || (size_t)(end - p) < l) return false;
        i += z;
        for (u32 k = 0; k < l; k++) out[i + k] = (u8)((i + k < base.size() ? base[i + k] : 0) ^ p[k]);   // (XOR against the padded base)
        p += l;
        i += l;
    }
    return true;
}

// ---------------------------------------------------------------- both
void StateSystem::on_start(Session &s)
{
    numbers_ = s.system<NumberSystem>();
}

void StateSystem::on_player_joined(Session &s, int slot, bool)
{
    peers_.erase(slot);                            // a player (back): every unit whole again
    if (s.is_client()) {
        for (auto &kv : in_) kv.second.asked = false;
    }
}

void StateSystem::on_player_left(Session &, int slot)
{
    peers_.erase(slot);
}

bool StateSystem::sends_to(Session &s, int slot, EntityKey key) const
{
    const Authority &auth = s.authority();
    int owner = auth.owner_of(key);
    if (owner == slot) return false;               // never a player's own units back to him
    if (s.is_host()) return true;                  // (a versus player's own while deploying: loaded here, so sent on to the others)
    return slot == kHostSlot && owner == auth.local_slot;
}

void StateSystem::send_state(Session &s, int slot, EntityKey key, Out &o, const Blob &now, float *pos)
{
    static const Blob nothing;
    const Blob &base = o.whole ? nothing : o.sent;
    encode_delta(base, now, delta_);
    if (delta_.size() > kMaxStateBytes) {
        stats_.too_big++;
        return;
    }
    UnitStateMsg m;
    m.key = key;
    m.version = o.version + 1;
    m.base = o.whole ? 0 : o.version;
    m.raw_size = (u32)now.size();
    m.delta.swap(delta_);
    std::vector<u8> bytes = encode(m);
    m.delta.swap(delta_);
    if (bytes.empty() || !s.send(slot, CH_BULK, MSG_UNIT_STATE, bytes)) {
        stats_.held_back++;
        return;
    }
    if (o.whole) stats_.full_sent++;
    o.version = m.version;
    o.sent = now;
    o.whole = false;
    if (pos) memcpy(o.pos, pos, sizeof o.pos);
    stats_.versions_sent++;
    stats_.bytes += bytes.size();
    stats_.raw_bytes += now.size();
    peers_[slot].allowance -= (double)bytes.size();
}

// ---------------------------------------------------------------- the deciding game
void StateSystem::net_tick(Session &s, double now)
{
    IWorld *w = s.world();
    double dt = last_tick_ < 0 ? 0 : (std::min)(now - last_tick_, 0.5);
    last_tick_ = now;
    Phase ph = s.authority().phase;
    bool live = w && access_ && w->in_battle() && (ph == Phase::Deployment || ph == Phase::InitialOrders || ph == Phase::Battle);
    if (live && !s.remote_slots().empty()) {
        // a joining game's own units: only while what it saves reads the same in the host's game
        bool numbers_ok = s.is_host() || (numbers_ && numbers_->identical());
        std::vector<UnitInfo> units;
        w->list_units(units);
        if (units.size() != order_.size()) {
            order_.clear();
            for (const UnitInfo &u : units) order_.push_back(u.key);
            std::sort(order_.begin(), order_.end());
            cursor_ = 0;
        }
        SightSystem *sight = s.system<SightSystem>();
        std::vector<int> slots;
        for (int slot : s.remote_slots()) {
            Connection *c = s.connection(slot);
            Peer &p = peers_[slot];
            double rate = c ? c->stats().rate : 0;
            p.allowance = (std::min)(p.allowance + rate * rate_share * dt, rate * rate_share * 0.25);
            if (c && c->queued(CH_BULK) < max_queued && p.allowance > 0) slots.push_back(slot);
        }
        std::map<int, StateSameMsg> same;
        for (size_t n = 0; n < order_.size() && !slots.empty(); n++) {
            EntityKey key = order_[cursor_++ % order_.size()];
            if (w->position_only(key)) continue;
            bool saved = false;
            float pos[3] = {};
            Transform tr;
            bool have_pos = w->read_transform(key, tr);
            if (have_pos) {
                pos[0] = tr.pos.x;
                pos[1] = tr.pos.y;
                pos[2] = tr.pos.z;
            }
            for (size_t k = 0; k < slots.size();) {
                int slot = slots[k];
                if (!sends_to(s, slot, key)) { k++; continue; }
                if (!numbers_ok) {
                    stats_.numbers_differ++;
                    k++;
                    continue;
                }
                Out &o = peers_[slot].units[key];
                double every = key_kind(key) == ENTITY_VEHICLE ? vehicle_every : soldier_every;
                double since = now - o.checked;
                if (have_pos && o.version && since > 0) {
                    float dx = pos[0] - o.pos[0], dz = pos[2] - o.pos[2];
                    if (dx * dx + dz * dz < still_speed * still_speed * since * since) every = (std::max)(every, still_every);
                }
                // (one he has not spotted every unseen_every - and at once when he spots it)
                bool unseen = sight && sight->other_sees(s, slot, key) == 0;
                if (unseen) every = (std::max)(every, unseen_every);
                else if (o.unseen && o.version) every = 0;
                o.unseen = unseen;
                if (!o.whole && since < every) { k++; continue; }
                o.checked = now;
                if (!saved) {
                    saved = true;
                    stats_.saves++;
                    if (!access_->save(key, scratch_)) scratch_.clear();
                    else memset(scratch_.data(), 0, (std::min)(scratch_.size(), access_->motion_bytes()));
                }
                if (scratch_.empty()) { k++; continue; }
                if (!o.whole && o.sent == scratch_) {
                    stats_.unchanged++;
                    if (have_pos) memcpy(o.pos, pos, sizeof pos);
                    if (o.version) {
                        StateSameMsg &m = same[slot];
                        m.units.push_back({ key, o.version });
                        if (m.units.size() >= StateSameMsg::kMax) {
                            if (s.send_msg(slot, CH_STATE, MSG_STATE_SAME, m)) stats_.same_sent += m.units.size();
                            m.units.clear();
                        }
                    }
                    k++;
                    continue;
                }
                send_state(s, slot, key, o, scratch_, have_pos ? pos : nullptr);
                Connection *c = s.connection(slot);
                if (peers_[slot].allowance <= 0 || !c || c->queued(CH_BULK) >= max_queued) {
                    slots.erase(slots.begin() + k);              // this player has had enough for this tick
                    continue;
                }
                k++;
            }
        }
        for (auto &kv : same)
            if (!kv.second.units.empty() && s.send_msg(kv.first, CH_STATE, MSG_STATE_SAME, kv.second)) stats_.same_sent += kv.second.units.size();
    }
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.versions_sent != b.versions_sent)
        FL_INFO("state: %.0f s: %llu states sent (%llu whole), %.1f KB/s on the wire for %.1f KB/s of state; %llu unchanged, "
                "%llu held back by the line, %llu asked for whole again", report_every, a.versions_sent - b.versions_sent,
                a.full_sent - b.full_sent, (a.bytes - b.bytes) / 1024.0 / report_every, (a.raw_bytes - b.raw_bytes) / 1024.0 / report_every,
                a.unchanged - b.unchanged, a.held_back - b.held_back, a.resyncs_got - b.resyncs_got);
    if (a.put_back != b.put_back)
        FL_INFO("state: %.0f s: %llu units this game's simulation had changed put back as their deciding game has them",
                report_every, a.put_back - b.put_back);
    if (a.numbers_differ != b.numbers_differ)
        FL_INFO("state: this game numbers descriptions or objects otherwise than the host - its own units go by position alone");
    if (a.loads != b.loads || a.wrong_base != b.wrong_base)
        FL_INFO("state: %.0f s: %llu states loaded, %llu with this game's render handles differing (position only), "
                "%llu refused, %llu not the sender's to send, %llu built on a version not held (asked again)", report_every,
                a.results[(size_t)LoadResult::Loaded] - b.results[(size_t)LoadResult::Loaded] + a.results[(size_t)LoadResult::Underrun] -
                    b.results[(size_t)LoadResult::Underrun],
                a.results[(size_t)LoadResult::HandlesDiffer] - b.results[(size_t)LoadResult::HandlesDiffer],
                a.results[(size_t)LoadResult::Refused] - b.results[(size_t)LoadResult::Refused], a.not_owner - b.not_owner,
                a.wrong_base - b.wrong_base);
    reported_ = stats_;
}

// ---------------------------------------------------------------- the receiving game
bool StateSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type == MSG_STATE_RESYNC) {
        StateResyncMsg r;
        if (!decode(m.data, r)) return true;
        auto p = peers_.find(from);
        if (p == peers_.end()) return true;
        auto it = p->second.units.find(r.key);
        if (it != p->second.units.end()) {
            it->second.whole = true;
            it->second.checked = -1e9;
            stats_.resyncs_got++;
        }
        return true;
    }
    if (m.type == MSG_STATE_SAME) {
        StateSameMsg msg;
        if (!decode(m.data, msg)) { stats_.bad++; return true; }
        for (auto &u : msg.units) {
            auto it = in_.find(u.first);
            if (it == in_.end() || it->second.version != u.second || it->second.from != from) continue;   // (another on the way)
            it->second.check = true;
            stats_.same_got++;
        }
        return true;
    }
    if (m.type != MSG_UNIT_STATE) return false;
    UnitStateMsg msg;
    if (!decode(m.data, msg)) {
        stats_.bad++;
        return true;
    }
    const Authority &auth = s.authority();
    if (auth.owner_of(msg.key) != from || auth.is_local(msg.key)) {
        stats_.not_owner++;
        return true;
    }
    In &in = in_[msg.key];
    static const Blob nothing;
    const Blob *against = nullptr;
    if (!msg.base) against = &nothing;
    else if (in.version && msg.base == in.version && in.from == from) against = &in.have;
    if (!against) {
        stats_.wrong_base++;
        if (!in.asked) {                           // (once until a whole one comes: the ones on the way are as useless)
            in.asked = true;
            StateResyncMsg r;
            r.key = msg.key;
            r.have = in.version;
            s.send_msg(from, CH_BULK, MSG_STATE_RESYNC, r);
            stats_.resyncs_sent++;
        }
        return true;
    }
    Blob next;
    if (!decode_delta(*against, msg.delta.data(), msg.delta.size(), msg.raw_size, next)) {
        stats_.bad++;
        return true;
    }
    in.have.swap(next);
    in.version = msg.version;
    in.from = from;
    in.fresh = true;
    if (!msg.base) in.asked = false;
    stats_.received++;
    return true;
}

bool StateSystem::waits_for_numbers() const { return access_ && numbers_ && !(numbers_->ready() && numbers_->objects_ready()); }

void StateSystem::pre_step(Session &s, double)
{
    IWorld *w = s.world();
    if (!access_ || !w || !w->in_battle()) return;
    if (first_step_ < 0) first_step_ = s.now();
    if (s.now() - first_step_ < settle_seconds) return;
    if (s.is_client() && waits_for_numbers()) return;
    const Authority &auth = s.authority();
    LoadOptions opt;
    opt.numbers = s.is_client() ? numbers_ : nullptr;          // (the host loads a joining game's only when they agree)
    opt.keep_view = auth.versus;
    opt.keep_wheels = auth.phase == Phase::Battle;
    Authority::Injecting replaying;
    for (auto &kv : in_) {
        In &in = kv.second;
        if (in.check && !in.fresh && !in.after.empty()) {
            // its sender's game has it as the version loaded here: anything this game's simulation changed since goes back
            in.check = false;
            if (access_->save(kv.first, scratch_)) {
                blank_motion(scratch_);
                if (scratch_ != in.after) {
                    in.fresh = true;
                    stats_.put_back++;
                }
            }
        }
        in.check = false;
        if (!in.fresh) continue;
        in.fresh = false;
        if (auth.is_local(kv.first) || auth.owner_of(kv.first) != in.from || w->position_only(kv.first)) continue;     // (decided here now)
        LoadResult r = access_->load(kv.first, in.have, opt);
        stats_.loads++;
        stats_.results[(size_t)r]++;
        if (r != LoadResult::Loaded || !access_->save(kv.first, in.after)) in.after.clear();
        else blank_motion(in.after);
    }
}

void StateSystem::blank_motion(Blob &b) const
{
    memset(b.data(), 0, (std::min)(b.size(), access_->motion_bytes()));
}

}  // namespace fl
