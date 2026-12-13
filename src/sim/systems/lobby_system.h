// The lobby (sim/lobby.h). Runs in the menu program and in the battle program: in the menu it starts battles in every
// game; in a battle program the host serves the running battle to players who join late.
#pragma once
#include "../lobby.h"
#include "../system.h"
#include "../authority.h"
#include <map>
#include <set>

namespace fl {

// What a joining game does with a battle it was sent: write the files, start the battle program, quit (engine side).
struct BattleStart {
    u32 epoch = 0;
    bool versus = false;
    std::vector<u8> desc;            // turned round already when versus
    ExtrasPack extras;
    std::string battle_of;
};
class ILauncher {
public:
    virtual ~ILauncher() {}
    virtual bool start_battle(const BattleStart &b, std::string &error) = 0;
};

class LobbySystem : public ISystem {
public:
    const char *name() const override { return "lobby"; }
    void on_start(Session &s) override;
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &s, int slot) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;

    void set_launcher(ILauncher *l) { launcher_ = l; }
    void set_in_battle_program(bool b) { battle_program_ = b; }

    // ---- host
    void set_mode(Session &s, LobbyMode m);
    void set_versus(Session &s, bool v);
    void set_place(Session &s, const std::string &place);
    // a battle starts: every player whose game is in the menu gets it (in the battle program: the running battle, for
    // players who join late - nobody is waited for)
    void start_battle(Session &s, std::vector<u8> desc, const ExtrasPack &extras, const std::string &battle_of);
    std::vector<int> waiting_for() const;          // players sent the battle who have not said they start it
    int refused() const { return refused_; }
    bool in_menu(int slot) const { return in_menu_.count(slot) > 0; }         // connected, and its game is in the menus
    bool cannot_start(int slot) const { return cannot_.count(slot) > 0; }     // its game could not start this battle

    // the side the first player who asked for one wants in a skirmish (slot kNoSlot), or this player's (0: none); and
    // who asked (kNoSlot: nobody). See turn_for_side (lobby.h).
    u32 side_wish(int slot = kNoSlot) const;
    int side_asker() const;

    // ---- client
    void set_ready(Session &s, bool ready);
    void set_side(Session &s, u32 side);           // the side this player asks for (0: as the host sets it up)
    u32 side() const { return my_side_; }
    bool launched() const { return launched_; }
    const std::string &error() const { return error_; }
    // percent of the battle's files here (-1: none coming)
    int receiving(Session &s) const;

    // ---- both
    // this game's FrontLink version, told to the host (a client) or to everyone (the host)
    void set_version(const std::string &v) { version_ = v.substr(0, 15); }
    // a player's FrontLink version ("" : not known - a FrontLink older than 0.4, or not said yet)
    std::string version_of(int slot) const;
    const LobbyMsg &state() const { return state_; }
    bool heard() const { return heard_; }           // player: the state is the host's (not the empty one before it came)
    bool ready(int slot) const { return slot >= 0 && slot < 64 && (state_.ready >> slot & 1); }

private:
    void send_battle(Session &s, int slot);
    void try_launch(Session &s);

    void send_versions(Session &s, int slot);      // kNoSlot: to everyone

    LobbyMsg state_;
    bool dirty_ = false, battle_program_ = false;
    std::string version_;
    std::map<int, std::string> versions_;
    bool versions_dirty_ = false, hello_dirty_ = false;
    ILauncher *launcher_ = nullptr;
    // host
    std::vector<u8> desc_;
    ExtrasPack extras_;
    std::string battle_of_;
    bool have_battle_ = false;
    std::set<int> in_menu_, waiting_, cannot_;
    std::map<int, bool> wish_seen_;
    int refused_ = 0;
    bool heard_ = false;
    std::map<int, u32> side_wish_;                 // slot -> the side the player asks for
    // client
    bool my_ready_ = false, wish_dirty_ = false;
    u32 my_side_ = 0;
    bool side_dirty_ = false;
    bool have_launch_ = false, launched_ = false, acked_ = false;
    LaunchMsg launch_;
    std::map<u32, std::vector<u8>> files_, early_;
    double launch_at_ = -1;
    BattleStart start_;
    std::string error_;
};

}  // namespace fl
