#include "engine_shots.h"
#include "../core/log.h"
#include "../sim/session.h"
#include "../sim/systems/shot_system.h"
#include <cstring>

namespace fl {

using engine::Object;
using engine::readable;

// The engine's signatures (MiusPlayer shots.cpp; the same in all four known builds but the flare's 7th argument):
typedef void (*LaunchFn)(char *shellphys, char *rec, u64 flags, float *pos, void *obj5, u32 arg6);
typedef void (*ExplodeFn)(char *shellphys, char *rec);
typedef void (*DetonateFn)(char *vehicle, float dt);
typedef void (*FlareFn)(char *div, float *pos, u32 kind, float *dir, u32 side, int arg6, const void *params);

static EngineShots *g_self;
static LaunchFn g_launch;
static ExplodeFn g_explode;
static DetonateFn g_detonate;
static FlareFn g_flare;
static char *g_blowing_up;           // the vehicle whose crew is blowing it up right now: the explosion is its

// ---------------------------------------------------------------- hook entry points
static void launch_hook(char *sp, char *rec, u64 flags, float *pos, void *obj5, u32 arg6)
{
    if (!g_self || (flags & 2) || !g_self->judged() || !readable(rec, kLaunchRecord)) {
        g_launch(sp, rec, flags, pos, obj5, arg6);
        return;
    }
    g_self->launch(sp, rec, flags, pos, obj5, arg6);
}

static void explode_hook(char *sp, char *rec)
{
    if (!g_self || !g_self->judged() || !readable(rec, kExplosionRecord)) {
        g_explode(sp, rec);
        return;
    }
    g_self->explode(sp, rec);
}

static void detonate_hook(char *vehicle, float dt)
{
    char *outer = g_blowing_up;
    g_blowing_up = vehicle;
    g_detonate(vehicle, dt);
    g_blowing_up = outer;
}

static void flare_hook(char *div, float *pos, u32 kind, float *dir, u32 side, int arg6, const void *params)
{
    if (g_self && !g_self->flare_has_params()) params = nullptr;      // (2024: no 7th argument - whatever is on the stack)
    if (!g_self || !g_self->judged() || !readable(pos, 12) || !readable(dir, 16) || (params && !readable(params, kFlareParams))) {
        g_flare(div, pos, kind, dir, side, arg6, params);
        return;
    }
    g_self->flare(div, pos, kind, dir, side, arg6, params);
}

// ---------------------------------------------------------------- setup
EngineShots::EngineShots(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g_self = this;
    flare_params_ = db_.has_field("flare.params");
}

EngineShots::~EngineShots()
{
    if (g_self == this) g_self = nullptr;
}

void EngineShots::bind(Session *session, ShotSystem *shots)
{
    session_ = session;
    shots_ = shots;
    if (shots_) shots_->set_executor(this);
}

void EngineShots::install()
{
    if (!db_.has_field("objman.slot_desc_id") || !db_.has_field("ammo.code")) {
        FL_WARN("shots: this build's description look-ups are not mapped - each game fires for itself");
        return;
    }
    bool shots = Feature("shots", hooks_).detour("shellphys_launch", db_.code("shellphys_launch"), (void *)launch_hook, (void **)&g_launch).commit();
    if (!shots) {
        FL_WARN("shots: the launch could not be hooked - each game fires for itself");
        return;
    }
    // the crew's countdown only matters with the explosion hooked: one feature, both or neither
    Feature("explosions", hooks_)
        .detour("shellphys_explode", db_.code("shellphys_explode"), (void *)explode_hook, (void **)&g_explode)
        .detour("vehicle_detonate", db_.code("vehicle_detonate"), (void *)detonate_hook, (void **)&g_detonate)
        .commit();
    Feature("flares", hooks_).detour("divisions_flare", db_.code("divisions_flare"), (void *)flare_hook, (void **)&g_flare).commit();
}

void EngineShots::on_sim_step()
{
    if (!main_thread_) main_thread_ = GetCurrentThreadId();
}

bool EngineShots::judged() const
{
    // (a replay calls the engine past the hooks: what reaches them during one is a consequence of it - judged too)
    return session_ && shots_ && main_thread_ && GetCurrentThreadId() == main_thread_;
}

char *EngineShots::shellphys()
{
    if (!shellphys_) shellphys_ = (char *)engine::find_object(world_.objman(), "i_shellphys", "shellphys");
    return shellphys_;
}

char *EngineShots::divisions()
{
    if (!divisions_) divisions_ = (char *)engine::find_object(world_.objman(), "i_divisions", "divisions");
    return divisions_;
}

void EngineShots::desc_and_check(void *ammo, u32 &id, AmmoCheck &check)
{
    id = world_.desc_id(ammo);
    world_.ammo_check(ammo, check.two, check.code);
}

// ---------------------------------------------------------------- this game's own (the host's: recorded)
void EngineShots::launch(char *sp, char *rec, u64 flags, float *pos, void *obj5, u32 arg6)
{
    shellphys_ = sp;
    void *shooter = *(void **)(rec + kLaunchShooter);
    EntityKey key = 0;
    world_.key_of(shooter, key);           // not a unit (or none: off-map fire): the battle's, not a unit's
    Verdict v = shots_->verdict(*session_, key);
    if (v == Verdict::Drop) {
        shots_->note_dropped();
        return;
    }
    g_launch(sp, rec, flags, pos, obj5, arg6);
    void *ammo = *(void **)(rec + kLaunchAmmo), *weapon = *(void **)(rec + kLaunchWeapon);
    if (v != Verdict::RunAndReplicate || !ammo || !weapon) return;
    ShotEvent e;
    e.kind = ShotKind::Launch;
    e.time_ms = now_ms();
    desc_and_check(ammo, e.ammo, e.check);
    e.weapon = world_.desc_id(weapon);
    e.desc3 = world_.desc_id(*(void **)(rec + kLaunchDesc3));
    e.shooter = key;
    world_.key_of(*(void **)(rec + kLaunchObj2), e.obj2);
    world_.key_of(obj5, e.obj5);
    e.flags = (u8)flags;
    e.arg6 = arg6;
    e.has_pos = pos && readable(pos, 16);
    if (e.has_pos) memcpy(e.pos, pos, 16);
    memcpy(e.record, rec, kLaunchRecord);
    memset(e.record + kLaunchAmmo, 0, kLaunchObj2 + 8 - kLaunchAmmo);    // the four pointers
    memset(e.record + kLaunchDesc3, 0, 8);
    shots_->record(*session_, e);
}

void EngineShots::explode(char *sp, char *rec)
{
    shellphys_ = sp;
    EntityKey vehicle = 0;
    world_.key_of(g_blowing_up, vehicle);
    Verdict v = shots_->verdict(*session_, vehicle);
    if (v == Verdict::Drop) {
        shots_->note_dropped();
        return;
    }
    g_explode(sp, rec);
    void *d1 = *(void **)(rec + kExplosionDesc1), *d2 = *(void **)(rec + kExplosionDesc2);
    if (v != Verdict::RunAndReplicate || (!d1 && !d2)) return;
    ShotEvent e;
    e.kind = ShotKind::Explosion;
    e.time_ms = now_ms();
    e.weapon = world_.desc_id(d1);
    if (d2) desc_and_check(d2, e.ammo, e.check);
    e.shooter = vehicle;
    memcpy(e.record, rec, kExplosionDesc1);
    shots_->record(*session_, e);
}

void EngineShots::flare(char *div, float *pos, u32 kind, float *dir, u32 side, int arg6, const void *params)
{
    divisions_ = div;
    Verdict v = shots_->verdict(*session_, 0);
    if (v == Verdict::Drop) {
        shots_->note_dropped();
        return;
    }
    g_flare(div, pos, kind, dir, side, arg6, params);
    if (v != Verdict::RunAndReplicate) return;
    ShotEvent e;
    e.kind = ShotKind::Flare;
    e.time_ms = now_ms();
    memcpy(e.pos, pos, 12);
    memcpy(e.dir, dir, 16);
    e.flare_kind = kind;
    e.side = side;
    e.flare_arg = arg6;
    e.has_params = params != nullptr;
    if (params) memcpy(e.params, params, kFlareParams);
    shots_->record(*session_, e);
}

// ---------------------------------------------------------------- the host's, replayed here
IShotExecutor::Result EngineShots::replay(const ShotEvent &e)
{
    switch (e.kind) {
    case ShotKind::Launch: {
        char *sp = shellphys();
        if (!g_launch || !sp) return Result::NotPossibleHere;
        void *ammo = world_.desc_ptr(e.ammo), *weapon = world_.desc_ptr(e.weapon);
        AmmoCheck here;
        if (!ammo || !weapon || !world_.ammo_check(ammo, here.two, here.code) || here != e.check) return Result::NoSuchDescription;
        Object *shooter = e.shooter ? world_.object_of(e.shooter) : nullptr;
        if (e.shooter && !shooter) return Result::NoSuchUnit;
        alignas(16) char rec[kLaunchRoom] = {};
        memcpy(rec, e.record, kLaunchRecord);
        *(void **)(rec + kLaunchAmmo) = ammo;
        *(void **)(rec + kLaunchWeapon) = weapon;
        *(void **)(rec + kLaunchShooter) = shooter;
        *(void **)(rec + kLaunchObj2) = e.obj2 ? world_.object_of(e.obj2) : nullptr;
        *(void **)(rec + kLaunchDesc3) = world_.desc_ptr(e.desc3);
        alignas(16) float pos[4];
        memcpy(pos, e.pos, 16);
        g_launch(sp, rec, e.flags & ~2ull, e.has_pos ? pos : nullptr, e.obj5 ? world_.object_of(e.obj5) : nullptr, e.arg6);
        return Result::Done;
    }
    case ShotKind::Explosion: {
        char *sp = shellphys();
        if (!g_explode || !sp) return Result::NotPossibleHere;
        void *d1 = world_.desc_ptr(e.weapon), *d2 = world_.desc_ptr(e.ammo);
        if ((e.weapon != kNoDesc && !d1) || (e.ammo != kNoDesc && !d2)) return Result::NoSuchDescription;
        AmmoCheck here;
        if (d2 && (!world_.ammo_check(d2, here.two, here.code) || here != e.check)) return Result::NoSuchDescription;
        alignas(16) char rec[kExplosionRecord] = {};
        memcpy(rec, e.record, kExplosionDesc1);
        *(void **)(rec + kExplosionDesc1) = d1;
        *(void **)(rec + kExplosionDesc2) = d2;
        g_explode(sp, rec);
        return Result::Done;
    }
    case ShotKind::Flare: {
        char *div = divisions();
        if (!g_flare || !div) return Result::NotPossibleHere;
        alignas(16) float pos[4] = { e.pos[0], e.pos[1], e.pos[2], 0 }, dir[4];
        memcpy(dir, e.dir, 16);
        alignas(16) u8 params[kFlareParams];
        memcpy(params, e.params, kFlareParams);
        g_flare(div, pos, e.flare_kind, dir, e.side, e.flare_arg, e.has_params && flare_params_ ? params : nullptr);
        return Result::Done;
    }
    default:
        return Result::NotPossibleHere;
    }
}

}  // namespace fl
