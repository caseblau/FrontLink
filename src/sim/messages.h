// Every message type, with its own compact encoding. MiusPlayer sent all 22 kinds of event as one 220-byte ShotRec
// (a chat line, a crater and a hit all cost the same); here each message is as big as its content.
//
// Adding a message: a number in MsgType (never reuse one), a struct with serialize(), a system that handles it.
// Ranges: 1-31 session, 32-63 clock/players, 64-127 units, 128-191 world events, 192-255 transfers, 256+ reserved.
#pragma once
#include "../net/quant.h"
#include "../game/world.h"
#include <string>
#include <vector>

namespace fl {

enum MsgType : u16 {
    MSG_ROSTER = 1,             // host -> all, CH_LATEST: who plays
    MSG_CHAT = 2,               // CH_EVENTS; a client's goes to the host, the host relays it
    MSG_SESSION_INFO = 3,       // host -> client, CH_EVENTS: mode, versus, the battle's identity
    MSG_DESC_TABLE = 4,         // host -> client, CH_BULK: the host's description numbers (numbers.h)
    MSG_OBJECT_TABLE = 5,       // host -> client, CH_BULK: the host's object places, the same way (state.h)
    MSG_UNIT_STATE = 6,         // owner -> others, CH_BULK: a unit's saved state, as a difference (state.h)
    MSG_STATE_RESYNC = 7,       // CH_BULK: a difference came for a base not held - the next one whole
    MSG_LOBBY = 8,              // host -> all, CH_EVENTS: mode, versus, who is ready, a battle running (lobby.h)
    MSG_LOBBY_WISH = 9,         // client -> host, CH_EVENTS: ready, and whether its game is a battle program
    MSG_LAUNCH = 10,            // host -> a client in the menu, CH_EVENTS: start the battle whose files come on CH_BULK
    MSG_LAUNCH_ACK = 11,        // client -> host, CH_EVENTS: the files are here, it starts the battle
    MSG_OP_OFFER = 12,          // host -> the other player, CH_EVENTS: a copy of the operation, its file on CH_BULK (operation_system.h)
    MSG_OP_STATUS = 13,         // both ways, CH_EVENTS: the copy this game is on, and whether its player is done
    MSG_OP_COLLECT = 14,        // host -> the other player, CH_EVENTS: both are done - send your moves
    MSG_OP_MOVES = 15,          // the other player -> host, CH_EVENTS: his save follows on CH_BULK
    MSG_STATE_SAME = 16,        // owner -> others, CH_STATE: these units still read as the version sent (state.h)
    MSG_HELLO = 17,             // client -> host, CH_EVENTS: its FrontLink version (lobby.h); older hosts ignore it
    MSG_VERSIONS = 18,          // host -> all, CH_EVENTS: every player's FrontLink version, for the lobby
    MSG_REPORT_REQUEST = 19,    // client -> host, CH_EVENTS: a player reports a problem (report.h)
    MSG_REPORT_ASK = 20,        // host -> all, CH_EVENTS: send your recording for report N
    MSG_LOBBY_SIDE = 22,        // client -> host, CH_EVENTS: the side the player asks for in a skirmish (lobby.h); older hosts ignore it
    MSG_REPORT_ANSWER = 21,     // client -> host, CH_EVENTS: sent (the file follows on CH_BULK) or declined

    MSG_CLOCK = 32,             // host -> all, CH_LATEST: the battle clock
    MSG_PLAYER_WISH = 33,       // client -> host, CH_LATEST: the pause / speed the player asks the host for
    MSG_PHASE_READY = 35,       // client -> host, CH_EVENTS: the phase its game is in, the phases its player is through (ready_system.h); older hosts ignore it
    MSG_PHASE_WAIT = 36,        // host -> all, CH_EVENTS: who deployment / the initial orders wait for
    MSG_PLAYER_TIME = 37,       // client -> host, CH_LATEST: the battle time its game is at (the host waits for a slower PC)
    MSG_CLOCK_WISHES = 38,      // host -> all, CH_EVENTS: who asks for a pause or another speed
    MSG_SIDE_NUMBERS = 34,      // CH_LATEST: versus sides' forces as the games that command them count them (endgame.h)

