// One battle clock for every player.
//   Host: collects every player's wishes (pause, speed) and decides: pause only when everyone asks; faster only as far as
//         everyone asks, slower likewise. MiusPlayer had these rules for two players; here they hold for any number.
//         (When a phase ends: ready_system.h.)
//         A player lost from a battle (his slot kept for him) pauses it for everyone until he is back, for at most
//         wait_for_lost seconds - his units would otherwise fight on without him. (0: no waiting.)
//         A player whose PC is slower falls behind: the host's game slows down for him, and stops when he is nearly a
//         second behind, until he has caught up (MSG_PLAYER_TIME).
//   Client: follows the host's clock - estimates the host's battle time from the last clock message and the round trip,
//         runs slightly faster or slower to close the gap, and takes the host's phase. Far away (it joined a battle under
//         way) it takes the host's time over. While the host is lost it stands still, at most wait_for_lost seconds.
//   Who asks for what is shown to everyone (MSG_CLOCK_WISHES, status): one player's pause key alone stops nothing.
#pragma once
#include "../system.h"
#include "../messages.h"
#include <map>

namespace fl {

// What the battle's timer is to do this frame.
struct ClockDrive {
    float speed = 1;             // the agreed speed
    float scale = 1;             // times this: to catch up, or to wait for a slower game
    bool paused = false;
};

class ClockSystem : public ISystem {
public:
    const char *name() const override { return "clock"; }
    void on_player_left(Session &s, int slot) override;
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_phase(Session &, Phase p) override { if (p != Phase::InitialOrders && p != Phase::Battle) lost_.clear(); }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;
    void pre_step(Session &s, double sim_time) override;

    // the local player's own wishes (from the game's pause / speed controls)
    void set_local_wish(const PlayerWishMsg &w) { local_ = w; }
    // Each frame of a battle under way: true while the clock is everyone's, with what this game's timer does. False: the
    // game is alone and runs its own.
    bool drive(Session &s, double sim_time, ClockDrive &out);
    // a line for the player: who asks for a pause or another speed, whose game is waited for ("": nothing to say)
    std::string status(Session &s) const;
    // battle time the host is at now, as best this game knows
    double host_time(double now) const;
    float speed() const { return speed_; }
    bool paused() const { return paused_; }
    float catchup_scale() const { return catchup_; }
    // a line for the players while the battle waits for someone lost ("" when it does not)
    std::string waiting_text() const { return waiting_text_; }
    u32 waiting() const { return waiting_; }
    u32 waits() const { return waits_; }                 // host: times a lost player was waited for
    double waited() const { return waited_; }            // host: seconds the battle stood still for them
    double wait_for_lost = 60;

    // the consensus rule, exposed for tests
    static void decide(const std::vector<PlayerWishMsg> &wishes, float &speed, bool &paused);

private:
    std::map<int, PlayerWishMsg> wishes_;
    std::map<int, double> lost_;               // host: lost players waited for, since when
    u32 waiting_ = 0, wait_left_ = 0, waits_ = 0;
    double waited_ = 0, last_tick_ = -1;
    bool drive_host(Session &s, double sim_time, ClockDrive &out);
    bool drive_client(Session &s, double sim_time, ClockDrive &out);
    float catch_up(double error) const;
    void send_wishes(Session &s);
    struct PlayerTime { double at = 0, heard = 0; };
    std::map<int, PlayerTime> times_;          // host: the battle time each player's game is at
    ClockWishesMsg asked_;                     // who asks for what, as the host last said
    bool asked_dirty_ = true, fresh_ = false, adopted_ = false;
    double driven_at_ = -1, driven_time_ = 0, host_lost_at_ = -1, slow_since_ = -1;
    int slow_slot_ = -1;
    std::string waiting_text_;
    PlayerWishMsg local_;
    float speed_ = 1, catchup_ = 1;
    bool paused_ = false, have_clock_ = false;
    double clock_host_time_ = 0, clock_received_at_ = 0;
};

}  // namespace fl
