#include "ui.h"
#include "../core/utf8.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace fl {

namespace {
const int kBack = 0x08, kTab = 0x09, kEnter = 0x0d, kEsc = 0x1b, kDelete = 0x2e, kF8 = 0x77, kF9 = 0x78, kF11 = 0x7a;
const double kChatShow = 15;
const u32 kPlayerColours[5] = { 0xff4fc35a, 0xffa877f2, 0xffff9c40, 0xff45cfe2, 0xffffd84a };

// The game's settings tables (GAME SETTINGS, CONTROLS), measured on a 2000x1250 shot: k = 1 there.
const float kTableW = 1600, kRow = 49, kTitleH = 70, kTop = 175, kBottom = 1088, kBackIcon = 34;

// draws nothing, measures text as the real one: for a page's measuring pass
struct NoDraw : IDraw {
    IDraw &real;
    explicit NoDraw(IDraw &r) : real(r) {}
    void rect(float, float, float, float, u32) override {}
    void text(float, float, float, bool, u32, const std::string &) override {}
    float text_width(float px, bool bold, const std::string &s) override { return real.text_width(px, bold, s); }
    void typed(float, float, float, u32, const std::string &) override {}
    float typed_width(float px, const std::string &s) override { return real.typed_width(px, s); }
};
// columns (x from the panel's left): groups, label 1, box 1, label 2, box 2
const float kGroupR = 160, kLabel1 = 160, kBox1 = 644, kLabel2 = 886, kBox2 = 1365, kBoxW = 234, kRight = 1598;

const char *const kModeNames[3] = { "Skirmish", "Custom mission", "Operation" };
const char *const kModeHelp[3] = {
    "Set the battle up on the game's skirmish screen: every player's game starts it with yours",
    "Pick a custom mission on the game's own screens: every player's game starts it with yours",
    "A whole operation together, turn by turn on the operational map" };

// a player's colour in the panel and the lobby, for his name in the chat
u32 player_colour(const UiView &v, const std::string &name, u32 otherwise)
{
    for (size_t i = 0; i < v.players.size(); i++) if (v.players[i].name == name) return kPlayerColours[i % 5];
    return otherwise;
}

const char *sides_name(bool versus) { return versus ? "Versus" : "Together (co-op)"; }

bool allowed(Ui::Field f, char c)
{
    // chat and the problem line: any alphabet (UTF-8); addresses, ports, passwords: ASCII
    if ((unsigned char)c >= 0x80) return f == Ui::Chat || f == Ui::Report;
    if (c < 0x20 || c > 0x7e) return false;
    switch (f) {
    case Ui::Port: return c >= '0' && c <= '9';
    case Ui::Address: return isalnum((unsigned char)c) || c == '.' || c == ':' || c == '-';
    default: return true;
    }
}

size_t limit(Ui::Field f)
{
    switch (f) {
    case Ui::Port: return 5;
    case Ui::Address: return 64;
    case Ui::Password: return 32;
    case Ui::Report: return 280;
    default: return 112;
    }
}

// a value box as the game draws them: dark, a thin olive edge (brighter under the mouse, or typed into)
void box(IDraw &d, float x, float y, float w, float h, float k, bool hot, bool focused)
{
    float e = (std::max)(1.0f, 1.3f * k);
    d.rect(x, y, w, h, focused ? 0xffd9de8c : hot ? Ui::kBoxEdgeHot : Ui::kBoxEdge);
    d.rect(x + e, y + e, w - 2 * e, h - 2 * e, hot || focused ? Ui::kBoxHot : Ui::kBox);
}
}  // namespace

UiGame describe_game(const std::string &address, const HostInfo *info, int ping_ms, bool lan, u32 my_build)
{
    UiGame g;
    g.address = address;
    if (!info) {
        g.name = address;
        g.summary = "no answer: not hosting now, or an older FrontLink";
        return g;
    }
    g.name = (info->name.empty() ? address : info->name) + (lan ? "  (this network)" : "  " + address);
    const char *modes[3] = { "skirmish", "custom mission", "operation" };
    g.summary = std::string(modes[info->mode % 3]) + (info->versus ? ", versus" : ", together") + ", " +
                std::to_string(info->players) + "/" + std::to_string(info->max_players) + " players";
    if (ping_ms >= 0) g.summary += ", " + std::to_string(ping_ms) + " ms";
    if (info->in_battle) g.summary += ", in a battle";
    if (info->password) g.summary += ", password";
    if (info->protocol != kProtocolVersion) {
        g.joinable = false;
        g.button = "UPDATE";
        g.why_not = info->protocol > kProtocolVersion
                        ? "The host has a newer FrontLink" + (info->version.empty() ? std::string() : " (" + info->version + ")") +
                              ": run FrontLinkSetup.exe to update"
                        : "The host has an older FrontLink: the host needs to update";
    } else if (my_build && info->build && info->build != my_build) {
        g.joinable = false;
        g.button = "OTHER BUILD";
        g.why_not = "The host's game is a different build (a Steam beta branch?)";
    } else if (info->locked) {
        g.joinable = false;
        g.button = "CLOSED";
        g.why_not = "The host has closed this game to new players";
    } else if (info->max_players && info->players >= info->max_players) {
        g.joinable = false;
        g.button = "FULL";
        g.why_not = "The game is full";
    }
    return g;
}

void Ui::open(const UiView &v)
{
    screen_ = v.role == UiView::None ? Main : Lobby;
    lobby_at_ = now_;
    focus_ = screen_ == Main ? Port : NoField;
    message_.clear();
}

void Ui::close(double now)
{
    screen_ = None;
    if (focus_ != Chat) focus_ = NoField;
    block_until_ = now + 0.25;        // the click that closed the menu does not reach the game
}

void Ui::type_into(Field f, const std::string &chars)
{
    std::string &s = fields_[f];
    for (size_t i = 0; i < chars.size();) {
        size_t n = utf8_seq_len((unsigned char)chars[i]);
        bool ok = i + n <= chars.size() && ((unsigned char)chars[i] & 0xc0) != 0x80;
        for (size_t j = 0; ok && j < n; j++) ok = allowed(f, chars[i + j]) && (j == 0 || ((unsigned char)chars[i + j] & 0xc0) == 0x80);
        if (!ok) {                                         // not a whole character: this byte is dropped, the rest read on
            i++;
            continue;
        }
        if (s.size() + n <= limit(f)) {
            if (f == Address) s += (char)tolower((unsigned char)chars[i]);
            else s.append(chars, i, n);
        }
        i += n;
    }
}

