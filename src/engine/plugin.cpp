// The engine plugin: basic_network.codelib exports GetFactory3; the engine creates our i_network object and calls its
// commands from its pipelines (the launcher's progpack puts it first in p_ctrl and in r_main just under the cursor):
//   tick       every rendered frame          -> Runtime::frame   (network, systems, overlay input)
//   ctrl_tick  before every simulation step  -> Runtime::sim_step (remote state into the world)
//   render     render pipeline               -> Runtime::render  (the overlay, D3D11 or D3D9)
//   generate   battle loading steps
//   sync       object linking
// and the engine's "gamemode" broadcast (0 deployment, 1 initial orders, 2 battle, 3 over) reaches dispatch.
//
// A session starts from frontlink.ini / FL_* environment variables (a program started by another inherits them: the
// lobby sets them when the player hosts or joins), or from the overlay's menu. One process runs one program:
//   opgame   the menus and the operational map: the overlay's lobby; the host's start of a battle is caught and the
//            battle sent to every player, whose games start it too (lobby_system.h)
//   tacgame  a battle: the engine hooks, the systems, chat and the ceasefire button
#include "abi.h"
#include "engine_orders.h"
#include "engine_damage.h"
#include "engine_hits.h"
#include "engine_seats.h"
#include "engine_poses.h"
#include "engine_sight.h"
#include "engine_commander.h"
#include "engine_unit_log.h"
#include "engine_endgame.h"
#include "engine_ground.h"
#include "engine_mapobj.h"
#include "engine_fires.h"
#include "engine_trench.h"
#include "engine_stats.h"
#include "engine_shots.h"
#include "engine_state.h"
#include "engine_menu.h"
#include "engine_force.h"
#include "engine_operation.h"
#include "game_shell.h"
#include "crash_dump.h"
#include "update_check.h"
#include "fl_version.h"
#include "steam_api.h"
#include "gamedb.h"
#include "../core/config.h"
#include "../core/clock.h"
#include "../core/hash.h"
#include "../core/log.h"
#include "../game/battle_file.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/session.h"
#include "../sim/net_detail.h"
#include "../sim/systems/chat_system.h"
#include "../sim/systems/clock_system.h"
#include "../sim/systems/damage_system.h"
#include "../sim/systems/file_transfer.h"
#include "../sim/systems/force_system.h"
#include "../sim/systems/hit_system.h"
#include "../sim/systems/lobby_system.h"
#include "../sim/systems/number_system.h"
#include "../sim/systems/operation_system.h"
#include "../sim/systems/order_system.h"
#include "../sim/systems/seat_system.h"
#include "../sim/systems/pose_system.h"
#include "../sim/systems/sight_system.h"
#include "../sim/systems/endgame_system.h"
#include "../sim/systems/drift_system.h"
#include "../sim/systems/ground_system.h"
#include "../sim/systems/mapobj_system.h"
#include "../sim/systems/fire_system.h"
#include "../sim/systems/trench_system.h"
#include "../sim/systems/stats_system.h"
#include "../sim/systems/ready_system.h"
#include "engine_clock.h"
#include "../sim/systems/shot_system.h"
#include "../sim/systems/state_system.h"
#include "../sim/systems/transform_system.h"
#include "../sim/systems/report_system.h"
#include "../core/recorder.h"
#include "../net/probe.h"
#include "../ui/input.h"
#include "../ui/overlay_d3d.h"
#include "../ui/ui.h"
#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace fl {

using namespace engine;

// ---------------------------------------------------------------- the runtime: one per process
class Runtime : public IUiActions {
public:
    void attach(HMODULE self);
    void start(ObjMan *om);
    void early(ObjMan *om);
    void frame();
    void render();
    void sim_step(u32 ms);
    void phase(u32 gamemode);
    void stop();
    bool enabled() const { return enabled_; }

    // the overlay's actions
    void host(LobbyMode mode, u16 port, const std::string &password) override;
    void join(const std::string &address, const std::string &password) override;
    void leave() override;
    void set_ready(bool ready) override;
    void set_versus(bool versus) override;
    void set_mode(LobbyMode mode) override;
    void say(const std::string &text) override;
    void toggle_truce() override;
    void panel_docked(bool docked) override;
    void kick(int slot) override;
    void ban(int slot) override;
    void set_locked(bool locked) override;
    void steam_invite() override;
    void copy_text(const std::string &s) override;
    void report(const std::string &note) override;
    void report_answer(bool send, bool always) override;
    void choose_battle(LobbyMode mode) override;
    void next_side() override;
    void next_skirmish_option(int which) override;
    void choose_force() override;
    SkirmishChoice skirmish_;                 // host: the skirmish options set in the lobby

private:
    void keep_running(double now);            // in a session the game works on without focus (the engine's own switch)
    void leave_lost_battle(double now);       // player: the host is out of this battle - back to the menus
    void follow_force(double now);            // both: the joining player's own squads in a skirmish (sim/force.h)
    bool take_force();                        // player: start pressed on his Skirmish screen - his squads go to the host
    void follow_setup();                      // the host's setup screens -> the lobby (sim/battle_setup.h)
    void setup_reporter();
    std::string battle_before();              // the last battle's recording, when this is the menus' program after it
    void keep_battle_recording();             // the battle's program ends: its recording goes to a file
    void save_report(Report &r);              // out\frontlink_reports\, and to the report server when there is one
    std::vector<std::string> crash_unsent();  // the newest crashes' dumps and recordings in out\ that no host has had
    ReportSystem::Share report_share() const;
    void remember_host(const std::string &address);
    void find_games(double now);              // JOIN GAME's list: this network's games and recent hosts, asked
    bool battle() const { return !strcmp(program_, "tacgame"); }
    bool open_session();
    void close_session();
    void install_battle_hooks();
    std::string on_program_start(const char *command_line);   // what to start instead ("": the program itself)
    std::string back_to_lobby(const std::string &why);
    std::string start_blocker() const;        // host, in the menus: who a battle waits for
    void save_players();                      // host: who is in the game, for its next program to wait for
    void build_view(double now);
    void handoff_clear();
    void bind_operation();

    char program_[32] = "unknown";       // "opgame" (menus, operational map) or "tacgame" (a battle)
    char root_[MAX_PATH] = ".";
    Config cfg_;
    GameDb db_;
    HookManager hooks_;
    std::unique_ptr<EngineWorld> world_;
    std::unique_ptr<UdpTransport> udp_;
    std::unique_ptr<SimTransport> sim_;
    std::unique_ptr<SteamApi> steam_;
    std::unique_ptr<SteamTransport> steam_transport_;
    std::unique_ptr<MultiTransport> both_;
    std::unique_ptr<Session> session_;
    LobbySystem *lobby_ = nullptr;
    ReadySystem *ready_ = nullptr;
    ForceSystem *force_ = nullptr;
    std::unique_ptr<EngineForce> squads_;     // the menus: the Skirmish screen's squads
    bool picking_ = false, pick_set_up_ = false;     // player: on his Skirmish screen, picking for the host's battle
    double picking_since_ = 0, next_force_ = 0;
    double options_until_ = 0;                // host: the lobby's options go onto the Skirmish screen when it is up, until then
    std::string pick_note_;                   // player: over that screen, instead of the usual line
    std::string start_wait_;                  // host, in the menus: start_blocker() of this frame
    bool hold_map_ = false;                   // ...and the operation's battles wait for it: the map takes no clicks
    bool hold_missions_ = false;              // ...or the Missions screen does
    double next_players_ = 0;
    ReportSystem *reporter_ = nullptr;
    ReportUpload upload_;
    std::string report_status_, upload_shown_;
    double report_status_at_ = -100;
    u32 offline_reports_ = 0;
    bool runs_unfocused_ = false, host_fought_ = false;
    double host_gone_at_ = -1;
    char lost_focus_was_ = 0;
    double next_focus_try_ = 0;
    int gamemode_seen_ = -1;                  // the engine's last "gamemode" broadcast (-1: none yet)
    double battle_since_ = -1, next_layout_try_ = 0;   // the layout check (game/layout_check.h)
    SetupHub hub_;
    std::unique_ptr<GameLauncher> launcher_;
    std::unique_ptr<EngineMenu> menu_;
    std::unique_ptr<EngineOperation> operation_;
    std::unique_ptr<EngineOrders> orders_;
    std::unique_ptr<EngineShots> shots_;
    std::unique_ptr<EngineHits> hits_;
    std::unique_ptr<EngineDamage> damage_;
    std::unique_ptr<EngineState> state_;
    std::unique_ptr<EngineSeats> seats_;
    std::unique_ptr<EnginePoses> poses_;
    std::unique_ptr<EngineSight> sight_;
    std::unique_ptr<EngineEndgame> endgame_;
    std::unique_ptr<EngineCommander> commander_;
    std::unique_ptr<EngineUnitLog> unit_log_;
    bool recording_kept_ = false;
    std::unique_ptr<EngineGround> ground_;
    std::unique_ptr<EngineMapObjects> objects_;
    std::unique_ptr<EngineFires> fires_;
    std::unique_ptr<EngineTrenches> trenches_;
    std::unique_ptr<EngineStats> statistics_;
    std::unique_ptr<EngineClock> timer_;
    // the overlay
    Overlay overlay_;
    OverlayInput input_;
    Ui ui_;
    UiView view_;
    bool input_ok_ = false;
    float w_ = 1920, h_ = 1080;
    int hidden_frames_ = 0, frames_ = 0, fps_ = 0, fps_frames_ = 0;
    double fps_at_ = 0, exit_at_ = -1;
    std::string error_, last_address_;
    std::vector<std::string> recent_;         // hosts joined by address, newest first (users\frontlink_recent_hosts.txt)
    std::unique_ptr<UdpTransport> probe_udp_;
    std::unique_ptr<HostProbe> probe_;
    double probe_at_ = -10;
    std::vector<double> chat_times_;
    u64 pending_steam_join_ = 0;
    u32 op_epoch_saved_ = 0;
    double next_crash_check_ = 0;
    bool unsupported_ = false;
    std::string off_reason_ = "this game build is not supported yet";     // the window title's, while unsupported_
    double next_title_ = 0;
    std::string title_set_;
    void title_unsupported();
    UpdateCheck update_;
    bool prepared_ = false, prepared_ok_ = false;
    bool prepare(ObjMan *om);
    void start_session();
    bool started_ = false, enabled_ = false, battle_hooked_ = false, closed_menu_ = false;
};

static Runtime g_runtime;

static std::string env(const char *name)
{
    char buf[512];
    DWORD n = GetEnvironmentVariableA(name, buf, sizeof buf);
    return n && n < sizeof buf ? std::string(buf, n) : std::string();
}

void Runtime::attach(HMODULE)
{
    // the program comes from the command line: ...root\programs\<name>.progpack
    const char *cl = GetCommandLineA(), *p = strstr(cl, "programs\\");
    if (p) {
        p += 9;
        size_t n = 0;
        while (p[n] && p[n] != '.' && p[n] != '"' && p[n] != ' ' && n < sizeof program_ - 1) n++;
        memcpy(program_, p, n);
        program_[n] = 0;
    }
    GetCurrentDirectoryA(sizeof root_, root_);
    char path[MAX_PATH];
    CreateDirectoryA((std::string(root_) + "\\out").c_str(), nullptr);
    sprintf_s(path, "%s\\out\\frontlink_%s_%lu.log", root_, program_, GetCurrentProcessId());
    log_open_file(path);
    FL_INFO("FrontLink loaded in '%s' (pid %lu)", program_, GetCurrentProcessId());
}

