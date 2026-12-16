// Drift reports (drift.h): the host probes, a joining game compares, logs the units its game has elsewhere and tells the
// host how many. Both show it: in the player panel's detail, and in the status line when units stay out of place.
#pragma once
#include "../system.h"
#include "../messages.h"
#include "../drift.h"
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace fl {

class DriftSystem : public ISystem {
public:
    struct Report { EntityKey key; Vec3 host, here; float off; };      // here: the joining game's own place
    struct Stats { u64 probes = 0, groups_checked = 0, groups_differ = 0, units_off = 0, units_missing = 0; };

    const char *name() const override { return "drift"; }
    void on_player_left(Session &, int slot) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;

    const Stats &stats() const { return stats_; }
    const std::deque<Report> &reports() const { return reports_; }     // the latest 32
    // How a game stands: the host asks by the player's slot, a joining game for itself (kHostSlot). Null: not known yet.
    const SyncMsg *sync(int slot) const;
    static std::string sync_text(const SyncMsg &m);
    std::string trouble(Session &s) const;         // units out of place twice in a row ("": none)

    double sample_every = 1.0, probe_every = 10.0;
    double tell_after = 3.0;          // joining game: seconds from a probe to its word on it (the places asked for are here)
    int still_samples = 3;            // a unit counts once it has stood this many samples
    float tolerance = 1.0f;           // metres

private:
    struct Probe { u32 id = 0; std::map<u32, std::pair<u32, std::vector<float>>> groups; };   // group -> mask, places
    void sample(Session &s);
    void send_probes(Session &s);
    void compare(Session &s, const DriftDetailMsg &d);

    struct Word { SyncMsg m; int bad = 0; };           // bad: how many times in a row units were out of place
    void take_word(int slot, const SyncMsg &m);

    double next_sample_ = 0, next_probe_ = 0;
    std::map<int, Word> words_;
    SyncMsg round_;                                    // joining game: the probe being answered
    u32 round_id_ = 0;
    double tell_at_ = -1;
    u32 epoch_ = 0, next_id_ = 1;
    std::vector<Vec3> last_;
    std::vector<int> still_;
    std::map<int, std::deque<Probe>> probes_;          // host: the last few sent to each player
    Stats stats_;
    std::deque<Report> reports_;
};

}  // namespace fl