bool Ui::blocks_input() const { return screen_ != None || focus_ == Chat || focus_ == Report || entry_hot_ || now_ < block_until_; }
bool Ui::blocks_clicks() const { return panel_hot_ || truce_hot_ || ask_hot_ || banner_hot_; }

void Ui::frame(const UiInput &in, double now, const UiView &v, IUiActions &act)
{
    now_ = now;
    mx_ = in.mx;
    my_ = in.my;
    focused_ = in.focused;
    down_ = in.focused && in.down;
    clicked_ = was_down_ && !down_;
    was_down_ = down_;

    // In a session the pages to host or join one give way to the lobby. A game joined through Steam opened the overlay a
    // frame before the view knew of the session: the player sat on HOST GAME, without a chat, and Enter hosted a game of
    // his own (the test of 2026-12-11).
    if ((screen_ == Main || screen_ == Join) && v.role != UiView::None) {
        screen_ = Lobby;
        lobby_at_ = now;
        focus_ = NoField;
        pending_ = NoAction;
        message_.clear();
    }

    if (pending_ != NoAction) {
        Action a = pending_;
        pending_ = NoAction;
        run(a, pending_arg_, v, act, now);
    }
    if (screen_ == Lobby && v.role == UiView::None && now - lobby_at_ > 0.5) {     // no session (refused, lost, left)
        screen_ = Main;
        focus_ = Port;
        message_ = v.error;
    }
    if (focus_ == Chat && !v.connected) focus_ = NoField;

    for (int k : in.keys) {
        if (focus_ == Report) {               // the problem line: Enter reports, Esc (or F8 again) cancels
            if (k == kEnter) {
                act.report(fields_[Report]);
                fields_[Report].clear();
                focus_ = report_back_;
                chat_closed_at_ = now;
            } else if (k == kEsc || k == kF8) {
                fields_[Report].clear();
                focus_ = report_back_;
                chat_closed_at_ = now;
            } else if (k == kBack && !fields_[Report].empty()) utf8_pop(fields_[Report]);
            continue;
        }
        if (k == kF8) {
            report_back_ = focus_ == Chat ? NoField : focus_;
            focus_ = Report;
            continue;
        }
        if (focus_ == Chat) {
            if (k == kEnter) {
                if (!fields_[Chat].empty()) act.say(fields_[Chat]);
                fields_[Chat].clear();
                if (screen_ != Lobby) {               // (in the lobby the line stays open for the next)
                    focus_ = NoField;
                    chat_closed_at_ = now;
                }
            } else if (k == kEsc) {
                fields_[Chat].clear();
                focus_ = NoField;
                chat_closed_at_ = now;
            } else if (k == kBack && !fields_[Chat].empty()) utf8_pop(fields_[Chat]);
            continue;
        }
        switch (k) {
        case kF9:
            if (screen_ != None) close(now);
            else if (!v.battle_program) open(v);
            break;
        case kF11:
            if (screen_ == None && v.role != UiView::None) {
                docked_ = !docked_;
                act.panel_docked(docked_);
            }
            break;
        case kEsc:
            if (screen_ != None) close(now);
            break;
        case kEnter:
            if (screen_ == Main) run(StartHost, 0, v, act, now);
            else if (screen_ == Join) run(Connect, 0, v, act, now);
            else if (screen_ == Lobby && v.connected) focus_ = Chat;
            else if (screen_ == None && v.connected && now - chat_closed_at_ > 0.3) focus_ = Chat;     // (a battle or the menus)
            break;
        case kTab:
            if (screen_ == Main) focus_ = focus_ == Port ? Password : Port;
            else if (screen_ == Join) focus_ = focus_ == Address ? Password : Address;
            break;
        case kBack:
            if (focus_ != NoField && !fields_[focus_].empty()) utf8_pop(fields_[focus_]);
            break;
        case kDelete:
            if (focus_ != NoField) fields_[focus_].clear();
            break;
        }
    }
    if (focus_ != NoField) {
        type_into(focus_, in.typed);
        if (!in.pasted.empty()) type_into(focus_, in.pasted);
    }
}

void Ui::run(Action a, u64 arg, const UiView &v, IUiActions &act, double now)
{
    switch (a) {
    case Open: open(v); break;
    case Close: close(now); break;
    case ChooseBattle:
        close(now);                   // (first: it opens the lobby again when the screen cannot be opened)
        act.choose_battle(v.mode);
        break;
    case NextSide: act.next_side(); break;
    case ChooseForce:
        close(now);
        act.choose_force();
        break;
    case NextOption: act.next_skirmish_option((int)arg); break;
    case GoHost:
        screen_ = Main;
        focus_ = Port;
        message_.clear();
        break;
    case GoJoin:
        screen_ = Join;
        focus_ = Address;
        if (fields_[Address].empty()) fields_[Address] = v.last_address;
        message_.clear();
        break;
    case HostMode:
        host_mode_ = (LobbyMode)(((int)host_mode_ + 1) % 3);
        host_versus_ = host_mode_ == LobbyMode::Operation;      // each type's usual sides; the player may change them
        break;
    case HostSides: host_versus_ = !host_versus_; break;
    case StartHost: {
        long port = fields_[Port].empty() ? 1943 : atol(fields_[Port].c_str());
        if (port < 1 || port > 65535) { message_ = "The port is a number from 1 to 65535."; break; }
        act.host(host_mode_, (u16)port, fields_[Password]);
        if (host_versus_ != (host_mode_ == LobbyMode::Operation)) act.set_versus(host_versus_);
        hosting_seen_ = false;
        screen_ = Lobby;
        lobby_at_ = now;
        focus_ = NoField;
        message_.clear();
        break;
    }
    case Connect:
        if (fields_[Address].empty()) { message_ = "Type the host's address (Ctrl+V pastes it)."; break; }
        act.join(fields_[Address], fields_[Password]);
        screen_ = Lobby;
        lobby_at_ = now;
        focus_ = NoField;
        message_.clear();
        break;
    case JoinSteam: {
        char target[40];
        sprintf_s(target, "steam:%llu", (unsigned long long)arg);
        act.join(target, fields_[Password]);
        screen_ = Lobby;
        lobby_at_ = now;
        focus_ = NoField;
        message_.clear();
        break;
    }
    case JoinGame:
        if (arg >= v.games.size() || !v.games[(size_t)arg].joinable) break;
        act.join(v.games[(size_t)arg].address, fields_[Password]);
        screen_ = Lobby;
        lobby_at_ = now;
        focus_ = NoField;
        message_.clear();
        break;
    case SelectPlayer: selected_ = selected_ == (int)arg ? -1 : (int)arg; break;
    case Kick:
    case Ban:
        if (selected_ > 0) {
            if (a == Kick) act.kick(selected_);
            else act.ban(selected_);
        }
        selected_ = -1;
        break;
    case Lock: act.set_locked(!v.locked); break;
    case CopyInvite:
        act.copy_text(v.invite);
        copied_at_ = now;
        break;
    case SteamInvite: act.steam_invite(); break;
    case OpenReport:
        report_back_ = focus_;
        focus_ = Report;
        break;
    case AskSend: act.report_answer(true, false); break;
    case AskAlways: act.report_answer(true, true); break;
    case AskNo: act.report_answer(false, false); break;
    case Send:
        if (!fields_[Chat].empty()) act.say(fields_[Chat]);
        fields_[Chat].clear();
        focus_ = Chat;
        break;
    case Leave:
        act.leave();
        screen_ = Main;
        focus_ = Port;
        selected_ = -1;
        break;
    case Ready: act.set_ready(!v.me_ready); break;
    case Versus: act.set_versus(!v.versus); break;
    case Mode: act.set_mode((LobbyMode)(((int)v.mode + 1) % 3)); break;
    case Truce: act.toggle_truce(); break;
    case Dock:
        docked_ = !docked_;
        act.panel_docked(docked_);
        break;
    case Focus: focus_ = pending_field_; break;
    default: break;
    }
}

