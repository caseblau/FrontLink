#include "endgame_system.h"
#include "ground_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <cstring>

namespace fl {

static const char *side_name(u32 side)
{
    static char name[2][8];
    static int at;
    char *n = name[at ^= 1];
    memcpy(n, &side, 4);
    n[4] = 0;
    return n;
}

bool EndgameSystem::active() const
{
    return session_ && access_ && session_->authority().role != Role::Offline && session_->connected() && access_->ready();
}

int EndgameSystem::index_of(u32 side)
{
    if (!access_ || !side) return -1;
    return side == access_->side(0) ? 0 : side == access_->side(1) ? 1 : -1;
}

int EndgameSystem::slot_index(int slot) const
{
    return slot != kHostSlot && session_ && session_->authority().versus ? 1 : 0;
}

// ---------------------------------------------------------------- the engine's hooks
bool EndgameSystem::flee_allowed(u32 side, bool manual)
{
    if (!active()) return true;
    int i = index_of(side);
    bool host = session_->is_host(), versus = session_->authority().versus;
    // versus: each game for its own side (the host also for a side nobody commands - there is none); co-op: the host, and
    // a player's own press of Withdraw
    bool allowed = i >= 0 && (host ? (!versus || i == 0) : (i == 0 && (versus || manual)));
    if (!allowed && !stats_.flees_dropped++)
        FL_INFO("endgame: this game's own view that the side %s should leave the battle is not acted on - that is for the "
                "game that decides it", side_name(side));
    return allowed;
}

void EndgameSystem::fled(u32 side, bool manual, float countdown)
{
    if (!active()) return;
    EndEventMsg e;
    e.kind = EndKind::Flee;
    e.side = side;
    e.flag = manual;
    e.seconds = countdown;
    stats_.flees++;
    FL_INFO("endgame: the side %s leaves the battle%s - it ends in %.0f s; the other games are told", side_name(side),
            manual ? " (Withdraw pressed)" : "", countdown);
    if (session_->is_host()) session_->broadcast_msg(CH_EVENTS, MSG_END_EVENT, e);
    else session_->send_msg(kHostSlot, CH_EVENTS, MSG_END_EVENT, e);
}

bool EndgameSystem::side_truce_allowed(u32)
{
    if (!active()) return true;
    return session_->is_host() && !session_->authority().versus;     // a player speaks for his side; the host's computer for its
}

void EndgameSystem::side_truce_changed(u32 side, bool want)
{
    if (!active() || !session_->is_host()) return;
    settled_[side] = want;
    EndEventMsg e;
    e.kind = EndKind::Truce;
    e.side = side;
    e.flag = want;
    e.words = words_bits_;
    session_->broadcast_msg(CH_EVENTS, MSG_END_EVENT, e);
    stats_.truces_sent++;
    FL_INFO("endgame: the computer's side %s %s", side_name(side), want ? "proposes a ceasefire" : "fights on");
}

void EndgameSystem::word(bool want)
{
    my_word_ = want;
    stats_.words++;
    FL_INFO("endgame: this player %s", want ? "proposes a ceasefire" : "takes the ceasefire proposal back");
    if (!active()) {                               // (alone: the game's own routine, as without this module)
        if (access_) access_->set_truce(access_->side(0), want);
        return;
    }
    if (session_->is_host()) {
        word_of_[kHostSlot] = want;
        settle_due_ = true;
    } else {
        EndEventMsg e;
        e.kind = EndKind::Word;
        e.flag = want;
        session_->send_msg(kHostSlot, CH_EVENTS, MSG_END_EVENT, e);
    }
}

bool EndgameSystem::may_end()
{
    if (!active() || session_->is_host()) return true;
    if (!stats_.waited++) FL_INFO("endgame: the battle has run out here - it ends when the host's game ends it");
    return false;
}

void EndgameSystem::ended(const EndOver &here)
{
    over_ = true;
    if (!session_ || !session_->is_host()) return;
    last_over_ = here;
    if (GroundSystem *g = session_->system<GroundSystem>()) g->flush(*session_);      // (the ground as it stands at the end goes first)
    EndEventMsg e;
    e.kind = EndKind::Over;
    e.over = here;
    session_->broadcast_msg(CH_EVENTS, MSG_END_EVENT, e);
    stats_.overs_sent++;
    FL_INFO("endgame: the battle is over here (result %u) - the other games are told to end theirs now", here.result);
}

u32 EndgameSystem::result_here(u32 result)
{
    over_ = true;
    if (!host_over_ || !access_) return result;
    u32 want = access_->side(0) == host_said_.host_side ? host_said_.result : 6 - host_said_.result;
    if (want != result) {
        stats_.verdicts_replaced++;
        FL_INFO("endgame: this game's own numbers gave result %u, the host's give %u - the host's stand", result, want);
    }
    return want;
}

// ---------------------------------------------------------------- host: the ceasefire
void EndgameSystem::settle(Session &s)
{
    settle_due_ = false;
    if (!access_ || !access_->ready() || over_) return;
    std::vector<int> players = { kHostSlot };
    for (int slot : s.remote_slots()) players.push_back(slot);
    u32 bits = 0;
    for (int p : players)
        if (word_of_[p] && p < 32) bits |= 1u << p;
    bool words_changed = bits != words_bits_;
    words_bits_ = bits;
    bool want[2] = { false, false }, commanded[2] = { false, false };
    for (int i = 0; i < 2; i++) {
        bool all = true;
        for (int p : players)
            if (slot_index(p) == i) {
                commanded[i] = true;
                all = all && word_of_[p];
            }
        want[i] = commanded[i] && all;
    }
    bool changed = false;
    for (int i = 0; i < 2; i++) {
        u32 side = access_->side(i);
        if (!side) continue;
        bool w = want[i];
        if (!commanded[i]) {                       // the computer's side: its own word - but in co-op it accepts once the players ask
            if (!want[0]) continue;
            w = true;
        }
        if (access_->truce(side) != w || settled_.find(side) == settled_.end() || settled_[side] != w) {
            if (access_->truce(side) != w) access_->set_truce(side, w);
            settled_[side] = w;
            changed = true;
        }
    }
    if (changed || words_changed) send_truces(s, kNoSlot);
    shorten_if_agreed();
}

void EndgameSystem::send_truces(Session &s, int to)
{
    for (int i = 0; i < 2; i++) {
        u32 side = access_->side(i);
        if (!side) continue;
        EndEventMsg e;
        e.kind = EndKind::Truce;
        e.side = side;
        e.flag = access_->truce(side);
        e.words = words_bits_;
        if (to == kNoSlot) s.broadcast_msg(CH_EVENTS, MSG_END_EVENT, e);
        else s.send_msg(to, CH_EVENTS, MSG_END_EVENT, e);
        stats_.truces_sent++;
    }
}

void EndgameSystem::shorten_if_agreed()
{
    u32 a = access_->side(0), b = access_->side(1);
    if (!a || !b || !access_->truce(a) || !access_->truce(b)) return;
    float left = access_->countdown();
    if (left > agreed_seconds) {
        access_->shorten(agreed_seconds);
        stats_.shortened++;
        FL_INFO("endgame: every side wants the ceasefire - the battle ends in %g s", agreed_seconds);
    }
}

// ---------------------------------------------------------------- players
void EndgameSystem::on_player_joined(Session &s, int slot, bool)
{
    session_ = &s;
    if (!s.is_host() || !access_ || !access_->ready()) return;
    // where this battle stands, once more
    for (int i = 0; i < 2; i++) {
        u32 side = access_->side(i);
        if (!side || !access_->fled(side)) continue;
        EndEventMsg e;
        e.kind = EndKind::Flee;
        e.side = side;
        e.seconds = access_->countdown();
        s.send_msg(slot, CH_EVENTS, MSG_END_EVENT, e);
    }
    send_truces(s, slot);
    if (over_) {
        EndEventMsg e;
        e.kind = EndKind::Over;
        e.over = last_over_;
        s.send_msg(slot, CH_EVENTS, MSG_END_EVENT, e);
    }
}

void EndgameSystem::on_player_left(Session &s, int slot)
{
    if (!s.is_host()) return;
    word_of_.erase(slot);                          // (the others' word no longer waits on his)
    settle_due_ = true;
}

bool EndgameSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    session_ = &s;
    if (m.type == MSG_SIDE_NUMBERS) {
        SideNumbersMsg msg;
        if (!decode(m.data, msg) || !access_ || !s.authority().versus) return true;
        for (const SideNumbers &n : msg.sides) {
            if (s.is_host()) {
                // a joining game's count of the side its player commands
                if (from == kHostSlot || index_of(n.side) != slot_index(from) || index_of(n.side) != 1) continue;
                numbers_[n.side] = n;
            } else if (from != kHostSlot || index_of(n.side) != 1) {
                continue;
            }
            access_->use_numbers(n);
            stats_.numbers_used++;
        }
        return true;
    }
    if (m.type != MSG_END_EVENT) return false;
    EndEventMsg e;
    if (!decode(m.data, e)) return true;
    if (s.is_client() && from != kHostSlot) { stats_.not_host++; return true; }
    if (s.is_host() && (e.kind == EndKind::Truce || e.kind == EndKind::Over)) { stats_.not_host++; return true; }
    queue_.push_back({ from, e });
    return true;
}

