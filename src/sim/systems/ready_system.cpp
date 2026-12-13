#include "ready_system.h"
#include "chat_system.h"
#include "lobby_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace fl {

static const double kOlderAfter = 15;        // connected this long and not a word about phases: a FrontLink without them
static const double kStepEvery = 1.5;        // between two steps of the phase (the engine's broadcast comes in between)

static const char *phase_words(int phase) { return phase == 0 ? "deployment" : "the initial orders"; }

static std::string players_word(u32 n) { return n == 1 ? std::string("a player") : std::to_string(n) + " players"; }

// ---------------------------------------------------------------- who is in the game
std::vector<int> ReadySystem::places(Session &s) const
{
    std::vector<int> out;
    if (NetServer *sv = s.server())
        for (int slot = 1; slot < sv->max_slots(); slot++) if (sv->peer(slot)) out.push_back(slot);
    return out;
}

void ReadySystem::expect(const std::vector<u64> &ids, double until)
{
    expected_ = ids;
    expected_until_ = until;
}

u32 ReadySystem::absent(Session &s) const { return s.now() < expected_until_ ? (u32)expected_.size() : 0; }

std::string ReadySystem::players_text(Session &s) const
{
    std::vector<u64> ids;
    for (int slot : places(s)) ids.push_back(s.server()->peer(slot)->player_id);
    if (absent(s)) ids.insert(ids.end(), expected_.begin(), expected_.end());
    std::string out;
    for (u64 id : ids) {
        char t[24];
        sprintf_s(t, "%llx", (unsigned long long)id);
        out += (out.empty() ? "" : ",") + std::string(t);
    }
    return out;
}

std::vector<u64> ReadySystem::parse_players(const std::string &text)
{
    std::vector<u64> ids;
    for (size_t at = 0; at < text.size() && ids.size() < 64;) {
        size_t comma = text.find(',', at);
        std::string one = text.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        u64 id = strtoull(one.c_str(), nullptr, 16);
        if (id && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
        if (comma == std::string::npos) break;
        at = comma + 1;
    }
    return ids;
}

void ReadySystem::on_player_joined(Session &s, int slot, bool)
{
    dirty_ = true;                           // a client tells the host where it is, the host everyone who is waited for
    if (s.is_client()) { wait_ = PhaseWaitMsg(); return; }
    told_.erase(slot);                       // (his game says anew where it is: it may be another program)
    joined_[slot] = s.now();
    if (const Peer *p = s.server() ? s.server()->peer(slot) : nullptr)
        expected_.erase(std::remove(expected_.begin(), expected_.end(), p->player_id), expected_.end());
}

// ---------------------------------------------------------------- the menus: the battle's start
std::string ReadySystem::start_blocker(Session &s) const
{
    auto *lobby = s.system<LobbySystem>();
    if (!s.is_host() || !s.server() || !lobby) return "";
    std::string who;
    auto add = [&](const std::string &t) { who += (who.empty() ? "" : ", ") + t; };
    for (int slot : places(s)) {
        if (!s.server()->peer(slot)->connected) add(s.player_name(slot) + " (connection lost)");
        else if (!lobby->in_menu(slot)) add(s.player_name(slot) + " (not in the lobby yet)");
    }
    if (u32 n = absent(s)) add(players_word(n) + " still on the way (" + std::to_string((int)std::ceil(expected_until_ - s.now())) + " s)");
    return who.empty() ? "" : "Waiting for " + who;
}

// ---------------------------------------------------------------- a battle: deployment and the initial orders
void ReadySystem::engine_phase(int phase)
{
    if (engine_ == phase) return;
    engine_ = phase;
    dirty_ = true;
}

u32 ReadySystem::my_done() const
{
    u32 past = engine_ <= 0 ? 0u : (u32)(std::min)(engine_, 2);       // (a game whose Start is not hooked went on by itself)
    return (std::max)(pressed_, past);
}

std::vector<int> ReadySystem::not_there(Session &s) const
{
    std::vector<int> out;
    auto *lobby = s.system<LobbySystem>();
    for (int slot : places(s)) {
        if (lobby && lobby->cannot_start(slot)) continue;
        auto t = told_.find(slot);
        if (t != told_.end()) {
            const Peer *p = s.server()->peer(slot);
            if ((int)t->second.at <= engine_ || (p && !p->connected)) out.push_back(slot);
            continue;
        }
        auto j = joined_.find(slot);
        if (j == joined_.end() || s.now() - j->second <= kOlderAfter) out.push_back(slot);
    }
    return out;
}

bool ReadySystem::holds(Session &s) const
{
    if (!in_start_phase()) return false;
    if (s.is_client()) return !gave_up_;
    return s.is_host() && (!places(s).empty() || absent(s) > 0);
}

bool ReadySystem::press(Session &s)
{
    if (!holds(s)) return false;
    if ((int)pressed_ <= engine_) {
        pressed_ = (u32)engine_ + 1;
        dirty_ = true;
        if (s.is_host()) FL_INFO("ready: the host ends %s", phase_words(engine_));
        else FL_INFO("ready: this player has finished %s", phase_words(engine_));
    }
    return true;
}

bool ReadySystem::step_due(Session &s, double now)
{
    if (!in_start_phase() || now < next_step_) return false;
    bool pressed = (int)pressed_ > engine_;
    const char *why = nullptr;
    if (s.is_host()) {
        if (pressed && !absent(s) && not_there(s).empty()) why = "the host's word, every game is in it";
    } else {
        int host = (int)s.authority().phase;
        if (host > engine_ && host <= (int)Phase::Battle) why = "the host's game is further";
        else if (pressed && gave_up_) why = "the host is gone";
    }
    if (!why) return false;
    next_step_ = now + kStepEvery;
    FL_INFO("ready: leaving %s (%s)", phase_words(engine_), why);
    return true;
}

bool ReadySystem::done(int slot) const
{
    return gated_ && in_start_phase() && (int)wait_.phase == engine_ && slot >= 0 && slot < 64 && (wait_.done >> slot & 1);
}

std::string ReadySystem::status(Session &s) const
{
    if (!gated_ || !holds(s)) return "";
    const bool mine = (int)pressed_ > engine_, known = (int)wait_.phase == engine_;
    const std::string ends = engine_ == 0 ? "ends deployment" : "starts the battle";
    if (s.is_client()) {
        if (gave_up_) return "";
        return mine ? "You have finished - the host " + ends : "The host " + ends + " for everyone - press Start when you have finished";
    }
    std::string away, busy;
    for (int slot = 1; known && slot < 64; slot++) {
        const Peer *p = s.server()->peer(slot);
        if (!p) continue;
        if (wait_.waiting >> slot & 1) away += (away.empty() ? "" : ", ") + shown_name(s, slot) + (p->connected ? "" : " (connection lost)");
        else if (!(wait_.done >> slot & 1)) busy += (busy.empty() ? "" : ", ") + shown_name(s, slot);
    }
    if (known && wait_.absent) away += (away.empty() ? "" : " and ") + players_word(wait_.absent) + " still loading";
    if (mine) return away.empty() ? "" : "Start pressed - it goes on once every game is here: " + away;
    if (!away.empty()) return "Not here yet: " + away + " - your Start waits for that";
    const std::string press_start = std::string("Press Start: it ") + ends + " for everyone";
    if (busy.empty()) return known ? "Everyone has finished " + std::string(phase_words(engine_)) + " - press Start" : press_start;
    return press_start + " (not finished: " + busy + ")";
}

bool ReadySystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type == MSG_PHASE_READY) {
        PhaseReadyMsg r;
        if (!s.is_host() || from <= 0 || from >= 64 || !decode(m.data, r)) return true;
        const PhaseReadyMsg was = told_.count(from) ? told_[from] : PhaseReadyMsg();
        if (r.done > was.done) FL_INFO("ready: %s has finished %s", s.player_name(from).c_str(), phase_words((int)r.done - 1));
        if (r.at != was.at && (r.at == 1 || r.at == 2)) FL_INFO("ready: the game of %s is in %s", s.player_name(from).c_str(), phase_words((int)r.at - 1));
        told_[from] = r;
        return true;
    }
    if (m.type == MSG_PHASE_WAIT) {
        PhaseWaitMsg w;
        if (s.is_client() && from == kHostSlot && decode(m.data, w)) wait_ = w;
        return true;
    }
    return false;
}