// ---------------------------------------------------------------- widgets
bool Ui::button(IDraw &d, float x, float y, float w, float h, const std::string &label, Action a, u64 arg, float size)
{
    bool hot = over(x, y, w, h);
    box(d, x, y, w, h, s_, hot, false);
    float px = size * s_ * 0.8f, tw = d.text_width(px, false, label);
    d.text(x + (w - tw) / 2, y + h / 2 - px * 0.62f, px, false, kText, label);
    if (hot && clicked_) {
        pending_ = a;
        pending_arg_ = arg;
        clicked_ = false;
        return true;
    }
    return false;
}

Ui::Table Ui::table(IDraw &d, float W, float H, const std::string &title)
{
    Table t;
    t.k = H / 1250;
    if (kTableW * t.k > W - 24) t.k = (W - 24) / kTableW;
    t.w = kTableW * t.k;
    t.x = (W - t.w) / 2;
    float top = kTop * H / 1250;
    t.bottom = page_bottom_ > top ? (std::min)(page_bottom_, kBottom * H / 1250) : kBottom * H / 1250;
    d.rect(0, 0, W, H, kBackdrop);
    d.rect(t.x - 1, top - 1, t.w + 2, t.bottom - top + 2, kPanelEdge);
    d.rect(t.x, top, t.w, t.bottom - top, kPanel);
    float px = 34 * t.k;
    d.text(t.x + (t.w - d.text_width(px, false, title)) / 2, top + kTitleH * t.k / 2 - px * 0.62f, px, false, kTitle, title);
    t.y = top + kTitleH * t.k;
    return t;
}

bool Ui::section(IDraw &d, Table &t, const std::string &label, bool open, Action a)
{
    float h = kRow * t.k, px = 17 * t.k;
    bool hot = !open && a != NoAction && over(t.x, t.y, t.w, h);
    d.rect(t.x, t.y, t.w, h, open ? kOpen : hot ? kHeaderHot : kClosed);
    d.rect(t.x, t.y + h - 1, t.w, 1, 0xff1c1c1c);
    d.text(t.x + 180 * t.k, t.y + h / 2 - px * 0.62f, px, false, kText, label);
    if (!open && a != NoAction) d.text(t.x + t.w - 16 * t.k, t.y + h - 24 * t.k, 15 * t.k, true, kText, "+");
    t.y += h;
    if (hot && clicked_) {
        pending_ = a;
        clicked_ = false;
        return true;
    }
    return false;
}

void Ui::group(IDraw &d, const Table &t, const std::string &label)
{
    d.rect(t.x, t.y, t.w, 1, 0xff474747);
    float px = 17 * t.k;
    d.text(t.x + (kGroupR * t.k - d.text_width(px, false, label)) / 2, t.y + kRow * t.k / 2 - px * 0.62f, px, false, kGroup, label);
}

// col 1, 2: a label cell (wide: over its box too); 3: across the whole row; 4: from label 1 to box 2
void Ui::cell(IDraw &d, const Table &t, int col, const std::string &label, u32 colour, bool wide)
{
    float a = col == 2 ? kLabel2 : kLabel1;
    float b = col == 1 ? (wide ? kBox1 + kBoxW : kBox1 - 2) : col == 2 ? (wide ? kRight : kBox2 - 2) : col == 3 ? kRight : kBox2 - 2;
    float h = kRow * t.k, px = 17.5f * t.k;
    d.rect(t.x + a * t.k, t.y + 1 * t.k, (b - a) * t.k, h - 2 * t.k, kCell);
    if (label.empty()) return;
    std::string s = label;
    float room = (b - a - 12) * t.k;
    while (s.size() > 4 && d.text_width(px, false, s) > room) s = utf8_cut(s, s.size() - 4) + "...";
    d.text(t.x + (a + 5) * t.k, t.y + h / 2 - px * 0.62f, px, false, colour, s);
}

bool Ui::value(IDraw &d, const Table &t, int col, const std::string &label, Action a, u64 arg, u32 colour)
{
    float bx = t.x + (col == 1 ? kBox1 : kBox2) * t.k, by = t.y + 2 * t.k, bw = kBoxW * t.k, bh = (kRow - 4) * t.k;
    bool hot = over(bx, by, bw, bh);
    last_hot_ = hot;
    box(d, bx, by, bw, bh, t.k, hot && a != NoAction, false);
    float px = 17.5f * t.k;
    d.text(bx + (bw - d.text_width(px, false, label)) / 2, by + bh / 2 - px * 0.62f, px, false, colour, label);
    if (hot && a != NoAction && clicked_) {
        pending_ = a;
        pending_arg_ = arg;
        clicked_ = false;
        return true;
    }
    return false;
}

