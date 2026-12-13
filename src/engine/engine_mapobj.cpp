#include "engine_mapobj.h"
#include "abi.h"
#include "../core/log.h"
#include <atomic>
#include <chrono>
#include <cstring>
#include <windows.h>

namespace fl {

using engine::Object;
using engine::readable;

typedef double (*ObjHit)(void *orender, u32 index, void *hit);
typedef void (*Bounds)(void *, void *);
typedef void (*SetActive)(void *orender, u32 index, u8 on);
typedef void (*Destroyed)(void *orender, u32 index);
typedef void (*Place)(void *scene, u32 handle, const float *matrix);

// The hit the game's own shells make: its energy, the unit that fired, 1 for a blast.
struct ObjectHit { float energy, f4, f8, f12; void *unit; u32 flags, pad; };

namespace {
struct Fields {
    size_t pool = 0, stored = 0, stored_size = 0, scene = 0, slot_active = 0, slot_destroyed = 0, slot_place = 0;
    size_t size = 0, matrix = 0, owner = 0, hitfn = 0, type = 0, body = 0, index = 0, id = 0, level = 0, cell = 0;
    size_t scene_handle = 0, health = 0, state = 0;
    size_t strength = 0, strength_blast = 0, health0 = 0, kind = 0, destructible = 0, blast_only = 0;
};
struct Globals {
    char *orender = nullptr;
    ObjHit hit = nullptr;
    Bounds bounds = nullptr;
    std::atomic<bool> follow{ false };
    SRWLOCK lock = SRWLOCK_INIT;
    std::vector<u32> hit_list;
    std::atomic<u64> dropped{ 0 };
    u64 stored_dropped = 0;
    Fields f;
};
Globals g;
thread_local bool t_applying = false;
}  // namespace

static char *pool(u32 &n)
{
    if (!g.orender || !readable(g.orender + g.f.pool, 16)) return nullptr;
    char *base = *(char **)(g.orender + g.f.pool);
    n = *(u32 *)(g.orender + g.f.pool + 12);
    if (!base || !n || n >= 1000000 || !readable(base, (size_t)n * g.f.size)) return nullptr;
    return base;
}

// The hit, detoured: a following game's own hits on the map's objects are dropped (the host's come instead); else an
// object hit is noted for the host's look at what the hit did to it.
static double hit_hook(void *orender, u32 index, void *hit)
{
    if (!t_applying && g.follow.load(std::memory_order_relaxed)) { g.dropped++; return 0.0; }
    double r = g.hit(orender, index, hit);
    if (orender == g.orender && !t_applying) {
        AcquireSRWLockExclusive(&g.lock);
        if (g.hit_list.size() < 65536) g.hit_list.push_back(index);
        ReleaseSRWLockExclusive(&g.lock);
    }
    return r;
}

// ---------------------------------------------------------------- reading (no C++ objects: SEH frames)
static int read_object(u32 index, ObjectState *s)
{
    u32 n;
    char *base = pool(n);
    if (!base || index >= n) return -1;
    __try {
        const u8 *o = (const u8 *)base + (size_t)index * g.f.size;
        const u8 *type = *(const u8 *const *)(o + g.f.type);
        u32 id = *(const u32 *)(o + g.f.id);
        if (!type || !id) return -1;
        s->cell = o[g.f.cell];
        s->id = id;
        s->state = o[g.f.state];
        s->level = o[g.f.level];
        s->health = *(const float *)(o + g.f.health);
        const float *m = (const float *)(o + g.f.matrix);
        for (int row = 0; row < 4; row++)
            for (int c = 0; c < 3; c++) s->matrix[3 * row + c] = m[4 * row + c];
        if (!(s->state & 0x2c) && !s->level && !(s->health < *(const float *)(type + g.f.health0) - 0.01f)) return 0;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// The energy of a collapse that the game stored to replay: only the host's states take a building further.
static bool drop_stored(u32 index)
{
    char *list = *(char **)(g.orender + g.f.stored);
    u32 *n = (u32 *)(g.orender + g.f.stored + 12);
    if (!list || *n > 100000 || !readable(list, (size_t)*n * g.f.stored_size)) return false;
    for (u32 i = 0; i < *n; i++)
        if (*(u32 *)(list + (size_t)i * g.f.stored_size) == index) {
            memmove(list + (size_t)i * g.f.stored_size, list + (size_t)(i + 1) * g.f.stored_size, (size_t)(*n - i - 1) * g.f.stored_size);
            --*n;
            return true;
        }
    return false;
}

static u32 apply_object(u32 index, const ObjectState *host)
{
    u32 n, did = 0;
    char *base = pool(n);
    if (!base || index >= n) return 0;
    u8 *o = (u8 *)base + (size_t)index * g.f.size;
    __try {
        const u8 *type = *(const u8 *const *)(o + g.f.type);
        if (!type) return 0;
        u8 st = o[g.f.state], lv = o[g.f.level];
        int kind = *(const int *)(type + g.f.kind);
        bool gone_there = host->gone(), gone_here = (st & ObjectState::kGone) == ObjectState::kGone;
        bool building = kind == 2 || (g.f.body && kind == 3 && *(void *const *)(o + g.f.body));
        if (host->level > lv || (gone_there && !gone_here)) {
            if (building) {
                if (!gone_here && type[g.f.destructible]) {
                    // a hit that takes its health to nothing at once: the game collapses it (a damage level) and puts its
                    // ruin in its place, as in the host's game (no random number is drawn without the blast flag; a
                    // building that only collapses from blasts gets that flag)
                    ObjectHit h = {};
                    bool blast = type[g.f.blast_only] != 0;
                    float strength = *(const float *)(type + (blast ? g.f.strength_blast : g.f.strength));
                    float hp = *(const float *)(o + g.f.health);
                    float need = (blast ? hp / 0.75f : hp) + 0.1f * strength;
                    h.energy = (need > strength ? need : strength) * 1.05f + 1.0f;
                    h.flags = blast ? 1u : 0u;
                    t_applying = true;
                    g.hit(g.orender, index, &h);
                    t_applying = false;
                    g.stored_dropped += drop_stored(index);
                    did |= kObjCollapsed;
                }
            } else if (gone_there && !gone_here) {
                void **vt = *(void ***)g.orender;
                ((SetActive)vt[g.f.slot_active])(g.orender, index, 0);
                ((Destroyed)vt[g.f.slot_destroyed])(g.orender, index);
                did |= kObjHidden;
            }
            return did;
        }
        if (host->moved() && host->level == lv) {
            float *m = (float *)(o + g.f.matrix), d = 0;
            for (int row = 0; row < 4; row++)
                for (int c = 0; c < 3; c++) {
                    float x = host->matrix[3 * row + c] - m[4 * row + c];
                    d += x * x;
                }
            if (d > 1e-8f) {
                for (int row = 0; row < 4; row++)
                    for (int c = 0; c < 3; c++) m[4 * row + c] = host->matrix[3 * row + c];
                void *scene = *(void **)(g.orender + g.f.scene);
                if (scene) ((Place)(*(void ***)scene)[g.f.slot_place])(scene, *(u32 *)(o + g.f.scene_handle), m);
                o[g.f.state] |= ObjectState::kChanged;
                g.bounds(nullptr, o);
                did |= kObjMoved;
            } else {
                o[g.f.state] |= ObjectState::kChanged;   // (changed there, its place the same: changed here too)
            }
        }
        if (host->health < *(float *)(o + g.f.health) - 0.01f) {
            *(float *)(o + g.f.health) = host->health;
            did |= kObjHealth;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        t_applying = false;
    }
    return did;
}

// ---------------------------------------------------------------- setup
static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineMapObjects::EngineMapObjects(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g.orender = nullptr;
    g.follow = false;
    Fields &f = g.f;
    f.pool = opt_field(db_, "or.pool");
    f.stored = opt_field(db_, "or.stored");
    f.stored_size = opt_field(db_, "or.stored_size");
    f.scene = opt_field(db_, "or.scene");
    f.slot_active = opt_field(db_, "or.slot_active");
    f.slot_destroyed = opt_field(db_, "or.slot_destroyed");
    f.slot_place = opt_field(db_, "scene.slot_place");
    f.size = opt_field(db_, "obj.size");
    f.matrix = opt_field(db_, "obj.matrix");
    f.owner = opt_field(db_, "obj.owner");
    f.hitfn = opt_field(db_, "obj.hitfn");
    f.type = opt_field(db_, "obj.type");
    f.body = opt_field(db_, "obj.body");                // (2026 only)
    f.index = opt_field(db_, "obj.index");
    f.id = opt_field(db_, "obj.id");
    f.level = opt_field(db_, "obj.level");
    f.cell = opt_field(db_, "obj.cell");
    f.scene_handle = opt_field(db_, "obj.scene");
    f.health = opt_field(db_, "obj.health");
    f.state = opt_field(db_, "obj.state");
    f.strength = opt_field(db_, "otype.strength");
    f.strength_blast = opt_field(db_, "otype.strength_blast");
    f.health0 = opt_field(db_, "otype.health0");
    f.kind = opt_field(db_, "otype.kind");
    f.destructible = opt_field(db_, "otype.destructible");
    f.blast_only = opt_field(db_, "otype.blast_only");
}

EngineMapObjects::~EngineMapObjects()
{
    g.follow = false;
    g.orender = nullptr;
    AcquireSRWLockExclusive(&g.lock);
    g.hit_list.clear();
    ReleaseSRWLockExclusive(&g.lock);
}

bool EngineMapObjects::ok() const { return g.orender != nullptr; }

void EngineMapObjects::update()
{
    if (!g.orender && search_.due()) install();
}

// Every object the pool's sample names carries the game's hit, this orender and its own index.
static bool pool_as_expected(char *orender, void *hitfn, u32 &n, u32 &good, u32 &checked)
{
    g.orender = orender;
    char *base = pool(n);
    g.orender = nullptr;
    good = checked = 0;
    if (!base) return false;
    __try {
        for (u32 i = 0; i < n && checked < 256; i += n / 256 + 1, checked++) {
            char *e = base + (size_t)i * g.f.size;
            good += *(void **)(e + g.f.hitfn) == hitfn && *(char **)(e + g.f.owner) == orender && *(u32 *)(e + g.f.index) == i;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return good * 10 >= checked * 9;
}

void EngineMapObjects::install()
{
    const Fields &f = g.f;
    bool fields = f.pool && f.stored && f.stored_size && f.scene && f.slot_active && f.slot_destroyed && f.slot_place && f.size &&
                  f.matrix && f.owner && f.hitfn && f.type && f.index && f.id && f.level && f.cell && f.scene_handle && f.health &&
                  f.state && f.strength && f.strength_blast && f.health0 && f.kind && f.destructible && f.blast_only && f.state < f.size;
    engine::ObjMan *om = world_.objman();
    Object *o = om && fields ? engine::find_object(om, "i_orender", "orender") : nullptr;
    if (!o && fields) { search_.not_yet("objects: the map's objects"); return; }
    CodeSite vt = db_.code("orender_vtable"), hit = db_.code("orender_hit"), bounds = db_.code("orender_bounds");
    u32 n = 0, good = 0, checked = 0;
    bool known = o && vt.address && (u8 *)o->vtbl == vt.address && hit.address && bounds.address;
    if (known) {
        known = pool_as_expected((char *)o, hit.address, n, good, checked);
        if (!known && !checked) { search_.not_yet("objects: the list of the map's objects"); return; }      // (the map is still loading)
    }
    search_.end();
    if (!known) {
        FL_WARN("objects: the map's objects are not known in this build (%s; %u of %u as expected) - each game works out its own",
                unknown_reason(fields, o, vt).c_str(), good, checked);
        return;
    }
    g.bounds = (Bounds)bounds.address;
    if (!Feature("objects", hooks_).detour("orender_hit", hit, (void *)hit_hook, (void **)&g.hit).commit()) {
        FL_WARN("objects: the hit could not be hooked - each game works out its own map objects");
        return;
    }
    g.orender = (char *)o;
    FL_INFO("objects: what happens to the map's %u objects is the host's", n);
}

// ---------------------------------------------------------------- IMapObjects
u32 EngineMapObjects::count()
{
    u32 n;
    return pool(n) ? n : 0;
}

int EngineMapObjects::read(u32 index, ObjectState &s) { return read_object(index, &s); }

void EngineMapObjects::hits(std::vector<u32> &out)
{
    AcquireSRWLockExclusive(&g.lock);
    out.swap(g.hit_list);
    g.hit_list.clear();
    ReleaseSRWLockExclusive(&g.lock);
}

void EngineMapObjects::follow(bool on)
{
    g.follow = on;                                       // (the hook only runs once installed)
    if (!on) {
        u64 d = g.dropped.exchange(0);
        if (d) FL_INFO("objects: %llu hits of this game's own were left to the host, %llu stored hits dropped", d, g.stored_dropped);
    }
}

bool EngineMapObjects::find(u8 cell, u32 id, u32 &index)
{
    u32 n;
    char *base = pool(n);
    if (!base) return false;
    u64 key = (u64)id << 8 | cell;
    for (int pass = 0; pass < 2; pass++) {
        if (index_n_ == n) {
            auto it = index_.find(key);
            if (it != index_.end() && it->second < n && *(u32 *)(base + (size_t)it->second * g.f.size + g.f.id) == id &&
                (u8)base[(size_t)it->second * g.f.size + g.f.cell] == cell) {
                index = it->second;
                return true;
            }
        }
        double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (pass || (index_n_ == n && now - index_at_ < 1)) return false;     // (built again at most once a second)
        index_.clear();
        index_.reserve(n);
        index_n_ = n;
        index_at_ = now;
        for (u32 i = 0; i < n; i++) {
            const char *e = base + (size_t)i * g.f.size;
            u32 oid = *(const u32 *)(e + g.f.id);
            if (oid) index_[(u64)oid << 8 | (u8)e[g.f.cell]] = i;
        }
    }
    return false;
}

u32 EngineMapObjects::apply(u32 index, const ObjectState &host) { return g.orender ? apply_object(index, &host) : 0; }

}  // namespace fl
