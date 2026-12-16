#include "net_detail.h"
#include "session.h"
#include "systems/clock_system.h"
#include "systems/drift_system.h"
#include "systems/transform_system.h"
#include <cstdio>

namespace fl {

static std::string line_text(const std::string &who, const ConnectionStats &c)
{
    char t[256];
    // the line is full when this game sends about all the rate control allows: what does not fit waits or goes later
    bool full = c.rate > 0 && c.send_bps >= c.rate * 0.9;
    sprintf_s(t, "%s: %.0f ms (lowest %.0f), jitter %.0f ms, loss %.1f%%, up %.1f KB/s, down %.1f KB/s%s", who.c_str(),
              c.rtt * 1000, c.rtt_min * 1000, c.jitter * 1000, c.loss * 100, c.send_bps / 1024, c.recv_bps / 1024,
              full ? " - upload full" : "");
    return t;
}

std::vector<std::string> net_detail_lines(Session &s)
{
    std::vector<std::string> out;
    if (!s.connected()) return out;
    for (int slot : s.remote_slots())
        if (Connection *c = s.connection(slot)) out.push_back(line_text(s.is_host() ? s.player_name(slot) : "Host", c->stats()));
    if (s.is_client()) {
        char t[256];
        if (auto *tr = s.system<TransformSystem>()) {
            sprintf_s(t, "Units drawn %.0f ms behind the host, %.0f%% of moving ones by their last speed", tr->playout_delay() * 1000,
                      tr->extrapolated_share() * 100);
            out.push_back(t);
        }
        if (auto *clock = s.system<ClockSystem>()) {
            if (clock->catchup_scale() > 1.02f || clock->catchup_scale() < 0.98f) {
                sprintf_s(t, "Catching up with the host's clock: running at %.2fx", clock->catchup_scale());
                out.push_back(t);
            }
        }
    } else if (auto *tr = s.system<TransformSystem>()) {
        char t[160];
        sprintf_s(t, "Units sent: %llu, %llu again after a lost packet", (unsigned long long)tr->units_sent(),
                  (unsigned long long)tr->resent_lost());
        out.push_back(t);
    }
    // whether the battle is in step: what the last check of the standing units' places found
    if (auto *drift = s.system<DriftSystem>())
        for (int slot : s.remote_slots())
            if (const SyncMsg *m = drift->sync(slot))
                out.push_back((s.is_host() ? s.player_name(slot) + "'s game: " : std::string("This game: ")) + DriftSystem::sync_text(*m));
    return out;
}

}  // namespace fl