void Ui::field_value(IDraw &d, const Table &t, int col, Field f, const char *ghost, double now)
{
    float bx = t.x + (col == 1 ? kBox1 : kBox2) * t.k, by = t.y + 2 * t.k, bw = kBoxW * t.k, bh = (kRow - 4) * t.k;
    bool focused = focus_ == f, hot = over(bx, by, bw, bh);
    last_hot_ = hot;
    box(d, bx, by, bw, bh, t.k, hot, focused);
    const std::string &s = fields_[f];
    float px = 17.5f * t.k;
    std::string shown = f == Password ? std::string(s.size(), '*') : s;
    while (shown.size() > 1 && d.text_width(px, false, shown + "_") > bw - 14 * t.k) shown.erase(0, 1);   // the end shows
    if (s.empty()) {       // the hint, with the cursor after it when typing
        std::string g = std::string(ghost) + (focused && fmod(now, 1.0) < 0.5 ? "_" : "");
        d.text(bx + (bw - d.text_width(px, false, ghost)) / 2, by + bh / 2 - px * 0.62f, px, false, 0xff8a8a80, g);
    }
    else {
        std::string line = shown + (focused && fmod(now, 1.0) < 0.5 ? "_" : "");
        d.text(bx + (bw - d.text_width(px, false, shown)) / 2, by + bh / 2 - px * 0.62f, px, false, kText, line);
    }
    if (hot && clicked_) {
        pending_ = Focus;
        pending_field_ = f;
        clicked_ = false;
    }
}

bool Ui::back_button(IDraw &d, float W, float H, Action a)
{
    (void)W;
    float k = H / 1250, s = kBackIcon * k, x = 2 * k, y = H - s - 2 * k, l = (std::max)(1.0f, 2 * k);
    bool hot = over(x, y, s, s);
    d.rect(x, y, s, s, hot ? 0xffb4b4b4 : 0xff6e6e6e);
    d.rect(x + 1, y + 1, s - 2, s - 2, hot ? 0xff4a4a4a : 0xff353535);
    u32 ink = hot ? 0xffffffff : 0xffd2d2d2;
    float c = y + s / 2;
    d.rect(x + 13 * k, y + 8 * k, 14 * k, l, ink);                   // the door: top, side, bottom
    d.rect(x + 27 * k - l, y + 8 * k, l, 18 * k, ink);
    d.rect(x + 13 * k, y + 26 * k - l, 14 * k, l, ink);
    d.rect(x + 9 * k, c - l / 2, 13 * k, l, ink);                    // the arrow out of it, to the left
    for (int i = 0; i < 5; i++) d.rect(x + (6 + i) * k, c - i * k - l / 2, k + 0.5f, (2 * i) * k + l, ink);
    if (hot) tip_ = "Back";
    if (hot && clicked_) {
        pending_ = a;
        clicked_ = false;
        return true;
    }
    return false;
}

void Ui::measure_page(IDraw &d, float W, float H, const UiView &v, double now)
{
    NoDraw none(d);
    bool clicked = clicked_, hot = last_hot_;
    std::string tip = tip_;
    clicked_ = false;
    measuring_ = true;
    if (screen_ == Lobby) draw_lobby(none, W, H, v, now);
    else draw_menu(none, W, H, v, now);
    measuring_ = false;
    clicked_ = clicked;
    last_hot_ = hot;
    tip_ = tip;
}

// as the game's: a dark box beside the mouse
void Ui::tip(IDraw &d, float W, float H, const std::string &s)
{
    float u = H / 1600, px = 19 * u, w = d.text_width(px, false, s) + 14 * u, h = 32 * u;
    float x = mx_ + 18 * u, y = my_ + 28 * u;      // under the pointer's tip, clear of the word it points at
    if (x + w > W) x = (std::max)(0.0f, W - w - 4 * u);
    if (y + h > H) y = my_ - h - 8 * u;
    d.rect(x, y, w, h, kTip);
    d.text(x + 7 * u, y + h / 2 - px * 0.62f, px, false, 0xfff2f2f2, s);
}

// ---------------------------------------------------------------- screens
void Ui::render(IDraw &d, float W, float H, const UiView &v, double now)
{
    s_ = H / 1080.0f;
    // a host who leaves his lobby and hosts again finds the sides as they were in it
    if (v.role == UiView::Host && v.connected) {
        if (!hosting_seen_ || v.versus != lobby_versus_) host_versus_ = v.versus;
        hosting_seen_ = true;
        lobby_versus_ = v.versus;
    }
    panel_hot_ = entry_hot_ = truce_hot_ = banner_hot_ = false;
    tip_.clear();
    if (!v.battle_program && v.on_main_menu && screen_ == None) draw_entry(d, W, H);
    if (!v.battle_program && !v.setup_banner.empty() && screen_ == None) draw_setup_banner(d, W, H, v);
    if (screen_ != None) {
        measure_page(d, W, H, v, now);
        if (screen_ == Lobby) draw_lobby(d, W, H, v, now);
        else draw_menu(d, W, H, v, now);
    }
    if (v.role != UiView::None && (!v.interface_hidden || screen_ != None)) draw_panel(d, W, H, v, now);
    if (v.battle_program) {
        draw_chat(d, W, H, v, now);
        if (!v.interface_hidden || v.esc_menu_open) draw_truce(d, W, H, v);
    } else if (screen_ == None && v.connected) {
        draw_chat(d, W, H, v, now);           // the menus: the lobby has its own chat; closed, it is shown as in a battle
    }
    ask_hot_ = false;
    draw_report(d, W, H, v, now);
    if (!tip_.empty()) tip(d, W, H, tip_);
    clicked_ = false;
}

// The entry on the game's main menu, as the game's own: its typewriter letters, underlined under the mouse, a tooltip.
// Above PLAYER PROFILE, as far from it as the game's groups are from each other.
void Ui::draw_entry(IDraw &d, float W, float H)
{
    const std::string label = "MULTIPLAYER";
    // one group's gap (104 at 1600 lines, as between CAMPAIGN and SKIRMISH) above PLAYER PROFILE (its middle at 361)
    float u = H / 1600, px = 64 * u, w = d.typed_width(px, label), x = W / 2 - w / 2, cy = H * (257.0f / 1600);
    entry_hot_ = over(x - 10 * u, cy - px * 0.36f, w + 20 * u, px * 0.72f);
    d.typed(x, cy - px * 0.44f, px, kTypeInk, label);
    if (entry_hot_) {
        d.rect(x, cy + px * 0.27f, w, (std::max)(2.0f, 2.5f * u), kTypeInk);
        tip_ = "Play with others: host a game, or join one";
        if (clicked_) { pending_ = Open; clicked_ = false; }
    }
}

