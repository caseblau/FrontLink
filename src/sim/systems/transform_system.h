// Unit transforms: the deciding game sends, the others show them interpolated a little in the past.
//
// Improvements over MiusPlayer's fixed 15 Hz, 28-units-a-packet stream:
//   * Priority accumulation per receiver: every unit gains priority each tick by how wrong the receiver's extrapolation of
//     it has become (and by kind), and each tick the connection's byte budget is spent on the units with the most. With
//     1280 units on a thin line the units that matter (moving, turning, close to wrong) go first; nothing starves.
//   * Dead reckoning (from MiusPlayer, which measured it): a unit the receiver predicts to within 3 cm / ~0.5 degrees is not
//     sent, but a moving one at least every 200 ms and a standing one every 2 s.
//   * ~14-25 bytes a unit instead of 38 + id, and indexes into a manifest instead of 5-byte keys.
//   * Symmetric: whichever game owns a unit (host, or a client in versus deployment) sends it; the host relays.
#pragma once
#include "../system.h"
#include "../messages.h"
#include "../interp.h"
#include <map>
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
    double playout_delay() const { return playout_delay_; }
    u64 units_sent() const { return units_sent_; }

    // tuning (config section [transforms])
    float position_tolerance = 0.03f;     // metres
    float angle_tolerance = 0.009f;       // radians
    double moving_max_interval = 0.2;
    double resting_max_interval = 2.0;

private:
    struct PeerState {
        bool manifest_sent = false;
        std::vector<float> priority;
        std::vector<Transform> last_sent;
        std::vector<double> last_sent_at;     // battle time; < 0 never
    };
    void build_manifest(Session &s);
    void send_manifest(Session &s, int slot);
    bool sends_to(Session &s, int slot, EntityKey key) const;

    ClockSystem *clock_ = nullptr;
    u32 epoch_ = 0;
    std::vector<EntityKey> keys_;
    std::unordered_map<EntityKey, u32> index_of_;
    std::vector<InterpBuffer> buffers_;
    std::vector<Transform> current_;
    std::vector<bool> have_current_;
    std::map<int, PeerState> peers_;
    double last_tick_time_ = -1, playout_delay_ = 0.1;
    u64 units_sent_ = 0;
};

}  // namespace fl
