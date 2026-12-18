#include "engine_world.h"
#include "../core/log.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace fl {

using engine::Object;

bool EngineWorld::attach(engine::ObjMan *om)
{
    om_ = om;
    const char *required[] = { "unit.rot", "unit.inv", "unit.pos", "unit.lin", "unit.ang", "objman.objects", "objman.count" };
    for (const char *f : required)
        if (!db_.has_field(f)) {
            FL_WARN("world: layout '%s' lacks %s - unit sync stays off", db_.layout_name().c_str(), f);
            return ready_ = false;
        }
    off_rot_ = db_.field("unit.rot");
    off_inv_ = db_.field("unit.inv");
    off_pos_ = db_.field("unit.pos");
    off_lin_ = db_.field("unit.lin");
    off_ang_ = db_.field("unit.ang");
    off_objects_ = db_.field("objman.objects");
    off_count_ = db_.field("objman.count");
    // descriptions (shots, hits): optional - what needs them stays off without
    if (db_.has_field("objman.slot_desc_id") && db_.has_field("objman.slot_desc_ptr")) {
        slot_desc_id_ = (int)db_.field("objman.slot_desc_id");
        slot_desc_ptr_ = (int)db_.field("objman.slot_desc_ptr");
    }
    off_desc_rows_ = db_.has_field("objman.desc_rows") ? db_.field("objman.desc_rows") : 0;
    off_desc_count_ = db_.has_field("objman.desc_count") ? db_.field("objman.desc_count") : 0;
    off_ammo_code_ = db_.has_field("ammo.code") ? db_.field("ammo.code") : 0;
    off_life_ = db_.has_field("human.life") ? db_.field("human.life") : 0;
    off_parts_ = db_.has_field("unit.parts") ? db_.field("unit.parts") : 0;
    off_parts_count_ = db_.has_field("unit.parts_count") ? db_.field("unit.parts_count") : 0;
    off_places_ = db_.has_field("objman.places") ? db_.field("objman.places") : 0;
    off_places_count_ = db_.has_field("objman.places_count") ? db_.field("objman.places_count") : 0;
    auto opt = [this](const char *name) { return db_.has_field(name) ? db_.field(name) : (size_t)0; };
    off_vehicle_ = opt("human.vehicle");
    off_station_ = opt("human.station");
    off_own_step_ = opt("human.own_step");
    off_steer_ = opt("techn.steer");
    off_wheels_ = opt("techn.wheels");
    wheel_size_ = opt("wheel.size");
    wheel_links_ = opt("wheel.links_on");
    wheel_ground_ = opt("wheel.ground");
    wheel_gone_ = opt("wheel.gone");
    off_tracks_ = opt("techn.tracks");
    track_size_ = opt("track.size");
    track_wheels_ = opt("track.wheels");
    track_thrown_ = opt("track.flags");
    track_run_ = opt("track.run");
    track_total_ = opt("track.total");
    gear_ = off_wheels_ && wheel_size_ && wheel_links_ && wheel_ground_ && off_tracks_ && track_size_ && track_wheels_ && track_thrown_ &&
            track_run_ && track_total_;
    if (!off_vehicle_ || !off_station_) FL_WARN("world: soldiers' seats are not in the layout - seated soldiers are moved as those on foot");
    if (!gear_) FL_WARN("world: wheels and tracks are not in the layout - other games' vehicles glide");
    return ready_ = true;
}

// ---------------------------------------------------------------- for hits
static bool unit_key(Object *o, EntityKey &key);

bool EngineWorld::object_key(const void *p, EntityKey &key) const
{
    if (!p || !om_ || !engine::readable(p, sizeof(Object))) return false;
    Object *o = (Object *)p;
    if (o->objman != om_ || !engine::readable(o->iface, 8) || !engine::readable(o->full, sizeof o->full)) return false;
    if (o->inst && !engine::readable(o->inst, 1)) return false;
    return unit_key(o, key);
}

