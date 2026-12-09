// The game's own menus, as far as multiplayer needs them.
//
// In a battle (i_intereff, adv_interf):
//   * the ESC menu's Withdraw: the box "leave the battle?" (box 0) answered yes runs the engine's flee with
//     EngineEndgame's manual mark on, so the withdrawal counts as the player's own doing (the endgame's rules then say
//     whether his game may withdraw that side). This was the missing piece of the end-of-battle port.
//   * whether the ESC menu is open (the ceasefire button sits under it) and closing it when the battle is over, so the
//     statistics come up over the battle and not over the menu;
//   * whether the player hid the interface (Ctrl+Backspace): the overlay hides too.
// In the menu program (i_opgame): whether the main menu is on screen, for the overlay's MULTIPLAYER entry.
#pragma once
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"

namespace fl {

class EngineMenu {
public:
    EngineMenu(const GameDb &db, EngineWorld &world, HookManager &hooks, bool battle);
    ~EngineMenu();
    void update();                   // finds the objects; the Withdraw hook goes in once the interface exists
    int esc_menu_open() const;       // 1 / 0, -1: not known in this build
    bool close_esc_menu();
    int interface_hidden() const;    // 1 / 0, -1: not known
    bool on_main_menu() const;
    void *render_object() const;     // the engine's renderer (the overlay draws with its device)
    void *opgame_controller() const; // the menu program's controller (operations)
    bool withdraw_hooked() const { return withdraw_; }

private:
    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    bool battle_, withdraw_ = false, tried_ = false;
    void *ui_ = nullptr, *opgame_ = nullptr;
    mutable void *render_ = nullptr;
    size_t menu_open_ = 0, ui_mode_ = 0, box_ = 0, screen_ = 0, game_mode_ = 0, controller_ = 0;
    void *show_menu_ = nullptr;
    double next_try_ = 0;
    int tries_ = 0;
};

}  // namespace fl
