#include "engine_commander.h"
#include "engine_unit_log.h"
#include "abi.h"
#include "../core/log.h"
#include "../net/endpoint.h"
#include "../sim/session.h"
#include <atomic>

namespace fl {

using engine::Object;
using engine::readable;

typedef void (*StepFn)(char *, float);
typedef void (*GroupAFn)(char *, char *, float, u64);
typedef void (*GroupBFn)(char *, char *, float);
typedef void (*DeployFn)(char *, char *, char *, u32);

static const size_t kGroupSide = 4;

namespace {
struct Globals {
    StepFn step = nullptr, enemy_groups = nullptr, squads = nullptr, crew_watch = nullptr;
    GroupAFn group_a = nullptr;
    GroupBFn group_b = nullptr;
    std::atomic<u8> mode{ (u8)CommanderMode::Engine };
    std::atomic<u32> own_side{ 0 }, crews_left_alone{ 0 };
    size_t crew_squads = 0, crew_count = 0, crew_size = 0, crew_side = 0, crew_timer = 0;
    StepFn soldier_ai = nullptr;
    DeployFn deploy = nullptr;
    std::atomic<u32> deploys_kept_off{ 0 };                    // parts of formations the commander does not lead, left alone
};
Globals g;
}  // namespace

static CommanderMode mode() { return (CommanderMode)g.mode.load(std::memory_order_relaxed); }
static bool leads(const char *group) { return commander_leads(mode(), *(const u32 *)(group + kGroupSide), g.own_side.load(std::memory_order_relaxed)); }

// ---------------------------------------------------------------- hook entry points
static void step_hook(char *colonel, float dt)
{
    if (mode() != CommanderMode::Off) g.step(colonel, dt);
}
static void group_a_hook(char *colonel, char *group, float dt, u64 x)
{
    if (leads(group)) g.group_a(colonel, group, dt, x);
}
static void group_b_hook(char *colonel, char *group, float dt)
{
    if (leads(group)) g.group_b(colonel, group, dt);
}
// (both look only after the side this game's player does not command)
static void enemy_groups_hook(char *colonel, float dt)
{
    if (mode() == CommanderMode::Engine) g.enemy_groups(colonel, dt);
}
static void squads_hook(char *colonel, float dt)
{
    if (mode() == CommanderMode::Engine) g.squads(colonel, dt);
}
// (commander, formation, one of its parts, a number of the formation's): places that part's squads when deployment ends
static void deploy_hook(char *colonel, char *group, char *part, u32 x)
{
    if (leads(group)) g.deploy(colonel, group, part, x);
    else g.deploys_kept_off.fetch_add(1, std::memory_order_relaxed);
}

static void crew_watch_hook(char *divisions, float dt)
{
    const u32 own = g.own_side.load(std::memory_order_relaxed);
    if (mode() != CommanderMode::Engine && own) {
        char *squad = *(char **)(divisions + g.crew_squads);
        const u32 n = *(const u32 *)(divisions + g.crew_count);
        u32 others = 0;
        if (squad && n < 4096)
            for (u32 i = 0; i < n; i++, squad += g.crew_size) {
                if (*(const u32 *)(squad + g.crew_side) == own) continue;
                *(float *)(squad + g.crew_timer) = 0;
                others++;
            }
        g.crews_left_alone.store(others, std::memory_order_relaxed);
    }
    EngineUnitLog::squads(divisions);
    g.crew_watch(divisions, dt);
}

// (man, dt): only called for one who is on foot or serves a gun in the open. Nothing of his is changed: the unit log
// notes what the game decides for him.
static void soldier_ai_hook(char *man, float dt)
{
    EngineUnitLog::man_before(man);
    g.soldier_ai(man, dt);
    EngineUnitLog::man_after(man);
}

// ---------------------------------------------------------------- setup
static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineCommander::EngineCommander(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g.mode = (u8)CommanderMode::Engine;
    g.own_side = 0;
    g.crews_left_alone = 0;
    g.deploys_kept_off = 0;
}

EngineCommander::~EngineCommander()
{
    g.mode = (u8)CommanderMode::Engine;
}

void EngineCommander::install()
{
    groups_ = opt_field(db_, "aicol.groups");
    groups_count_ = opt_field(db_, "aicol.groups_count");
    group_size_ = opt_field(db_, "aicol.group_size");
    CodeSite step = db_.code("aicol_step");
    if (step.address && step.length)                // (2024: its first bytes are too few to hook - the four below do it)
        step_ok_ = Feature("commander", hooks_).detour("aicol_step", step, (void *)step_hook, (void **)&g.step).commit();
    if (groups_ && groups_count_ && group_size_)
        groups_ok_ = Feature("commander's formations", hooks_)
                         .detour("aicol_group_a", db_.code("aicol_group_a"), (void *)group_a_hook, (void **)&g.group_a)
                         .detour("aicol_group_b", db_.code("aicol_group_b"), (void *)group_b_hook, (void **)&g.group_b)
                         .detour("aicol_enemy_groups", db_.code("aicol_enemy_groups"), (void *)enemy_groups_hook, (void **)&g.enemy_groups)
                         .detour("aicol_squads", db_.code("aicol_squads"), (void *)squads_hook, (void **)&g.squads)
                         .commit();
    g.crew_squads = opt_field(db_, "crew.squads");
    g.crew_count = opt_field(db_, "crew.count");
    g.crew_size = opt_field(db_, "crew.squad_size");
    g.crew_side = opt_field(db_, "crew.side");
    g.crew_timer = opt_field(db_, "crew.timer");
    CodeSite watch = db_.code("crew_watch");
    bool crews = false;
    if (watch.address && g.crew_squads && g.crew_count && g.crew_size && g.crew_side && g.crew_timer)
        crews = Feature("gun crews", hooks_).detour("crew_watch", watch, (void *)crew_watch_hook, (void **)&g.crew_watch).commit();
    CodeSite deploy = db_.code("aicol_deploy");
    if (deploy.address && groups_)
        deploy_ok_ = Feature("commander's deployment", hooks_).detour("aicol_deploy", deploy, (void *)deploy_hook, (void **)&g.deploy).commit();
    if ((step_ok_ || groups_ok_) && !deploy_ok_)
        FL_WARN("commander: its deployment is not mapped in this build - in versus the computer still places the other player's units "
                "when deployment ends and puts squads of his under AI control (their men then act by themselves)");
    if (!step_ok_ && !groups_ok_)
        FL_WARN("commander: not known in this build - in versus the computer goes on giving orders to the other player's units");
    else if (!crews)
        FL_INFO("commander: the crews' own return to their guns is not mapped in this build - after a minute away they go back by themselves");
    // (for reports only; without it a report has no line for the moment a crew member's mode changes)
    CodeSite ai = db_.code("soldier_ai");
    if (ai.address) Feature("what a soldier decides, for reports", hooks_).detour("soldier_ai", ai, (void *)soldier_ai_hook, (void **)&g.soldier_ai).commit();
}

// Computer-led formations on this player's side.
u32 EngineCommander::own_groups()
{
    const u32 own = world_.user_side();
    engine::ObjMan *om = world_.objman();
    if (!groups_ok_ || !own || !om) return 0;
    if (!colonel_) colonel_ = engine::find_object(om, "i_aicolonel", "aicolonel");
    if (!colonel_ || !readable((const char *)colonel_ + groups_count_, 4) || !readable((const char *)colonel_ + groups_, 8)) return 0;
    const u32 n = *(const u32 *)((const char *)colonel_ + groups_count_);
    const char *records = *(const char *const *)((const char *)colonel_ + groups_);
    if (!n || n > 64 || !readable(records, (size_t)n * group_size_)) return 0;
    u32 mine = 0;
    for (u32 i = 0; i < n; i++) mine += *(const u32 *)(records + (size_t)i * group_size_ + kGroupSide) == own;
    return mine;
}

void EngineCommander::update(Session &s, double now)
{
    if (!step_ok_ && !groups_ok_ && !deploy_ok_) return;
    if (now < next_) return;
    next_ = now + 0.5;
    size_t players = 1;
    if (NetServer *server = s.server())
        for (int slot = 1; slot < server->max_slots(); slot++)
            if (server->peer(slot)) players++;
    const u32 allies = own_groups();
    const CommanderMode want = commander_mode(s.authority(), players, allies);
    g.own_side = world_.user_side();
    if (!said_ || want != mode()) {
        if (said_ || want != CommanderMode::Engine)
            FL_INFO("commander: the computer commander %s%s", commander_text(want),
                    want == CommanderMode::Off ? " - every unit is a player's" : "");
        said_ = true;
        g.mode = (u8)want;
    }
    if (now < next_report_) return;
    next_report_ = now + 10;
    const u32 squads = g.crews_left_alone;
    if (squads != reported_squads_)
        FL_INFO("commander: %u squads of the other side keep their player's orders when away from their gun or vehicle (%u allied formations led here)",
                squads, allies);
    reported_squads_ = squads;
    const u32 deploys = g.deploys_kept_off.load(std::memory_order_relaxed);
    if (deploys != reported_deploys_)
        FL_INFO("commander: its deployment was kept off %u parts of formations it does not lead - their squads stay where their player "
                "put them, with his settings (not under AI control)", deploys - reported_deploys_);
    reported_deploys_ = deploys;
}

}  // namespace fl
