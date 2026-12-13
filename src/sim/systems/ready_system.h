// The host decides when a battle starts and when deployment and the initial orders end - for everyone. What holds his word
// back is only a game that is not there yet: a start waits until every player's game is in the lobby, a phase's end until
// every player's game is in that phase. Then it happens at once. (MiusPlayer, made for two, asks both players for both;
// the engine side - which hooks, how a phase is stepped, a game behind the host's phase catching up - is its.)
//
// In the menus (host): start_blocker() says who the battle waits for - a player whose game is not in the lobby, whose
// connection is lost, or who was in the program before this one and is not back yet. READY is a word to the host, no more.
//
// In a battle: the host's Start steps the phase once every game is in it; the other games step when they are behind the
// host's phase. A joining player's Start only tells the host that he has finished. Each game tells the host which phase it
// is in and whether its player has finished (PhaseReadyMsg); the host tells everyone who is waited for (PhaseWaitMsg).
//
// Whose game is waited for (host): every player with a place in the game, also one whose connection is lost while his
// place is kept (resume_grace; KICK frees it at once), and the players of the host's program before this one who are still
// loading (expect, for a limited time). Not waited for: a game that could not start the battle, and a FrontLink older than
// these messages - its Start button is its own, and it never says where it is.
#pragma once
#include "../messages.h"
#include "../system.h"
#include <map>
#include <string>
#include <vector>

namespace fl {

struct PhaseReadyMsg {               // client -> host, CH_EVENTS: on connecting and when it changes
    u32 done = 0;                    // phases this player is through: 1 deployment, 2 the initial orders too
    u32 at = 0;                      // the phase his game is in, plus one; 0: in none yet (the menus, still loading)
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.uint(done, 0, 2));
        FL_SER(s.uint(at, 0, 4));
        return true;
    }
};

struct PhaseWaitMsg {                // host -> all, CH_EVENTS: when it changes, and to every player who joins
    u32 phase = 3;                   // the phase that waits (0, 1); 3: none
    u64 waiting = 0;                 // bit per slot: his game is not in this phase yet
    u64 done = 0;                    // bit per slot: this player has pressed Start (slot 0: the host)
    u32 absent = 0;                  // players still loading the battle
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.uint(phase, 0, 3));
        FL_SER(s.u64_(waiting));
        FL_SER(s.u64_(done));
        FL_SER(s.uint(absent, 0, 64));
        return true;
    }
    bool operator==(const PhaseWaitMsg &o) const
    {
        return phase == o.phase && waiting == o.waiting && done == o.done && absent == o.absent;
    }
};

class ReadySystem : public ISystem {
public:
    const char *name() const override { return "ready"; }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;

    // host: the players (ids) of the program before this one, waited for until `until` while they are not back
    void expect(const std::vector<u64> &ids, double until);
    u32 absent(Session &s) const;
    // host: every player with a place in the game, and those still expected, for the next program's expect()
    std::string players_text(Session &s) const;
    static std::vector<u64> parse_players(const std::string &text);

    // ---- host, in the menus: whose game a battle waits for, as a line for the host ("": it may start)
    std::string start_blocker(Session &s) const;

    // ---- in a battle
    void set_gated(bool on) { gated_ = on; }         // this game's Start button comes here (the engine side's hooks are in)
    void engine_phase(int phase);                    // the engine's phase, as it broadcasts it
    // Start pressed. True: taken, the game must not act on it now (the host's: step_due says when; a player's: told to the host)
    bool press(Session &s);
    // Each frame: true when this game's phase is to be stepped now (the caller runs the engine's own Start)
    bool step_due(Session &s, double now);
    bool done(int slot) const;                       // for the player list: this player has finished the phase
    std::string status(Session &s) const;            // a line for the player ("" when nothing waits)

private:
    bool in_start_phase() const { return engine_ == 0 || engine_ == 1; }
    bool holds(Session &s) const;                    // the phase is everyone's: there are other players
    std::vector<int> places(Session &s) const;
    std::vector<int> not_there(Session &s) const;    // host: the players whose games are not in its phase yet
    u32 my_done() const;
    u32 my_at() const { return engine_ >= 0 && engine_ <= 3 ? (u32)engine_ + 1 : 0; }

    bool gated_ = false;
    int engine_ = -1;                                // the engine's phase, -1: not known
    u32 pressed_ = 0;                                // phases this player has pressed Start in
    double next_step_ = 0;
    PhaseWaitMsg wait_;                              // host: as last sent; client: as last told
    bool dirty_ = false;
    // host
    std::vector<u64> expected_;
    double expected_until_ = 0;
    std::map<int, PhaseReadyMsg> told_;              // slot -> where his game is, as it last said
    std::map<int, double> joined_;                   // slot -> since when connected
    // client
    PhaseReadyMsg sent_;
    double lost_since_ = -1;
    bool gave_up_ = false;                           // the host is gone for good: this game is on its own
};

}  // namespace fl