// Over the game's Skirmish / Missions / Operations screen while the host sets the lobby's battle up: what happens when
// the battle is started there, and the way back to the lobby (F9 does it too).
void Ui::draw_setup_banner(IDraw &d, float W, float H, const UiView &v)
{
    (void)H;
    float s = s_, px = 16 * s, pad = 10 * s, bh = 34 * s, gap = 14 * s;
    std::string text = v.setup_wait.empty() ? v.setup_banner + ": start the battle here and every player's game starts it" : v.setup_wait;
    float tw = d.text_width(px, false, text), bw = 96 * s, w = pad + tw + gap + bw + pad;
    float x = W / 2 - w / 2, y = 10 * s;
    d.rect(x, y, w, bh + 2 * pad - 8 * s, kTip);
    d.rect(x, y + bh + 2 * pad - 10 * s, w, 2 * s, kBoxEdge);
    d.text(x + pad, y + (bh + 2 * pad - 8 * s) / 2 - px * 0.62f, px, false, kText, text);
    banner_hot_ = over(x, y, w, bh + 2 * pad - 8 * s);
    button(d, x + pad + tw + gap, y + (bh + 2 * pad - 8 * s - bh) / 2, bw, bh, "LOBBY", Open, 0, 17);
    if (over(x + pad + tw + gap, y, bw, bh + 2 * pad)) tip_ = "Back to the lobby (F9)";
}

// MULTIPLAYER: two sections, as the game's CONTROLS page - HOST GAME (its settings, then start) and JOIN GAME
void Ui::draw_menu(IDraw &d, float W, float H, const UiView &v, double now)
{
    Table t = table(d, W, H, "MULTIPLAYER");
    float row = kRow * t.k;
    bool hosting = screen_ == Main;
    int m = (int)host_mode_ % 3;
    section(d, t, "HOST GAME", hosting, GoHost);
    if (hosting) {
        group(d, t, "game");
        cell(d, t, 1, "Game type");
        value(d, t, 1, kModeNames[m], HostMode);
        if (last_hot_) tip_ = "Click to change: skirmish, custom mission or operation";
        cell(d, t, 2, "Sides");
        value(d, t, 2, sides_name(host_versus_), HostSides);
        if (last_hot_) tip_ = "Together: every player on one side. Versus: players on both sides";
        t.y += row;
        cell(d, t, 4, kModeHelp[m], kGroup);
        t.y += row;
        group(d, t, "access");
        cell(d, t, 1, "Password (empty: anyone may join)");
        field_value(d, t, 1, Password, "none", now);
        cell(d, t, 2, "Port (UDP)");
        field_value(d, t, 2, Port, "1943", now);
        if (last_hot_) tip_ = "Players who join by address reach this port; Steam friends need no open port";
        t.y += row;
        group(d, t, "");
        cell(d, t, 4, "Players join by your address, or as your Steam friends; you set the battle up after this");
        value(d, t, 2, "START HOSTING", StartHost);
        t.y += row;
    }
    section(d, t, "JOIN GAME", !hosting, GoJoin);
    if (!hosting) {
        group(d, t, "address");
        cell(d, t, 1, "Host address[:port]");
        field_value(d, t, 1, Address, "1.2.3.4:1943", now);
        if (last_hot_) tip_ = "The address the host sent you: Ctrl+V pastes it";
        cell(d, t, 2, "Password, if the host set one");
        field_value(d, t, 2, Password, "none", now);
        t.y += row;
        cell(d, t, 4, "Ctrl+V pastes the address, Enter connects", kGroup);
        value(d, t, 2, "CONNECT", Connect);
        t.y += row;
        group(d, t, "steam");
        if (!v.steam) { cell(d, t, 3, "Steam is not running: join by address.", kGroup); t.y += row; }
        else if (v.steam_hosts.empty()) { cell(d, t, 3, "No Steam friend is hosting a game just now.", kGroup); t.y += row; }
        for (size_t i = 0; v.steam && i < v.steam_hosts.size() && i < 8; i++) {
            const SteamHost &h = v.steam_hosts[i];
            const char *an = h.what == "operation" ? "an" : "a";
            cell(d, t, 1, h.name, kText, true);
            cell(d, t, 2, std::string("hosts ") + an + " " + h.what);
            value(d, t, 2, "JOIN", JoinSteam, h.id);
            t.y += row;
        }
        group(d, t, "games");
        if (v.games.empty()) {
            cell(d, t, 3, "No game found on this network, and no host joined before. Join by address above.", kGroup);
            t.y += row;
        }
        for (size_t i = 0; i < v.games.size() && i < 8; i++) {
            const UiGame &g = v.games[i];
            cell(d, t, 1, g.name, kText, true);
            cell(d, t, 2, g.summary, g.joinable ? kText : kGroup);
            value(d, t, 2, g.button, g.joinable ? JoinGame : NoAction, i, g.joinable ? kText : kBad);
            if (last_hot_) tip_ = g.summary + (g.joinable ? ". Click to join (with the password above, if it needs one)" : ". " + g.why_not);
            t.y += row;
        }
    }
    if (!message_.empty()) { group(d, t, ""); cell(d, t, 3, message_, kBad); t.y += row; }
    if (measuring_) page_bottom_ = t.y;
    else back_button(d, W, H, Close);
}