void EndgameSystem::apply(Session &s, int from, const EndEventMsg &e)
{
    switch (e.kind) {
    case EndKind::Flee: {
        int i = index_of(e.side);
        if (s.is_host()) {
            // a joining game's word for the side its player commands
            if (i < 0 || i != slot_index(from) || !(s.authority().versus || e.flag)) { stats_.flees_refused++; return; }
        } else if (i < 0) {
            return;
        }
        if (access_->fled(e.side)) return;
        access_->flee(e.side, e.seconds);
        stats_.flees_applied++;
        FL_INFO("endgame: the side %s leaves the battle%s, says its game - carried out here; the battle ends in %.0f s",
                side_name(e.side), e.flag ? " (its player pressed Withdraw)" : "", access_->countdown());
        if (s.is_host())
            for (int slot : s.remote_slots())
                if (slot != from) s.send_msg(slot, CH_EVENTS, MSG_END_EVENT, const_cast<EndEventMsg &>(e));
        break;
    }
    case EndKind::Word:
        if (!s.is_host()) return;
        word_of_[from] = e.flag;
        settle_due_ = true;
        FL_INFO("endgame: player %d %s", from, e.flag ? "proposes a ceasefire" : "takes the ceasefire proposal back");
        break;
    case EndKind::Truce:
        words_bits_ = e.words;
        if (index_of(e.side) < 0) return;
        if (access_->truce(e.side) != e.flag) {
            access_->set_truce(e.side, e.flag);
            stats_.truces_applied++;
        }
        shorten_if_agreed();
        break;
    case EndKind::Over:
        if (host_over_ || access_->over() || s.authority().phase != Phase::Battle) return;
        host_over_ = true;
        host_said_ = e.over;
        stats_.ended_by_host++;
        FL_INFO("endgame: the host's battle is over (result %u there) - ending this one", e.over.result);
        if (GroundSystem *g = s.system<GroundSystem>()) g->apply_now(s);             // (the ground the host's result was made from)
        access_->end_now(e.over);
        break;
    }
}

