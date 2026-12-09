// Drift reports (drift.h): the host probes, a joining game compares and logs the units its game has elsewhere.
#pragma once
#include "../system.h"
#include "../messages.h"
#include "../drift.h"
#include <deque>
#include <map>
#include <vector>

namespace fl {

class DriftSystem : public ISystem {
public:
    struct Report { EntityKey key; Vec3 host, here; float off; };      // here: the joining game's own place
    struct Stats { u64 probes = 0, groups_checked = 0, groups_differ = 0, units_off = 0, units_missing = 0; };

    const char *name() const override { return "drift"; }
    void on_player_left(Session &, int slot) override { probes_.erase(slot); }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;

    const Stats &stats() const { return stats_; }
    const std::deque<Report> &reports() const { return reports_; }     // the latest 32

    double sample_every = 1.0, probe_every = 10.0;
    int still_samples = 3;            // a unit counts once it has stood this many samples
    float tolerance = 1.0f;           // metres

private:
    struct Probe { u32 id = 0; std::map<u32, std::pair<u32, std::vector<float>>> groups; };   // group -> mask, places
    void sample(Session &s);
    void send_probes(Session &s);
    void compare(Session &s, const DriftDetailMsg &d);

    double next_sample_ = 0, next_probe_ = 0;
    u32 epoch_ = 0, next_id_ = 1;
    std::vector<Vec3> last_;
    std::vector<int> still_;
    std::map<int, std::deque<Probe>> probes_;          // host: the last few sent to each player
    Stats stats_;
    std::deque<Report> reports_;
};

}  // namespace fl
