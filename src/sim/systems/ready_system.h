// Nobody runs ahead: the host cannot start a battle, and no game leaves deployment or the initial orders, before every
// player is ready. (MiusPlayer had both rules for two players - a skirmish's start, and the Start button of a battle.)
//
// In the menus (host): start_blocker() says who the battle waits for - a player who has not pressed READY, whose game is
// not in the lobby, whose connection is lost, or who was in the program before this one and is not back yet.
//
// In a battle: the game's Start button only marks its player as done with the phase (press). The host's game steps the
// phase once he and every player are done; the other games step when they are behind the host's phase. Each game tells the
// host how far its player is (PhaseReadyMsg); the host tells everyone who is waited for (PhaseWaitMsg).
//
// Who is waited for (host): every player with a place in the game, also one whose connection is lost while his place is
// kept (resume_grace; KICK frees it at once), and the players of the host's program before this one who are still loading
// (expect, for a limited time). Not waited for: a game that could not start the battle, and a FrontLink older than these
// messages - its Start button is its own, and it never says it is ready.
#pragma once
#include "../messages.h"
#include "../system.h"
#include <map>
#include <string>
#include <vector>

namespace fl {

struct PhaseReadyMsg {               // client -> host, CH_EVENTS: on connecting and when it changes
    u32 done = 0;                    // phases this player is through: 1 deployment, 2 the initial orders too
    template <class S> bool serialize(S &s) { FL_SER(s.uint(done, 0, 2)); return true; }
};

struct PhaseWaitMsg {                // host -> all, CH_EVENTS: when it changes, and to every player who joins
    u32 phase = 3;                   // the phase that waits (0, 1); 3: none
    u64 waiting = 0;                 // bit per slot: not done with it yet (slot 0: the host)
    u32 absent = 0;                  // players still loading the battle
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.uint(phase, 0, 3));
        FL_SER(s.u64_(waiting));
        FL_SER(s.uint(absent, 0, 64));
        return true;
    }
    bool operator==(const PhaseWaitMsg &o) const { return phase == o.phase && waiting == o.waiting && absent == o.absent; }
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

    // ---- host, in the menus: who a battle waits for, as a line for the host ("": it may start). need_ready false: READY
    // is not asked for, only that every player's game is there (a battle out of the turn both have just ended)
    std::string start_blocker(Session &s, bool need_ready = true) const;

    // ---- in a battle
    void set_gated(bool on) { gated_ = on; }         // this game's Start button comes here (the engine side's hooks are in)
    void engine_phase(int phase);                    // the engine's phase, as it broadcasts it
    // Start pressed. True: taken - the player is done with this phase, the game must not act on it now
    bool press(Session &s);
    // Each frame: true when this game's phase is to be stepped now (the caller runs the engine's own Start)
    bool step_due(Session &s, double now);
    bool done(int slot) const;                       // for the player list: this player waits for the others
    std::string status(Session &s) const;            // a line for the player ("" when nothing waits)

private:
    bool in_start_phase() const { return engine_ == 0 || engine_ == 1; }
    bool holds(Session &s) const;                    // the phase is everyone's: there are other players
    std::vector<int> places(Session &s) const;
    std::vector<int> not_done(Session &s) const;     // host: the players the phase waits for
    u32 my_done() const;

    bool gated_ = false;
    int engine_ = -1;                                // the engine's phase, -1: not known
    u32 pressed_ = 0;                                // phases this player has pressed Start in
    double next_step_ = 0;
    PhaseWaitMsg wait_;                              // host: as last sent; client: as last told
    bool dirty_ = false;
    // host
    std::vector<u64> expected_;
    double expected_until_ = 0;
    std::map<int, u32> told_;                        // slot -> PhaseReadyMsg::done
    std::map<int, double> joined_;                   // slot -> since when connected
    // client
    u32 sent_ = 0;
    double lost_since_ = -1;
    bool gave_up_ = false;                           // the host is gone for good: this game is on its own
};

}  // namespace fl
