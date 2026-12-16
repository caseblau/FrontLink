// The joining players' own squads in a skirmish (sim/force.h): the host tells every player which battle is being set up,
// a player sends what he picked for it, the host says whether it fits. The host's game uses it as the battle starts
// (engine/engine_force.h). Games without these messages ignore them: the computer picks, as before.
#pragma once
#include "../force.h"
#include "../system.h"
#include <map>

namespace fl {

struct ForceMsg {                    // client -> host, CH_EVENTS: on connecting (when he has one) and when he picks anew
    Force force;
    template <class S> bool serialize(S &s) { return force.serialize(s); }
};

struct ForceBattleMsg {              // host -> each client, CH_EVENTS: on joining and when it changes
    bool open = false;               // a versus skirmish is being set up: this player may pick his squads
    ForceBattle battle;
    u32 taken = 0;                   // how many of his picks the host has and will use
    std::string why;                 // taken 0: he sent picks, and they cannot be used - why; else what of them stays out
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.boolean(open));
        if (!battle.serialize(s)) return false;
        FL_SER(s.uint(taken, 0, kForceSlots));
        FL_SER(s.string(why, 80));
        return true;
    }
    bool operator==(const ForceBattleMsg &o) const { return open == o.open && battle == o.battle && taken == o.taken && why == o.why; }
};

class ForceSystem : public ISystem {
public:
    const char *name() const override { return "force"; }
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &s, int slot) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;

    // ---- host: the battle being set up (open: versus skirmish, and its sides and date are known)
    void set_battle(bool open, const ForceBattle &b);
    bool open() const { return open_; }
    const ForceBattle &battle() const { return battle_; }
    // the picks for that battle: the first player's (by slot) that fit; null: the computer picks. slot: whose
    const Force *chosen(int *slot = nullptr) const;
    const Force *of(int slot) const;

    // ---- client
    const ForceBattleMsg &host_says() const { return says_; }
    void offer(const Force &f);
    const Force &mine() const { return mine_; }

private:
    bool open_ = false;
    ForceBattle battle_;
    std::map<int, Force> forces_;
    std::map<int, ForceBattleMsg> told_;
    ForceBattleMsg says_;
    Force mine_;
    bool send_ = false;
};

}  // namespace fl
