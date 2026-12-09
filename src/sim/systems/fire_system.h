// Fires on the ground between games (fires.h).
//   Host: every network tick, the fires on open ground its game started go to every player, in one message.
//   Joining game: starts no fire of its own on open ground while connected and in battle; starts the host's before the
//   next step, in the host's order. Without a host it burns its own fields again.
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../fires.h"

namespace fl {

class FireSystem : public ISystem {
public:
    struct Stats { u64 sent = 0, messages = 0, bytes = 0, received = 0, started = 0, failed = 0, not_host = 0, late = 0; };

    const char *name() const override { return "fires"; }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;

    void set_access(IFires *a);
    const Stats &stats() const { return stats_; }

    double report_every = 10;

private:
    IFires *access_ = nullptr;
    std::vector<FireStart> in_;
    bool following_ = false;
    double next_report_ = 0;
    Stats stats_, reported_;
};

}  // namespace fl
