// Seats on the real engine (ported from MiusPlayer seats.cpp, 0BSD, VampyrCat).
//   soldier  human.vehicle (null on foot; a second copy at human.vehicle2), human.station (-1 none), human.leaving
//            (2 bytes: a leave is pending / at once - his in-vehicle update carries it out)
//   vehicle  techn.seats: stations of techn.seat_size bytes (count +0xc), their soldier at seat.soldier
//   board    soldier vtable slot human.board_slot (code.seat_board): his fields, then the vehicle's seating
//   unseat   vehicle vtable slot techn.unseat_slot (code.seat_unseat): the station emptied if it holds him
// Each call is made only when the object's vtable slot holds this build's function.
#pragma once
#include "abi.h"
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../sim/seats.h"

namespace fl {

class EngineSeats : public ISeats {
public:
    EngineSeats(const GameDb &db, EngineWorld &world);
    bool ok() const { return ok_; }

    bool read(EntityKey soldier, Seat &out) override;
    SeatResult seat_to(EntityKey soldier, const Seat &want) override;
    bool cancel_leave(EntityKey soldier) override;

private:
    bool unseat(char *soldier, char *vehicle, int station);
    bool board(char *soldier, char *vehicle, int station);
    bool moves(char *soldier, const Seat &now, char *from, char *to, int station);

    const GameDb &db_;
    EngineWorld &world_;
    bool ok_ = false;
    size_t vehicle_ = 0, vehicle2_ = 0, station_ = 0, leaving_ = 0, seats_ = 0, seat_size_ = 0, seat_soldier_ = 0;
    int board_slot_ = 0, unseat_slot_ = 0;
    void *board_fn_ = nullptr, *unseat_fn_ = nullptr;
};

}  // namespace fl
