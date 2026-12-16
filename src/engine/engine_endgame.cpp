#include "engine_endgame.h"
#include "abi.h"
#include "../core/log.h"
#include "../sim/systems/endgame_system.h"
#include <chrono>
#include <cstring>
#include <map>

namespace fl {

using engine::Object;
using engine::readable;

// the sides' block (the same in every known build)
static const size_t kSdBegin = 0, kSdEnd = 0x10, kSdFlags = 0x20, kSdRec = 0x30, kSdUser = 0x90, kSdEnemy = 0x94;
static const u32 kSdFled = 0x2000000;

typedef void (*Flee)(Object *tm, u32 side);
typedef void (*AiTruce)(Object *tm, u32 side, char want);
typedef void (*UserTruce)(Object *tm, char want);
typedef void (*EndBattle)(Object *tm, u64 a, u64 b);
typedef void (*EndPhase)(Object *tm, u32 result, u64 c, u64 d);
typedef void (*Recalc)(Object *tm, float dt, u64 force, u64 mode);

namespace {
struct Globals {
    Object *tm = nullptr;
    EndgameSystem *sys = nullptr;
    Flee flee = nullptr;
    AiTruce ai_truce = nullptr;
    UserTruce user_truce = nullptr;
    EndBattle end_battle = nullptr;
    EndPhase end_phase = nullptr;
    Recalc recalc = nullptr;
    bool applying = false, manual = false;
    size_t gamespec = 0, slot_sides = 0, countdown = 0, truce_mask = 0, end_mode = 0, cooldown = 0, own_k = 0, enemy_k = 0;
    size_t level = 0, result = 0, score_own = 0, score_enemy = 0, won = 0, done = 0, trig_side = 0, trig_flag = 0;
    size_t truce_countdown = 0, size = 0;
    const u32 *table_own = nullptr, *table_enemy = nullptr;
    std::map<u32, SideNumbers> peer;               // joining game: both sides' numbers as the host counts them
    bool have_final = false;
    SideNumbers final_[2];                         // joining game, battle over: the host's, by this game's side order
};
Globals g;
}  // namespace

static char *tmc() { return (char *)g.tm; }
static char *sides()
{
    Object *gs = *(Object **)(tmc() + g.gamespec);
    if (!gs || !readable(gs, sizeof(Object))) return nullptr;
    char *s = ((char *(*)(Object *))gs->vtbl[g.slot_sides])(gs);
    return readable(s, 0x98) ? s : nullptr;
}
static u32 side_code(int which)
{
    char *s = sides();
    return s ? *(u32 *)(s + (which ? kSdEnemy : kSdUser)) : 0;
}
static int side_index(u32 side) { return side && side == side_code(0) ? 0 : side && side == side_code(1) ? 1 : -1; }
static bool is_fled(int index)
{
    char *s = sides();
    return s && index >= 0 && (*(u32 *)(s + index * kSdRec + kSdFlags) & kSdFled);
}
static void set_fled(int index, bool yes)
{
    char *s = sides();
    if (!s || index < 0) return;
    u32 *flags = (u32 *)(s + index * kSdRec + kSdFlags);
    *flags = yes ? *flags | kSdFled : *flags & ~kSdFled;
}
static float &countdown_ref() { return *(float *)(tmc() + g.countdown); }
static u32 mask() { return *(u32 *)(tmc() + g.truce_mask); }

// ---------------------------------------------------------------- hooks
static void flee_hook(Object *tm, u32 side)
{
    if (g.applying || !g.sys || tm != g.tm) { g.flee(tm, side); return; }
    if (!g.sys->flee_allowed(side, g.manual)) return;
    int i = side_index(side);
    bool was = is_fled(i);
    g.flee(tm, side);
    if (!was && is_fled(i)) g.sys->fled(side, g.manual, countdown_ref());
}

static void ai_truce_hook(Object *tm, u32 side, char want)
{
    if (g.applying || !g.sys || tm != g.tm) { g.ai_truce(tm, side, want); return; }
    if (!g.sys->side_truce_allowed(side)) return;
    u32 before = mask();
    g.ai_truce(tm, side, want);
    if (mask() != before) g.sys->side_truce_changed(side, want != 0);
}

static void user_truce_hook(Object *tm, char want)
{
    if (g.applying || !g.sys || tm != g.tm) { g.user_truce(tm, want); return; }
    g.sys->word(want != 0);                        // (the host settles each side's word: set_truce carries it out)
}

static void end_battle_hook(Object *tm, u64 a, u64 b)
{
    if (!g.sys || tm != g.tm || tmc()[g.done]) { g.end_battle(tm, a, b); return; }
    if (!g.sys->may_end()) return;                 // (a joining game: the countdown has been put back by the caller)
    g.end_battle(tm, a, b);
    if (!tmc()[g.done]) return;
    EndOver o;
    o.result = *(u32 *)(tmc() + g.end_mode);
    if (o.result > 6) o.result = 3;
    o.host_side = side_code(0);
    for (int i = 0; i < 2; i++)
        if (is_fled(i)) o.fled.push_back(side_code(i));
    o.trigger_side = *(u32 *)(tmc() + g.trig_side);
    o.trigger_flag = tmc()[g.trig_flag] != 0;
    if (char *s = sides())
        for (int i = 0; i < 2; i++) {
            SideNumbers n;
            n.side = side_code(i);
            memcpy(n.begin, s + i * kSdRec + kSdBegin, 16);
            memcpy(n.end, s + i * kSdRec + kSdEnd, 16);
            bool finite = true;
            for (int k = 0; k < 4; k++) finite = finite && std::isfinite(n.begin[k]) && std::isfinite(n.end[k]);
            if (n.side && finite) o.sides.push_back(n);
        }
    g.sys->ended(o);
}

// The verdict on its way to the statistics. A joining game shows the host's: the result, its level, who won, and the two
// scores as the evaluation makes them (a table entry by result, times the side's factor).
static void end_phase_hook(Object *tm, u32 result, u64 c, u64 d)
{
    if (g.sys && tm == g.tm) {
        u32 want = g.sys->result_here(result);
        if (want <= 6 && want != result) {
            char *t = tmc();
            *(u32 *)(t + g.result) = want;
            *(u32 *)(t + g.level) = want > 3 ? want - 3 : 3 - want;
            t[g.won] = want > 3;
            if (readable(g.table_own, 28) && readable(g.table_enemy, 28)) {
                *(float *)(t + g.score_own) = (float)g.table_own[want] * *(float *)(t + g.own_k);
                *(float *)(t + g.score_enemy) = (float)g.table_enemy[want] * *(float *)(t + g.enemy_k);
            }
            result = want;
        }
    }
    g.end_phase(tm, result, c, d);
}

// After the engine has added the sides up: on a joining game both sides' force is what the host counts (the ground held
// comes from who holds each square, the same everywhere) - and at the end, all of the host's numbers.
static void recalc_hook(Object *tm, float dt, u64 force, u64 mode)
{
    g.recalc(tm, dt, force, mode);
    if (!g.sys || tm != g.tm) return;
    char *s = sides();
    if (!s) return;
    if (g.have_final) {
        for (int i = 0; i < 2; i++) {
            memcpy(s + i * kSdRec + kSdBegin, g.final_[i].begin, 16);
            memcpy(s + i * kSdRec + kSdEnd, g.final_[i].end, 16);
        }
        return;
    }
    for (int i = 0; i < 2; i++) {
        auto it = g.peer.find(side_code(i));
        if (it != g.peer.end()) memcpy(s + i * kSdRec + kSdEnd, it->second.end, 4);
    }
}

// ---------------------------------------------------------------- setup
static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineEndgame::EngineEndgame(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g = Globals();
    const char *names[] = { "trig.gamespec", "trig.slot_sides", "trig.countdown", "trig.truce_mask", "trig.end_mode",
                            "trig.cooldown", "trig.own_k", "trig.enemy_k", "trig.level", "trig.result", "trig.score_own",
                            "trig.score_enemy", "trig.won", "trig.done", "trig.trig_side", "trig.trig_flag",
                            "trig.truce_countdown", "trig.size" };
    size_t *dst[] = { &g.gamespec, &g.slot_sides, &g.countdown, &g.truce_mask, &g.end_mode, &g.cooldown, &g.own_k, &g.enemy_k,
                      &g.level, &g.result, &g.score_own, &g.score_enemy, &g.won, &g.done, &g.trig_side, &g.trig_flag,
                      &g.truce_countdown, &g.size };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) *dst[i] = opt_field(db_, names[i]);
}

