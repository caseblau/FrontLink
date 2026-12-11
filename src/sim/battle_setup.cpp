#include "battle_setup.h"
#include "../game/battle_file.h"
#include <cstdio>

namespace fl {

SetupScreen setup_screen(const MenuState &m)
{
    if (m.screen < 0 || m.game_mode < 0) return SetupScreen::Unknown;
    if (m.game_mode == 8 || m.game_mode == 9 || m.game_mode == 0xb) return SetupScreen::OperationMap;
    if (m.game_mode != 0) return SetupScreen::Other;
    switch (m.screen) {
    case 0: return SetupScreen::MainMenu;
    case 2: return SetupScreen::Operations;
    case 3: return SetupScreen::Missions;
    case 0x11: return SetupScreen::Skirmish;
    default: return SetupScreen::Other;
    }
}

bool setup_mode(SetupScreen s, LobbyMode &out)
{
    switch (s) {
    case SetupScreen::Skirmish: out = LobbyMode::Skirmish; return true;
    case SetupScreen::Missions: out = LobbyMode::Mission; return true;
    case SetupScreen::Operations:
    case SetupScreen::OperationMap: out = LobbyMode::Operation; return true;
    default: return false;
    }
}

static bool side_known(u32 code)
{
    if (code == kSideGermans || code == kSideSoviets) return true;
    if (!code) return false;
    for (int i = 0; i < 4; i++) {           // a four-letter code the game may have for another side: letters, then zeros
        char c = (char)(code >> (8 * i));
        if (!c) return i >= 2 && (code >> (8 * i)) == 0;
        if (c < 'A' || c > 'Z') return false;
    }
    return true;
}

std::string battle_line(u32 user_side, u32 enemy_side)
{
    if (!side_known(user_side) || !side_known(enemy_side)) return "Battle starting";
    return std::string("Battle starting: ") + side_name(user_side) + " against " + side_name(enemy_side);
}

std::string setup_line(const MenuState &m)
{
    switch (setup_screen(m)) {
    case SetupScreen::Skirmish: {
        std::string s = "Host is setting up a skirmish";
        std::string parts;
        if (side_known(m.own_side) && side_known(m.enemy_side))
            parts = std::string(side_name(m.own_side)) + " against " + side_name(m.enemy_side);
        if (m.size >= 0 && m.size <= 3) parts += (parts.empty() ? "" : ", ") + std::string("size ") + std::to_string(m.size + 1) + " of 4";
        if (m.hour >= 0 && m.hour <= 23) {
            char t[16];
            sprintf_s(t, "%02d:00", m.hour);
            parts += (parts.empty() ? "" : ", ") + std::string(t);
        }
        if (!parts.empty()) s += ": " + parts;
        return s.substr(0, 80);
    }
    case SetupScreen::Missions: return "Host is choosing a custom mission";
    case SetupScreen::Operations: return "Host is choosing an operation";
    case SetupScreen::OperationMap: return "Host is on the operation's map: its battles start from there";
    default: return "";
    }
}

bool SetupHub::setting_up() const
{
    return last_ == SetupScreen::Skirmish || last_ == SetupScreen::Missions || last_ == SetupScreen::Operations;
}

SetupHub::Out SetupHub::update(const MenuState &m, bool host, bool lobby_open, LobbyMode lobby_mode)
{
    Out o;
    SetupScreen now = setup_screen(m);
    if (now == SetupScreen::Unknown) return o;
    bool was_setting_up = setting_up();
    SetupScreen before = last_;
    last_ = now;
    // back at the main menu: from a setup screen (the host), or for the first time after a battle (everyone)
    if (now == SetupScreen::MainMenu && !lobby_open && ((host && was_setting_up) || after_battle_)) o.open_lobby = true;
    if (now == SetupScreen::MainMenu) after_battle_ = false;
    if (!host) return o;
    LobbyMode mode;
    if (setup_mode(now, mode) && mode != lobby_mode) {
        o.set_mode = true;
        o.mode = mode;
    }
    if (now != before) starting_.clear();
    std::string place = starting_.empty() ? setup_line(m) : starting_;
    if (!place_known_ || place != place_) {
        place_known_ = true;
        place_ = place;
        o.set_place = true;
        o.place = place;
    }
    return o;
}

}  // namespace fl