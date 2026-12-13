// Who rides which vehicle (MiusPlayer seats.cpp, 0BSD, VampyrCat).
//
// A soldier's seat is his vehicle (or none: on foot) and his crew station in it; the vehicle's stations hold their
// soldier. The game changes them through two calls - "board" (a soldier's vtable slot: his fields, then the vehicle's
// seating, which evicts whoever held the station) and "unseat" (a vehicle's slot: the station emptied if it holds him).
// The game that decides a soldier sends his seat whenever it changes; the others put him there with the same two calls,
// and again whenever their own simulation or a loaded state has put him elsewhere.
//
// What changes from MiusPlayer: seats travel on the reliable events channel as their own message (MiusPlayer packed
// seven into a shot record), each player is sent what he has not got yet - a player who joins gets every seat, without
// the others getting them all again - and a seat from a game that does not decide that soldier is refused.
#pragma once
#include "event_codec.h"
#include <vector>

namespace fl {

static const int kNoStation = -1;
static const u32 kMaxStations = 63;        // (on the wire 63 stands for "in the vehicle, at no station")

struct Seat {
    EntityKey vehicle = 0;           // 0: on foot
    int station = kNoStation;
    bool operator==(const Seat &o) const { return vehicle == o.vehicle && station == o.station; }
    bool operator!=(const Seat &o) const { return !(*this == o); }
};

struct SeatsMsg {
    struct Entry { EntityKey soldier; Seat seat; };
    std::vector<Entry> entries;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)entries.size();
        FL_SER(s.uint(n, 1, 4096));
        if (S::reading) entries.resize(n);
        for (auto &e : entries) {
            FL_SER(ser_key(s, e.soldier));
            bool riding = e.seat.vehicle != 0;
            FL_SER(s.boolean(riding));
            if (!riding) {
                if (S::reading) e.seat = Seat();
                continue;
            }
            FL_SER(ser_key(s, e.seat.vehicle));
            u32 st = S::writing ? (e.seat.station == kNoStation ? kMaxStations : (u32)e.seat.station) : 0;
            FL_SER(s.uint(st, 0, kMaxStations));
            e.seat.station = st == kMaxStations ? kNoStation : (int)st;
            if (key_kind(e.soldier) != ENTITY_SOLDIER || key_kind(e.seat.vehicle) != ENTITY_VEHICLE) return false;
        }
        return true;
    }
};

enum class SeatResult : u8 { There, Moved, Failed };

// A game's soldiers' seats: the engine's (EngineSeats) or a test's.
class ISeats {
public:
    virtual ~ISeats() {}
    virtual bool read(EntityKey soldier, Seat &out) = 0;
    // through the game's own board / unseat calls (whoever holds the station there makes room)
    virtual SeatResult seat_to(EntityKey soldier, const Seat &want) = 0;
    // this game's simulation is about to take him out of his vehicle (its in-vehicle update carries a pending leave out):
    // cancelled - true when there was one
    virtual bool cancel_leave(EntityKey soldier) = 0;
};

}  // namespace fl
