#include "battle_file.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fl {

namespace {

struct Node { u32 type = 0, cols = 0, rows = 0, data = 0; bool ok = false; };

struct View {
    const std::vector<u8> &b;
    bool has(size_t o, size_t n) const { return o <= b.size() && n <= b.size() - o; }
    u32 u32_at(size_t o) const
    {
        u32 v = 0;
        if (has(o, 4)) memcpy(&v, b.data() + o, 4);
        return v;
    }
    // a NUL-terminated string inside the file, or null
    const char *str_at(size_t o) const
    {
        if (!o || o >= b.size()) return nullptr;
        const void *end = memchr(b.data() + o, 0, b.size() - o);
        return end ? (const char *)b.data() + o : nullptr;
    }
    bool name_is(size_t o, const char *name) const { return has(o, 0x20) && !strncmp((const char *)b.data() + o, name, 0x20); }

    Node find(const char *name) const
    {
        Node n;
        if (b.size() < 0x40 || memcmp(b.data(), "AZCF", 4)) return n;
        u32 count = u32_at(4), table = u32_at(8);
        for (u32 i = 0; i < count && i < 100000; i++) {
            size_t o = table + (size_t)i * 0x80;
            if (!has(o, 0x80)) break;
            if (!name_is(o, name)) continue;
            n.type = u32_at(o + 0x20);
            n.cols = u32_at(o + 0x24);
            n.rows = u32_at(o + 0x28);
            n.data = u32_at(o + 0x30);
            if (n.cols > 4096 || n.rows > 10000000) return n;
            size_t row = n.type == 1 ? 0x40 : (size_t)n.cols * 0x20;
            n.ok = has(n.data, (size_t)n.rows * row);
            return n;
        }
        return n;
    }
    size_t cell(const Node &n, u32 row, u32 col) const { return n.data + ((size_t)row * n.cols + col) * 0x20; }
    size_t field(const Node &n, const char *name) const
    {
        if (!n.ok || n.type != 1) return 0;
        for (u32 r = 0; r < n.rows; r++) {
            size_t o = n.data + (size_t)r * 0x40;
            if (name_is(o + 0x20, name)) return o;
        }
        return 0;
    }
    bool sides(u32 &user, u32 &enemy) const
    {
        Node g = find("i_gamespec:gamespec");
        size_t u = field(g, "user_side"), e = field(g, "enemy_side");
        if (!u || !e) return false;
        user = u32_at(u);
        enemy = u32_at(e);
        return true;
    }
    // the squads table's side column and command-tag column (found by their contents, as MiusPlayer did)
    void squad_columns(const Node &s, int &side_col, int &tag_col) const
    {
        side_col = tag_col = -1;
        u32 user = 0, enemy = 0;
        if (!s.ok || s.type != 2 || !s.rows || !sides(user, enemy)) return;
        for (u32 col = 2; col < s.cols && (side_col < 0 || tag_col < 0); col++) {
            bool all_sides = true, any_user = false;
            for (u32 r = 0; r < s.rows; r++) {
                size_t o = cell(s, r, col);
                u32 v = u32_at(o);
                if (u32_at(o + 16) != 4) { all_sides = false; break; }
                if (v != user && v != enemy) all_sides = false;
                if (v == kTagUser) any_user = true;
            }
            if (all_sides && side_col < 0) side_col = (int)col;
            else if (any_user && tag_col < 0) tag_col = (int)col;
        }
    }
};

// "i_techn:tec_0001a3" -> key
bool unit_name_key(const char *name, EntityKey &key)
{
    u32 kind = !strncmp(name, "i_techn:", 8) ? ENTITY_VEHICLE : !strncmp(name, "i_human:", 8) ? ENTITY_SOLDIER : 0;
    const char *us = strrchr(name, '_');
    if (!kind || !us || !us[1]) return false;
    key = make_key(kind, (u32)strtoul(us + 1, nullptr, 16));
    return true;
}

}  // namespace

bool BattleFile::parse(const std::vector<u8> &bytes)
{
    View v{ bytes };
    units.clear();
    user_side = enemy_side = 0;
    if (!v.sides(user_side, enemy_side)) return false;
    Node s = v.find("squads"), u = v.find("units");
    int side_col, tag_col;
    v.squad_columns(s, side_col, tag_col);
    if (side_col < 0 || s.cols < 2 || !u.ok || u.type != 2 || u.cols < 1) return false;
    std::unordered_map<u32, BattleUnit> squads;
    for (u32 r = 0; r < s.rows; r++) {
        BattleUnit info;
        info.side = v.u32_at(v.cell(s, r, (u32)side_col));
        info.tag = tag_col >= 0 ? v.u32_at(v.cell(s, r, (u32)tag_col)) : 0;
        squads[v.u32_at(v.cell(s, r, 1))] = info;
    }
    for (u32 r = 0; r < u.rows; r++) {
        size_t o = v.cell(u, r, 0);
        if (v.u32_at(o + 16) != 2) continue;
        const char *name = v.str_at(v.u32_at(o + 4));
        EntityKey key;
        if (!name || !unit_name_key(name, key)) continue;
        auto it = squads.find(key_id(key) & ~0x1fu);
        if (it == squads.end()) continue;
        BattleUnit &unit = units[key];
        unit = it->second;
        if (u.cols < 3) continue;
        size_t m = v.cell(u, r, 2);
        const char *model = v.u32_at(m + 16) == 2 ? v.str_at(v.u32_at(m + 4)) : nullptr;
        if (model) unit.model.assign(model, strnlen(model, 64));
    }
    return true;
}