bool EngineWorld::to_local(const Object *o, float v[3], bool point) const
{
    if (!ready_ || !engine::readable((const char *)o + off_rot_, 48) || !engine::readable((const char *)o + off_pos_, 12)) return false;
    const float *rot = (const float *)((const char *)o + off_rot_), *pos = (const float *)((const char *)o + off_pos_);
    float w[3] = { v[0] - (point ? pos[0] : 0), v[1] - (point ? pos[1] : 0), v[2] - (point ? pos[2] : 0) };
    for (int i = 0; i < 3; i++) v[i] = w[0] * rot[i * 4] + w[1] * rot[i * 4 + 1] + w[2] * rot[i * 4 + 2];
    return true;
}

bool EngineWorld::to_world(const Object *o, float v[3], bool point) const
{
    if (!ready_ || !engine::readable((const char *)o + off_rot_, 48) || !engine::readable((const char *)o + off_pos_, 12)) return false;
    const float *rot = (const float *)((const char *)o + off_rot_), *pos = (const float *)((const char *)o + off_pos_);
    float w[3];
    for (int j = 0; j < 3; j++) w[j] = v[0] * rot[j] + v[1] * rot[4 + j] + v[2] * rot[8 + j] + (point ? pos[j] : 0);
    memcpy(v, w, sizeof w);
    return true;
}

// the part list: records of 0x60 bytes, the scene node's render handle at +0x48
bool EngineWorld::part_handles(const Object *o, const u32 *&first, u32 &count, size_t &stride) const
{
    if (!off_parts_ || !off_parts_count_ || !engine::readable((const char *)o + off_parts_count_, 4)) return false;
    count = *(const u32 *)((const char *)o + off_parts_count_);
    const char *parts = *(const char *const *)((const char *)o + off_parts_);
    stride = 0x60 / 4;
    if (!count) return true;
    if (count > 4096 || engine::readable_span(parts, (size_t)count * 0x60) != (size_t)count * 0x60) return false;
    first = (const u32 *)(parts + 0x48);
    return true;
}

bool EngineWorld::read_condition(EntityKey key, float &out)
{
    if (!off_life_ || key_kind(key) != ENTITY_SOLDIER) return false;
    Object *o = object_of(key);
    if (!o) return false;
    memcpy(&out, (char *)o + off_life_, 4);
    return true;
}

bool EngineWorld::write_condition(EntityKey key, float c)
{
    if (!off_life_ || key_kind(key) != ENTITY_SOLDIER || writes_stopped_) return false;
    Object *o = object_of(key);
    if (!o) return false;
    memcpy((char *)o + off_life_, &c, 4);
    return true;
}

// ---------------------------------------------------------------- descriptions
u32 EngineWorld::desc_id(const void *p)
{
    if (!p || !om_ || slot_desc_id_ < 0) return 0xffffffffu;
    return ((u32(*)(engine::ObjMan *, const void *))om_->vtbl[slot_desc_id_])(om_, p);
}

void *EngineWorld::desc_ptr(u32 id)
{
    if (id == 0xffffffffu || !om_ || slot_desc_ptr_ < 0) return nullptr;
    return ((void *(*)(engine::ObjMan *, u32))om_->vtbl[slot_desc_ptr_])(om_, id);
}

bool EngineWorld::ammo_check(const void *ammo, float two[2], u32 &code)
{
    two[0] = two[1] = 0;
    code = 0;
    if (!off_ammo_code_ || !engine::readable(ammo, off_ammo_code_ + 4)) return false;
    memcpy(two, ammo, 8);
    memcpy(&code, (const char *)ammo + off_ammo_code_, 4);
    return true;
}