    MSG_ENTITY_MANIFEST = 64,   // host -> client, CH_BULK: the units, in the order the index numbers below refer to
    MSG_TRANSFORMS = 65,        // CH_STATE: unit transforms, by manifest index
    MSG_POSES = 68,             // deciding game -> others, CH_STATE: soldiers' animation, vehicles' gun angles (pose.h)
    MSG_ORDER = 66,             // client -> host, CH_EVENTS: an order for units the player commands (orders.h)
    MSG_ORDER_RESULT = 67,      // host -> client, CH_EVENTS: carried out or refused

    MSG_WORLD_EVENT = 128,      // host -> all, CH_EVENTS: shots, hits, craters, ... (payload by event kind)
    MSG_DESYNC_PROBE = 129,     // host -> each joining game, CH_EVENTS: hashes of standing units' places (drift.h)
    MSG_DRIFT_ASK = 145,        // joining game -> host, CH_EVENTS: the groups whose hash differed
    MSG_SYNC = 147,             // joining game -> host, CH_EVENTS: how many units are in place there (drift.h); older hosts ignore it
    MSG_DESC_WORDS = 148,       // host -> client, CH_BULK: its descriptions' contents in pieces, after MSG_DESC_TABLE (numbers.h); older games ignore it
    MSG_FORCE = 149,            // joining game -> host, CH_EVENTS: the squads its player picked for a skirmish (force_system.h); older hosts ignore it
    MSG_FORCE_BATTLE = 150,     // host -> client, CH_EVENTS: the skirmish being set up, and whether his squads fit it
    MSG_DRIFT_DETAIL = 146,     // host -> that joining game, CH_EVENTS: those groups' places
    MSG_SHOTS = 130,            // host -> all, CH_EVENTS: a tick's launches, explosions and flares (shots.h)
    MSG_HITS = 131,             // host -> all, CH_EVENTS: a tick's hits on units (hits.h)
    MSG_CONDITIONS = 132,       // host -> all, CH_EVENTS: soldiers' conditions that changed (hits.h)
    MSG_DAMAGE = 133,           // host -> all, CH_EVENTS: vehicles' damage, whole or what changed (damage.h)
    MSG_TRACK_BREAKS = 134,     // host -> all, CH_EVENTS: tracks broken (damage.h)
    MSG_SIGHT = 136,            // host -> each joining game, CH_EVENTS: what changed in his side's spotted enemies (sight.h)
    MSG_END_EVENT = 137,        // CH_EVENTS: a side withdraws, a ceasefire word, the battle is over (endgame.h)
    MSG_STATS = 144,            // host -> every joining game, CH_EVENTS: battle statistics events, numbered (stats.h)
    MSG_DIGS = 141,             // CH_EVENTS: squads dug in by their owner's game (trench.h); host <-> joining games
    MSG_STAMPS = 142,           // host -> every joining game, CH_EVENTS: trenches stamped outside a dig
    MSG_CRATERS = 143,          // host -> every joining game, CH_EVENTS: craters
    MSG_FIRES = 140,            // host -> every joining game, CH_EVENTS: fires on open ground its game started (fires.h)
    MSG_OBJECTS = 139,          // host -> every joining game, CH_EVENTS: the map's damaged objects that changed (mapobj.h)
    MSG_GROUND = 138,           // host -> each joining game, CH_EVENTS: what changed in who holds the map's cells (ground.h)
    MSG_SEATS = 135,         // deciding game -> others, CH_EVENTS: soldiers' seats that changed (seats.h)

    MSG_FILE_BEGIN = 192,       // CH_BULK: a file transfer starts
    MSG_FILE_CHUNK = 193,       // CH_BULK
    MSG_FILE_TAKES = 194,       // both ways, CH_EVENTS, on joining: this game takes packed files; older games ignore it
    MSG_FILE_STOP = 196,        // CH_BULK: the rest of a file does not come (a newer one replaces it); older games ignore it
    MSG_FILE_BEGIN_PACKED = 195,   // CH_BULK: as MSG_FILE_BEGIN, the chunks are the packed file (core/pack.h)
};

// ---------------------------------------------------------------- session
struct RosterEntry {
    u8 slot = 0;
    std::string name;
    u32 side = 0;
    u8 flags = 0;               // bit 0 connected, bit 1 ready
    u16 ping_ms = 0;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.uint(slot, 0, 63));
        FL_SER(s.string(name, 31));
        FL_SER(s.u32_(side));
        FL_SER(s.uint(flags, 0, 255));
        FL_SER(s.uint(ping_ms, 0, 9999));
        return true;
    }
};

