// Orders: what a joining player commands travels to the host, whose game is the only one that decides what units do.
//
// Three engine paths give orders (MiusPlayer orders.cpp, found in IDA):
//   Issue           i_formation slot 16 - every do_ord_* button, path, placement order, the "reverse" order
//                   issue(formation, record[48], units, settings[20], queue, arg)
//   Aim orders      i_formation slots 21-24 - sector or turn, clear sectors, ground target, clear ground targets
//   Support call    i_divisions' fire mission - off-map artillery and aircraft for a squad
//
// MiusPlayer packed these into its 220-byte ShotRec as kinds 11, 12 (more units), 15 and 21, split long unit lists
// over several records and joined them again on the host. Here one Order is one message of its own size (a squad's
// unit ids are delta-coded: about a byte each), and the host answers every order with an OrderResult.
#pragma once
#include "../net/serialize.h"
#include <cmath>
#include <vector>

namespace fl {

enum class OrderKind : u8 { Issue = 0, Sector = 1, ClearSectors = 2, GroundTarget = 3, ClearGroundTargets = 4, Support = 5, Count };
const char *order_kind_name(OrderKind k);
// the order record's own kind (record +0x28): "move", "defence", ... (MiusPlayer's table)
const char *issue_kind_name(u32 k);
static const u32 kIssueKinds = 40;

struct IssueData {
    u8 record[48] = {};          // three vec4 (places, directions), the order's kind at +0x28
    u8 unit_words = 0;           // bit w: the record's 8-byte word w named a unit; it travels as that unit's key
    bool has_settings = false;
    u8 settings[20] = {};        // the formation's copy of the interface's order preset
    bool queue = false;          // after the units' current orders (waypoints), not instead of them
    bool reverse = false;        // the interface's "reverse" order: units are put into reverse first
    i32 arg = -1;
    u32 local_id = 0;            // the order's id in the sender's game (for logs)

    u32 kind() const { u32 k; memcpy(&k, record + 0x28, 4); return k; }
};

struct AimData {
    float point[4] = {};         // ground target
    float vec[4] = {};           // sector direction / ground target line
    float angle = 0;             // sector width, radians
    i32 tag = -1;
};

struct SupportData {
    u32 squad = 0, mission_kind = 0, rounds = 0;
    u64 flags = 0;
    float strip[8] = {};         // the squad's target strip: two vec4
    u32 target_u32 = 0;
    u8 target_byte = 0;
    float arg = 0;
};

struct Order {
    u32 serial = 0;
    OrderKind kind = OrderKind::Issue;
    std::vector<EntityKey> units;
    IssueData issue;
    AimData aim;
    SupportData support;

    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(serial));
        u32 k = (u32)kind;
        FL_SER(s.uint(k, 0, (u32)OrderKind::Count - 1));
        if (S::reading) kind = (OrderKind)k;
        // units: kind (2 bits) and the id as a zigzag delta from the previous one - a squad's ids are neighbours
        u32 n = (u32)units.size();
        FL_SER(s.uint(n, 0, 4096));
        if (S::reading) units.resize(n);
        u32 prev = 0;
        for (auto &key : units) {
            u32 ukind = key_kind(key), id = key_id(key);
            FL_SER(s.uint(ukind, 0, 3));
            i32 delta = (i32)(id - prev);
            u32 zz = S::writing ? ((u32)delta << 1) ^ (u32)(delta >> 31) : 0;
            FL_SER(s.varuint(zz));
            if (S::reading) {
                delta = (i32)(zz >> 1) ^ -(i32)(zz & 1);
                id = prev + (u32)delta;
                key = make_key(ukind, id);
            }
            prev = id;
        }
        switch (kind) {
        case OrderKind::Issue:
            FL_SER(s.bytes(issue.record, sizeof issue.record));
            FL_SER(s.uint(issue.unit_words, 0, 63));
            FL_SER(s.boolean(issue.has_settings));
            if (issue.has_settings) FL_SER(s.bytes(issue.settings, sizeof issue.settings));
            FL_SER(s.boolean(issue.queue));
            FL_SER(s.boolean(issue.reverse));
            FL_SER(s.sint(issue.arg, -1, 0x3fffffff));
            FL_SER(s.u32_(issue.local_id));
            break;
        case OrderKind::Sector:
            FL_SER(serialize_floats(s, aim.vec, 4));
            FL_SER(s.f32(aim.angle));
            break;
        case OrderKind::GroundTarget:
            FL_SER(serialize_floats(s, aim.point, 4));
            FL_SER(serialize_floats(s, aim.vec, 4));
            FL_SER(s.sint(aim.tag, -1, 0x3fffffff));
            break;
        case OrderKind::Support:
            FL_SER(s.u32_(support.squad));
            FL_SER(s.u32_(support.mission_kind));
            FL_SER(s.u32_(support.rounds));
            FL_SER(s.u64_(support.flags));
            FL_SER(serialize_floats(s, support.strip, 8));
            FL_SER(s.u32_(support.target_u32));
            FL_SER(s.uint(support.target_byte, 0, 255));
            {
                u32 raw;                           // (what it means is not known: passed on bit for bit)
                memcpy(&raw, &support.arg, 4);
                FL_SER(s.u32_(raw));
                memcpy(&support.arg, &raw, 4);
            }
            break;
        default:
            break;
        }
        return true;
    }

private:
    template <class S> static bool serialize_floats(S &s, float *f, int n)
    {
        for (int i = 0; i < n; i++) FL_SER(s.f32(f[i]));      // f32() refuses NaN and infinities on reading
        return true;
    }
};

enum class OrderRefusal : u8 { None = 0, Malformed, TooMany, NotYourUnits, NoSuchUnits, NotPossibleHere, NotInBattle };
const char *order_refusal_text(OrderRefusal r);

struct OrderResultMsg {
    u32 serial = 0;
    OrderRefusal refused = OrderRefusal::None;
    u16 units_done = 0;          // how many of the order's units were given it
    u16 units_refused = 0;       // named but not the sender's (or not in the host's game)
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(serial));
        u32 r = (u32)refused;
        FL_SER(s.uint(r, 0, 15));
        if (S::reading) refused = (OrderRefusal)r;
        FL_SER(s.uint(units_done, 0, 4096));
        FL_SER(s.uint(units_refused, 0, 4096));
        return true;
    }
};

// Carries out an order in this game (the host's engine). The units have been checked: they are the sender's.
class IOrderExecutor {
public:
    virtual ~IOrderExecutor() {}
    struct Outcome {
        bool ok = false;
        u16 units_done = 0;
        OrderRefusal why = OrderRefusal::None;
    };
    virtual Outcome execute(const Order &order, const std::vector<EntityKey> &units) = 0;
};

}  // namespace fl