bool position_only_model(const std::string &model)
{
    std::string m;
    for (char c : model) m += c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    for (const char *part : { "opel", "zis5", "zis_5", "gaz_aa", "gaz_mm", "truck" })
        if (m.find(part) != std::string::npos) return true;
    return false;
}

bool BattleFile::load(const char *path)
{
    FILE *f = nullptr;
    if (fopen_s(&f, path, "rb") || !f) return false;
    std::vector<u8> bytes;
    u8 buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) bytes.insert(bytes.end(), buf, buf + n);
    fclose(f);
    return parse(bytes);
}

bool BattleFile::mirror(std::vector<u8> &bytes)
{
    View v{ bytes };
    Node g = v.find("i_gamespec:gamespec"), s = v.find("squads"), p = v.find("pools");
    size_t u = v.field(g, "user_side"), e = v.field(g, "enemy_side");
    int side_col, tag_col;
    v.squad_columns(s, side_col, tag_col);
    if (!u || !e || tag_col < 0 || side_col < 0) return false;
    u32 us = v.u32_at(u), es = v.u32_at(e);
    auto put = [&](size_t o, u32 val) { if (v.has(o, 4)) memcpy(bytes.data() + o, &val, 4); };
    u32 turned = 0;
    for (u32 r = 0; r < s.rows; r++) {
        size_t tag = v.cell(s, r, (u32)tag_col);
        u32 side = v.u32_at(v.cell(s, r, (u32)side_col)), t = v.u32_at(tag);
        // (the side first: an operation's battle can come with 'USER' on both sides, see opponent_not_user)
        if (side == es) { put(tag, kTagUser); turned++; }
        else if (t == kTagUser) put(tag, kTagEnemy);
    }
    if (!turned) return false;
    put(u, es);
    put(e, us);
    if (p.ok && p.type == 2 && p.rows == 2 && p.cols >= 3)
        for (u32 col = 0; col <= 2; col += 2) {      // skirmish: pool label and command-chain name change places
            u8 tmp[0x20];
            size_t a = v.cell(p, 0, col), b = v.cell(p, 1, col);
            memcpy(tmp, bytes.data() + a, 0x20);
            memcpy(bytes.data() + a, bytes.data() + b, 0x20);
            memcpy(bytes.data() + b, tmp, 0x20);
        }
    return true;
}

u32 BattleFile::opponent_not_user(std::vector<u8> &bytes)
{
    View v{ bytes };
    Node s = v.find("squads");
    int side_col, tag_col;
    v.squad_columns(s, side_col, tag_col);
    u32 user = 0, enemy = 0, n = 0;
    if (tag_col < 0 || side_col < 0 || !v.sides(user, enemy) || user == enemy) return 0;
    for (u32 r = 0; r < s.rows; r++) {
        size_t tag = v.cell(s, r, (u32)tag_col);
        if (v.u32_at(v.cell(s, r, (u32)side_col)) != enemy || v.u32_at(tag) != kTagUser || !v.has(tag, 4)) continue;
        memcpy(bytes.data() + tag, &kTagEnemy, 4);
        n++;
    }
    return n;
}

bool BattleFile::get_number(const std::vector<u8> &bytes, const char *node, const char *field, u32 &out)
{
    View v{ bytes };
    size_t f = v.field(v.find(node), field);
    if (!f || v.u32_at(f + 16) != 4) return false;          // kind 4: a number
    out = v.u32_at(f);
    return true;
}

bool BattleFile::set_number(std::vector<u8> &bytes, const char *node, const char *field, u32 value)
{
    View v{ bytes };
    size_t f = v.field(v.find(node), field);
    if (!f || v.u32_at(f + 16) != 4 || !v.has(f, 4)) return false;
    memcpy(bytes.data() + f, &value, 4);
    return true;
}

const char *side_name(u32 code)
{
    if (code == kSideGermans) return "Germans";
    if (code == kSideSoviets) return "Soviets";
    static char text[8];
    memcpy(text, &code, 4);
    text[4] = 0;
    return text;
}

}  // namespace fl
