#include "engine_force.h"
#include "abi.h"
#include "../core/log.h"
#include <utility>

namespace fl {

using namespace engine;

namespace {

EngineForce *g_force;
u64 (*g_draw)(void *);

// draws the other side's squads; its answer (the low byte): there is at least one
u64 draw_hook(void *controller)
{
    u64 r = g_draw(controller);
    if (g_force && (r & 0xff)) g_force->fill((u8 *)controller);
    return r;
}

// the setup block: year, season, ..., the sides as positions in the game's list, ..., the size, ..., the two camouflages
enum { kYear = 0, kSeason = 4, kHour = 8, kOwn = 0x10, kEnemy = 0x14, kSize = 0x1c, kCamoOwn = 0x34, kCamoEnemy = 0x38 };

}  // namespace

EngineForce::EngineForce(const GameDb &db, EngineMenu &menu, HookManager &hooks) : db_(db), menu_(menu), hooks_(hooks)
{
    auto opt = [&](const char *n) { return db.has_field(n) ? db.field(n) : 0; };
    setup_ = opt("opmenu.skirmish_setup");
    data_ = opt("force.data");
    sides_ = opt("force.slot_side");
    own_ = opt("force.own_picks");
    other_ = opt("force.other_picks");
    squads_ = opt("force.squads");
    gear_ = opt("force.gear");
    g_force = this;
}

EngineForce::~EngineForce() { g_force = nullptr; }

void EngineForce::update()
{
    if (tried_ || !menu_.opgame_controller()) return;
    tried_ = true;
    rebuild_ = db_.code("force_rebuild").address;
    redraw_ = db_.code("force_redraw").address;
    find_ = db_.code("force_find").address;
    price_ = db_.code("force_price").address;
    CodeSite draw = db_.code("force_draw");
    if (!setup_ || !data_ || !sides_ || !own_ || !other_ || !squads_ || !gear_ || !rebuild_ || !redraw_ || !find_ || !price_ || !draw.address) {
        FL_WARN("force: the Skirmish screen's squads are not known in this build - the computer picks the other player's squads");
        return;
    }
    Feature f("player's squads", hooks_);
    f.detour("force_draw", draw, (void *)draw_hook, (void **)&g_draw);
    ok_ = f.commit();
    if (ok_) FL_INFO("force: the other player can pick his own squads in a skirmish");
}

u8 *EngineForce::controller() const
{
    if (!ok_ || menu_.state().screen != 0x11) return nullptr;
    u8 *c = (u8 *)menu_.opgame_controller();
    return c && readable(c + setup_, 0x3c) && readable(c + own_, kForceTable) && readable(c + other_, kForceTable) &&
           readable(c + squads_, 0x30) && readable(c + gear_, 0x30) ? c : nullptr;
}

// the game's list of sides, by position: its code ('GER', 'USSR'), 0 past the end
u32 EngineForce::side_code(u8 *c, u32 index) const
{
    Object *data = *(Object **)(c + data_);
    if (!readable(data, 8) || !readable(data->vtbl, sides_ + 8)) return 0;
    return ((u32 (*)(Object *, u32))*(void **)((u8 *)data->vtbl + sides_))(data, index);
}

// is the name in one of the screen's sorted lists? (a list: entries, ..., the count at +0xc; the search answers the count
// or more when it is not there)
bool EngineForce::known(u8 *c, size_t map, const u8 *name) const
{
    return ((u32 (*)(void *, const void *))find_)(c + map, name) < *(u32 *)(c + map + 0xc);
}

void EngineForce::fill(u8 *c)
{
    const Force *f = ok_ && chosen ? chosen() : nullptr;
    if (!f) return;
    // only for the battle it was picked for: what the screen is set to now
    ForceBattle now;
    std::string why;
    if (!on_screen(now) || !force_fits(*f, now, why)) {
        FL_WARN("force: the player's squads do not fit the battle as it starts (%s) - the computer's stay", why.c_str());
        if (used) used(0, (int)f->picks.size());
        return;
    }
    std::vector<u8> table(kForceTable);
    std::vector<ForcePick> good;
    int unknown = 0;
    const std::vector<ForcePick> picks = picks_for(*f, now.size);
    write_force(table.data(), picks);
    for (ForcePick p : picks) {
        const u8 *e = table.data() + p.slot * kForceEntry;
        if (!known(c, squads_ + 0x18, e)) {                          // (the second list is the other side's)
            FL_WARN("force: '%s' is not among that side's squads here - left out", p.squad.c_str());
            unknown++;
            continue;
        }
        if (!p.gear.empty() && !known(c, gear_ + 0x18, e + 0x40)) {
            FL_WARN("force: '%s' is not among that side's equipment here - '%s' comes without it", p.gear.c_str(), p.squad.c_str());
            p.gear.clear();
        }
        good.push_back(p);
    }
    if (good.empty()) {
        FL_WARN("force: none of the player's squads is known here - the computer's stay");
    } else {
        write_force(table.data(), good);
        memcpy(c + other_, table.data(), kForceTable);
    }
    if (used) used((int)good.size(), unknown);
}

bool EngineForce::on_screen(ForceBattle &b) const
{
    u8 *c = controller();
    if (!c) return false;
    const u8 *s = c + setup_;
    ForceBattle now;
    now.enemy = side_code(c, *(const u32 *)(s + kOwn));
    now.side = side_code(c, *(const u32 *)(s + kEnemy));
    now.year = *(const u32 *)(s + kYear);
    now.season = *(const u32 *)(s + kSeason);
    const int size = *(const int *)(s + kSize);
    now.size = (u32)(size < 0 ? 0 : size > 3 ? 3 : size);
    if (!now.side || !now.enemy || now.year > 255 || now.season > 255) return false;
    b = now;
    return true;
}

bool EngineForce::set_up(const ForceBattle &b, bool &changed)
{
    changed = false;
    u8 *c = controller();
    if (!c) return false;
    u32 own = 64, enemy = 64;
    for (u32 i = 0; i < 64; i++) {
        u32 code = side_code(c, i);
        if (!code) break;
        if (code == b.side) own = i;
        if (code == b.enemy) enemy = i;
    }
    if (own == 64 || enemy == 64) return false;
    u32 *s = (u32 *)(c + setup_);
    const u32 was_own = s[kOwn / 4], was_enemy = s[kEnemy / 4];
    const bool lists = was_own != own || was_enemy != enemy || s[kYear / 4] != b.year || s[kSeason / 4] != b.season;
    if (!lists && s[kSize / 4] == b.size) return true;
    changed = true;
    s[kOwn / 4] = own;
    s[kEnemy / 4] = enemy;
    s[kYear / 4] = b.year;
    s[kSeason / 4] = b.season;
    s[kSize / 4] = b.size;
    if (lists) {                                                     // as the screen's own "swap sides" does it
        if (was_own == enemy && was_enemy == own) std::swap(s[kCamoOwn / 4], s[kCamoEnemy / 4]);
        if (was_own != own || was_enemy != enemy) write_force(c + own_, {});
        ((void (*)(void *))rebuild_)(c);
    }
    ((void (*)(void *))redraw_)(c);
    return true;
}

bool EngineForce::apply(const SkirmishChoice &c)
{
    u8 *screen = controller();
    ForceBattle b;
    if (!screen || !on_screen(b)) return false;
    // (a battle is seen from the other side: this screen's own is its enemy)
    ForceBattle mine = b;
    mine.side = c.own_side ? c.own_side : b.enemy;
    mine.enemy = mine.side == b.enemy ? b.side : b.enemy;
    if (c.size >= 0) mine.size = (u32)c.size;
    bool changed = false;
    if (!set_up(mine, changed)) return false;
    u32 *hour = (u32 *)(screen + setup_ + kHour);
    if (c.hour >= 0 && *hour != (u32)c.hour) {
        *hour = (u32)c.hour;
        ((void (*)(void *))redraw_)(screen);
        changed = true;
    }
    if (changed) FL_INFO("lobby: the Skirmish screen is set to the lobby's options");
    return true;
}

bool EngineForce::capture(const ForceBattle &b, Force &out)
{
    u8 *c = controller();
    if (!c) return false;
    Force f;
    f.battle = b;
    for (ForcePick &p : read_force(c + own_, b.size)) {
        u8 *e = c + own_ + p.slot * kForceEntry;
        if (!known(c, squads_, e)) continue;                         // (left from another date: the screen shows none)
        f.cost += ((u32 (*)(void *, void *))price_)(c, e);
        f.picks.push_back(p);
    }
    if (f.cost > 1000000) f.cost = 1000000;
    out = f;
    return true;
}

}  // namespace fl
