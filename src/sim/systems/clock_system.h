// One battle clock for every player.
//   Host: collects every player's wishes (Start pressed, pause, speed) and decides: pause only when everyone asks; faster
//         only as far as everyone asks, slower likewise; a phase ends only when everyone pressed Start. MiusPlayer had
//         these rules for two players; here they hold for any number.
//         A player lost from a battle (his slot kept for him) pauses it for everyone until he is back, for at most
//         wait_for_lost seconds - his units would otherwise fight on without him. (0: no waiting.)
//   Client: follows the host's clock - estimates the host's battle time from the last clock message and the round trip,
//         runs slightly faster or slower to close the gap, and takes the host's phase.
#pragma once
#include "../system.h"
#include "../messages.h"
#include <map>

namespace fl {

class ClockSystem : public ISystem {
public:
    const char *name() const override { return "clock"; }
    void on_player_left(Session &s, int slot) override;
    void on_player_joined(Session &, int slot, bool) override { lost_.erase(slot); }
    void on_phase(Session &, Phase p) override { if (p != Phase::InitialOrders && p != Phase::Battle) lost_.clear(); }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;
    void pre_step(Session &s, double sim_time) override;

    // the local player's own wishes (from the game's Start / pause / speed controls)
    void set_local_wish(const PlayerWishMsg &w) { local_ = w; }
    // host: has every player asked to leave this phase?
    bool everyone_ready(Phase phase) const;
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
    std::string waiting_text_;
    PlayerWishMsg local_;
    float speed_ = 1, catchup_ = 1;
    bool paused_ = false, have_clock_ = false;
    double clock_host_time_ = 0, clock_received_at_ = 0;
};

}  // namespace fl
