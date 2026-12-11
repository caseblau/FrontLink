#include "engine_menu.h"
#include "engine_endgame.h"
#include "abi.h"
#include "../core/clock.h"
#include "../core/log.h"

namespace fl {

using namespace engine;

namespace {

void (*g_box_result)(Object *, int, u64, u64);
size_t g_box;

// The answer to one of the battle interface's message boxes. Box 0 is "leave the battle?" (the ESC menu's Withdraw):
// a yes makes the engine flee the player's side - with the manual mark on, which EngineEndgame's flee hook reads.
void box_result_hook(Object *ui, int result, u64 c, u64 d)
{
    bool withdraw = result && g_box && readable((u8 *)ui + g_box, 4) && *(u32 *)((u8 *)ui + g_box) == 0;
    if (withdraw) {
        FL_INFO("menu: Withdraw chosen in the ESC menu");
        EngineEndgame::set_manual(true);
    }
    g_box_result(ui, result, c, d);
    if (withdraw) EngineEndgame::set_manual(false);
}

}  // namespace

EngineMenu::EngineMenu(const GameDb &db, EngineWorld &world, HookManager &hooks, bool battle)
    : db_(db), world_(world), hooks_(hooks), battle_(battle)
{
    auto opt = [&](const char *n) { return db.has_field(n) ? db.field(n) : 0; };
    menu_open_ = opt("menu.open");
    ui_mode_ = opt("menu.ui_mode");
    box_ = opt("menu.box");
    screen_ = opt("opmenu.screen");
    game_mode_ = opt("opmenu.game_mode");
    controller_ = opt("opmenu.controller");
    setup_ = opt("opmenu.skirmish_setup");
    spec_ = opt("opmenu.skirmish_spec");
    skirmish_event_ = opt("opmenu.skirmish_event") != 0;
    show_menu_ = db.code("game_menu").address;
    if (!battle) {
        screen_switch_ = db.code("menu_screen_switch").address;
        skirmish_ = db.code("menu_skirmish").address;
    }
}

EngineMenu::~EngineMenu() { g_box = 0; }

void EngineMenu::update()
{
    ObjMan *om = world_.objman();
    if (!om || tried_) return;
    double now = now_seconds();
    if (now < next_try_) return;
    next_try_ = now + 0.5;
    if (battle_) {
        ui_ = find_object(om, "i_intereff", "intereff");
        if (!ui_ && ++tries_ < 120) return;
        tried_ = true;
        CodeSite box = db_.code("menu_box_result");
        if (!ui_ || !box.address || !box_) {
            FL_WARN("menu: the battle's ESC menu is not known in this build - Withdraw is decided by each game alone");
            return;
        }
        g_box = box_;
        Feature f("withdraw", hooks_);
        f.detour("menu_box_result", box, (void *)box_result_hook, (void **)&g_box_result);
        withdraw_ = f.commit();
        if (withdraw_) FL_INFO("menu: the ESC menu's Withdraw goes through the shared end of battle");
    } else {
        opgame_ = find_object(om, "i_opgame", "opgame");
        if (!opgame_ && ++tries_ < 120) return;
        tried_ = true;
    }
}

int EngineMenu::esc_menu_open() const
{
    if (!ui_ || !menu_open_ || !readable((u8 *)ui_ + menu_open_, 1)) return -1;
    return *((u8 *)ui_ + menu_open_) != 0;
}

bool EngineMenu::close_esc_menu()
{
    if (esc_menu_open() != 1 || !show_menu_) return false;
    ((void (*)(void *, char))show_menu_)(ui_, 0);
    return true;
}

int EngineMenu::interface_hidden() const
{
    if (!ui_ || !ui_mode_ || !readable((u8 *)ui_ + ui_mode_, 4)) return -1;
    return *(int *)((u8 *)ui_ + ui_mode_) == 0;
}

void *EngineMenu::opgame_controller() const
{
    if (!opgame_ || !controller_ || !readable((u8 *)opgame_ + controller_, 8)) return nullptr;
    void *c = *(void **)((u8 *)opgame_ + controller_);
    return readable(c, 0x1400) ? c : nullptr;
}

bool EngineMenu::on_main_menu() const
{
    u8 *c = (u8 *)opgame_controller();
    if (!c || !screen_ || !game_mode_) return false;
    return *(u32 *)(c + screen_) == 0 && *(u32 *)(c + game_mode_) == 0;
}

MenuState EngineMenu::state() const
{
    MenuState m;
    u8 *c = (u8 *)opgame_controller();
    if (!c || !screen_ || !game_mode_) return m;
    m.screen = *(int *)(c + screen_);
    m.game_mode = *(int *)(c + game_mode_);
    if (m.screen != 0x11 || m.game_mode != 0) return m;
    // the Skirmish screen: year, season, hour, weather, sides, battle type, battle size (as the profile's ccombat.cfgpack
    // stores them); the sides it plays with are its setup's (+0x308 / +0x30c), as MiusPlayer read them
    if (setup_ && readable(c + setup_, 0x20)) {
        int hour = *(int *)(c + setup_ + 8), size = *(int *)(c + setup_ + 0x1c);
        if (hour >= 0 && hour <= 23) m.hour = hour;
        if (size >= 0 && size <= 3) m.size = size;
    }
    if (spec_ && readable(c + spec_, 8)) {
        u8 *spec = *(u8 **)(c + spec_);
        if (readable(spec, 0x310)) {
            m.own_side = *(u32 *)(spec + 0x308);
            m.enemy_side = *(u32 *)(spec + 0x30c);
        }
    }
    return m;
}

bool EngineMenu::can_open_setup() const { return !battle_ && screen_switch_ && skirmish_ && screen_ && game_mode_; }

bool EngineMenu::open_setup(LobbyMode mode, std::string &why)
{
    static const char *const kScreen[3] = { "SKIRMISH", "MISSIONS", "OPERATIONS" };
    const char *name = kScreen[(int)mode % 3];
    u8 *c = (u8 *)opgame_controller();
    if (!can_open_setup() || !c) {
        why = std::string("This game build cannot open it from here: open ") + name + " from the main menu yourself.";
        return false;
    }
    MenuState m = state();
    SetupScreen s = setup_screen(m);
    LobbyMode on;
    if (setup_mode(s, on) && on == mode && s != SetupScreen::OperationMap) return true;      // there already
    if (s != SetupScreen::MainMenu) {
        why = std::string("Go back to the game's main menu first, or open ") + name + " yourself.";
        return false;
    }
    if (mode == LobbyMode::Skirmish) {
        // "do_mm_skirmish": called while the Skirmish screen is up it would start the battle - it is not up (above)
        static const u8 no_event[16] = {};
        ((void (*)(void *, u64, u64, u64))skirmish_)(c, 0, skirmish_event_ ? (u64)no_event : 0, 0);
    } else {
        // the screen switch the main menu's OPERATIONS and MISSIONS entries jump to: (controller, screen, 0)
        ((void (*)(void *, u32, u32))screen_switch_)(c, mode == LobbyMode::Operation ? 2 : 3, 0);
    }
    FL_INFO("menu: the lobby opened the game's %s screen (now screen %d)", name, *(int *)(c + screen_));
    return true;
}

void *EngineMenu::render_object() const
{
    if (!render_ && world_.objman()) render_ = find_object(world_.objman(), "i_render", "render");
    return render_;
}

}  // namespace fl
