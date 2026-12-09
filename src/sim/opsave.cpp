#include "opsave.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace fl {
namespace opsave {

u32 u32_at(const std::vector<u8> &b, size_t o)
{
    u32 v = 0;
    if (o + 4 <= b.size()) memcpy(&v, b.data() + o, 4);
    return v;
}

static void put(std::vector<u8> &b, size_t o, u32 v)
{
    if (o && o + 4 <= b.size()) memcpy(b.data() + o, &v, 4);
}

bool is_save(const std::vector<u8> &b) { return b.size() >= 0x40 && !memcmp(b.data(), "AZCF", 4); }

static std::string name_at(const std::vector<u8> &b, size_t o)
{
    char n[0x21] = {};
    if (o + 0x20 <= b.size()) memcpy(n, b.data() + o, 0x20);
    return n;
}

std::vector<Node> nodes(const std::vector<u8> &b)
{
    std::vector<Node> out;
    if (!is_save(b)) return out;
    u32 count = u32_at(b, 4), table = u32_at(b, 8);
    if (count > 1u << 20) return out;
    for (u32 i = 0; i < count; i++) {
        size_t o = (size_t)table + (size_t)i * 0x80;
        if (o + 0x80 > b.size()) break;
        Node n;
        n.name = name_at(b, o);
        n.header = o;
        n.type = u32_at(b, o + 0x20);
        n.cols = u32_at(b, o + 0x24);
        n.rows = u32_at(b, o + 0x28);
        n.data = u32_at(b, o + 0x30);
        size_t cells = n.type == 1 ? (size_t)n.rows * 2 : n.type == 2 ? (size_t)n.rows * n.cols : 0;
        if (n.cols > 4096 || n.rows > (1u << 24) || n.data + cells * 0x20 > b.size()) n.rows = 0;
        out.push_back(n);
    }
    return out;
}

std::vector<Tagged> tagged(const std::vector<u8> &b)
{
    std::vector<Tagged> out;
    for (const Node &n : nodes(b)) {
        if (n.type != 1 || !n.rows) continue;
        Tagged t;
        for (u32 r = 0; r < n.rows; r++) {
            size_t c = n.data + (size_t)r * 0x40;
            if (u32_at(b, c + 16) != 4) continue;
            std::string f = name_at(b, c + 0x20);
            if (f == "ai") t.ai = c;
            else if (f == "vis_mode") t.vis = c;
            else if (f == "px") t.px = c;
            else if (f == "pz") t.pz = c;
            else if (f == "side") t.side = c;
            else if (f == "turn_flags") t.flags = c;
            else if (f == "uid") t.uid = c;
        }
        if (!t.ai) continue;
        t.name = n.name;
        t.pool = !n.name.compare(0, 2, "p_");
        out.push_back(t);
    }
    return out;
}

// ---------------------------------------------------------------- the text files kept between restarts
std::string Sidecar::text() const
{
    std::ostringstream o;
    o << code << "\n";
    for (auto &kv : ai) {
        auto v = vis.find(kv.first);
        o << kv.first << " " << kv.second << " " << (v == vis.end() ? -1 : (long long)v->second) << "\n";
    }
    return o.str();
}

static bool safe_struct_name(const std::string &s)
{
    if (s.empty() || s.size() > 32) return false;
    for (char c : s) if ((unsigned char)c <= ' ' || (unsigned char)c >= 127) return false;
    return true;
}

bool Sidecar::parse(const std::string &text)
{
    std::istringstream in(text);
    ai.clear();
    vis.clear();
    if (!(in >> code) || !code) return false;
    std::string name;
    long long a, v;
    while (in >> name >> a >> v) {
        if (!safe_struct_name(name) || a < 0 || a > 0xffffffffll) return false;
        ai[name] = (u32)a;
        if (v >= 0 && v <= 0xffffffffll) vis[name] = (u32)v;
    }
    return !ai.empty();
}

std::string Known::text() const
{
    std::ostringstream o;
    o << operation << "\n";
    for (auto &kv : bits) o << kv.first << " " << kv.second << "\n";
    return o.str();
}

bool Known::parse(const std::string &text, const std::string &op)
{
    std::istringstream in(text);
    bits.clear();
    operation = op;
    std::string first, name;
    if (!(in >> first) || first != op) return false;
    long long v;
    while (in >> name >> v)
        if (safe_struct_name(name) && v >= 0 && v <= 3) bits[name] = (u32)v;
    return true;
}

// ---------------------------------------------------------------- sides and tags
u32 user_side(const std::vector<u8> &b, const std::vector<Tagged> &all)
{
    std::map<u32, int> votes;
    for (const Tagged &t : all) if (t.side && u32_at(b, t.ai) == kUser) votes[u32_at(b, t.side)]++;
    u32 side = 0;
    int best = 0;
    for (auto &kv : votes) if (kv.second > best) { best = kv.second; side = kv.first; }
    return side;
}

// the host player's side: his own formations, and computer-led allies of his ('AL1' next to 'USER')
static bool on_side(const std::vector<u8> &b, const Tagged &t, u32 side)
{
    if (t.side && side) return u32_at(b, t.side) == side;
    return u32_at(b, t.ai) == kUser;
}

bool mirror(std::vector<u8> &b, Sidecar &side, u32 *changed, Known *known, u32 *identified)
{
    std::vector<Tagged> all = tagged(b);
    u32 host = user_side(b, all);
    std::map<u32, int> pool_codes, any_codes;
    bool user = false;
    for (const Tagged &t : all) {
        u32 v = u32_at(b, t.ai);
        if (v == kUser) user = true;
        else if (v && !on_side(b, t, host)) { any_codes[v]++; if (t.pool) pool_codes[v]++; }
    }
    if (!user || any_codes.empty()) return false;
    u32 main = 0;
    int best = 0;
    for (auto &kv : (pool_codes.empty() ? any_codes : pool_codes)) if (kv.second > best) { best = kv.second; main = kv.first; }
    side.code = main;
    side.ai.clear();
    side.vis.clear();
    // squares of the battle groups that become the other player's: the host's groups next to one he can see are seen
    std::vector<std::pair<int, int>> theirs;
    for (const Tagged &t : all) {
        u32 v = u32_at(b, t.ai);
        if (v && !on_side(b, t, host) && t.px && t.pz && t.vis && u32_at(b, t.vis) >= 1)
            theirs.push_back({ (int)u32_at(b, t.px), (int)u32_at(b, t.pz) });
    }
    u32 n = 0, ident = 0;
    for (const Tagged &t : all) {
        u32 v = u32_at(b, t.ai), to, vis;
        if (!v) continue;
        side.ai[t.name] = v;
        if (t.vis) side.vis[t.name] = u32_at(b, t.vis);
        if (on_side(b, t, host)) {
            to = main;
            vis = 0;
            if (t.px && t.pz)
                for (auto &sq : theirs)
                    if (abs(sq.first - (int)u32_at(b, t.px)) <= 1 && abs(sq.second - (int)u32_at(b, t.pz)) <= 1) { vis = 1; break; }
            if (known && !t.pool) {
                if (t.flags && (u32_at(b, t.flags) & (kFought | kIntel))) known->bits[t.name] |= 2;
                auto k = known->bits.find(t.name);
                if (k != known->bits.end() && (k->second & 2)) { vis |= 2; ident++; }
            }
        } else {
            to = kUser;
            vis = 3;
        }
        put(b, t.ai, to);
        put(b, t.vis, vis);
        n++;
    }
    if (changed) *changed = n;
    if (identified) *identified = ident;
    return n > 0;
}

bool unmirror(std::vector<u8> &b, const Sidecar &side, u32 *changed)
{
    if (!side.code) return false;
    u32 n = 0;
    for (const Tagged &t : tagged(b)) {
        u32 v = u32_at(b, t.ai);
        if (!v) continue;
        auto was = side.ai.find(t.name);
        put(b, t.ai, was != side.ai.end() ? was->second : v == kUser ? side.code : kUser);
        auto vis = side.vis.find(t.name);
        if (vis != side.vis.end()) put(b, t.vis, vis->second);
        n++;
    }
    if (changed) *changed = n;
    return n > 0;
}

u32 all_player_led(std::vector<u8> &b)
{
    std::vector<Tagged> all = tagged(b);
    u32 host = user_side(b, all), n = 0;
    for (const Tagged &t : all) {
        u32 v = u32_at(b, t.ai);
        if (!v || v == kUser || on_side(b, t, host)) continue;
        put(b, t.ai, kUser);
        n++;
    }
    return n;
}

u32 restore_tags(std::vector<u8> &b, const Sidecar &side)
{
    std::vector<Tagged> all = tagged(b);
    std::map<u32, int> votes;
    for (const Tagged &t : all) {
        auto was = side.ai.find(t.name);
        if (was != side.ai.end() && was->second == kUser && t.side) votes[u32_at(b, t.side)]++;
    }
    u32 host = 0;
    int best = 0;
    for (auto &kv : votes) if (kv.second > best) { best = kv.second; host = kv.first; }
    u32 n = 0;
    for (const Tagged &t : all) {
        auto was = side.ai.find(t.name);
        if (was == side.ai.end()) continue;
        if (u32_at(b, t.ai) != was->second) n++;
        put(b, t.ai, was->second);
        bool own = t.side && host ? u32_at(b, t.side) == host : was->second == kUser;
        if (own) put(b, t.vis, 3);
    }
    return n;
}

u32 learn_fought(const std::vector<u8> &b, Known &known)
{
    std::vector<Tagged> all = tagged(b);
    u32 host = user_side(b, all), added = 0;
    for (const Tagged &t : all) {
        if (t.pool || !t.flags || !on_side(b, t, host) || !(u32_at(b, t.flags) & (kFought | kIntel))) continue;
        u32 &bits = known.bits[t.name];
        if (!(bits & 2)) added++;
        bits |= 2;
    }
    return added;
}

u32 learn_uids(const std::vector<u8> &b, const std::set<u32> &uids, Known &known)
{
    std::vector<Tagged> all = tagged(b);
    u32 host = user_side(b, all), added = 0;
    for (const Tagged &t : all) {
        if (t.pool || !t.uid || !on_side(b, t, host) || !uids.count(u32_at(b, t.uid))) continue;
        u32 &bits = known.bits[t.name];
        if (!(bits & 2)) added++;
        bits |= 2;
    }
    return added;
}

void knowledge(const std::vector<u8> &b, u32 &total, u32 &seen, u32 &identified)
{
    std::vector<Tagged> all = tagged(b);
    u32 host = user_side(b, all);
    total = seen = identified = 0;
    for (const Tagged &t : all) {
        if (t.pool || !t.vis || !t.px || on_side(b, t, host)) continue;
        u32 v = u32_at(b, t.vis);
        total++;
        seen += v & 1;
        identified += (v >> 1) & 1;
    }
}

// ---------------------------------------------------------------- the merge
u32 merge_moves(std::vector<u8> &mine, const std::vector<u8> &base, const std::vector<u8> &theirs, u32 *orders)
{
    std::vector<Node> A = nodes(mine), B = nodes(base), T = nodes(theirs);
    // nodes are matched by name and by which of the same-named nodes they are ("pool" occurs once per formation)
    auto index = [](const std::vector<Node> &v) {
        std::map<std::pair<std::string, int>, size_t> m;
        std::map<std::string, int> seen;
        for (size_t i = 0; i < v.size(); i++) m[{ v[i].name, seen[v[i].name]++ }] = i;
        return m;
    };
    auto ia = index(A), ib = index(B);
    std::map<std::string, int> seen;
    u32 cells = 0, added = 0;
    std::vector<u8> new_orders;
    size_t orders_node = (size_t)-1;
    // his new orders: the rows after those of the copy he was given (all of them when it had no table yet)
    for (const Node &t : T) {
        if (t.name != "user_orders" || t.type != 2) continue;
        auto fa = ia.find({ "user_orders", 0 }), fb = ib.find({ "user_orders", 0 });
        if (fa == ia.end() || A[fa->second].type != 2 || A[fa->second].cols != t.cols) break;
        u32 from = fb != ib.end() && B[fb->second].cols == t.cols && B[fb->second].rows <= t.rows ? B[fb->second].rows : 0;
        if (t.rows > from) {
            size_t row = (size_t)t.cols * 0x20;
            new_orders.assign(theirs.begin() + t.data + (size_t)from * row, theirs.begin() + t.data + (size_t)t.rows * row);
            orders_node = fa->second;
            added = t.rows - from;
        }
        break;
    }
    auto copy_cell = [&](size_t ct, size_t cb, size_t ca) {
        u32 kind = u32_at(theirs, ct + 16);
        if (kind == 2 || u32_at(base, cb + 16) != kind || u32_at(mine, ca + 16) != kind) return;   // never text
        if (!memcmp(theirs.data() + ct, base.data() + cb, 16)) return;                             // he did not change it
        memcpy(mine.data() + ca, theirs.data() + ct, 16);
        cells++;
    };
    for (const Node &t : T) {
        std::pair<std::string, int> key = { t.name, seen[t.name]++ };
        auto fa = ia.find(key), fb = ib.find(key);
        if (fa == ia.end() || fb == ib.end()) continue;
        const Node &a = A[fa->second], &b = B[fb->second];
        if (a.type != t.type || b.type != t.type) continue;
        if (t.type == 1) {
            u32 rows = std::min(t.rows, std::min(b.rows, a.rows));
            for (u32 r = 0; r < rows; r++) {
                size_t ct = t.data + (size_t)r * 0x40, cb = b.data + (size_t)r * 0x40, ca = a.data + (size_t)r * 0x40;
                std::string f = name_at(theirs, ct + 0x20);
                if (f != name_at(base, cb + 0x20) || f != name_at(mine, ca + 0x20)) continue;
                // who commands what and how well it is seen are each player's own; the host's game draws the turn's
                // random numbers from its own state (2026 beta, op_stream)
                if (f == "ai" || f == "vis_mode" || f == "rnd_game" || f == "rnd_op") continue;
                copy_cell(ct, cb, ca);
            }
        } else if (t.type == 2 && t.cols == b.cols && t.cols == a.cols) {
            if (t.name == "user_orders" || t.rows != b.rows || t.rows != a.rows) continue;
            size_t n = (size_t)t.rows * t.cols;
            for (size_t k = 0; k < n; k++) copy_cell(t.data + k * 0x20, b.data + k * 0x20, a.data + k * 0x20);
        }
    }
    if (orders_node != (size_t)-1 && !new_orders.empty()) {
        // the table grows: it moves to the end of the file (offsets in this format are absolute)
        const Node a = A[orders_node];
        size_t old = (size_t)a.rows * a.cols * 0x20, at = mine.size();
        std::vector<u8> block(mine.begin() + a.data, mine.begin() + a.data + old);
        block.insert(block.end(), new_orders.begin(), new_orders.end());
        mine.insert(mine.end(), block.begin(), block.end());
        put(mine, a.header + 0x28, a.rows + added);
        put(mine, a.header + 0x30, (u32)at);
    }
    if (orders) *orders = added;
    return cells;
}

bool merge_turn(std::vector<u8> &mine, const std::vector<u8> &base, const std::vector<u8> &theirs, const Sidecar &side, MergeResult &r)
{
    r = MergeResult();
    if (!is_save(mine) || !is_save(base) || !is_save(theirs)) return false;
    if (has_node(theirs, "user_orders") && !has_node(mine, "user_orders")) {
        std::vector<u8> result = theirs;
        u32 turned = 0, none = 0;
        if (!unmirror(result, side, &turned)) return false;
        set_operation_name(result, operation_name(mine));
        r.cells = merge_moves(result, base, mine, &none);
        r.orders = rows_of(result, "user_orders");
        r.reversed = true;
        mine.swap(result);
        return true;
    }
    r.cells = merge_moves(mine, base, theirs, &r.orders);
    return true;
}

// ---------------------------------------------------------------- names
std::string operation_name(const std::vector<u8> &b) { return is_save(b) ? name_at(b, 0x20) : ""; }

void set_operation_name(std::vector<u8> &b, const std::string &name)
{
    if (!is_save(b) || name.size() >= 0x20) return;
    memset(b.data() + 0x20, 0, 0x20);
    memcpy(b.data() + 0x20, name.data(), name.size());
}

std::string counterpart(const std::string &operation)
{
    static const char *const pairs[][2] = { { "_rus", "_ger" }, { "_ger", "_rus" }, { "_iran", "_iraq" }, { "_iraq", "_iran" } };
    size_t n = operation.size();
    for (auto &p : pairs) {
        size_t k = strlen(p[0]);
        if (n <= k || _strnicmp(operation.c_str() + n - k, p[0], k)) continue;
        std::string to = p[1];
        if (operation[n - 1] >= 'A' && operation[n - 1] <= 'Z') for (char &ch : to) ch = (char)toupper((unsigned char)ch);
        return operation.substr(0, n - k) + to;
    }
    return "";
}

std::string operation_id(const std::string &file, const std::string &operation)
{
    std::string tail = "_" + operation + ".opsave";
    if (operation.empty() || file.size() <= tail.size() || file.compare(file.size() - tail.size(), tail.size(), tail)) return "";
    return file.substr(0, file.size() - tail.size()) + ":" + operation;
}

bool safe_file_name(const std::string &name)
{
    size_t n = name.size();
    if (n < 8 || n > 90 || name.compare(n - 7, 7, ".opsave")) return false;
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (!isalnum((unsigned char)c) && c != '_' && c != '-' && !(c == '.' && i == n - 7)) return false;
    }
    return true;
}

int turn_phase(const std::vector<u8> &b)
{
    for (const Node &n : nodes(b)) {
        if (n.name != "op_stream" || n.type != 1) continue;
        for (u32 r = 0; r < n.rows; r++) {
            size_t c = n.data + (size_t)r * 0x40;
            if (name_at(b, c + 0x20) == "turn_phase") return (int)u32_at(b, c);
        }
    }
    return -1;
}

u32 turns(const std::vector<u8> &b)
{
    for (const Node &n : nodes(b)) if (n.name == "frames") return n.rows;
    return 0;
}

u32 rows_of(const std::vector<u8> &b, const char *table)
{
    for (const Node &n : nodes(b)) if (n.name == table && n.type == 2) return n.rows;
    return 0;
}

bool has_node(const std::vector<u8> &b, const char *name)
{
    for (const Node &n : nodes(b)) if (n.name == name) return true;
    return false;
}

}  // namespace opsave
}  // namespace fl
