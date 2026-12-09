#include "engine_sight.h"
#include "abi.h"
#include "../core/log.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <windows.h>

namespace fl {

using engine::Object;
using engine::readable;

// the same in every known build
static const size_t kTarget = 0xf8, kGameSpec = 0x108, kBlock = 0x1cc, kRecA = 0x30, kRecIdent = 0x121, kRecState = 0x123;
static const int kUnitAlive = 47, kUnitTarget = 49, kUnitShow = 115, kUnitKeep = 137, kUnitLong = 138, kTargetContacts = 4;
static const int kSpecSlotA = 40, kSpecSlotB = 14;
static const size_t kPairFlags = 8, kPairA = 0x1a, kPairB = 0x1c;
static const u32 kMaxEntries = 2048, kMaxRecords = 8192;

typedef void (*VisStep)(char *vm, float dt);
typedef void (*VisBuild)(char *vm, char selection);
typedef char (*VisShow)(char *vm, char *rec, char all);
typedef const char *(*Contacts)(void *target, u32 index);

namespace {
struct Ent { const void *unit; u16 a, b; };
struct Put { const void *unit; float a, b; };
struct Globals {
    char *vm = nullptr;
    EngineWorld *world = nullptr;
    size_t recs = 0, rec_size = 0, r_unit = 0, r_side = 0, r_enemy = 0, r_own = 0, r_noobs = 0;
    size_t battle = 0, timer = 0, side_list = 0, sel_list = 0;
    bool step_build = false;               // 2026: the step is carried out here on a joining game
    VisStep tick = nullptr, step = nullptr, states = nullptr;
    VisBuild build = nullptr;
    VisShow show = nullptr;
    const float *half = nullptr, *shorter = nullptr, *longer = nullptr;
    const u8 *zero4 = nullptr;
    // joining game: the host's list, put in at every tick
    std::mutex mutex;
    std::atomic<bool> using_host{ false };
    std::unordered_map<EntityKey, std::pair<u16, u16>> host;
    u64 put = 0, entries = 0, steps = 0, shows = 0, step_failed = 0, grown = 0, collect_failed = 0;
};
Globals g;
Ent g_ents[kMaxEntries];
}  // namespace

static void *vslot(const void *o, int s) { return (*(void *const *const *)o)[s]; }
static char *records(u32 &n)
{
    n = *(u32 *)(g.vm + g.recs + 12);
    return *(char **)(g.vm + g.recs);
}

// The list memory, as the manager's own: the CRT the engine uses (ucrtbase); ours as a fallback (the same heap).
typedef void *(__cdecl *AMalloc)(size_t, size_t);
typedef void(__cdecl *AFree)(void *);
static bool list_reserve(char *list, u32 n)
{
    static AMalloc am;
    static AFree af;
    if (n <= *(u32 *)(list + 16)) return true;
    if (!am) {
        HMODULE ucrt = GetModuleHandleA("ucrtbase.dll");
        am = ucrt ? (AMalloc)GetProcAddress(ucrt, "_aligned_malloc") : nullptr;
        af = ucrt ? (AFree)GetProcAddress(ucrt, "_aligned_free") : nullptr;
        if (!am || !af) { am = _aligned_malloc; af = _aligned_free; }
    }
    char *p = (char *)am((size_t)n * 24, 16);
    if (!p) return false;
    char *old = *(char **)list;
    if (old) memcpy(p, old, (size_t)*(u32 *)(list + 12) * 24);
    *(u32 *)(list + 16) = n;
    if (old) af(old);
    *(char **)list = p;
    g.grown++;
    return true;
}

// A side's contact list, built as the manager builds its own player's side's (observers: that side's records). No C++
// objects here: the SEH frame catches a unit torn down under us.
static u32 collect(u32 side)
{
    u32 count = 0;
    void *tg = *(void **)(g.vm + kTarget);
    u32 rn;
    char *r0 = records(rn);
    if (!tg || !r0 || rn > kMaxRecords) return 0;
    Contacts contacts = (Contacts)vslot(tg, kTargetContacts);
    __try {
        for (u32 i = 0; i < rn; i++) {
            char *r = r0 + (size_t)i * g.rec_size;
            void *u = *(void **)(r + g.r_unit);
            if (!u || *(u32 *)(r + g.r_side) != side || r[g.r_noobs]) continue;
            if (!(((float (*)(void *))vslot(u, kUnitAlive))(u) > 0.0f)) continue;
            u32 index = ((u32(*)(void *))vslot(u, kUnitTarget))(u);
            if (index == 0xffffffffu) continue;
            const char *c = contacts(tg, index);
            const char *ce = c ? *(const char *const *)c : nullptr;
            u32 cn = c ? *(const u32 *)(c + 12) : 0;
            for (u32 k = 0; ce && k < cn; k++) {
                const char *p = *(const char *const *)(ce + (size_t)k * 48 + 24);
                if (!p) continue;
                u16 pa = *(const u16 *)(p + kPairA), pb = *(const u16 *)(p + kPairB);
                if (!(pa >= 1000 || (pb >= 1000 && !(*(const u32 *)(p + kPairFlags) & 0xf000)))) continue;
                const void *unit = *(const void *const *)p;
                u32 j = 0;
                while (j < count && g_ents[j].unit != unit) j++;
                if (j < count) {
                    if (pa > g_ents[j].a) g_ents[j].a = pa;
                    if (pb > g_ents[j].b) g_ents[j].b = pb;
                } else if (count < kMaxEntries) {
                    g_ents[count].unit = unit;
                    g_ents[count].a = pa;
                    g_ents[count].b = pb;
                    count++;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g.collect_failed++;
        return 0;
    }
    return count;
}

// Joining game: the host's list in place of this game's side list (only units this game counts as enemies).
static void put_host_list()
{
    u32 rn;
    char *r0 = records(rn);
    if (!r0 || rn > kMaxRecords) return;
    // the engine's memory is read before the lock is taken (a fault in the 2026 step must not leave it held)
    std::vector<std::pair<const void *, EntityKey>> enemies;
    for (u32 i = 0; i < rn; i++) {
        char *r = r0 + (size_t)i * g.rec_size;
        const void *u = *(const void **)(r + g.r_unit);
        EntityKey key;
        if (r[g.r_enemy] && u && g.world->key_of(u, key)) enemies.push_back({ u, key });
    }
    std::vector<Put> ents;
    {
        std::lock_guard<std::mutex> lock(g.mutex);
        for (auto &e : enemies) {
            auto it = g.host.find(e.second);
            if (it == g.host.end() || !(it->second.first >= 1000 || it->second.second >= 1000)) continue;
            ents.push_back({ e.first, it->second.first * 0.001f, it->second.second * 0.001f });
        }
    }
    std::sort(ents.begin(), ents.end(), [](const Put &x, const Put &y) { return (size_t)x.unit < (size_t)y.unit; });
    char *list = g.vm + g.side_list;
    u32 n = (u32)ents.size();
    if (n > *(u32 *)(list + 16) && !list_reserve(list, n)) n = *(u32 *)(list + 16);
    char *d = *(char **)list;
    for (u32 k = 0; d && k < n; k++) {
        memcpy(d + (size_t)k * 24, &ents[k].unit, 8);
        memcpy(d + (size_t)k * 24 + 8, &ents[k].unit, 8);
        memcpy(d + (size_t)k * 24 + 16, &ents[k].a, 4);
        memcpy(d + (size_t)k * 24 + 20, &ents[k].b, 4);
    }
    *(u32 *)(list + 12) = d ? n : 0;
    if (!g.step_build) *(u32 *)(g.vm + g.sel_list + 12) = 0;     // (2026 only times units by it)
    g.put++;
    g.entries += n;
}

static void tick_hook(char *vm, float dt)
{
    if (vm == g.vm && g.using_host) put_host_list();
    g.tick(vm, dt);
}

// The 2026 step, as the game does it, with the host's list put in after the build.
static void step_body(char *vm, float dt)
{
    float t = dt + *(float *)(vm + g.timer);
    *(float *)(vm + g.timer) = t;
    if (!(t > *g.half)) return;
    *(float *)(vm + g.timer) = 0;
    g.build(vm, 0);
    put_host_list();
    g.steps++;
    g.states(vm, t);
    void *gs = *(void **)(vm + kGameSpec);
    char all = ((char (*)(void *))vslot(gs, kSpecSlotA))(gs) || ((char (*)(void *))vslot(gs, kSpecSlotB))(gs);
    u32 rn;
    char *r = records(rn);
    char *end = r + (size_t)g.rec_size * rn;
    for (; r && r != end; r += g.rec_size) {
        void *u = *(void **)(r + g.r_unit);
        if (r[g.r_noobs] && !((char (*)(void *))vslot(u, kUnitKeep))(u)) {
            memcpy(r + kRecA, g.zero4, 16);
            r[kRecIdent] = 0;
            continue;
        }
        if (!g.show(vm, r, all)) continue;
        float secs = *g.longer;
        if (r[g.r_enemy] && !r[g.r_noobs] && !((int (*)(void *))vslot(u, kUnitLong))(u) && !vm[kBlock] && !vm[kBlock + 1] &&
            (u8)(r[kRecState] - 1) <= 2 && !vm[kBlock + 4])
            secs = *g.shorter;
        ((void (*)(void *, float))vslot(u, kUnitShow))(u, secs);
        g.shows++;
    }
}

static void step_hook(char *vm, float dt)
{
    if (vm != g.vm || !g.using_host) { g.step(vm, dt); return; }
    __try {
        step_body(vm, dt);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g.step_failed++;
    }
}

// ---------------------------------------------------------------- setup
static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineSight::EngineSight(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g.world = &world_;
    g.recs = opt_field(db_, "visman.records");
    g.rec_size = opt_field(db_, "visman.record_size");
    g.r_unit = opt_field(db_, "vrec.unit");
    g.r_side = opt_field(db_, "vrec.side");
    g.r_enemy = opt_field(db_, "vrec.enemy");
    g.r_own = opt_field(db_, "vrec.own");
    g.r_noobs = opt_field(db_, "vrec.noobs");
    g.battle = opt_field(db_, "visman.battle");
    g.timer = opt_field(db_, "visman.timer");
    g.side_list = opt_field(db_, "visman.side_list");
    g.sel_list = opt_field(db_, "visman.sel_list");
    g.step_build = opt_field(db_, "visman.step_build") != 0;
}

EngineSight::~EngineSight()
{
    std::lock_guard<std::mutex> lock(g.mutex);
    g.using_host = false;
    g.host.clear();
    g.vm = nullptr;
    g.world = nullptr;
}

bool EngineSight::ok() const { return g.vm != nullptr; }

static double seconds_now()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The manager may come after the battle's objects: looked for again twice a second until it is there (for 20 tries).
void EngineSight::update()
{
    if (g.vm || tries_ >= 20) return;
    double now = seconds_now();
    if (tries_ && now < next_try_) return;
    next_try_ = now + 0.5;
    tries_++;
    install();
}

void EngineSight::install()
{
    bool fields = g.recs && g.rec_size > g.r_noobs && g.r_unit && g.r_side && g.r_enemy && g.r_own && g.r_noobs && g.battle &&
                  g.timer && g.side_list && g.sel_list;
    engine::ObjMan *om = world_.objman();
    Object *vm = om && fields ? engine::find_object(om, "i_visman", "visman") : nullptr;
    if (!vm && fields && tries_ < 20) return;
    tries_ = 20;
    CodeSite vt = db_.code("visman_vtable"), tick = db_.code("visman_tick");
    bool known = vm && vt.address && (u8 *)vm->vtbl == vt.address && tick.address;
    CodeSite step;
    if (known && g.step_build) {
        step = db_.code("visman_step");
        g.build = (VisBuild)db_.code("visman_build").address;
        g.states = (VisStep)db_.code("visman_states").address;
        g.show = (VisShow)db_.code("visman_show").address;
        g.zero4 = db_.code("visman_zero4").address;
        g.half = (const float *)db_.code("visman_half").address;
        g.shorter = (const float *)db_.code("visman_short").address;
        g.longer = (const float *)db_.code("visman_long").address;
        known = step.address && g.build && g.states && g.show && g.zero4 && g.half && g.shorter && g.longer && *g.half == 0.5f &&
                *g.shorter == 2.0f && *g.longer == 10.0f;
    }
    if (!known) {
        FL_WARN("sight: the visibility manager is not known in this build - each game spots the enemy itself");
        return;
    }
    Feature f("sight", hooks_);
    f.detour("visman_tick", tick, (void *)tick_hook, (void **)&g.tick);
    if (g.step_build) f.detour("visman_step", step, (void *)step_hook, (void **)&g.step);
    if (!f.commit()) {
        FL_WARN("sight: could not be hooked - each game spots the enemy itself");
        return;
    }
    g.vm = (char *)vm;
    FL_INFO("sight: what each player sees of the enemy is the host's spotting");
}

// ---------------------------------------------------------------- ISight
u32 EngineSight::generation()
{
    if (!g.vm || !*(int *)(g.vm + g.battle)) return 0;
    float timer = *(float *)(g.vm + g.timer);
    if (!generation_ || timer < timer_seen_) generation_++;        // (the first: a list at once)
    timer_seen_ = timer;
    return generation_;
}

bool EngineSight::build(bool own_side, std::vector<SightEntry> &out)
{
    out.clear();
    if (!g.vm) return false;
    u32 rn;
    char *r0 = records(rn);
    u32 side = 0;
    size_t flag = own_side ? g.r_own : g.r_enemy;
    for (u32 i = 0; r0 && i < rn && i < kMaxRecords && !side; i++)
        if (r0[(size_t)i * g.rec_size + flag]) side = *(u32 *)(r0 + (size_t)i * g.rec_size + g.r_side);
    if (!side) return true;                        // (nobody on that side: an empty list)
    u32 n = collect(side);
    for (u32 i = 0; i < n; i++) {
        SightEntry e;
        if (!world_.key_of(g_ents[i].unit, e.unit)) continue;
        e.a = g_ents[i].a;
        e.b = g_ents[i].b;
        out.push_back(e);
    }
    return true;
}

void EngineSight::use(const std::vector<SightEntry> *list)
{
    std::lock_guard<std::mutex> lock(g.mutex);
    g.host.clear();
    if (list)
        for (const SightEntry &e : *list) g.host[e.unit] = { e.a, e.b };
    g.using_host = list != nullptr;          // (the hooks only run once the manager is hooked)
}

}  // namespace fl
