// Soldiers' animation and vehicles' gun angles (MiusPlayer anim.cpp, guns.cpp; 0BSD, VampyrCat).
//
// Soldier animation. Every soldier has an instance in the animation manager (a record per soldier); his own code tells
// the manager what it wants through small setters (the state to be in - stand, lie, run, crawl -, a group of extra
// animations chosen by name, one of the group played, a few numbers for how it plays) and the manager moves the figure.
// None of it is in a saved state, and each game's own soldier code decided it for every soldier: MiusPlayer measured
// 36 to 46 of 131 soldiers shown in another state in the other game at any moment ("runs lying down"). So what a
// soldier's animation is asked to do is his deciding game's: it sends the record's values when they change; in the
// other games the soldier's own code is not let through to the setters and the deciding game's values are written into
// the record before every step. How a soldier is turned (the direction he lies in, his lying body's angles, his
// headings) comes with them - else this game's soldier code turned him its own way between states, and he was seen
// turning slowly and snapping back.
//
// Gun angles. A vehicle's weapons' traverse and elevation came only with its saved state; in between this game's own
// gunner turned the turret wherever it would aim. They now come with the transforms, and the receiving game moves its
// copy's guns from the angles before to the newest over the time between two messages.
//
// Both are state (the newest wins) on the unreliable state channel: what a soldier is asked to do goes at once when it
// changes, numbers that drift when they have moved enough, everything again after a while (MiusPlayer's rules).
#pragma once
#include "event_codec.h"
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace fl {

static const u32 kMaxGuns = 6;
static const size_t kMaxGroupName = 27;

struct SoldierPose {
    // the animation manager's record
    u32 want = 0, play = 0, variant = 0, p100 = 0, p114 = 0;
    float d4 = 0, a = 0, b = 0, c = 0, p128 = 0, p12c = 0;      // how it plays (d4: posed how often; a, b: the layers' speed)
    u8 b136 = 0, b139 = 0;
    std::string group;                                        // the group of extra animations chosen, by name ("": none)
    // how the soldier is turned
    u32 dir8 = 0xff;                                          // the direction he lies in (0..7; else: not known)
    float lie[3] = {}, heading[2] = {};
    u8 facing_valid = 0;                                      // bits: lie 0..2, heading 3..4

    // what he is asked to do (goes at once when it changes)
    bool asked_differs(const SoldierPose &o) const
    {
        auto zero = [](float x) { return x < 0.0001f && x > -0.0001f; };
        return want != o.want || play != o.play || variant != o.variant || p100 != o.p100 || p114 != o.p114 || b136 != o.b136 ||
               b139 != o.b139 || group != o.group || dir8 != o.dir8 || zero(d4) != zero(o.d4) || zero(a) != zero(o.a) || zero(b) != zero(o.b);
    }
    // numbers that drift: moved enough to send
    bool drifted(const SoldierPose &o) const
    {
        auto apart = [](float x, float y, float eps) { float d = x - y; return d > eps || d < -eps; };
        bool away = facing_valid != o.facing_valid;
        for (int i = 0; i < 3; i++) away = away || apart(lie[i], o.lie[i], 0.01f);
        for (int i = 0; i < 2; i++) away = away || apart(heading[i], o.heading[i], 0.01f);
        return away || apart(d4, o.d4, 0.005f) || apart(a, o.a, 0.005f) || apart(b, o.b, 0.005f) || apart(c, o.c, 0.005f) ||
               apart(p128, o.p128, 0.005f) || apart(p12c, o.p12c, 0.005f);
    }
    bool same(const SoldierPose &o) const { return !asked_differs(o) && !drifted(o) && !memcmp(lie, o.lie, sizeof lie) &&
                                                   !memcmp(heading, o.heading, sizeof heading) && d4 == o.d4 && a == o.a && b == o.b &&
                                                   c == o.c && p128 == o.p128 && p12c == o.p12c; }
    // NaNs (never sent) to nought / not valid
    void sanitize()
    {
        for (float *f : { &d4, &a, &b, &c, &p128, &p12c }) if (!std::isfinite(*f)) *f = 0;
        for (int i = 0; i < 3; i++) if (!std::isfinite(lie[i])) { lie[i] = 0; facing_valid &= ~(1 << i); }
        for (int i = 0; i < 2; i++) if (!std::isfinite(heading[i])) { heading[i] = 0; facing_valid &= ~(1 << (3 + i)); }
        if (group.size() > kMaxGroupName) group.clear();
    }

    template <class S> bool serialize(S &s)
    {
        FL_SER(s.varuint(want));
        FL_SER(s.varuint(play));
        FL_SER(s.varuint(variant));            // (0xffffffff: none - five bytes)
        FL_SER(s.varuint(p100));
        FL_SER(s.varuint(p114));
        for (float *f : { &d4, &a, &b, &c, &p128, &p12c }) FL_SER(s.f32(*f));
        FL_SER(s.uint(b136, 0, 255));
        FL_SER(s.uint(b139, 0, 255));
        u32 n = (u32)group.size();
        FL_SER(s.uint(n, 0, (u32)kMaxGroupName));
        if (S::reading) group.assign(n, '\0');
        if (n) FL_SER(s.bytes(&group[0], n));
        FL_SER(s.uint(dir8, 0, 255));
        FL_SER(s.uint(facing_valid, 0, 31));
        for (int i = 0; i < 3; i++) if (facing_valid & (1 << i)) FL_SER(s.f32(lie[i]));
        for (int i = 0; i < 2; i++) if (facing_valid & (1 << (3 + i))) FL_SER(s.f32(heading[i]));
        return true;
    }
};

struct GunAngles {
    u32 n = 0;
    float a[kMaxGuns][2] = {};          // per weapon: traverse, elevation (radians)
    bool moved(const GunAngles &o, float eps = 0.0005f) const
    {
        if (n != o.n) return true;
        for (u32 k = 0; k < n; k++)
            if (std::fabs(a[k][0] - o.a[k][0]) > eps || std::fabs(a[k][1] - o.a[k][1]) > eps) return true;
        return false;
    }
};

// One state-channel message: a game's soldiers' poses and vehicles' guns that are due, newest wins (stamp: the sender's
// milliseconds since its session began - a receiver drops what is older than what it has).
struct PosesMsg {
    u32 stamp = 0;
    std::vector<std::pair<EntityKey, SoldierPose>> soldiers;
    std::vector<std::pair<EntityKey, GunAngles>> guns;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(stamp));
        u32 n = (u32)soldiers.size();
        FL_SER(s.uint(n, 0, 64));
        if (S::reading) soldiers.resize(n);
        for (auto &e : soldiers) {
            FL_SER(ser_key(s, e.first));
            if (key_kind(e.first) != ENTITY_SOLDIER) return false;
            FL_SER(e.second.serialize(s));
        }
        u32 g = (u32)guns.size();
        FL_SER(s.uint(g, 0, 128));
        if (S::reading) guns.resize(g);
        for (auto &e : guns) {
            FL_SER(ser_key(s, e.first));
            if (key_kind(e.first) != ENTITY_VEHICLE) return false;
            FL_SER(s.uint(e.second.n, 0, kMaxGuns));
            for (u32 k = 0; k < e.second.n; k++) {
                FL_SER(s.f32(e.second.a[k][0]));
                FL_SER(s.f32(e.second.a[k][1]));
            }
        }
        return n + g > 0;
    }
};

// A game's soldiers' animation records and vehicles' guns: the engine's (EnginePoses) or a test's.
class IPoses {
public:
    virtual ~IPoses() {}
    virtual bool read_pose(EntityKey soldier, SoldierPose &out) = 0;
    virtual bool write_pose(EntityKey soldier, const SoldierPose &p) = 0;
    // the soldiers whose own animation orders are held back here (another game decides them); empty: none
    virtual void follow(const std::vector<EntityKey> &soldiers) = 0;
    virtual bool read_guns(EntityKey vehicle, GunAngles &out) = 0;
    virtual bool write_guns(EntityKey vehicle, const GunAngles &g) = 0;
};

// the way from a to b the short way round, k of it (angles in radians)
inline float angle_toward(float a, float b, float k)
{
    float d = b - a;
    while (d > 3.14159265f) d -= 6.2831853f;
    while (d < -3.14159265f) d += 6.2831853f;
    return a + d * k;
}

}  // namespace fl
