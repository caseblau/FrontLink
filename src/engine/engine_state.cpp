#include "engine_state.h"
#include "../core/log.h"
#include <cstdlib>
#include <cstring>

namespace fl {

using engine::Object;
using engine::readable;

// ---------------------------------------------------------------- the engine's save / load message
struct Stream { u8 *begin, *end, *cap; u32 pos, underrun; };
struct StateMsg { void **vtbl; const char *name; Stream *stream; u64 spare[8]; };
static void *msg_dtor(void *self, u64) { return self; }
static void *g_msg_vtbl[4] = { (void *)msg_dtor, (void *)msg_dtor, (void *)msg_dtor, (void *)msg_dtor };

static const size_t kScratch = 8u << 20;          // never outgrown in practice: the engine grows the stream itself if so
static const size_t kPartRecord = 0x60, kPartHandles = 0x48;          // two handles: node, model instance
static const size_t kSavedPart = 0x4c, kSavedPartHandles = 0x40;      // in the saved stream: 0x40 matrix, the two handles, flags
static const size_t kWheelKept = 0x130, kWheelSpin = 0x1b0;           // a wheel's place and motion; its drawn angle and spin
static const unsigned short kSeatHandles[] = { 0x4c, 0x58, 0x5c };

// ---------------------------------------------------------------- hooks' globals
static EngineState *g_self;
typedef void (*BaseLoad)(char *, void *);
static BaseLoad g_base_load[3];
static thread_local int t_remote_load;
static thread_local const INumberTranslator *t_numbers;

static void base_load_hook0(char *o, void *msg) { if (g_self) g_self->base_load(0, o, msg); else g_base_load[0](o, msg); }
static void base_load_hook1(char *o, void *msg) { if (g_self) g_self->base_load(1, o, msg); else g_base_load[1](o, msg); }
static void base_load_hook2(char *o, void *msg) { if (g_self) g_self->base_load(2, o, msg); else g_base_load[2](o, msg); }

typedef void *(*Lookup)(engine::ObjMan *, u32);
static Lookup g_obj_by_place, g_desc_by_num;
static void *obj_by_place_hook(engine::ObjMan *om, u32 place)
{
    if (t_remote_load && t_numbers) place = t_numbers->object_place(place);
    return g_obj_by_place(om, place);
}
static void *desc_by_num_hook(engine::ObjMan *om, u32 num)
{
    if (t_remote_load && t_numbers) num = t_numbers->description(num);
    return g_desc_by_num(om, num);
}

// ---- the renderer's guards (MiusPlayer's): the thread is put back where the guard began, with a note that the call failed
static thread_local CONTEXT *t_guard;
static thread_local volatile LONG t_guard_failed;
static void *g_vectored;
static volatile LONG64 g_bad_lookups;

static LONG CALLBACK guard_handler(EXCEPTION_POINTERS *ep)
{
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || !t_guard) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT *c = t_guard;
    t_guard = nullptr;
    t_guard_failed = 1;
    *ep->ContextRecord = *c;
    return EXCEPTION_CONTINUE_EXECUTION;
}

typedef u32 (*NodeLookup)(char *, u64, int);
static NodeLookup g_node_lookup;
__declspec(noinline) static u32 node_lookup_hook(char *render, u64 group, int node)
{
    if (t_guard) return g_node_lookup(render, group, node);         // (inside the matrix guard below)
    CONTEXT c;
    t_guard_failed = 0;
    RtlCaptureContext(&c);
    if (t_guard_failed) {
        t_guard_failed = 0;
        InterlockedIncrement64(&g_bad_lookups);
        return 0;
    }
    t_guard = &c;
    u32 r = g_node_lookup(render, group, node);
    t_guard = nullptr;
    return r;
}

typedef void (*NodeMatrix)(char *, u64, float *, u32);
static NodeMatrix g_node_matrix;
__declspec(noinline) static void node_matrix_hook(char *render, u64 handle, float *out, u32 index)
{
    if (t_guard) {
        g_node_matrix(render, handle, out, index);
        return;
    }
    float *volatile out_v = out;                    // (read from the stack after a failed call)
    CONTEXT c;
    t_guard_failed = 0;
    RtlCaptureContext(&c);
    if (t_guard_failed) {
        t_guard_failed = 0;
        InterlockedIncrement64(&g_bad_lookups);
        float *o = out_v;
        if (readable(o, 64)) {                      // a bad handle gives the unit matrix
            memset(o, 0, 64);
            o[0] = o[5] = o[10] = o[15] = 1;
        }
        return;
    }
    t_guard = &c;
    g_node_matrix(render, handle, out, index);
    t_guard = nullptr;
}

