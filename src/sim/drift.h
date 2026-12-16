// Drift reports: does the joining game show the host's units where the host has them?
//
// Factorio and OpenTTD send checksums of their game state; a mismatch says *that* the games drifted apart, not *why*,
// so Factorio also saves both sides' state for the report. Here, cheaply and with the cause in the log:
//   1. Every 10 s the host sends each joining game, per group of 32 units (by manifest index), a hash of the places of
//      those of its units that have stood still for 3 s - only units it decides and he is shown (versus: not the hidden
//      enemy). Places go into the hash rounded to 1 m.
//   2. The joining game hashes the same units as its game has them. For a group that differs it asks for the places.
//   3. The host sends them; the joining game logs every unit more than 1 m from where the host has it, with both
//      places ("drift: ..."). A hash that differed only by rounding reports nothing.
//   4. A few seconds later it tells the host what came of it, so that both players can see whether the battle is in step.
#pragma once
#include "../core/types.h"
#include "../net/serialize.h"
#include <vector>

namespace fl {

struct DriftGroup {
    u32 group = 0, mask = 0, hash = 0;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.varuint(group));
        FL_SER(s.u32_(mask));
        FL_SER(s.u32_(hash));
        return true;
    }
};

struct DriftProbeMsg {                // host -> a joining game, CH_EVENTS (MSG_DESYNC_PROBE)
    u32 epoch = 0, probe = 0;
    std::vector<DriftGroup> groups;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(epoch));
        FL_SER(s.u32_(probe));
        u32 n = (u32)groups.size();
        FL_SER(s.uint(n, 0, 4096));
        if (!S::writing) groups.resize(n);
        for (DriftGroup &g : groups) FL_SER(g.serialize(s));
        return true;
    }
};

struct DriftAskMsg {                  // joining game -> host, CH_EVENTS (MSG_DRIFT_ASK): the groups that differ
    u32 epoch = 0, probe = 0;
    std::vector<u32> groups;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(epoch));
        FL_SER(s.u32_(probe));
        u32 n = (u32)groups.size();
        FL_SER(s.uint(n, 0, 16));
        if (!S::writing) groups.resize(n);
        for (u32 &g : groups) FL_SER(s.varuint(g));
        return true;
    }
};

struct DriftDetailMsg {               // host -> that joining game, CH_EVENTS (MSG_DRIFT_DETAIL): the group's places
    u32 epoch = 0, probe = 0, group = 0, mask = 0;
    std::vector<float> xyz;           // 3 a unit, in mask order
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(epoch));
        FL_SER(s.u32_(probe));
        FL_SER(s.varuint(group));
        FL_SER(s.u32_(mask));
        u32 n = (u32)xyz.size();
        FL_SER(s.uint(n, 0, 96));
        if (!S::writing) xyz.resize(n);
        for (float &f : xyz) FL_SER(s.f32(f));
        return true;
    }
};

struct SyncMsg {                      // joining game -> host, CH_EVENTS (MSG_SYNC): what the last probe found
    u32 checked = 0, off = 0, missing = 0;     // units compared; elsewhere here; not in this game
    bool states = true;                        // false: units' states (damage, crews) wait for the host's numbers
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.varuint(checked));
        FL_SER(s.varuint(off));
        FL_SER(s.varuint(missing));
        FL_SER(s.boolean(states));
        return true;
    }
};

// the hash a group's places go into (both games: the same rounding)
inline u32 drift_mix(u32 h, u32 index, float x, float y, float z)
{
    auto r = [](float v) { return (u32)(i32)(v >= 0 ? v + 0.5f : v - 0.5f); };
    for (u32 v : { index, r(x), r(y), r(z) }) {
        h ^= v;
        h *= 16777619u;
    }
    return h;
}

}  // namespace fl