void ReadySystem::net_tick(Session &s, double now)
{
    if (s.is_client()) {
        ClientState st = s.client() ? s.client()->state() : ClientState::Disconnected;
        if (s.connected()) { lost_since_ = -1; gave_up_ = false; }
        else {
            // as long as this game tries to reach the host (Session::update) it does not go on without him
            if (lost_since_ < 0) lost_since_ = now;
            double patience = (std::max)(s.config().server.resume_grace, s.config().first_connect_patience);
            bool gone = st == ClientState::Rejected || now - lost_since_ > patience;
            if (gone && !gave_up_) FL_INFO("ready: the host is gone - this game's phases are its own again");
            gave_up_ = gone;
        }
        PhaseReadyMsg r;
        r.done = my_done();
        r.at = my_at();
        if (s.connected() && (dirty_ || r.done != sent_.done || r.at != sent_.at)) {
            dirty_ = false;
            sent_ = r;
            s.send_msg(kHostSlot, CH_EVENTS, MSG_PHASE_READY, r);
        }
        return;
    }
    if (!s.is_host()) return;
    PhaseWaitMsg w;
    if (gated_ && in_start_phase()) {
        w.phase = (u32)engine_;
        if ((int)pressed_ > engine_) w.done |= 1;
        for (auto &t : told_) if (t.first < 64 && (int)t.second.done > engine_) w.done |= 1ull << t.first;
        for (int slot : not_there(s)) if (slot < 64) w.waiting |= 1ull << slot;
        w.absent = (std::min)(absent(s), 64u);
    }
    if (!dirty_ && w == wait_) return;
    dirty_ = false;
    wait_ = w;
    s.broadcast_msg(CH_EVENTS, MSG_PHASE_WAIT, wait_);
}

}  // namespace fl