static u32 text_hash(const char *s, size_t max)
{
    u32 h = 2166136261u;
    for (size_t i = 0; i < max && s[i]; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
    return h;
}

// What a description is, whatever its address: its first 0x60 bytes, each 8-byte value that points at a name replaced
// by the name's hash, other pointers left out (MiusPlayer xlate.cpp's fingerprint).
static bool contents(const void *p, u64 w[12])
{
    if (engine::readable_span(p, 0x60) < 0x60) return false;
    memcpy(w, p, 0x60);
    for (int i = 0; i < 12; i++) {
        u64 v = w[i];
        size_t span;
        if (v >= 0x10000 && v < 0x800000000000ull && (span = engine::readable_span((void *)v, 64)) >= 16) {
            const unsigned char *s = (const unsigned char *)v;
            int n = 0;
            while (n < 16 && s[n] >= 0x20 && s[n] < 0x7f) n++;
            v = n >= 3 && (n == 16 || !s[n]) ? text_hash((const char *)s, span) : 0;
        }
        w[i] = v;
    }
    return true;
}

static u32 fingerprint(const void *p)
{
    u64 w[12];
    if (!contents(p, w)) return 0;
    u32 h = 2166136261u;
    for (u64 v : w)
        for (int i = 0; i < 8; i++) h = (h ^ (unsigned char)(v >> (i * 8))) * 16777619u;
    return h ? h : 1;
}

u32 EngineWorld::description_count()
{
    if (!om_ || !off_desc_count_) return 0;
    u32 n = *(const u32 *)((const char *)om_ + off_desc_count_);
    return n < 100000 ? n : 0;
}

// the object manager's table: rows of 0x10 bytes, {u32 number, pointer at +8}, sorted by number
const char *EngineWorld::desc_rows(u32 &n)
{
    n = description_count();
    if (!n || !off_desc_rows_) return nullptr;
    const char *rows = *(const char *const *)((const char *)om_ + off_desc_rows_);
    return engine::readable_span(rows, (size_t)n * 0x10) == (size_t)n * 0x10 ? rows : nullptr;
}

bool EngineWorld::description_words(std::vector<DescWords> &out)
{
    out.clear();
    u32 n;
    const char *rows = desc_rows(n);
    if (!rows) return false;
    out.resize(n);
    for (u32 i = 0; i < n; i++) {
        out[i].id = *(const u32 *)(rows + (size_t)i * 0x10);
        u64 w[12];
        if (!contents(*(void *const *)(rows + (size_t)i * 0x10 + 8), w)) continue;
        for (int c = 0; c < kDescPieces; c++) {
            const u32 v = (u32)(w[c / 2] >> (c % 2 * 32));
            if (!v) continue;
            const u16 h = (u16)((v * 0x9e3779b1u) >> 16);
            out[i].w[c] = h ? h : (u16)1;
        }
    }
    return true;
}

void *EngineWorld::ammo_ptr(u32 id, const float two[2], u32 code, bool by_look)
{
    auto same = [&](void *p) {
        float t[2];
        u32 c;
        return p && ammo_check(p, t, c) && !memcmp(t, two, 8) && c == code;
    };
    void *p = desc_ptr(id);
    if (same(p)) return p;
    if (!by_look) return nullptr;
    std::array<u32, 3> want;
    memcpy(want.data(), two, 8);
    want[2] = code;
    if (!want[0] && !want[1]) return nullptr;              // (nothing to know it by)
    u32 n;
    const char *rows = desc_rows(n);
    if (!rows) return nullptr;
    if (n != ammo_by_check_count_) {
        ammo_by_check_.clear();
        ammo_by_check_count_ = n;
        for (u32 i = 0; i < n; i++) {
            void *q = *(void *const *)(rows + (size_t)i * 0x10 + 8);
            float t[2];
            std::array<u32, 3> k;
            if (!ammo_check(q, t, k[2])) continue;
            memcpy(k.data(), t, 8);
            ammo_by_check_.emplace(k, q);
        }
    }
    auto it = ammo_by_check_.find(want);
    if (it == ammo_by_check_.end() || !same(it->second)) return nullptr;
    if (++ammo_found_ == 1 || ammo_found_ % 1000 == 0)
        FL_INFO("world: ammunition found by what it is, its number here being another one's: %llu times", ammo_found_);
    return it->second;
}

bool EngineWorld::descriptions(std::vector<DescEntry> &out)
{
    out.clear();
    u32 n;
    const char *rows = desc_rows(n);
    if (!rows) return false;
    out.reserve(n);
    for (u32 i = 0; i < n; i++) {
        DescEntry e;
        e.id = *(const u32 *)(rows + (size_t)i * 0x10);
        e.fingerprint = fingerprint(*(void *const *)(rows + (size_t)i * 0x10 + 8));
        out.push_back(e);
    }
    return true;
}

// The list a saved state names other objects by (objman.places; not the live array objman.objects): place and a hash of
// each object's full name (MiusPlayer xlate.cpp).
u32 EngineWorld::object_place_count()
{
    if (!om_ || !off_places_ || !off_places_count_) return 0;
    u32 n = *(const u32 *)((const char *)om_ + off_places_count_);
    return n < kMaxDescriptionsHere ? n : 0;
}

bool EngineWorld::object_places(std::vector<DescEntry> &out)
{
    out.clear();
    u32 n = object_place_count();
    if (!n) return false;
    Object *const *list = *(Object *const *const *)((const char *)om_ + off_places_);
    if (engine::readable_span(list, (size_t)n * 8) != (size_t)n * 8) return false;
    out.reserve(n);
    for (u32 i = 0; i < n; i++) {
        if (engine::readable_span(list[i], sizeof(Object)) != sizeof(Object)) continue;
        u32 h = 2166136261u;
        for (size_t k = 0; k < sizeof list[i]->full && list[i]->full[k]; k++) h = (h ^ (unsigned char)list[i]->full[k]) * 16777619u;
        DescEntry e;
        e.id = i;
        e.fingerprint = h ? h : 1;
        out.push_back(e);
    }
    return !out.empty();
}

Object **EngineWorld::objects(u32 &count) const
{
    count = *(u32 *)((char *)om_ + off_count_);
    return *(Object ***)((char *)om_ + off_objects_);
}

// "i_techn:techn_0001a3" -> 0x1a3: the id is the hex number the object's name ends with
static bool unit_key(Object *o, EntityKey &key)
{
    u32 kind;
    if (!strcmp(o->iface, "i_techn")) kind = ENTITY_VEHICLE;
    else if (!strcmp(o->iface, "i_human")) kind = ENTITY_SOLDIER;
    else return false;
    const char *name = o->inst ? o->inst : o->full;
    size_t n = strlen(name), i = n;
    while (i > 0 && isxdigit((unsigned char)name[i - 1])) i--;
    if (i == n) return false;
    key = make_key(kind, (u32)strtoul(name + i, nullptr, 16));
    return true;
}

void EngineWorld::refresh()
{
    if (!ready_ || !om_) return;
    u32 count;
    Object **all = objects(count);
    if (count == indexed_count_ && !units_.empty()) return;
    if (count != indexed_count_) engine::readable_forget();
    units_.clear();
    keys_.clear();
    at_.clear();
    for (u32 i = 0; i < count; i++) {
        EntityKey k;
        if (all[i] && unit_key(all[i], k)) {
            units_[k] = all[i];
            keys_[all[i]] = k;
            at_[k] = i;
        }
    }
    indexed_count_ = count;
}

// The units are read from the game's list when its length changes. A list of the same length is not always the same
// list: should the game let one object go and take another in, the unit's pointer here is that of memory the game has
// given to something else, and a place written through it (48 bytes of turn, 48 of its inverse, the place and speeds)
// lands there. So each use looks whether the list still has the object where it had it, and reads the list again if not.
// (Not known to happen. The two crashes of 2026-12-18 were the game's spotting code reading "1.0, 0.0" - how a unit's
// turn begins - where a pointer belongs; their dumps do not say who wrote it. The line below says so if it does.)
bool EngineWorld::listed(EntityKey key, const Object *o) const
{
    u32 count;
    Object **all = objects(count);
    auto it = at_.find(key);
    return it != at_.end() && it->second < count && all[it->second] == o;
}

bool EngineWorld::relist()
{
    const u32 tick = (u32)GetTickCount();
    if (relisted_ && tick - relisted_tick_ < 50) return false;         // (a list that keeps changing: not read over and over)
    relisted_tick_ = tick;
    relisted_++;
    if (relisted_ == 1 || relisted_ == 10 || relisted_ == 100 || relisted_ == 1000)
        FL_WARN("world: the game's list of objects changed without its length changing - every unit was looked up again (%u times so far)",
                relisted_);
    indexed_count_ = ~0u;
    refresh();
    return true;
}

void EngineWorld::list_units(std::vector<UnitInfo> &out)
{
    refresh();
    out.clear();
    for (auto &u : units_) {
        UnitInfo info;
        info.key = u.first;
        info.side = battle_.side_of(u.first);
        info.seated = key_kind(u.first) == ENTITY_SOLDIER && seated((const char *)u.second);
        out.push_back(info);
    }
}

bool EngineWorld::load_battle(const char *path)
{
    if (!battle_.load(path)) {
        FL_WARN("world: cannot read the battle description %s - unit sides unknown (versus orders are refused)", path);
        return false;
    }
    FL_INFO("world: battle description: this player %s, the other side %s, %zu units", side_name(battle_.user_side),
            side_name(battle_.enemy_side), battle_.units.size());
    by_position_.clear();
    for (auto &u : battle_.units)
        if (key_kind(u.first) == ENTITY_VEHICLE && position_only_model(u.second.model)) by_position_.insert(u.first);
    if (!by_position_.empty()) FL_INFO("world: %zu supply trucks are followed by position only", by_position_.size());
    return true;
}

bool EngineWorld::key_of(const void *p, EntityKey &key)
{
    if (!p || !ready_) return false;
    auto it = keys_.find(p);
    if (it == keys_.end()) {
        refresh();
        it = keys_.find(p);
        if (it == keys_.end()) return false;
    }
    key = it->second;
    return true;
}

Object *EngineWorld::object_of(EntityKey key)
{
    if (!ready_) return nullptr;
    auto it = units_.find(key);
    if (it == units_.end()) {
        refresh();
        it = units_.find(key);
        if (it == units_.end()) return nullptr;
    }
    if (!listed(key, it->second) && relist()) {
        it = units_.find(key);
        if (it == units_.end()) return nullptr;
    }
    return it->second;
}

bool EngineWorld::read_transform(EntityKey key, Transform &out)
{
    Object *o = object_of(key);
    if (!o) return false;
    char *b = (char *)o;
    float rows[3][4];
    memcpy(rows, b + off_rot_, sizeof rows);
    out.rot = quat_from_rows(rows);
    const float *p = (const float *)(b + off_pos_), *l = (const float *)(b + off_lin_), *a = (const float *)(b + off_ang_);
    out.pos = { p[0], p[1], p[2] };
    out.lin = { l[0], l[1], l[2] };
    out.ang = { a[0], a[1], a[2] };
    out.steer = 0;
    if (off_steer_ && key_kind(key) == ENTITY_VEHICLE) {
        const float steer = *(const float *)(b + off_steer_);
        if (steer > -1 && steer < 1) out.steer = steer;          // (not a number: 0)
    }
    return true;
}

// A soldier who sits on a vehicle here is placed by that vehicle, every step. Whether a soldier rides is not the same in two
// games during deployment and the initial orders: written over, he was pulled 44-91 m to and fro, and the host's game crashed
// as the game seated and unseated soldiers (MiusPlayer, adv_physic finding a seat's point).
// That is for a man inside a vehicle. A gun's crew at its open places is stepped by the game like men on foot (world.h,
// seat_places): their places are the deciding game's, or each game walks them about on its own. In deployment too: a game
// keeps the other side's units in the map's far corner until their player's places come, and a crew left there runs for
// its gun when the battle begins (the men inside a vehicle are put right by their seats then).
bool EngineWorld::has_seat(const char *soldier) const
{
    return off_vehicle_ && off_station_ && *(void *const *)(soldier + off_vehicle_) && *(const int *)(soldier + off_station_) != -1;
}

bool EngineWorld::seated(const char *soldier) const
{
    if (!has_seat(soldier)) return false;
    return seat_places(true, own_step_ok_ ? (int)*(const u8 *)(soldier + off_own_step_) : -1, crews_by_place_);
}

// human.own_step on this battle's soldiers, once (with the layout check): see own_step_fits
void EngineWorld::check_own_step()
{
    own_step_ok_ = false;
    if (!off_own_step_ || !off_vehicle_ || !off_station_) {
        FL_INFO("world: whether the game steps a man with a seat is not in this layout - a gun's crew is moved by each game on its own");
        return;
    }
    const size_t need = (std::max)((std::max)(off_vehicle_ + sizeof(void *), off_station_ + 4), off_own_step_ + 1);
    u32 on_foot = 0, on_foot_stepped = 0, other = 0, at_open = 0, riding = 0;
    for (auto &u : units_) {
        if (key_kind(u.first) != ENTITY_SOLDIER) continue;
        const char *b = (const char *)u.second;
        if (!engine::readable(b, need)) continue;
        const u8 v = *(const u8 *)(b + off_own_step_);
        if (v > 1) other++;
        else if (!has_seat(b)) { on_foot++; on_foot_stepped += v; }
        else if (v) at_open++;
        else riding++;
    }
    own_step_ok_ = own_step_fits(on_foot, on_foot_stepped, other);
    if (own_step_ok_)
        FL_INFO("world: %u soldiers have a seat at an open place (a gun's crew) and %u ride inside; the first go by the place "
                "their deciding game has them at, like the %u on foot", at_open, riding, on_foot);
    else
        FL_WARN("world: the mark of a man the game steps does not read as it must here (%u of %u on foot have it, %u other values) - "
                "a gun's crew is moved by each game on its own", on_foot_stepped, on_foot, other);
}

bool EngineWorld::rides(EntityKey key)
{
    if (key_kind(key) != ENTITY_SOLDIER) return false;
    Object *o = object_of(key);
    return o && seated((const char *)o);
}

bool EngineWorld::write_transform(EntityKey key, const Transform &t)
{
    if (writes_stopped_) return false;
    Object *o = object_of(key);
    if (!o || (key_kind(key) == ENTITY_SOLDIER && seated((const char *)o))) return false;
    // (he rides in the game that sent this and has an open place here: the seats put that right, not a place off the map)
    if (key_kind(key) == ENTITY_SOLDIER && parked_place(t.pos) && has_seat((const char *)o)) return false;
    char *b = (char *)o;
    float rows[3][4], inv[3][4];
    rows_from_quat(t.rot, rows);
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) inv[r][c] = rows[c][r];
        inv[r][3] = 0;
    }
    memcpy(b + off_rot_, rows, sizeof rows);
    memcpy(b + off_inv_, inv, sizeof inv);
    float *p = (float *)(b + off_pos_), *l = (float *)(b + off_lin_), *a = (float *)(b + off_ang_);
    p[0] = t.pos.x; p[1] = t.pos.y; p[2] = t.pos.z;
    l[0] = t.lin.x; l[1] = t.lin.y; l[2] = t.lin.z;
    a[0] = t.ang.x; a[1] = t.ang.y; a[2] = t.ang.z;
    // the front wheels of a halftrack or lorry are its driver's: without his word this game's own driver turned them
    // wherever it would have gone. This command is what the physics turns the wheels to (by a step's worth at most).
    if (off_steer_ && key_kind(key) == ENTITY_VEHICLE) *(float *)(b + off_steer_) = t.steer;
    return true;
}

