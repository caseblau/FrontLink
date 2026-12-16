// Operations: both players on the operational map, each moving his own side (MiusPlayer's shared map, port).
//
// The game's operational map takes moves only for what the save tags 'USER' and knows of no second player, so each
// player gets his own copy of the operation (sim/opsave.h):
//   1. The host is on the map, the lobby is in operation mode: his game saves the operation, the tags are turned round
//      and the copy goes to the other player (an epoch numbers each state of the operation), whose game starts the
//      operation program on it - as the same operation from the other side when the game has one.
//   2. Both move at once. "Next turn" only marks the player who pressed it as done (again takes it back); there is no
//      clock. When both are done the host asks for the other player's save, merges his moves into its own
//      (opsave::merge_turn), makes both sides player-led and restarts its operation program on the result.
//   3. The restarted host program ends the turn; once the turn is carried out the tags go back (restore_tags) and it
//      restarts once more on the clean save; the operation has moved on: a new epoch, a new copy for the other player.
//      "Carried out" is read from the save: its turn number has gone up or its phase changed (looked at 6 s after the
//      turn was ended, then every 2 s, for at most 90 s - MiusPlayer waited a fixed 6 s).
//   Battles of the turn are started by the host as always; the lobby sends them to the other player's game. A battle can
//   start before the tags are back: its description is put right on its own (BattleFile::opponent_not_user), and the
//   tags go back on the map after the battle (tags_pending).
//
// Each restart is a new process: what must carry over (the stage, the epoch) goes through OpCarry, which the engine
// side keeps in environment variables, and the sidecar and what the other player knows through notes (files).
#pragma once
#include "../opsave.h"
#include "../system.h"

namespace fl {


struct OpOfferMsg {
    u32 epoch = 0, turns = 0, file_id = 0;
    bool view_only = false;          // the turn's battles are being fought: a copy to look at
    std::string file;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(epoch));
        FL_SER(s.u32_(turns));
        FL_SER(s.u32_(file_id));
        FL_SER(s.boolean(view_only));
        FL_SER(s.string(file, 90));
        return true;
    }
};
struct OpStatusMsg {
    u32 epoch = 0;                   // the copy this game is on (host: the operation's state now); 0 none
    bool on_map = false, done = false;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(epoch));
        FL_SER(s.boolean(on_map));
        FL_SER(s.boolean(done));
        return true;
    }
};
struct OpEpochMsg {                  // MSG_OP_COLLECT, MSG_OP_MOVES
    u32 epoch = 0, file_id = 0;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(epoch));
        FL_SER(s.u32_(file_id));
        return true;
    }
};

// what the next process of this program has to do
struct OpCarry {
    enum Stage : u8 { None, Given, View, EndTurn, FixTags };
    Stage stage = None;
    u32 epoch = 0;
};

class IOperationAccess {
public:
    virtual ~IOperationAccess() {}
    virtual bool on_map() = 0;                       // an operation's map is on screen
    virtual bool battles_pending() = 0;              // host: the turn's battles are being fought
    virtual bool save(std::string &file, std::vector<u8> &bytes) = 0;     // the game writes the operation; read back
    // write the save into the profile (`other_side`: as the same operation from the other side, if the game has it)
    // and start the operation program on it; this program ends
    virtual bool reload(const std::string &file, const std::vector<u8> &bytes, const OpCarry &carry, bool other_side) = 0;
    virtual bool end_turn() = 0;                     // host: what "next turn" does once confirmed
    virtual std::string note(const std::string &key) = 0;
    virtual void set_note(const std::string &key, const std::string &text) = 0;   // empty: removed
};

class OperationSystem : public ISystem {
public:
    struct Stats { u64 offers = 0, again = 0, maps_loaded = 0, moves_sent = 0, merges = 0, merge_cells = 0, merge_orders = 0, turns = 0, refused = 0; };
    const char *name() const override { return "operation"; }
    void on_start(Session &s) override;
    void on_player_joined(Session &s, int slot, bool resumed) override;
    void on_player_left(Session &s, int slot) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;

    void set_access(IOperationAccess *a) { access_ = a; }
    // nothing of its own (no saves, no loads) while the host's game waits for players inside its start of a battle
    void set_paused(bool p) { paused_ = p; }
    void resume(const OpCarry &c);                   // this process was started by reload()
    bool takes_next_turn() const;                    // the map's control is this system's now (the game must not act)
    bool next_turn_pressed();                        // the control let go; false: taken here
    bool is_host() const { return host_; }
    void turn_ran();                                 // host: the game carries a turn out
    bool blocks_map() const;                         // the map must take no clicks now (moves travelling, a turn ending, a copy to look at)
    // host: the turn's command tags have not gone back yet. A battle starting now takes the program with it, so the
    // program after the battle has to do it (OpCarry::FixTags)
    bool tags_pending() const { return host_ && (stage_ == Stage::EndTurn || stage_ == Stage::FixTags); }
    std::string status() const;                      // for the overlay
    bool viewing() const { return !host_ && map_view_; }   // the host fights the turn's battles: this map is to look at
    u32 epoch() const { return host_ ? epoch_ : map_epoch_; }
    const Stats &stats() const { return stats_; }

private:
    enum class Stage { Idle, Collecting, EndTurn, FixTags };
    bool operation_mode(Session &s) const;
    int partner(Session &s) const;
    void give(Session &s, int slot, double now);
    void merge(Session &s, std::vector<u8> &theirs);
    void send_status(Session &s, int to);
    void load_offer();

    Session *session_ = nullptr;
    IOperationAccess *access_ = nullptr;
    Stats stats_;
    bool host_ = false;
    double now_ = 0, map_since_ = -1;
    bool my_done_ = false, status_dirty_ = true, last_on_ = false;
    double status_at_ = -10;
    // host
    Stage stage_ = Stage::Idle;
    u32 epoch_ = 1;
    double fix_at_ = 0, offered_at_ = -100, collect_at_ = 0, fix_until_ = 0;
    u32 turns_before_ = 0, turn_waits_ = 0;      // the turn ended: its number then (0: not known), saves looked at since
    int phase_before_ = -1;
    u32 offered_epoch_ = 0;
    int offered_to_ = -1;
    bool view_only_ = false;
    bool battles_at_give_ = false;               // the copy's: were the turn's battles pending
    double battles_moved_at_ = -1, ran_at_ = -1; // since when they are not as then; the host's turn began to be carried out
    bool without_partner_ = false;               // his moves never came: this turn ends without him
    std::vector<u8> base_;
    std::string file_;
    opsave::Sidecar sidecar_;
    int partner_slot_ = -1;
    OpStatusMsg partner_;
    bool partner_heard_ = false;                 // he has said which map his game is on
    double partner_at_ = 0;                      // since when he is here
    std::string note_;
    // the other player
    u32 map_epoch_ = 0;
    bool map_view_ = false, moves_sent_ = false, host_done_ = false, loading_ = false;
    bool have_offer_ = false, paused_ = false;
    u32 early_id_ = 0;
    std::vector<u8> early_file_;
    OpOfferMsg offer_;
};

}  // namespace fl
