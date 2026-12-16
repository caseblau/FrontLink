// Who rides which vehicle (seats.h).
//   The deciding game (Authority::owner_of: the host; a versus player for his own soldiers while deploying) reads its
//   soldiers' seats four times a second and sends each player those that differ from what that player was last sent.
//   The host sends every soldier's seat to every player but the one who decides him; a joining game sends its own.
//   The receiving game puts each soldier where his deciding game has him - at once when news comes, the ones riding or
//   not yet in place every step, everybody once a second (a loaded state or its own simulation can have moved him); at
//   most three tries a second apart for the same seat (MiusPlayer: tried every step, a game that joined a running
//   battle hung putting the same men into their seats again and again). A soldier seated as his deciding game has him
//   whom this game's own simulation is about to take out stays (MiusPlayer: riders were seen popping out and back in).
//   When versus deployment ends the host puts each of the joining player's soldiers where that player's game last had him,
//   and back there once more if its own game moves him in the first steps of the initial orders (it places the side it does
//   not lead again: gun crews left their guns; MiusPlayer, keep_his_placement).
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../seats.h"
#include <map>
#include <unordered_map>

namespace fl {

class SeatSystem : public ISystem {
public:
    struct Stats {
        u64 sent = 0, received = 0, not_owner = 0, seated = 0, taken_out = 0, failed = 0, held = 0, put_back = 0, gave_up = 0;
    };

    const char *name() const override { return "seats"; }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &s, int slot) override { sent_.erase(slot); }
    void on_phase(Session &s, Phase p) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;

    void set_access(ISeats *a) { access_ = a; }
    const Stats &stats() const { return stats_; }

    double scan_every = 0.25, check_all_every = 1, retry_after = 1;
    int max_tries = 3;
    bool hold_riders = true;
    double report_every = 10;
    double keep_deploy_seconds = 8;            // host, versus deployment over: how long a soldier is put back (0: only at once)
    double settle_seconds = 0;                 // seats are made only once the battle has been simulated this long, as states (the plugin: 12)

private:
    struct Want {
        Seat seat;
        int from = kNoSlot;
    };
    struct Attempt {
        Seat seat;
        double at = -1e9;
        int n = 0;
    };
    bool visit(Session &s, EntityKey key, const Want &w, bool forgive, double now);

    ISeats *access_ = nullptr;
    std::map<int, std::unordered_map<EntityKey, Seat>> sent_;      // per player: what he was last sent
    std::unordered_map<EntityKey, Seat> seen_;                     // host, the battle: to log who leaves or takes a seat
    std::unordered_map<EntityKey, Want> want_;
    std::unordered_map<EntityKey, Attempt> attempts_;
    std::vector<EntityKey> watch_;
    std::map<EntityKey, Seat> deployed_;       // host: where the joining players had their soldiers as deployment ended
    double keep_until_ = -1;
    Phase phase_ = Phase::Menu;
    bool look_now_ = true;
    double next_scan_ = 0, next_all_ = 0, next_report_ = 0, first_step_ = -1;
    Stats stats_, reported_;
};

}  // namespace fl