void Ui::draw_lobby(IDraw &d, float W, float H, const UiView &v, double now)
{
    static const char *const kModes[3] = { "Skirmish", "Custom mission", "Operation" };
    Table t = table(d, W, H, std::string("MULTIPLAYER LOBBY - ") + kModes[(int)v.mode % 3]);
    float row = kRow * t.k;
    bool host = v.role == UiView::Host;
    section(d, t, "PLAYERS", true, NoAction);
    if (v.role == UiView::Client && !v.connected) {
        cell(d, t, 3, v.connecting ? "Connecting to the host..." : "Not connected.");
        t.y += row;
    }
    for (size_t i = 0; i < v.players.size() && i < 8; i++) {
        const UiPlayer &p = v.players[i];
        d.rect(t.x + (kGroupR / 2 - 7) * t.k, t.y + (kRow / 2 - 7) * t.k, 14 * t.k, 14 * t.k,
               p.connected ? kPlayerColours[i % 5] : 0xff8a8276);
        bool pick = host && p.slot > 0;
        bool hot = pick && over(t.x + kLabel1 * t.k, t.y, (kBox1 - kLabel1) * t.k, row);
        cell(d, t, 1, p.name, p.you ? 0xffffffff : kText);
        if (pick && (hot || selected_ == p.slot)) d.rect(t.x + kLabel1 * t.k, t.y + row - 3 * t.k, (kBox1 - 2 - kLabel1) * t.k, 2 * t.k, kBoxEdgeHot);
        if (hot) {
            tip_ = "Click: KICK or BAN " + p.name;
            if (clicked_) { pending_ = SelectPlayer; pending_arg_ = (u64)p.slot; clicked_ = false; }
        }
        const char *state = i == 0 ? (v.host_in_battle ? "in the battle" : "hosts") : p.ready ? "READY" : "not ready";
        value(d, t, 1, state, NoAction, 0, (i == 0 || p.ready) ? kGood : kBad);
        std::string tag = p.tag;
        if (p.connected) tag += (tag.empty() ? "" : ", ") + (p.version.empty() ? std::string("an older FrontLink") : "FrontLink " + p.version);
        cell(d, t, 2, tag);
        value(d, t, 2, p.ping_ms >= 0 ? std::to_string(p.ping_ms) + " ms" : "-", NoAction);
        t.y += row;
    }
    if (host && v.players.size() <= 1) { cell(d, t, 3, "Waiting for players: they join by your address or as your Steam friends.", kGroup); t.y += row; }
    for (const UiPlayer &p : v.players) {
        if (!host || p.slot != selected_ || selected_ <= 0) continue;
        group(d, t, "player");
        cell(d, t, 1, p.name + ": out of this game");
        value(d, t, 1, "KICK", Kick);
        cell(d, t, 2, "out, and kept out");
        value(d, t, 2, "BAN", Ban, 0, kBad);
        t.y += row;
    }

    section(d, t, "GAME", true, NoAction);
    cell(d, t, 1, "Game type");
    value(d, t, 1, kModeNames[(int)v.mode % 3], host ? Mode : NoAction);
    if (last_hot_ && host) tip_ = "Click to change: skirmish, custom mission or operation";
    cell(d, t, 2, "Sides");
    value(d, t, 2, sides_name(v.versus), host ? Versus : NoAction);
    if (last_hot_ && host) tip_ = "Together: every player on one side. Versus: players on both sides";
    t.y += row;
    if (!v.place.empty()) { group(d, t, "battle"); cell(d, t, 3, v.place); t.y += row; }
    if (host && !v.sk_side.empty()) {
        group(d, t, "skirmish");
        cell(d, t, 1, "Your side");
        value(d, t, 1, v.sk_side, NextOption, 0);
        if (last_hot_) tip_ = "Click to choose your side: as on the game's Skirmish screen, the Germans or the Soviets";
        cell(d, t, 2, "Battle size");
        value(d, t, 2, v.sk_size, NextOption, 1);
        if (last_hot_) tip_ = "Click to choose the battle size: as on the game's Skirmish screen, or for 6, 10, 14 or 18 squads";
        t.y += row;
        group(d, t, "");
        cell(d, t, 1, "Hour");
        value(d, t, 1, v.sk_hour, NextOption, 2);
        if (last_hot_) tip_ = "Click to choose the hour the battle starts: as on the game's Skirmish screen, or 04:00 to 00:00";
        cell(d, t, 2, "Set as CHOOSE THE BATTLE opens the Skirmish screen", kGroup, true);
        t.y += row;
    }
    if (!v.my_side.empty() || !v.side_note.empty()) {
        group(d, t, "your side");
        if (!v.my_side.empty()) {
            cell(d, t, 1, "You play");
            value(d, t, 1, v.my_side, NextSide);
            if (last_hot_) tip_ = "Click to choose: the side the host's battle gives you, the Germans or the Soviets";
            cell(d, t, 2, v.side_note, kGroup, true);
        } else {
            cell(d, t, 3, v.side_note, kGroup);
        }
        t.y += row;
    }
    if (!v.force_line.empty() || (host && !v.force_note.empty())) {
        group(d, t, host ? "their squads" : "your squads");
        if (host) {
            cell(d, t, 3, v.force_note, kGroup);
        } else {
            cell(d, t, 1, v.force_line);
            value(d, t, 1, v.can_pick ? "CHOOSE" : "-", v.can_pick ? ChooseForce : NoAction);
            if (last_hot_ && v.can_pick) tip_ = "Opens the game's Skirmish screen, set to the host's battle: pick your squads there and press Start";
            cell(d, t, 2, v.force_note, kGroup, true);
        }
        t.y += row;
    }
    if (host) {
        group(d, t, "access");
        cell(d, t, 1, "New players");
        value(d, t, 1, v.locked ? "Kept out" : "Welcome", Lock, 0, v.locked ? kBad : kText);
        if (last_hot_) tip_ = "Click to close the game to new players, or open it again (a player who drops still comes back)";
        cell(d, t, 2, v.can_invite ? "A Steam friend" : "");
        if (v.can_invite) value(d, t, 2, "INVITE", SteamInvite);
        t.y += row;
    }
    if (host && !v.where.empty()) {
        group(d, t, "address");
        cell(d, t, 4, v.where);
        if (!v.invite.empty()) {
            value(d, t, 2, now - copied_at_ < 2 ? "COPIED" : "COPY", CopyInvite);
            if (last_hot_) tip_ = "Copies " + v.invite + ": paste it to the players";
        }
        t.y += row;
    }
    if (!v.status.empty()) { group(d, t, "now"); cell(d, t, 3, v.status); t.y += row; }
    if (v.receiving >= 0) {
        char s[64];
        sprintf_s(s, "Receiving the battle... %d%%", v.receiving);
        group(d, t, "files");
        cell(d, t, 3, s, kGood);
        d.rect(t.x + kLabel1 * t.k, t.y + (kRow - 6) * t.k, (kRight - kLabel1) * t.k * v.receiving / 100.0f, 4 * t.k, kGood);
        t.y += row;
    }
    group(d, t, "");
    cell(d, t, 3, !host ? "The host sets the battle up; your game starts it when the host does."
                  : v.can_choose ? "CHOOSE THE BATTLE opens the game's screen for this game type: start the battle there and every player's game starts it."
                                 : "Close this, set the battle up on the game's own screens and press its start: every player's game starts it.",
         kGroup);
    t.y += row;

    if (v.connected) {
        section(d, t, "CHAT", true, NoAction);
        size_t first = v.chat.size() > 5 ? v.chat.size() - 5 : 0;
        for (size_t i = first; i < v.chat.size(); i++) {
            group(d, t, "");
            cell(d, t, 3, v.chat[i].name + ": " + v.chat[i].text);
            float cpx = 17.5f * t.k;                // the name again, over itself, in its player's colour
            d.text(t.x + (kLabel1 + 5) * t.k, t.y + kRow * t.k / 2 - cpx * 0.62f, cpx, false, player_colour(v, v.chat[i].name, kText), v.chat[i].name + ":");
            t.y += row;
        }
        group(d, t, "say");
        float bx = t.x + kLabel1 * t.k, by = t.y + 2 * t.k, bw = (kBox2 - 2 - kLabel1) * t.k, bh = (kRow - 4) * t.k, px = 17.5f * t.k;
        bool typing = focus_ == Chat, hot = over(bx, by, bw, bh);
        box(d, bx, by, bw, bh, t.k, hot, typing);
        const std::string &s = fields_[Chat];
        if (s.empty() && !typing) d.text(bx + 8 * t.k, by + bh / 2 - px * 0.62f, px, false, 0xff8a8a80, "Enter, then type to the other players");
        else d.text(bx + 8 * t.k, by + bh / 2 - px * 0.62f, px, false, kText, s + (typing && fmod(now, 1.0) < 0.5 ? "_" : ""));
        if (hot && clicked_) { pending_ = Focus; pending_field_ = Chat; clicked_ = false; }
        value(d, t, 2, "SEND", Send);
        t.y += row;
    }

    group(d, t, "problem");
    cell(d, t, 4, "Something went wrong? Say what, and every player's log of the last minutes goes into one report");
    value(d, t, 2, "REPORT", OpenReport);
    if (last_hot_) tip_ = "F8 does it too, in a battle as well";
    t.y += row;

    group(d, t, "session");
    cell(d, t, 1, host ? "End the game for every player" : "Leave the game");
    value(d, t, 1, "LEAVE", Leave);
    if (host && v.can_choose) {
        static const char *const kScreens[3] = { "The game's Skirmish screen", "The game's Missions screen", "The game's Operations screen" };
        cell(d, t, 2, kScreens[(int)v.mode % 3]);
        value(d, t, 2, "CHOOSE THE BATTLE", ChooseBattle);
        if (last_hot_) tip_ = "Opens it; the lobby comes back when you leave it, and every player sees what you set up";
    }
    else if (host) {
        cell(d, t, 2, "On to the game's own screens");
        value(d, t, 2, "SET UP THE BATTLE", Close);
    }
    else {
        cell(d, t, 2, v.me_ready ? "The host sees that you are ready" : "Tell the host you are ready");
        value(d, t, 2, v.me_ready ? "NOT READY" : "READY", Ready);
    }
    t.y += row;
    if (!v.error.empty()) { group(d, t, ""); cell(d, t, 3, v.error, kBad); t.y += row; }
    if (measuring_) page_bottom_ = t.y;
    else back_button(d, W, H, Close);      // the lobby closes; the game goes on (F9 opens it again)
}

