// Full unit state (MiusPlayer statesync.cpp, state.cpp, xlate.cpp; 0BSD, VampyrCat).
//
// Every unit answers the engine's "save" and "load" commands with a byte stream - the code the game saves and restores a
// battle with. Pointers are written as numbers: a description as its object-manager number, another object as its place
// in the object manager's list. So a unit saved in one game can be loaded into the same unit of another game running the
// same battle, once those numbers are made this game's (descriptions: numbers.h; object places: the same matching, by
// a hash of each object's name).
//
// The game that decides a unit (the host; a versus player for his own units while deploying) saves it a few times a
// second; when the bytes differ from what it last sent that player, it sends the difference - XOR against that version,
// run-length coded. The receiver rebuilds the blob and loads it into its unit before the next step, keeping what is its
// own (the motion, which the transform stream carries; render handles; what its player sees).
//
// What changes from MiusPlayer: the bulk channel is reliable and ordered, so a difference is taken against the version
// last *sent* - no acknowledgement per version, no resend timers, no keeping six versions for whichever is acknowledged
// next. A version number per unit still travels: a receiver that does not hold the base a difference was built on (a
// player who came back) asks for the whole state once. The rate is the connection's own controller (one for all
// traffic); states are taken only while the bulk channel's queue is short, so they never queue up behind themselves.
#pragma once
#include "event_codec.h"
#include <vector>

namespace fl {

typedef std::vector<u8> Blob;

static const u32 kMaxStateBytes = 1u << 20;

// (unchanged run, changed run, changed bytes)* - bytes are cur XOR base, the base padded with zeros
void encode_delta(const Blob &base, const Blob &cur, Blob &out);
bool decode_delta(const Blob &base, const u8 *p, size_t len, u32 raw_size, Blob &out);

struct UnitStateMsg {
    EntityKey key = 0;
    u32 version = 0;                 // this unit's versions to this player, from 1
    u32 base = 0;                    // the version the difference is against; 0: against nothing (the whole state)
    u32 raw_size = 0;
    Blob delta;
    template <class S> bool serialize(S &s)
    {
        FL_SER(ser_key(s, key));
        FL_SER(s.varuint(version));
        FL_SER(s.varuint(base));
        FL_SER(s.varuint(raw_size));
        if (version == 0 || base >= version || raw_size > kMaxStateBytes) return false;
        u32 n = (u32)delta.size();
        FL_SER(s.varuint(n));
        if (n > kMaxStateBytes + kMaxStateBytes / 4) return false;
        if (S::reading) delta.resize(n);
        if (n) FL_SER(s.bytes(delta.data(), n));
        return true;
    }
};

// receiver -> sender: a difference came for a base not held here - the next one whole, please
struct StateResyncMsg {
    EntityKey key = 0;
    u32 have = 0;
    template <class S> bool serialize(S &s)
    {
        FL_SER(ser_key(s, key));
        FL_SER(s.varuint(have));
        return true;
    }
};

// Units whose state the deciding game checked and found as the version it last sent: a game holding that version
// whose own simulation has changed the unit since it loaded it puts it back.
struct StateSameMsg {
    std::vector<std::pair<EntityKey, u32>> units;
    static const u32 kMax = 96;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)units.size();
        FL_SER(s.uint(n, 0, kMax));
        if (S::reading) units.resize(n);
        for (auto &u : units) {
            FL_SER(ser_key(s, u.first));
            FL_SER(s.varuint(u.second));
        }
        return true;
    }
};

// What a load is to keep of this game's own, and how to read the sender's numbers.
class INumberTranslator {
public:
    virtual ~INumberTranslator() {}
    virtual u32 description(u32 theirs) const = 0;
    virtual u32 object_place(u32 theirs) const = 0;
};

struct LoadOptions {
    const INumberTranslator *numbers = nullptr;     // null: the numbers are this game's already
    bool keep_view = false;                         // versus: what this game's player sees of the unit stays his
    bool keep_wheels = false;                       // in the battle: wheels and track runs stay where this game has them
};

enum class LoadResult : u8 { Loaded, NoSuchUnit, HandlesDiffer, Refused, Underrun, Count };
inline const char *load_result_text(LoadResult r)
{
    static const char *t[] = { "loaded", "no such unit here", "render handles differ (followed by position only)",
                               "refused (not safe on this build)", "loaded, but asked for more than was there" };
    return (size_t)r < (size_t)LoadResult::Count ? t[(size_t)r] : "?";
}

// A game's units' saved states: the engine's (EngineState) or a test's.
class IUnitState {
public:
    virtual ~IUnitState() {}
    virtual bool save(EntityKey unit, Blob &out) = 0;
    virtual LoadResult load(EntityKey unit, const Blob &state, const LoadOptions &opt) = 0;
    // the first bytes of a unit's state that are its motion (blanked when sent: the transform stream has it)
    virtual size_t motion_bytes() const = 0;
};

}  // namespace fl
