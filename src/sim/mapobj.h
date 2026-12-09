// The map's objects - buildings, fences, trees, poles (MiusPlayer mapobj.cpp; 0BSD, VampyrCat).
//
// The game keeps every object of the map (a battle map has some 235,000) in one pool. Each game worked out from its own
// shells what they did to the objects, so a house could stand in one game and lie in ruins in another - and a game
// decides from its own objects what its soldiers can see and where they can take cover. So the host's game holds the
// objects: it sends what changed in each damaged one (a player who joins: every damaged one); a joining game hits no
// object itself and makes each of the host's states: a building the host has in ruins collapses through the game's own
// hit (the game then puts the same ruin in its place), another destroyed object is hidden, a bent or knocked over one
// gets the host's place, and the health the host's.
#pragma once
#include "event_codec.h"
#include <cstring>
#include <vector>

namespace fl {

// An object as a game has it. (cell, id) names it in every game: the id comes from its place on the map.
struct ObjectState {
    enum : u8 { kChanged = 0x08, kGone = 0x0c, kBurning = 0x20 };
    u8 cell = 0, state = 0, level = 0;
    u32 id = 0;
    float health = 0;
    float matrix[12] = {};         // its rows' first three: the axes, then its place (sent only when it has moved)

    bool gone() const { return (state & kGone) == kGone; }
    bool moved() const { return (state & kChanged) && !gone(); }
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.uint(cell, 0, 255));
        FL_SER(s.u32_(id));
        FL_SER(s.uint(state, 0, 255));
        FL_SER(s.uint(level, 0, 255));
        FL_SER(s.f32(health));
        if (moved())
            for (float &x : matrix) FL_SER(s.f32(x));
        return id != 0;
    }
    // what is shown of it (the host's sends: what changes in it)
    u32 signature() const
    {
        u32 h = 2166136261u;
        auto mix = [&](const void *p, size_t n) { for (size_t i = 0; i < n; i++) { h ^= ((const u8 *)p)[i]; h *= 16777619u; } };
        mix(&state, 1);
        mix(&level, 1);
        mix(&health, 4);
        if (moved()) mix(matrix, sizeof matrix);
        return h | 1;
    }
    // this game's object is as far as the host's (a building collapses one damage level at a time)
    bool caught_up(const ObjectState &host) const
    {
        if (host.gone() != gone() || level < host.level || health > host.health + 0.01f) return false;
        if (!host.moved()) return true;
        float d = 0;
        for (int i = 0; i < 12; i++) d += (matrix[i] - host.matrix[i]) * (matrix[i] - host.matrix[i]);
        return d <= 1e-6f;
    }
};

static const u32 kMaxObjectsPerMessage = 128;

struct ObjectsMsg {
    std::vector<ObjectState> list;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)list.size();
        FL_SER(s.uint(n, 1, kMaxObjectsPerMessage));
        if (S::reading) list.resize(n);
        for (ObjectState &o : list) FL_SER(o.serialize(s));
        return true;
    }
};

// What applying the host's state did.
enum ObjectApplied : u32 { kObjCollapsed = 1, kObjHidden = 2, kObjMoved = 4, kObjHealth = 8 };

// A game's map objects: the engine's (EngineMapObjects) or a test's.
class IMapObjects {
public:
    virtual ~IMapObjects() {}
    virtual u32 count() = 0;                                    // objects in the pool (0: none to read)
    // -1: no object there; 0: undamaged; 1: damaged (s filled)
    virtual int read(u32 index, ObjectState &s) = 0;
    virtual void hits(std::vector<u32> &out) = 0;               // the objects hit since the last call
    virtual void follow(bool on) = 0;                           // on: this game's own hits on objects are dropped
    virtual bool find(u8 cell, u32 id, u32 &index) = 0;
    virtual u32 apply(u32 index, const ObjectState &host) = 0;  // ObjectApplied bits
};

}  // namespace fl