// ---------------------------------------------------------------- setup
static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineState::EngineState(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g_self = this;
    rot_ = opt_field(db_, "unit.rot");
    motion_ = opt_field(db_, "state.motion");
    fixed_ = opt_field(db_, "state.fixed");
    list4_ = opt_field(db_, "state.list4_record");
    parts_ = opt_field(db_, "unit.parts");
    parts_n_ = opt_field(db_, "unit.parts_count");
    char name[40];
    for (int i = 0; i < 7; i++) {
        snprintf(name, sizeof name, "state.view%d", i);
        view_[i] = opt_field(db_, name);
    }
    view_bytes_[0] = opt_field(db_, "state.view_byte0");
    view_bytes_[1] = opt_field(db_, "state.view_byte1");
    human_drawn_ = opt_field(db_, "human.drawn");
    techn_drawn_ = opt_field(db_, "techn.drawn");
    human_anim_ = opt_field(db_, "human.anim");
    points_ = opt_field(db_, "techn.points");
    seats_ = opt_field(db_, "techn.seats");
    seat_size_ = opt_field(db_, "techn.seat_size");
    for (int k = 0; k < 3; k++) {
        snprintf(name, sizeof name, "techn.fit%d", k);
        fitted_[k].list = opt_field(db_, name);
        snprintf(name, sizeof name, "techn.fit%d_size", k);
        fitted_[k].size = opt_field(db_, name);
        snprintf(name, sizeof name, "techn.fit%d_keep", k);
        fitted_[k].keep = opt_field(db_, name);
    }
    wheels_ = opt_field(db_, "techn.wheels");
    wheel_size_ = opt_field(db_, "wheel.size");
    tracks_ = opt_field(db_, "techn.tracks");
    track_size_ = opt_field(db_, "track.size");
    track_run_ = opt_field(db_, "track.run");
    track_total_ = opt_field(db_, "track.total");
}

EngineState::~EngineState()
{
    if (g_self == this) g_self = nullptr;
    if (g_vectored) {
        RemoveVectoredExceptionHandler(g_vectored);
        g_vectored = nullptr;
    }
    // (the scratch buffer may be the engine's by now: left alone)
}

bool EngineState::install()
{
    bool fields = rot_ && motion_ && motion_ <= 0x400 && fixed_ && list4_ && parts_ && parts_n_ && human_drawn_ && techn_drawn_ &&
                  human_anim_ && points_ && seats_ && seat_size_ && wheels_ && wheel_size_ && tracks_ && track_size_ && track_run_ &&
                  track_total_;
    for (size_t v : view_) fields = fields && v;
    for (size_t v : view_bytes_) fields = fields && v;
    for (const Fitted &f : fitted_) fields = fields && f.list && f.size && f.keep && f.keep <= f.size;
    if (!fields) {
        FL_WARN("state: unit states are not mapped for this build - units go by position, hits and damage alone");
        return false;
    }
    mapped_ = true;
    // the base load routine(s): one for every physical object (2024), or a soldier's, his carried object's and a vehicle's
    static const char *names[3] = { "state_base_load", "state_base_load_carried", "state_base_load_vehicle" };
    void *hooks[3] = { (void *)base_load_hook0, (void *)base_load_hook1, (void *)base_load_hook2 };
    int n = (int)opt_field(db_, "state.base_loads");
    Feature loads("state loads", hooks_);
    for (int k = 0; k < n && k < 3; k++) loads.detour(names[k], db_.code(names[k]), hooks[k], (void **)&g_base_load[k]);
    guarded_ = n >= 1 && n <= 3 && loads.commit();
    if (guarded_) {
        Feature render("render guards", hooks_);
        render.detour("render_node_lookup", db_.code("render_node_lookup"), (void *)node_lookup_hook, (void **)&g_node_lookup)
            .detour("render_node_matrix", db_.code("render_node_matrix"), (void *)node_matrix_hook, (void **)&g_node_matrix);
        if (render.commit() && !g_vectored) g_vectored = AddVectoredExceptionHandler(1, guard_handler);
        if (!render.ok()) FL_WARN("state: the renderer's node look-ups are not guarded on this build");
    }
    // the object manager's two look-ups, for the host's numbers
    engine::ObjMan *om = world_.objman();
    CodeSite vt = db_.code("objman_vtable"), place = db_.code("objman_object_by_place"), desc = db_.code("objman_desc_ptr");
    if (om && vt.address && place.address && desc.address && (u8 *)om->vtbl == vt.address && db_.has_field("objman.slot_object_by_place") &&
        db_.has_field("objman.slot_desc_ptr")) {
        numbers_ok_ = Feature("state numbers", hooks_)
                          .vtable("object_by_place", om->vtbl, (int)db_.field("objman.slot_object_by_place"), place.address,
                                  (void *)obj_by_place_hook, (void **)&g_obj_by_place)
                          .vtable("desc_by_number", om->vtbl, (int)db_.field("objman.slot_desc_ptr"), desc.address,
                                  (void *)desc_by_num_hook, (void **)&g_desc_by_num)
                          .commit();
    }
    if (!numbers_ok_) FL_WARN("state: the host's numbers cannot be translated here - they are taken as they are (right in a skirmish)");
    FL_INFO("state: unit states %s", guarded_ ? "are loaded with this game's render handles kept" : "are sent but not loaded here (render handles cannot be kept)");
    return guarded_;
}

