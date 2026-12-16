// The menu program's side of a joining player's own squads (sim/force.h), on the Skirmish screen's controller (adv_opgame):
//   * host: the routine that draws the other side's squads as the battle starts is followed by the player's picks, put into
//     the same table (hook). Each name is looked up with the game's own search among what that side has at that date;
//   * player: his Skirmish screen is set to the host's battle (sides, date, size) with the screen's own rebuild and redraw,
//     and his picks are read from it when he presses Start.
#pragma once
#include "engine_menu.h"
#include "gamedb.h"
#include "../hook/hooks.h"
#include "../sim/force.h"
#include <functional>

namespace fl {

class EngineForce {
public:
    EngineForce(const GameDb &db, EngineMenu &menu, HookManager &hooks);
    ~EngineForce();
    void update();                                   // the hook goes in once the menu's controller exists
    bool ok() const { return ok_; }                  // everything it needs is known in this build
    // host, as the battle is built: the picks to use (null: the computer's stay), and what became of them
    std::function<const Force *()> chosen;
    std::function<void(int used, int unknown)> used;

    bool on_screen(ForceBattle &b) const;            // the battle the Skirmish screen is set to, seen from the other side
    // host: the lobby's options put on his Skirmish screen while it is up (it reads the profile only the first time)
    bool apply(const SkirmishChoice &c);
    // player: his screen set to the host's battle. changed: it was not (another side: his picks are cleared; another date:
    // the screen's own rebuild takes out those the side does not have then)
    bool set_up(const ForceBattle &b, bool &changed);
    bool capture(const ForceBattle &b, Force &out);  // player: what he picked
    void fill(u8 *controller);                       // (the hook's)

private:
    u8 *controller() const;                          // while the Skirmish screen is up
    u32 side_code(u8 *c, u32 index) const;
    bool known(u8 *c, size_t map, const u8 *name) const;
    const GameDb &db_;
    EngineMenu &menu_;
    HookManager &hooks_;
    bool ok_ = false, tried_ = false;
    size_t setup_ = 0, data_ = 0, sides_ = 0, own_ = 0, other_ = 0, squads_ = 0, gear_ = 0;
    void *rebuild_ = nullptr, *redraw_ = nullptr, *find_ = nullptr, *price_ = nullptr;
};

}  // namespace fl
