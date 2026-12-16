#include "order_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <cmath>
#include <cstdio>
#include <set>

namespace fl {

const char *order_kind_name(OrderKind k)
{
    static const char *const names[] = { "order", "sector or turn", "clear sectors", "ground target", "clear ground targets", "off-map support" };
    return (u32)k < sizeof names / sizeof *names ? names[(u32)k] : "?";
}

const char *issue_kind_name(u32 k)
{
    static const char *const kinds[kIssueKinds] = {
        "move", "defence", "targets", "sector", "rotate", "trg_gnd", "stop", "wait", "enter", "leave", "crew", "shot",
        "noshot", "shot_inf", "noshot_inf", "shot_air", "noshot_air", "conceal", "noconceal", "ai_ctrl", "noai_ctrl",
        "buttoned", "unbuttoned", "-", "-", "-", "plc_move", "plc_rotate", "plc_enter", "plc_leave", "plc_intrench",
        "mm_rotate", "mm_reverse", "mm_start_sup_art", "mm_start_sup_air", "mm_cancel_trg", "economy", "noeconomy",
        // (2026: the game's order routine takes 38 and 39 as it takes the pairs before them - the unit setting 0x26 on and off,
        // which its own texts call "the AI maneuver"; the names here are ours)
        "ai_maneuver", "noai_maneuver" };
    return k < kIssueKinds ? kinds[k] : "?";
}

const char *order_refusal_text(OrderRefusal r)
{
    switch (r) {
    case OrderRefusal::None: return "carried out";
    case OrderRefusal::Malformed: return "malformed";
    case OrderRefusal::TooMany: return "too many orders at once";
    case OrderRefusal::NotYourUnits: return "none of its units are yours";
    case OrderRefusal::NoSuchUnits: return "its units are not in the host's battle";
    case OrderRefusal::NotPossibleHere: return "the host's game cannot carry it out";
    case OrderRefusal::NotInBattle: return "not in a battle";
    }
    return "?";
}

// A place in an order: inside the map, with room for the engine's w component. Positions far outside every map, or
// non-finite values (the stream already refuses NaN), never reach the engine.
static bool sane(const float *f, int n)
{
    for (int i = 0; i < n; i++)
        if (!std::isfinite(f[i]) || std::fabs(f[i]) > 100000.0f) return false;
    return true;
}

void OrderSystem::tidy(Order &o)
{
    auto clean = [](float *f) { if (!sane(f, 1)) *f = 0; };
    if (o.kind == OrderKind::Issue) {
        for (int at : { 3, 7, 8, 9 }) {
            if (o.issue.unit_words & (1u << (at / 2))) continue;
            float f;
            memcpy(&f, o.issue.record + at * 4, 4);
            clean(&f);
            memcpy(o.issue.record + at * 4, &f, 4);
        }
    } else if (o.kind == OrderKind::Sector || o.kind == OrderKind::GroundTarget) {
        clean(&o.aim.vec[3]);
        clean(&o.aim.point[3]);
    } else if (o.kind == OrderKind::Support) {
        clean(&o.support.strip[3]);
        clean(&o.support.strip[7]);
    }
}

OrderRefusal OrderSystem::check_form(const Order &o)
{
    if (o.kind >= OrderKind::Count) return OrderRefusal::Malformed;
    if (o.kind != OrderKind::Support && o.units.empty()) return OrderRefusal::Malformed;
    switch (o.kind) {
    case OrderKind::Issue: {
        if (o.issue.kind() >= kIssueKinds) return OrderRefusal::Malformed;
        // words 0-4 hold floats (the kind is in word 5) unless they name a unit
        for (int w = 0; w < 5; w++) {
            if (o.issue.unit_words & (1u << w)) continue;
            float f[2];
            memcpy(f, o.issue.record + w * 8, 8);
            if (!sane(f, 2)) return OrderRefusal::Malformed;
        }
        break;
    }
    case OrderKind::Sector:
        if (!sane(o.aim.vec, 4) || !sane(&o.aim.angle, 1)) return OrderRefusal::Malformed;
        break;
    case OrderKind::GroundTarget:
        if (!sane(o.aim.point, 4) || !sane(o.aim.vec, 4)) return OrderRefusal::Malformed;
        break;
    case OrderKind::Support:
        if (!sane(o.support.strip, 8)) return OrderRefusal::Malformed;
        break;
    default:
        break;
    }
    return OrderRefusal::None;
}

bool OrderSystem::submit(Session &s, Order order)
{
    if (!s.is_client() || !s.connected()) return false;
    // send only the units this player commands (the host checks again; this keeps the AI's and the enemy's out)
    const Authority &auth = s.authority();
    std::vector<EntityKey> mine;
    for (EntityKey k : order.units) if (auth.commands(auth.local_slot, k)) mine.push_back(k);
    if (order.kind != OrderKind::Support && mine.empty()) return false;
    order.units.swap(mine);
    order.serial = ++next_serial_;
    tidy(order);
    OrderRefusal form = check_form(order);
    if (form != OrderRefusal::None) {
        stats_.refused_here++;
        FL_WARN("orders: not sent - %s is %s", order_kind_name(order.kind), order_refusal_text(form));
        return false;
    }
    if (!s.send_msg(kHostSlot, CH_EVENTS, MSG_ORDER, order)) {
        FL_WARN("orders: %s could not be sent", order_kind_name(order.kind));
        return false;
    }
    stats_.sent++;
    FL_DEBUG("orders: %s%s%s for %zu units sent (serial %u)", order_kind_name(order.kind), order.kind == OrderKind::Issue ? " " : "",
             order.kind == OrderKind::Issue ? issue_kind_name(order.issue.kind()) : "", order.units.size(), order.serial);
    return true;
}

bool OrderSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type == MSG_ORDER) {
        if (!s.is_host()) return true;              // orders go to the host only
        Order o;
        if (!decode(m.data, o)) {
            OrderResultMsg r;
            r.refused = OrderRefusal::Malformed;
            s.send_msg(from, CH_EVENTS, MSG_ORDER_RESULT, r);
            stats_.refused++;
            return true;
        }
        handle(s, from, o);
        return true;
    }
    if (m.type == MSG_ORDER_RESULT) {
        OrderResultMsg r;
        if (!s.is_client() || !decode(m.data, r)) return true;
        stats_.results++;
        if (r.refused != OrderRefusal::None)
            FL_WARN("orders: the host refused order %u: %s", r.serial, order_refusal_text(r.refused));
        else if (r.units_refused)
            FL_INFO("orders: order %u carried out for %u units, %u left out", r.serial, r.units_done, r.units_refused);
        if (on_result) on_result(r);
        return true;
    }
    return false;
}

