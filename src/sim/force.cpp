#include "force.h"
#include "../game/battle_file.h"
#include <cstring>

namespace fl {

u32 force_slots(u32 size) { return 6 + 4 * (size > 3 ? 3 : size); }

// u16 length, then the characters ("": empty, or not a name)
static std::string read_name(const u8 *p)
{
    size_t n = p[0] | (size_t)p[1] << 8;
    if (!n || n > kForceName) return "";
    for (size_t i = 0; i < n; i++) if (p[2 + i] < 0x20) return "";
    return std::string((const char *)p + 2, n);
}

static void write_name(u8 *p, const std::string &s)
{
    size_t n = s.size() > kForceName ? kForceName : s.size();
    p[0] = (u8)n;
    p[1] = 0;
    memcpy(p + 2, s.data(), n);
    p[2 + n] = 0;
}

std::vector<ForcePick> read_force(const u8 *table, u32 size)
{
    std::vector<ForcePick> out;
    for (u32 slot = 0; slot < kForceSlots; slot++) {
        if (slot >= force_slots(size) && slot < kForceSupports) continue;
        const u8 *e = table + slot * kForceEntry;
        ForcePick p;
        p.slot = slot;
        p.squad = read_name(e);
        if (p.squad.empty()) continue;
        p.gear = read_name(e + 0x40);
        memcpy(&p.level, e + 0x80, 4);
        if (p.level > 2) p.level = 1;
        out.push_back(p);
    }
    return out;
}

void write_force(u8 *table, const std::vector<ForcePick> &picks)
{
    const u32 regular = 1;
    memset(table, 0, kForceTable);
    for (u32 slot = 0; slot < kForceSlots; slot++) memcpy(table + slot * kForceEntry + 0x80, &regular, 4);
    for (const ForcePick &p : picks) {
        if (p.slot >= kForceSlots || p.squad.empty()) continue;
        u8 *e = table + p.slot * kForceEntry;
        u32 level = p.level > 2 ? 1 : p.level;
        write_name(e, p.squad);
        write_name(e + 0x40, p.gear);
        memcpy(e + 0x80, &level, 4);
    }
}

bool force_fits(const Force &f, const ForceBattle &b, std::string &why)
{
    why.clear();
    if (f.picks.empty()) { why = "no squads are picked"; return false; }
    if (f.battle.side != b.side || f.battle.enemy != b.enemy) { why = "the host changed the sides"; return false; }
    bool used[kForceSlots] = {};
    for (const ForcePick &p : f.picks) {
        if (p.slot >= kForceSlots || used[p.slot] || p.squad.empty()) { why = "the list of squads is damaged"; return false; }
        used[p.slot] = true;
    }
    const size_t n = picks_for(f, b.size).size();
    if (n < f.picks.size()) why = "there is room for " + std::to_string(force_slots(b.size)) + " squads now";
    if (!n) return false;
    if (f.battle.year != b.year || f.battle.season != b.season) why += std::string(why.empty() ? "" : "; ") + "new date: some may be missing";
    return true;
}

std::vector<ForcePick> picks_for(const Force &f, u32 size)
{
    std::vector<ForcePick> out;
    for (const ForcePick &p : f.picks)
        if (p.slot < force_slots(size) || (p.slot >= kForceSupports && p.slot < kForceSlots)) out.push_back(p);
    return out;
}

bool force_battle(const std::vector<u8> &f, const SkirmishChoice &c, ForceBattle &out)
{
    static const char *const kNode = "i_opgame:opgame";
    ForceBattle b;
    if (!BattleFile::get_number(f, kNode, "user_side", b.enemy) || !BattleFile::get_number(f, kNode, "enemy_side", b.side) ||
        !BattleFile::get_number(f, kNode, "year", b.year) || !BattleFile::get_number(f, kNode, "period", b.season) ||
        !BattleFile::get_number(f, kNode, "bat_size", b.size))
        return false;
    if (c.own_side) {
        b.enemy = c.own_side;
        b.side = c.own_side == kSideGermans ? kSideSoviets : kSideGermans;
    }
    if (c.size >= 0) b.size = (u32)c.size;
    if (!b.side || !b.enemy || b.side == b.enemy || b.year > 255 || b.season > 255) return false;
    if (b.size > 3) b.size = 3;
    out = b;
    return true;
}

std::string force_label(const Force &f)
{
    size_t n = f.picks.size();
    return std::to_string(n) + (n == 1 ? " squad, " : " squads, ") + std::to_string(f.cost) + " points";
}

}  // namespace fl