// ---------------------------------------------------------------- wheels and tracks (MiusPlayer session.cpp)
// A wheel record, the same places in every build: +0x30 its place in the world, +0x100 the way it rolls, +0x130 its track
// (none: a free wheel), +0x138 the body it belongs to, +0x17c radius, +0x1b0 angle (what is drawn), +0x1b4 spin.
static const size_t kWheelPos = 0x30, kWheelAxis = 0x100, kWheelTrack = 0x130, kWheelBody = 0x138, kWheelRadius = 0x17c,
                    kWheelAngle = 0x1b0, kWheelSpin = 0x1b4;

// put at once: the wheels' places go with the body, turned with it (left behind, the vehicle was thrown about)
bool EngineWorld::place_unit(EntityKey key, const Transform &t)
{
    if (writes_stopped_) return false;
    Object *o = object_of(key);
    if (!o) return false;
    char *b = (char *)o;
    if (key_kind(key) == ENTITY_VEHICLE && off_wheels_ && wheel_size_) {
        const float *pos = (const float *)(b + off_pos_), *rot = (const float *)(b + off_rot_);
        char *wheels = *(char **)(b + off_wheels_);
        const u32 n = *(const u32 *)(b + off_wheels_ + 0xc);
        float rows[3][4];
        rows_from_quat(t.rot, rows);
        const float to[3] = { t.pos.x, t.pos.y, t.pos.z };
        if (n && n <= 64 && engine::readable(wheels, (size_t)n * wheel_size_))
            for (u32 i = 0; i < n; i++) {
                float *wp = (float *)(wheels + (size_t)i * wheel_size_ + kWheelPos), local[3], off[3];
                for (int k = 0; k < 3; k++) off[k] = wp[k] - pos[k];
                for (int r = 0; r < 3; r++) local[r] = off[0] * rot[r * 4] + off[1] * rot[r * 4 + 1] + off[2] * rot[r * 4 + 2];
                for (int k = 0; k < 3; k++) wp[k] = to[k] + local[0] * rows[0][k] + local[1] * rows[1][k] + local[2] * rows[2][k];
            }
    }
    return write_transform(key, t);
}

