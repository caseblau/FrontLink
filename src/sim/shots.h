// Shots: every shell, bullet, grenade and flare (MiusPlayer shots.cpp, 0BSD, VampyrCat).
//
// The engine makes each one through one routine, so each is one event here:
//   Launch      i_shellphys slot 3 "launch" (basic_physic): projectile, trail, tracer, muzzle flash, sound, the report
//               computer opponents hear. A unit's own update calls it when the unit fires; off-map fire has no unit.
//   Explosion   i_shellphys slot 4: ammunition going off with no flight - a crew blowing up its own vehicle.
//   Flare       the divisions manager's flare (adv_game): a squad lighting the night, an illumination mission.
//
// Every game simulates every unit, so left alone each game fires every weapon by itself - at slightly different moments
// and directions, sometimes not at all. MiusPlayer gave each launch to the game that owned the unit. Here the host's game
// decides them all (Authority): the host's launches are sent, a joining game drops its own and replays the host's with
// exactly the host's values. A joining player's units fire on the host as the orders he sent there say.
//
// MiusPlayer sent each as a 220-byte record, five to a datagram, with its own resend queue. Here a tick's events go in
// one message on the reliable events channel; a launch record's zero words are left out (about 100 bytes a shot).
#pragma once
#include "event_codec.h"
#include <vector>

namespace fl {

enum class ShotKind : u8 { Launch = 0, Explosion = 1, Flare = 2, Count };
const char *shot_kind_name(ShotKind k);

// The engine's records (the same in all four known builds).
//   launch    0x90 bytes: place +0, direction +0x10, speed +0x30; pointers: ammunition +0x38, weapon +0x40, firing object
//             +0x48, another object +0x50, a description +0x60; side code +0x68 (off-map fire's side)
//   explosion 0x58 bytes: place +0; two description pointers +0x40 / +0x48, the only things slot 4 reads after the place
static const size_t kLaunchRecord = 0x90, kLaunchRoom = 0xb0;     // (one 2026 beta reads +0x90..+0xaf too: zeros)
static const size_t kLaunchAmmo = 0x38, kLaunchWeapon = 0x40, kLaunchShooter = 0x48, kLaunchObj2 = 0x50, kLaunchDesc3 = 0x60, kLaunchSide = 0x68;
static const size_t kExplosionRecord = 0x58, kExplosionDesc1 = 0x40, kExplosionDesc2 = 0x48;
static const size_t kFlareParams = 24;                             // 2026's flare: six numbers of its own, or none

struct ShotEvent {
    ShotKind kind = ShotKind::Launch;
    u32 time_ms = 0;                 // the host's battle time
    // descriptions, by the host's numbers (explosion: ammo = the second description, weapon = the first)
    u32 ammo = kNoDesc, weapon = kNoDesc, desc3 = kNoDesc;
    AmmoCheck check;
    bool by_look = false;            // joining game, not sent: the other numbers are sure - the ammunition may be found by its check
    // objects (0: none, or not a unit). Explosion: shooter = the vehicle blown up.
    EntityKey shooter = 0, obj2 = 0, obj5 = 0;
    // launch arguments
    u8 flags = 0;
    u32 arg6 = 0;
    bool has_pos = false;
    float pos[4] = {};               // launch: the 4th argument; flare: its place
    // launch / explosion record, pointers blanked
    u8 record[kLaunchRecord] = {};
    // flare
    float dir[4] = {};
    u32 flare_kind = 0, side = 0;
    i32 flare_arg = 0;
    bool has_params = false;
    u8 params[kFlareParams] = {};

    template <class S> bool serialize(S &s)
    {
        u32 k = (u32)kind;
        FL_SER(s.uint(k, 0, (u32)ShotKind::Count - 1));
        if (S::reading) kind = (ShotKind)k;
        switch (kind) {
        case ShotKind::Launch:
            FL_SER(ser_desc(s, ammo));
            FL_SER(ser_desc(s, weapon));
            FL_SER(ser_desc(s, desc3));
            if (ammo != kNoDesc) FL_SER(check.serialize(s));
            FL_SER(ser_key(s, shooter));
            FL_SER(ser_key(s, obj2));
            FL_SER(ser_key(s, obj5));
            FL_SER(s.uint(flags, 0, 255));
            FL_SER(s.varuint(arg6));
            FL_SER(s.boolean(has_pos));
            if (has_pos) FL_SER(s.bytes(pos, 16));
            FL_SER(ser_sparse(s, record, kLaunchRecord));
            break;
        case ShotKind::Explosion:
            FL_SER(ser_desc(s, ammo));
            FL_SER(ser_desc(s, weapon));
            if (ammo != kNoDesc) FL_SER(check.serialize(s));
            FL_SER(ser_key(s, shooter));
            FL_SER(ser_sparse(s, record, kExplosionDesc1));
            break;
        case ShotKind::Flare:
            FL_SER(s.bytes(pos, 12));
            FL_SER(s.bytes(dir, 16));
            FL_SER(s.u32_(flare_kind));
            FL_SER(s.u32_(side));
            FL_SER(s.sint(flare_arg, -0x40000000, 0x3fffffff));
            FL_SER(s.boolean(has_params));
            if (has_params) FL_SER(s.bytes(params, kFlareParams));
            break;
        default:
            return false;
        }
        return true;
    }
};

// A network tick's events, in the order the host's engine made them; times as gaps from the previous one.
struct ShotsMsg {
    std::vector<ShotEvent> events;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)events.size();
        FL_SER(s.uint(n, 1, 1024));
        if (S::reading) events.resize(n);
        u32 prev = 0;
        for (u32 i = 0; i < n; i++) {
            ShotEvent &e = events[i];
            u32 t = e.time_ms;
            if (i == 0) FL_SER(s.u32_(t));
            else {
                u32 gap = S::writing ? (e.time_ms >= prev ? e.time_ms - prev : 0) : 0;
                FL_SER(s.varuint(gap));
                t = prev + gap;
            }
            if (S::reading) e.time_ms = t;
            prev = t;
            FL_SER(e.serialize(s));
        }
        return true;
    }
};

// Replays a shot of the host in this game (a joining game's engine), inside Authority::Injecting.
class IShotExecutor {
public:
    enum class Result : u8 { Done = 0, NoSuchUnit, NoSuchDescription, NotPossibleHere, Count };
    virtual ~IShotExecutor() {}
    virtual Result replay(const ShotEvent &e) = 0;
};
const char *shot_result_text(IShotExecutor::Result r);

}  // namespace fl
