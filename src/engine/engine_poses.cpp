#include "engine_poses.h"
#include "../core/log.h"
#include <atomic>
#include <chrono>
#include <cstring>

namespace fl {

using engine::Object;
using engine::readable;

// the record's fields (the same in every known build)
static const size_t kGroup = 0x70, kWant = 0xa8, kD4 = 0xd4, kP100 = 0x100, kPlay = 0x104, kVariant = 0x10c, kP114 = 0x114;
static const size_t kA = 0x11c, kP128 = 0x128, kB136 = 0x136, kB139 = 0x139;
static const u32 kMaxHandles = 100000;

// ---------------------------------------------------------------- the setters' hooks
typedef u64 (*SetU)(char *, u32, u32);
typedef void (*SetF)(char *, u32, float);
typedef u32 (*Pick)(char *, u32, const char *);
typedef void (*Set0)(char *, u32);
typedef void (*Set14)(char *, u32, u8, float, float, float);
typedef void (*SetB)(char *, u32, u8);

static std::atomic<u8> g_followed[kMaxHandles];
static std::atomic<u64> g_dropped{ 0 }, g_own_rate{ 0 };
static bool g_own_pose_rate;
static SetU g_o4, g_o10, g_o12, g_o21;
static SetF g_o8, g_o16, g_o20;
static Pick g_o11;
static Set0 g_o13;
static Set14 g_o14;
static SetB g_o26;

static inline bool held(u32 h)
{
    if (h >= kMaxHandles || !g_followed[h].load(std::memory_order_relaxed)) return false;
    g_dropped.fetch_add(1, std::memory_order_relaxed);
    return true;
}
static u64 h4(char *m, u32 h, u32 v) { return held(h) ? 0 : g_o4(m, h, v); }
static u64 h10(char *m, u32 h, u32 v) { return held(h) ? 0 : g_o10(m, h, v); }
static u64 h12(char *m, u32 h, u32 v) { return held(h) ? 0 : g_o12(m, h, v); }
static u64 h21(char *m, u32 h, u32 v) { return held(h) ? 0 : g_o21(m, h, v); }
static void h8(char *m, u32 h, float v)
{
    if (h < kMaxHandles && g_followed[h].load(std::memory_order_relaxed)) {
        if (!g_own_pose_rate) { g_dropped.fetch_add(1, std::memory_order_relaxed); return; }
        g_own_rate.fetch_add(1, std::memory_order_relaxed);         // (this game's camera's: its own)
    }
    g_o8(m, h, v);
}
static void h16(char *m, u32 h, float v) { if (!held(h)) g_o16(m, h, v); }
static void h20(char *m, u32 h, float v) { if (!held(h)) g_o20(m, h, v); }
static void h13(char *m, u32 h) { if (!held(h)) g_o13(m, h); }
static void h14(char *m, u32 h, u8 f, float a, float b, float c) { if (!held(h)) g_o14(m, h, f, a, b, c); }
static void h26(char *m, u32 h, u8 v) { if (!held(h)) g_o26(m, h, v); }

// ---------------------------------------------------------------- setup
static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EnginePoses::EnginePoses(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    records_ = opt_field(db_, "anim.records");
    record_size_ = opt_field(db_, "anim.record_size");
    handle_ = opt_field(db_, "human.anim");
    dir8_ = opt_field(db_, "human.dir8");
    lie_ = opt_field(db_, "human.lie");
    heading1_ = opt_field(db_, "human.heading1");
    heading2_ = opt_field(db_, "human.heading2");
    weapons_ = opt_field(db_, "techn.weapons");
    weapon_size_ = opt_field(db_, "weapon.size");
    weapon_angles_ = opt_field(db_, "weapon.angles");
    g_own_pose_rate = opt_field(db_, "anim.own_pose_rate") != 0;
}

EnginePoses::~EnginePoses()
{
    for (u32 h : followed_) g_followed[h].store(0, std::memory_order_relaxed);
}

void EnginePoses::install()
{
    guns_ok_ = weapons_ && weapon_size_ && weapon_angles_ && weapon_angles_ + 8 <= weapon_size_;
    if (!guns_ok_) FL_WARN("poses: gun angles are not mapped for this build - each game turns its own guns");
    update();
}

// The animation manager may come after the battle's objects: looked for again a few times a second until it is there
// (for 20 tries), then hooked once.
void EnginePoses::update()
{
    if (anim_ok_ || tries_ >= 20) return;
    auto now = std::chrono::steady_clock::now();
    if (tries_ && now < next_try_) return;
    next_try_ = now + std::chrono::milliseconds(500);
    tries_++;
    bool fields = records_ && record_size_ >= kB139 + 1 && handle_ && dir8_ && lie_ && heading1_ && heading2_;
    engine::ObjMan *om = world_.objman();
    Object *mgr = om && fields ? engine::find_object(om, "i_animch", "animch") : nullptr;
    if (!mgr && fields && tries_ < 20) return;
    CodeSite vt = db_.code("anim_vtable");
    static const int named[11] = { 4, 8, 10, 11, 12, 13, 14, 16, 20, 21, 26 };
    int slot[11];
    void *fn[11];
    bool known = mgr && vt.address && (u8 *)mgr->vtbl == vt.address;
    char name[32];
    for (int i = 0; known && i < 11; i++) {
        snprintf(name, sizeof name, "anim.slot%d", named[i]);
        if (!db_.has_field(name)) { known = false; break; }
        slot[i] = (int)db_.field(name);
        snprintf(name, sizeof name, "anim_fn%d", named[i]);
        fn[i] = db_.code(name).address;
        known = fn[i] != nullptr;
    }
    if (known && mgr->vtbl[slot[3]] != fn[3]) known = false;        // (the group pick is called, not hooked: checked here)
    if (!known) {
        tries_ = 20;
        FL_WARN("poses: the animation manager is not known in this build - each game animates every soldier for itself");
        return;
    }
    g_o11 = (Pick)fn[3];
    void **v = mgr->vtbl;
    anim_ok_ = Feature("animation", hooks_)
                   .vtable("anim_set4", v, slot[0], fn[0], (void *)h4, (void **)&g_o4)
                   .vtable("anim_set8", v, slot[1], fn[1], (void *)h8, (void **)&g_o8)
                   .vtable("anim_set10", v, slot[2], fn[2], (void *)h10, (void **)&g_o10)
                   .vtable("anim_play12", v, slot[4], fn[4], (void *)h12, (void **)&g_o12)
                   .vtable("anim_stop13", v, slot[5], fn[5], (void *)h13, (void **)&g_o13)
                   .vtable("anim_set14", v, slot[6], fn[6], (void *)h14, (void **)&g_o14)
                   .vtable("anim_set16", v, slot[7], fn[7], (void *)h16, (void **)&g_o16)
                   .vtable("anim_set20", v, slot[8], fn[8], (void *)h20, (void **)&g_o20)
                   .vtable("anim_set21", v, slot[9], fn[9], (void *)h21, (void **)&g_o21)
                   .vtable("anim_set26", v, slot[10], fn[10], (void *)h26, (void **)&g_o26)
                   .commit();
    tries_ = 20;
    if (anim_ok_) mgr_ = (char *)mgr;
}

// ---------------------------------------------------------------- soldiers
char *EnginePoses::record(u32 handle) const
{
    if (!mgr_ || handle >= kMaxHandles) return nullptr;
    char *base = *(char **)(mgr_ + records_);
    char *r = base + (size_t)handle * record_size_;
    return base && readable(r, record_size_) ? r : nullptr;
}

bool EnginePoses::soldier(EntityKey key, char *&o, u32 &handle) const
{
    if (!anim_ok_ || key_kind(key) != ENTITY_SOLDIER) return false;
    o = (char *)world_.object_of(key);
    if (!o || !readable(o + handle_, 4)) return false;
    handle = *(u32 *)(o + handle_);
    return handle < kMaxHandles;
}

// the name of the group a record has chosen: the key of the map node the group sits in, 0x3e bytes before it
static const char *group_name(const char *rec)
{
    const char *g = *(const char *const *)(rec + kGroup);
    if (!g || !readable(g - 0x3e, 0x40)) return "";
    return g - 0x3e;
}

bool EnginePoses::read_pose(EntityKey key, SoldierPose &a)
{
    char *o;
    u32 h;
    if (!soldier(key, o, h)) return false;
    const char *r = record(h);
    if (!r) return false;
    memcpy(&a.want, r + kWant, 4);
    memcpy(&a.play, r + kPlay, 4);
    memcpy(&a.variant, r + kVariant, 4);
    memcpy(&a.p100, r + kP100, 4);
    memcpy(&a.p114, r + kP114, 4);
    memcpy(&a.d4, r + kD4, 4);
    if (g_own_pose_rate) a.d4 = 0;                 // (this game's own camera's: not the other games' business)
    memcpy(&a.a, r + kA, 4);
    memcpy(&a.b, r + kA + 4, 4);
    memcpy(&a.c, r + kA + 8, 4);
    memcpy(&a.p128, r + kP128, 4);
    memcpy(&a.p12c, r + kP128 + 4, 4);
    a.b136 = (u8)r[kB136];
    a.b139 = (u8)r[kB139];
    const char *name = group_name(r);
    size_t n = strnlen(name, kMaxGroupName + 1);
    a.group.assign(n <= kMaxGroupName ? name : "", n <= kMaxGroupName ? n : 0);     // (a longer name: the group stays local)
    if (!readable(o + dir8_, 4) || !readable(o + heading2_, 4) || !readable(o + lie_, 12)) return true;
    memcpy(&a.dir8, o + dir8_, 4);
    memcpy(a.lie, o + lie_, 12);
    memcpy(&a.heading[0], o + heading1_, 4);
    memcpy(&a.heading[1], o + heading2_, 4);
    a.facing_valid = 31;
    return true;
}

bool EnginePoses::write_pose(EntityKey key, const SoldierPose &a)
{
    char *o;
    u32 h;
    if (!soldier(key, o, h)) return false;
    char *r = record(h);
    if (!r) return false;
    if (!a.group.empty() && a.group != group_name(r)) g_o11(mgr_, h, a.group.c_str());
    memcpy(r + kWant, &a.want, 4);
    memcpy(r + kP100, &a.p100, 4);
    memcpy(r + kP114, &a.p114, 4);
    if (!g_own_pose_rate) memcpy(r + kD4, &a.d4, 4);
    memcpy(r + kA, &a.a, 4);
    memcpy(r + kA + 4, &a.b, 4);
    memcpy(r + kA + 8, &a.c, 4);
    memcpy(r + kP128, &a.p128, 4);
    memcpy(r + kP128 + 4, &a.p12c, 4);
    r[kB136] = (char)a.b136;
    r[kB139] = (char)a.b139;
    // one of the group plays only if this game's record has that group and it has that many
    const char *g = *(const char *const *)(r + kGroup);
    bool can = a.play && g && readable(g, 0x10) && a.variant < *(const u32 *)(g + 0xc) && (a.group.empty() || a.group == group_name(r));
    u32 play = can ? a.play : 0, variant = can ? a.variant : 0xffffffffu;
    memcpy(r + kPlay, &play, 4);
    memcpy(r + kVariant, &variant, 4);
    // how he is turned
    if (a.dir8 < 8 && readable(o + dir8_, 4)) memcpy(o + dir8_, &a.dir8, 4);
    for (int i = 0; i < 3; i++) if (a.facing_valid & (1 << i)) memcpy(o + lie_ + i * 4, &a.lie[i], 4);
    if (a.facing_valid & 8) memcpy(o + heading1_, &a.heading[0], 4);
    if (a.facing_valid & 16) memcpy(o + heading2_, &a.heading[1], 4);
    return true;
}

void EnginePoses::follow(const std::vector<EntityKey> &soldiers)
{
    for (u32 h : followed_) g_followed[h].store(0, std::memory_order_relaxed);
    followed_.clear();
    if (!anim_ok_) return;
    for (EntityKey k : soldiers) {
        char *o;
        u32 h;
        if (!soldier(k, o, h)) continue;
        g_followed[h].store(1, std::memory_order_relaxed);
        followed_.push_back(h);
    }
}

// ---------------------------------------------------------------- guns
bool EnginePoses::weapons(EntityKey key, char *&arr, u32 &n) const
{
    if (!guns_ok_ || key_kind(key) != ENTITY_VEHICLE) return false;
    char *v = (char *)world_.object_of(key);
    if (!v || !readable(v + weapons_, 16)) return false;
    arr = *(char **)(v + weapons_);
    n = *(u32 *)(v + weapons_ + 0xc);
    if (!arr || !n || n > 16 || !readable(arr, (size_t)n * weapon_size_)) return false;
    if (n > kMaxGuns) n = kMaxGuns;
    return true;
}

bool EnginePoses::read_guns(EntityKey key, GunAngles &out)
{
    char *arr;
    u32 n;
    if (!weapons(key, arr, n)) return false;
    out.n = n;
    for (u32 k = 0; k < n; k++) memcpy(out.a[k], arr + (size_t)k * weapon_size_ + weapon_angles_, 8);
    return true;
}

bool EnginePoses::write_guns(EntityKey key, const GunAngles &g)
{
    char *arr;
    u32 n;
    if (!weapons(key, arr, n)) return false;
    for (u32 k = 0; k < n && k < g.n; k++) memcpy(arr + (size_t)k * weapon_size_ + weapon_angles_, g.a[k], 8);
    return true;
}

}  // namespace fl
