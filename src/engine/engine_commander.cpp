#include "engine_commander.h"
#include "engine_unit_log.h"
#include "abi.h"
#include "../core/log.h"
#include "../net/endpoint.h"
#include "../sim/session.h"
#include <atomic>
#include <mutex>
#include <set>
#include <unordered_map>

namespace fl {

using engine::Object;
using engine::readable;

typedef void (*StepFn)(char *, float);
typedef void (*GroupAFn)(char *, char *, float, u64);
typedef void (*GroupBFn)(char *, char *, float);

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
    std::atomic<bool> hold{ false };
    size_t man_vehicle = 0, man_suppression = 0, man_running = 0;
    std::mutex held_lock;
    std::unordered_map<const void *, const void *> held;       // since the last report: the man -> his gun
    size_t man_station = 0, man_leaving = 0, man_passenger = 0, man_place = 0, man_life = 0, unit_pos = 0, unit_lin = 0;
    bool leads_ok = false;                                     // (set before the hook, not changed after)
    EngineWorld *world = nullptr;
    struct Crew {
        const void *gun = nullptr;
        u32 squad = 0, order = 0;                              // his squad's id, and the last order of it he knows
        CrewLead lead;
    };
    struct SquadOrder { u32 serial = 0, kind = 0; float x = 0, z = 0; };
    std::unordered_map<const void *, Crew> crews;              // (these three under held_lock)
    std::unordered_map<u32, SquadOrder> orders;
    std::unordered_map<const void *, const void *> kept;       // since the last report: the man kept near his gun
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

// After the game's step: he is not further from the gun he has a seat at than its crew's places are.
static void keep_near(char *man, float dt)
{
    const char *gun = *(const char *const *)(man + g.man_vehicle);
    if (!gun || *(const int *)(man + g.man_station) == -1) return;
    if (*(const u8 *)(man + g.man_passenger) || *(const u16 *)(man + g.man_leaving) || !(*(const float *)(man + g.man_life) >= 0.1f)) return;
    const float *at = (const float *)(gun + g.unit_pos), *lin = (const float *)(gun + g.unit_lin);
    float *pos = (float *)(man + g.unit_pos);
    std::lock_guard<std::mutex> lock(g.held_lock);
    if (g.crews.size() >= 8192 && !g.crews.count(man)) return;
    Globals::Crew &c = g.crews[man];
    if (c.gun != gun) {
        EntityKey k;
        c = Globals::Crew();
        c.gun = gun;
        if (g.world && g.world->object_key(man, k)) c.squad = key_id(k) & ~31u;
    }
    auto o = c.squad ? g.orders.find(c.squad) : g.orders.end();
    if (o != g.orders.end() && o->second.serial != c.order) {
        c.order = o->second.serial;
        if (order_takes_crew(o->second.kind, o->second.x, o->second.z, at[0], at[2])) crew_ordered(c.lead);
    }
    if (keep_near_gun(c.lead, at[0], at[2], std::sqrt(lin[0] * lin[0] + lin[2] * lin[2]), *(const float *)(man + g.man_place), dt, pos[0], pos[2]) && g.kept.size() < 4096)
        g.kept[man] = gun;
}

void EngineCommander::crews_ordered(u32 kind, float x, float z, const std::vector<EntityKey> &units, bool from_player)
{
    // (the computer's orders count only where it leads somebody: the host's allies in an operation)
    if (!g.leads_ok || (!from_player && mode() != CommanderMode::OwnSide)) return;
    static u32 serial = 0;
    std::lock_guard<std::mutex> lock(g.held_lock);
    serial++;
    for (EntityKey k : units) {
        Globals::SquadOrder &o = g.orders[key_id(k) & ~31u];
        o.serial = serial;
        o.kind = kind;
        o.x = x;
        o.z = z;
    }
}

// (man, dt): only called for one who is on foot or serves a gun in the open
static void soldier_ai_hook(char *man, float dt)
{
    // (as the game left them: the recorder tells them with what it decides)
    const float suppression = *(const float *)(man + g.man_suppression);
    const u8 runs = *(const u8 *)(man + g.man_running);
    bool held = false;
    if (g.hold.load(std::memory_order_relaxed)) {
        const void *gun = *(void **)(man + g.man_vehicle);
        if (gun && keep_at_gun(*(float *)(man + g.man_suppression), *(u8 *)(man + g.man_running))) {
            held = true;
            std::lock_guard<std::mutex> lock(g.held_lock);
            if (g.held.size() < 4096) g.held[man] = gun;
        }
    }
    EngineUnitLog::man_before(man);
    g.soldier_ai(man, dt);
    EngineUnitLog::man_after(man, held, suppression, runs);
    if (g.leads_ok && g.hold.load(std::memory_order_relaxed)) keep_near(man, dt);
}

// ---------------------------------------------------------------- setup
static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineCommander::EngineCommander(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g.mode = (u8)CommanderMode::Engine;
    g.own_side = 0;
    g.crews_left_alone = 0;
    g.hold = false;
    std::lock_guard<std::mutex> lock(g.held_lock);
    g.crews.clear();
    g.orders.clear();
    g.kept.clear();
    g.held.clear();
}

EngineCommander::~EngineCommander()
{
    g.mode = (u8)CommanderMode::Engine;
    g.hold = false;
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
    if (!step_ok_ && !groups_ok_)
        FL_WARN("commander: not known in this build - in versus the computer goes on giving orders to the other player's units");
    else if (!crews)
        FL_INFO("commander: the crews' own return to their guns is not mapped in this build - after a minute away they go back by themselves");
    g.man_vehicle = opt_field(db_, "human.vehicle");
    g.man_suppression = opt_field(db_, "human.suppression");
    g.man_running = opt_field(db_, "human.runs_from_gun");
    g.man_station = opt_field(db_, "human.station");
    g.man_leaving = opt_field(db_, "human.leaving");
    g.man_passenger = opt_field(db_, "human.passenger");
    g.man_place = opt_field(db_, "human.from_place");
    g.man_life = opt_field(db_, "human.life");
    g.unit_pos = opt_field(db_, "unit.pos");
    g.unit_lin = opt_field(db_, "unit.lin");
    g.world = &world_;
    g.leads_ok = g.man_vehicle && g.man_station && g.man_leaving && g.man_passenger && g.man_place && g.man_life && g.unit_pos && g.unit_lin;
    CodeSite ai = db_.code("soldier_ai");
    if (ai.address && g.man_vehicle && g.man_suppression && g.man_running)
        crews_ok_ = Feature("crews stay at their guns", hooks_).detour("soldier_ai", ai, (void *)soldier_ai_hook, (void **)&g.soldier_ai).commit();
    if (!crews_ok_) FL_INFO("gun crews: not mapped in this build - under heavy fire they run from their guns, as the game has it");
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

// Which crews stayed where the game would have had them run.
void EngineCommander::report_crews()
{
    std::unordered_map<const void *, const void *> held, kept;
    {
        std::lock_guard<std::mutex> lock(g.held_lock);
        held.swap(g.held);
        kept.swap(g.kept);
    }
    if (!kept.empty()) FL_INFO("gun crews: %zu men who ran off without an order were kept near their guns:%s", kept.size(), guns_text(kept).c_str());
    if (!held.empty()) FL_INFO("gun crews: %zu men stayed at their guns under heavy fire (the game would have had them run):%s", held.size(), guns_text(held).c_str());
}

// "3 guns: 1a25 1b05 1c45"
std::string EngineCommander::guns_text(const std::unordered_map<const void *, const void *> &men)
{
    std::set<u32> guns;
    for (auto &kv : men) {
        EntityKey k;
        if (world_.key_of(kv.second, k)) guns.insert(key_id(k));
    }
    std::string list = " " + std::to_string(guns.size()) + (guns.size() == 1 ? " gun:" : " guns:");
    u32 n = 0;
    for (u32 id : guns) {
        if (n++ == 8) { list += " ..."; break; }
        char t[16];
        sprintf_s(t, " %x", id);
        list += t;
    }
    return list;
}

void EngineCommander::update(Session &s, double now)
{
    if (!step_ok_ && !groups_ok_ && !crews_ok_) return;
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
    const bool hold = crews_ok_ && crews_hold(s.authority(), want, hold_crews);
    if (hold != g.hold.load(std::memory_order_relaxed)) {
        g.hold = hold;
        if (hold && !said_hold_) FL_INFO("gun crews: they stay at their guns under fire; only their player's orders, wounds or a lost gun take them off");
        said_hold_ = said_hold_ || hold;
    }
    if (now < next_report_) return;
    next_report_ = now + 10;
    report_crews();
    const u32 squads = g.crews_left_alone;
    if (squads != reported_squads_)
        FL_INFO("commander: %u squads of the other side keep their player's orders when away from their gun or vehicle (%u allied formations led here)",
                squads, allies);
    reported_squads_ = squads;
}

}  // namespace fl
