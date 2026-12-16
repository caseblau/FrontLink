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

inline const char *commander_text(CommanderMode m)
{
    return m == CommanderMode::Engine ? "leads as the game has it" : m == CommanderMode::OwnSide ? "leads only this side's own allies" : "is off";
}

}  // namespace fl
