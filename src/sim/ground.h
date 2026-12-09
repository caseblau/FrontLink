// Who holds the ground (MiusPlayer cells.cpp; 0BSD, VampyrCat).
//
// The trigger manager divides the map into cells, each with the side that holds it (a four-letter side code). Every
// 5.31 s the game adds the cells up into zones and into each side's ground - what the end of the battle scores as
// "control" and, in an operation, who holds the battlefield. A cell changes hands only through one routine, the capture
// (the change counter goes up, "key point taken" for this player's side, a reward to the capturing unit, the owner set,
// what this player is shown set when he can see it). Each game called it from its own scan of the platoons in every
// cell, on its own timing, so the games' ground drifted apart and so did the end screens' control.
//
// So the host's game holds the ground: it sends each player what changed (a player who joins: every cell); a joining
// game makes no capture of its own and makes each of the host's through the same routine - with its warnings and its fog
// of war - without the reward (that unit is the host's). When the host's battle ends, its last changes go before its end,
// and a joining game takes them before it works out its result.
#pragma once
#include "event_codec.h"
#include <vector>

namespace fl {

static const u32 kMaxCells = 8192;

// What changed in the host's cells. The holders are named once per message (a side code each) and each change refers to
// one of them; cell numbers go as the gap from the one before.
struct GroundMsg {
    u32 cells = 0;                 // how many cells the host's map has
    bool whole = false;            // every cell (the receiver starts from nothing)
    std::vector<u32> holders;
    std::vector<std::pair<u32, u8>> changes;       // cell, holder (index into holders); ascending cells
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.uint(cells, 1, kMaxCells));
        FL_SER(s.boolean(whole));
        u32 h = (u32)holders.size();
        FL_SER(s.uint(h, 0, 16));
        if (S::reading) holders.resize(h);
        for (u32 &x : holders) FL_SER(s.u32_(x));
        u32 n = (u32)changes.size();
        FL_SER(s.uint(n, 0, kMaxCells));
        if (S::reading) changes.resize(n);
        u32 next = 0;
        for (auto &c : changes) {
            u32 gap = c.first - next;
            FL_SER(s.varuint(gap));
            c.first = next + gap;
            if (c.first >= cells || c.first < next) return false;
            next = c.first + 1;
            u32 k = c.second;
            if (!h) return false;
            FL_SER(s.uint(k, 0, h - 1));
            c.second = (u8)k;
        }
        return n > 0 || whole;
    }
};

// A game's cells: the engine's (EngineGround) or a test's.
class IGround {
public:
    virtual ~IGround() {}
    // every cell's holder (a side code, or the game's own word for nobody); false: no cells to read
    virtual bool cells(std::vector<u32> &holders) = 0;
    // on: this game makes no capture of its own (another game's are made by hold)
    virtual void follow(bool on) = 0;
    // each cell to the holder given (0: leave it) by the game's own capture; how many changed hands
    virtual u32 hold(const u32 *holders, u32 count) = 0;
};

}  // namespace fl