EngineEndgame::~EngineEndgame()
{
    g.sys = nullptr;
    g.tm = nullptr;
}

void EngineEndgame::bind(EndgameSystem *system) { g.sys = system; }
bool EngineEndgame::ok() const { return g.tm != nullptr; }
void EngineEndgame::set_manual(bool on) { g.manual = on; }

void EngineEndgame::update()
{
    if (!g.tm && search_.due()) install();
}

void EngineEndgame::install()
{
    bool fields = g.gamespec && g.slot_sides && g.countdown && g.truce_mask && g.end_mode && g.cooldown && g.level && g.result &&
                  g.won && g.done && g.trig_side && g.trig_flag && g.truce_countdown && g.size;
    engine::ObjMan *om = world_.objman();
    Object *tm = om && fields ? engine::find_object(om, "i_trigman", "trigman") : nullptr;
    if (!tm && fields) { search_.not_yet("endgame: the trigger manager"); return; }
    CodeSite vt = db_.code("trigman_vtable"), evaluate = db_.code("trigman_evaluate"), end = db_.code("trigman_end");
    CodeSite sums = db_.code("trigman_sums");
    void *fn_ai = db_.code("trigman_ai_truce").address, *fn_user = db_.code("trigman_user_truce").address;
    void *fn_flee = db_.code("trigman_flee").address;
    g.table_own = (const u32 *)db_.code("trigman_scores_own").address;
    g.table_enemy = (const u32 *)db_.code("trigman_scores_enemy").address;
    bool known = tm && readable(tm, g.size) && vt.address && (u8 *)tm->vtbl == vt.address && evaluate.address && end.address &&
                 fn_ai && fn_user && fn_flee && db_.has_field("trig.slot_ai_truce") && db_.has_field("trig.slot_user_truce") &&
                 db_.has_field("trig.slot_flee");
    if (known) {
        g.tm = tm;                                 // (sides() reads through it)
        known = sides() != nullptr;
        g.tm = nullptr;
        if (!known) { search_.not_yet("endgame: the two sides' numbers"); return; }     // (the battle is still being built)
    }
    search_.end();
    if (!known) {
        FL_WARN("endgame: the trigger manager is not known in this build (%s) - each game ends its own battle", unknown_reason(fields, tm, vt).c_str());
        return;
    }
    void **v = tm->vtbl;
    Feature f("endgame", hooks_);
    f.vtable("trigman_ai_truce", v, (int)db_.field("trig.slot_ai_truce"), fn_ai, (void *)ai_truce_hook, (void **)&g.ai_truce)
        .vtable("trigman_user_truce", v, (int)db_.field("trig.slot_user_truce"), fn_user, (void *)user_truce_hook, (void **)&g.user_truce)
        .vtable("trigman_flee", v, (int)db_.field("trig.slot_flee"), fn_flee, (void *)flee_hook, (void **)&g.flee)
        .detour("trigman_evaluate", evaluate, (void *)end_battle_hook, (void **)&g.end_battle)
        .detour("trigman_end", end, (void *)end_phase_hook, (void **)&g.end_phase);
    if (sums.address) f.detour("trigman_sums", sums, (void *)recalc_hook, (void **)&g.recalc);
    if (!f.commit()) {
        FL_WARN("endgame: could not be hooked - each game ends its own battle");
        return;
    }
    g.tm = tm;
    if (!sums.address) FL_WARN("endgame: the sides' adding-up is not mapped here - each game counts the other side's force itself");
    FL_INFO("endgame: withdrawing, a ceasefire and the end of the battle are shared between the games");
}