struct RosterMsg {
    std::vector<RosterEntry> players;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)players.size();
        FL_SER(s.uint(n, 0, 64));
        if (S::reading) players.resize(n);
        for (auto &p : players) FL_SER(p.serialize(s));
        return true;
    }
};

struct ChatMsg {
    u8 from = 0;                // set by the host when it relays; ignored from clients
    std::string text;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.uint(from, 0, 63));
        FL_SER(s.string(text, 200));
        return true;
    }
};

// ---------------------------------------------------------------- clock
struct ClockMsg {
    double host_time = 0;       // battle seconds on the host when sent
    float speed = 1;            // the rate battle time runs at
    bool paused = false;
    Phase phase = Phase::Menu;
    u32 waiting = 0;            // players lost from the battle whom the host waits for (paused for them)
    u32 wait_left = 0;          // seconds it still waits at most
    template <class S> bool serialize(S &s)
    {
        u32 ms = (u32)(host_time * 1000.0 + 0.5);
        FL_SER(s.u32_(ms));
        if (S::reading) host_time = ms / 1000.0;
        FL_SER(s.qfloat(speed, 0, 8, 0.01f));
        FL_SER(s.boolean(paused));
        u32 ph = (u32)phase;
        FL_SER(s.bits(ph, 8));
        if (S::reading) phase = (Phase)ph;
        FL_SER(s.uint(waiting, 0, 64));
        FL_SER(s.uint(wait_left, 0, 3600));
        return true;
    }
};

struct PlayerWishMsg {
    u8 ready_phase = 0;         // not used: MSG_PHASE_READY says it (kept for the message's layout)
    bool want_pause = false;
    float want_speed = 1;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.uint(ready_phase, 0, 3));
        FL_SER(s.boolean(want_pause));
        FL_SER(s.qfloat(want_speed, 0, 8, 0.01f));
        return true;
    }
};

struct PlayerTimeMsg {
    u32 ms = 0;
    u32 fps = 0;                // frames a second his game draws (0: not counted yet)
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(ms));
        FL_SER(s.uint(fps, 0, 255));
        return true;
    }
};

// bit per slot (slot 0: the host)
struct ClockWishesMsg {
    u64 players = 0, pausing = 0, speeding = 0;     // in the battle; asking for a pause; asking for another speed
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u64_(players));
        FL_SER(s.u64_(pausing));
        FL_SER(s.u64_(speeding));
        return true;
    }
    bool operator==(const ClockWishesMsg &o) const { return players == o.players && pausing == o.pausing && speeding == o.speeding; }
};

// ---------------------------------------------------------------- units
struct EntityManifestMsg {
    u32 epoch = 0;              // changes when the unit list is rebuilt: transforms of an older epoch are ignored
    std::vector<EntityKey> keys;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(epoch));
        u32 n = (u32)keys.size();
        FL_SER(s.uint(n, 0, 65535));
        if (S::reading) keys.resize(n);
        for (auto &k : keys) {
            u32 kind = key_kind(k), id = key_id(k);
            FL_SER(s.uint(kind, 0, 3));
            FL_SER(s.u32_(id));
            if (S::reading) k = make_key(kind, id);
        }
        return true;
    }
};

struct TransformEntry {
    u32 index = 0;
    Transform t;
};

// Entries sorted by index; each index is coded as the gap from the previous one (1 bit for "next one", else 4 or 16 bits).
struct TransformsMsg {
    u32 epoch = 0;
    double host_time = 0;       // battle time these transforms are of
    std::vector<TransformEntry> entries;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(epoch));
        u32 ms = (u32)(host_time * 1000.0 + 0.5);
        FL_SER(s.u32_(ms));
        if (S::reading) host_time = ms / 1000.0;
        u32 n = (u32)entries.size();
        FL_SER(s.uint(n, 0, 1024));
        if (S::reading) entries.resize(n);
        u32 prev = 0;
        for (u32 i = 0; i < n; i++) {
            TransformEntry &e = entries[i];
            u32 gap = i == 0 ? e.index : e.index - prev;
            bool one = i > 0 && gap == 1;
            FL_SER(s.boolean(one));
            if (!one) {
                bool small = S::writing && gap < 16;
                FL_SER(s.boolean(small));
                FL_SER(s.bits(gap, small ? 4 : 16));
            } else gap = 1;
            if (S::reading) e.index = i == 0 ? gap : prev + gap;
            prev = e.index;
            FL_SER(serialize_transform(s, e.t));
        }
        return true;
    }
};

}  // namespace fl
