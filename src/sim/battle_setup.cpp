#include "battle_setup.h"
#include "../game/battle_file.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>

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

static const int kHours[] = { 4, 6, 9, 12, 15, 18, 21, 0 };

void next_option(SkirmishChoice &c, SkirmishOption o)
{
    switch (o) {
    case SkirmishOption::Side: c.own_side = c.own_side == 0 ? kSideGermans : c.own_side == kSideGermans ? kSideSoviets : 0; break;
    case SkirmishOption::Size: c.size = c.size >= 3 ? -1 : c.size < 0 ? 0 : c.size + 1; break;
    case SkirmishOption::Hour: {
        int n = (int)(sizeof kHours / sizeof kHours[0]), at = -1;
        for (int i = 0; i < n; i++) if (kHours[i] == c.hour) at = i;
        c.hour = c.hour < 0 ? kHours[0] : at < 0 || at + 1 >= n ? -1 : kHours[at + 1];
        break;
    }
    }
}

std::string option_label(const SkirmishChoice &c, SkirmishOption o)
{
    switch (o) {
    case SkirmishOption::Side: if (c.own_side) return side_name(c.own_side); break;
    case SkirmishOption::Size:                 // (the squads the Skirmish screen lets a side pick: the game's own table)
        if (c.size >= 0 && c.size <= 3) return std::to_string(c.size + 1) + " of 4: " + std::to_string(6 + 4 * c.size) + " squads";
        break;
    case SkirmishOption::Hour:
        if (c.hour >= 0 && c.hour <= 23) {
            char t[16];
            sprintf_s(t, "%02d:00", c.hour);
            return t;
        }
        break;
    }
    return "As on the screen";
}

bool apply_choice(std::vector<u8> &f, const SkirmishChoice &c, std::string *what)
{
    static const char *const kNode = "i_opgame:opgame";
    u32 own, enemy, size, hour;
    // every field there and a number, or nothing is written
    if (!BattleFile::get_number(f, kNode, "user_side", own) || !BattleFile::get_number(f, kNode, "enemy_side", enemy) ||
        !BattleFile::get_number(f, kNode, "bat_size", size) || !BattleFile::get_number(f, kNode, "hour", hour))
        return false;
    std::string said;
    auto note = [&](const std::string &s) { said += (said.empty() ? "" : ", ") + s; };
    if (c.own_side == kSideGermans || c.own_side == kSideSoviets) {
        u32 other = c.own_side == kSideGermans ? kSideSoviets : kSideGermans;
        BattleFile::set_number(f, kNode, "user_side", c.own_side);
        BattleFile::set_number(f, kNode, "enemy_side", other);
        note(std::string(side_name(c.own_side)) + " against " + side_name(other));
    }
    if (c.size >= 0 && c.size <= 3) {
        BattleFile::set_number(f, kNode, "bat_size", (u32)c.size);
        note("size " + std::to_string(c.size + 1) + " of 4");
    }
    if (c.hour >= 0 && c.hour <= 23) {
        BattleFile::set_number(f, kNode, "hour", (u32)c.hour);
        note(option_label(c, SkirmishOption::Hour));
    }
    if (what) *what = said;
    return true;
}

SkirmishChoice parse_choice(const std::string &side, const std::string &size, const std::string &hour)
{
    SkirmishChoice c;
    c.own_side = parse_side(side);
    if (!size.empty() && isdigit((unsigned char)size[0])) {
        int n = atoi(size.c_str());
        if (n >= 1 && n <= 4) c.size = n - 1;
    }
    if (!hour.empty() && isdigit((unsigned char)hour[0])) {
        int h = atoi(hour.c_str());
        if (h >= 0 && h <= 23) c.hour = h;
    }
    return c;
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