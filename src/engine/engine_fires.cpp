#include "engine_fires.h"
#include "abi.h"
#include "../core/log.h"
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <set>
#include <windows.h>

namespace fl {

using engine::Object;
using engine::readable;

typedef u32 (*StartFire)(char *manager, char *desc, const char *flame, const char *smoke, float f);

namespace {
struct Globals {
    char *manager = nullptr;
    StartFire start = nullptr;
    std::atomic<bool> follow{ false };
    std::mutex lock;
    std::vector<FireStart> out;
    std::atomic<u64> dropped{ 0 }, own{ 0 };
    size_t desc_size = 0, tie_number = 0, tie = 0;
};
Globals g;
thread_local bool t_applying = false;
}  // namespace

// (the effects' names: kept for the battle, as the engine may keep the pointer)
static const char *interned(const std::string &s)
{
    static std::set<std::string> names;
    return names.insert(s).first->c_str();
}

static bool on_open_ground(const char *desc)
{
    return *(const int *)(desc + g.tie_number) == -1 && *(void *const *)(desc + g.tie) == nullptr;
}

static void effect_name(const char *p, std::string &out, bool &has)
{
    has = p != nullptr;
    out.clear();
    if (!p) return;
    size_t n = engine::readable_span(p, kMaxEffectName);
    for (size_t i = 0; i < n && p[i]; i++) out += p[i];
}

static u32 start_hook(char *manager, char *desc, const char *flame, const char *smoke, float f)
{
    if (t_applying || manager != g.manager || !readable(desc, g.desc_size) || !on_open_ground(desc)) {
        if (!t_applying) g.own++;
        return g.start(manager, desc, flame, smoke, f);
    }
    if (g.follow.load(std::memory_order_relaxed)) { g.dropped++; return 0xffffffffu; }    // (the host's come from it)
    u32 id = g.start(manager, desc, flame, smoke, f);
    if (id == 0xffffffffu) return id;
    FireStart s;
    memcpy(s.desc, desc, sizeof s.desc);
    memcpy(&s.value, &f, 4);
    effect_name(flame, s.flame, s.has_flame);
    effect_name(smoke, s.smoke, s.has_smoke);
    std::lock_guard<std::mutex> l(g.lock);
    if (g.out.size() < 4096) g.out.push_back(std::move(s));
    return id;
}

// ---------------------------------------------------------------- setup
static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineFires::EngineFires(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g.manager = nullptr;
    g.follow = false;
    g.desc_size = opt_field(db_, "fire.desc_size");
    g.tie_number = opt_field(db_, "fire.desc_tie_number");
    g.tie = opt_field(db_, "fire.desc_tie");
}

EngineFires::~EngineFires()
{
    g.follow = false;
    g.manager = nullptr;
    std::lock_guard<std::mutex> l(g.lock);
    g.out.clear();
}

bool EngineFires::ok() const { return g.manager != nullptr; }

void EngineFires::update()
{
    if (g.manager || tries_ >= 20) return;
    double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (tries_ && now < next_try_) return;
    next_try_ = now + 0.5;
    tries_++;
    install();
}

void EngineFires::install()
{
    bool fields = g.desc_size && g.tie_number && g.tie && g.tie + 8 <= g.desc_size && sizeof(FireStart::desc) <= g.tie_number &&
                  db_.has_field("fire.slot_start");
    engine::ObjMan *om = world_.objman();
    Object *fm = om && fields ? engine::find_object(om, "i_fireman", "fireman") : nullptr;
    if (!fm && fields && tries_ < 20) return;
    tries_ = 20;
    CodeSite vt = db_.code("fireman_vtable"), fn = db_.code("fireman_start");
    if (!fm || !vt.address || (u8 *)fm->vtbl != vt.address || !fn.address) {
        FL_WARN("fires: the fire manager is not known in this build - each game burns its own fires");
        return;
    }
    if (!Feature("fires", hooks_).vtable("fireman_start", fm->vtbl, (int)db_.field("fire.slot_start"), fn.address,
                                         (void *)start_hook, (void **)&g.start).commit()) {
        FL_WARN("fires: could not be hooked - each game burns its own fires");
        return;
    }
    g.manager = (char *)fm;
    FL_INFO("fires: fires on open ground are the host's");
}

// ---------------------------------------------------------------- IFires
void EngineFires::started(std::vector<FireStart> &out)
{
    std::lock_guard<std::mutex> l(g.lock);
    out.swap(g.out);
    g.out.clear();
}

void EngineFires::follow(bool on)
{
    g.follow = on;
    if (!on) {
        u64 d = g.dropped.exchange(0), o = g.own.exchange(0);
        if (d || o) FL_INFO("fires: %llu fires on open ground of this game's own were left to the host; %llu tied to something were its own", d, o);
    }
}

bool EngineFires::start(const FireStart &f)
{
    if (!g.manager || !g.start) return false;
    alignas(16) char desc[64] = {};
    if (g.desc_size > sizeof desc) return false;
    memcpy(desc, f.desc, sizeof f.desc);
    *(int *)(desc + g.tie_number) = -1;
    *(void **)(desc + g.tie) = nullptr;
    float v;
    memcpy(&v, &f.value, 4);
    t_applying = true;
    u32 id = g.start(g.manager, desc, f.has_flame ? interned(f.flame) : nullptr, f.has_smoke ? interned(f.smoke) : nullptr, v);
    t_applying = false;
    return id != 0xffffffffu;
}

}  // namespace fl
