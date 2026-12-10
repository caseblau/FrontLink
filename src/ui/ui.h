// The overlay: FrontLink's menu, lobby, player panel, chat and ceasefire button, drawn over the game.
//
// MiusPlayer's ui.cpp (2100 lines) read the session's globals and the engine directly while drawing, and drew with
// D3D9 or D3D11 calls in the same functions. Here the overlay is three parts:
//   Ui          what is shown and what a click does - no engine, no D3D: it reads a UiView the runtime fills each frame
//               and calls IUiActions; the headless tests drive it with made-up mouse and keys
//   IDraw       rectangles and text: overlay_d3d.cpp draws them with D3D11 or D3D9, the tests record them
//   input       the game's window and input calls (ui/input.cpp): keys and clicks the overlay takes never reach the game
// As in MiusPlayer, an action chosen while drawing runs in the next frame's input pass, never inside the render pipeline.
#pragma once
#include "../core/types.h"
#include "../net/steam.h"
#include "../sim/lobby.h"
#include <string>
#include <vector>

namespace fl {

class IDraw {
public:
    virtual ~IDraw() {}
    virtual void rect(float x, float y, float w, float h, u32 argb) = 0;
    virtual void text(float x, float y, float px, bool bold, u32 argb, const std::string &s) = 0;    // x, y: top left
    virtual float text_width(float px, bool bold, const std::string &s) = 0;
};

struct UiInput {
    float mx = -1, my = -1;          // back-buffer pixels
    bool down = false;               // left button
    bool focused = true;
    std::vector<int> keys;           // virtual keys pressed since the last frame
    std::string typed;               // printable characters typed since the last frame
    std::string pasted;              // Ctrl+V: the clipboard's text
};

struct UiPlayer {
    std::string name, tag;           // tag: "host, Germans, ready"
    bool you = false, connected = true, ready = false;
    int ping_ms = -1;
};

struct UiChatLine { std::string name, text; double at = 0; };

struct UiView {
    bool battle_program = false;     // tacgame (else the menus / operational map)
    bool on_main_menu = false;       // the game's main menu is on screen: show the MULTIPLAYER entry
    enum Role { None, Host, Client } role = None;
    bool connecting = false, connected = false;
    LobbyMode mode = LobbyMode::Skirmish;
    bool versus = false, host_in_battle = false, me_ready = false;
    std::vector<UiPlayer> players;
    std::string status;              // what is happening now, one line
    std::string where;               // host: how players reach this game
    std::string place;               // what the host set up
    int receiving = -1;              // percent of the battle's files (-1: none coming)
    int latency_ms = -1, fps = 0;
    std::string error;
    bool steam = false;
    std::vector<SteamHost> steam_hosts;
    std::string last_address;        // what was joined last time
    // the battle
    bool esc_menu_open = false;
    int truce = 0;                   // 0: no ceasefire to offer, 1: nobody asked, 2: I asked, 3: they asked, 4: agreed
    bool interface_hidden = false;
    std::vector<UiChatLine> chat;
    std::string problem;             // features the game build switched off, shown once in the panel
    std::vector<std::string> net_detail;   // the line in numbers (net_detail_lines): shown while the panel is hovered
};

class IUiActions {
public:
    virtual ~IUiActions() {}
    virtual void host(LobbyMode mode, u16 port, const std::string &password) = 0;
    virtual void join(const std::string &address, const std::string &password) = 0;
    virtual void leave() = 0;
    virtual void set_ready(bool ready) = 0;
    virtual void set_versus(bool versus) = 0;
    virtual void set_mode(LobbyMode mode) = 0;
    virtual void say(const std::string &text) = 0;
    virtual void toggle_truce() = 0;
    virtual void panel_docked(bool docked) = 0;            // remembered between runs
};

class Ui {
public:
    enum Screen { None, Main, Join, Lobby };
    enum Field { NoField, Port, Password, Address, Chat };

    // input, and the action chosen in the last render
    void frame(const UiInput &in, double now, const UiView &v, IUiActions &act);
    void render(IDraw &d, float w, float h, const UiView &v, double now);

    bool blocks_input() const;       // keys and mouse are the overlay's
    bool blocks_clicks() const;      // the mouse is on one of its panels: clicks are its, the wheel is the game's
    bool chat_open() const { return focus_ == Chat; }
    Screen screen() const { return screen_; }
    void open(const UiView &v);
    void close(double now);
    void set_docked(bool d) { docked_ = d; }
    const std::string &field(Field f) const { return fields_[f]; }
    void set_field(Field f, const std::string &s) { fields_[f] = s; }
    const std::string &message() const { return message_; }

    // colours (ARGB), MiusPlayer's paper-and-ink palette
    static const u32 kInk = 0xff2a2622, kPaper = 0xf2ece6da, kPaperHot = 0xfffff6d8, kEdge = 0xff5a5148,
                     kDim = 0xb0101010, kPanel = 0xf6e9e2d4, kGood = 0xff2e6b2a, kBad = 0xff8a1c10;

private:
    enum Action { NoAction, Open, Close, HostSkirmish, HostMission, HostOperation, GoJoin, Back, Connect, JoinSteam,
                  Leave, Ready, Versus, Mode, Truce, Dock, Focus };
    bool button(IDraw &d, float x, float y, float w, float h, const std::string &label, Action a, u64 arg = 0, float size = 26);
    void field_box(IDraw &d, float x, float y, float w, float h, Field f, const char *ghost, double now);
    bool over(float x, float y, float w, float h) const { return mx_ >= x && mx_ < x + w && my_ >= y && my_ < y + h; }
    void type_into(Field f, const std::string &chars);
    void run(Action a, u64 arg, const UiView &v, IUiActions &act, double now);
    void draw_menu(IDraw &d, float W, float H, const UiView &v, double now);
    void draw_lobby(IDraw &d, float W, float H, const UiView &v, double now);
    void draw_panel(IDraw &d, float W, float H, const UiView &v, double now);
    void draw_chat(IDraw &d, float W, float H, const UiView &v, double now);
    void draw_truce(IDraw &d, float W, float H, const UiView &v);
    void draw_entry(IDraw &d, float W, float H);

    Screen screen_ = None;
    Field focus_ = NoField;
    std::string fields_[5];
    std::string message_;
    float mx_ = -1, my_ = -1, s_ = 1;
    bool down_ = false, was_down_ = false, clicked_ = false, focused_ = true;
    Action pending_ = NoAction;
    u64 pending_arg_ = 0;
    Field pending_field_ = NoField;
    double block_until_ = 0, chat_closed_at_ = -10, now_ = 0, lobby_at_ = 0;
    bool docked_ = false, panel_hot_ = false, entry_hot_ = false, truce_hot_ = false, problem_seen_ = false;
    float panel_[4] = {}, truce_[4] = {};
    std::vector<SteamHost> shown_hosts_;
};

}  // namespace fl