// ---------------------------------------------------------------- save
bool EngineState::save(EntityKey key, Blob &out)
{
    Object *o = world_.object_of(key);
    if (!o) return false;
    engine::Handler sv = engine::lookup(o, "save");
    if (!sv) return false;
    if (!scratch_) {
        scratch_ = (u8 *)malloc(kScratch);
        scratch_cap_ = scratch_ ? kScratch : 0;
        if (!scratch_) return false;
    }
    Stream s = { scratch_, scratch_, scratch_ + scratch_cap_, 0, 0 };
    StateMsg m = { g_msg_vtbl, "save", &s, {} };
    sv(o, &m);
    if (s.begin != scratch_) {                      // outgrown after all: the engine's buffer is ours from now on
        FL_WARN("state: %s wrote more than %zu bytes", o->full, scratch_cap_);
        scratch_ = s.begin;
        scratch_cap_ = (size_t)(s.cap - s.begin);
    }
    if (s.end < s.begin || (size_t)(s.end - s.begin) > kMaxStateBytes) return false;
    out.assign(s.begin, s.end);
    return true;
}

// ---------------------------------------------------------------- render handles
// The base save's stream (MiusPlayer): state.fixed bytes of fields, then counted lists {u32 room, u32 count, records}:
// 17-byte records, 8-byte records, two object ids, u32 records, state.list4_record-byte records, then the parts
// (0x40 matrix, node handle, instance handle, flags). Equal handles: the two games built their scene alike.
bool EngineState::handles_match(const Object *o, const Blob &st) const
{
    const u8 *data = st.data();
    size_t size = st.size(), pos = fixed_;
    auto list = [&](size_t record, size_t &at, u32 &n) -> bool {
        if (pos + 8 > size) return false;
        memcpy(&n, data + pos + 4, 4);
        pos += 8;
        if (n > 0x10000 || pos + (size_t)n * record > size) return false;
        at = pos;
        pos += (size_t)n * record;
        return true;
    };
    size_t at;
    u32 n;
    if (!list(17, at, n) || !list(8, at, n)) return false;
    pos += 8;
    if (!list(4, at, n) || !list(list4_, at, n) || !list(kSavedPart, at, n)) return false;
    const char *u = (const char *)o;
    const char *mine = *(const char *const *)(u + parts_);
    if (n != *(const u32 *)(u + parts_n_)) return false;
    if (n && !readable(mine, (size_t)n * kPartRecord)) return false;
    for (u32 i = 0; i < n; i++)
        if (memcmp(data + at + (size_t)i * kSavedPart + kSavedPartHandles, mine + (size_t)i * kPartRecord + kPartHandles, 8)) return false;
    return true;
}

