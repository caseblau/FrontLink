#include "endgame_system.h"
#include "chat_system.h"
#include "clock_system.h"
#include "ground_system.h"
#include "stats_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>
#include <cmath>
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
    if (!session_ || !access_ || session_->authority().role == Role::Offline || !session_->connected() || !access_->ready()) return false;
    return !session_->is_host() || players(*session_).size() > 1;      // (a host alone: the game's own battle)
}

std::vector<int> EndgameSystem::players(Session &s) const
{
    std::vector<int> out = { kHostSlot };
    if (NetServer *server = s.server()) {
        for (int slot = 1; slot < server->max_slots(); slot++)
            if (server->peer(slot)) out.push_back(slot);
    } else if (ChatSystem *chat = s.system<ChatSystem>()) {
        for (const RosterEntry &e : chat->roster().players)
            if (e.slot != kHostSlot) out.push_back(e.slot);
    }
    return out;
}

bool EndgameSystem::agreed() const
{
    if (!access_) return false;
    const u32 a = access_->side(0), b = access_->side(1);
    return a && b && access_->truce(a) && access_->truce(b);
}

// ---------------------------------------------------------------- for the player
int EndgameSystem::truce_state(Session &s) const
{
    if (!active() || over_ || access_->over() || s.authority().phase != Phase::Battle) return 0;
    if (access_->fled(access_->side(0)) || access_->fled(access_->side(1))) return 0;
    if (agreed()) return 4;
    if (my_word_) return 2;
    const u32 me = s.local_slot() >= 0 && s.local_slot() < 32 ? 1u << s.local_slot() : 0;
    return (words_bits_ & ~me) || access_->truce(access_->side(1)) ? 3 : 1;
}

