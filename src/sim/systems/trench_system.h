// Trenches and craters between games (trench.h).
//   Digs: a game digs for a squad only while it builds its battle, offline, or when it owns the squad (the host's game;
//   in versus deployment the game of the side's player); an owner's dig goes out and the others carry it out from its
//   values. The host checks that a joining game's dig is for one of its own squads and passes it on to the others.
//   Stamps outside a dig and craters are the host's: they go to every player, all of them to a player who joins, and a
//   joining game drops its own craters while connected.
//   What arrives before this game's battle is built waits for it.
#pragma once
#include "../authority.h"
#include "../system.h"
#include "../messages.h"
#include "../trench.h"
#include <map>

namespace fl {

class TrenchSystem : public ISystem, public ITrenchPolicy {
public:
    struct Stats {
        u64 digs_sent = 0, digs_received = 0, digs_done = 0, digs_missing = 0, digs_refused = 0, digs_passed_on = 0;
        u64 stamps_sent = 0, stamped = 0, stamps_had = 0, craters_sent = 0, craters_made = 0, craters_had = 0;
        u64 not_host = 0, bytes = 0;
    };

    const char *name() const override { return "trench"; }
    void on_start(Session &s) override { session_ = &s; }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void pre_step(Session &s, double sim_time) override;
    void net_tick(Session &s, double now) override;

    // ITrenchPolicy (the engine's hooks, on the game's thread)
    Verdict dig(u32 squad) override;
    Verdict crater() override;

    void set_access(ITrenches *a);
    const Stats &stats() const { return stats_; }
    size_t craters_known() const { return craters_.size(); }

    double report_every = 10;

private:
    struct InDig { int from; DigRecord d; };
    bool building(Session &s) const;
    EntityKey squad_key(Session &s, u32 squad) const;
    template <class M, class T> void send_list(Session &s, int slot, u16 type, const std::vector<T> &list, size_t per, int except = kNoSlot);

    Session *session_ = nullptr;
    ITrenches *access_ = nullptr;
    std::vector<DigRecord> digs_;           // host: every dig at a place given (a squad placed), in order, for a player who
                                            // joins; joining game: those of its own player's (sent again on reconnecting)
    std::vector<Stamp> stamps_;             // host: every trench stamped outside a dig
    std::vector<Crater> craters_;           // host: every crater since its battle was built
    std::vector<InDig> in_digs_;
    std::vector<Stamp> in_stamps_;
    std::vector<Crater> in_craters_;
    double next_report_ = 0;
    Stats stats_, reported_;
};

}  // namespace fl
