// Hits (MiusPlayer hits.cpp, 0BSD, VampyrCat).
//
// Whatever strikes a unit - a shell, a bullet, a fragment, a blast, a collision - ends in one call of the unit's own
// "I was hit" routine (adv_physic; i_techn and i_human vtable slot 81, 82 in 2026):
//     on_hit(unit, hit, kind, attacker, number, quiet)
//     hit: 0x80 bytes - place +0, direction +0x10, the surface's normal +0x20, the strike's numbers (calibre, energy,
//          what was left after the armour ...), the part struck +0x60 (a render handle), ammunition +0x68, a second
//          description +0x70, the firing unit +0x78
// It draws random numbers from the unit's own state (the module damage of a vehicle, a soldier's wound), so two games
// working out one hit get two outcomes: a tank burns in one game and drives on in the other.
//
// Here the host's game decides every hit (MiusPlayer: the struck unit's owner). Its hits are sent - recorded before the
// routine runs, so hits that follow inside it (a crew member struck through the armour) come after it - with the unit's
// random state; a joining game drops its own and carries out the host's with exactly those values.
//
// What changes from MiusPlayer:
//   * the part struck travels as its place in the unit's part list, checked by its node number. MiusPlayer sent the
//     render handle, which another game numbers differently in an operation battle (a mark fixed to a node that does
//     not exist crashed the renderer); it could only translate it once a full state of the unit had come.
//   * the ammunition is checked as a shot's is (AmmoCheck), so a description number matched wrongly does no damage.
//   * a soldier's condition (0..1) follows the host's as before, but a hit carried out here suspends the
//     old value until the host's new one comes, so the wound is not undone in between.
#pragma once
#include "event_codec.h"
#include <vector>

namespace fl {

static const size_t kHitRecord = 0x80, kHitRoom = 0xa0;       // (2026 betas read up to +0x94: zeros, as its callers leave them)
static const size_t kHitNumbers = 0x60, kHitPart = 0x60, kHitAfterPart = 0x64, kHitAmmo = 0x68, kHitDesc2 = 0x70, kHitShooter = 0x78;

enum class PartRef : u8 { None = 0, Index = 1, Raw = 2 };

struct HitEvent {
    EntityKey unit = 0;              // struck
    bool vehicle = false;
    u32 kind = 0, number = 0;        // the routine's arguments
    u8 quiet = 0;
    u32 seed = 0;                    // the unit's random state before the hit
    bool local = false;              // place, direction and normal are in the unit's own frame
    u8 numbers[kHitNumbers] = {};    // place, direction, normal, the strike's numbers
    u32 after_part = 0;              // +0x64
    PartRef part = PartRef::None;
    u32 part_index = 0;              // Index: place in the unit's part list
    u32 part_value = 0;              // Index: the node (handle & 0x3ff) as a check; Raw: the handle as it is
    u32 ammo = kNoDesc, desc2 = kNoDesc;
    AmmoCheck check;
    bool by_look = false;            // joining game, not sent: see ShotEvent
    EntityKey attacker = 0, shooter = 0;

    template <class S> bool serialize(S &s)
    {
        FL_SER(ser_key(s, unit));
        FL_SER(s.boolean(vehicle));
        FL_SER(s.varuint(kind));
        FL_SER(s.u32_(number));
        FL_SER(s.uint(quiet, 0, 255));
        FL_SER(s.u32_(seed));
        FL_SER(s.boolean(local));
        FL_SER(ser_sparse(s, numbers, kHitNumbers));
        FL_SER(s.u32_(after_part));
        u32 p = (u32)part;
        FL_SER(s.uint(p, 0, 2));
        if (S::reading) part = (PartRef)p;
        if (part == PartRef::Index) {
            FL_SER(s.uint(part_index, 0, 4095));
            FL_SER(s.uint(part_value, 0, 0x3ff));
        } else if (part == PartRef::Raw) {
            FL_SER(s.u32_(part_value));
        }
        FL_SER(ser_desc(s, ammo));
        FL_SER(ser_desc(s, desc2));
        if (ammo != kNoDesc) FL_SER(check.serialize(s));
        FL_SER(ser_key(s, attacker));
        FL_SER(ser_key(s, shooter));
        return true;
    }
};

struct HitsMsg {
    std::vector<HitEvent> hits;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)hits.size();
        FL_SER(s.uint(n, 1, 1024));
        if (S::reading) hits.resize(n);
        for (auto &h : hits) FL_SER(h.serialize(s));
        return true;
    }
};

// Soldiers' conditions as the host has them: each when it changed, all of them to a player who joins.
struct ConditionsMsg {
    struct Entry { EntityKey key = 0; float condition = 1; };
    std::vector<Entry> entries;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)entries.size();
        FL_SER(s.uint(n, 1, 8192));
        if (S::reading) entries.resize(n);
        for (auto &e : entries) {
            FL_SER(ser_key(s, e.key));
            FL_SER(s.f32(e.condition));                         // (exact: the bands are 0.1, 0.5, 0.95)
            if (S::reading && (e.condition < -1 || e.condition > 2)) return false;
        }
        return true;
    }
};

// condition bands: what the battle's result and the soldier's update tell apart
inline int condition_band(float c) { return c < 0.1f ? 0 : c < 0.5f ? 1 : c < 0.95f ? 2 : 3; }

// Carries out a hit of the host in this game, inside Authority::Injecting, past the hook.
class IHitExecutor {
public:
    enum class Result : u8 { Done = 0, NoSuchUnit, NoSuchDescription, NoSuchPart, NotPossibleHere, Count };
    virtual ~IHitExecutor() {}
    virtual Result apply(const HitEvent &h) = 0;
};
const char *hit_result_text(IHitExecutor::Result r);

}  // namespace fl