void OrderSystem::handle(Session &s, int from, Order &o)
{
    OrderResultMsg r;
    r.serial = o.serial;
    auto refuse = [&](OrderRefusal why) {
        r.refused = why;
        stats_.refused++;
        s.send_msg(from, CH_EVENTS, MSG_ORDER_RESULT, r);
        FL_INFO("orders: %s from player %d refused: %s", order_kind_name(o.kind), from, order_refusal_text(why));
    };

    // 1. flood control: a token bucket per player
    Bucket &b = buckets_[from];
    double now = s.now();
    if (b.last < 0) b.tokens = burst;
    else b.tokens = (std::min)(burst, b.tokens + (now - b.last) * rate);
    b.last = now;
    if (b.tokens < 1) return refuse(OrderRefusal::TooMany);
    b.tokens -= 1;

    // 2. form, then 3. whose units
    tidy(o);
    OrderRefusal form = check_form(o);
    if (form != OrderRefusal::None) return refuse(form);
    Phase ph = s.authority().phase;
    if (ph == Phase::Menu || ph == Phase::Over) return refuse(OrderRefusal::NotInBattle);
    const Authority &auth = s.authority();
    std::vector<EntityKey> allowed;
    for (EntityKey k : o.units) {
        if (auth.commands(from, k)) allowed.push_back(k);
        else stats_.units_not_theirs++;
    }
    r.units_refused = (u16)(o.units.size() - allowed.size());
    if (o.kind == OrderKind::Support) {
        // a support call names a squad: it has to be one of the sender's (any of its up to 32 members will tell)
        bool his = false;
        IWorld *w = s.world();
        Transform t;
        for (u32 kind = ENTITY_VEHICLE; kind <= ENTITY_SOLDIER && !his; kind++)
            for (u32 i = 0; i < 32 && !his; i++) {
                EntityKey k = make_key(kind, (o.support.squad & 0x7fffffe0u) | i);
                his = auth.commands(from, k) && (!w || w->read_transform(k, t));
            }
        if (!his) return refuse(OrderRefusal::NotYourUnits);
    } else if (allowed.empty()) {
        return refuse(OrderRefusal::NotYourUnits);
    }

    // 4. carry it out through the engine's own routine; the hooks see a replay and let it through
    if (!executor_) return refuse(OrderRefusal::NotPossibleHere);
    IOrderExecutor::Outcome out;
    {
        Authority::Injecting replaying;
        out = executor_->execute(o, allowed);
    }
    if (!out.ok) return refuse(out.why != OrderRefusal::None ? out.why : OrderRefusal::NotPossibleHere);
    r.units_done = out.units_done;
    r.units_refused = (u16)(o.units.size() > out.units_done ? o.units.size() - out.units_done : 0);
    stats_.carried_out++;
    s.send_msg(from, CH_EVENTS, MSG_ORDER_RESULT, r);
    // (which squads: to tell, in a report, a man who left his gun by order from one who left it by himself)
    std::set<u32> squads;
    for (EntityKey k : allowed) squads.insert(key_id(k) & ~31u);
    std::string list;
    u32 n = 0;
    for (u32 id : squads) {
        if (n++ == 12) { list += " ..."; break; }
        char t[16];
        sprintf_s(t, " %x", id);
        list += t;
    }
    FL_INFO("orders: %s%s%s from player %d carried out for %u units (serial %u), squads%s", order_kind_name(o.kind), o.kind == OrderKind::Issue ? " " : "",
            o.kind == OrderKind::Issue ? issue_kind_name(o.issue.kind()) : "", from, out.units_done, o.serial, list.c_str());
}

}  // namespace fl
