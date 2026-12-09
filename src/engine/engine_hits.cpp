#include "engine_hits.h"
#include "../core/log.h"
#include "../sim/systems/hit_system.h"
#include <cstring>

namespace fl {

using engine::Object;
using engine::readable;

static EngineHits *g_self;
static EngineHits::OnHit g_techn_hit, g_human_hit;

static void techn_hit_hook(Object *unit, float *hit, u32 kind, void *attacker, u32 number, char quiet)
{
    if (!g_self) { g_techn_hit(unit, hit, kind, attacker, number, quiet); return; }
    g_self->hit(g_techn_hit, true, unit, hit, kind, attacker, number, quiet);
}

static void human_hit_hook(Object *unit, float *hit, u32 kind, void *attacker, u32 number, char quiet)
{
    if (!g_self) { g_human_hit(unit, hit, kind, attacker, number, quiet); return; }
    g_self->hit(g_human_hit, false, unit, hit, kind, attacker, number, quiet);
}

// (no C++ objects here: structured exception handling needs a frame without unwinding)
static bool call_guarded(EngineHits::OnHit fn, Object *unit, float *hit, u32 kind, void *attacker, u32 number, char quiet)
{
    __try {
        fn(unit, hit, kind, attacker, number, quiet);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

EngineHits::EngineHits(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g_self = this;
    seed_vehicle_ = db_.has_field("techn.hit_seed") ? db_.field("techn.hit_seed") : 0;
    seed_soldier_ = db_.has_field("human.hit_seed") ? db_.field("human.hit_seed") : 0;
}

EngineHits::~EngineHits()
{
    if (g_self == this) g_self = nullptr;
}

void EngineHits::bind(HitSystem *hits)
{
    hits_ = hits;
    if (hits_) hits_->set_executor(this);
}

void EngineHits::install()
{
    if (!seed_vehicle_ || !seed_soldier_ || !db_.has_field("unit.on_hit_slot") || !db_.has_field("objman.slot_desc_id")) {
        FL_WARN("hits: not mapped for this build - each game works out every hit for itself");
        return;
    }
    int slot = (int)db_.field("unit.on_hit_slot");
    CodeSite tv = db_.code("techn_vtable"), hv = db_.code("human_vtable");
    CodeSite tf = db_.code("techn_on_hit"), hf = db_.code("human_on_hit");
    if (!tv.address || !hv.address || !tf.address || !hf.address) {
        FL_WARN("hits: the unit classes' tables are not known here - each game works out every hit for itself");
        return;
    }
    if (!Feature("hits", hooks_)
             .vtable("techn_on_hit", (void **)tv.address, slot, tf.address, (void *)techn_hit_hook, (void **)&g_techn_hit)
             .vtable("human_on_hit", (void **)hv.address, slot, hf.address, (void *)human_hit_hook, (void **)&g_human_hit)
             .commit())
        FL_WARN("hits: could not be hooked - each game works out every hit for itself");
}

// ---------------------------------------------------------------- the part struck
// As its place in the unit's part list (the node number as a check) when it is one of the unit's own parts; as the raw
// handle otherwise (a part of something the unit carries), which the other game takes only if it names one of the
// unit's own node groups there (MiusPlayer's rule).
bool EngineHits::part_ref(const Object *unit, u32 handle, HitEvent &h) const
{
    if (handle == 0xffffffffu) { h.part = PartRef::None; return true; }
    const u32 *first = nullptr;
    u32 count = 0;
    size_t stride = 0;
    if (world_.part_handles(unit, first, count, stride))
        for (u32 i = 0; i < count; i++)
            if (first[i * stride] == handle) {
                h.part = PartRef::Index;
                h.part_index = i;
                h.part_value = handle & 0x3ff;
                return true;
            }
    h.part = PartRef::Raw;
    h.part_value = handle;
    return true;
}

bool EngineHits::part_here(const Object *unit, const HitEvent &h, u32 &handle) const
{
    if (h.part == PartRef::None) { handle = 0xffffffffu; return true; }
    const u32 *first = nullptr;
    u32 count = 0;
    size_t stride = 0;
    if (!world_.part_handles(unit, first, count, stride)) return false;
    if (h.part == PartRef::Index) {
        if (h.part_index >= count || (first[h.part_index * stride] & 0x3ff) != h.part_value) return false;
        handle = first[h.part_index * stride];
        return true;
    }
    for (u32 i = 0; i < count; i++)
        if (first[i * stride] >> 10 == h.part_value >> 10) {
            handle = h.part_value;
            return true;
        }
    return false;
}

// ---------------------------------------------------------------- this game's (the host's: recorded)
void EngineHits::hit(OnHit engine_fn, bool vehicle, Object *unit, float *hit, u32 kind, void *attacker, u32 number, char quiet)
{
    EntityKey key;
    if (!hits_ || !readable(hit, kHitRecord) || !world_.object_key(unit, key)) {
        engine_fn(unit, hit, kind, attacker, number, quiet);
        return;
    }
    Verdict v = hits_->verdict();
    if (v == Verdict::Drop) {
        hits_->note_dropped();        // the host's game says what struck it
        return;
    }
    if (v == Verdict::RunAndReplicate) {
        HitEvent h;
        h.unit = key;
        h.vehicle = vehicle;
        h.kind = kind;
        h.number = number;
        h.quiet = (u8)quiet;
        size_t seed_at = vehicle ? seed_vehicle_ : seed_soldier_;
        if (readable((char *)unit + seed_at, 4)) memcpy(&h.seed, (char *)unit + seed_at, 4);
        memcpy(h.numbers, hit, kHitNumbers);
        h.local = world_.to_local(unit, (float *)h.numbers, true) && world_.to_local(unit, (float *)(h.numbers + 0x10), false) &&
                  world_.to_local(unit, (float *)(h.numbers + 0x20), false);
        if (!h.local) memcpy(h.numbers, hit, kHitNumbers);
        memcpy(&h.after_part, (char *)hit + kHitAfterPart, 4);
        u32 part;
        memcpy(&part, (char *)hit + kHitPart, 4);
        part_ref(unit, part, h);
        void *ammo = *(void **)((char *)hit + kHitAmmo), *desc2 = *(void **)((char *)hit + kHitDesc2);
        if (ammo && readable(ammo, 0x10)) {
            h.ammo = world_.desc_id(ammo);
            world_.ammo_check(ammo, h.check.two, h.check.code);
        }
        if (desc2 && readable(desc2, 0x10)) h.desc2 = world_.desc_id(desc2);
        world_.object_key(attacker, h.attacker);
        world_.object_key(*(void **)((char *)hit + kHitShooter), h.shooter);
        hits_->record(h);             // before it runs: the hits that follow inside it come after it there too
    }
    engine_fn(unit, hit, kind, attacker, number, quiet);
}

// ---------------------------------------------------------------- the host's, carried out here
IHitExecutor::Result EngineHits::apply(const HitEvent &h)
{
    OnHit fn = h.vehicle ? g_techn_hit : g_human_hit;
    if (!fn) return Result::NotPossibleHere;
    Object *unit = world_.object_of(h.unit);
    if (!unit) return Result::NoSuchUnit;
    if ((key_kind(h.unit) == ENTITY_VEHICLE) != h.vehicle) return Result::NoSuchUnit;
    size_t seed_at = h.vehicle ? seed_vehicle_ : seed_soldier_;
    if (!readable((char *)unit + seed_at, 4)) return Result::NoSuchUnit;
    // the descriptions, checked as a shot's are
    void *ammo = world_.desc_ptr(h.ammo), *desc2 = world_.desc_ptr(h.desc2);
    if ((h.ammo != kNoDesc && !ammo) || (h.desc2 != kNoDesc && !desc2)) return Result::NoSuchDescription;
    if (ammo) {
        AmmoCheck here;
        if (!world_.ammo_check(ammo, here.two, here.code) || here != h.check) return Result::NoSuchDescription;
    }
    // the part: a node this game does not have would be a mark fixed to nothing (MiusPlayer: a renderer crash)
    u32 part;
    if (!part_here(unit, h, part)) return Result::NoSuchPart;
    alignas(16) u8 rec[kHitRoom] = {};
    memcpy(rec, h.numbers, kHitNumbers);
    if (h.local &&
        !(world_.to_world(unit, (float *)rec, true) && world_.to_world(unit, (float *)(rec + 0x10), false) && world_.to_world(unit, (float *)(rec + 0x20), false)))
        return Result::NotPossibleHere;
    memcpy(rec + kHitPart, &part, 4);
    memcpy(rec + kHitAfterPart, &h.after_part, 4);
    void *shooter = h.shooter ? world_.object_of(h.shooter) : nullptr, *attacker = h.attacker ? world_.object_of(h.attacker) : nullptr;
    memcpy(rec + kHitAmmo, &ammo, 8);
    memcpy(rec + kHitDesc2, &desc2, 8);
    memcpy(rec + kHitShooter, &shooter, 8);
    memcpy((char *)unit + seed_at, &h.seed, 4);
    return call_guarded(fn, unit, (float *)rec, h.kind, attacker, h.number, (char)h.quiet) ? Result::Done : Result::NotPossibleHere;
}

}  // namespace fl