void Ui::draw_panel(IDraw &d, float W, float H, const UiView &v, double)
{
    float s = s_ * 0.9f, m = 12 * s, lift = v.battle_program ? 0 : 48 * s;
    if (docked_) {
        float size = 28 * s, x = m, y = H - m - lift - size;
        d.rect(x, y, size, size, 0xe050504c);
        d.rect(x + 9 * s, y + 9 * s, 10 * s, 10 * s, v.connected ? 0xff4fc35a : 0xff8a8276);
        panel_[0] = x; panel_[1] = y; panel_[2] = size; panel_[3] = size;
        panel_hot_ = over(x, y, size, size);
        if (panel_hot_) {
            d.text(x + size + 8 * s, y + 6 * s, 14 * s, false, 0xfff2e6c8, "Players (F11)");
            if (clicked_) { pending_ = Dock; clicked_ = false; }
        }
        return;
    }
    float tw = 250 * s;
    // the host in a battle: a player clicked here can be taken out (a game that never gets there holds everyone up)
    const bool can_kick = v.battle_program && v.role == UiView::Host;
    for (auto &p : v.players)
        tw = (std::max)(tw, d.text_width(13.5f * s, p.you, p.name + "  [" + p.tag + "]") + (can_kick && p.slot > 0 && p.slot == selected_ ? 110.0f : 40.0f) * s);
    std::string numbers;
    {
        char t[64];
        if (v.latency_ms >= 0) sprintf_s(t, "Latency %d ms   FPS %d", v.latency_ms, v.fps);
        else sprintf_s(t, "FPS %d", v.fps);
        numbers = t;
        if (v.connected) numbers += "   Enter: chat";
    }
    std::string status = v.status;
    if (!v.problem.empty() && !problem_seen_) status = v.problem;
    if (!status.empty()) tw = (std::max)(tw, d.text_width(13.5f * s, false, status) + 24 * s);
    // hovered: the line in numbers below the players (the panel grows upward)
    bool detail = panel_hot_ && !v.net_detail.empty();
    if (detail)
        for (auto &l : v.net_detail) tw = (std::max)(tw, d.text_width(12 * s, false, l) + 24 * s);
    tw = (std::min)(tw, detail ? 720 * s : 440 * s);
    float row = 22 * s, h = 14 * s + row * (v.players.size() + (status.empty() ? 0 : 1) + 1 + (detail ? v.net_detail.size() : 0));
    float x = m, y = H - m - lift - h;
    panel_[0] = x; panel_[1] = y; panel_[2] = tw; panel_[3] = h;
    panel_hot_ = over(x, y, tw, h);
    d.rect(x, y, tw, h, panel_hot_ ? 0xe85c5c58 : 0xe050504c);
    float ry = y + 7 * s;
    for (size_t i = 0; i < v.players.size(); i++) {
        const UiPlayer &p = v.players[i];
        d.rect(x + 10 * s, ry + 6 * s, 9 * s, 9 * s, p.connected ? kPlayerColours[i % 5] : 0xff8a8276);
        std::string t = p.name + "  [" + p.tag + "]";
        d.text(x + 26 * s, ry, 13.5f * s, p.you, 0xfff2e6c8, t);
        if (can_kick && p.slot > 0) {
            if (p.slot == selected_) {
                if (over(x + tw - 66 * s, ry - 2 * s, 58 * s, 20 * s)) tip_ = "Take " + p.name + " out of this battle";
                button(d, x + tw - 66 * s, ry - 2 * s, 58 * s, 20 * s, "KICK", Kick, 0, 14);
            }
            if (over(x, ry - 2 * s, tw, row)) {
                if (p.slot != selected_) tip_ = "Click to take " + p.name + " out of the battle";
                if (clicked_) { pending_ = SelectPlayer; pending_arg_ = (u64)p.slot; clicked_ = false; }
            }
        }
        ry += row;
    }
    if (!status.empty()) { d.text(x + 10 * s, ry, 13.5f * s, false, 0xffffe9a0, status); ry += row; }
    if (detail)
        for (auto &l : v.net_detail) {
            d.text(x + 10 * s, ry + 1 * s, 12 * s, false, l.find("full") != std::string::npos ? 0xffffb070 : 0xffb8d4e8, l);
            ry += row;
        }
    d.text(x + 10 * s, ry, 13.5f * s, false, 0xffcfc6b4, numbers);
    if (panel_hot_ && clicked_) {
        if (!v.problem.empty() && !problem_seen_) problem_seen_ = true;
        else pending_ = Dock;
        clicked_ = false;
    }
}

