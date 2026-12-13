// The end of a battle between games (endgame.h).
//   The engine's hooks ask this system before the trigger manager acts and tell it what it did:
//     flee_allowed / fled             a side leaving the battle
//     side_truce_allowed / _changed   the computer side's ceasefire word (only the host's computer speaks, in co-op)
//     word                            this game's player gives or takes back his ceasefire word (the routine is not run:
//                                     the host settles each side's word and every game sets it)
//     may_end / ended                 the battle runs out: the host ends it and sends its result; a joining game waits
//     result_here                     the verdict on its way to the statistics: a joining game shows the host's
//   Received events are carried out before the next simulation step. Which side a player commands follows Authority: the
//   host's player's side, and in versus every joining player the other one.
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../endgame.h"
#include <deque>
#include <functional>
#include <map>
#include <string>

namespace fl {

class EndgameSystem : public ISystem {
public:
    struct Stats {
        u64 flees = 0, flees_applied = 0, flees_dropped = 0, flees_refused = 0;
        u64 words = 0, truces_sent = 0, truces_applied = 0, shortened = 0;
        u64 numbers_sent = 0, numbers_used = 0;
        u64 waited = 0, overs_sent = 0, ended_by_host = 0, verdicts_replaced = 0, not_host = 0;
    };

    const char *name() const override { return "endgame"; }
    void on_start(Session &s) override { session_ = &s; }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &s, int slot) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;

    void set_access(IEndgame *a) { access_ = a; }
    const Stats &stats() const { return stats_; }

    // from the engine's hooks
    bool flee_allowed(u32 side, bool manual);
    void fled(u32 side, bool manual, float countdown);
    bool side_truce_allowed(u32 side);
    void side_truce_changed(u32 side, bool want);
    void word(bool want);
    bool may_end();
    void ended(const EndOver &here);
    u32 result_here(u32 result);

    // for a menu: this player's word, every player's (a bit per slot), whether the battle is over by the host's word
    bool my_word() const { return my_word_; }
    u32 words() const { return words_bits_; }
    bool over() const { return over_; }
    // The ceasefire button of the ESC menu: 0 no ceasefire to be had now (nobody else in the battle, a side leaving it, the
    // battle over), 1 nobody has asked, 2 this player has, 3 others have and he has not, 4 both sides want it (his word
    // can still be taken back until the countdown is through)
    int truce_state(Session &s) const;
    // a line for the player: who proposes a ceasefire, whose word is missing, a side withdrawing, how long is left ("": none)
    std::string status(Session &s) const;
    std::function<void()> before_end;                           // joining game: just before its battle is ended by the host's word

    double numbers_every = 0.5, numbers_every_late = 0.1;      // (late: the countdown is under 8 s)
    float agreed_seconds = 5;                                   // from every side's word to the end of the battle
    double report_every = 10;

private:
    bool active() const;
    std::vector<int> players(Session &s) const;     // everyone in the battle, a lost player whose place is kept too
    bool agreed() const;                            // both sides want the ceasefire
    void look_at_players(Session &s);
    void work(Session &s, bool may_end);
    int index_of(u32 side);                          // 0 this game's player's side, 1 the other, -1 neither
    int slot_index(int slot) const;                  // host: the side (as an index here) a player commands
    void settle(Session &s);                         // host: each side's word from the players'
    void send_truces(Session &s, int to);
    void apply(Session &s, int from, const EndEventMsg &e);
    void shorten_if_agreed();

    Session *session_ = nullptr;
    IEndgame *access_ = nullptr;
    std::deque<std::pair<int, EndEventMsg>> queue_;
    bool my_word_ = false;
    std::map<int, bool> word_of_;                    // host: every player's word
    u32 words_bits_ = 0;
    std::map<u32, bool> settled_;                    // host: each side's word as last sent
    bool settle_due_ = false;
    std::vector<int> players_;                       // host: as last looked at
    bool over_ = false, host_over_ = false;
    EndOver last_over_, host_said_;
    std::map<u32, SideNumbers> numbers_;             // host: every side's numbers as its game counts them
    double next_numbers_ = 0, next_report_ = 0;
    Stats stats_, reported_;
};

}  // namespace fl
