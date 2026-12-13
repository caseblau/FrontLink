#include "engine_trench.h"
#include "abi.h"
#include "../core/log.h"
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <windows.h>

namespace fl {

using engine::Object;
using engine::readable;

typedef u64 (*Dig)(char *trencher, int squad, float *pos);
typedef u64 (*Gen)(char *trencher, void *ctx, u32 tile, u64 cell, u32 type, u32 dir, int variant, u32 flags, char *squad, char own);
typedef void (*CraterFn)(char *trencher, void *ctx, float *pos, int kind, float *vec, u32 flags, float size, u32 variant);
typedef void (*CraterSlot)(char *trencher, float *pos, int kind, float *vec, u32 flags, float size, u32 variant);
typedef void (*StampSlot)(char *trencher, u32 tile, u32 cell, u32 type, u32 dir, int variant, u32 flags);
typedef char *(*SquadRecord)(void *divisions, u32 squad);

namespace {
struct Fields {
    size_t kind = 0, dir = 0, cell = 0, tile = 0, flags = 0, cover = 0, sw1 = 0, sw2 = 0, user = 0, leader = 0, size = 0;
    size_t seed = 0, divisions = 0, div_slot = 0, pack = 0, slot_crater = 0, slot_stamp = 0;
    bool crater_variant = false;
};
struct Globals {
    Dig dig = nullptr;
    Gen gen = nullptr;
    CraterFn crater = nullptr;
    void *pack_vtable = nullptr;
    char *trencher = nullptr;
    EngineWorld *world = nullptr;
    ITrenchPolicy *policy = nullptr;
    DWORD main_thread = 0;
    bool installed = false;
    Fields f;
    // a dig in progress: the generator call it made, how many
    bool in_dig = false;
    GenCall seen;
    int gen_count = 0;
    // another game's dig being carried out: its generator call (or none)
    bool injecting = false, gen_used = false;
    const GenCall *gen_use = nullptr;
    // stamps
    bool stamp_injecting = false;
    std::unordered_set<u64> stamp_have;             // every stamp made here, by all its values
    std::unordered_set<u64> stamp_logged;           // stamped outside a dig (reported once)
    std::unordered_map<u64, u64> stamp_listed;      // made on the host's word, with the generator's answer
    // craters
    bool crater_injecting = false;
    std::unordered_map<u64, int> craters_mine, craters_theirs;   // made here before connecting / of the host's taken
    // what goes out
    std::vector<DigRecord> digs;
    std::vector<Stamp> stamps;
    std::vector<Crater> craters;
    u64 dug = 0, dropped = 0, stamped_added = 0, stamp_held = 0, stamp_twice = 0, craters_dropped = 0;
};
Globals g;
}  // namespace

static bool on_main_thread() { return g.main_thread && GetCurrentThreadId() == g.main_thread; }

static char *squad_record(char *trencher, u32 squad)
{
    void **div = *(void ***)(trencher + g.f.divisions);
    if (!readable(div, 8) || !readable(*div, (g.f.div_slot + 1) * 8)) return nullptr;
    char *rec = ((SquadRecord)(*(void ***)div)[g.f.div_slot])(div, squad);
    return readable(rec, g.f.size) ? rec : nullptr;
}

// ---------------------------------------------------------------- the generator
static u64 gen_hook(char *trencher, void *ctx, u32 tile, u64 cell, u32 type, u32 dir, int variant, u32 flags, char *squad, char own)
{
    if (g.injecting) {
        if (!g.gen_use || g.gen_used) { g.stamp_held++; return 0; }        // the owner's game stamped nothing (more)
        g.gen_used = true;
        const GenCall &c = *g.gen_use;
        Stamp k{ c.tile, c.cell, c.type, c.dir, c.variant, c.flags };
        g.stamp_have.insert(k.key());
        return g.gen(trencher, ctx, c.tile, c.cell, c.type, c.dir, (int)c.variant, c.flags, c.with_squad ? squad : nullptr, (char)c.own);
    }
    Stamp st{ tile, (u32)cell, type, dir, (u32)variant, flags };
    u64 key = st.key();
    if (g.stamp_injecting) {
        g.stamp_have.insert(key);
        u64 answer = g.gen(trencher, ctx, tile, cell, type, dir, variant, flags, squad, own);
        g.stamp_listed[key] = answer;
        return answer;
    }
    if (!g.in_dig && !squad) {
        auto listed = g.stamp_listed.find(key);
        if (listed != g.stamp_listed.end()) {      // in the ground already, on the host's word: not a second time
            u64 answer = listed->second;
            g.stamp_listed.erase(listed);
            g.stamp_twice++;
            return answer;
        }
    }
    g.stamp_have.insert(key);
    if (g.in_dig) {
        if (!g.gen_count++) g.seen = { tile, (u32)cell, type, dir, (u32)variant, flags, squad != nullptr, own != 0 };
    } else if (!squad && g.stamp_logged.insert(key).second && g.stamps.size() < 8192) {
        g.stamps.push_back(st);                    // (asked for through slot 6 while the battle is built)
    }
    return g.gen(trencher, ctx, tile, cell, type, dir, variant, flags, squad, own);
}

// ---------------------------------------------------------------- the dig
static void read_dig(char *trencher, u32 squad, const float *pos, DigRecord &r)
{
    r.squad = squad;
    r.has_pos = pos != nullptr;
    if (pos) memcpy(r.pos, pos, 16);
    r.seed = *(u32 *)(trencher + g.f.seed);
    char *sq = squad_record(trencher, squad);
    if (!sq) return;
    const Fields &f = g.f;
    r.flags = *(u32 *)(sq + f.flags);
    r.type = *(u32 *)(sq + f.kind);
    r.switch1 = (u8)sq[f.sw1];
    r.switch2 = (u8)sq[f.sw2];
    r.user = (u8)sq[f.user];
    r.dir = *(u32 *)(sq + f.dir);
    r.cell = *(u32 *)(sq + f.cell);
    r.tile = *(u32 *)(sq + f.tile);
    r.cover = *(u32 *)(sq + f.cover);
    void *leader = *(void **)(sq + f.leader);
    Transform t;
    if (leader && g.world->key_of(leader, r.leader) && g.world->read_transform(r.leader, t)) {
        r.has_leader = true;
        r.at = t.pos;
        r.turn = t.rot;
    }
}

static u64 dig_hook(char *trencher, int squad, float *pos)
{
    g.trencher = trencher;
    if (g.injecting || !g.policy || !on_main_thread()) return g.dig(trencher, squad, pos);
    Verdict v = g.policy->dig((u32)squad);
    if (v == Verdict::Drop) { g.dropped++; return 0; }           // the owner's game digs it and says so
    DigRecord r;
    if (v == Verdict::RunAndReplicate) read_dig(trencher, (u32)squad, pos, r);
    g.in_dig = true;
    g.gen_count = 0;
    u64 result = g.dig(trencher, squad, pos);
    g.in_dig = false;
    g.dug++;
    if (v != Verdict::RunAndReplicate) return result;
    if (g.gen_count) {
        r.stamped = true;
        r.gen = g.seen;
    }
    if (g.digs.size() < 4096) g.digs.push_back(r);
    return result;
}

// ---------------------------------------------------------------- craters
static void crater_hook(char *trencher, void *ctx, float *pos, int kind, float *vec, u32 flags, float size, u32 variant)
{
    g.trencher = trencher;
    if (!g.f.crater_variant) variant = 0xffffffffu;               // (the 2024 function has no 8th argument)
    if (g.crater_injecting || !on_main_thread()) { g.crater(trencher, ctx, pos, kind, vec, flags, size, variant); return; }
    // (no session yet: the battle is being built - the host tells of it later, a joining game has made it already)
    const bool early = !g.policy;
    Verdict v = early ? Verdict::RunLocal : g.policy->crater();
    if (v == Verdict::Drop) { g.craters_dropped++; return; }       // the host's game makes it and says so
    Crater c;
    if (readable(pos, 16)) memcpy(c.pos, pos, 16);
    if (readable(vec, 16)) memcpy(c.vec, vec, 16);
    c.kind = (u32)kind;
    c.flags = flags;
    memcpy(&c.size, &size, 4);
    c.variant = variant;
    c.seed = *(u32 *)(trencher + g.f.seed);
    g.crater(trencher, ctx, pos, kind, vec, flags, size, variant);
    if ((v == Verdict::RunAndReplicate || early) && g.craters.size() < 60000) g.craters.push_back(c);
    if (v != Verdict::RunAndReplicate) {
        g.craters_mine[c.key()]++;                 // (made before connecting: the host's own of it is not made twice)
    }
}

// ---------------------------------------------------------------- setup
static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineTrenches::EngineTrenches(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    // (a battle of its own: what the last one stamped and made is forgotten; the hooks' originals stay)
    g.trencher = nullptr;
    g.policy = nullptr;
    g.in_dig = g.injecting = g.stamp_injecting = g.crater_injecting = false;
    g.stamp_have.clear();
    g.stamp_logged.clear();
    g.stamp_listed.clear();
    g.craters_mine.clear();
    g.craters_theirs.clear();
    g.digs.clear();
    g.stamps.clear();
    g.craters.clear();
    g.dug = g.dropped = g.stamped_added = g.stamp_held = g.stamp_twice = g.craters_dropped = 0;
    g.world = &world_;
    g.main_thread = GetCurrentThreadId();
    Fields &f = g.f;
    f.kind = opt_field(db_, "squad.dig_kind");
    f.dir = opt_field(db_, "squad.dig_dir");
    f.cell = opt_field(db_, "squad.dig_cell");
    f.tile = opt_field(db_, "squad.dig_tile");
    f.flags = opt_field(db_, "squad.dig_flags");
    f.cover = opt_field(db_, "squad.dig_cover");
    f.sw1 = opt_field(db_, "squad.dig_switch1");
    f.sw2 = opt_field(db_, "squad.dig_switch2");
    f.user = opt_field(db_, "squad.user");
    f.leader = opt_field(db_, "squad.leader");
    f.size = opt_field(db_, "squad.size");
    f.seed = opt_field(db_, "trench.seed");
    f.divisions = opt_field(db_, "trench.divisions");
    f.div_slot = opt_field(db_, "trench.div_slot_record");
    f.pack = opt_field(db_, "trench.pack");
    f.slot_crater = opt_field(db_, "trench.slot_crater");
    f.slot_stamp = opt_field(db_, "trench.slot_stamp");
    f.crater_variant = opt_field(db_, "trench.crater_variant") != 0;
    bool fields = f.kind && f.dir && f.cell && f.tile && f.flags && f.cover && f.sw1 && f.sw2 && f.user && f.leader && f.size &&
                  f.user < f.size && f.cover + 4 <= f.size && f.seed && f.divisions && f.div_slot && f.pack && f.slot_crater && f.slot_stamp;
    CodeSite dig = db_.code("trench_dig"), gen = db_.code("trench_gen"), crater = db_.code("trench_crater");
    g.pack_vtable = db_.code("trench_pack_vtable").address;
    if (!fields || !dig.address || !gen.address || !crater.address || !g.pack_vtable) {
        FL_WARN("trench: the trench manager is not known in this build (%s) - each game digs and makes its craters itself",
                fields ? "some of its code is not as expected" : "fields missing in the database");
        return;
    }
    // (installed now: what is pressed into the ground while the battle is built is seen too)
    if (!Feature("trench", hooks_)
             .detour("trench_dig", dig, (void *)dig_hook, (void **)&g.dig)
             .detour("trench_gen", gen, (void *)gen_hook, (void **)&g.gen)
             .detour("trench_crater", crater, (void *)crater_hook, (void **)&g.crater)
             .commit()) {
        FL_WARN("trench: could not be hooked - each game digs and makes its craters itself");
        return;
    }
    g.installed = true;
    FL_INFO("trench: a squad's trenches are its owner's, the craters and the operation's trenches the host's");
}

EngineTrenches::~EngineTrenches()
{
    if (g.dug || g.dropped || g.craters_dropped)
        FL_INFO("trench: %llu digs made here, %llu of another game's squads dropped; %llu craters of this game's own dropped; %llu "
                "stamps made where this game's own dig would not have, %llu held back, %llu own stamps left out (made on the "
                "host's word)", g.dug, g.dropped, g.craters_dropped, g.stamped_added, g.stamp_held, g.stamp_twice);
    g.policy = nullptr;
    g.trencher = nullptr;
    g.world = nullptr;
}

bool EngineTrenches::ok() const { return g.installed; }

void EngineTrenches::set_policy(ITrenchPolicy *p) { g.policy = p; }

void EngineTrenches::made(std::vector<DigRecord> &digs, std::vector<Stamp> &stamps, std::vector<Crater> &craters)
{
    digs.swap(g.digs);
    stamps.swap(g.stamps);
    craters.swap(g.craters);
    g.digs.clear();
    g.stamps.clear();
    g.craters.clear();
}

static char *trencher(EngineWorld &world)
{
    if (!g.trencher && world.objman()) g.trencher = (char *)engine::find_object(world.objman(), "i_trencher", "trencher");
    return g.trencher;
}

// ---------------------------------------------------------------- another game's
GroundDone EngineTrenches::dig(const DigRecord &r)
{
    char *tr = g.installed ? trencher(world_) : nullptr;
    if (!tr) return GroundDone::NotReady;
    char *sq = squad_record(tr, r.squad);
    if (!sq) return GroundDone::Missing;
    const Fields &f = g.f;
    *(u32 *)(sq + f.flags) = r.flags;
    *(u32 *)(sq + f.kind) = r.type;
    // ("this game's player commands the squad" is the sender's for the dig only: kept, a joining player's squads became
    // unselectable in his own game as soon as the host's digs for them arrived)
    char own = sq[f.user];
    sq[f.sw1] = (char)r.switch1;
    sq[f.sw2] = (char)r.switch2;
    sq[f.user] = (char)r.user;
    *(u32 *)(sq + f.dir) = r.dir;
    *(u32 *)(sq + f.cell) = r.cell;
    *(u32 *)(sq + f.tile) = r.tile;
    *(u32 *)(sq + f.cover) = r.cover;
    if (r.has_leader) {
        Transform t;
        if (world_.read_transform(r.leader, t)) {
            t.pos = r.at;
            t.rot = r.turn;
            world_.write_transform(r.leader, t);
        }
    }
    *(u32 *)(tr + f.seed) = r.seed;
    float pos[4];
    memcpy(pos, r.pos, 16);
    g.gen_use = r.stamped ? &r.gen : nullptr;
    g.gen_used = false;
    g.injecting = true;
    g.dig(tr, (int)r.squad, r.has_pos ? pos : nullptr);
    if (r.stamped && !g.gen_used) {
        // this game's dig did not get as far as stamping (its own tests said no): the owner's did, so it is done here all
        // the same - with the template pack the dig has just made sure is loaded
        void *ctx[2] = { g.pack_vtable, *(void **)(tr + f.pack) };
        if (ctx[1]) {
            const GenCall &c = r.gen;
            g.gen(tr, ctx, c.tile, c.cell, c.type, c.dir, (int)c.variant, c.flags, c.with_squad ? sq : nullptr, (char)c.own);
            g.stamp_have.insert(Stamp{ c.tile, c.cell, c.type, c.dir, c.variant, c.flags }.key());
            g.stamped_added++;
        }
    }
    g.injecting = false;
    g.gen_use = nullptr;
    sq[f.user] = own;
    return GroundDone::Done;
}

GroundDone EngineTrenches::stamp(const Stamp &s)
{
    char *tr = g.installed ? trencher(world_) : nullptr;
    if (!tr) return GroundDone::NotReady;
    if (g.stamp_have.count(s.key())) return GroundDone::Had;
    g.stamp_injecting = true;
    ((StampSlot)(*(void ***)tr)[g.f.slot_stamp])(tr, s.tile, s.cell, s.type, s.dir, (int)s.variant, s.flags);
    g.stamp_injecting = false;
    return GroundDone::Done;
}

GroundDone EngineTrenches::crater(const Crater &c)
{
    char *tr = g.installed ? trencher(world_) : nullptr;
    if (!tr) return GroundDone::NotReady;
    u64 k = c.key();
    auto own = g.craters_mine.find(k);
    if (own != g.craters_mine.end() && ++g.craters_theirs[k] <= own->second) return GroundDone::Had;
    float pos[4], vec[4], size;
    memcpy(pos, c.pos, 16);
    memcpy(vec, c.vec, 16);
    memcpy(&size, &c.size, 4);
    *(u32 *)(tr + g.f.seed) = c.seed;
    g.crater_injecting = true;
    // through the manager's own entry: it loads what the crater needs if this game has not yet
    ((CraterSlot)(*(void ***)tr)[g.f.slot_crater])(tr, pos, (int)c.kind, vec, c.flags, size, c.variant);
    g.crater_injecting = false;
    return GroundDone::Done;
}

}  // namespace fl