// The first loading step of a multiplayer battle: the trench manager's hooks go in before the battle is built, so what is
// put into the ground while it is built is seen too (MiusPlayer).
void Runtime::early(ObjMan *om)
{
    if (!battle() || started_ || prepared_ || !prepare(om)) return;
    std::string role = lower(cfg_.get_str("session", "role", "off"));
    if (role != "host" && role != "client") return;
    trenches_.reset(new EngineTrenches(db_, *world_, hooks_));
}

void Runtime::start(ObjMan *om)
{
    if (started_) return;
    started_ = true;
    if (!prepare(om)) return;
    start_session();
}

// Configuration, the game's build, the world: false when FrontLink stays out of this game.
bool Runtime::prepare(ObjMan *om)
{
    if (prepared_) return prepared_ok_;
    prepared_ = true;
    std::string base = std::string(root_) + "\\frontlink\\";
    if (!cfg_.load_file((base + "frontlink.ini").c_str())) FL_WARN("no frontlink\\frontlink.ini - defaults");
    if (cfg_.get_bool("log", "debug")) log_set_level(LogLevel::Debug);
    // the problem recorder: every log line of the last minutes, in memory, for a report (core/recorder.h)
    recorder_limits(cfg_.get_float("report", "minutes", 10) * 60 + 30, 6u << 20);
    recorder_limits(cfg_.get_float("report", "minutes", 10) * 60 + 30, 8u << 20, Lane::Units);
    log_set_recording(cfg_.get_bool("report", "record", true));
    // Safe mode: the game crashed twice in a row at the same place in FrontLink's code. This start FrontLink stays out
    // (the player can still play), the next one it tries again. [log] crash_guard = 0: never.
    {
        std::string out = std::string(root_) + "\\out", sig;
        if (cfg_.get_bool("log", "crash_guard", true) && crash_streak(out, &sig) >= 2) {
            end_crash_streak(out);
            FL_WARN("safe mode: the game crashed twice in a row in FrontLink's code (%s) - FrontLink stays out of the game"
                    " this time and tries again next time; please send the logs (FrontLinkSetup: Collect logs)", sig.c_str());
            if (!battle()) {
                unsupported_ = true;
                off_reason_ = "it crashed the game twice, so it sits this start out - please send the logs (FrontLinkSetup)";
            }
            return false;
        }
    }
    db_.load((base + cfg_.get_str("database", "file", "offsets\\gtmf.ini")).c_str());
    if (!db_.detect(cfg_.get_bool("database", "allow_unknown_build"), cfg_.get_bool("database", "auto_unknown_build", true))) {
        FL_WARN("unknown game build: FrontLink stays out of the game");
        // The overlay needs the build's layout, so the menu cannot say it: the window's title does (menu program only),
        // with a newer FrontLink if one is out - it may support this build.
        if (!battle()) {
            unsupported_ = true;
            if (cfg_.get_bool("update", "check", true)) update_.start(root_, FL_REPO, FL_VERSION);
        }
        return false;
    }
    if (cfg_.get_bool("log", "crash_dumps", true))
        crash_dump_install(std::string(root_) + "\\out", program_,
                           cfg_.get_bool("report", "record", true) ? cfg_.get_float("report", "minutes", 10) * 60 : 0);
    {   // a crash last time: its line once more in this log (then kept as "reported", for "Collect logs")
        std::string last = std::string(root_) + "\\out\\frontlink_last_crash.txt";
        std::vector<u8> text;
        if (read_file(last, text, 2048) && !text.empty()) {
            std::string line(text.begin(), text.end());
            while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
            FL_WARN("crash: the game crashed in an earlier session with FrontLink: %s", line.c_str());
            MoveFileExA(last.c_str(), (std::string(root_) + "\\out\\frontlink_last_crash_reported.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
    FL_INFO("FrontLink %s", FL_VERSION);
    overlay_.set_game_root(root_);
    if (!battle() && cfg_.get_bool("update", "check", true)) update_.start(root_, FL_REPO, FL_VERSION);
    world_.reset(new EngineWorld(db_));
    world_->attach(om);
    // a battle program's description: who commands which unit (sides for the order checks and versus deployment)
    if (battle()) world_->load_battle((std::string(root_) + "\\" + kImagePath).c_str());
    return prepared_ok_ = true;
}

void Runtime::start_session()
{

    // one player id for every program this game starts (the host gives a returning player his slot back by it)
    if (env("FL_PLAYER_ID").empty() && !cfg_.get_int("player", "id", 0)) {
        char id[32];
        sprintf_s(id, "%llu", (unsigned long long)(random_u64() >> 1));
        SetEnvironmentVariableA("FL_PLAYER_ID", id);
    }
    if (cfg_.get_bool("steam", "enabled", true)) {
        steam_.reset(new SteamApi());
        if (!steam_->load(cfg_.get_str("steam", "connect_program", "root\\programs\\opgame.progpack"))) steam_.reset();
    }
    // the player's name: frontlink.ini's, else his Steam name
    if (env("FL_PLAYER_NAME").empty() && cfg_.get_str("player", "name", "player") == "player" && steam_ && !steam_->my_name().empty())
        SetEnvironmentVariableA("FL_PLAYER_NAME", steam_->my_name().substr(0, 31).c_str());
    launcher_.reset(new GameLauncher(root_));
    {
        std::vector<u8> text;
        if (read_file(std::string(root_) + "\\users\\frontlink_last_host.txt", text, 256)) last_address_.assign(text.begin(), text.end());
        if (read_file(std::string(root_) + "\\users\\frontlink_recent_hosts.txt", text, 4096)) {
            std::string all(text.begin(), text.end()), line;
            for (char c : all + "\n") {
                if (c != '\n' && c != '\r') { line += c; continue; }
                if (!line.empty() && recent_.size() < 8) recent_.push_back(line);
                line.clear();
            }
        }
        if (recent_.empty() && !last_address_.empty()) recent_.push_back(last_address_);
        if (read_file(std::string(root_) + "\\users\\frontlink_panel.txt", text, 64)) ui_.set_docked(std::string(text.begin(), text.end()) == "docked");
    }
    u64 steam_host = 0;
    if (!battle() && parse_join(GetCommandLineA(), steam_host)) pending_steam_join_ = steam_host;   // Steam started us to join

    open_session();
    // a menu program started after a battle: the lobby comes back at the main menu (FL_FROM_BATTLE: set by the battle)
    if (battle()) {
        if (session_) SetEnvironmentVariableA("FL_FROM_BATTLE", "1");
    } else {
        if (!env("FL_FROM_BATTLE").empty() && session_) hub_.after_battle();
        SetEnvironmentVariableA("FL_FROM_BATTLE", nullptr);
        std::string note = env("FL_LOBBY_NOTE");            // why the host is back in the lobby instead of in a battle
        if (!note.empty() && session_) error_ = note;
        SetEnvironmentVariableA("FL_LOBBY_NOTE", nullptr);
    }
    menu_.reset(new EngineMenu(db_, *world_, hooks_, battle() && session_));
    StartGate gate;
    gate.phase = [this]() { return gamemode_seen_; };
    gate.press = [this]() { return session_ && ready_ && ready_->press(*session_); };
    gate.blocker = [this]() { return start_blocker(); };
    gate.take_force = [this]() { return take_force(); };
    menu_->set_gate(gate);
    if (!battle() || (session_ && session_->is_client()))
        hook_program_start(hooks_, [this](const char *cl) { return on_program_start(cl); });
    if (!battle()) {
        squads_.reset(new EngineForce(db_, *menu_, hooks_));
        squads_->chosen = [this]() -> const Force * {
            if (!session_ || !session_->is_host() || !force_ || !lobby_ || lobby_->state().mode != LobbyMode::Skirmish) return nullptr;
            const Force *f = force_->chosen();
            if (!f && lobby_->state().versus) FL_INFO("force: no player picked squads that fit this battle - the game picks the other side's at random");
            return f;
        };
        squads_->used = [this](int used, int unknown) {
            int slot = kNoSlot;
            const Force *f = session_ && force_ ? force_->chosen(&slot) : nullptr;
            if (f && used) FL_INFO("force: %s's own squads are in the battle: %d of %d (%s)", session_->player_name(slot).c_str(), used, used + unknown, force_label(*f).c_str());
        };
        operation_.reset(new EngineOperation(db_, *world_, hooks_, root_));
        operation_->before_exit = [this]() { if (session_) session_->going_away(); };
        bind_operation();
        if (session_) session_->system<OperationSystem>()->resume(EngineOperation::carried());
    }
    if (!battle() || session_) input_ok_ = input_.install(hooks_);
    hooks_.log_report();
    // A battle opens in deployment, and the engine says so before FrontLink is up here (its "gamemode" 0 is not seen: the
    // first one that arrives is 1, at the end of deployment). Until then nothing would count as the battle - no unit list,
    // no places sent, a player's deployment not seen.
    if (battle() && world_) {
        int gm = gamemode_seen_ >= 0 ? gamemode_seen_ : 0;
        FL_INFO("battle: %s phase %d at the start", gamemode_seen_ >= 0 ? "the engine's" : "no phase said yet - deployment,", gm);
        phase((u32)gm);
    }
    enabled_ = true;
}

// ---------------------------------------------------------------- sessions
bool Runtime::open_session()
{
    std::string role = lower(cfg_.get_str("session", "role", "off"));
    if (role != "host" && role != "client") {
        FL_INFO("session role '%s': single player", role.c_str());
        return false;
    }
    SessionConfig sc;
    sc.role = role == "host" ? Role::Host : Role::Client;
    sc.net_hz = cfg_.get_float("session", "net_hz", 30);
    sc.server.name = cfg_.get_str("player", "name", "host");
    sc.server.password = cfg_.get_str("session", "password");
    sc.server.max_players = (int)cfg_.get_int("session", "max_players", 8);
    sc.server.resume_grace = cfg_.get_float("session", "resume_grace", 90);
    sc.server.build_hash = fnv32(db_.build().data(), db_.build().size());
    sc.server.version = FL_VERSION;
    sc.client.name = cfg_.get_str("player", "name", "player");
    sc.client.password = sc.server.password;
    sc.client.build_hash = sc.server.build_hash;
    sc.client.player_id = (u64)cfg_.get_int("player", "id", 0);
    if (!sc.client.player_id) sc.client.player_id = random_u64();
    sc.first_connect_patience = cfg_.get_float("session", "first_connect_patience", 0);
    u16 port = (u16)cfg_.get_int("session", "port", kDefaultPort);
    std::string host = cfg_.get_str("session", "host");
    if (sc.role == Role::Client && !Address::parse(host.c_str(), kDefaultPort, sc.host_address)) {
        FL_ERROR("session: cannot resolve host '%s'", host.c_str());
        error_ = "The address '" + host + "' could not be found.";
        return false;
    }
    // Steam: a joining game whose host is "steam:<id>" talks only Steam; a host listens on UDP and Steam at once
    ITransport *t = nullptr;
    if (sc.role == Role::Client && sc.host_address.kind == Address::Steam) {
        if (!steam_) { error_ = "The host is a Steam player, but Steam is not running here."; return false; }
        steam_transport_.reset(new SteamTransport(steam_.get()));
        steam_transport_->accept_only(sc.host_address.id);
        t = steam_transport_.get();
    } else {
        udp_.reset(new UdpTransport());
        // the program before this one (a menu that started this battle) may still hold the port for a moment
        bool opened = false;
        for (int i = 0; i < (sc.role == Role::Host ? 30 : 1) && !(opened = udp_->open(sc.role == Role::Host ? port : 0)); i++) Sleep(100);
        if (!opened) {
            error_ = sc.role == Role::Host ? "UDP port " + std::to_string(port) + " is in use - another game hosts on it?" : "No network.";
            udp_.reset();
            return false;
        }
        t = udp_.get();
        if (sc.role == Role::Host && steam_) {
            steam_transport_.reset(new SteamTransport(steam_.get()));
            steam_transport_->accept_anyone();
            both_.reset(new MultiTransport());
            both_->add(udp_.get(), Address::IPv4);
            both_->add(steam_transport_.get(), Address::Steam);
            t = both_.get();
        }
    }
    if (cfg_.get_float("netsim", "latency", 0) > 0 || cfg_.get_float("netsim", "loss", 0) > 0) {
        sim_.reset(new SimTransport(t, now_seconds));
        LinkConditions lc;
        lc.latency = cfg_.get_float("netsim", "latency", 0);
        lc.jitter = cfg_.get_float("netsim", "jitter", 0);
        lc.loss = cfg_.get_float("netsim", "loss", 0);
        lc.kbps = cfg_.get_float("netsim", "kbps", 0);
        sim_->set_conditions(lc);
        t = sim_.get();
        FL_WARN("netsim on: %.0f ms, +-%.0f ms, %.0f%% loss", lc.latency * 1000, lc.jitter * 1000, lc.loss * 100);
    }
    error_.clear();
    session_.reset(new Session(t, world_.get(), sc));
    session_->add_system<ClockSystem>()->wait_for_lost = cfg_.get_float("session", "wait_for_lost", 60);
    session_->add_system<TransformSystem>()->crews_by_place = cfg_.get_bool("session", "crew_places", true);
    session_->add_system<ChatSystem>();
    session_->add_system<FileTransferSystem>();
    lobby_ = session_->add_system<LobbySystem>();
    session_->add_system<OperationSystem>();
    ready_ = session_->add_system<ReadySystem>();
    force_ = session_->add_system<ForceSystem>();
    session_->add_system<OrderSystem>();
    session_->add_system<NumberSystem>();
    session_->add_system<StateSystem>();                     // (first of a step: shots, hits and damage come on top of a state)
    session_->add_system<ShotSystem>();
    session_->add_system<HitSystem>();
    session_->add_system<DamageSystem>();
    session_->add_system<SeatSystem>();
    session_->add_system<SightSystem>();
    session_->add_system<PoseSystem>();
    session_->add_system<GroundSystem>();
    session_->add_system<MapObjectSystem>();
    session_->add_system<FireSystem>();
    session_->add_system<TrenchSystem>();
    session_->add_system<StatsSystem>();
    session_->add_system<EndgameSystem>();
    session_->add_system<DriftSystem>();
    reporter_ = session_->add_system<ReportSystem>();
    setup_reporter();
    session_->set_versus(cfg_.get_bool("session", "versus"));
    lobby_->set_launcher(launcher_.get());
    lobby_->set_version(FL_VERSION);
    lobby_->set_in_battle_program(battle());
    lobby_->set_side(*session_, parse_side(cfg_.get_str("player", "side")));
    skirmish_ = parse_choice(cfg_.get_str("skirmish", "side"), cfg_.get_str("skirmish", "size"), cfg_.get_str("skirmish", "hour"));
    picking_ = false;
    if (sc.role == Role::Client && env("FL_FORCE") == "1") {            // picked earlier in this run: offered again
        std::vector<u8> bytes;
        ForceMsg kept;
        if (read_file(std::string(root_) + "\\users\\frontlink_force.bin", bytes, 64 << 10) && decode(bytes, kept)) force_->offer(kept.force);
    }
    session_->start(now_seconds());
    chat_times_.clear();
    bind_operation();
    if (sc.role == Role::Host) {
        // who played in the program before this one: waited for while they load
        ready_->expect(ReadySystem::parse_players(env("FL_SESSION_PLAYERS")), now_seconds() + cfg_.get_float("session", "wait_for_players", 180));
        LobbyMode mode = LobbyMode::Skirmish;
        parse_mode(lower(cfg_.get_str("session", "mode", "skirmish")), mode);
        lobby_->set_mode(*session_, mode);
        lobby_->set_versus(*session_, cfg_.get_bool("session", "versus"));
        if (steam_) steam_->announce(mode_word(mode));
        // the host's battle program serves the running battle to players who join late
        if (battle()) {
            std::vector<u8> desc;
            std::string cl = GetCommandLineA(), of = battle_of_command_line(cl);
            if (read_file(std::string(root_) + "\\" + kImagePath, desc)) {
                std::string profile = profile_id(root_);
                size_t a = cl.find(", users\\profiles, ");
                if (a != std::string::npos) profile = cl.substr(a + 18, cl.find(',', a + 18) - (a + 18));
                lobby_->start_battle(*session_, desc, collect_extras(root_, profile, of), of);
            }
        }
    }
    if (battle()) install_battle_hooks();
    FL_INFO("session: %s%s", role.c_str(), sc.role == Role::Client ? (" of " + sc.host_address.str()).c_str() : "");
    return true;
}

void Runtime::close_session()
{
    if (session_) {
        session_->stop();
        session_.reset();
    }
    lobby_ = nullptr;
    ready_ = nullptr;
    reporter_ = nullptr;
    force_ = nullptr;
    picking_ = pick_set_up_ = false;
    pick_note_.clear();
    options_until_ = 0;
    if (operation_) operation_->bind(nullptr);
    sim_.reset();
    both_.reset();
    steam_transport_.reset();
    udp_.reset();
    if (steam_) steam_->announce("");
}

void Runtime::bind_operation()
{
    OperationSystem *ops = session_ ? session_->system<OperationSystem>() : nullptr;
    if (ops) ops->set_access(operation_.get());
    if (operation_) operation_->bind(ops);
}

void Runtime::handoff_clear()
{
    for (const char *v : { "FL_SESSION_ROLE", "FL_SESSION_HOST", "FL_SESSION_PORT", "FL_SESSION_PASSWORD", "FL_SESSION_MODE",
                           "FL_SESSION_VERSUS", "FL_SESSION_FIRST_CONNECT_PATIENCE", "FL_SESSION_PLAYERS", "FL_FORCE" })
        SetEnvironmentVariableA(v, nullptr);
}

// engine hooks only in a multiplayer battle: single player and the menus keep the stock game untouched
void Runtime::install_battle_hooks()
{
    if (battle_hooked_ || !session_) return;
    battle_hooked_ = true;
    orders_.reset(new EngineOrders(db_, *world_, hooks_));
    orders_->bind(session_.get(), session_->system<OrderSystem>());
    orders_->update();
    shots_.reset(new EngineShots(db_, *world_, hooks_));
    shots_->bind(session_.get(), session_->system<ShotSystem>());
    shots_->install();
    hits_.reset(new EngineHits(db_, *world_, hooks_));
    hits_->bind(session_->system<HitSystem>());
    hits_->install();
    damage_.reset(new EngineDamage(db_, *world_, hooks_));
    damage_->bind(session_->system<DamageSystem>());
    damage_->install();
    state_.reset(new EngineState(db_, *world_, hooks_));
    state_->install();
    session_->system<StateSystem>()->set_access(state_->mapped() ? state_.get() : nullptr);
    session_->system<StateSystem>()->settle_seconds = session_->system<SeatSystem>()->settle_seconds = cfg_.get_float("session", "settle_seconds", 12);
    session_->system<HitSystem>()->wait_for_numbers = 10;
    seats_.reset(new EngineSeats(db_, *world_));
    session_->system<SeatSystem>()->set_access(seats_->ok() ? seats_.get() : nullptr);
    poses_.reset(new EnginePoses(db_, *world_, hooks_));
    poses_->install();
    session_->system<PoseSystem>()->set_access(poses_.get());
    sight_.reset(new EngineSight(db_, *world_, hooks_));
    sight_->update();
    session_->system<SightSystem>()->set_access(sight_.get());
    commander_.reset(new EngineCommander(db_, *world_, hooks_));
    commander_->install();
    if (cfg_.get_bool("report", "record", true) && cfg_.get_bool("report", "units", true)) unit_log_.reset(new EngineUnitLog(db_, *world_));
    endgame_.reset(new EngineEndgame(db_, *world_, hooks_));
    endgame_->bind(session_->system<EndgameSystem>());
    endgame_->update();
    session_->system<EndgameSystem>()->set_access(endgame_.get());
    session_->system<EndgameSystem>()->before_end = [this]() { if (menu_) menu_->close_esc_menu(); };     // (the statistics come up over the battle)
    ground_.reset(new EngineGround(db_, *world_, hooks_));
    ground_->update();
    session_->system<GroundSystem>()->set_access(ground_.get());
    objects_.reset(new EngineMapObjects(db_, *world_, hooks_));
    objects_->update();
    session_->system<MapObjectSystem>()->set_access(objects_.get());
    fires_.reset(new EngineFires(db_, *world_, hooks_));
    fires_->update();
    session_->system<FireSystem>()->set_access(fires_.get());
    if (!trenches_) trenches_.reset(new EngineTrenches(db_, *world_, hooks_));
    session_->system<TrenchSystem>()->set_access(trenches_.get());
    statistics_.reset(new EngineStats(db_, *world_, hooks_));
    session_->system<StatsSystem>()->set_access(statistics_.get());
    timer_.reset(new EngineClock(db_, *world_, hooks_));
    timer_->drive = [this](ClockDrive &d) {
        if (!session_ || gamemode_seen_ != (int)Phase::Battle) return false;
        auto *eg = session_->system<EndgameSystem>();
        auto *clock = session_->system<ClockSystem>();
        return (!eg || !eg->over()) && clock && clock->drive(*session_, world_->sim_time(), d);
    };
    timer_->wish = [this](bool pause, float speed) {
        auto *clock = session_ ? session_->system<ClockSystem>() : nullptr;
        if (!clock) return;
        PlayerWishMsg w;
        w.want_pause = pause;
        w.want_speed = speed;
        clock->set_local_wish(w);
    };
}

// The game starts a program. The host's menu starting a battle: the battle goes to every player in the menu first, and
// the host's battle program starts once they all have it (or after [session] launch_wait seconds).
// No battle starts while a player's game is not in the lobby. The Skirmish screen's start is held before it gets here
// (EngineMenu::hold_skirmish), the operation's map and the Missions screen take no clicks; one that comes through all the
// same (a key) is only seen here, where the game stands still: it waits launch_wait seconds for it, then goes back to the lobby instead.
std::string Runtime::on_program_start(const char *cl)
{
    if (battle()) {
        // A player's battle that belongs to an operation ends by starting that operation's map - but it is the host's
        // operation, not his: back to the menus instead, where he finds the host again (MiusPlayer).
        if (!session_ || !session_->is_client() || !strstr(cl, "opgame.progpack")) return "";
        FL_INFO("lobby: the battle is over - back to the menus, and from there to the host's map");
        return "\"" + std::string(root_) + "\\starter_x64.exe\"";
    }
    if (!session_ || !session_->is_host() || !lobby_ || !strstr(cl, "tacgame.progpack")) return "";
    auto *ops = session_->system<OperationSystem>();
    const double wait = cfg_.get_float("session", "launch_wait", 30);
    // a battle that comes straight out of an operation's turn, before its command tags went back
    const bool from_turn = lobby_->state().mode == LobbyMode::Operation && ops->tags_pending();
    auto blocker = [&]() { return ready_->start_blocker(*session_); };
    if (!blocker().empty()) {
        FL_INFO("lobby: the host starts a battle - %s", blocker().c_str());
        lobby_->set_place(*session_, "The host starts the battle once every game is in the lobby");
        ops->set_paused(true);
        for (double until = now_seconds() + wait; !blocker().empty() && now_seconds() < until; Sleep(5)) session_->update(now_seconds());
        ops->set_paused(false);
        std::string who = blocker();
        if (!who.empty()) return back_to_lobby("The battle did not start. " + who);
    }
    std::string line = cl;
    size_t a = line.find("tacgame.progpack,");
    std::string rest = a == std::string::npos ? "" : line.substr(a + 17);
    std::vector<std::string> items;
    for (size_t s = 0;;) {
        size_t c = rest.find(',', s);
        std::string item = rest.substr(s, c == std::string::npos ? std::string::npos : c - s);
        while (!item.empty() && (item.front() == ' ' || item.front() == '"')) item.erase(0, 1);
        while (!item.empty() && (item.back() == ' ' || item.back() == '"')) item.pop_back();
        items.push_back(item);
        if (c == std::string::npos) break;
        s = c + 1;
    }
    const bool operation = lobby_->state().mode == LobbyMode::Operation;
    if (from_turn) {
        // the battle came before the turn's command tags went back: the map program after it does it
        SetEnvironmentVariableA("FL_OP_STAGE", std::to_string((int)OpCarry::FixTags).c_str());
        FL_INFO("operation: the battle starts before the command tags are back - they go back on the map after it");
    }
    std::vector<u8> desc;
    if (items.empty() || items[0].find("..") != std::string::npos || !read_file(std::string(root_) + "\\" + items[0], desc)) {
        FL_WARN("lobby: the battle's description could not be read - the other players are not sent it");
        return "";
    }
    std::string of = battle_of_command_line(line), profile = items.size() > 2 ? items[2] : profile_id(root_);
    ExtrasPack extras = collect_extras(root_, profile, of);
    // an operation's battle made while both sides were player-led (the turn being carried out): the host would command
    // the other player's units too. Put right before this game's battle program reads it and the players are sent it.
    if (operation) {
        std::vector<u8> own = desc;
        u32 squads = BattleFile::opponent_not_user(own);
        if (squads && write_file(std::string(root_) + "\\" + items[0], own)) {
            desc.swap(own);
            FL_INFO("operation: %u squads of the other side were still under the host's command in the battle - put right", squads);
        } else if (squads) {
            FL_WARN("operation: the battle could not be put right - the host can command %u squads of the other side", squads);
        }
    }
    // a mission that does not give a player the side he asked for is turned round before this game's battle program reads it
    // (the players get this one: versus, turned again on their side). A skirmish never is: the host picked its sides on the
    // Skirmish screen, and his squads with them - turned round, he got the other side and squads he had not picked.
    if (lobby_->state().mode == LobbyMode::Mission && !operation && lobby_->side_wish()) {
        BattleFile set;
        u32 want = lobby_->side_wish();
        bool versus = lobby_->state().versus;
        if (set.parse(desc) && turn_for_side(versus, set.user_side, set.enemy_side, want)) {
            std::vector<u8> turned = desc;
            if (BattleFile::mirror(turned) && write_file(std::string(root_) + "\\" + items[0], turned)) {
                desc.swap(turned);
                FL_INFO("lobby: %s asked to play %s - the battle is turned round: the host plays %s",
                        session_->player_name(lobby_->side_asker()).c_str(), side_title(want),
                        side_title(versus ? set.user_side == want ? set.enemy_side : set.user_side : want));
            } else {
                FL_WARN("lobby: the battle could not be turned round for the side %s asked for - it is played as set up",
                        session_->player_name(lobby_->side_asker()).c_str());
            }
        }
    }
    {
        BattleFile bf;
        std::string said = bf.parse(desc) ? battle_line(bf.user_side, bf.enemy_side) : battle_line(0, 0);
        lobby_->set_place(*session_, said);
        hub_.battle_starting(said);
    }
    const int refused_before = lobby_->refused();
    lobby_->start_battle(*session_, desc, extras, of);
    const int sent = (int)lobby_->waiting_for().size();
    // (inside the game's start of a program: only the network and the lobby work now - no operation saves or reloads)
    ops->set_paused(true);
    double until = now_seconds() + wait;
    while (!lobby_->waiting_for().empty() && now_seconds() < until) {
        session_->update(now_seconds());
        Sleep(5);
    }
    ops->set_paused(false);
    for (int slot : lobby_->waiting_for()) FL_WARN("lobby: %s did not get the battle in time", session_->player_name(slot).c_str());
    session_->update(now_seconds());
    if (sent > 0 && lobby_->refused() - refused_before >= sent)
        return back_to_lobby(sent == 1 ? "The battle did not start: the other player's game could not prepare it."
                                       : "The battle did not start: no other player's game could prepare it.");
    save_players();
    SetEnvironmentVariableA("FL_SESSION_ROLE", "host");          // the battle program hosts too
    if (operation) {
        // the map after this battle is another state of the operation: the other player is given it anew
        ops->turn_ran();
        SetEnvironmentVariableA("FL_OP_EPOCH", std::to_string(ops->epoch()).c_str());
    }
    return "";
}

// Instead of the battle program: the menus again, hosting as before, with the lobby up and the reason in it.
std::string Runtime::back_to_lobby(const std::string &why)
{
    FL_WARN("lobby: %s - back to the lobby", why.c_str());
    save_players();
    SetEnvironmentVariableA("FL_SESSION_ROLE", "host");
    SetEnvironmentVariableA("FL_FROM_BATTLE", "1");
    SetEnvironmentVariableA("FL_LOBBY_NOTE", why.c_str());
    return "\"" + std::string(root_) + "\\starter_x64.exe\"";
}

std::string Runtime::start_blocker() const
{
    return !battle() && session_ && session_->is_host() && ready_ ? ready_->start_blocker(*session_) : std::string();
}

void Runtime::save_players()
{
    if (!session_ || !session_->is_host() || !ready_) return;
    std::string now = ready_->players_text(*session_);
    if (now != env("FL_SESSION_PLAYERS")) SetEnvironmentVariableA("FL_SESSION_PLAYERS", now.empty() ? nullptr : now.c_str());
}

// ---------------------------------------------------------------- the overlay's actions
void Runtime::host(LobbyMode mode, u16 port, const std::string &password)
{
    close_session();
    SetEnvironmentVariableA("FL_SESSION_PLAYERS", nullptr);      // a new game: nobody to wait for yet
    SetEnvironmentVariableA("FL_SESSION_ROLE", "host");
    SetEnvironmentVariableA("FL_SESSION_PORT", std::to_string(port).c_str());
    SetEnvironmentVariableA("FL_SESSION_PASSWORD", password.empty() ? nullptr : password.c_str());
    SetEnvironmentVariableA("FL_SESSION_MODE", mode_word(mode));
    SetEnvironmentVariableA("FL_SESSION_VERSUS", mode == LobbyMode::Operation ? "1" : "0");
    if (!open_session()) handoff_clear();
}

void Runtime::join(const std::string &address, const std::string &password)
{
    close_session();
    SetEnvironmentVariableA("FL_SESSION_ROLE", "client");
    SetEnvironmentVariableA("FL_SESSION_HOST", address.c_str());
    SetEnvironmentVariableA("FL_SESSION_PASSWORD", password.empty() ? nullptr : password.c_str());
    if (!open_session()) { handoff_clear(); return; }
    // (after this program's own session: a wrong address must not look like "connecting" for minutes here, but a battle
    // program started later waits for the host's to come up)
    SetEnvironmentVariableA("FL_SESSION_FIRST_CONNECT_PATIENCE", "240");
    if (address.compare(0, 6, "steam:")) remember_host(address);
}

void Runtime::remember_host(const std::string &address)
{
    last_address_ = address;
    write_file(std::string(root_) + "\\users\\frontlink_last_host.txt", std::vector<u8>(address.begin(), address.end()));
    for (size_t i = recent_.size(); i-- > 0;) if (recent_[i] == address) recent_.erase(recent_.begin() + i);
    recent_.insert(recent_.begin(), address);
    if (recent_.size() > 8) recent_.resize(8);
    std::string all;
    for (auto &a : recent_) all += a + "\n";
    write_file(std::string(root_) + "\\users\\frontlink_recent_hosts.txt", std::vector<u8>(all.begin(), all.end()));
}

void Runtime::find_games(double now)
{
    if (ui_.screen() != Ui::Join || battle()) {
        probe_.reset();
        probe_udp_.reset();
        return;
    }
    if (!probe_) {
        probe_udp_.reset(new UdpTransport());
        if (!probe_udp_->open(0)) { probe_udp_.reset(); return; }
        if (!probe_udp_->allow_broadcast()) FL_WARN("lobby: no broadcast - games on this network are not looked for");
        probe_.reset(new HostProbe(probe_udp_.get()));
        probe_at_ = -10;
    }
    probe_->update(now);
    if (now - probe_at_ < 2) return;
    probe_at_ = now;
    probe_->forget_older(now, 7);
    probe_->ask_lan(kDefaultPort, 4, now);
    for (auto &r : recent_) {
        Address a;
        // (numbers only: a name would be looked up here, every 2 s, on the game's frame)
        bool numeric = r.find_first_not_of("0123456789.:") == std::string::npos;
        if (numeric && Address::parse(r.c_str(), kDefaultPort, a)) probe_->ask(a, now);
    }
}

void Runtime::kick(int slot)
{
    if (session_ && session_->server()) {
        FL_INFO("lobby: %s kicked", session_->player_name(slot).c_str());
        session_->server()->kick(slot);
    }
}

void Runtime::ban(int slot) { if (session_ && session_->server()) session_->server()->ban(slot); }

void Runtime::set_locked(bool locked)
{
    if (!session_ || !session_->server()) return;
    session_->server()->set_locked(locked);
    FL_INFO("lobby: %s", locked ? "closed to new players" : "open to new players");
}

void Runtime::steam_invite() { if (steam_) steam_->invite(); }

// ---------------------------------------------------------------- problem reports

static const char kCrashSent[] = "\\out\\frontlink_crash_sent.txt";     // the crash files a host has had, or the player kept: a name a line

ReportSystem::Share Runtime::report_share() const
{
    std::vector<u8> text;
    std::string s = lower(cfg_.get_str("report", "share", "ask"));
    if (read_file(std::string(root_) + "\\users\\frontlink_report_share.txt", text, 16)) s = lower(trim(std::string(text.begin(), text.end())));
    return s == "yes" || s == "always" ? ReportSystem::Share::Yes : s == "no" || s == "never" ? ReportSystem::Share::No : ReportSystem::Share::Ask;
}

void Runtime::setup_reporter()
{
    reporter_->share = report_share();
    reporter_->version = FL_VERSION;
    reporter_->game_build = db_.build();
    reporter_->mode = cfg_.get_str("session", "mode", "skirmish");
    reporter_->seconds = cfg_.get_float("report", "minutes", 10) * 60;
    reporter_->on_report = [this](Report &r) { save_report(r); };
    reporter_->battle_before = [this] { return battle_before(); };
    // an earlier crash of this game: its dump and recording go to the host of the game joined now (the player is asked)
    reporter_->crash_files = [this] { return crash_unsent(); };
    reporter_->crash_read = [this](const std::string &name, std::vector<u8> &data) {
        return read_file(std::string(root_) + "\\out\\" + name, data, ReportSystem::kMaxCrashFile);
    };
    reporter_->crash_done = [this](const std::string &name) {
        HANDLE h = CreateFileA((std::string(root_) + kCrashSent).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
        const std::string line = name + "\n";
        DWORD w;
        WriteFile(h, line.data(), (DWORD)line.size(), &w, nullptr);
        CloseHandle(h);
    };
    reporter_->on_crash_file = [this](int, const std::string &name, std::vector<u8> &data) {
        const std::string dir = std::string(root_) + "\\out\\frontlink_reports";
        CreateDirectoryA(dir.c_str(), nullptr);
        if (!write_file(dir + "\\" + name, data)) FL_WARN("report: %s could not be written to out\\frontlink_reports", name.c_str());
        prune_crash_dumps(dir, 20);
    };
}

// The dumps in out\ are the newest 5 (crash_dump.h); of those, the two newest crashes of the last two weeks, each file
// that is not named in the list of what went already. A recording goes before its dump: it is the smaller one.
std::vector<std::string> Runtime::crash_unsent()
{
    const std::string out = std::string(root_) + "\\out";
    std::vector<u8> text;
    read_file(std::string(root_) + kCrashSent, text, 1u << 20);
    const std::string sent = "\n" + std::string(text.begin(), text.end());
    struct Found { u64 t; std::string name; };
    std::vector<Found> found;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const u64 now = (u64)ft.dwHighDateTime << 32 | ft.dwLowDateTime, two_weeks = 14ull * 24 * 3600 * 10000000ull;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((out + "\\frontlink_crash_*.dmp").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return {};
    do {
        const u64 t = (u64)fd.ftLastWriteTime.dwHighDateTime << 32 | fd.ftLastWriteTime.dwLowDateTime;
        if (t + two_weeks >= now) found.push_back({ t, fd.cFileName });
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(found.begin(), found.end(), [](const Found &a, const Found &b) { return a.t > b.t; });
    std::vector<std::string> names;
    for (size_t i = 0; i < found.size() && i < 2; i++) {
        const std::string beside = crash_log_path(found[i].name);
        if (sent.find("\n" + beside + "\n") == std::string::npos && GetFileAttributesA((out + "\\" + beside).c_str()) != INVALID_FILE_ATTRIBUTES)
            names.push_back(beside);
        if (sent.find("\n" + found[i].name + "\n") == std::string::npos) names.push_back(found[i].name);
    }
    return names;
}

static const char kBattleRecording[] = "\\out\\frontlink_last_battle.log";

// the PC's clock, in seconds, when this program's own was 0
static double clock_zero()
{
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    return (double)((u64)f.dwHighDateTime << 32 | f.dwLowDateTime) / 1e7 - now_seconds();
}

void Runtime::keep_battle_recording()
{
    if (!battle() || recording_kept_ || !prepared_ok_ || !cfg_.get_bool("report", "record", true)) return;
    recording_kept_ = true;
    const std::string text = clean_log(take_whole_recording(now_seconds(), cfg_.get_float("report", "minutes", 10) * 60, 1536u << 10, 3u << 20));
    const std::string file = recording_to_keep(text, clock_zero());
    if (!write_file(std::string(root_) + kBattleRecording, std::vector<u8>(file.begin(), file.end()))) FL_WARN("report: the battle's recording could not be kept");
}

std::string Runtime::battle_before()
{
    std::vector<u8> file;
    if (battle() || !read_file(std::string(root_) + kBattleRecording, file, 16u << 20)) return "";
    return recording_kept(std::string(file.begin(), file.end()), clock_zero(), now_seconds(), 30 * 60);
}

void Runtime::save_report(Report &r)
{
    std::vector<u8> zip = report_zip(r);
    std::string dir = std::string(root_) + "\\out\\frontlink_reports";
    CreateDirectoryA(dir.c_str(), nullptr);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char name[96];
    sprintf_s(name, "frontlink_report_%04d%02d%02d_%02d%02d%02d_%u.zip", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, r.id);
    std::string path = dir + "\\" + name;
    bool saved = write_file(path, zip);
    FL_INFO("report %u: %s %s (%u KB)", r.id, saved ? "saved as" : "could not be written to", path.c_str(), (unsigned)(zip.size() / 1024));
    std::string url = cfg_.get_str("report", "upload_url");
    if (!url.empty() && cfg_.get_bool("report", "upload", true)) {
        upload_.start(url, FL_VERSION, zip);
        report_status_ = "Sending the report to the developer...";
    } else {
        report_status_ = saved ? std::string("Report saved: out\\frontlink_reports\\") + name + " - attach it to an issue on GitHub (caseblau/FrontLink)"
                               : "The report could not be saved in out\\frontlink_reports";
    }
    report_status_at_ = now_seconds();
}

void Runtime::report(const std::string &note)
{
    if (session_ && reporter_) {
        reporter_->report(*session_, note);
        return;
    }
    // no game running: this game's own recording alone
    Report r;
    r.id = ++offline_reports_;
    r.note = note;
    r.by = cfg_.get_str("player", "name", "player");
    SYSTEMTIME t;
    GetSystemTime(&t);
    char c[32];
    sprintf_s(c, "%04d-%02d-%02d %02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    r.created = c;
    r.host_time = now_seconds();
    r.game_build = db_.build();
    r.frontlink = FL_VERSION;
    r.mode = "no multiplayer game";
    ReportPart p;
    p.who = r.by;
    p.version = FL_VERSION;
    p.status = "sent";
    p.text = clean_log(battle_before() + take_whole_recording(now_seconds(), cfg_.get_float("report", "minutes", 10) * 60, 1536u << 10, 3u << 20));
    r.parts.push_back(p);
    FL_WARN("report %u: \"%s\" (no multiplayer game: this game's recording alone)", r.id, note.c_str());
    save_report(r);
}

void Runtime::report_answer(bool send, bool always)
{
    if (always) {
        std::string yes = "yes";
        write_file(std::string(root_) + "\\users\\frontlink_report_share.txt", std::vector<u8>(yes.begin(), yes.end()));
        if (reporter_) reporter_->share = ReportSystem::Share::Yes;
    }
    if (session_ && reporter_) reporter_->answer(*session_, send);
}

void Runtime::copy_text(const std::string &s)
{
    if (s.empty() || !OpenClipboard(nullptr)) return;
    EmptyClipboard();
    if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, s.size() + 1)) {
        memcpy(GlobalLock(g), s.c_str(), s.size() + 1);
        GlobalUnlock(g);
        if (!SetClipboardData(CF_TEXT, g)) GlobalFree(g);
    }
    CloseClipboard();
}

void Runtime::leave()
{
    close_session();
    handoff_clear();
    error_.clear();
    FL_INFO("session: left");
}

void Runtime::set_ready(bool ready) { if (session_ && lobby_) lobby_->set_ready(*session_, ready); }

// The side this player asks for in a skirmish or a mission: kept for the rest of this game run (the environment goes on to the
// battle program and back to the menus with it; [player] side in frontlink.ini sets it from the start).
void Runtime::next_side()
{
    if (!session_ || !lobby_ || !session_->is_client()) return;
    u32 now = lobby_->side(), next = now == 0 ? kSideGermans : now == kSideGermans ? kSideSoviets : 0;
    lobby_->set_side(*session_, next);
    cfg_.set("player", "side", side_word(next));
    SetEnvironmentVariableA("FL_PLAYER_SIDE", side_word(next));
    FL_INFO("lobby: this player asks to play %s", next ? side_title(next) : "the side as set up");
}

void Runtime::set_versus(bool versus)
{
    if (!session_ || !lobby_) return;
    lobby_->set_versus(*session_, versus);
    SetEnvironmentVariableA("FL_SESSION_VERSUS", versus ? "1" : "0");
}

void Runtime::set_mode(LobbyMode mode)
{
    if (!session_ || !lobby_) return;
    lobby_->set_mode(*session_, mode);
    SetEnvironmentVariableA("FL_SESSION_MODE", mode_word(mode));
    if (steam_ && session_->is_host()) steam_->announce(mode_word(mode));
}

void Runtime::say(const std::string &text) { if (session_) session_->system<ChatSystem>()->say(*session_, text); }

// Host: a skirmish option clicked in the lobby. Kept for the rest of the game run (the environment) and in frontlink.ini's
// [skirmish] for this run's programs; applied as CHOOSE THE BATTLE opens the Skirmish screen.
void Runtime::next_skirmish_option(int which)
{
    if (!session_ || !session_->is_host() || which < 0 || which > 2) return;
    next_option(skirmish_, (SkirmishOption)which);
    std::string size = skirmish_.size >= 0 ? std::to_string(skirmish_.size + 1) : "", hour = skirmish_.hour >= 0 ? std::to_string(skirmish_.hour) : "";
    cfg_.set("skirmish", "side", side_word(skirmish_.own_side));
    cfg_.set("skirmish", "size", size);
    cfg_.set("skirmish", "hour", hour);
    SetEnvironmentVariableA("FL_SKIRMISH_SIDE", side_word(skirmish_.own_side));
    SetEnvironmentVariableA("FL_SKIRMISH_SIZE", size.c_str());
    SetEnvironmentVariableA("FL_SKIRMISH_HOUR", hour.c_str());
}

// The host's skirmish options into the profile's Skirmish setup, for the screen to read as it opens.
static void write_skirmish_choice(const std::string &root, const SkirmishChoice &c)
{
    if (!c.any()) return;
    std::string path = root + "\\users\\profiles\\" + profile_id(root) + "\\ccombat.cfgpack", what;
    std::vector<u8> f;
    if (!read_file(path, f, 1 << 20)) {
        FL_WARN("lobby: the profile's Skirmish setup (%s) could not be read - the screen opens as it was", path.c_str());
        return;
    }
    if (!apply_choice(f, c, &what) || !write_file(path, f)) {
        FL_WARN("lobby: the lobby's skirmish options could not be put into the profile's Skirmish setup");
        return;
    }
    FL_INFO("lobby: the Skirmish screen opens with the lobby's options: %s", what.c_str());
}

// Player: his own Skirmish screen, set to the host's battle, to pick his squads on.
void Runtime::choose_force()
{
    if (!session_ || !session_->is_client() || !force_ || !menu_ || !squads_ || battle() || !force_->host_says().open) return;
    std::string why;
    if (!menu_->open_setup(LobbyMode::Skirmish, why)) {
        error_ = why;
        FL_INFO("force: the Skirmish screen could not be opened - %s", why.c_str());
        ui_.open(view_);
        return;
    }
    error_.clear();
    pick_note_.clear();
    picking_ = true;
    pick_set_up_ = false;
    picking_since_ = now_seconds();
    next_force_ = 0;
}

// Start pressed on a player's Skirmish screen while the host sets up a versus skirmish: not a battle of his own.
bool Runtime::take_force()
{
    if (battle() || !session_ || !session_->is_client() || !session_->connected() || !force_ || !squads_ || !squads_->ok()) return false;
    const ForceBattleMsg &host = force_->host_says();
    if (!host.open) return false;
    picking_ = true;
    picking_since_ = now_seconds();
    bool changed = false;
    if (!squads_->set_up(host.battle, changed)) {
        pick_note_ = "This game does not have the sides of the host's battle";
        return true;
    }
    pick_set_up_ = true;
    if (changed) {
        pick_note_ = "The screen was not set to the host's battle. It is now: check your squads and press Start again";
        return true;
    }
    Force f;
    if (!squads_->capture(host.battle, f) || f.picks.empty()) {
        pick_note_ = "No squads are picked yet: pick at least one, then press Start";
        return true;
    }
    force_->offer(f);
    ForceMsg keep;
    keep.force = f;
    if (write_file(std::string(root_) + "\\users\\frontlink_force.bin", encode(keep))) SetEnvironmentVariableA("FL_FORCE", "1");
    FL_INFO("force: picked for the host's battle: %s", force_label(f).c_str());
    picking_ = false;
    pick_note_.clear();
    ui_.open(view_);
    return true;
}

void Runtime::follow_force(double now)
{
    if (battle() || !session_ || !force_ || !lobby_ || !squads_ || !menu_) return;
    squads_->update();
    if (session_->is_host()) {
        if (options_until_ > 0 && (now > options_until_ || squads_->apply(skirmish_))) options_until_ = 0;
        // the battle being set up: from the Skirmish screen while it is up, else from the profile it opens with
        if (now < next_force_) return;
        next_force_ = now + 1;
        ForceBattle b;
        bool open = squads_->ok() && lobby_->state().versus && lobby_->state().mode == LobbyMode::Skirmish;
        if (open && !squads_->on_screen(b)) {
            std::vector<u8> setup;
            open = read_file(std::string(root_) + "\\users\\profiles\\" + profile_id(root_) + "\\ccombat.cfgpack", setup, 1 << 20) &&
                   force_battle(setup, skirmish_, b);
        }
        force_->set_battle(open, b);
        return;
    }
    if (!picking_ || now < next_force_) return;
    next_force_ = now + 0.25;
    const ForceBattleMsg &host = force_->host_says();
    const bool there = setup_screen(menu_->state()) == SetupScreen::Skirmish;
    if (!host.open || (!there && now - picking_since_ > 2)) {          // the host does something else, or he left the screen
        picking_ = false;
        pick_note_.clear();
        if (!there) ui_.open(view_);
        return;
    }
    bool changed = false;
    if (!there) return;
    if (!squads_->set_up(host.battle, changed)) {
        pick_note_ = "This game does not have the sides of the host's battle";
    } else if (changed) {
        if (pick_set_up_) pick_note_ = "The screen is back on the host's battle (its sides, date and size are the host's choice)";
        pick_set_up_ = true;
        FL_INFO("force: the Skirmish screen is set to the host's battle: %s against %s, size %u of 4", side_title(host.battle.side),
                side_title(host.battle.enemy), host.battle.size + 1);
    }
    if (!changed) pick_set_up_ = true;
}

void Runtime::choose_battle(LobbyMode mode)
{
    if (!session_ || !session_->is_host() || !menu_ || battle()) return;
    if (mode == LobbyMode::Skirmish && menu_->state().screen != 0x11) {
        write_skirmish_choice(root_, skirmish_);
        options_until_ = skirmish_.any() ? now_seconds() + 5 : 0;
    }
    std::string why;
    if (menu_->open_setup(mode, why)) error_.clear();
    else {
        error_ = why;
        FL_INFO("lobby: CHOOSE THE BATTLE - %s", why.c_str());
        ui_.open(view_);                        // (it closed for the screen): the reason shows in the lobby
    }
}

// A joining game's battle is the host's: when he has left it (closed his game, or gone back to the menus) or has not come
// back in wait_for_lost seconds, this game goes back to the menus too, as MiusPlayer does - and finds the host from there.
// Not from a battle that is over: its player leaves it himself, from the statistics.
void Runtime::leave_lost_battle(double now)
{
    if (!battle() || exit_at_ >= 0 || !session_ || !session_->client() || !lobby_) return;
    auto *eg = session_->system<EndgameSystem>();
    auto *clock = session_->system<ClockSystem>();
    const bool here = session_->connected();
    // (a player may be in his battle program while the host's menu program still sends the battle to the others: that one
    // closing is not the host leaving)
    if (here && session_->authority().phase != Phase::Menu) host_fought_ = true;
    double since = 0;
    bool closed = false;
    const char *why = nullptr;
    if ((eg && eg->over()) || gamemode_seen_ == 3) why = nullptr;
    else if (here) {
        if (lobby_->heard() && !lobby_->state().in_battle) why = "The host has left the battle.";
    } else if (session_->client()->state() == ClientState::Rejected) {
        why = "The host refused this game's return to the battle.";
    } else if (session_->lost(since, closed) && host_fought_) {
        if (closed) why = "The host has left the battle.";
        else if (clock && now - since >= clock->wait_for_lost) why = "The connection to the host did not come back.";
    }
    if (!why) { host_gone_at_ = -1; return; }
    if (host_gone_at_ < 0) host_gone_at_ = now;
    if (now - host_gone_at_ < 4) return;
    host_gone_at_ = now + 30;                            // (should the menus not start: tried again later)
    FL_INFO("lobby: %s Back to the menus", why);
    SetEnvironmentVariableA("FL_LOBBY_NOTE", why);
    SetEnvironmentVariableA("FL_FROM_BATTLE", "1");
    if (start_program(root_, "")) exit_at_ = now + 1;
}

// Without this the engine gives an inactive window only a reduced frame: a player who switched to another program held the
// battle up for everyone (MiusPlayer).
void Runtime::keep_running(double now)
{
    const bool want = session_ != nullptr;
    if (want == runs_unfocused_ || now < next_focus_try_ || !world_ || !world_->objman()) return;
    next_focus_try_ = now + 1;
    if (!db_.has_field("loader.lost_focus") || !db_.has_field("window.slot_lost_focus")) return;
    Object *loader = engine::find_object(world_->objman(), "i_loader", "loader");
    Object *window = engine::find_object(world_->objman(), "i_window", "window");
    const size_t slot = db_.field("window.slot_lost_focus");
    char *setting = loader ? (char *)loader + db_.field("loader.lost_focus") : nullptr;
    if (!setting || !window || !engine::readable(setting, 1) || !engine::readable(window->vtbl, (slot + 1) * sizeof(void *))) return;
    const u8 *base = (const u8 *)GetModuleHandleA("base_main.codelib"), *fn = (const u8 *)window->vtbl[slot];
    size_t size = 0;
    if (!engine::module_range(base, size) || fn < base || fn >= base + size) return;
    if (want) lost_focus_was_ = *setting;
    *setting = want ? 1 : lost_focus_was_;
    ((void (*)(Object *, char))fn)(window, *setting);
    runs_unfocused_ = want;
    FL_INFO("focus: the game %s", want ? "works on when another window is in front" : "treats a lost focus as the player has it set again");
}

// Each frame in the menu program: the screen the host is on becomes the lobby's game type and what every player's lobby
// says; leaving it for the main menu (or coming back from a battle) brings the lobby up.
void Runtime::follow_setup()
{
    if (battle() || !session_ || !lobby_ || !menu_) return;
    SetupHub::Out o = hub_.update(menu_->state(), session_->is_host(), ui_.screen() != Ui::None, lobby_->state().mode);
    if (o.set_mode) {
        FL_INFO("lobby: the host is on the game's %s screen - the game type follows", mode_word(o.mode));
        set_mode(o.mode);
    }
    if (o.set_place) lobby_->set_place(*session_, o.place);
    if (o.open_lobby) ui_.open(view_);
}

void Runtime::toggle_truce()
{
    auto *eg = session_ ? session_->system<EndgameSystem>() : nullptr;
    if (eg && eg->truce_state(*session_)) eg->word(!eg->my_word());
}

void Runtime::panel_docked(bool docked)
{
    std::string s = docked ? "docked" : "shown";
    write_file(std::string(root_) + "\\users\\frontlink_panel.txt", std::vector<u8>(s.begin(), s.end()));
}

// ---------------------------------------------------------------- an unsupported build

void Runtime::title_unsupported()
{
    double now = now_seconds();
    if (now < next_title_) return;
    next_title_ = now + 2;
    HWND w = (HWND)find_game_window();
    if (!w) return;
    char cur[512] = {};
    GetWindowTextA(w, cur, sizeof cur);
    std::string want = unsupported_title(cur, update_.notice(), false, off_reason_);
    if (want == cur) return;
    SetWindowTextA(w, want.c_str());
    if (title_set_.empty()) FL_INFO("window title: %s", want.c_str());
    title_set_ = want;
}

// ---------------------------------------------------------------- every frame
void Runtime::build_view(double now)
{
    UiView v;
    v.battle_program = battle();
    v.on_main_menu = !battle() && menu_ && menu_->on_main_menu();
    if (!battle() && session_ && session_->is_host() && menu_) {
        static const char *const kWhat[3] = { "Setting up a skirmish for the lobby", "Choosing a custom mission for the lobby",
                                              "Choosing an operation for the lobby" };
        v.can_choose = menu_->can_open_setup();
        LobbyMode m;
        if (hub_.setting_up() && setup_mode(hub_.screen(), m)) v.setup_banner = kWhat[(int)m % 3];
        if (!start_wait_.empty())
            v.setup_wait = menu_->start_asked() ? "Start pressed: the battle begins once every game is here. " + start_wait_
                                                : (hold_missions_ ? "You can pick a mission once every player's game is here. "
                                                                  : "The battle cannot start yet. ") + start_wait_;
    }
    if (picking_) {
        v.setup_banner = "Picking your squads";
        v.setup_wait = !pick_note_.empty() ? pick_note_ : "Pick your squads for the host's battle, then press Start here: that sends them to the host";
    }
    v.steam = steam_ != nullptr;
    if (steam_ && ui_.screen() == Ui::Join) v.steam_hosts = steam_->hosts();
    v.last_address = last_address_;
    if (probe_) {
        u32 build = fnv32(db_.build().data(), db_.build().size());
        std::vector<bool> used(probe_->found().size(), false);
        for (auto &r : recent_) {            // the hosts joined before, answering or not
            const HostProbe::Found *f = nullptr;
            Address a;
            if (r.find_first_not_of("0123456789.:") == std::string::npos && Address::parse(r.c_str(), kDefaultPort, a))
                for (size_t i = 0; i < probe_->found().size(); i++)
                    if (probe_->found()[i].addr == a) { f = &probe_->found()[i]; used[i] = true; }
            v.games.push_back(describe_game(r, f ? &f->info : nullptr, f ? f->ping_ms : -1, f && f->lan, build));
        }
        for (size_t i = 0; i < probe_->found().size(); i++)       // and this network's others
            if (!used[i]) {
                const HostProbe::Found &f = probe_->found()[i];
                v.games.push_back(describe_game(f.addr.str(), &f.info, f.ping_ms, f.lan, build));
            }
    }
    v.error = error_;
    v.fps = fps_;
    // problem reports: the host's question, then what became of a report (this game's, the session's, the upload's)
    std::string up = upload_.status();
    if (!up.empty() && up != upload_shown_) {
        upload_shown_ = up;
        report_status_ = up.compare(0, 4, "sent") ? "The report could not be sent (" + up + ") - it is saved in out\\frontlink_reports"
                                                   : "Report " + up + " to the developer - thank you";
        report_status_at_ = now;
    }
    if (reporter_) {
        reporter_->fps = (float)fps_;
        v.report_ask = reporter_->pending_from();
        v.report_crash = reporter_->crash_pending();
        v.report_status = reporter_->status(now);
    }
    if (now - report_status_at_ < 15) v.report_status = report_status_;
    if (!battle()) v.status = update_.notice();      // (until something of a session has more to say)
    if (!session_) { view_ = v; return; }
    Session &s = *session_;
    v.role = s.is_host() ? UiView::Host : UiView::Client;
    v.connected = s.connected();
    if (s.client()) {
        ClientState cs = s.client()->state();
        v.connecting = cs == ClientState::Requesting || cs == ClientState::Responding;
        if (Connection *c = s.connection(kHostSlot)) v.latency_ms = (int)(c->stats().rtt * 1000);
    }
    if (lobby_) {
        const LobbyMsg &ls = lobby_->state();
        v.mode = ls.mode;
        v.versus = ls.versus;
        v.host_in_battle = ls.in_battle;
        v.place = ls.place;
        v.me_ready = lobby_->ready(s.local_slot());
        v.receiving = lobby_->receiving(s);
        if (ls.mode == LobbyMode::Skirmish && !battle() && s.is_host()) {
            v.sk_side = option_label(skirmish_, SkirmishOption::Side);
            v.sk_size = option_label(skirmish_, SkirmishOption::Size);
            v.sk_hour = option_label(skirmish_, SkirmishOption::Hour);
        }
        if (ls.mode != LobbyMode::Operation && !battle()) {
            if (s.is_client()) {
                u32 mine = lobby_->side();
                v.my_side = side_title(mine);
                v.side_note = !mine ? "the side the host's battle gives you"
                            : ls.mode == LobbyMode::Skirmish ? std::string("the host sees it: he picks the sides on his Skirmish screen")
                            : ls.versus ? std::string("the host plays the other side") : std::string("everyone plays it: together");
            } else if (lobby_->side_asker() != kNoSlot) {
                u32 want = lobby_->side_wish();
                v.side_note = s.player_name(lobby_->side_asker()) + " asks to play " + side_title(want) +
                              (ls.mode == LobbyMode::Skirmish ? std::string(" - the sides are yours to pick: nothing is changed for it")
                               : std::string(ls.versus ? ": you play the other side" : ": everyone plays it") +
                                     " (your battle is turned round as it starts, if need be)");
            }
        }
        if (force_ && squads_ && squads_->ok() && !battle() && ls.mode == LobbyMode::Skirmish && ls.versus) {
            if (s.is_client()) {
                const ForceBattleMsg &host = force_->host_says();
                const bool mine = !force_->mine().picks.empty();
                v.can_pick = host.open && v.connected && menu_ && menu_->can_open_setup();
                v.force_line = mine ? force_label(force_->mine()) : "The game picks them at random";
                v.force_note = !host.open ? "The host has not set the battle up yet"
                             : !host.taken && !host.why.empty() ? "Pick again: " + host.why
                             : host.taken ? "The host has " + (host.taken < force_->mine().picks.size() ? std::to_string(host.taken) + " of them" : std::string("them")) +
                                                (host.why.empty() ? "" : " - " + host.why)
                                          : std::string("You command the ") + side_title(host.battle.side) + ", up to " + std::to_string(force_slots(host.battle.size)) + " squads";
            } else {
                for (int slot : s.remote_slots()) {
                    const Force *f = force_->of(slot);
                    std::string why, name = s.player_name(slot);
                    v.force_note += (v.force_note.empty() ? "" : ". ") +
                                    (!f ? name + " has not picked: the game picks at random"
                                     : force_fits(*f, force_->battle(), why) ? name + " picked " + force_label(*f) + (why.empty() ? "" : " - " + why) : name + " has to pick again: " + why);
                }
                if (!v.setup_banner.empty() && !v.force_note.empty()) v.setup_banner += " (" + v.force_note + ")";
            }
        }
        if (!lobby_->error().empty()) v.error = lobby_->error();
    }
    auto *chat = s.system<ChatSystem>();
    for (auto &e : chat->roster().players) {
        UiPlayer p;
        p.name = e.name;
        p.you = e.slot == s.local_slot();
        p.connected = (e.flags & 1) != 0;
        p.ready = lobby_ && lobby_->ready(e.slot);
        p.ping_ms = e.slot == kHostSlot ? -1 : e.ping_ms;
        p.slot = e.slot;
        if (lobby_) p.version = lobby_->version_of(e.slot);
        p.tag = e.slot == kHostSlot ? "host" : "";
        if (e.side) p.tag += std::string(p.tag.empty() ? "" : ", ") + side_name(e.side);
        if (battle() && ready_ && ready_->done(e.slot)) p.tag += std::string(p.tag.empty() ? "" : ", ") + "ready";
        if (p.you) p.tag += std::string(p.tag.empty() ? "" : ", ") + "you";
        v.players.push_back(p);
    }
    if (v.players.empty()) v.players.push_back({ cfg_.get_str("player", "name", "player"), "you", true, v.connected, false, -1 });
    // the chat's lines, stamped when they came
    const auto &lines = chat->lines();
    while (chat_times_.size() < lines.size()) chat_times_.push_back(now);
    if (chat_times_.size() > lines.size()) chat_times_.erase(chat_times_.begin(), chat_times_.begin() + (chat_times_.size() - lines.size()));
    for (size_t i = 0; i < lines.size(); i++) v.chat.push_back({ lines[i].name, lines[i].text, chat_times_[i] });
    // status
    auto *ops = s.system<OperationSystem>();
    if (ops) v.status = ops->status();
    if (battle() && ready_) {
        std::string t = ready_->status(s);                        // deployment and the initial orders: who is waited for
        if (!t.empty()) v.status = t;
    } else if (!battle() && s.is_host()) {
        if (hold_map_) v.status = (hold_missions_ ? "The mission list waits: " : "The turn's battles: ") + start_wait_;
        else if (v.status.empty()) v.status = start_wait_;
    }
    if (v.status.empty() && !battle()) v.status = update_.notice();
    if (s.is_client() && !v.connected) v.status = v.connecting ? "Connecting to the host..." : "No answer from the host - trying again";
    else if (s.is_host() && lobby_ && !lobby_->waiting_for().empty()) v.status = "Sending the battle to the other players...";
    if (auto *clock = s.system<ClockSystem>()) {
        std::string t = clock->waiting_text();
        if (t.empty() && battle()) t = clock->status(s);
        if (!t.empty()) v.status = t;
    }
    if (v.status.empty() && battle())
        if (auto *drift = s.system<DriftSystem>()) v.status = drift->trouble(s);
    v.net_detail = net_detail_lines(s);
    if (s.is_host()) {
        std::string ip = local_ip(), port = std::to_string(cfg_.get_int("session", "port", kDefaultPort));
        // (that address only reaches this PC from its own network)
        v.where = "Same network: " + (ip.empty() ? std::string("this PC's address") : ip) + ":" + port + ". Over the internet: " +
                  (steam_ ? "invite through Steam, or " : "") + "your public address, UDP port " + port + " forwarded";
        if (!ip.empty()) v.invite = ip + ":" + port;
        if (s.server()) v.locked = s.server()->locked();
        v.can_invite = steam_ && steam_->can_invite();
    }
    if (menu_) {
        v.esc_menu_open = menu_->esc_menu_open() == 1;
        v.interface_hidden = menu_->interface_hidden() == 1;
    }
    if (battle() && s.authority().phase == Phase::Battle) {
        auto *eg = s.system<EndgameSystem>();
        if (eg && endgame_ && endgame_->ok()) {
            v.truce = eg->truce_state(s);
            v.truce_note = eg->status(s);
            if (!v.truce_note.empty() && (!s.is_client() || v.connected)) v.status = v.truce_note;
        }
    }
    int off = 0;
    for (auto &r : hooks_.report()) off += !r.ok;
    if (off) v.problem = std::to_string(off) + " game hooks are off in this build - see the log (click to hide)";
    if (world_ && world_->writes_stopped())
        v.problem = "This game build's unit layout does not fit: FrontLink moves no units in this battle - see the log";
    view_ = v;
}

void Runtime::frame()
{
    if (unsupported_) { title_unsupported(); return; }
    if (!enabled_) return;                   // an unknown build: FrontLink stays out of the game, input included
    engine::readable_new_step();
    double now = now_seconds();
    if (now >= next_crash_check_) { next_crash_check_ = now + 5; crash_dump_keep(); }
    if (exit_at_ >= 0 && now >= exit_at_) {
        FL_INFO("lobby: this game's %s", battle() ? "menus have been started - the battle program ends"
                                                  : "battle program has started - the menu program ends");
        stop();
        // (no ExitProcess: its teardown would run D3D and Steam calls under the loader lock after their threads died)
        TerminateProcess(GetCurrentProcess(), 0);
    }
    if (menu_) menu_->update();
    if (operation_) operation_->update();
    if (orders_) orders_->update();          // the aim and support hooks go in once their managers exist
    if (poses_) poses_->update();            // (and the animation manager's)
    if (sight_) sight_->update();            // (and the visibility manager's)
    if (endgame_) endgame_->update();        // (and the trigger manager's)
    if (commander_ && session_ && battle()) commander_->update(*session_, now);
    if (unit_log_) unit_log_->update(now);
    if (ground_) ground_->update();
    if (objects_) objects_->update();
    if (fires_) fires_->update();
    if (timer_) timer_->update();
    // the layout on live units, once a battle has been under way a few seconds (units placed, the scene built)
    if (battle() && world_ && world_->in_battle()) {
        if (battle_since_ < 0) battle_since_ = now;
        if (now - battle_since_ > 5 && now >= next_layout_try_) {
            next_layout_try_ = now + 2;
            world_->check_layout_now(!db_.known());
        }
    }
    if (session_) session_->update(now);
    // the battle's phases, and a battle's start, wait for every player's game (sim/systems/ready_system.h)
    if (session_ && ready_ && menu_ && battle()) {
        ready_->set_gated(menu_->start_gated());
        if (menu_->start_gated() && ready_->step_due(*session_, now)) menu_->step_phase();
    }
    start_wait_ = start_blocker();
    // (a mission's start is only seen once the game has begun it and stands still: the screen waits before, not after)
    hold_missions_ = !start_wait_.empty() && session_ && session_->is_host() && menu_ && !battle() &&
                     setup_screen(menu_->state()) == SetupScreen::Missions;
    hold_map_ = hold_missions_ || (!start_wait_.empty() && lobby_->state().mode == LobbyMode::Operation && operation_ &&
                                   operation_->on_map() && operation_->battles_pending());
    if (menu_ && !battle()) menu_->tick_start();
    if (now >= next_players_) { next_players_ = now + 0.5; save_players(); }
    // the operation's state number outlives this program (a battle, a reload): the next one carries on from it
    if (session_ && session_->is_host() && !battle()) {
        u32 e = session_->system<OperationSystem>()->epoch();
        if (e != op_epoch_saved_) {
            op_epoch_saved_ = e;
            SetEnvironmentVariableA("FL_OP_EPOCH", std::to_string(e).c_str());
        }
    }

    // a joining game the host refused, or that never reached it. Only in the menus: a battle program's engine hooks hold
    // the session and its systems, so there it is never torn down - the player is told instead.
    if (session_ && session_->client() && battle()) {
        if (session_->client()->state() == ClientState::Rejected && error_.empty())
            error_ = "The host refused this game's return to the battle - back to the menus.";
    } else if (session_ && session_->client()) {
        ClientState cs = session_->client()->state();
        if (cs == ClientState::Rejected || (cs == ClientState::TimedOut && !session_->connected() && !battle() &&
                                            lobby_ && lobby_->state().epoch == 0 && ui_.screen() != Ui::None)) {
            error_ = cs == ClientState::Rejected
                         ? reject_advice(session_->client()->reject_reason(), session_->client()->host_protocol())
                         : "No answer from the host - check the address, and that its UDP port is open.";
            close_session();
            handoff_clear();
        }
    }
    if (launcher_ && launcher_->started() && exit_at_ < 0) exit_at_ = now + 2.5;
    // Steam: a friend's game chosen in Steam ("Join game")
    u64 steam_host = 0;
    if (steam_ && steam_->take_join_request(steam_host) && !battle()) pending_steam_join_ = steam_host;
    if (pending_steam_join_ && !battle() && ++frames_ > 45) {
        char t[40];
        sprintf_s(t, "steam:%llu", (unsigned long long)pending_steam_join_);
        pending_steam_join_ = 0;
        join(t, cfg_.get_str("session", "password"));
        ui_.open(view_);
    }
    // the statistics come up over the battle, not over the ESC menu
    if (session_ && menu_ && !closed_menu_) {
        auto *eg = session_->system<EndgameSystem>();
        if (eg && eg->over()) closed_menu_ = menu_->close_esc_menu() || menu_->esc_menu_open() != 1;
    }
    fps_frames_++;
    if (now - fps_at_ >= 1) {
        fps_ = fps_frames_;
        fps_frames_ = 0;
        fps_at_ = now;
        if (auto *clock = session_ ? session_->system<ClockSystem>() : nullptr) clock->set_fps(fps_);
    }

    leave_lost_battle(now);
    keep_running(now);
    find_games(now);
    follow_setup();
    follow_force(now);
    UiInput in;
    input_.poll(in, w_, h_);
    build_view(now);
    ui_.frame(in, now, view_, *this);
    OverlayInput::Policy p;
    p.block_all = ui_.blocks_input();
    p.block_clicks = ui_.blocks_clicks() || hold_map_ ||
                     (session_ && session_->system<OperationSystem>()->blocks_map());
    // Enter opens the chat line, in the menus too (up to 0.5.1 only in a battle: on the skirmish screen or the operation's
    // map nobody could chat unless the lobby was open - "the chats are not visible")
    p.enter_is_ours = session_ && session_->connected();
    p.keep_running = session_ != nullptr;
    input_.set_policy(p);
}

void Runtime::render()
{
    if (!enabled_ || !menu_) return;
    bool visible = ui_.screen() != Ui::None || view_.role != UiView::None || view_.on_main_menu || ui_.report_open() ||
                   !view_.report_status.empty() || !view_.report_ask.empty() || view_.report_crash;
    if (!visible) {
        if (++hidden_frames_ == 600) overlay_.release();        // nothing shown for a while: no D3D objects held
        return;
    }
    hidden_frames_ = 0;
    float w = 0, h = 0;
    if (!overlay_.begin(menu_->render_object(), db_, w, h)) return;
    w_ = w;
    h_ = h;
    ui_.render(overlay_, w, h, view_, now_seconds());
    overlay_.end();
}

void Runtime::sim_step(u32 ms)
{
    if (!world_) return;
    engine::readable_new_step();
    world_->add_sim_ms(ms);
    world_->refresh();                       // (units that came or went since the last step)
    if (shots_) shots_->on_sim_step();
    if (session_) session_->pre_step(world_->sim_time());
}

void Runtime::phase(u32 gamemode)
{
    if (gamemode > 3) return;
    gamemode_seen_ = (int)gamemode;
    if (world_) world_->set_in_battle(true);
    if (session_ && session_->is_host()) session_->set_phase((Phase)gamemode);   // clients take the host's phase
    if (battle() && ready_) ready_->engine_phase((int)gamemode);
}

void Runtime::stop()
{
    hooks_.remove_all();                     // first: no hook may run into what is torn down next
    unit_log_.reset();
    keep_battle_recording();
    if (!title_set_.empty())
        if (HWND w = (HWND)find_game_window()) {
            char cur[512] = {};
            GetWindowTextA(w, cur, sizeof cur);
            SetWindowTextA(w, unsupported_title(cur, "", true).c_str());
        }
    crash_dump_remove();
    input_.uninstall();
    unhook_program_start();
    overlay_.release();
    orders_.reset();
    shots_.reset();
    hits_.reset();
    if (session_) if (auto *d = session_->system<DamageSystem>()) d->set_access(nullptr);
    damage_.reset();
    if (session_) if (auto *st = session_->system<StateSystem>()) st->set_access(nullptr);
    state_.reset();
    if (session_) if (auto *se = session_->system<SeatSystem>()) se->set_access(nullptr);
    seats_.reset();
    if (session_) if (auto *po = session_->system<PoseSystem>()) po->set_access(nullptr);
    poses_.reset();
    if (session_) if (auto *si = session_->system<SightSystem>()) si->set_access(nullptr);
    sight_.reset();
    if (session_) if (auto *eg = session_->system<EndgameSystem>()) eg->set_access(nullptr);
    endgame_.reset();
    commander_.reset();
    if (session_) if (auto *gr = session_->system<GroundSystem>()) gr->set_access(nullptr);
    ground_.reset();
    if (session_) if (auto *mo = session_->system<MapObjectSystem>()) mo->set_access(nullptr);
    objects_.reset();
    if (session_) if (auto *fs = session_->system<FireSystem>()) fs->set_access(nullptr);
    fires_.reset();
    if (session_) if (auto *ts = session_->system<TrenchSystem>()) ts->set_access(nullptr);
    trenches_.reset();
    if (session_) if (auto *ss = session_->system<StatsSystem>()) ss->set_access(nullptr);
    statistics_.reset();
    timer_.reset();
    if (session_) if (auto *os = session_->system<OperationSystem>()) os->set_access(nullptr);
    operation_.reset();
    menu_.reset();
    close_session();
    if (steam_) steam_->unload();
    steam_.reset();
    enabled_ = false;
    FL_INFO("FrontLink stopped");
    log_close();
}

}  // namespace fl

// ================================================================ the engine object and factory
using namespace fl;
using namespace fl::engine;

namespace {

struct Network : Object {
    Handler val_store[16];
    const char *key_store[16];
    HashSlot slot_store[32];
};

void add_cmd(Network *n, const char *name, Handler fn)
{
    CmdTable &t = n->cmds;
    u32 idx = t.count++;
    t.key_count = t.count;
    t.keys[idx] = name;
    t.vals[idx] = fn;
    u32 h = t.hash(&name, t.nslots);
    for (u32 i = 0; i < t.nslots; i++) {
        HashSlot &s = t.slots[(i + h) & (t.nslots - 1)];
        if (!(s.hash & 0x80000000u)) { s.hash = h | 0x80000000u; s.index = idx; break; }
    }
}

void on_sync(Object *o, void *) { o->flags |= 1; }
void on_tick(Object *o, void *)
{
    g_runtime.start(o->objman);
    g_runtime.frame();
}
void on_ctrl_tick(Object *, void *msg)
{
    // msg: +0x10 float scaled frame time, +0x14 float step seconds, +0x18 u32 step ms, +0x1c flags
    g_runtime.sim_step(*(u32 *)((char *)msg + 0x18));
}
void on_render(Object *, void *) { g_runtime.render(); }
void on_generate(Object *o, void *) { g_runtime.early(o->objman); }

void *net_dtor(Network *n, u64 flags)
{
    g_runtime.stop();
    if ((flags & 1) && !(flags & 4)) _aligned_free(n);
    return n;
}

u64 net_query(Network *, u32 *out)
{
    if (out) *out = 0;
    return 0;
}

void net_dispatch(Network *n, Msg *msg)
{
    if (!msg || !msg->name) return;
    if (Handler h = lookup(n, msg->name)) { h(n, msg); return; }
    if (!strcmp(msg->name, "gamemode")) g_runtime.phase(*(u32 *)((char *)msg + 0x10));
}

u64 net_unused(void *) { return 0; }

void *g_net_vtbl[8] = { (void *)net_dtor, (void *)net_query, (void *)net_dispatch, (void *)net_unused,
                        (void *)net_unused, (void *)net_unused, (void *)net_unused, (void *)net_unused };

Object *network_create(CreateCtx *ctx)
{
    Network *n = (Network *)_aligned_malloc(sizeof(Network), 0x10);
    if (!n) return nullptr;
    memset(n, 0, sizeof *n);
    n->vtbl = g_net_vtbl;
    sprintf_s(n->full, "i_network:%.31s", ctx->inst ? ctx->inst : "network");
    n->iface = "i_network";
    n->inst = n->full + 10;
    n->author = "FrontLink";
    n->objman = ctx->objman;
    n->refs = 1;
    n->flags = 2;
    n->cmds.vals = n->val_store;
    n->cmds.keys = n->key_store;
    n->cmds.slots = n->slot_store;
    n->cmds.cap = n->cmds.key_cap = n->cmds.limit = 16;
    n->cmds.nslots = n->cmds.slot_cap = 32;
    n->cmds.hash = engine_hash;
    n->cmds.factor = 2;
    add_cmd(n, "sync", on_sync);
    add_cmd(n, "tick", on_tick);
    add_cmd(n, "ctrl_tick", on_ctrl_tick);
    add_cmd(n, "render", on_render);
    add_cmd(n, "generate", on_generate);
    return n;
}

// GetFactory3() returns an object with: [0] create(factory, class, ctx) [1] register [2] enumerate(factory, index, name*)
struct Factory { void **vtbl; };
void *fac_create(Factory *, const char *name, CreateCtx *ctx) { return name && !strcmp(name, "i_network") ? network_create(ctx) : nullptr; }
u64 fac_register(Factory *, const char *, void *) { return 1; }
u32 fac_enum(Factory *, u32 index, const char **out)
{
    if (!out) return 1;
    if (index) return 0;
    *out = "i_network";
    return 1;
}
void *g_fac_vtbl[4] = { (void *)fac_create, (void *)fac_register, (void *)fac_enum, (void *)net_unused };
Factory g_factory = { g_fac_vtbl };

}  // namespace

extern "C" __declspec(dllexport) void *GetFactory3(void) { return &g_factory; }

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
        g_runtime.attach(self);
    }
    return TRUE;
}
