// Orders between games.
//   Client: an engine hook hands over each order its player's interface gave (submit). It already ran in this game, so
//           the interface answers at once; its units are followed from the host anyway. The order goes to the host on
//           the events channel (reliable, in order: a waypoint list keeps its order).
//   Host:   checks the order before the engine sees it - well-formed, not flooding, only units that player commands
//           (by side, from the battle description) - then carries it out through the engine's own routine, inside an
//           Authority::Injecting scope so the hooks let it through, and answers with an OrderResult.
// MiusPlayer refused orders silently and only in the log; the result lets the joining player's UI say "refused".
#pragma once
#include "../system.h"
#include "../messages.h"
#include "../orders.h"
#include <functional>
#include <map>

namespace fl {

class OrderSystem : public ISystem {
public:
    struct Stats { u64 sent = 0, results = 0, refused_here = 0, carried_out = 0, refused = 0, units_not_theirs = 0; };

    const char *name() const override { return "orders"; }
    void on_player_left(Session &, int slot) override { buckets_.erase(slot); }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;

    void set_executor(IOrderExecutor *e) { executor_ = e; }
    // The local player gave an order. True when it was sent to the host (only a connected client sends).
    bool submit(Session &s, Order order);
    // the host's answer to one of this player's orders
    std::function<void(const OrderResultMsg &)> on_result;
    const Stats &stats() const { return stats_; }

    // host: per player, at most `burst` orders at once and `rate` a second after that
    double rate = 20, burst = 60;

    // checks that need no game: the order's kind, its values, its size (also used by tests)
    // The fourth number of a place or a direction, and the fifth word of an issued order, mean nothing: the interface
    // leaves what was on its stack there. Not a sane number: nought.
    static void tidy(Order &o);
    static OrderRefusal check_form(const Order &o);

private:
    void handle(Session &s, int from, Order &o);
    struct Bucket { double tokens = 0, last = -1; };
    std::map<int, Bucket> buckets_;
    IOrderExecutor *executor_ = nullptr;
    u32 next_serial_ = 0;
    Stats stats_;
};

}  // namespace fl
