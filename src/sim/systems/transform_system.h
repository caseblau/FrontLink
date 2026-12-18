// Unit transforms: the deciding game sends, the others show them interpolated a little in the past. How they are shown is
// MiusPlayer's way (interp.h, play_clock.h): by the host's battle clock in the battle, a standing vehicle left to this
// game's suspension, a seated soldier to his vehicle, wheels and tracks turned by the speed the vehicle has.
//
// Improvements over MiusPlayer's fixed 15 Hz, 28-units-a-packet stream:
//   * Priority accumulation per receiver: every unit gains priority each tick by how wrong the receiver's extrapolation of
//     it has become (and by kind), and each tick the connection's byte budget is spent on the units with the most. With
//     1280 units on a thin line the units that matter (moving, turning, close to wrong) go first; nothing starves.
//   * Dead reckoning (from MiusPlayer, which measured it): a unit the receiver predicts to within 3 cm / ~0.5 degrees is not
//     sent, but a moving one at least every 200 ms and a standing one every 2 s. A soldier moves by his animation, not by
//     his body's speed: the ground speed he has is measured and sent in its place (MiusPlayer: foretells his next place
//     within 3 cm 90 % of the time, the body's speed 36 %).
//   * ~14-25 bytes a unit instead of 38 + id, and indexes into a manifest instead of 5-byte keys.
//   * Symmetric: whichever game owns a unit (host, or a client in versus deployment) sends it; the host relays.
//   * Co-op deployment: the host decides every unit, but placing units on the deployment screen is no order (the game
//     just puts them there). A unit a player moves on his own screen (more than place_distance from where the host had
//     it) is his placement: his game keeps it and sends it, and the host takes it from a player who commands that unit,
//     puts it there and passes it on. When deployment ends the host keeps it there a while (keep_deploy_seconds, during
//     the initial orders only, at most three times a unit).
#pragma once
#include "../system.h"
#include "../messages.h"
#include "../interp.h"
#include "../play_clock.h"
#include <map>
#include <set>
#include <unordered_map>

namespace fl {

class ClockSystem;

class TransformSystem : public ISystem {
public:
    const char *name() const override { return "transforms"; }
    void on_start(Session &s) override;
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &s, int slot) override { peers_.erase(slot); }
    void on_phase(Session &s, Phase p) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;

    size_t unit_count() const { return keys_.size(); }
    u32 epoch() const { return epoch_; }
    double playout_delay() const { return shown_.delay(); }
    double shown_time() const { return shown_.time(); }         // client, battle: the host's battle time units are shown at
    u64 left_resting() const { return left_resting_; }          // standing vehicles left to this game's suspension (steps)
    // of the units drawn from the network, the share drawn past their newest snapshot (moving ones only), since the start.
    // High is normal: a unit goes out only when the joining game's guess of it would be 3 cm off, so between sends it is
    // drawn by that same guess (its last velocity) - the error stays small; what this shows is how much rests on it.
    double extrapolated_share() const { return drawn_moving_ ? (double)extrapolated_ / drawn_moving_ : 0; }
    u64 units_sent() const { return units_sent_; }
    u64 carried() const { return carried_; }                    // vehicles put a long way off at once, wheels and all
    const std::vector<EntityKey> &keys() const { return keys_; }
    // Whether the player in this slot is sent this unit's place. Versus: an enemy his side has not spotted (nor for
    // SightSystem::keep_seen seconds) is held back - it costs nothing, and a changed game cannot show what its player
    // should not see. His game keeps it where it was last seen.
    bool shown_to(Session &s, int slot, EntityKey key) const;
    u64 held_back() const { return held_back_; }
    void on_delivery(Session &s, int slot, u32 token, bool delivered) override;
    // What a lost packet carried is sent again at once (a stopped unit's last place is not left to the 2 s refresh).
    bool resend_lost = true;
    u64 resent_lost() const { return resent_lost_; }

