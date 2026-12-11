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
    off_timer_speed_ = db_.has_field("ctrltimer.speed") ? db_.field("ctrltimer.speed") : 0;
    off_timer_pause_ = db_.has_field("ctrltimer.pause") ? db_.field("ctrltimer.pause") : 0;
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
static u32 fingerprint(const void *p)
{
    if (engine::readable_span(p, 0x60) < 0x60) return 0;
    u64 w[12];
    memcpy(w, p, sizeof w);
    u32 h = 2166136261u;
    for (u64 v : w) {
        size_t span;
        if (v >= 0x10000 && v < 0x800000000000ull && (span = engine::readable_span((void *)v, 64)) >= 16) {
            const unsigned char *s = (const unsigned char *)v;
            int n = 0;
            while (n < 16 && s[n] >= 0x20 && s[n] < 0x7f) n++;
            v = n >= 3 && (n == 16 || !s[n]) ? text_hash((const char *)s, span) : 0;
        }
        for (int i = 0; i < 8; i++) h = (h ^ (unsigned char)(v >> (i * 8))) * 16777619u;
    }
    return h ? h : 1;
}

u32 EngineWorld::description_count()
{
    if (!om_ || !off_desc_count_) return 0;
    u32 n = *(const u32 *)((const char *)om_ + off_desc_count_);
    return n < 100000 ? n : 0;
}

// the object manager's table: rows of 0x10 bytes, {u32 number, pointer at +8}, sorted by number
bool EngineWorld::descriptions(std::vector<DescEntry> &out)
{
    out.clear();
    u32 n = description_count();
    if (!n || !off_desc_rows_) return false;
    const char *rows = *(const char *const *)((const char *)om_ + off_desc_rows_);
    if (engine::readable_span(rows, (size_t)n * 0x10) != (size_t)n * 0x10) return false;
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
    units_.clear();
    keys_.clear();
    for (u32 i = 0; i < count; i++) {
        EntityKey k;
        if (all[i] && unit_key(all[i], k)) {
            units_[k] = all[i];
            keys_[all[i]] = k;
        }
        if (all[i] && !ctrltimer_ && all[i]->iface && !strcmp(all[i]->iface, "i_ctrltimer")) ctrltimer_ = all[i];
    }
    indexed_count_ = count;
}

void EngineWorld::list_units(std::vector<UnitInfo> &out)
{
    refresh();
    out.clear();
    for (auto &u : units_) {
        UnitInfo info;
        info.key = u.first;
        info.side = battle_.side_of(u.first);
        // TODO(port): seated soldiers ("human.vehicle", "human.station" - MiusPlayer orders.cpp ORD_HUMAN_*)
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
    return true;
}

bool EngineWorld::write_transform(EntityKey key, const Transform &t)
{
    if (writes_stopped_) return false;
    Object *o = object_of(key);
    if (!o) return false;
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
    return true;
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

void EngineWorld::set_time_scale(float scale, bool paused)
{
    if (!ctrltimer_ || !off_timer_speed_) return;
    char *ct = (char *)ctrltimer_;
    *(float *)(ct + off_timer_speed_) = scale;
    if (off_timer_pause_) ct[off_timer_pause_] = paused ? 1 : 0;
}

}  // namespace fl
