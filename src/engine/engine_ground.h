// Who holds the ground on the real engine (ported from MiusPlayer cells.cpp; 0BSD, VampyrCat).
//
// The trigger manager (i_trigman:trigman; code.trigman_vtable) keeps the map's cells (trig.cells, records of cell.size
// bytes, count trig.cell_count) and a change counter (trig.changes). A cell: its holder (cell.owner, a side code), the
// holder this player is shown (+4), its own capture's timer and side (cell.timer, cell.side), the unit that gets the
// capture's reward (cell.unit). The capture (code.trigman_capture):
//     capture(trigman, cell, side, show): nothing if the side has broken; else the counter goes up, "key point taken" for
//     this player's side, the reward to the capturing unit, the holder set, the shown holder set when this player can see
//     it, the cell's own capture stopped.
// Following: a capture of this game's own is let through only when it confirms the holder (the scan does that for every
// cell); otherwise the cell's own capture starts over and nothing changes hands.
#pragma once
#include "gamedb.h"
#include "manager_search.h"
#include "../game/engine_world.h"
#include "../hook/hooks.h"
#include "../sim/ground.h"

namespace fl {

class EngineGround : public IGround {
public:
    EngineGround(const GameDb &db, EngineWorld &world, HookManager &hooks);
    ~EngineGround();
    void update();                         // (from the frame: hooks the trigger manager once it exists)
    bool ok() const;

    bool cells(std::vector<u32> &holders) override;
    void follow(bool on) override;
    u32 hold(const u32 *holders, u32 count) override;

private:
    void install();
    const GameDb &db_;
    EngineWorld &world_;
    HookManager &hooks_;
    ManagerSearch search_;
};

}  // namespace fl
