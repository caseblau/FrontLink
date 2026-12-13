#include "engine_damage.h"
#include "../core/log.h"
#include "../sim/systems/damage_system.h"
#include <cstring>

namespace fl {

using engine::Object;
using engine::readable;

// module and second-list records (the same in all four known builds)
static const size_t kModRecord = 0x78, kModDamage = 0x5c, kSecRecord = 0x24, kSecLeft = 0x1c, kSecGone = 0x20;

typedef u64 (*TrackBreakFn)(char *track, char *wheel, void *contacts);
static EngineDamage *g_self;
static TrackBreakFn g_break;

static u64 break_hook(char *track, char *wheel, void *contacts)
{
    if (!g_self) return g_break(track, wheel, contacts);
    return g_self->on_break(track, wheel, contacts);
}

// (no C++ objects here: structured exception handling needs a frame without unwinding)
static bool break_guarded(char *track, char *wheel, void *contacts)
{
    __try {
        g_break(track, wheel, contacts);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineDamage::EngineDamage(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g_self = this;
    modules_ = opt_field(db_, "techn.modules");
    second_ = opt_field(db_, "techn.second");
    buttoned_ = opt_field(db_, "techn.buttoned");
    end_ = opt_field(db_, "techn.end");
    tracks_ = opt_field(db_, "techn.tracks");
    repair_time_ = opt_field(db_, "techn.repair_time");
    flag1_ = opt_field(db_, "techn.track_flag1");
    flag2_ = opt_field(db_, "techn.track_flag2");
    trk_size_ = opt_field(db_, "track.size");
    trk_flags_ = opt_field(db_, "track.flags");
    trk_repair_ = opt_field(db_, "track.repair");
    trk_wheels_ = opt_field(db_, "track.wheels");
    trk_linkset_ = opt_field(db_, "track.linkset");
    wheel_links_on_ = opt_field(db_, "wheel.links_on");
    trk_phase_ = opt_field(db_, "track.phase");
    trk_phase_from_ = opt_field(db_, "track.phase_from");
    trk_repair_display_ = opt_field(db_, "track.repair_display");
    ok_ = modules_ && second_ && buttoned_ && end_;
}

EngineDamage::~EngineDamage()
{
    if (g_self == this) g_self = nullptr;
}

void EngineDamage::bind(DamageSystem *damage)
{
    damage_ = damage;
    if (damage_) damage_->set_access(ok_ ? this : nullptr);
}

void EngineDamage::install()
{
    if (!ok_) {
        FL_WARN("damage: vehicle damage is not mapped for this build - each game keeps its own");
        if (damage_) damage_->set_access(nullptr);
        return;
    }
    bool track_fields = tracks_ && repair_time_ && flag1_ && flag2_ && trk_size_ && trk_flags_ && trk_repair_ && trk_wheels_ && trk_linkset_ && wheel_links_on_;
    CodeSite mgr = db_.code("link_manager");
    if (track_fields && mgr.address) {
        link_manager_ = (void **)mgr.address;
        tracks_ok_ = Feature("tracks", hooks_).detour("track_break", db_.code("track_break"), (void *)break_hook, (void **)&g_break).commit();
    }
    if (!tracks_ok_) FL_WARN("damage: tracks are not known here - each game breaks and repairs its own");
}

// ---------------------------------------------------------------- the vehicle's lists
char *EngineDamage::vehicle(EntityKey key) const
{
    if (key_kind(key) != ENTITY_VEHICLE) return nullptr;
    char *v = (char *)world_.object_of(key);
    return v && readable(v, end_) ? v : nullptr;
}

// The module records in the map's order (the same in both games: the same model). In-order walk of an MSVC map: node
// +0 left, +8 parent, +0x10 right, +0x19 "is the head".
bool EngineDamage::module_list(char *v, std::vector<float *> &out) const
{
    out.clear();
    char *head = *(char **)(v + modules_);
    if (!readable(head, 0x40)) return false;
    char *n = *(char **)head;                       // leftmost
    for (int guard = 0; n && n != head && guard < 512; guard++) {
        if (!readable(n, 0x40)) return false;
        char *recs = *(char **)(n + 0x28);
        u32 count = *(u32 *)(n + 0x34);
        if (count > kMaxModules || (count && engine::readable_span(recs, (size_t)count * kModRecord) != (size_t)count * kModRecord)) return false;
        for (u32 i = 0; i < count && out.size() < kMaxModules; i++) out.push_back((float *)(recs + (size_t)i * kModRecord + kModDamage));
        char *r = *(char **)(n + 0x10);             // successor
        if (r && readable(r, 0x20) && !r[0x19]) {
            n = r;
            for (int g2 = 0; g2 < 512; g2++) {
                char *l = *(char **)n;
                if (!l || !readable(l, 0x20) || l[0x19]) break;
                n = l;
            }
        } else {
            char *p = *(char **)(n + 8);
            for (int g2 = 0; g2 < 512 && p && readable(p, 0x20) && !p[0x19] && n == *(char **)(p + 0x10); g2++) {
                n = p;
                p = *(char **)(p + 8);
            }
            n = p;
        }
        if (!n || !readable(n, 0x20) || n[0x19]) break;
    }
    return true;
}

bool EngineDamage::second_list(char *v, char *&recs, u32 &count) const
{
    recs = *(char **)(v + second_);
    count = *(u32 *)(v + second_ + 0xc);
    if (count > kMaxSecond) return false;
    return !count || engine::readable_span(recs, (size_t)count * kSecRecord) == (size_t)count * kSecRecord;
}

bool EngineDamage::track_list(char *v, char *&recs, u32 &count) const
{
    recs = nullptr;
    count = 0;
    if (!tracks_ok_) return true;                   // (none to tell on this build: the rest still goes)
    recs = *(char **)(v + tracks_);
    count = *(u32 *)(v + tracks_ + 0xc);
    if (count > kMaxTracks) return false;
    return !count || engine::readable_span(recs, (size_t)count * trk_size_) == (size_t)count * trk_size_;
}

bool EngineDamage::wheels(char *track, char *&list, u32 &count) const
{
    list = *(char **)(track + trk_wheels_);
    count = *(u32 *)(track + trk_wheels_ + 0xc);
    return list && count && count <= 64 && readable(list, (size_t)count * 16);
}

void EngineDamage::note_tracks(EntityKey key, char *recs, u32 count)
{
    std::lock_guard<std::mutex> g(owners_lock_);
    owners_[key] = { key, recs, count };
}

// ---------------------------------------------------------------- read (host) and write (joining game)
bool EngineDamage::read(EntityKey key, VehicleDamage &out)
{
    char *v = vehicle(key);
    std::vector<float *> mods;
    char *sec, *trk;
    u32 nsec, ntrk;
    if (!v || !module_list(v, mods) || !second_list(v, sec, nsec) || !track_list(v, trk, ntrk)) return false;
    note_tracks(key, trk, ntrk);
    out.modules.resize(mods.size());
    for (size_t i = 0; i < mods.size(); i++) out.modules[i] = *mods[i];
    out.left.resize(nsec);
    out.gone.resize(nsec);
    for (u32 k = 0; k < nsec; k++) {
        memcpy(&out.left[k], sec + (size_t)k * kSecRecord + kSecLeft, 4);
        out.gone[k] = (u8)sec[(size_t)k * kSecRecord + kSecGone];
    }
    out.buttoned = (u8)v[buttoned_];
    return read_tracks(key, out.tracks);
}

bool EngineDamage::read_tracks(EntityKey key, std::vector<TrackState> &out)
{
    out.clear();
    char *v = vehicle(key), *trk;
    u32 ntrk;
    if (!v || !track_list(v, trk, ntrk)) return false;
    out.resize(ntrk);
    for (u32 k = 0; k < ntrk; k++) {
        const char *t = trk + (size_t)k * trk_size_;
        memcpy(out[k].flags, t + trk_flags_, 4);
        memcpy(&out[k].repair, t + trk_repair_, 4);
    }
    return true;
}

bool EngineDamage::write(EntityKey key, const VehicleDamage &want)
{
    char *v = vehicle(key), *sec;
    u32 nsec;
    if (!v) return false;
    ModuleCache &c = modules_at_[key];
    u64 now = GetTickCount64();
    if (c.v != v || now - c.when >= 1000) {
        c.ok = module_list(v, c.at);
        c.v = v;
        c.when = now;
    }
    if (!c.ok || !second_list(v, sec, nsec) || c.at.size() != want.modules.size() || nsec != want.left.size()) return false;
    for (size_t i = 0; i < want.modules.size(); i++)
        if (memcmp(c.at[i], &want.modules[i], 4)) *c.at[i] = want.modules[i];
    for (u32 k = 0; k < nsec; k++) {
        char *r = sec + (size_t)k * kSecRecord;
        if (memcmp(r + kSecLeft, &want.left[k], 4)) memcpy(r + kSecLeft, &want.left[k], 4);
        r[kSecGone] = (char)want.gone[k];
    }
    v[buttoned_] = (char)want.buttoned;
    return true;
}

void EngineDamage::set_buttoned(EntityKey key, u8 buttoned)
{
    char *v = vehicle(key);
    if (v && (u8)v[buttoned_] != buttoned) v[buttoned_] = (char)buttoned;
}

// ---------------------------------------------------------------- tracks
float EngineDamage::repair_time(EntityKey key)
{
    char *v = vehicle(key);
    if (!v || !repair_time_) return 0;
    float t;
    memcpy(&t, v + repair_time_, 4);
    return t;
}

bool EngineDamage::set_repair(EntityKey key, u32 track, float progress)
{
    char *v = vehicle(key), *trk;
    u32 ntrk;
    if (!v || !track_list(v, trk, ntrk) || track >= ntrk) return false;
    memcpy(trk + (size_t)track * trk_size_ + trk_repair_, &progress, 4);
    return true;
}

bool EngineDamage::make_break(EntityKey key, u32 track, u32 wheel)
{
    char *v = vehicle(key), *trk, *list;
    u32 ntrk, nw;
    if (!g_break || !link_manager_ || !v || !track_list(v, trk, ntrk) || track >= ntrk) return false;
    char *t = trk + (size_t)track * trk_size_;
    if (t[trk_flags_]) return false;                // (broken here already)
    if (!wheels(t, list, nw)) return false;
    char *w = *(char **)(list + (size_t)(wheel < nw ? wheel : 0) * 16);
    void *mgr = *link_manager_;
    if (!mgr || !readable(mgr, 8)) return false;
    void *contacts = ((void *(*)(void *, u32, u64))(*(void ***)mgr)[12])(mgr, *(u32 *)(t + trk_linkset_), 0);
    if (!break_guarded(t, w, contacts)) return false;
    *(u32 *)(v + flag1_) = 0;                       // (as the break's callers do)
    return true;
}

bool EngineDamage::finish_repair(EntityKey key, u32 track)
{
    char *v = vehicle(key), *trk, *list;
    u32 ntrk, nw;
    if (!v || !track_list(v, trk, ntrk) || track >= ntrk) return false;
    char *t = trk + (size_t)track * trk_size_;
    memset(t + trk_flags_, 0, 3);
    if (wheels(t, list, nw))
        for (u32 k = 0; k < nw; k++) {
            list[(size_t)k * 16 + 8] = 1;
            char *w = *(char **)(list + (size_t)k * 16);
            if (readable(w, wheel_links_on_ + 1)) w[wheel_links_on_] = 1;
        }
    if (trk_phase_ && trk_phase_from_ && trk_repair_display_) {      // (2026: the links' phase back, the repair display 0)
        memcpy(t + trk_phase_, t + trk_phase_from_, 4);
        memset(t + trk_repair_display_, 0, 4);
    }
    *(u32 *)(v + flag1_) = 0;
    v[flag2_] = 0;
    return true;
}

// The break routine, any thread: dropped in a connected joining game, recorded on the host.
u64 EngineDamage::on_break(char *track, char *wheel, void *contacts)
{
    Verdict verdict = damage_ ? damage_->verdict() : Verdict::RunLocal;
    if (verdict == Verdict::Drop) {
        damage_->note_dropped_break();
        return 0;
    }
    bool was = readable(track + trk_flags_, 1) && track[trk_flags_] != 0;
    u64 r = g_break(track, wheel, contacts);
    if (verdict != Verdict::RunAndReplicate || was || !track[trk_flags_]) return r;
    TrackBreak b;
    bool found = false;
    {
        std::lock_guard<std::mutex> g(owners_lock_);
        for (auto &kv : owners_) {
            const TrackOwner &o = kv.second;
            if (o.recs && track >= o.recs && track < o.recs + (size_t)o.count * trk_size_ && (size_t)(track - o.recs) % trk_size_ == 0) {
                b.vehicle = o.key;
                b.track = (u32)((size_t)(track - o.recs) / trk_size_);
                found = true;
                break;
            }
        }
    }
    if (!found) return r;
    char *list;
    u32 nw;
    if (wheels(track, list, nw))
        for (u32 k = 0; k < nw; k++)
            if (*(char **)(list + (size_t)k * 16) == wheel) { b.wheel = k; break; }
    damage_->record_break(b);
    return r;
}

}  // namespace fl