void Ui::draw_chat(IDraw &d, float, float H, const UiView &v, double now)
{
    float x = 24 * s_, bottom = H * (v.battle_program ? 0.62f : 0.55f), row = 26 * s_;
    std::vector<const UiChatLine *> shown;
    for (auto it = v.chat.rbegin(); it != v.chat.rend() && shown.size() < 6; ++it)
        if (focus_ == Chat || now - it->at < kChatShow) shown.push_back(&*it);
    float y = bottom - row * (shown.size() + (focus_ == Chat ? 1 : 0));
    if (!v.interface_hidden || focus_ == Chat)
        for (auto it = shown.rbegin(); it != shown.rend(); ++it) {
            std::string t = (*it)->name + ": " + (*it)->text;
            d.rect(x - 6 * s_, y, d.text_width(16 * s_, false, t) + 12 * s_, row - 2 * s_, 0xa0181410);
            d.text(x, y + 3 * s_, 16 * s_, false, 0xfff2e6c8, t);
            d.text(x, y + 3 * s_, 16 * s_, false, player_colour(v, (*it)->name, 0xfff2e6c8), (*it)->name + ":");
            y += row;
        }
    if (focus_ == Chat) {
        std::string t = "Say: " + fields_[Chat] + (fmod(now, 0.8) < 0.4 ? "_" : "");
        d.rect(x - 6 * s_, y, (std::max)(420 * s_, d.text_width(16 * s_, false, t) + 12 * s_), row - 2 * s_, 0xe0181410);
        d.text(x, y + 3 * s_, 16 * s_, false, 0xffa8f0a0, t);
    }
}

void Ui::draw_report(IDraw &d, float W, float H, const UiView &v, double now)
{
    float x = 24 * s_, row = 28 * s_, px = 16 * s_;
    if (focus_ == Report) {
        // over the chat's place in a battle, above the player panel in the menus
        float y = H * (v.battle_program ? 0.62f : 0.5f);
        std::string head = "Report a problem: what went wrong? (Enter sends every player's log, Esc cancels)";
        std::string line = fields_[Report] + (fmod(now, 0.8) < 0.4 ? "_" : "");
        float w = (std::max)(640 * s_, (std::max)(d.text_width(px, false, head), d.text_width(px, false, line)) + 16 * s_);
        d.rect(x - 8 * s_, y - row, w, row * 2 + 4 * s_, 0xe8181410);
        d.text(x, y - row + 5 * s_, px, false, 0xffffd88a, head);
        d.text(x, y + 4 * s_, px, false, 0xfff2e6c8, line);
    }
    if (!v.report_ask.empty() || v.report_crash) {
        // the host's question, or the one about an earlier crash: near the top, in the middle, over whatever is on screen
        float w = 760 * s_, h = 104 * s_, bx = (W - w) / 2, by = H * 0.08f, bw = 150 * s_, bh = 34 * s_;
        ask_hot_ = over(bx, by, w, h);
        d.rect(bx, by, w, h, 0xf0242620);
        d.rect(bx, by, w, 2 * s_, kBoxEdgeHot);
        std::string q = v.report_crash ? "Your game crashed last time. Send its crash data to the host of this game?"
                                       : v.report_ask + " reports a problem and asks for your FrontLink log of the last minutes";
        d.text(bx + 16 * s_, by + 12 * s_, px, false, kText, q);
        d.text(bx + 16 * s_, by + 34 * s_, 14 * s_, false, kGroup,
               v.report_crash ? "A small dump of the game's memory at the crash and your cleaned FrontLink log. It helps fix the crash."
                              : "Cleaned first: no passwords, IP addresses or Steam ids. It helps the developer fix it.");
        float y2 = by + h - bh - 12 * s_;
        button(d, bx + 16 * s_, y2, bw, bh, "SEND", AskSend, 0, 18);
        button(d, bx + 28 * s_ + bw, y2, bw, bh, "ALWAYS", AskAlways, 0, 18);
        if (over(bx + 28 * s_ + bw, y2, bw, bh)) tip_ = "Send it, and from now on without asking";
        button(d, bx + 40 * s_ + 2 * bw, y2, bw, bh, "NO", AskNo, 0, 18);
    }
    if (!v.report_status.empty() && focus_ != Report) {
        float y = H * 0.04f, w = d.text_width(px, false, v.report_status) + 20 * s_;
        d.rect(x - 10 * s_, y, w, row, 0xe0181410);
        d.text(x, y + 5 * s_, px, false, 0xffffe9a0, v.report_status);
    }
}

void Ui::draw_truce(IDraw &d, float, float H, const UiView &v)
{
    if (!v.esc_menu_open || !v.truce) return;
    static const char *const kLabels[5] = { "", "CEASEFIRE", "CEASEFIRE PROPOSED", "ACCEPT CEASEFIRE", "CEASEFIRE AGREED" };
    static const char *const kTips[5] = { "", "The battle ends once every player agrees", "Click again to take it back",
                                          "Click to agree", "Click to take it back" };
    float x = 8 * s_, y = H * 0.668f, w = 250 * s_, h = 40 * s_;
    truce_[0] = x; truce_[1] = y; truce_[2] = w; truce_[3] = h;
    truce_hot_ = over(x, y, w, h);
    int t = v.truce < 0 || v.truce > 4 ? 1 : v.truce;
    button(d, x, y, w, h, kLabels[t], Truce, 0, 19);
    if (!truce_hot_) return;
    d.text(x, y + h + 6 * s_, 15 * s_, false, 0xfff2e6c8, v.truce_note.empty() ? kTips[t] : v.truce_note);
    if (!v.truce_note.empty()) d.text(x, y + h + 26 * s_, 15 * s_, false, 0xfff2e6c8, kTips[t]);
}

}  // namespace fl
