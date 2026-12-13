// The battle's timer (i_ctrltimer, base_main): pause, speed and battle time shared between the games.
//
// The game calls the timer once a frame, paused or not; it turns the frame's time and the speed into simulation steps
// (ctrl_tick). While other players are in the battle that call is given what ClockSystem decides (drive): the agreed pause
// and speed, and how much faster or slower this game runs to stay with the others. The interface's pause and speed keys do
// not act on the timer then; they are this player's word (wish), and the battle pauses when every player has asked.
//   * The game also pauses by itself, when the ESC menu or an event's box opens: nobody's word, it does nothing here.
//   * The pause key asks "is it paused?" and sets the opposite: its routines are told this player's own word.
//   * The engine's automatic speed control is off meanwhile (it creeps to a new speed, and slows for a low frame rate).
// All of it is MiusPlayer's (session.cpp), for any number of players. All hooks or none.
#pragma once
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/systems/clock_system.h"
#include <functional>

namespace fl {

class EngineClock {
public:
    EngineClock(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineClock();
    void update();                                       // each frame: looks for the timer until it is there
    bool ok() const { return timer_ != nullptr; }

    std::function<bool(ClockDrive &)> drive;             // each frame: true while the battle's clock is everyone's
    std::function<void(bool pause, float speed)> wish;   // this player's word, when it changes

    // ---- for the hooks
    bool step(char *timer, float dt, u32 arg);           // false: not shared, the game's own step
    bool takes(const char *timer) const { return shared_ && timer == timer_; }
    float asked_speed(float speed);                      // the interface sets a speed: the speed to set instead
    bool asked_pause(bool paused, const void *from);     // ...or pauses / goes on
    bool seen_pause(bool paused, const void *from) const;

private:
    void enter(char *timer);
    void leave(char *timer);
    struct Range { const u8 *from = nullptr, *to = nullptr; bool has(const void *p) const { return p >= from && p < to; } };
    Range range(const char *site) const;

    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    size_t speed_at_ = 0, now_at_ = 0, pause_at_ = 0, auto_at_ = 0, render_at_ = 0, quant_at_ = 0;
    double due_ = 0;                                     // battle seconds the timer has not been given yet
    char *timer_ = nullptr;
    bool done_ = false, shared_ = false;
    double next_try_ = 0;
    Range esc_, box_, keys_;
    char auto_was_ = 0;
    bool paused_ = false, want_pause_ = false;
    float speed_ = 1, want_speed_ = 1;
};

}  // namespace fl
