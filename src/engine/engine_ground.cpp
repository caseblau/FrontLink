#include "engine_ground.h"
#include "abi.h"
#include "../core/log.h"
#include <atomic>
#include <chrono>
#include <cstring>
#include <windows.h>

namespace fl {

using engine::Object;
using engine::readable;

typedef u64 (*Capture)(Object *tm, char *cell, u32 side, char show);

namespace {
struct Globals {
    Object *tm = nullptr;
    Capture capture = nullptr;
    std::atomic<bool> follow{ false };
    bool applying = false;
    size_t cells = 0, cell_count = 0, changes = 0, size = 0, owner = 0, timer = 0, side = 0, unit = 0;
    u64 refused = 0, forced = 0;
};
Globals g;
}  // namespace

static char *cell_table(u32 &n)
{
    char *t = (char *)g.tm;
    if (!t || !readable(t + g.cells, 8) || !readable(t + g.cell_count, 4)) return nullptr;
    char *cells = *(char **)(t + g.cells);
    n = *(u32 *)(t + g.cell_count);
    if (!cells || n > kMaxCells || (n && !readable(cells, (size_t)n * g.size))) return nullptr;
    return cells;
}

// A following game's own captures are the host's to make.
static u64 capture_hook(Object *tm, char *cell, u32 side, char show)
{
    if (g.applying || tm != g.tm || !g.follow.load(std::memory_order_relaxed)) return g.capture(tm, cell, side, show);
    // the holder confirmed (the scan does that for every cell; it updates what this player is shown): the game's own
    if (readable(cell + g.owner, 4) && *(u32 *)(cell + g.owner) == side) return g.capture(tm, cell, side, show);
    // the cell's own capture starts over, as after a capture (else its timer stays full and it asks every step)
    if (readable(cell + g.side, 4)) {
        *(u64 *)(cell + g.timer) = 0;
        *(u32 *)(cell + g.side) = 0;
    }
    g.refused++;
    return 0;
}

// No C++ objects here: the SEH frame catches a trigger manager torn down under us.
static u32 hold_cells(const u32 *want, u32 count)
{
    u32 n, taken = 0;
    char *cells = cell_table(n);
    if (!cells || n != count) return 0;
    bool raw = false;
    __try {
        for (u32 i = 0; i < n; i++) {
            char *c = cells + (size_t)i * g.size;
            if (!want[i] || *(u32 *)(c + g.owner) == want[i]) continue;
            *(void **)(c + g.unit) = nullptr;      // (no reward: the capturing unit is the host's game's)
            g.applying = true;
            g.capture(g.tm, c, want[i], 0);
            g.applying = false;
            if (*(u32 *)(c + g.owner) != want[i]) {
                // a side that has broken captures nothing: the host's word stands all the same
                *(u32 *)(c + g.owner) = want[i];
                *(u64 *)(c + g.timer) = 0;
                *(u32 *)(c + g.side) = 0;
                raw = true;
                g.forced++;
            }
            taken++;
        }
        if (raw) (*(u32 *)((char *)g.tm + g.changes))++;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g.applying = false;
    }
    return taken;
}

// ---------------------------------------------------------------- setup
static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineGround::EngineGround(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g.tm = nullptr;
    g.follow = false;
    g.cells = opt_field(db_, "trig.cells");
    g.cell_count = opt_field(db_, "trig.cell_count");
    g.changes = opt_field(db_, "trig.changes");
    g.size = opt_field(db_, "cell.size");
    g.owner = opt_field(db_, "cell.owner");
    g.timer = opt_field(db_, "cell.timer");
    g.side = opt_field(db_, "cell.side");
    g.unit = opt_field(db_, "cell.unit");
}

EngineGround::~EngineGround()
{
    g.follow = false;
    g.tm = nullptr;
}

bool EngineGround::ok() const { return g.tm != nullptr; }

void EngineGround::update()
{
    if (!g.tm && search_.due()) install();
}

void EngineGround::install()
{
    bool fields = g.cells && g.cell_count && g.changes && g.size && g.owner && g.timer && g.side && g.unit && g.unit + 8 <= g.size;
    engine::ObjMan *om = world_.objman();
    Object *tm = om && fields ? engine::find_object(om, "i_trigman", "trigman") : nullptr;
    if (!tm && fields) { search_.not_yet("ground: the trigger manager"); return; }
    CodeSite vt = db_.code("trigman_vtable"), capture = db_.code("trigman_capture");
    bool known = tm && vt.address && (u8 *)tm->vtbl == vt.address && capture.address && readable(tm, g.changes + 4);
    u32 n = 0;
    if (known) {
        g.tm = tm;
        known = cell_table(n) != nullptr;
        g.tm = nullptr;
        if (!known) { search_.not_yet("ground: the map's cells"); return; }              // (the battle is still being built)
    }
    search_.end();
    if (!known) {
        FL_WARN("ground: the trigger manager's cells are not known in this build (%s) - each game takes its own ground",
                unknown_reason(fields, tm, vt).c_str());
        return;
    }
    if (!Feature("ground", hooks_).detour("trigman_capture", capture, (void *)capture_hook, (void **)&g.capture).commit()) {
        FL_WARN("ground: could not be hooked - each game takes its own ground");
        return;
    }
    g.tm = tm;
    FL_INFO("ground: who holds the ground is the host's (%u cells)", n);
}

// ---------------------------------------------------------------- IGround
bool EngineGround::cells(std::vector<u32> &holders)
{
    u32 n;
    char *cells = cell_table(n);
    if (!cells) return false;
    holders.resize(n);
    for (u32 i = 0; i < n; i++) memcpy(&holders[i], cells + (size_t)i * g.size + g.owner, 4);
    return true;
}

void EngineGround::follow(bool on) { g.follow = on; }          // (the hook only runs once installed)

u32 EngineGround::hold(const u32 *holders, u32 count) { return g.tm ? hold_cells(holders, count) : 0; }

}  // namespace fl
