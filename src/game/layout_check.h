// Does the layout FrontLink reads units with fit this game build? Checked on live units once a battle is under way.
//
// A build FrontLink does not know runs by its code patterns with a fallback layout (gamedb.h). Code that moved is found
// by its pattern; fields that moved are not - and a wrong offset is quiet: the first two-player test ran every game with
// the wrong layout and nothing said so (units vanishing, odd movement, desync). Read through the layout's own offsets, a
// unit's rotation must be a rotation, its place, speeds and a soldier's condition plausible numbers. (The stored inverse
// is counted for the log only: in the real game, on a known build, 62 of 64 units did not have the plain transpose there.) Wrong offsets fail that at once: most units fail the same test.
//   * known build: the result is logged (it calibrates this check in the real game);
//   * unknown build: failing, FrontLink stops writing units (places, condition) - what wrong offsets would damage - and
//     the players panel says so.
#pragma once
#include "../core/types.h"
#include <string>
#include <vector>

namespace fl {

struct LayoutSample {                // one unit, read through the layout's offsets
    float rot[3][4] = {}, inv[3][4] = {};
    float pos[3] = {}, lin[3] = {}, ang[3] = {};
    bool soldier = false, has_life = false;
    float life = 1;
};

struct LayoutVerdict {
    bool ok = true;                  // (too few units: ok, nothing said)
    bool checked = false;            // enough units to say
    u32 sampled = 0;
    u32 bad_rot = 0, bad_inv = 0, bad_pos = 0, bad_speed = 0, bad_life = 0;
    std::string text;                // for the log: "64 units: rotations 0 bad, ..."
};

// fewer than kMinUnits: not checked; a test failed by more than a fifth of the units: the layout does not fit
LayoutVerdict check_layout(const std::vector<LayoutSample> &units);
static const u32 kLayoutMinUnits = 8, kLayoutMaxUnits = 64;

}  // namespace fl