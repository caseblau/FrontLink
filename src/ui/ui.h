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
#include "../net/endpoint.h"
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
    // The game's typewriter letters (its main menu's; ui/game_font.h). px: the height of a line (the font's cell, 64 in
    // the game at 1600 lines); the letters' middle is 0.44 px down. Without the game's font: the UI font, about as large.
    virtual void typed(float x, float y, float px, u32 argb, const std::string &s) { text(x, y + px * 0.14f, px * 0.55f, true, argb, s); }
    virtual float typed_width(float px, const std::string &s) { return text_width(px * 0.55f, true, s); }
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
    int slot = -1;
    std::string version;             // his FrontLink's ("": older than 0.4, it does not say)
};

// a game on the JOIN GAME page's list: on this network (it answered a broadcast), or a host joined before
struct UiGame {
    std::string address;             // what JOIN joins
    std::string name;                // "konid (LAN)", or the address when it did not answer
    std::string summary;             // "skirmish, together, 2/8 players, 35 ms"
    std::string why_not;             // why JOIN is off (another version, full, closed), as the tip says it
    std::string button = "JOIN";     // or, when off, the reason in a word: UPDATE, OTHER BUILD, CLOSED, FULL
    bool joinable = true;
};
// A row of that list from a host's answer (info: nullptr when it did not answer - joining is still tried)
UiGame describe_game(const std::string &address, const HostInfo *info, int ping_ms, bool lan, u32 my_build);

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
    std::vector<UiGame> games;       // JOIN GAME's list (the runtime asks while that page is open)
    bool locked = false;             // host: new players are kept out
    bool can_invite = false;         // host: Steam's invite dialog is there
    std::string invite;              // host: the address to give players ("85.12.40.7:1943")
    // the battle
    bool esc_menu_open = false;
    int truce = 0;                   // 0: no ceasefire to offer, 1: nobody asked, 2: I asked, 3: they asked, 4: agreed
    std::string truce_note;          // under the button, the mouse on it: whose word is missing, how long is left
    bool interface_hidden = false;
    std::vector<UiChatLine> chat;
    std::string problem;             // features the game build switched off, shown once in the panel
    std::vector<std::string> net_detail;   // the line in numbers (net_detail_lines): shown while the panel is hovered
    // problem reports (sim/report.h)
    std::string report_ask;          // a player reported a problem and the host asks for this game's log: who reported
    bool report_crash = false;       // this game crashed in an earlier session: may its crash data go to the host? (the same buttons)
    std::string report_status;       // what became of a report ("Report saved ...", "Your log went to the host")
    // setting the battle up (sim/battle_setup.h)
    bool can_choose = false;         // host: CHOOSE THE BATTLE can open the game's screen for the game type
    std::string setup_banner;        // host on one of those screens: "Setting up a skirmish for the lobby"
    std::string setup_wait;          // ...and who the battle waits for ("": it may start)
    // a player's side in a skirmish or a mission (sim/lobby.h turn_for_side)
    std::string my_side;             // player: "As set up", "Germans", "Soviets" ("": no choice here - an operation)
    std::string side_note;           // what the choice does now (host and player)
    // host, skirmish: the options set from the lobby (battle_setup.h SkirmishChoice), labels; empty: no rows
    std::string sk_side, sk_size, sk_hour;
    // a versus skirmish: the joining player's own squads (sim/force.h)
    bool can_pick = false;           // player: CHOOSE MY SQUADS opens his Skirmish screen
    std::string force_line;          // player: what he has ("14 squads, 3310 points")
    std::string force_note;          // player: what the host says to it; host: what the players picked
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
    // host
    virtual void kick(int slot) { (void)slot; }
    virtual void ban(int slot) { (void)slot; }             // kicked, and kept out
    virtual void set_locked(bool locked) { (void)locked; }
    virtual void steam_invite() {}                         // Steam's dialog: a friend gets an invitation to this game
    virtual void copy_text(const std::string &s) { (void)s; }
    // anyone: report a problem (F8, or REPORT in the lobby): every game's recent log is gathered
    virtual void report(const std::string &note) { (void)note; }
    // the host asked for this game's log: send it or not (always: from now on without asking)
    virtual void report_answer(bool send, bool always) { (void)send; (void)always; }
    // host: the game's own screen for that game type opens (Skirmish, Missions, Operations)
    virtual void choose_battle(LobbyMode mode) { (void)mode; }
    virtual void next_side() {}                            // player: As set up -> Germans -> Soviets -> As set up
    virtual void choose_force() {}                         // player: his own squads for the host's skirmish
    virtual void next_skirmish_option(int which) { (void)which; }   // host: 0 side, 1 size, 2 hour - the next value
};

class Ui {
public:
    // Main and Join are one page (MULTIPLAYER) with the HOST GAME or the JOIN GAME section open, as the game's
    // CONTROLS page opens one section at a time
    enum Screen { None, Main, Join, Lobby };
    enum Field { NoField, Port, Password, Address, Chat, Report };

    // input, and the action chosen in the last render
    void frame(const UiInput &in, double now, const UiView &v, IUiActions &act);
    void render(IDraw &d, float w, float h, const UiView &v, double now);