// how fast the ground passes under a wheel: the body's speed at the wheel, along the way it rolls
float EngineWorld::wheel_ground_speed(const char *w) const
{
    const char *b = *(const char *const *)(w + kWheelBody);
    if (!engine::readable(b, off_ang_ + 12)) return 0;
    const float *bp = (const float *)(b + off_pos_), *lin = (const float *)(b + off_lin_), *ang = (const float *)(b + off_ang_);
    const float *rot = (const float *)(b + off_rot_);
    float turn[3];                                        // the turning speed in the world (kept about the body's own axes)
    for (int k = 0; k < 3; k++) turn[k] = ang[0] * rot[k] + ang[1] * rot[4 + k] + ang[2] * rot[8 + k];
    const float *wp = (const float *)(w + kWheelPos), *axis = (const float *)(w + kWheelAxis);
    const float dx = wp[0] - bp[0], dy = wp[1] - bp[1], dz = wp[2] - bp[2];
    return (turn[1] * dz - turn[2] * dy + lin[0]) * axis[0] + (turn[2] * dx - turn[0] * dz + lin[1]) * axis[1] +
           (turn[0] * dy - turn[1] * dx + lin[2]) * axis[2];
}

void EngineWorld::turn_wheel(char *w, float speed, float dt) const
{
    const float r = *(const float *)(w + kWheelRadius);
    if (!(r > 0.05f) || !(speed == speed) || (wheel_gone_ && w[wheel_gone_])) return;
    float *angle = (float *)(w + kWheelAngle);
    *angle += speed / r * dt;
    // (the 2026 builds keep the angle within one turn, the 2024 ones let it grow)
    if (wheel_gone_ ? (*angle < 0 || *angle >= 6.2831853f) : (*angle > 1000.0f || *angle < -1000.0f)) {
        *angle = std::fmod(*angle, 6.2831853f);
        if (wheel_gone_ && *angle < 0) *angle += 6.2831853f;
    }
}