    // tuning (config section [transforms])
    float position_tolerance = 0.03f;     // metres
    float angle_tolerance = 0.009f;       // radians
    double moving_max_interval = 0.2;
    double resting_max_interval = 2.0;
    // Host, versus deployment over: as the initial orders start the game places the units of the side it does not lead as
    // the computer would - the joining player's included. For this long each of his units its own game moved is put
    // back where his game last had it (0: not kept). (MiusPlayer, unreleased after 2.8.7: "the joining player's deployment
    // is kept".)
    double keep_deploy_seconds = 8.0;
    bool hold_back_unseen = true;         // versus: see shown_to
    // A man with a seat at an open place (a gun's crew) goes by the place his deciding game has him at, as a man on foot
    // does (world.h, seat_places) - from deployment on: 0.5.8 did it in the battle alone, and the host's game still had the
    // joining player's crews in the map's far corner when the battle began (his deployment moved the guns and not the men;
    // they ran for the guns, report of 2026-12-18). Off: each game moves him itself.
    bool crews_by_place = true;
    float keep_deploy_distance = 2.0f;    // metres; or turned more than ~6 degrees
    float carry_distance = 1.0f;          // metres: a vehicle put further than this in one step takes its wheels along
    int keep_deploy_tries = 3;            // a unit moved again and again here is left where it is
    u64 deploy_put_back() const { return deploy_put_back_; }
    float place_distance = 1.0f;          // co-op deployment: metres a unit must be moved here to count as placed
    size_t placed_here() const { return placed_.size(); }       // client: units this player placed (co-op deployment)
    u64 placements_taken() const { return placements_taken_; }  // host: players' placements put in place

private:
    struct PeerState {
        bool manifest_sent = false;
        std::vector<float> priority;
        std::vector<Transform> last_sent;
        std::vector<double> last_sent_at;     // this PC's time; < 0 never
        std::vector<double> last_sent_sim;    // the battle time it was sent with
        struct Flight { double at; std::vector<u32> index; };
        std::unordered_map<u32, Flight> flight;   // sent and not yet known to have arrived, by delivery token
    };
    void build_manifest(Session &s);
    void send_manifest(Session &s, int slot);
    void take_units();                        // keys_ is new: everything kept by unit index starts again
    void start_peer(PeerState &p) const;
    static double run_on(double rate, double interval, double dev, double max_interval);

    void keep_deployment(Session &s, IWorld &w);

    ClockSystem *clock_ = nullptr;
    u32 epoch_ = 0;
    std::vector<EntityKey> keys_;
    std::unordered_map<EntityKey, u32> index_of_;
    std::vector<InterpBuffer> buffers_;
    std::vector<Transform> current_;
    std::vector<bool> have_current_;
    std::map<int, PeerState> peers_;
    std::vector<RestRule> rest_;
    struct Ground { Vec3 pos, speed; double at = -1; bool have = false; };
    std::vector<Ground> ground_;              // the deciding game: soldiers' measured ground speed
    ShownTime shown_;
    double last_tick_time_ = -1, last_step_sim_ = -1;
    u64 left_resting_ = 0, carried_ = 0;
    u64 units_sent_ = 0, deploy_put_back_ = 0;
    u64 drawn_moving_ = 0, extrapolated_ = 0;
    mutable u64 held_back_ = 0;
    u64 resent_lost_ = 0;
    Phase phase_ = Phase::Menu;
    std::unordered_map<u32, Transform> deployed_;     // host: index -> where the joining game last had its unit
    std::unordered_map<u32, int> kept_;               // ... and how often it was put back there
    // client, co-op deployment: where the host last had each unit (what was written here), and the units placed here
    std::unordered_map<u32, Transform> written_;
    std::set<EntityKey> placed_;
    u64 placements_taken_ = 0;
    double keep_until_ = -1;
};

}  // namespace fl
