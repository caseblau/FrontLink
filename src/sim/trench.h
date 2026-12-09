// Trenches and craters - what is pressed into the ground (MiusPlayer trench.cpp; 0BSD, VampyrCat).
//
// Digs. A force set to defend starts the battle dug in, and while its player places his squads during deployment each
// one is dug in again where he puts it; after the battle has started nobody digs. All of it goes through the trench
// manager's dig(squad, place or none): a trench is a ready-made piece of ground stamped onto one cell of the map by its
// generator (map tile, cell in the tile, kind, one of eight directions, variant). Which cell and which way is in the
// squad's record - kept up to date by the game of the player who places the squad and by nothing in the others. So each
// game dug for every squad from what it knew itself: trenches in other places, facing other ways, and since a trench
// changes the ground, vehicles crossing one were shown displaced on the other PCs.
//   So a dig is its owner's (the game that places the squad): it runs there and what went into it is sent - the squad's
//   dig-in settings, the kind, the place if one was given, where the squad's leader stands, the manager's random state,
//   and the generator call it made (or that it made none). The others drop their own dig for that squad and carry out
//   the owner's from those values, making exactly that generator call: a dig is a result passed on, not a cause replayed.
//   While a game still builds its battle it digs for every squad itself (the battle is the same everywhere then).
//
// Stamps outside a dig. An operation's battle brings the trenches of units that held their ground, stamped while it is
// built - in the host's game only (only the host's battle belongs to the operation). The host tells every player of
// them; a joining game stamps those it has not got, and leaves out its own later call for one it has made on the host's
// word already.
//
// Craters. The same manager presses a shell's crater into the ground; its shape and turn come from the manager's random
// numbers. The ground is the host's: its craters go out with everything that went into them and are made the same in
// the joining games, which drop their own while connected. A player who joins gets every crater so far (an operation's
// battle brings the craters of earlier battles); a crater he made himself before connecting is not made twice.
#pragma once
#include "authority.h"
#include "event_codec.h"
#include "../net/quant.h"
#include <vector>

namespace fl {

// A call of the trench generator.
struct GenCall {
    u32 tile = 0, cell = 0, type = 0, dir = 0, variant = 0, flags = 0;
    bool with_squad = false, own = false;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.varuint(tile));
        FL_SER(s.varuint(cell));
        FL_SER(s.varuint(type));
        FL_SER(s.varuint(dir));
        FL_SER(s.u32_(variant));
        FL_SER(s.varuint(flags));
        FL_SER(s.boolean(with_squad));
        FL_SER(s.boolean(own));
        return true;
    }
};

struct DigRecord {
    u32 squad = 0;
    bool has_pos = false;
    u32 pos[4] = {};                       // the place given (floats, bit for bit)
    u32 flags = 0, type = 0, seed = 0;     // the squad's dig-in settings, kind of trench; the manager's random state
    u8 switch1 = 0, switch2 = 0, user = 0; // the two switches the dig asks for; "this game's player commands the squad"
    u32 dir = 0, cell = 0, tile = 0, cover = 0;    // where the trench goes, as the squad's record has it
    bool has_leader = false;
    EntityKey leader = 0;                  // the squad's leading unit and where it stands
    Vec3 at;
    Quat turn;
    bool stamped = false;                  // the owner's dig made this generator call (else none)
    GenCall gen;

    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(squad));
        FL_SER(s.boolean(has_pos));
        if (has_pos)
            for (u32 &p : pos) FL_SER(s.u32_(p));
        FL_SER(s.varuint(flags));
        FL_SER(s.varuint(type));
        FL_SER(s.u32_(seed));
        FL_SER(s.uint(switch1, 0, 255));
        FL_SER(s.uint(switch2, 0, 255));
        FL_SER(s.uint(user, 0, 255));
        FL_SER(s.varuint(dir));
        FL_SER(s.varuint(cell));
        FL_SER(s.varuint(tile));
        FL_SER(s.varuint(cover));
        FL_SER(s.boolean(has_leader));
        if (has_leader) {
            FL_SER(ser_key(s, leader));
            FL_SER(s.f32(at.x));
            FL_SER(s.f32(at.y));
            FL_SER(s.f32(at.z));
            FL_SER(serialize_quat(s, turn, 16));
        }
        FL_SER(s.boolean(stamped));
        if (stamped) FL_SER(gen.serialize(s));
        return squad != 0;
    }
};

