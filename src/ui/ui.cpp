#include "ui.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace fl {

namespace {
const int kBack = 0x08, kTab = 0x09, kEnter = 0x0d, kEsc = 0x1b, kDelete = 0x2e, kF9 = 0x78, kF11 = 0x7a;
const double kChatShow = 15;
const u32 kPlayerColours[5] = { 0xff4fc35a, 0xffa877f2, 0xffff9c40, 0xff45cfe2, 0xffffd84a };

bool allowed(Ui::Field f, char c)
{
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
    default: return 112;
    }
}
}  // namespace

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
    for (char c : chars)
        if (allowed(f, c) && s.size() < limit(f)) s += f == Address ? (char)tolower((unsigned char)c) : c;
}

bool Ui::blocks_input() const { return screen_ != None || focus_ == Chat || entry_hot_ || now_ < block_until_; }
bool Ui::blocks_clicks() const { return panel_hot_ || truce_hot_; }

void Ui::frame(const UiInput &in, double now, const UiView &v, IUiActions &act)
{
    now_ = now;
    mx_ = in.mx;
    my_ = in.my;
    focused_ = in.focused;
    down_ = in.focused && in.down;
    clicked_ = was_down_ && !down_;
    was_down_ = down_;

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
    if (focus_ == Chat && !(v.battle_program && v.connected)) focus_ = NoField;

    for (int k : in.keys) {
        if (focus_ == Chat) {
            if (k == kEnter) {
                if (!fields_[Chat].empty()) act.say(fields_[Chat]);
                fields_[Chat].clear();
                focus_ = NoField;
                chat_closed_at_ = now;
            } else if (k == kEsc) {
                fields_[Chat].clear();
                focus_ = NoField;
                chat_closed_at_ = now;
            } else if (k == kBack && !fields_[Chat].empty()) fields_[Chat].pop_back();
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
            if (screen_ == Join) { screen_ = Main; focus_ = Port; }
            else if (screen_ != None) close(now);
            break;
        case kEnter:
            if (screen_ == Join) run(Connect, 0, v, act, now);
            else if (screen_ == None && v.battle_program && v.connected && now - chat_closed_at_ > 0.3) focus_ = Chat;
            break;
        case kTab:
            if (screen_ == Main) focus_ = focus_ == Port ? Password : Port;
            else if (screen_ == Join) focus_ = focus_ == Address ? Password : Address;
            break;
        case kBack:
            if (focus_ != NoField && !fields_[focus_].empty()) fields_[focus_].pop_back();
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
    case HostSkirmish:
    case HostMission:
    case HostOperation: {
        long port = fields_[Port].empty() ? 1943 : atol(fields_[Port].c_str());
        if (port < 1 || port > 65535) { message_ = "The port is a number from 1 to 65535."; break; }
        LobbyMode m = a == HostMission ? LobbyMode::Mission : a == HostOperation ? LobbyMode::Operation : LobbyMode::Skirmish;
        act.host(m, (u16)port, fields_[Password]);
        screen_ = Lobby;
        lobby_at_ = now;
        focus_ = NoField;
        message_.clear();
        break;
    }
    case GoJoin:
        screen_ = Join;
        focus_ = Address;
        if (fields_[Address].empty()) fields_[Address] = v.last_address;
        message_.clear();
        break;
    case Back:
        screen_ = Main;
        focus_ = Port;
        message_.clear();
        break;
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
    case Leave:
        act.leave();
        screen_ = Main;
        focus_ = Port;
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
    float t = (hot ? 3 : 2) * s_;
    d.rect(x, y, w, h, hot ? kPaperHot : kPaper);
    d.rect(x, y, w, t, kEdge);
    d.rect(x, y + h - t, w, t, kEdge);
    d.rect(x, y, t, h, kEdge);
    d.rect(x + w - t, y, t, h, kEdge);
    float px = size * s_, tw = d.text_width(px, true, label);
    d.text(x + (w - tw) / 2, y + h / 2 - px * 0.62f, px, true, kInk, label);
    if (hot && clicked_) {
        pending_ = a;
        pending_arg_ = arg;
        clicked_ = false;
        return true;
    }
    return false;
}

void Ui::field_box(IDraw &d, float x, float y, float w, float h, Field f, const char *ghost, double now)
{
    bool focused = focus_ == f;
    d.rect(x, y, w, h, 0xfffffbf0);
    float t = (focused ? 3 : 2) * s_;
    d.rect(x, y + h - t, w, t, kEdge);
    const std::string &s = fields_[f];
    float px = (s.size() > 34 ? 15 : s.size() > 24 ? 20 : 26) * s_;
    std::string shown = f == Password ? std::string(s.size(), '*') : s;
    if (s.empty() && !focused) d.text(x + 8 * s_, y + h / 2 - px * 0.62f, px, false, 0xffa39a8c, ghost);
    else d.text(x + 8 * s_, y + h / 2 - px * 0.62f, px, false, kInk, shown + (focused && fmod(now, 1.0) < 0.5 ? "_" : ""));
    if (over(x, y, w, h) && clicked_) {
        pending_ = Focus;
        pending_field_ = f;
        clicked_ = false;
    }
}

// ---------------------------------------------------------------- screens
void Ui::render(IDraw &d, float W, float H, const UiView &v, double now)
{
    s_ = H / 1080.0f;
    panel_hot_ = entry_hot_ = truce_hot_ = false;
    if (!v.battle_program && v.on_main_menu && screen_ == None) draw_entry(d, W, H);
    if (screen_ != None) {
        d.rect(0, 0, W, H, kDim);
        if (screen_ == Lobby) draw_lobby(d, W, H, v, now);
        else draw_menu(d, W, H, v, now);
    }
    if (v.role != UiView::None && (!v.interface_hidden || screen_ != None)) draw_panel(d, W, H, v, now);
    if (v.battle_program) {
        draw_chat(d, W, H, v, now);
        if (!v.interface_hidden || v.esc_menu_open) draw_truce(d, W, H, v);
    }
    clicked_ = false;
}

void Ui::draw_entry(IDraw &d, float W, float H)
{
    const std::string label = "MULTIPLAYER";
    float px = 30 * s_, w = d.text_width(px, true, label), x = W / 2 - w / 2, y = H * 0.129f - px / 2;
    entry_hot_ = over(x - 12 * s_, y - px * 0.3f, w + 24 * s_, px * 1.6f);
    d.text(x, y, px, true, 0xff26221e, label);
    if (entry_hot_) {
        d.rect(x, y + px * 1.15f, w, 2 * s_, 0xff26221e);
        if (clicked_) { pending_ = Open; clicked_ = false; }
    }
}

void Ui::draw_menu(IDraw &d, float W, float H, const UiView &v, double now)
{
    float pw = 760 * s_, ph = 740 * s_, px = (W - pw) / 2, py = (H - ph) / 2;
    d.rect(px, py, pw, ph, kPanel);
    auto centre = [&](float y, float size, bool bold, u32 c, const std::string &t) {
        d.text(px + (pw - d.text_width(size * s_, bold, t)) / 2, py + y * s_, size * s_, bold, c, t);
    };
    centre(36, 40, true, kInk, "MULTIPLAYER");
    float bx = px + (pw - 560 * s_) / 2, bw = 560 * s_, bh = 76 * s_;
    if (screen_ == Main) {
        centre(96, 22, false, kEdge, "One player hosts, the others join");
        button(d, bx, py + 150 * s_, bw, bh, "HOST A SKIRMISH", HostSkirmish);
        button(d, bx, py + 250 * s_, bw, bh, "HOST A CUSTOM MISSION", HostMission);
        button(d, bx, py + 350 * s_, bw, bh, "HOST AN OPERATION", HostOperation);
        button(d, bx, py + 450 * s_, bw, bh, "JOIN A GAME", GoJoin);
        d.text(bx, py + 548 * s_, 18 * s_, false, kEdge, "Host port (UDP)");
        field_box(d, bx, py + 572 * s_, 170 * s_, 50 * s_, Port, "1943", now);
        d.text(bx + 200 * s_, py + 548 * s_, 18 * s_, false, kEdge, "Password (none: anyone may join)");
        field_box(d, bx + 200 * s_, py + 572 * s_, bw - 200 * s_, 50 * s_, Password, "", now);
        button(d, bx, py + 640 * s_, bw, 60 * s_, "CLOSE (F9)", Close, 0, 22);
    } else {
        centre(96, 22, false, kEdge, "The host's address, or a Steam friend below");
        d.text(bx, py + 140 * s_, 18 * s_, false, kEdge, "Host address[:port]  (Ctrl+V pastes)");
        field_box(d, bx, py + 164 * s_, bw, 56 * s_, Address, "1.2.3.4:1943", now);
        d.text(bx, py + 230 * s_, 18 * s_, false, kEdge, "Password, if the host set one");
        field_box(d, bx, py + 254 * s_, bw, 50 * s_, Password, "", now);
        button(d, bx, py + 322 * s_, bw / 2 - 10 * s_, bh, "CONNECT", Connect);
        button(d, bx + bw / 2 + 10 * s_, py + 322 * s_, bw / 2 - 10 * s_, bh, "BACK", Back);
        float y = py + 430 * s_;
        if (v.steam) {
            d.text(bx, y, 20 * s_, true, kInk, "STEAM FRIENDS HOSTING A GAME");
            y += 36 * s_;
            if (v.steam_hosts.empty()) d.text(bx, y, 18 * s_, false, kEdge, "None just now.");
            for (size_t i = 0; i < v.steam_hosts.size() && i < 4; i++) {
                const SteamHost &h = v.steam_hosts[i];
                const char *an = h.what == "operation" ? "an" : "a";
                d.text(bx, y + 8 * s_, 20 * s_, true, kInk, h.name);
                d.text(bx, y + 32 * s_, 16 * s_, false, kEdge, std::string("hosts ") + an + " " + h.what);
                button(d, bx + bw - 140 * s_, y, 140 * s_, 52 * s_, "JOIN", JoinSteam, h.id, 20);
                y += 62 * s_;
            }
        } else d.text(bx, y, 18 * s_, false, kEdge, "Steam is not running: join by address.");
    }
    if (!message_.empty()) centre(ph / s_ - 36, 20, false, kBad, message_);
}

void Ui::draw_lobby(IDraw &d, float W, float H, const UiView &v, double now)
{
    float pw = 980 * s_, ph = 740 * s_, px = (W - pw) / 2, py = (H - ph) / 2;
    d.rect(px, py, pw, ph, kPanel);
    static const char *const kModes[3] = { "Skirmish", "Custom mission", "Operation" };
    std::string title = std::string("MULTIPLAYER LOBBY - ") + kModes[(int)v.mode % 3];
    d.text(px + (pw - d.text_width(36 * s_, true, title)) / 2, py + 30 * s_, 36 * s_, true, kInk, title);
    float x = px + 60 * s_, y = py + 100 * s_, w = pw - 120 * s_;
    if (!v.place.empty()) { d.text(x, y, 20 * s_, false, kEdge, v.place); y += 34 * s_; }
    if (v.role == UiView::Client && !v.connected) {
        d.text(x, y, 24 * s_, true, kInk, v.connecting ? "Connecting to the host..." : "Not connected.");
        y += 44 * s_;
    }
    for (size_t i = 0; i < v.players.size() && i < 8; i++) {
        const UiPlayer &p = v.players[i];
        d.rect(x, y, w, 48 * s_, i % 2 ? 0x30ffffff : 0x18000000);
        d.rect(x + 10 * s_, y + 17 * s_, 14 * s_, 14 * s_, p.connected ? kPlayerColours[i % 5] : 0xff8a8276);
        d.text(x + 36 * s_, y + 10 * s_, 24 * s_, p.you, kInk, p.name);
        d.text(x + 330 * s_, y + 13 * s_, 19 * s_, false, kEdge, p.tag);
        const char *state = i == 0 ? (v.host_in_battle ? "in the battle" : "hosts") : p.ready ? "READY" : "not ready";
        d.text(x + w - d.text_width(20 * s_, true, state) - 10 * s_, y + 13 * s_, 20 * s_, true,
               (i == 0 || p.ready) ? kGood : kBad, state);
        y += 52 * s_;
    }
    if (v.role == UiView::Host && v.players.size() <= 1)
        { d.text(x, y + 6 * s_, 20 * s_, false, kInk, "Waiting for players."); y += 40 * s_; }
    y += 10 * s_;
    if (v.role == UiView::Host && !v.where.empty()) { d.text(x, y, 18 * s_, false, kEdge, v.where); y += 30 * s_; }
    if (!v.status.empty()) { d.text(x, y, 20 * s_, false, kInk, v.status); y += 32 * s_; }
    if (v.receiving >= 0) {
        char t[64];
        sprintf_s(t, "Receiving the battle... %d%%", v.receiving);
        d.text(x, y, 22 * s_, true, kGood, t);
        d.rect(x, y + 32 * s_, w * v.receiving / 100.0f, 6 * s_, kGood);
        y += 48 * s_;
    }
    const char *help = v.role == UiView::Host
        ? "Close this, set the battle up on the game's own screens and press its start: every player's game starts it."
        : "The host sets the battle up; your game starts it when the host does.";
    d.text(x, y, 16 * s_, false, kEdge, help);

    float by = py + ph - 100 * s_, bh = 64 * s_;
    if (v.role == UiView::Host) {
        static const char *const kModeLabels[3] = { "MODE: SKIRMISH", "MODE: MISSION", "MODE: OPERATION" };
        float bw = (w - 30 * s_) / 4;
        button(d, x, by, bw, bh, kModeLabels[(int)v.mode % 3], Mode, 0, 20);
        button(d, x + bw + 10 * s_, by, bw, bh, v.versus ? "SIDES: VERSUS" : "SIDES: TOGETHER", Versus, 0, 20);
        button(d, x + 2 * (bw + 10 * s_), by, bw, bh, "SET UP THE BATTLE", Close, 0, 20);
        button(d, x + 3 * (bw + 10 * s_), by, bw, bh, "LEAVE", Leave, 0, 20);
    } else {
        float bw = (w - 20 * s_) / 3;
        button(d, x, by, bw, bh, v.me_ready ? "NOT READY" : "READY", Ready, 0, 22);
        button(d, x + bw + 10 * s_, by, bw, bh, "CLOSE (F9)", Close, 0, 22);
        button(d, x + 2 * (bw + 10 * s_), by, bw, bh, "LEAVE", Leave, 0, 22);
    }
    if (!v.error.empty()) d.text(x, by - 36 * s_, 20 * s_, false, kBad, v.error);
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
    for (auto &p : v.players) tw = (std::max)(tw, d.text_width(13.5f * s, p.you, p.name + "  [" + p.tag + "]") + 40 * s);
    std::string numbers;
    {
        char t[64];
        if (v.latency_ms >= 0) sprintf_s(t, "Latency %d ms   FPS %d", v.latency_ms, v.fps);
        else sprintf_s(t, "FPS %d", v.fps);
        numbers = t;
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
    float x = 24 * s_, bottom = H * 0.62f, row = 26 * s_;
    std::vector<const UiChatLine *> shown;
    for (auto it = v.chat.rbegin(); it != v.chat.rend() && shown.size() < 6; ++it)
        if (focus_ == Chat || now - it->at < kChatShow) shown.push_back(&*it);
    float y = bottom - row * (shown.size() + (focus_ == Chat ? 1 : 0));
    if (!v.interface_hidden || focus_ == Chat)
        for (auto it = shown.rbegin(); it != shown.rend(); ++it) {
            std::string t = (*it)->name + ": " + (*it)->text;
            d.rect(x - 6 * s_, y, d.text_width(16 * s_, false, t) + 12 * s_, row - 2 * s_, 0xa0181410);
            d.text(x, y + 3 * s_, 16 * s_, false, 0xfff2e6c8, t);
            y += row;
        }
    if (focus_ == Chat) {
        std::string t = "Say: " + fields_[Chat] + (fmod(now, 0.8) < 0.4 ? "_" : "");
        d.rect(x - 6 * s_, y, (std::max)(420 * s_, d.text_width(16 * s_, false, t) + 12 * s_), row - 2 * s_, 0xe0181410);
        d.text(x, y + 3 * s_, 16 * s_, false, 0xffa8f0a0, t);
    }
}

void Ui::draw_truce(IDraw &d, float, float H, const UiView &v)
{
    if (!v.esc_menu_open || !v.truce) return;
    static const char *const kLabels[5] = { "", "CEASEFIRE", "CEASEFIRE PROPOSED", "ACCEPT CEASEFIRE", "CEASEFIRE AGREED" };
    static const char *const kTips[5] = { "", "Ask the other side to stop the battle", "Click again to take it back",
                                          "The other side asks to stop the battle", "The battle ends when it can" };
    float x = 8 * s_, y = H * 0.668f, w = 250 * s_, h = 40 * s_;
    truce_[0] = x; truce_[1] = y; truce_[2] = w; truce_[3] = h;
    truce_hot_ = over(x, y, w, h);
    int t = v.truce < 0 || v.truce > 4 ? 1 : v.truce;
    if (t == 4) {
        d.rect(x, y, w, h, kPaper);
        d.text(x + (w - d.text_width(19 * s_, true, kLabels[4])) / 2, y + h / 2 - 12 * s_, 19 * s_, true, kGood, kLabels[4]);
        truce_hot_ = false;
        return;
    }
    button(d, x, y, w, h, kLabels[t], Truce, 0, 19);
    if (truce_hot_) d.text(x, y + h + 6 * s_, 15 * s_, false, 0xfff2e6c8, kTips[t]);
}

}  // namespace fl
