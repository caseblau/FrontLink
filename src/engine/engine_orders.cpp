#include "engine_orders.h"
#include "engine_commander.h"
#include "../core/clock.h"
#include "../core/log.h"
#include "../sim/session.h"
#include "../sim/systems/order_system.h"
#include "../sim/unit_log.h"
#include <intrin.h>
#include <cstdio>
#include <cstring>
#include <string>

#pragma intrinsic(_ReturnAddress)

namespace fl {

using engine::EngList;
using engine::Object;
using engine::readable;

// The engine's signatures (MiusPlayer orders.cpp; the same in all four known builds):
//   slot 16  issue(formation, record[48], units, settings[20] or null, queue, arg) -> order id, -1 none
//   slot 21  sector(formation, vec4 *drag, float angle, units) - a turn when the angle is < 10 degrees or the drag < 50 m
//   slot 22  clear sectors(formation, units)
//   slot 23  ground target(formation, vec4 *point, vec4 *line, units, int tag)
//   slot 24  clear ground targets(formation, units)
//   fire mission(divisions, squad, flags, kind, rounds, float) -> mission id, -1 none
typedef u32 (*IssueFn)(char *, char *, EngList *, char *, char, int);
typedef u64 (*SectorFn)(char *, const float *, float, EngList *);
typedef u64 (*ClearFn)(char *, EngList *);
typedef void (*GroundFn)(char *, const float *, const float *, EngList *, int);
typedef u32 (*FireMissionFn)(char *, u32, u64, u32, u32, float);
typedef char *(*SquadLookupFn)(char *, u32);
typedef void (*ReverseFn)(Object *, char);

static const int kAimFirstSlot = 21;
static EngineOrders *g_self;
static IssueFn g_issue;
static void *g_aim[4];
static FireMissionFn g_fire_mission;

typedef u64 (*SelectFn)(void *, EngList *, u64, u64, u64, char);
static SelectFn g_select;

static bool in_replay() { return Authority::injecting_depth() > 0; }

// ---------------------------------------------------------------- hook entry points
static u32 issue_hook(char *formation, char *record, EngList *units, char *settings, char queue, int arg)
{
    u32 id = g_issue(formation, record, units, settings, queue, arg);
    if (g_self && readable(record, 48)) {
        u32 kind;
        memcpy(&kind, record + 0x28, 4);
        g_self->log_order(_ReturnAddress(), issue_kind_name(kind), (const float *)record, units, queue != 0);
        g_self->tell_crews(_ReturnAddress(), kind, (const float *)record, units);
    }
    if (g_self && !in_replay()) {
        g_self->note_formation(formation);
        g_self->count_engine_order(_ReturnAddress(), units);
        g_self->issue_given(_ReturnAddress(), record, units, settings, queue, arg, id);
    }
    return id;
}

static u64 sector_hook(char *f, const float *vec, float angle, EngList *units)
{
    u64 r = ((SectorFn)g_aim[0])(f, vec, angle, units);
    if (g_self) g_self->log_order(_ReturnAddress(), "sector", vec, units, false);
    if (g_self && !in_replay()) { g_self->note_formation(f); g_self->aim_given(OrderKind::Sector, _ReturnAddress(), nullptr, vec, angle, units, -1); }
    return r;
}

static u64 clear_sectors_hook(char *f, EngList *units)
{
    u64 r = ((ClearFn)g_aim[1])(f, units);
    if (g_self) g_self->log_order(_ReturnAddress(), "clear sectors", nullptr, units, false);
    if (g_self && !in_replay()) { g_self->note_formation(f); g_self->aim_given(OrderKind::ClearSectors, _ReturnAddress(), nullptr, nullptr, 0, units, -1); }
    return r;
}

static void ground_target_hook(char *f, const float *point, const float *vec, EngList *units, int tag)
{
    ((GroundFn)g_aim[2])(f, point, vec, units, tag);
    if (g_self) g_self->log_order(_ReturnAddress(), "ground target", point, units, false);
    if (g_self && !in_replay()) { g_self->note_formation(f); g_self->aim_given(OrderKind::GroundTarget, _ReturnAddress(), point, vec, 0, units, tag); }
}

static u64 clear_ground_hook(char *f, EngList *units)
{
    u64 r = ((ClearFn)g_aim[3])(f, units);
    if (g_self) g_self->log_order(_ReturnAddress(), "clear ground targets", nullptr, units, false);
    if (g_self && !in_replay()) { g_self->note_formation(f); g_self->aim_given(OrderKind::ClearGroundTargets, _ReturnAddress(), nullptr, nullptr, 0, units, -1); }
    return r;
}

static u32 fire_mission_hook(char *div, u32 squad, u64 flags, u32 kind, u32 rounds, float arg)
{
    u32 id = g_fire_mission(div, squad, flags, kind, rounds, arg);
    if (g_self && !in_replay()) g_self->support_given(_ReturnAddress(), div, squad, flags, kind, rounds, arg);
    return id;
}

static u64 select_hook(void *interf, EngList *units, u64 a, u64 b, u64 c, char d)
{
    if (g_self) g_self->own_only(units);
    return g_select(interf, units, a, b, c, d);
}

// ---------------------------------------------------------------- setup
EngineOrders::EngineOrders(const GameDb &db, EngineWorld &world, HookManager &hooks) : db_(db), world_(world), hooks_(hooks)
{
    g_self = this;
    interf_ = db_.module("adv_interf.codelib");
    engine::module_range(interf_, interf_size_);
    CodeSite rr = db_.code("interf_reverse_return");
    reverse_return_ = rr.address;
    if (!reverse_return_) FL_WARN("orders: the interface's reverse order is not known here (%s) - it travels as a plain move", rr.problem.c_str());
}

EngineOrders::~EngineOrders()
{
    if (g_self == this) g_self = nullptr;
}

void EngineOrders::bind(Session *session, OrderSystem *orders)
{
    session_ = session;
    orders_ = orders;
    if (orders_) orders_->set_executor(this);
}

void EngineOrders::update()
{
    if (issue_ == State::NotTried) install_issue();
    if (!world_.objman()) return;
    if (aim_ == State::NotTried) install_aim();
    if (support_ == State::NotTried) install_support();
    const double now = now_seconds();
    if (now < next_engine_report_) return;
    next_engine_report_ = now + 10;
    std::map<const void *, u32> given;
    {
        std::lock_guard<std::mutex> lock(engine_orders_mutex_);
        given.swap(engine_orders_);
    }
    if (given.empty()) return;
    const u8 *adv = db_.module("adv_game.codelib");
    u32 n = 0;
    std::string from;
    int listed = 0;
    for (auto &kv : given) {
        n += kv.second;
        if (listed++ >= 4) continue;
        char t[48];
        snprintf(t, sizeof t, "%s%llx x%u", from.empty() ? "" : ", ", (unsigned long long)((const u8 *)kv.first - adv), kv.second);
        from += t;
    }
    FL_INFO("orders: 10 s: the game itself gave another player's units %u orders (adv_game+%s)", n, from.c_str());
}

void EngineOrders::count_engine_order(void *ret, EngList *units)
{
    if (!session_ || !session_->is_host() || !session_->authority().versus || from_interface(ret)) return;
    if (!readable(units, sizeof *units) || !units->count || !readable(units->data, sizeof(Object *))) return;
    EntityKey k;
    const u32 side = world_.object_key(units->data[0], k) ? world_.unit_side(k) : 0;
    if (!side || side == world_.user_side()) return;
    std::lock_guard<std::mutex> lock(engine_orders_mutex_);
    if (engine_orders_.size() < 64 || engine_orders_.count(ret)) engine_orders_[ret]++;
}

// (on the game's threads: units by their names, no index)
void EngineOrders::log_order(void *ret, const char *what, const float *to, EngList *units, bool queue)
{
    if (!readable(units, sizeof *units) || !units->count || units->count > 4096 || !readable(units->data, units->count * sizeof(Object *))) return;
    u32 left_out = 0;
    {
        std::lock_guard<std::mutex> lock(engine_orders_mutex_);
        const double now = now_seconds();
        if (now - orders_second_ >= 1) {
            left_out = orders_not_logged_;
            orders_second_ = now;
            orders_logged_ = orders_not_logged_ = 0;
        }
        if (orders_logged_ >= 40) { orders_not_logged_++; return; }
        orders_logged_++;
    }
    if (left_out) FL_DEBUG("order: %u more in a second, not listed", left_out);
    std::vector<EntityKey> keys;
    EntityKey k;
    for (u32 i = 0; i < units->count; i++) if (world_.object_key(units->data[i], k)) keys.push_back(k);
    if (keys.empty()) return;
    char who[64], place[64] = "";
    const u8 *adv = db_.module("adv_game.codelib");
    size_t adv_size = 0;
    engine::module_range(adv, adv_size);
    const u8 *from = (const u8 *)ret;
    if (in_replay()) snprintf(who, sizeof who, "another player's, carried out here");
    else if (from_interface(ret)) snprintf(who, sizeof who, "this player's");
    else if (adv && from >= adv && from < adv + adv_size) snprintf(who, sizeof who, "the game's own (adv_game+%llx)", (unsigned long long)(from - adv));
    else snprintf(who, sizeof who, "the game's own");
    if (to && readable(to, 16)) snprintf(place, sizeof place, " at %.0f,%.0f", to[0], to[2]);
    const u32 side = world_.unit_side(keys[0]);
    FL_DEBUG("order: %s%s%s, %s, %s: %s", what, queue ? " (after the others)" : "", place, who, side ? side_name(side) : "?", units_text(keys).c_str());
}

void EngineOrders::tell_crews(void *ret, u32 kind, const float *to, EngList *units)
{
    if (!readable(units, sizeof *units) || !units->count || units->count > 4096 || !readable(units->data, units->count * sizeof(Object *))) return;
    std::vector<EntityKey> keys;
    EntityKey k;
    for (u32 i = 0; i < units->count; i++) if (world_.object_key(units->data[i], k)) keys.push_back(k);
    if (!keys.empty()) EngineCommander::crews_ordered(kind, to[0], to[2], keys, in_replay() || from_interface(ret));
}

void EngineOrders::install_issue()
{
    issue_ = State::Off;
    if (!interf_) { FL_WARN("orders: adv_interf is not this build's - orders stay in each game"); return; }
    if (Feature("orders", hooks_).detour("formation_issue", db_.code("formation_issue"), (void *)issue_hook, (void **)&g_issue).commit())
        issue_ = State::On;
    if (Feature("selection", hooks_).detour("interf_set_selection", db_.code("interf_set_selection"), (void *)select_hook, (void **)&g_select).commit())
        FL_INFO("orders: in versus only this player's own units can be selected");
    else FL_WARN("orders: the interface's selection is not known in this build - in versus the other player's units can be selected");
}

// The stock game selects whatever is under the box and shows its state. In versus that would be the other player's units,
// their plans and ammunition. A unit whose side is not known stays in the list.
void EngineOrders::own_only(EngList *units)
{
    if (!session_ || !readable(units, sizeof *units)) return;
    const Authority &auth = session_->authority();
    if (!auth.versus || auth.phase == Phase::Over || !auth.side_of_unit) return;
    auto mine = auth.side_of_slot.find(auth.local_slot);
    if (mine == auth.side_of_slot.end() || !mine->second) return;
    const u32 n = units->count;
    if (!n || n > 4096 || !readable(units->data, (size_t)n * sizeof(Object *))) return;
    u32 kept = 0;
    for (u32 i = 0; i < n; i++) {
        EntityKey k;
        u32 side = world_.key_of(units->data[i], k) ? auth.side_of_unit(k) : 0;
        if (!side || side == mine->second) units->data[kept++] = units->data[i];
    }
    if (kept != n) units->count = kept;
}

char *EngineOrders::formation()
{
    if (!formation_) formation_ = (char *)engine::find_object(world_.objman(), "i_formation", "formation");
    return formation_;
}

void EngineOrders::install_aim()
{
    char *f = formation();
    if (!f) return;                                         // not made yet: tried again next frame
    aim_ = State::Off;
    void **vt = *(void ***)f;
    static const char *const sites[4] = { "formation_sector", "formation_clear_sectors", "formation_ground_target", "formation_clear_ground_targets" };
    void *hooks[4] = { (void *)sector_hook, (void *)clear_sectors_hook, (void *)ground_target_hook, (void *)clear_ground_hook };
    Feature aim("aim orders", hooks_);
    for (int i = 0; i < 4; i++) {
        CodeSite site = db_.code(sites[i]);       // the function the slot must hold in this build
        aim.vtable(sites[i], vt, kAimFirstSlot + i, site.address, hooks[i], &g_aim[i]);
    }
    if (aim.commit()) aim_ = State::On;
}

void EngineOrders::install_support()
{
    if (!db_.has_field("divisions.fire_mission_slot")) { support_ = State::Off; return; }
    char *div = (char *)engine::find_object(world_.objman(), "i_divisions", "divisions");
    if (!div) return;
    support_ = State::Off;
    divisions_ = div;
    void **vt = *(void ***)div;
    int slot = (int)db_.field("divisions.fire_mission_slot");
    CodeSite site = db_.code("divisions_fire_mission");
    if (Feature("support", hooks_)
            .vtable("divisions_fire_mission", vt, slot, site.address, (void *)fire_mission_hook, (void **)&g_fire_mission,
                    db_.module("adv_game.codelib"))
            .commit())
        support_ = State::On;
}

// ---------------------------------------------------------------- joining game: the player's orders to the host
bool EngineOrders::from_interface(void *ret, bool *reverse) const
{
    const u8 *a = (const u8 *)ret;
    if (!interf_ || a < interf_ || a >= interf_ + interf_size_) return false;
    if (reverse) *reverse = reverse_return_ && a == reverse_return_;
    return true;
}

bool EngineOrders::keys_of(EngList *units, std::vector<EntityKey> &out)
{
    out.clear();
    if (!units || !readable(units, sizeof(EngList)) || !units->count || units->count > 4096 ||
        !readable(units->data, units->count * sizeof(void *)))
        return false;
    for (u32 i = 0; i < units->count; i++) {
        EntityKey k;
        if (world_.key_of(units->data[i], k)) out.push_back(k);
    }
    return !out.empty();
}

void EngineOrders::issue_given(void *ret, const char *record, EngList *units, const char *settings, char queue, int arg, u32 id)
{
    bool reverse = false;
    if (!session_ || !orders_ || !session_->is_client() || !from_interface(ret, &reverse) || !readable(record, 48)) return;
    Order o;
    o.kind = OrderKind::Issue;
    if (!keys_of(units, o.units)) return;
    memcpy(o.issue.record, record, 48);
    for (int w = 0; w < 6; w++) {                // a unit named in the record travels as its key
        void *p;
        memcpy(&p, o.issue.record + w * 8, 8);
        EntityKey k;
        if (world_.key_of(p, k)) {
            memcpy(o.issue.record + w * 8, &k, 8);
            o.issue.unit_words |= (u8)(1u << w);
        }
    }
    if (settings && readable(settings, 20)) {
        o.issue.has_settings = true;
        memcpy(o.issue.settings, settings, 20);
    }
    o.issue.queue = queue != 0;
    o.issue.reverse = reverse;
    o.issue.arg = arg;
    o.issue.local_id = id;
    orders_->submit(*session_, std::move(o));
}

void EngineOrders::aim_given(OrderKind kind, void *ret, const float *point, const float *vec, float angle, EngList *units, int tag)
{
    if (!session_ || !orders_ || !session_->is_client() || !from_interface(ret)) return;
    Order o;
    o.kind = kind;
    if (!keys_of(units, o.units)) return;
    if (point && readable(point, 16)) memcpy(o.aim.point, point, 16);
    if (vec && readable(vec, 16)) memcpy(o.aim.vec, vec, 16);
    o.aim.angle = angle;
    o.aim.tag = tag;
    orders_->submit(*session_, std::move(o));
}

char *EngineOrders::squad_record(u32 squad)
{
    if (!divisions_ || !db_.has_field("divisions.squad_lookup_slot") || !db_.has_field("squad.size")) return nullptr;
    void **vt = *(void ***)divisions_;
    char *sq = ((SquadLookupFn)vt[db_.field("divisions.squad_lookup_slot")])(divisions_, squad);
    return readable(sq, db_.field("squad.size")) ? sq : nullptr;
}

void EngineOrders::support_given(void *ret, char *divisions, u32 squad, u64 flags, u32 kind, u32 rounds, float arg)
{
    divisions_ = divisions;
    if (!session_ || !orders_ || !session_->is_client() || !from_interface(ret)) return;
    char *sq = squad_record(squad);
    if (!sq) return;
    Order o;
    o.kind = OrderKind::Support;
    o.support.squad = squad;
    o.support.mission_kind = kind;
    o.support.rounds = rounds;
    o.support.flags = flags;
    o.support.arg = arg;
    memcpy(o.support.strip, sq + db_.field("squad.strip"), 32);
    memcpy(&o.support.target_u32, sq + db_.field("squad.target_u32"), 4);
    o.support.target_byte = (u8)sq[db_.field("squad.target_byte")];
    orders_->submit(*session_, std::move(o));
}

// ---------------------------------------------------------------- host: carry out another player's order
IOrderExecutor::Outcome EngineOrders::execute(const Order &order, const std::vector<EntityKey> &keys)
{
    Outcome out;
    out.why = OrderRefusal::NotPossibleHere;
    std::vector<Object *> units;
    for (EntityKey k : keys)
        if (Object *o = world_.object_of(k)) units.push_back(o);
    if (order.kind != OrderKind::Support && units.empty()) {
        out.why = OrderRefusal::NoSuchUnits;
        return out;
    }
    EngList list = { units.data(), 0, (u32)units.size(), (u32)units.size(), 0 };

    switch (order.kind) {
    case OrderKind::Issue: {
        char *f = formation();
        if (!g_issue || !f) return out;
        alignas(16) char rec[48];
        memcpy(rec, order.issue.record, 48);
        for (int w = 0; w < 6; w++) {
            if (!(order.issue.unit_words & (1u << w))) continue;
            EntityKey k;
            memcpy(&k, rec + w * 8, 8);
            Object *o = world_.object_of(k);       // null when the unit is not in this game: the engine takes "none"
            memcpy(rec + w * 8, &o, 8);
        }
        if (order.issue.reverse && db_.has_field("unit.vt_reverse")) {
            size_t slot = db_.field("unit.vt_reverse") / sizeof(void *);
            for (Object *o : units) ((ReverseFn)o->vtbl[slot])(o, 1);
        }
        char settings[20];
        memcpy(settings, order.issue.settings, 20);
        g_issue(f, rec, &list, order.issue.has_settings ? settings : nullptr, order.issue.queue ? 1 : 0, order.issue.arg);
        break;
    }
    case OrderKind::Sector:
    case OrderKind::ClearSectors:
    case OrderKind::GroundTarget:
    case OrderKind::ClearGroundTargets: {
        char *f = formation();
        int i = (int)order.kind - (int)OrderKind::Sector;
        if (!f || !g_aim[i]) return out;
        alignas(16) float point[4], vec[4];
        memcpy(point, order.aim.point, 16);
        memcpy(vec, order.aim.vec, 16);
        if (order.kind == OrderKind::Sector) ((SectorFn)g_aim[0])(f, vec, order.aim.angle, &list);
        else if (order.kind == OrderKind::GroundTarget) ((GroundFn)g_aim[2])(f, point, vec, &list, order.aim.tag);
        else ((ClearFn)g_aim[i])(f, &list);
        break;
    }
    case OrderKind::Support: {
        if (!g_fire_mission) return out;
        char *sq = squad_record(order.support.squad);
        if (!sq) { out.why = OrderRefusal::NoSuchUnits; return out; }
        memcpy(sq + db_.field("squad.strip"), order.support.strip, 32);
        memcpy(sq + db_.field("squad.target_u32"), &order.support.target_u32, 4);
        sq[db_.field("squad.target_byte")] = (char)order.support.target_byte;
        g_fire_mission(divisions_, order.support.squad, order.support.flags, order.support.mission_kind, order.support.rounds, order.support.arg);
        break;
    }
    default:
        return out;
    }
    out.ok = true;
    out.why = OrderRefusal::None;
    out.units_done = (u16)units.size();
    return out;
}

}  // namespace fl
