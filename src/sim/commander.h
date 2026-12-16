// Who leads the units no player leads: the game's AI commander (i_aicolonel) in a game with several players.
//
// The commander gives orders to the "enemy" side of its own game. In versus that side is another player's: the host's
// commander ordered the joining player's guns about (crews left their guns, advanced a little and stopped), and each
// joining game's ordered the host's. So (MiusPlayer session.cpp, update_ai_commander):
//   - versus: off in every game, from deployment on (or the other player would find a computer's plan under way);
//   - versus, the host's side has computer-led formations too (allies in an operation): they are the host's game's to
//     lead - the commander goes on there, for them only;
//   - versus, the host has gone into the battle alone (or everybody left for good): the game's own, as without FrontLink;
//   - co-op: the game's own.
//
// And whether a gun's crew may run from it. The game has a soldier who serves a gun on foot run away from it ("runs from
// the enemy", the mode "panic") once fire has suppressed him past 1.4 of 1.5, and come back below 0.7 - whatever his
// player ordered. In versus every crew has a player who decides that: the men lie down at the gun, as the game has them
// do from 1.0 on, and stay. Getting out of vehicles, a broken or burning gun, wounds and orders are as the game has them.
#pragma once
#include "authority.h"
#include <cmath>

namespace fl {

enum class CommanderMode : u8 { Engine, OwnSide, Off };

// players: everyone in the battle, a lost player whose place is kept too. own_groups: computer-led formations on this
// game's player's side (0 also when not known yet).
inline CommanderMode commander_mode(const Authority &a, size_t players, u32 own_groups)
{
    if (a.role == Role::Offline || !a.versus) return CommanderMode::Engine;
    if (a.role == Role::Client) return CommanderMode::Off;
    if (players < 2 && (a.phase == Phase::Battle || a.phase == Phase::Over)) return CommanderMode::Engine;
    return own_groups ? CommanderMode::OwnSide : CommanderMode::Off;
}

// May the commander act on something of this side? (0: nobody knows whose)
inline bool commander_leads(CommanderMode m, u32 side, u32 own_side)
{
    return m == CommanderMode::Engine || (m == CommanderMode::OwnSide && side && side == own_side);
}

static const float kCrewRunsAbove = 1.4f, kCrewHeldAt = 1.39f;

// on: [session] crews_hold
inline bool crews_hold(const Authority &a, CommanderMode m, bool on)
{
    return on && a.role != Role::Offline && a.versus && m != CommanderMode::Engine;
}

// A gun's crew member just before the game decides what he does: true when he would have run (or was running) and stays.
inline bool keep_at_gun(float &suppression, u8 &running)
{
    if (!running && !(suppression > kCrewRunsAbove)) return false;
    if (suppression > kCrewHeldAt) suppression = kCrewHeldAt;
    running = 0;
    return true;
}

// And whatever else the game's mind for him says (two players, several battles: the men ran off, the gun stayed and still
// counted as crewed; which of the game's rules does it is not known): a man who was at his gun and keeps his seat does not
// get further than this from it while it stands: looked at after each of the game's own steps of him, like a lead he cannot stretch.
// Free again: his player's order that takes the crew elsewhere, a lost seat, a gun that moves or is put somewhere else.
static const float kCrewReach = 7.0f;             // metres from the gun's middle; for one whose place is further out, 2 m past it
static const float kCrewReachMost = 12.0f;
static const float kCrewStep = 3.0f;              // further than that beyond it in one step: somebody placed him or the gun
static const float kGunMoves = 0.5f;              // m/s
static const float kOrderFree = 300.0f;           // seconds at the gun after such an order until he is held again
static const float kOrderHere = 15.0f;            // an order to a place this near the gun does not take him from it

struct CrewLead {
    bool held = false;                            // he has been at the gun, and no order is out
    float order_left = 0;
    float reach = kCrewReach;
};

inline void crew_ordered(CrewLead &l) { l.held = false; l.order_left = kOrderFree; }

// x, z: where the game's step left him; place: how far that is from his own place at the gun. True when he is put back to
// the end of the lead (x, z changed).
inline bool keep_near_gun(CrewLead &l, float gun_x, float gun_z, float gun_speed, float place, float dt, float &x, float &z)
{
    const float dx = x - gun_x, dz = z - gun_z, d = std::sqrt(dx * dx + dz * dz);
    if (!(d < 1e6f)) return false;                // (not a number, or off the map)
    if (place >= 0 && place < 1 && d + 2 > l.reach && d + 2 <= kCrewReachMost) l.reach = d + 2;
    if (d <= l.reach) {
        if (l.order_left > 0) l.order_left -= dt;
        l.held = !(l.order_left > 0);
        return false;
    }
    if (!l.held) return false;
    if (gun_speed > kGunMoves || d > l.reach + kCrewStep) { l.held = false; return false; }
    x = gun_x + dx * (l.reach / d);
    z = gun_z + dz * (l.reach / d);
    return true;
}

// does an order of this kind (issue_kind_name) take a crew from its gun? to the place x, z
inline bool order_takes_crew(u32 kind, float x, float z, float gun_x, float gun_z)
{
    if (kind == 8 || kind == 9 || kind == 10 || kind == 28 || kind == 29) return true;        // enter, leave, crew
    if (kind != 0 && kind != 1 && kind != 26 && kind != 32) return false;                      // move, defence, reverse
    const float dx = x - gun_x, dz = z - gun_z;
    return !(dx * dx + dz * dz <= kOrderHere * kOrderHere);
}

inline const char *commander_text(CommanderMode m)
{
    return m == CommanderMode::Engine ? "leads as the game has it" : m == CommanderMode::OwnSide ? "leads only this side's own allies" : "is off";
}

}  // namespace fl