// Every physical object loaded while a state of another game is: its own part handles are put back, and parts the other
// game has in addition are dropped from its list (there is no local handle to draw them with).
void EngineState::base_load(int which, char *o, void *msg)
{
    BaseLoad load = g_base_load[which];
    if (!t_remote_load) {
        load(o, msg);
        return;
    }
    std::vector<u32> handles;
    u32 n = *(u32 *)(o + parts_n_);
    const char *parts = *(const char **)(o + parts_);
    if (n && n < 4096 && readable(parts, (size_t)n * kPartRecord))
        for (u32 i = 0; i < n; i++) {
            handles.push_back(*(const u32 *)(parts + (size_t)i * kPartRecord + kPartHandles));
            handles.push_back(*(const u32 *)(parts + (size_t)i * kPartRecord + kPartHandles + 4));
        }
    load(o, msg);
    u32 had = (u32)handles.size() / 2;
    n = *(u32 *)(o + parts_n_);
    char *p = *(char **)(o + parts_);
    if (n > had) *(u32 *)(o + parts_n_) = n = had;
    if (n && n < 4096 && readable(p, (size_t)n * kPartRecord))
        for (u32 i = 0; i < n; i++) {
            *(u32 *)(p + (size_t)i * kPartRecord + kPartHandles) = handles[i * 2];
            *(u32 *)(p + (size_t)i * kPartRecord + kPartHandles + 4) = handles[i * 2 + 1];
        }
}

// ---------------------------------------------------------------- a vehicle's lists that stay this game's
static bool list_of(char *u, size_t field, size_t record, u32 max, char *&p, u32 &n)
{
    p = *(char **)(u + field);
    n = *(u32 *)(u + field + 0xc);
    return n && n < max && readable(p, (size_t)n * record);
}

void EngineState::keep_lists_before(char *u, bool techn, bool battle)
{
    points_copy_.clear();
    seats_copy_.clear();
    wheels_copy_.clear();
    runs_.clear();
    for (auto &f : fitted_copy_) f.clear();
    wheels_at_ = tracks_at_ = nullptr;
    wheels_n_ = tracks_n_ = 0;
    if (!techn) return;
    char *p;
    u32 n;
    if (list_of(u, points_, 0x20, 4096, p, n)) points_copy_.assign(p, p + (size_t)n * 0x20);
    if (list_of(u, seats_, seat_size_, 256, p, n)) seats_copy_.assign(p, p + (size_t)n * seat_size_);
    for (int k = 0; k < 3; k++)
        if (list_of(u, fitted_[k].list, fitted_[k].size, 1024, p, n)) fitted_copy_[k].assign(p, p + (size_t)n * fitted_[k].size);
    if (!battle) return;              // (deployment: a vehicle placed there goes body and wheels at once)
    if (list_of(u, wheels_, wheel_size_, 65, p, n)) {
        wheels_at_ = p;
        wheels_n_ = n;
        wheels_copy_.assign(p, p + (size_t)n * wheel_size_);
    }
    if (list_of(u, tracks_, track_size_, 9, p, n)) {
        tracks_at_ = p;
        tracks_n_ = n;
        for (u32 t = 0; t < n; t++) {
            runs_.push_back(*(float *)(p + (size_t)t * track_size_ + track_run_));
            runs_.push_back(*(float *)(p + (size_t)t * track_size_ + track_total_));
        }
    }
}