// A trench stamped outside any dig. (The same cell is stamped more than once with other flags - while the battle is
// built, then when deployment ends - so a stamp is known by all its values.)
struct Stamp {
    u32 tile = 0, cell = 0, type = 0, dir = 0, variant = 0, flags = 0;
    u64 key() const
    {
        u32 v[6] = { tile, cell, type, dir, variant, flags };
        u64 h = 1469598103934665603ull;
        for (int i = 0; i < 24; i++) h = (h ^ ((const u8 *)v)[i]) * 1099511628211ull;
        return h;
    }
    bool operator==(const Stamp &o) const { return key() == o.key(); }
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.varuint(tile));
        FL_SER(s.varuint(cell));
        FL_SER(s.varuint(type));
        FL_SER(s.varuint(dir));
        FL_SER(s.u32_(variant));
        FL_SER(s.varuint(flags));
        return true;
    }
};

// A crater: everything that went into it (floats bit for bit; variant 0xffffffff: shape and turn drawn at random).
struct Crater {
    u32 pos[4] = {}, vec[4] = {};
    u32 kind = 0, flags = 0, size = 0, seed = 0, variant = 0xffffffffu;
    // which crater this is, for one made twice (the place to 5 cm, the kind)
    u64 key() const
    {
        float x, z;
        memcpy(&x, &pos[0], 4);
        memcpy(&z, &pos[2], 4);
        auto q = [](float f) { return (u64)(u32)(int)(f * 20.0f + (f < 0 ? -0.5f : 0.5f)); };
        return q(x) << 40 ^ q(z) << 12 ^ kind;
    }
    bool operator==(const Crater &o) const { return !memcmp(this, &o, sizeof o); }
    template <class S> bool serialize(S &s)
    {
        for (u32 &p : pos) FL_SER(s.u32_(p));
        for (u32 &v : vec) FL_SER(s.u32_(v));
        FL_SER(s.u32_(kind));
        FL_SER(s.varuint(flags));
        FL_SER(s.u32_(size));
        FL_SER(s.u32_(seed));
        FL_SER(s.u32_(variant));
        return true;
    }
};

template <class T, u32 Max> struct ListMsg {
    std::vector<T> list;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)list.size();
        FL_SER(s.uint(n, 1, Max));
        if (S::reading) list.resize(n);
        for (T &x : list) FL_SER(x.serialize(s));
        return true;
    }
};
typedef ListMsg<DigRecord, 64> DigsMsg;
typedef ListMsg<Stamp, 512> StampsMsg;
typedef ListMsg<Crater, 256> CratersMsg;

// Asked by the engine's hooks, on the game's thread: may this game dig for the squad, make a crater?
class ITrenchPolicy {
public:
    virtual ~ITrenchPolicy() {}
    virtual Verdict dig(u32 squad) = 0;
    virtual Verdict crater() = 0;
};

// What carrying out another game's dig, stamp or crater came to.
enum class GroundDone : u8 { Done, Had, Missing, NotReady };

// A game's trench manager: the engine's (EngineTrenches) or a test's.
class ITrenches {
public:
    virtual ~ITrenches() {}
    virtual void set_policy(ITrenchPolicy *p) = 0;
    // what this game made since the last call: digs and craters it is to tell the others of (RunAndReplicate), and every
    // trench stamped outside a dig for the first time
    virtual void made(std::vector<DigRecord> &digs, std::vector<Stamp> &stamps, std::vector<Crater> &craters) = 0;
    virtual GroundDone dig(const DigRecord &d) = 0;
    virtual GroundDone stamp(const Stamp &s) = 0;
    virtual GroundDone crater(const Crater &c) = 0;
};

}  // namespace fl