void EndgameSystem::pre_step(Session &s, double)
{
    session_ = &s;
    if (!access_) { queue_.clear(); return; }
    if (!access_->ready()) return;                 // (kept until there is a battle to carry them out in)
    Authority::Injecting replaying;
    while (!queue_.empty()) {
        auto e = queue_.front();
        queue_.pop_front();
        apply(s, e.first, e.second);
    }
    if (s.is_host() && settle_due_) settle(s);
}

void EndgameSystem::net_tick(Session &s, double now)
{
    session_ = &s;
    if (access_ && s.authority().versus && active() && !over_ && s.authority().phase == Phase::Battle) {
        float left = access_->countdown();
        double every = left >= 0 && left < 8 ? numbers_every_late : numbers_every;
        if (now >= next_numbers_) {
            next_numbers_ = now + every;
            SideNumbersMsg msg;
            SideNumbers own;
            if (access_->numbers(access_->side(0), own)) msg.sides.push_back(own);
            if (s.is_host()) {
                // the host passes every side's on: its own, and the other as a game that commands it counts it
                auto other = numbers_.find(access_->side(1));
                if (other != numbers_.end()) msg.sides.push_back(other->second);
                if (!msg.sides.empty()) s.broadcast_msg(CH_LATEST, MSG_SIDE_NUMBERS, msg);
            } else if (!msg.sides.empty()) {
                s.send_msg(kHostSlot, CH_LATEST, MSG_SIDE_NUMBERS, msg);
            }
            stats_.numbers_sent += !msg.sides.empty();
        }
    }
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.numbers_sent != b.numbers_sent || a.numbers_used != b.numbers_used)
        FL_INFO("endgame: %.0f s: side numbers sent %llu times, another game's used %llu times", report_every,
                a.numbers_sent - b.numbers_sent, a.numbers_used - b.numbers_used);
    reported_ = stats_;
}

}  // namespace fl
