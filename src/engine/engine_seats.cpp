#include "engine_seats.h"
#include "../core/log.h"

namespace fl {

using engine::Object;
using engine::readable;

typedef void (*BoardFn)(Object *soldier, Object *vehicle, u32 station);
typedef void (*UnseatFn)(Object *vehicle, Object *soldier, u32 station);

static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineSeats::EngineSeats(const GameDb &db, EngineWorld &world) : db_(db), world_(world)
{
    vehicle_ = opt_field(db_, "human.vehicle");
    vehicle2_ = opt_field(db_, "human.vehicle2");
    station_ = opt_field(db_, "human.station");
    leaving_ = opt_field(db_, "human.leaving");
    seats_ = opt_field(db_, "techn.seats");
    seat_size_ = opt_field(db_, "techn.seat_size");
    seat_soldier_ = opt_field(db_, "seat.soldier");
    board_slot_ = (int)opt_field(db_, "human.board_slot");
    unseat_slot_ = (int)opt_field(db_, "techn.unseat_slot");
    board_fn_ = db_.code("seat_board").address;
    unseat_fn_ = db_.code("seat_unseat").address;
    ok_ = vehicle_ && vehicle2_ && station_ && leaving_ && seats_ && seat_size_ && seat_soldier_ && board_slot_ && unseat_slot_ &&
          board_fn_ && unseat_fn_;
    if (!ok_) FL_WARN("seats: not known in this build - each game seats its own soldiers");
}

bool EngineSeats::read(EntityKey key, Seat &out)
{
    if (!ok_ || key_kind(key) != ENTITY_SOLDIER) return false;
    char *u = (char *)world_.object_of(key);
    if (!u || !readable(u + station_, 4) || !readable(u + vehicle_, 8)) return false;
    void *v = *(void **)(u + vehicle_);
    out = Seat();
    if (!v) return true;
    EntityKey vk;
    if (!world_.key_of(v, vk) || key_kind(vk) != ENTITY_VEHICLE) return false;
    out.vehicle = vk;
    out.station = *(int *)(u + station_);
    return true;
}

bool EngineSeats::cancel_leave(EntityKey key)
{
    if (!ok_ || key_kind(key) != ENTITY_SOLDIER) return false;
    char *u = (char *)world_.object_of(key);
    if (!u || !readable(u + leaving_, 2) || (!u[leaving_] && !u[leaving_ + 1])) return false;
    u[leaving_] = 0;
    u[leaving_ + 1] = 0;
    return true;
}

// the game's own calls, only when the vtable slot holds this build's function
bool EngineSeats::unseat(char *o, char *v, int station)
{
    void **vt = *(void ***)v;
    if (!readable(vt + unseat_slot_, 8) || vt[unseat_slot_] != unseat_fn_) return false;
    if (station >= 0) ((UnseatFn)unseat_fn_)((Object *)v, (Object *)o, (u32)station);
    if (*(char **)(o + vehicle_) == v) {
        *(char **)(o + vehicle_) = nullptr;
        *(char **)(o + vehicle2_) = nullptr;
        *(int *)(o + station_) = kNoStation;
        o[leaving_] = 0;
        o[leaving_ + 1] = 0;
    }
    return true;
}

bool EngineSeats::board(char *o, char *v, int station)
{
    if (station < 0 || !readable(v + seats_, 0x10) || (u32)station >= *(u32 *)(v + seats_ + 0xc)) return false;
    void **vt = *(void ***)o;
    char *stations = *(char **)(v + seats_);
    if (!readable(vt + board_slot_, 8) || vt[board_slot_] != board_fn_ || !readable(stations + (size_t)station * seat_size_, seat_size_))
        return false;
    char *other = *(char **)(stations + (size_t)station * seat_size_ + seat_soldier_);
    if (other && other != o) {                      // whoever holds the station here makes room (his own seat comes in its entry)
        EntityKey ok;
        if (!world_.key_of(other, ok) || key_kind(ok) != ENTITY_SOLDIER || !unseat(other, v, station)) return false;
    }
    ((BoardFn)board_fn_)((Object *)o, (Object *)v, (u32)station);
    return true;
}

// (no C++ objects in here: structured exception handling)
bool EngineSeats::moves(char *o, const Seat &now, char *from, char *to, int station)
{
    __try {
        if (from && !unseat(o, from, now.station)) return false;
        if (to && !board(o, to, station)) return false;
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

SeatResult EngineSeats::seat_to(EntityKey key, const Seat &want)
{
    Seat now;
    if (!read(key, now)) return SeatResult::Failed;
    if (now == want) return SeatResult::There;
    char *o = (char *)world_.object_of(key);
    char *cur = *(char **)(o + vehicle_);
    char *v = want.vehicle ? (char *)world_.object_of(want.vehicle) : nullptr;
    if (want.vehicle && (!v || key_kind(want.vehicle) != ENTITY_VEHICLE)) return SeatResult::Failed;
    return moves(o, now, cur, v, want.station) ? SeatResult::Moved : SeatResult::Failed;
}

}  // namespace fl
