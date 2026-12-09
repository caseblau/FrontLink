// One battle clock for every player.
//   Host: collects every player's wishes (Start pressed, pause, speed) and decides: pause only when everyone asks; faster
//         only as far as everyone asks, slower likewise; a phase ends only when everyone pressed Start. MiusPlayer had
//         these rules for two players; here they hold for any number.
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
    void on_player_left(Session &, int slot) override { wishes_.erase(slot); }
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

    // the consensus rule, exposed for tests
    static void decide(const std::vector<PlayerWishMsg> &wishes, float &speed, bool &paused);

private:
    std::map<int, PlayerWishMsg> wishes_;
    PlayerWishMsg local_;
    float speed_ = 1, catchup_ = 1;
    bool paused_ = false, have_clock_ = false;
    double clock_host_time_ = 0, clock_received_at_ = 0;
};

}  // namespace fl
