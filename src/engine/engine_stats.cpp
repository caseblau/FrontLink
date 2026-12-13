#include "engine_stats.h"
#include "abi.h"
#include "manager_search.h"
#include "../core/log.h"
#include <atomic>
#include <cstring>
#include <mutex>
#include <windows.h>

namespace fl {

using engine::Object;
using engine::readable;

typedef void (*HitFn)(char *stat, char *record, int number);
typedef void (*FlagsFn)(char *stat, u32 key, int unit, const void *flags);
typedef void (*CountFn)(char *stat, u32 key, u8 which);
typedef void (*KillFn)(char *stat, Object *killer, Object *victim, u8 which);   // (the killer first)

namespace {
struct Globals {
    HitFn hit = nullptr;
    FlagsFn flags = nullptr;
    CountFn count = nullptr, count2 = nullptr;
    KillFn kill = nullptr;
    EngineWorld *world = nullptr;
    char *stat = nullptr;
    bool installed = false;
    std::atomic<bool> follow{ false };
    std::mutex lock;
    std::vector<StatEvent> out;
    std::atomic<u64> dropped{ 0 };
    size_t hit_size = 0, hit_ammo = 0, hit_desc2 = 0, hit_part = 0, hit_victim = 0, flags_size = 0;
};
Globals g;
thread_local bool t_applying = false;
}  // namespace

// The hooks: a following game's own calls are dropped; otherwise noted (outside a replay) and run.
static bool drop() { return !t_applying && g.follow.load(std::memory_order_relaxed); }
static void note(StatEvent &&e)
{
    std::lock_guard<std::mutex> l(g.lock);
    if (g.out.size() < 65536) g.out.push_back(std::move(e));
}

static Object *unit_of(u32 id)
{
    Object *u = g.world->object_of(make_key(ENTITY_VEHICLE, id));
    return u ? u : g.world->object_of(make_key(ENTITY_SOLDIER, id));
}

// the part struck, as hits.h has it: its place in the unit's part list (the node as a check), or the raw handle
static void part_ref(const Object *unit, u32 handle, StatEvent &e)
{
    if (handle == 0xffffffffu) { e.part = PartRef::None; return; }
    const u32 *first = nullptr;
    u32 count = 0;
    size_t stride = 0;
    if (unit && g.world->part_handles(unit, first, count, stride))
        for (u32 i = 0; i < count; i++)
            if (first[i * stride] == handle) {
                e.part = PartRef::Index;
                e.part_index = i;
                e.part_value = handle & 0x3ff;
                return;
            }
    e.part = PartRef::Raw;
    e.part_value = handle;
}

static bool part_here(const Object *unit, const StatEvent &e, u32 &handle)
{
    handle = 0xffffffffu;
    if (e.part == PartRef::None) return true;
    const u32 *first = nullptr;
    u32 count = 0;
    size_t stride = 0;
    if (!unit || !g.world->part_handles(unit, first, count, stride)) return false;
    if (e.part == PartRef::Index) {
        if (e.part_index >= count || (first[e.part_index * stride] & 0x3ff) != e.part_value) return false;
        handle = first[e.part_index * stride];
        return true;
    }
    for (u32 i = 0; i < count; i++)
        if (first[i * stride] >> 10 == e.part_value >> 10) { handle = e.part_value; return true; }
    return false;
}

static void hit_hook(char *stat, char *record, int number)
{
    if (drop()) { g.dropped++; return; }
    if (!t_applying && readable(record, g.hit_size)) {
        StatEvent e;
        e.kind = StatKind::Hit;
        e.arg = (u32)number;
        e.bytes.assign(record, record + g.hit_size);
        void *ammo = *(void **)(record + g.hit_ammo), *desc2 = *(void **)(record + g.hit_desc2);
        e.ammo = readable(ammo, 0x10) ? g.world->desc_id(ammo) : kNoDesc;
        e.desc2 = readable(desc2, 0x10) ? g.world->desc_id(desc2) : kNoDesc;
        memset(e.bytes.data() + g.hit_ammo, 0, 8);
        memset(e.bytes.data() + g.hit_desc2, 0, 8);
        u32 part, victim;
        memcpy(&part, record + g.hit_part, 4);
        memcpy(&victim, record + g.hit_victim, 4);
        part_ref(unit_of(victim), part, e);
        note(std::move(e));
    }
    g.hit(stat, record, number);
}

static void flags_hook(char *stat, u32 key, int unit, const void *flags)
{
    if (drop()) { g.dropped++; return; }
    if (!t_applying && readable(flags, g.flags_size)) {
        StatEvent e;
        e.kind = StatKind::Flags;
        e.key = key;
        e.arg = (u32)unit;
        e.bytes.assign((const u8 *)flags, (const u8 *)flags + g.flags_size);
        note(std::move(e));
    }
    g.flags(stat, key, unit, flags);
}

static void count_event(StatKind kind, u32 key, u8 which)
{
    StatEvent e;
    e.kind = kind;
    e.key = key;
    e.arg = which;
    note(std::move(e));
}
static void count_hook(char *stat, u32 key, u8 which)
{
    if (drop()) { g.dropped++; return; }
    if (!t_applying) count_event(StatKind::Count, key, which);
    g.count(stat, key, which);
}
static void count2_hook(char *stat, u32 key, u8 which)
{
    if (drop()) { g.dropped++; return; }
    if (!t_applying) count_event(StatKind::Count2, key, which);
    g.count2(stat, key, which);
}

static void kill_hook(char *stat, Object *killer, Object *victim, u8 which)
{
    if (drop()) { g.dropped++; return; }
    StatEvent e;
    if (!t_applying && killer && victim && g.world->key_of(killer, e.killer) && g.world->key_of(victim, e.victim)) {
        e.kind = StatKind::Kill;
        e.arg = which;
        note(std::move(e));
    }
    g.kill(stat, killer, victim, which);
}

// ---------------------------------------------------------------- setup
static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineStats::EngineStats(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g.world = &world_;
    g.stat = nullptr;
    g.follow = false;
    {
        std::lock_guard<std::mutex> l(g.lock);
        g.out.clear();
    }
    g.hit_size = opt_field(db_, "stat.hit_size");
    g.hit_ammo = opt_field(db_, "stat.hit_ammo");
    g.hit_desc2 = opt_field(db_, "stat.hit_desc2");
    g.hit_part = opt_field(db_, "stat.hit_part");
    g.hit_victim = opt_field(db_, "stat.hit_victim");
    g.flags_size = opt_field(db_, "stat.flags_size");
    bool fields = g.hit_size && g.hit_size <= kStatHitMax && g.hit_size % 4 == 0 && g.hit_ammo + 8 <= g.hit_size &&
                  g.hit_desc2 + 8 <= g.hit_size && g.hit_part + 4 <= g.hit_size && g.hit_victim + 4 <= g.hit_size &&
                  g.flags_size == kStatFlagsSize && db_.has_field("stat.slot_hit") && db_.has_field("stat.slot_flags") &&
                  db_.has_field("stat.slot_count") && db_.has_field("stat.slot_kill") && db_.has_field("stat.slot_count2");
    CodeSite vt = db_.code("statistic_vtable");
    void *fh = db_.code("statistic_hit").address, *ff = db_.code("statistic_flags").address, *fc = db_.code("statistic_count").address;
    void *fk = db_.code("statistic_kill").address, *fc2 = db_.code("statistic_count2").address;
    if (!fields || !vt.address || !fh || !ff || !fc || !fk || !fc2) {
        FL_WARN("stats: the statistics object is not known in this build (%s) - each game counts its own battle statistics",
                unknown_reason(fields, nullptr, vt).c_str());
        return;
    }
    void **v = (void **)vt.address;
    if (!Feature("stats", hooks_)
             .vtable("statistic_hit", v, (int)db_.field("stat.slot_hit"), fh, (void *)hit_hook, (void **)&g.hit)
             .vtable("statistic_flags", v, (int)db_.field("stat.slot_flags"), ff, (void *)flags_hook, (void **)&g.flags)
             .vtable("statistic_count", v, (int)db_.field("stat.slot_count"), fc, (void *)count_hook, (void **)&g.count)
             .vtable("statistic_kill", v, (int)db_.field("stat.slot_kill"), fk, (void *)kill_hook, (void **)&g.kill)
             .vtable("statistic_count2", v, (int)db_.field("stat.slot_count2"), fc2, (void *)count2_hook, (void **)&g.count2)
             .commit()) {
        FL_WARN("stats: could not be hooked - each game counts its own battle statistics");
        return;
    }
    g.installed = true;
    FL_INFO("stats: the battle statistics (who hit and destroyed what) are the host's game's");
}

EngineStats::~EngineStats()
{
    u64 d = g.dropped.exchange(0);
    if (d) FL_INFO("stats: %llu statistics calls of this game's own were left to the host", d);
    g.follow = false;
    g.world = nullptr;
    g.stat = nullptr;
}

bool EngineStats::ok() const { return g.installed; }

void EngineStats::taken(std::vector<StatEvent> &out)
{
    std::lock_guard<std::mutex> l(g.lock);
    out.swap(g.out);
    g.out.clear();
}

void EngineStats::follow(bool on) { g.follow = on && g.installed; }

StatDone EngineStats::apply(const StatEvent &e)
{
    if (!g.installed) return StatDone::NotReady;
    if (!g.stat && world_.objman()) g.stat = (char *)engine::find_object(world_.objman(), "i_statistic", "statistic");
    if (!g.stat) return StatDone::NotReady;
    StatDone r = StatDone::Done;
    t_applying = true;
    switch (e.kind) {
    case StatKind::Hit: {
        if (e.bytes.size() != g.hit_size) { r = StatDone::Missing; break; }
        alignas(16) u8 rec[kStatHitMax + 16] = {};
        memcpy(rec, e.bytes.data(), g.hit_size);
        void *ammo = e.ammo == kNoDesc ? nullptr : world_.desc_ptr(e.ammo);
        void *desc2 = e.desc2 == kNoDesc ? nullptr : world_.desc_ptr(e.desc2);
        memcpy(rec + g.hit_ammo, &ammo, 8);
        memcpy(rec + g.hit_desc2, &desc2, 8);
        u32 victim, part;
        memcpy(&victim, rec + g.hit_victim, 4);
        if (!part_here(unit_of(victim), e, part)) part = 0xffffffffu;
        memcpy(rec + g.hit_part, &part, 4);
        if (!ammo) { r = StatDone::Missing; break; }  // (the routine wants one)
        g.hit(g.stat, (char *)rec, (int)e.arg);
        break;
    }
    case StatKind::Flags:
        if (e.bytes.size() != g.flags_size) { r = StatDone::Missing; break; }
        g.flags(g.stat, e.key, (int)e.arg, e.bytes.data());
        break;
    case StatKind::Count: g.count(g.stat, e.key, (u8)e.arg); break;
    case StatKind::Count2: g.count2(g.stat, e.key, (u8)e.arg); break;
    case StatKind::Kill: {
        Object *killer = world_.object_of(e.killer), *victim = world_.object_of(e.victim);
        if (!killer || !victim) { r = StatDone::Missing; break; }
        g.kill(g.stat, killer, victim, (u8)e.arg);
        break;
    }
    }
    t_applying = false;
    return r;
}

}  // namespace fl