    bool blocks_input() const;       // keys and mouse are the overlay's
    bool blocks_clicks() const;      // the mouse is on one of its panels: clicks are its, the wheel is the game's
    bool chat_open() const { return focus_ == Chat; }
    bool report_open() const { return focus_ == Report; }
    Screen screen() const { return screen_; }
    void open(const UiView &v);
    void close(double now);
    void set_docked(bool d) { docked_ = d; }
    const std::string &field(Field f) const { return fields_[f]; }
    void set_field(Field f, const std::string &s) { fields_[f] = s; }
    const std::string &message() const { return message_; }

    LobbyMode host_mode() const { return host_mode_; }
    bool host_versus() const { return host_versus_; }

    // colours (ARGB): the game's settings tables (GAME SETTINGS, CONTROLS)
    static const u32 kBackdrop = 0xf2393939, kPanel = 0xf8323232, kPanelEdge = 0xff4a4a4a, kTitle = 0xffd6d6d6,
                     kOpen = 0xff2d4a2d, kClosed = 0xff2b2b5c, kHeaderHot = 0xff38385f, kCell = 0xff393930,
                     kBox = 0xff26271f, kBoxEdge = 0xff6c7044, kBoxHot = 0xff33352b, kBoxEdgeHot = 0xffb9bf6c,
                     kText = 0xffe4e4e4, kGroup = 0xffa6a6a6, kGood = 0xff8fd18a, kBad = 0xffff8a70,
                     kTypeInk = 0xff2b2926, kTip = 0xee3a3a3a;

private:
    enum Action { NoAction, Open, Close, GoHost, GoJoin, StartHost, HostMode, HostSides, Connect, JoinSteam, JoinGame,
                  SelectPlayer, Kick, Ban, Lock, CopyInvite, SteamInvite, Send, OpenReport, AskSend, AskAlways, AskNo,
                  Leave, Ready, Versus, Mode, Truce, Dock, Focus, ChooseBattle, NextSide, NextOption, ChooseForce };
    // the settings table: a panel with a title, section bars, rows of label cells and value boxes in two columns
    struct Table { float x = 0, y = 0, w = 0, k = 1, bottom = 0; };
    Table table(IDraw &d, float W, float H, const std::string &title);
    bool section(IDraw &d, Table &t, const std::string &label, bool open, Action a);
    void group(IDraw &d, const Table &t, const std::string &label);
    void cell(IDraw &d, const Table &t, int col, const std::string &label, u32 colour = kText, bool wide = false);
    bool value(IDraw &d, const Table &t, int col, const std::string &label, Action a, u64 arg = 0, u32 colour = kText);
    void field_value(IDraw &d, const Table &t, int col, Field f, const char *ghost, double now);
    // the game's way back from its pages: a small door-and-arrow icon in the screen's bottom left corner
    bool back_button(IDraw &d, float W, float H, Action a);
    // a page drawn once with nothing shown, to find where its rows end: the panel then ends there, as the game's
    void measure_page(IDraw &d, float W, float H, const UiView &v, double now);
    void tip(IDraw &d, float W, float H, const std::string &s);
    bool button(IDraw &d, float x, float y, float w, float h, const std::string &label, Action a, u64 arg = 0, float size = 26);
    bool over(float x, float y, float w, float h) const { return mx_ >= x && mx_ < x + w && my_ >= y && my_ < y + h; }
    void type_into(Field f, const std::string &chars);
    void run(Action a, u64 arg, const UiView &v, IUiActions &act, double now);
    void draw_menu(IDraw &d, float W, float H, const UiView &v, double now);
    void draw_lobby(IDraw &d, float W, float H, const UiView &v, double now);
    void draw_panel(IDraw &d, float W, float H, const UiView &v, double now);
    void draw_chat(IDraw &d, float W, float H, const UiView &v, double now);
    void draw_truce(IDraw &d, float W, float H, const UiView &v);
    void draw_report(IDraw &d, float W, float H, const UiView &v, double now);     // the F8 line, the host's question, the outcome
    void draw_entry(IDraw &d, float W, float H);
    void draw_setup_banner(IDraw &d, float W, float H, const UiView &v);   // over the game's setup screen: LOBBY

    Screen screen_ = None;
    Field focus_ = NoField;
    std::string fields_[6];
    std::string message_;
    float mx_ = -1, my_ = -1, s_ = 1;
    bool down_ = false, was_down_ = false, clicked_ = false, focused_ = true;
    Action pending_ = NoAction;
    u64 pending_arg_ = 0;
    Field pending_field_ = NoField;
    Field report_back_ = NoField;     // where typing goes when the problem line closes
    double block_until_ = 0, chat_closed_at_ = -10, now_ = 0, lobby_at_ = 0;
    float page_bottom_ = 0;           // where the open page's rows end (0: not measured)
    int selected_ = -1;               // host: the player clicked in the lobby (KICK / BAN)
    double copied_at_ = -10;
    bool measuring_ = false;
    bool docked_ = false, panel_hot_ = false, entry_hot_ = false, truce_hot_ = false, problem_seen_ = false, ask_hot_ = false,
         banner_hot_ = false;
    float panel_[4] = {}, truce_[4] = {};
    std::vector<SteamHost> shown_hosts_;
    LobbyMode host_mode_ = LobbyMode::Skirmish;
    bool host_versus_ = false, hosting_seen_ = false, lobby_versus_ = false;
    std::string tip_;                // the tooltip of what the mouse is on, drawn last
    bool last_hot_ = false;          // the last value box drawn has the mouse
};

}  // namespace fl