// A vehicle's wheels and tracks turn because its own drive turns them; one that another game drives is only put where it is.
// Here they turn as the engine's drive works it out: a track runs at the mean ground speed of its wheels that bear on the
// ground and its wheels turn with it, a free wheel by its own ground speed.
void EngineWorld::turn_running_gear(EntityKey key, float dt)
{
    if (!gear_ || writes_stopped_ || !(dt > 0) || key_kind(key) != ENTITY_VEHICLE) return;
    Object *o = object_of(key);
    if (!o) return;
    char *u = (char *)o, *wheels = *(char **)(u + off_wheels_), *tracks = *(char **)(u + off_tracks_);
    const u32 nw = *(const u32 *)(u + off_wheels_ + 0xc), nt = *(const u32 *)(u + off_tracks_ + 0xc);
    if (nw > 64 || nt > 8 || (nw && !engine::readable(wheels, (size_t)nw * wheel_size_)) ||
        (nt && !engine::readable(tracks, (size_t)nt * track_size_))) return;
    const char *on_track[64];
    u32 n_on = 0;
    for (u32 t = 0; t < nt; t++) {
        char *tr = tracks + (size_t)t * track_size_, *list = *(char **)(tr + track_wheels_);
        const u32 n = *(const u32 *)(tr + track_wheels_ + 0xc);
        if (!n || n > 64 || !engine::readable(list, (size_t)n * 16)) continue;
        const bool thrown = tr[track_thrown_] != 0;           // (its links follow the engine's own counter)
        float sum = 0;
        int bearing = 0;
        for (u32 k = 0; k < n; k++) {
            char *w = *(char **)(list + (size_t)k * 16);
            if (engine::readable(w, wheel_size_) && w[wheel_ground_] && w[wheel_links_] && !(wheel_gone_ && w[wheel_gone_]) &&
                *(void *const *)(w + kWheelTrack) && *(void *const *)(w + kWheelBody)) {
                sum += wheel_ground_speed(w);
                bearing++;
            }
            if (thrown && n_on < 64) on_track[n_on++] = w;
        }
        if (!bearing || thrown) continue;
        const float speed = sum / bearing;
        if (!(speed == speed)) continue;
        *(float *)(tr + track_run_) += speed * dt;
        *(float *)(tr + track_total_) += std::fabs(speed * dt);
        for (u32 k = 0; k < n; k++) {
            char *w = *(char **)(list + (size_t)k * 16);
            if (!engine::readable(w, wheel_size_)) continue;
            turn_wheel(w, speed, dt);
            if (n_on < 64) on_track[n_on++] = w;
        }
    }
    for (u32 i = 0; i < nw; i++) {
        char *w = wheels + (size_t)i * wheel_size_;
        bool done = false;
        for (u32 k = 0; k < n_on && !done; k++) done = on_track[k] == w;
        if (done || !w[wheel_ground_] || !w[wheel_links_] || (wheel_gone_ && w[wheel_gone_]) || !*(void *const *)(w + kWheelBody)) continue;
        turn_wheel(w, wheel_ground_speed(w), dt);
        *(float *)(w + kWheelSpin) = 0;                       // (the engine turned it by what a loaded state left here)
    }
}

