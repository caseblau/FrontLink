// The game's own menus, as far as multiplayer needs them.
//
// In a battle (i_intereff, adv_interf):
//   * the ESC menu's Withdraw: the box "leave the battle?" (box 0) answered yes runs the engine's flee with
//     EngineEndgame's manual mark on, so the withdrawal counts as the player's own doing (the endgame's rules then say
//     whether his game may withdraw that side). This was the missing piece of the end-of-battle port.
//   * whether the ESC menu is open (the ceasefire button sits under it) and closing it when the battle is over, so the
//     statistics come up over the battle and not over the menu;
//   * whether the player hid the interface (Ctrl+Backspace): the overlay hides too.
// In the menu program (i_opgame): whether the main menu is on screen, for the overlay's MULTIPLAYER entry; which screen
// is up and what the Skirmish screen is set to (sim/battle_setup.h); opening the Skirmish, Missions or Operations screen
// for the lobby's CHOOSE THE BATTLE - the game's own screen switch (adv_opgame, MiusPlayer's open_stock_screen).
#pragma once
#include "gamedb.h"
#include "../sim/battle_setup.h"
#include <string>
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
    MenuState state() const;         // the menu program's screen, and the Skirmish screen's setup while it is up
    bool can_open_setup() const;     // this build's screen switch and Skirmish entry are known
    // Opens the game's screen for that game type, from the main menu (on that screen already: nothing to do).
    bool open_setup(LobbyMode mode, std::string &why);
    bool withdraw_hooked() const { return withdraw_; }

private:
    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    bool battle_, withdraw_ = false, tried_ = false;
    void *ui_ = nullptr, *opgame_ = nullptr;
    mutable void *render_ = nullptr;
    size_t menu_open_ = 0, ui_mode_ = 0, box_ = 0, screen_ = 0, game_mode_ = 0, controller_ = 0;
    size_t setup_ = 0, spec_ = 0;    // the Skirmish screen's setup block (year, season, hour, ..., size) and its sides
    bool skirmish_event_ = false;    // the Skirmish entry takes a 16-byte event (2026 builds)
    void *show_menu_ = nullptr, *screen_switch_ = nullptr, *skirmish_ = nullptr;
    double next_try_ = 0;
    int tries_ = 0;
};

}  // namespace fl
