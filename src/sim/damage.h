// Vehicle damage (MiusPlayer vdamage.cpp, 0BSD, VampyrCat).
//
// A vehicle's damage after a hit depends on where the shell struck and on everything before; even with the host's hits
// carried out, two games drift (MiusPlayer: after a skirmish fight 8 of 14 vehicles had other modules damaged in the
// joining game). So the damage itself travels as state, the host's:
//   modules      every module's damage, 0..1 (broken at 1), in the order of the vehicle's module map - the same model
//                has the same map in both games
//   second list  what is left of each of a second list of parts, and whether it is gone
//   buttoned     the hatches (the "buttoned" order and the crew's own reaction)
//   tracks       per track: the flags of a broken one and how far its repair has got
// A track does not break by its flags: the engine's break routine sets a break point and rebuilds the links, and flags
// written alone made the link code walk into nothing (MiusPlayer: a crash). So a break travels as an event - the track and
// the wheel - and the joining game breaks it through the same routine; it takes the host's repair progress (kept short
// of done: only the host finishes a repair) and repairs a track the host has whole again.
//
// What changes from MiusPlayer: the events channel is reliable and ordered, so after one full state a vehicle's changes
// travel alone (a few modules changed: under 50 bytes; MiusPlayer sent the whole vehicle - a few hundred bytes - at each
// change and every 3 s), and a break arrives before the damage state that shows it, which MiusPlayer had to allow 3 s for.
#pragma once
#include "event_codec.h"
#include <cstring>
#include <vector>

namespace fl {

static const u32 kMaxModules = 512, kMaxSecond = 512, kMaxTracks = 8;

struct TrackState {
    u8 flags[4] = {};                // broken, -, the whole track off the wheels, a bare wheel on the ground
    float repair = 0;                // the work done on its repair (seconds)
    bool broken() const { return flags[0] != 0; }
    bool operator==(const TrackState &o) const { return !memcmp(flags, o.flags, 4) && !memcmp(&repair, &o.repair, 4); }
    bool operator!=(const TrackState &o) const { return !(*this == o); }
};

struct VehicleDamage {
    std::vector<float> modules;
    std::vector<float> left;         // second list: what is left
    std::vector<u8> gone;            // second list: gone
    std::vector<TrackState> tracks;
    u8 buttoned = 0;
};

// One vehicle's damage: all of it (full), or what changed since the last one sent to everybody.
struct DamageUpdate {
    EntityKey key = 0;
    bool full = false;
    u32 n_modules = 0, n_second = 0;                 // the lengths, checked against this game's vehicle
    u8 buttoned = 0;
    std::vector<TrackState> tracks;                  // always all (a few bytes)
    std::vector<std::pair<u32, float>> modules;      // index, damage
    struct Second { u32 index; float left; u8 gone; };
    std::vector<Second> second;

    template <class S> bool serialize(S &s)
    {
        FL_SER(ser_key(s, key));
        FL_SER(s.boolean(full));
        FL_SER(s.uint(n_modules, 0, kMaxModules));
        FL_SER(s.uint(n_second, 0, kMaxSecond));
        FL_SER(s.uint(buttoned, 0, 255));
        u32 nt = (u32)tracks.size();
        FL_SER(s.uint(nt, 0, kMaxTracks));
        if (S::reading) tracks.resize(nt);
        for (auto &t : tracks) {
            FL_SER(s.bytes(t.flags, 4));
            FL_SER(s.f32(t.repair));
        }
        // full: every value in order; else (gap from the previous index, value)
        u32 nm = (u32)modules.size();
        FL_SER(s.uint(nm, 0, n_modules));
        if (S::reading) modules.resize(nm);
        u32 prev = 0;
        for (u32 i = 0; i < nm; i++) {
            auto &m = modules[i];
            if (full) m.first = i;
            else {
                u32 gap = S::writing ? m.first - prev : 0;
                FL_SER(s.varuint(gap));
                if (S::reading) m.first = prev + gap;
                if (m.first >= n_modules || (i && gap == 0)) return false;
                prev = m.first;
            }
            FL_SER(s.f32(m.second));
        }
        u32 ns = (u32)second.size();
        FL_SER(s.uint(ns, 0, n_second));
        if (S::reading) second.resize(ns);
        prev = 0;
        for (u32 i = 0; i < ns; i++) {
            auto &e = second[i];
            if (full) e.index = i;
            else {
                u32 gap = S::writing ? e.index - prev : 0;
                FL_SER(s.varuint(gap));
                if (S::reading) e.index = prev + gap;
                if (e.index >= n_second || (i && gap == 0)) return false;
                prev = e.index;
            }
            FL_SER(s.f32(e.left));
            FL_SER(s.uint(e.gone, 0, 255));
        }
        if (full && (nm != n_modules || ns != n_second)) return false;
        return true;
    }
};

struct DamageMsg {
    std::vector<DamageUpdate> vehicles;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)vehicles.size();
        FL_SER(s.uint(n, 1, 256));
        if (S::reading) vehicles.resize(n);
        for (auto &v : vehicles) FL_SER(v.serialize(s));
        return true;
    }
};

struct TrackBreak {
    EntityKey vehicle = 0;
    u32 track = 0, wheel = 0;        // the wheel: its place in the track's wheel list (the break point is the link most tied to it)
};

struct TrackBreaksMsg {
    std::vector<TrackBreak> breaks;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)breaks.size();
        FL_SER(s.uint(n, 1, 256));
        if (S::reading) breaks.resize(n);
        for (auto &b : breaks) {
            FL_SER(ser_key(s, b.vehicle));
            FL_SER(s.uint(b.track, 0, kMaxTracks - 1));
            FL_SER(s.uint(b.wheel, 0, 63));
        }
        return true;
    }
};

// The diff from `was` to `now` (full when there is no `was`, or the lengths changed).
DamageUpdate damage_diff(EntityKey key, const VehicleDamage *was, const VehicleDamage &now);
// `u` put into `d` (the joining game's copy of the host's state). False: a change for a state this game does not have.
bool damage_apply(VehicleDamage &d, const DamageUpdate &u);

// A game's vehicles, as the engine has them (EngineDamage) or as a test does.
class IVehicleDamage {
public:
    virtual ~IVehicleDamage() {}
    virtual bool read(EntityKey vehicle, VehicleDamage &out) = 0;
    virtual bool read_tracks(EntityKey vehicle, std::vector<TrackState> &out) = 0;
    // modules, second list, buttoned; false: this game's vehicle has other lengths (another model)
    virtual bool write(EntityKey vehicle, const VehicleDamage &want) = 0;
    // the hatches alone: the crew's own reaction here moves them at any step
    virtual void set_buttoned(EntityKey, u8) {}
    virtual float repair_time(EntityKey vehicle) = 0;
    virtual bool set_repair(EntityKey vehicle, u32 track, float progress) = 0;
    // through the engine's own break routine, past the hook
    virtual bool make_break(EntityKey vehicle, u32 track, u32 wheel) = 0;
    // the writes of the vehicle step's own repair
    virtual bool finish_repair(EntityKey vehicle, u32 track) = 0;
};

}  // namespace fl