std::string EndgameSystem::status(Session &s) const
{
    if (!active() || over_ || access_->over() || s.authority().phase != Phase::Battle) return "";
    const int left = (int)std::ceil((std::max)(0.0f, access_->countdown()));
    for (int i = 0; i < 2; i++) {
        if (!access_->fled(access_->side(i))) continue;
        char t[16];
        snprintf(t, sizeof t, "%d:%02d", left / 60, left % 60);
        return std::string(i ? "The other side is withdrawing" : "Your side is withdrawing") + " - the battle ends in " + t;
    }
    if (agreed()) return "Ceasefire agreed - the battle ends in " + std::to_string(left) + " s";
    const int me = s.local_slot();
    std::string gave, missing;
    int n = 0;
    for (int p : players(s)) {
        const bool word = p == me ? my_word_ : p < 32 && (words_bits_ >> p & 1);
        if (p == me) continue;
        std::string &to = word ? gave : missing;
        to += (to.empty() ? "" : ", ") + shown_name(s, p);
        n += word;
    }
    if (my_word_) return missing.empty() ? "Ceasefire proposed" : "Ceasefire proposed - waiting for " + missing;
    if (n) return gave + (n > 1 ? " propose" : " proposes") + " a ceasefire - accept it in the ESC menu";
    if (access_->truce(access_->side(1))) return "The enemy proposes a ceasefire - accept it in the ESC menu";
    return "";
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
    if (StatsSystem *st = session_->system<StatsSystem>()) st->flush(*session_);      // (and the last shots' statistics)
    EndEventMsg e;
    e.kind = EndKind::Over;
    e.over = here;
    session_->broadcast_msg(CH_EVENTS, MSG_END_EVENT, e);
    stats_.overs_sent++;
    FL_INFO("endgame: the battle is over here (result %u) - the other games are told to end theirs now", here.result);
    for (const SideNumbers &n : here.sides)
        FL_INFO("endgame: the side %s: force %.0f at the start, %.0f now; ground %.0f, then %.0f%s", side_name(n.side), n.begin[0], n.end[0],
                n.begin[1], n.end[1], std::find(here.fled.begin(), here.fled.end(), n.side) != here.fled.end() ? "; it left the battle" : "");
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
    if (!active() || over_) return;
    // (a lost player whose place is kept has given no word: it is not agreed without him)
    const std::vector<int> all_players = players(s);
    u32 bits = 0;
    for (int p : all_players)
        if (word_of_[p] && p < 32) bits |= 1u << p;
    bool words_changed = bits != words_bits_;
    words_bits_ = bits;
    bool want[2] = { false, false }, commanded[2] = { false, false };
    for (int i = 0; i < 2; i++) {
        bool all = true;
        for (int p : all_players)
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
    if (s.is_client()) {
        // back with the host: it has forgotten this player's word, and may never have heard of his withdrawal
        EndEventMsg e;
        if (my_word_) {
            e.kind = EndKind::Word;
            e.flag = true;
            s.send_msg(kHostSlot, CH_EVENTS, MSG_END_EVENT, e);
        }
        if (s.authority().versus && access_ && access_->ready() && !over_ && access_->fled(access_->side(0))) {
            e.kind = EndKind::Flee;
            e.side = access_->side(0);
            e.flag = true;
            e.seconds = access_->countdown();
            s.send_msg(kHostSlot, CH_EVENTS, MSG_END_EVENT, e);
        }
        return;
    }
    settle_due_ = true;
    if (!access_ || !access_->ready()) return;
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
    word_of_.erase(slot);                          // (he gives it again when he is back; given up, nobody waits for it)
    settle_due_ = true;
}

bool EndgameSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    session_ = &s;
    if (m.type == MSG_SIDE_NUMBERS) {
        SideNumbersMsg msg;
        if (!decode(m.data, msg) || !access_ || !s.authority().versus) return true;
        if (s.is_host() || from != kHostSlot) return true;       // (joining games up to 0.5.5 send their own count: not used)
        for (const SideNumbers &n : msg.sides) {
            if (index_of(n.side) < 0) continue;
            access_->use_numbers(n);
            numbers_held_ = true;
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
        // (not asked: the phase - the host's clock may have said "over" first)
        if (host_over_ || access_->over()) return;
        host_over_ = true;
        host_said_ = e.over;
        stats_.ended_by_host++;
        FL_INFO("endgame: the host's battle is over (result %u there) - ending this one", e.over.result);
        if (GroundSystem *g = s.system<GroundSystem>()) g->apply_now(s);             // (the ground the host's result was made from)
        if (StatsSystem *st = s.system<StatsSystem>()) st->pre_step(s, 0);
        if (before_end) before_end();
        access_->end_now(e.over);
        break;
    }
}

void EndgameSystem::pre_step(Session &s, double)
{
    session_ = &s;
    if (!access_) { queue_.clear(); return; }
    work(s, true);
}

// Words and withdrawals are carried out while the battle is paused too (no steps then); ending it waits for a step.
void EndgameSystem::work(Session &s, bool may_end)
{
    if (!access_ || !access_->ready()) return;     // (kept until there is a battle to carry them out in)
    Authority::Injecting replaying;
    while (!queue_.empty() && (may_end || queue_.front().second.kind != EndKind::Over)) {
        auto e = queue_.front();
        queue_.pop_front();
        apply(s, e.first, e.second);
    }
    if (s.is_host() && settle_due_) settle(s);
}

// Host: who is in the battle has changed (a lost player's place given up comes without another word).
void EndgameSystem::look_at_players(Session &s)
{
    std::vector<int> now = players(s);
    if (now == players_) return;
    const bool was_alone = players_.size() < 2;
    players_.swap(now);
    settle_due_ = true;
    if (players_.size() > 1 && was_alone) word_of_[kHostSlot] = my_word_;
    if (players_.size() > 1 || was_alone) return;
    // alone again: the words are void, both sides are this game's (the computer plays the other one)
    my_word_ = false;
    words_bits_ = 0;
    word_of_.clear();
    settled_.clear();
    if (access_ && access_->ready()) {
        Authority::Injecting replaying;
        if (access_->truce(access_->side(0))) access_->set_truce(access_->side(0), false);
        access_->forget_numbers();
    }
}

void EndgameSystem::net_tick(Session &s, double now)
{
    session_ = &s;
    if (s.is_host()) {
        look_at_players(s);
        // (the last seconds run, and the joining games still need a step to end theirs: a pause would hold them up for ever)
        if (ClockSystem *clock = s.system<ClockSystem>()) clock->set_ending(over_ || (active() && agreed()));
    }
    if (s.is_client() && !s.connected() && numbers_held_) {         // (the host is lost: this game's own count again)
        numbers_held_ = false;
        if (access_) access_->forget_numbers();
    }
    work(s, false);
    if (access_ && s.is_host() && s.authority().versus && active() && !over_ && s.authority().phase == Phase::Battle) {
        float left = access_->countdown();
        double every = left >= 0 && left < 8 ? numbers_every_late : numbers_every;
        if (now >= next_numbers_) {
            next_numbers_ = now + every;
            SideNumbersMsg msg;
            for (int i = 0; i < 2; i++) {
                SideNumbers n;
                if (access_->numbers(access_->side(i), n)) msg.sides.push_back(n);
            }
            if (!msg.sides.empty()) s.broadcast_msg(CH_LATEST, MSG_SIDE_NUMBERS, msg);
            stats_.numbers_sent += !msg.sides.empty();
        }
    }
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.numbers_sent != b.numbers_sent || a.numbers_used != b.numbers_used)
        FL_INFO("endgame: %.0f s: side numbers sent %llu times, the host's used %llu times", report_every,
                a.numbers_sent - b.numbers_sent, a.numbers_used - b.numbers_used);
    reported_ = stats_;
}

}  // namespace fl