// ---------------------------------------------------------------- IEndgame
bool EngineEndgame::ready() { return g.tm && sides(); }
u32 EngineEndgame::side(int which) { return g.tm ? side_code(which) : 0; }
bool EngineEndgame::fled(u32 side) { return g.tm && is_fled(side_index(side)); }
float EngineEndgame::countdown() { return g.tm ? countdown_ref() : -1; }
bool EngineEndgame::truce(u32 side)
{
    int i = g.tm ? side_index(side) : -1;
    return i >= 0 && (mask() >> i & 1);
}
bool EngineEndgame::numbers(u32 side, SideNumbers &out)
{
    int i = g.tm ? side_index(side) : -1;
    char *s = i >= 0 ? sides() : nullptr;
    if (!s) return false;
    out.side = side;
    memcpy(out.begin, s + i * kSdRec + kSdBegin, 16);
    memcpy(out.end, s + i * kSdRec + kSdEnd, 16);
    for (int k = 0; k < 4; k++)
        if (!std::isfinite(out.begin[k]) || !std::isfinite(out.end[k])) return false;
    return true;
}
bool EngineEndgame::over() { return g.tm && tmc()[g.done]; }

void EngineEndgame::flee(u32 side, float seconds)
{
    if (!g.tm || side_index(side) < 0) return;
    g.applying = true;
    g.flee(g.tm, side);
    g.applying = false;
    if (seconds > 0) countdown_ref() = seconds;
}

void EngineEndgame::set_truce(u32 side, bool want)
{
    int i = g.tm ? side_index(side) : -1;
    if (i < 0) return;
    g.applying = true;
    if (i == 0) g.user_truce(g.tm, want);
    else {
        *(float *)(tmc() + g.cooldown) = 0;        // (the engine listens to the computer's side once in five minutes)
        g.ai_truce(g.tm, side, want);
    }
    g.applying = false;
}

void EngineEndgame::shorten(float seconds)
{
    if (g.tm && tmc()[g.truce_countdown] && countdown_ref() > seconds) countdown_ref() = seconds;
}

void EngineEndgame::use_numbers(const SideNumbers &n) { g.peer[n.side] = n; }
void EngineEndgame::forget_numbers() { g.peer.clear(); }

void EngineEndgame::end_now(const EndOver &host)
{
    if (!g.tm || tmc()[g.done]) return;
    char *t = tmc();
    // what the host knew: who left the battle, the trigger that ended it, the numbers its result was made from
    for (int i = 0; i < 2; i++) {
        bool left = false;
        for (u32 f : host.fled) left = left || f == side_code(i);
        set_fled(i, left);
    }
    *(u32 *)(t + g.trig_side) = host.trigger_side;
    t[g.trig_flag] = host.trigger_flag;
    int found = 0;
    for (const SideNumbers &n : host.sides) {
        int i = side_index(n.side);
        if (i >= 0) { g.final_[i] = n; found |= 1 << i; }
    }
    g.have_final = found == 3;
    countdown_ref() = -1;
    t[g.truce_countdown] = 0;
    g.end_battle(g.tm, 0, 0);                      // (the original: the verdict passes end_phase_hook on its way)
}

}  // namespace fl
