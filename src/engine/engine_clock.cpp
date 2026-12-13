#include "engine_clock.h"
#include "abi.h"
#include "../core/clock.h"
#include "../core/log.h"
#include <algorithm>
#include <cmath>
#include <intrin.h>

namespace fl {

namespace {

void (*g_step)(char *, float, u32);
u64 (*g_set_speed)(char *, float);
void (*g_set_pause)(char *, u8);
u8 (*g_paused)(char *);
EngineClock *g_clock;

void step_hook(char *timer, float dt, u32 arg)
{
    if (!g_clock || !g_clock->step(timer, dt, arg)) g_step(timer, dt, arg);
}

u64 set_speed_hook(char *timer, float speed)
{
    return g_set_speed(timer, g_clock && g_clock->takes(timer) ? g_clock->asked_speed(speed) : speed);
}

void set_pause_hook(char *timer, u8 paused)
{
    const void *from = _ReturnAddress();
    if (g_clock && g_clock->takes(timer)) paused = g_clock->asked_pause(paused != 0, from) ? 1 : 0;
    g_set_pause(timer, paused);
}

u8 paused_hook(char *timer)
{
    const void *from = _ReturnAddress();
    u8 paused = g_paused(timer);
    if (g_clock && g_clock->takes(timer)) paused = g_clock->seen_pause(paused != 0, from) ? 1 : 0;
    return paused;
}

float &float_at(char *p, size_t at) { return *(float *)(p + at); }

size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

}  // namespace

EngineClock::EngineClock(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    speed_at_ = opt_field(db_, "ctrltimer.speed");
    now_at_ = opt_field(db_, "ctrltimer.speed_now");
    pause_at_ = opt_field(db_, "ctrltimer.pause");
    auto_at_ = opt_field(db_, "ctrltimer.auto");
    render_at_ = opt_field(db_, "ctrltimer.render");
    quant_at_ = opt_field(db_, "ctrltimer.quant");
    g_clock = this;
}

EngineClock::~EngineClock() { if (g_clock == this) g_clock = nullptr; }

EngineClock::Range EngineClock::range(const char *site) const
{
    Range r;
    r.from = db_.code(site).address;
    r.to = db_.code((std::string(site) + "_end").c_str()).address;
    if (!r.from || !r.to) r = Range();
    return r;
}

void EngineClock::update()
{
    double now = now_seconds();
    if (done_ || now < next_try_) return;
    next_try_ = now + 0.5;
    engine::ObjMan *om = world_.objman();
    engine::Object *timer = om ? engine::find_object(om, "i_ctrltimer", "ctrltimer") : nullptr;
    if (!timer) return;
    done_ = true;
    CodeSite table = db_.code("ctrltimer_vtable"), step_site = db_.code("ctrltimer_step");
    void *set_speed = db_.code("ctrltimer_set_speed").address, *set_pause = db_.code("ctrltimer_set_pause").address;
    void *paused = db_.code("ctrltimer_paused").address;
    esc_ = range("interf_esc_pause");
    box_ = range("interf_box_pause");
    keys_ = range("interf_pause_keys");
    const char *why = !speed_at_ || !now_at_ || !pause_at_ || !auto_at_ ? "its fields are not in the database"
                      : !table.address || !step_site.address || !set_speed || !set_pause || !paused ? "its code is not in the database, or not as expected"
                      : !esc_.from || !box_.from || !keys_.from ? "the interface's pause routines are not in the database"
                      : (u8 *)timer->vtbl != table.address ? "its function table is another one" : nullptr;
    if (!why) {
        void **v = timer->vtbl;
        Feature f("battle clock", hooks_);
        f.detour("ctrltimer_step", step_site, (void *)step_hook, (void **)&g_step)
            .vtable("ctrltimer_set_speed", v, 3, set_speed, (void *)set_speed_hook, (void **)&g_set_speed)
            .vtable("ctrltimer_set_pause", v, 5, set_pause, (void *)set_pause_hook, (void **)&g_set_pause)
            .vtable("ctrltimer_paused", v, 6, paused, (void *)paused_hook, (void **)&g_paused);
        if (!f.commit()) why = "it could not be hooked";
    }
    if (why) {
        FL_WARN("clock: the battle's timer is not known in this build (%s) - each game keeps its own pause, speed and time", why);
        return;
    }
    timer_ = (char *)timer;
    FL_INFO("clock: pause, speed and battle time are shared: the host pauses the battle and sets its speed for everyone");
}

void EngineClock::enter(char *timer)
{
    shared_ = true;
    due_ = 0;
    auto_was_ = timer[auto_at_];
    // the speed this player has set is his word; a pause that stands now is not (the engine's own, from the phase before)
    want_speed_ = clamp(float_at(timer, speed_at_), 0.1f, 8.0f);
    want_pause_ = false;
    if (wish) wish(want_pause_, want_speed_);
    FL_INFO("clock: the battle's clock is the host's now, for every player (speed x%.2f here, automatic speed control %s)", want_speed_, auto_was_ ? "on" : "off");
}

void EngineClock::leave(char *timer)
{
    shared_ = false;
    timer[auto_at_] = auto_was_;
    // as the player has it set - unless the engine has changed it meanwhile (the end of the battle)
    if ((timer[pause_at_] != 0) == paused_) timer[pause_at_] = want_pause_ ? 1 : 0;
    float_at(timer, speed_at_) = float_at(timer, now_at_) = want_speed_;
    FL_INFO("clock: the battle's clock is this game's own again (speed x%.2f, %s)", want_speed_, timer[pause_at_] ? "paused" : "running");
}

bool EngineClock::step(char *timer, float dt, u32 arg)
{
    if (timer != timer_) return false;
    ClockDrive d;
    bool shared = drive && drive(d);
    if (shared != shared_) {
        if (shared) enter(timer);
        else leave(timer);
    }
    if (!shared) return false;
    // the battle goes on after a pause: what this player asked for before or during it is answered (the host's own pause
    // cannot stand here - it would still be one)
    if (paused_ && !d.paused && want_pause_) {
        want_pause_ = false;
        if (wish) wish(want_pause_, want_speed_);
    }
    paused_ = d.paused;
    speed_ = d.speed;
    timer[pause_at_] = d.paused ? 1 : 0;
    timer[auto_at_] = 0;
    float_at(timer, speed_at_) = float_at(timer, now_at_) = d.speed;         // (what the interface shows)
    if (d.paused) {
        due_ = 0;
        g_step(timer, dt, arg);
        return true;
    }
    // The timer gives a running battle whole steps of 5 ms, at least one however short the frame: a call a frame made it
    // run the faster the faster the PC draws (5% at 60 frames a second, half as fast again at 144) and unevenly. It also
    // takes no more real time per call than its max_quant (70 ms). So what is due is kept here and given in whole 5 ms,
    // under that (MiusPlayer). A hair over: 20 ms as a float is just under 20; the 2024 timer drops the rest, the 2026 one
    // keeps it for the next call.
    const double hair = render_at_ ? 1e-6 : 1e-4, tick = 0.005, speed = d.speed;
    due_ += dt * d.scale * speed;
    due_ = (std::min)(due_, (double)d.most * (std::max)(speed, 1.0));
    double take = std::floor(due_ / tick + 1e-6) * tick;
    if (take >= tick) {
        const float quant = quant_at_ ? float_at(timer, quant_at_) : 0.07f;
        const double real = quant > 0.01f && quant < 1 ? quant : 0.07;
        const double most = (std::max)(std::floor((real - 2 * hair) * speed / tick) * tick, tick);
        const int calls = (int)clamp(std::ceil(take / most - 1e-6), 1.0, 8.0);
        for (int i = 0; i < calls && take > tick / 2; i++) {
            double part = std::floor(take / (calls - i) / tick + 0.5) * tick;           // (even parts)
            part = clamp(part, tick, most);
            take -= part;
            due_ -= part;
            g_step(timer, (float)(part / speed + hair), arg);
        }
        if (due_ < 0) due_ = 0;
        return true;
    }
    // No step due in this frame: the call is made all the same, at no speed (without it vehicles' tracks and wheels
    // flicker). On 2026 that tells the renderer that the game is paused, which puts its frame limiter on the paused rate:
    // the link is taken away meanwhile.
    void **link = render_at_ ? (void **)(timer + render_at_) : nullptr;
    void *render = link ? *link : nullptr;
    if (link) *link = nullptr;
    float_at(timer, speed_at_) = float_at(timer, now_at_) = 0;
    g_step(timer, 0.0f, arg);
    float_at(timer, speed_at_) = float_at(timer, now_at_) = d.speed;
    if (link) *link = render;
    return true;
}

float EngineClock::asked_speed(float speed)
{
    speed = clamp(speed, 0.1f, 8.0f);
    if (speed != want_speed_) {
        want_speed_ = speed;
        FL_INFO("clock: this player asks for speed x%.2f", speed);
        if (wish) wish(want_pause_, want_speed_);
    }
    return speed_;
}

bool EngineClock::asked_pause(bool paused, const void *from)
{
    if (paused != want_pause_ && !esc_.has(from) && !box_.has(from)) {
        want_pause_ = paused;
        FL_INFO("clock: this player %s", paused ? "asks for a pause" : "no longer asks for a pause");
        if (wish) wish(want_pause_, want_speed_);
    }
    return paused_;
}

bool EngineClock::seen_pause(bool paused, const void *from) const { return keys_.has(from) ? want_pause_ : paused; }

}  // namespace fl