bool EngineWorld::check_layout_now(bool guard)
{
    if (layout_checked_) return true;
    if (!ready_) return false;
    refresh();
    std::vector<LayoutSample> s;
    size_t need = (std::max)((std::max)(off_rot_, off_inv_) + 48, (std::max)((std::max)(off_pos_, off_lin_), off_ang_) + 12);
    if (off_life_) need = (std::max)(need, off_life_ + 4);
    for (auto &u : units_) {
        if (s.size() >= kLayoutMaxUnits) break;
        const char *b = (const char *)u.second;
        if (!engine::readable(b, need)) continue;
        LayoutSample x;
        memcpy(x.rot, b + off_rot_, sizeof x.rot);
        memcpy(x.inv, b + off_inv_, sizeof x.inv);
        memcpy(x.pos, b + off_pos_, sizeof x.pos);
        memcpy(x.lin, b + off_lin_, sizeof x.lin);
        memcpy(x.ang, b + off_ang_, sizeof x.ang);
        x.soldier = key_kind(u.first) == ENTITY_SOLDIER;
        x.has_life = off_life_ != 0;
        if (x.has_life) memcpy(&x.life, b + off_life_, 4);
        s.push_back(x);
    }
    LayoutVerdict v = check_layout(s);
    if (!v.checked) return false;                 // (not enough units yet)
    layout_ = v;
    layout_checked_ = true;
    check_own_step();
    if (v.ok) FL_INFO("world: the layout fits this build (%s)", v.text.c_str());
    else if (guard) {
        writes_stopped_ = true;
        FL_ERROR("world: the layout does not fit this unknown build (%s) - FrontLink writes no unit places or condition "
                 "in this battle; offsets\\gtmf.ini needs this build", v.text.c_str());
    } else {
        FL_WARN("world: the layout check fails on this known build (%s) - only noted: the check itself may be wrong",
                v.text.c_str());
    }
    return true;
}

}  // namespace fl
