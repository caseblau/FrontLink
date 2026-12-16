// The lobby as the place the host sets the battle up from (no trips through the game's main menu and back):
//   * CHOOSE THE BATTLE in the lobby opens the game's own screen for the lobby's game type (Skirmish, Missions,
//     Operations) - EngineMenu::open_setup;
//   * while the host is on one of those screens, every player's lobby says what the host is setting up (the Skirmish
//     screen's sides, battle size and hour, read from the game's menu) - the lobby's `place`;
//   * the lobby's game type follows the screen the host is on;
//   * the lobby comes back by itself when the host leaves the screen for the main menu, and when a battle is over and
//     the game is back at its main menu (every player's game).
// SetupHub is the part without the engine: what the menu shows in, what the lobby should do out. The tests drive it.
#pragma once
#include "lobby.h"
#include <string>

namespace fl {

// The menu program's controller, as far as setting a battle up goes (EngineMenu::state). -1 / 0: not known.
struct MenuState {
    int screen = -1;                 // 0 main menu, 2 operations, 3 missions, 0x11 skirmish
    int game_mode = -1;              // 0 the menus, 8 an operation's map, 9 / 0xb its statistics
    u32 own_side = 0, enemy_side = 0;   // the Skirmish screen's sides ('GER', 'USSR')
    int size = -1;                   // the Skirmish screen's battle size, 0..3
    int hour = -1;                   // the Skirmish screen's hour, 0..23
};

enum class SetupScreen { Unknown, MainMenu, Skirmish, Missions, Operations, OperationMap, Other };
SetupScreen setup_screen(const MenuState &m);
// the game type a screen sets up (false: none)
bool setup_mode(SetupScreen s, LobbyMode &out);
// What every player's lobby shows while the host is on that screen ("" : nothing to say). At most 80 characters.
std::string setup_line(const MenuState &m);
// The line once the battle is made and starting: its sides from the battle's description.
std::string battle_line(u32 user_side, u32 enemy_side);

// The host's skirmish options in the lobby: written into the profile's Skirmish setup (ccombat.cfgpack,
// i_opgame:opgame) just before CHOOSE THE BATTLE opens the Skirmish screen, which reads it as it opens (MiusPlayer:
// "the Skirmish screen reads its setup from the profile when it opens"). Only what is certain: the sides, the battle
// size, the hour; year, season, weather and the battle type are positions in the screen's lists, left to the screen.
struct SkirmishChoice {
    u32 own_side = 0;                // the host's side ('GER' / 'USSR'; the other is the enemy); 0: as on the screen
    int size = -1;                   // battle size 0..3 (shown 1..4); -1: as on the screen
    int hour = -1;                   // 0..23; -1: as on the screen
    bool any() const { return own_side || size >= 0 || hour >= 0; }
};
enum class SkirmishOption { Side = 0, Size = 1, Hour = 2 };
void next_option(SkirmishChoice &c, SkirmishOption o);           // a click: the next value, round to "as on the screen"
std::string option_label(const SkirmishChoice &c, SkirmishOption o);   // "Germans", "3 of 4: 14 squads", "06:00", "As on the screen"
// into the profile's setup; false (nothing changed) when it is not one. what: what was set, for the log
bool apply_choice(std::vector<u8> &ccombat, const SkirmishChoice &c, std::string *what = nullptr);
// [skirmish] side / size / hour as saved, and back
SkirmishChoice parse_choice(const std::string &side, const std::string &size, const std::string &hour);

class SetupHub {
public:
    struct Out {
        bool open_lobby = false;     // bring the lobby up now
        bool set_mode = false;       // the lobby's game type should become `mode`
        LobbyMode mode = LobbyMode::Skirmish;
        bool set_place = false;      // the lobby's `place` should become `place` (host)
        std::string place;
    };
    // Each frame in the menu program, with a session. host: this game hosts; lobby_mode: the lobby's game type now.
    Out update(const MenuState &m, bool host, bool lobby_open, LobbyMode lobby_mode);
    // This menu program was started after a battle: the lobby comes up once the game is at its main menu.
    void after_battle() { after_battle_ = true; }
    // The host's battle is made: its line stays until the screens change again.
    void battle_starting(const std::string &line) { starting_ = line; }
    SetupScreen screen() const { return last_; }
    // the host is on a screen that sets a battle up (the banner over it: "setting up for the lobby")
    bool setting_up() const;

private:
    SetupScreen last_ = SetupScreen::Unknown;
    bool after_battle_ = false;
    bool place_known_ = false;
    std::string place_, starting_;
};

}  // namespace fl