void EngineState::keep_lists_after(char *u, bool techn)
{
    if (!techn) return;
    if (!wheels_copy_.empty()) {
        char *w = *(char **)(u + wheels_);
        u32 n = *(u32 *)(u + wheels_ + 0xc);
        if (w == wheels_at_ && n == wheels_n_ && readable(w, wheels_copy_.size()))
            for (u32 i = 0; i < n; i++) {
                char *rec = w + (size_t)i * wheel_size_;
                const u8 *mine = wheels_copy_.data() + (size_t)i * wheel_size_;
                memcpy(rec, mine, kWheelKept);
                memcpy(rec + kWheelSpin, mine + kWheelSpin, 8);
            }
    }
    if (!runs_.empty()) {
        char *t = *(char **)(u + tracks_);
        u32 n = *(u32 *)(u + tracks_ + 0xc);
        if (t == tracks_at_ && n == tracks_n_ && readable(t, (size_t)n * track_size_))
            for (u32 i = 0; i < n; i++) {
                *(float *)(t + (size_t)i * track_size_ + track_run_) = runs_[2 * i];
                *(float *)(t + (size_t)i * track_size_ + track_total_) = runs_[2 * i + 1];
            }
    }
    // what it is fitted with and its crates: this game's
    for (int k = 0; k < 3; k++) {
        const Fitted &f = fitted_[k];
        u32 n = *(u32 *)(u + f.list + 0xc), room = *(u32 *)(u + f.list + 0x10);
        u32 had = (u32)(fitted_copy_[k].size() / f.size);
        u8 *p = *(u8 **)(u + f.list);
        if (!had) {
            if (n) *(u32 *)(u + f.list + 0xc) = 0;                       // this game's vehicle has none: nor has it now
        } else if (n == had && readable(p, fitted_copy_[k].size())) {
            for (u32 i = 0; i < n; i++) memcpy(p + (size_t)i * f.size, fitted_copy_[k].data() + (size_t)i * f.size, f.keep);
        } else if (room >= had && readable(p, fitted_copy_[k].size())) {
            memcpy(p, fitted_copy_[k].data(), fitted_copy_[k].size());   // another set over there: this game's stays whole
            *(u32 *)(u + f.list + 0xc) = had;
        } else if (f.keep == f.size) {
            *(u32 *)(u + f.list + 0xc) = 0;                              // no room for this game's own: rather none than foreign
        }
    }
    if (!points_copy_.empty()) {
        u32 n = *(u32 *)(u + points_ + 0xc), room = *(u32 *)(u + points_ + 0x10), had = (u32)(points_copy_.size() / 0x20);
        u8 *p = *(u8 **)(u + points_);
        if (n == had && readable(p, points_copy_.size())) {
            for (u32 i = 0; i < n; i++) memcpy(p + (size_t)i * 0x20 + 0x10, points_copy_.data() + (size_t)i * 0x20 + 0x10, 4);
        } else if (room >= had && readable(p, points_copy_.size())) {
            memcpy(p, points_copy_.data(), points_copy_.size());
            *(u32 *)(u + points_ + 0xc) = had;
        }
    }
    if (!seats_copy_.empty()) {
        u32 n = *(u32 *)(u + seats_ + 0xc), had = (u32)(seats_copy_.size() / seat_size_);
        u8 *p = *(u8 **)(u + seats_);
        if (n == had && readable(p, seats_copy_.size())) {
            for (u32 i = 0; i < n; i++)
                for (unsigned short f : kSeatHandles) memcpy(p + (size_t)i * seat_size_ + f, seats_copy_.data() + (size_t)i * seat_size_ + f, 4);
        } else if (readable(p, seats_copy_.size()) && *(u32 *)(u + seats_ + 0x10) >= had) {
            memcpy(p, seats_copy_.data(), seats_copy_.size());
            *(u32 *)(u + seats_ + 0xc) = had;
        }
    }
}

// ---------------------------------------------------------------- load
LoadResult EngineState::load(EntityKey key, const Blob &st, const LoadOptions &opt)
{
    Object *o = world_.object_of(key);
    if (!o) return LoadResult::NoSuchUnit;
    bool techn = key_kind(key) == ENTITY_VEHICLE, human = key_kind(key) == ENTITY_SOLDIER;
    if ((!techn && !human) || !guarded_ || st.size() < motion_) return LoadResult::Refused;
    if (!handles_match(o, st)) return LoadResult::HandlesDiffer;
    engine::Handler ld = engine::lookup(o, "load");
    if (!ld) return LoadResult::Refused;
    char *u = (char *)o;
    u8 body[0x400], view_bytes[2], drawn;
    u32 view[7], anim[2] = {};
    size_t drawn_at = human ? human_drawn_ : techn_drawn_;
    memcpy(body, u + rot_, motion_);
    for (int i = 0; i < 7; i++) memcpy(&view[i], u + view_[i], 4);
    for (int i = 0; i < 2; i++) view_bytes[i] = (u8)u[view_bytes_[i]];
    drawn = (u8)u[drawn_at];
    if (human) memcpy(anim, u + human_anim_, 8);
    keep_lists_before(u, techn, opt.keep_wheels);

    Stream s = { const_cast<u8 *>(st.data()), const_cast<u8 *>(st.data()) + st.size(), const_cast<u8 *>(st.data()) + st.size(), 0, 0 };
    StateMsg m = { g_msg_vtbl, "load", &s, {} };
    t_numbers = numbers_ok_ ? opt.numbers : nullptr;
    t_remote_load++;
    ld(o, &m);
    t_remote_load--;
    t_numbers = nullptr;

    if (human) memcpy(u + human_anim_, anim, 8);
    keep_lists_after(u, techn);
    memcpy(u + rot_, body, motion_);
    if (opt.keep_view) {
        for (int i = 0; i < 7; i++) memcpy(u + view_[i], &view[i], 4);
        for (int i = 0; i < 2; i++) u[view_bytes_[i]] = (char)view_bytes[i];
        u[drawn_at] = (char)drawn;
    }
    return s.underrun ? LoadResult::Underrun : LoadResult::Loaded;
}

}  // namespace fl
