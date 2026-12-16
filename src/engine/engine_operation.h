// The operational map in the menu program (adv_opgame), for OperationSystem:
//   * the map on screen: the controller (i_opgame +opmenu.controller) shows an operation - screen 0 (started straight
//     on it) or 2 (opened from the Operations screen), map view 0-3 - and holds it at +opmenu.operation;
//   * the turn's battles being fought: the controller's stage is 2;
//   * saving: the game's own save routine (code site op_save) on the operation; the newest .opsave of the profile;
//   * "next turn": the control's handler (op_next_turn) is detoured - while both players move it only marks the
//     player as done (OperationSystem decides); the routine behind it once confirmed (op_turn_worker) tells the host's
//     system that the operation moves on, and ends the turn for the restarted host program;
//   * loading: the save is written into the profile and the operation program started on it ("<profile>, <campaign>:
//     <operation>, 0, <turns>"); this program ends at once, without its own shutdown, so it cannot write its older
//     state over the new save (MiusPlayer did the same).
#pragma once
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/systems/operation_system.h"
#include <functional>

namespace fl {

class EngineOperation : public IOperationAccess {
public:
    EngineOperation(const GameDb &db, EngineWorld &world, HookManager &hooks, const std::string &root);
    ~EngineOperation();
    void bind(OperationSystem *sys);
    std::function<void()> before_exit;   // this program is about to end for its next one (the other players are told)
    void update();                       // the hooks go in once the operation program's controller exists
    static OpCarry carried();            // what the previous process left for this one (and forgets it)

    bool on_map() override;
    bool battles_pending() override;
    bool save(std::string &file, std::vector<u8> &bytes) override;
    bool reload(const std::string &file, const std::vector<u8> &bytes, const OpCarry &carry, bool other_side) override;
    bool end_turn() override;
    std::string note(const std::string &key) override;
    void set_note(const std::string &key, const std::string &text) override;

private:
    void *controller() const;
    void *operation() const;
    bool operation_exists(const std::string &campaign, const std::string &name) const;

    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    std::string root_, profile_;
    size_t ctl_ = 0, screen_ = 0, view_ = 0, stage_ = 0, op_ = 0;
    void *save_fn_ = nullptr, *worker_fn_ = nullptr;
    void *opgame_ = nullptr;
    bool tried_ = false;
    double next_try_ = 0;
    int tries_ = 0;
};

}  // namespace fl
