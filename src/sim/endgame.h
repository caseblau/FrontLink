// The end of a battle: a side withdrawing, a ceasefire, and the moment the battle is over (MiusPlayer endgame.cpp; 0BSD,
// VampyrCat).
//
// All of it is the trigger manager's. Every five seconds of battle it looks at the two sides and through its own routines
//     flee(side)          the side leaves the battle: a flag on the side, the warning "the enemy is withdrawing" and the
//                         end-of-battle countdown set to the retreat time (also what the menu's Withdraw button calls)
//     truce(side, want)   the computer's side asks for a ceasefire / fights on
//     truce(want)         this game's player does (the game's own "accept ceasefire" box)
// keeps one bit per side that wants a ceasefire; with both set the countdown runs for 30 s. When the countdown or the
// battle's time runs out it works out the result (0..6: 3 a draw, above it a victory of the player's side) from the two
// forces, ends the battle and brings up the statistics. The forces are four numbers per side, at the start and now
// (force, ground held, ...), added up from the side's squads.
//
// Each game has its own trigger manager and none of this crossed the wire before MiusPlayer: a player who withdrew got
// his end of battle and the others never heard of it; each game ended its battle when its own countdown said so, with its
// own verdict. Here:
//   - A side leaving the battle is decided by the host's game, except that in versus each player's game decides for its
//     own side (and in co-op a player's own press of Withdraw counts too). It is carried out there, sent, and carried out
//     by the same routine in every other game, which shows the engine's own warning and starts the same countdown.
//   - A ceasefire is the players' word. Each player gives or takes back his (the game's own ceasefire box); the host
//     holds every player's, and a side wants a ceasefire once every player who commands it does - in co-op the computer
//     side is then made to accept too. The host sends each side's word to every game, which sets it by the engine's own
//     routines (so the other side gets the game's "the enemy proposes a ceasefire" warning). Once both sides want it the
//     countdown is cut to five seconds.
//   - The battle is over when the HOST's game says so. A joining game whose own countdown runs out waits; when the host's
//     result arrives it ends its battle in that step, from its own point of view, with what the host knew about who left,
//     which trigger ended it and the sides' numbers its result was made from. Its verdict is the host's seen from its
//     side (6 - result on the other side); should its own numbers have given another, the host's stands.
//   - What is left of each side's force is what the HOST's game counts: in versus it sends both sides' numbers a few times
//     a second and every game uses them. All losses are worked out there - shots, hits, wounds, wrecks. (MiusPlayer took
//     each side's count from the game of the player who commands it, and FrontLink did up to 0.5.5: a joining game that could
//     not carry out many of the host's hits counted its side nearly whole, and a ceasefire was the host's total defeat.)
#pragma once
#include "event_codec.h"
#include <cmath>
#include <vector>

namespace fl {

struct SideNumbers {
    u32 side = 0;                  // side code
    float begin[4] = {}, end[4] = {};
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(side));
        for (float &f : begin) FL_SER(s.f32(f));
        for (float &f : end) FL_SER(s.f32(f));
        return side != 0;
    }
};

// The host's last word: the battle is over, with what its result was made from.
struct EndOver {
    u32 result = 3;                // 0..6 from the host's player's side (3 a draw)
    u32 host_side = 0;             // that side
    std::vector<u32> fled;         // sides that had left the battle
    u32 trigger_side = 0;
    bool trigger_flag = false;
    std::vector<SideNumbers> sides;
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.uint(result, 0, 6));
        FL_SER(s.u32_(host_side));
        u32 n = (u32)fled.size();
        FL_SER(s.uint(n, 0, 2));
        if (S::reading) fled.resize(n);
        for (u32 &f : fled) FL_SER(s.u32_(f));
        FL_SER(s.u32_(trigger_side));
        FL_SER(s.boolean(trigger_flag));
        u32 m = (u32)sides.size();
        FL_SER(s.uint(m, 0, 2));
        if (S::reading) sides.resize(m);
        for (auto &x : sides) FL_SER(x.serialize(s));
        return host_side != 0;
    }
};

enum class EndKind : u8 { Flee = 1, Truce = 2, Word = 3, Over = 4 };

// CH_EVENTS. Flee: a side leaves (game that decides it -> host -> every other game). Word: a player's ceasefire word
// (joining game -> host). Truce: a side's word, as the host settled it (host -> all; words: whose word is given, a bit per
// slot). Over: the host's battle is over.
struct EndEventMsg {
    EndKind kind = EndKind::Flee;
    u32 side = 0;
    bool flag = false;             // Flee: Withdraw was pressed; Truce, Word: wants a ceasefire
    float seconds = -1;            // Flee: the countdown it started
    u32 words = 0;
    EndOver over;
    template <class S> bool serialize(S &s)
    {
        u32 k = (u32)kind;
        FL_SER(s.uint(k, 1, 4));
        kind = (EndKind)k;
        switch (kind) {
        case EndKind::Flee:
            FL_SER(s.u32_(side));
            FL_SER(s.boolean(flag));
            FL_SER(s.f32(seconds));
            return side != 0 && seconds < 100000;
        case EndKind::Truce:
            FL_SER(s.u32_(side));
            FL_SER(s.boolean(flag));
            FL_SER(s.u32_(words));
            return side != 0;
        case EndKind::Word:
            FL_SER(s.boolean(flag));
            return true;
        case EndKind::Over:
            return over.serialize(s);
        }
        return false;
    }
};

// CH_LATEST: sides' numbers as the games that command them count them (versus).
struct SideNumbersMsg {
    std::vector<SideNumbers> sides;
    template <class S> bool serialize(S &s)
    {
        u32 n = (u32)sides.size();
        FL_SER(s.uint(n, 1, 2));
        if (S::reading) sides.resize(n);
        for (auto &x : sides) FL_SER(x.serialize(s));
        return true;
    }
};

// A game's trigger manager: the engine's (EngineEndgame) or a test's. The actions call the engine's own routines past
// the hooks.
class IEndgame {
public:
    virtual ~IEndgame() {}
    virtual bool ready() = 0;                       // a trigger manager, in a battle
    virtual u32 side(int which) = 0;                // 0: this game's player's side, 1: the other
    virtual bool fled(u32 side) = 0;
    virtual float countdown() = 0;                  // seconds until the battle ends; below zero: none
    virtual bool truce(u32 side) = 0;               // the side's ceasefire bit
    virtual bool numbers(u32 side, SideNumbers &out) = 0;
    virtual bool over() = 0;

    virtual void flee(u32 side, float countdown) = 0;
    virtual void set_truce(u32 side, bool want) = 0;     // this game's side: the player's routine; the other: the side's
    virtual void shorten(float seconds) = 0;             // the ceasefire's countdown, if it runs and is longer
    virtual void use_numbers(const SideNumbers &n) = 0;  // a side's force as the host counts it, whenever sides are added up
    virtual void forget_numbers() {}                     // no host to say any more: this game's own count
    virtual void end_now(const EndOver &host) = 0;       // joining game: the host's battle is over - end this one
};

}  // namespace fl
