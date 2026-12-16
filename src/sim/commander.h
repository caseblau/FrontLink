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
// The commander also deploys. When deployment ends it places each formation of its side, orders some squads to conceal,
// and switches two settings on for the units of many squads: "AI control" and "AI maneuver" (a player has both for his
// own units; they are off unless he turns them on). That is not part of its step, so it went on in versus: the host's
// game did it to the joining player's units (its log: "the game itself gave another player's units 2 orders", from that
// routine). With AI maneuver on a squad goes back to its commander by itself, its soldiers move as they see fit, and a
// gun's crew walks off for far ammunition crates whatever happens around it (the trips "by the AI maneuver") - the gun
// stays behind and still counts as crewed. So the deployment follows commander_leads as well.
//
// And whether a gun's crew may run from it. The game has a soldier who serves a gun on foot run away from it ("runs from
// the enemy", the mode "panic") once fire has suppressed him past 1.4 of 1.5, and come back below 0.7 - whatever his
// player ordered. In versus every crew has a player who decides that: the men lie down at the gun, as the game has them
// do from 1.0 on, and stay. Getting out of vehicles, a broken or burning gun, wounds and orders are as the game has them.
#pragma once
#include "authority.h"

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

inline const char *commander_text(CommanderMode m)
{
    return m == CommanderMode::Engine ? "leads as the game has it" : m == CommanderMode::OwnSide ? "leads only this side's own allies" : "is off";
}

}  // namespace fl
