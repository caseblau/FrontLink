#include "engine_unit_log.h"
#include "abi.h"
#include "../core/clock.h"
#include "../core/log.h"
#include "../core/recorder.h"
#include <atomic>
#include <cmath>
#include <iterator>
#include <mutex>

namespace fl {

using engine::Object;
using engine::readable;

namespace {

// a field's raw bytes as the game's thread copied them; a pointer is only compared later, never followed
struct Change {
    double t = 0;
    const void *man = nullptr, *gun = nullptr;
    int station = -1;
    i32 from = 0, to = 0;
    bool held = false;
    float suppression = 0;
    u8 runs = 0;
    std::vector<u64> raw;
};
struct SquadCopy {
    u32 place = 0, side = 0;
    const void *man = nullptr;              // its first one
    std::vector<u64> raw;
};

struct Globals {
    std::atomic<bool> on{ false }, squads_wanted{ false };
    // set before `on`, not changed after
    std::vector<LogField> man, squad;
    size_t mode = 0, vehicle = 0, station = 0;
    size_t sq_first = 0, sq_count = 0, sq_size = 0, sq_side = 0, sq_men = 0, sq_men_count = 0;
    std::mutex lock;
    std::vector<Change> changes;
    u32 changes_lost = 0;
    std::unordered_map<const void *, double> crews;       // men the game stepped at their guns, and when
    std::unordered_map<const void *, u32> flips;          // mode changes of each since the last round
    std::vector<SquadCopy> squads;
    bool squads_new = false;
};
Globals g;
thread_local i32 t_mode = 0;

static const size_t kChangesKept = 2000;
static const u32 kChangesOfOne = 6;

void copy_raw(const char *object, const std::vector<LogField> &fields, std::vector<u64> &raw)
{
    raw.assign(fields.size(), 0);
    for (size_t i = 0; i < fields.size(); i++) {
        const size_t n = log_field_bytes(fields[i].type);
        if (readable(object + fields[i].offset, n)) memcpy(&raw[i], object + fields[i].offset, n);
    }
}

}  // namespace

// ---------------------------------------------------------------- on the game's threads
void EngineUnitLog::man_before(const char *man)
{
    if (g.on.load(std::memory_order_acquire) && g.mode) t_mode = *(const i32 *)(man + g.mode);
}

void EngineUnitLog::man_after(const char *man, bool held, float suppression, u8 runs)
{
    if (!g.on.load(std::memory_order_acquire) || !g.mode) return;
    const void *gun = *(void *const *)(man + g.vehicle);
    if (!gun) return;
    const i32 mode = *(const i32 *)(man + g.mode);
    const double now = now_seconds();
    std::lock_guard<std::mutex> lock(g.lock);
    if (g.crews.size() < 8192 || g.crews.count(man)) g.crews[man] = now;
    if (mode == t_mode) return;
    if (g.changes.size() >= kChangesKept || ++g.flips[man] > kChangesOfOne) { g.changes_lost++; return; }
    Change c;
    c.t = now;
    c.man = man;
    c.gun = gun;
    c.station = *(const int *)(man + g.station);
    c.from = t_mode;
    c.to = mode;
    c.held = held;
    c.suppression = suppression;
    c.runs = runs;
    copy_raw(man, g.man, c.raw);
    g.changes.push_back(std::move(c));
}

void EngineUnitLog::squads(const char *divisions)
{
    if (!g.on.load(std::memory_order_acquire) || !g.squads_wanted.exchange(false)) return;
    const char *squad = *(const char *const *)(divisions + g.sq_first);
    const u32 n = *(const u32 *)(divisions + g.sq_count);
    if (!squad || !n || n > 4096) return;
    std::vector<SquadCopy> all;
    all.reserve(n);
    for (u32 i = 0; i < n; i++, squad += g.sq_size) {
        if (!readable(squad + g.sq_side, 4) || !readable(squad + g.sq_men, 8) || !readable(squad + g.sq_men_count, 4)) continue;
        SquadCopy c;
        c.place = i;
        c.side = *(const u32 *)(squad + g.sq_side);
        const void *const *men = *(const void *const *const *)(squad + g.sq_men);
        if (*(const u32 *)(squad + g.sq_men_count) && readable(men, 8)) c.man = men[0];
        copy_raw(squad, g.squad, c.raw);
        all.push_back(std::move(c));
    }
    std::lock_guard<std::mutex> lock(g.lock);
    g.squads.swap(all);
    g.squads_new = true;
}

// ---------------------------------------------------------------- setup
std::vector<LogField> EngineUnitLog::read_fields(const char *what) const
{
    std::vector<LogField> fields;
    const std::string section = std::string("record.") + what + "." + db_.build();
    if (auto *entries = db_.config().entries(section))
        for (auto &kv : *entries) {
            LogField f;
            if (parse_log_field(kv.first, kv.second, f)) fields.push_back(f);
            else FL_WARN("unit log: [%s] %s is not a field", section.c_str(), kv.first.c_str());
        }
    return fields;
}

static size_t opt_field(const GameDb &db, const char *name) { return db.has_field(name) ? db.field(name) : 0; }

EngineUnitLog::EngineUnitLog(const GameDb &db, EngineWorld &world) : db_(db), world_(world)
{
    auto to_recorder = [](double t, const std::string &text) {
        char at[32];
        snprintf(at, sizeof at, "%10.3f debug ", t);
        recorder_add(t, at + text, Lane::Units);
    };
    log_.out = squads_log_.out = to_recorder;
    std::vector<LogField> man = read_fields("man"), vehicle = read_fields("vehicle"), squad = read_fields("squad");
    vehicle_ = opt_field(db_, "human.vehicle");
    station_ = opt_field(db_, "human.station");
    {
        std::lock_guard<std::mutex> lock(g.lock);
        g.changes.clear();
        g.crews.clear();
        g.flips.clear();
        g.squads.clear();
        g.squads_new = false;
        g.changes_lost = 0;
    }
    g.man = man;
    g.squad = squad;
    g.mode = 0;
    for (const LogField &f : man) if (f.name == "mode" && f.type == LogField::Int && vehicle_ && station_) g.mode = f.offset;
    g.vehicle = vehicle_;
    g.station = station_;
    g.sq_first = opt_field(db_, "crew.squads");
    g.sq_count = opt_field(db_, "crew.count");
    g.sq_size = opt_field(db_, "crew.squad_size");
    g.sq_side = opt_field(db_, "crew.side");
    g.sq_men = opt_field(db_, "crew.men");
    g.sq_men_count = opt_field(db_, "crew.men_count");
    const bool with_squads = !squad.empty() && g.sq_first && g.sq_count && g.sq_size && g.sq_side && g.sq_men && g.sq_men_count;
    g.squads_wanted = false;
    FL_INFO("unit log: every unit's doings are kept for a report (%zu values of a soldier, %zu of a vehicle, %zu of a squad)", man.size(),
            vehicle.size(), with_squads ? squad.size() : 0);
    log_.set_fields(ENTITY_SOLDIER, std::move(man));
    log_.set_fields(ENTITY_VEHICLE, std::move(vehicle));
    squads_log_.set_fields(kSquadKind, std::move(squad));
    if (!with_squads) next_squads_ = 1e18;
    g.on.store(true, std::memory_order_release);
}

EngineUnitLog::~EngineUnitLog()
{
    g.on.store(false, std::memory_order_release);
}

// ---------------------------------------------------------------- a round
void EngineUnitLog::resolve(const std::vector<LogField> &fields, const std::vector<u64> &raw, std::vector<double> &out)
{
    out.resize(fields.size());
    for (size_t i = 0; i < fields.size(); i++) {
        if (fields[i].type != LogField::Pointer) { out[i] = log_field_value(fields[i].type, &raw[i]); continue; }
        EntityKey k;
        out[i] = !raw[i] ? 0.0 : world_.key_of((const void *)raw[i], k) ? (double)k : 1.0;
    }
}

void EngineUnitLog::values(const char *object, const std::vector<LogField> &fields, std::vector<double> &out)
{
    std::vector<u64> raw;
    copy_raw(object, fields, raw);
    resolve(fields, raw, out);
}

// what the game's own steps changed since the last round, at the time they did
void EngineUnitLog::tell_changes(double now)
{
    std::vector<Change> changes;
    u32 lost;
    {
        std::lock_guard<std::mutex> lock(g.lock);
        changes.swap(g.changes);
        lost = g.changes_lost;
        g.changes_lost = 0;
        g.flips.clear();
        for (auto it = g.crews.begin(); it != g.crews.end();) it = now - it->second > 1.5 ? g.crews.erase(it) : std::next(it);
    }
    for (const Change &c : changes) {
        UnitSample s;
        if (!world_.key_of(c.man, s.key)) continue;
        if (!world_.key_of(c.gun, s.vehicle)) s.vehicle = 0;
        s.station = c.station;
        resolve(log_.fields(ENTITY_SOLDIER), c.raw, s.values);
        char t[128];
        int n = snprintf(t, sizeof t, "the game changes his mode %d>%d", c.from, c.to);
        if (c.held) snprintf(t + n, sizeof t - n, " (held at his gun: supp was %.2f, runs %d)", c.suppression, (int)c.runs);
        log_.note(c.t, s, t);
    }
    if (lost) log_.out(now, "unit log: " + std::to_string(lost) + " more mode changes not listed");
}

void EngineUnitLog::tell_squads(double now)
{
    std::vector<SquadCopy> all;
    {
        std::lock_guard<std::mutex> lock(g.lock);
        if (!g.squads_new) return;
        g.squads_new = false;
        all.swap(g.squads);
    }
    for (const SquadCopy &c : all) {
        EntityKey man;
        if (c.man && world_.key_of(c.man, man)) squad_ids_[c.place] = key_id(man) & ~31u;
        auto id = squad_ids_.find(c.place);
        if (id == squad_ids_.end()) continue;
        UnitSample s;
        s.key = make_key(kSquadKind, id->second);
        s.side = c.side;
        resolve(squads_log_.fields(kSquadKind), c.raw, s.values);
        squads_log_.add(now, s);
    }
    squads_log_.end_round(now);
}

void EngineUnitLog::update(double now)
{
    if (now < next_ || !world_.in_battle()) return;
    next_ = now + 0.5;
    tell_changes(now);
    std::unordered_map<const void *, double> crews;
    {
        std::lock_guard<std::mutex> lock(g.lock);
        crews = g.crews;
    }
    if (now - told_since_ >= 10) {
        if (untold_) FL_INFO("gun crews: %u more men left or came back to their guns", untold_);
        told_since_ = now;
        told_ = untold_ = 0;
    }
    world_.list_units(units_);
    for (const UnitInfo &u : units_) {
        const char *o = (const char *)world_.object_of(u.key);
        if (!o || !readable(o, sizeof(Object))) continue;
        UnitSample s;
        s.key = u.key;
        s.side = u.side;
        s.model = world_.model_of(u.key);
        Transform t;
        if (world_.read_transform(u.key, t)) {
            s.placed = true;
            s.x = t.pos.x;
            s.z = t.pos.z;
            s.speed = std::sqrt((double)t.lin.x * t.lin.x + (double)t.lin.z * t.lin.z);
        }
        const u32 kind = key_kind(u.key);
        double metres = 0;                      // from what he has a seat on
        bool measured = false;
        if (kind == ENTITY_SOLDIER) {
            float life;
            if (world_.read_condition(u.key, life)) s.life = life;
            if (vehicle_ && station_ && readable(o + vehicle_, 8) && readable(o + station_, 4) && world_.key_of(*(void *const *)(o + vehicle_), s.vehicle))
                s.station = *(const int *)(o + station_);
            else s.vehicle = 0;
            Transform gun;
            if (s.placed && s.vehicle && world_.read_transform(s.vehicle, gun)) {
                measured = true;
                metres = std::hypot(s.x - gun.pos.x, s.z - gun.pos.z);
            }
            s.crew = seats_.serves(u.key, s.vehicle, crews.count(o) != 0, measured, metres);
        }
        values(o, log_.fields(kind), s.values);
        log_.add(now, s);
        if (kind != ENTITY_SOLDIER) continue;
        // (beside his gun he may be no "crew" any more: that is when he is told to be back)
        const bool watched = s.vehicle && (s.crew || (measured && metres < crews_.back_at));
        if (!watched || (s.life >= 0 && s.life < 0.1)) { crews_.forget(u.key); continue; }
        if (!measured) continue;
        const CrewWatch::Says says = crews_.look(u.key, s.vehicle, metres);
        if (says == CrewWatch::Says::Nothing) continue;
        char what[96];
        snprintf(what, sizeof what, says == CrewWatch::Says::Left ? "is %.0f m away from the gun he serves" : "is back at his gun (%.0f m)", metres);
        log_.note(now, s, what);
        if (told_ >= 12) { untold_++; continue; }
        told_++;
        FL_INFO("gun crews: %s (%s, place %d of %s) %s", unit_name(u.key).c_str(), u.side ? side_name(u.side) : "?", s.station,
                unit_name(s.vehicle).c_str(), what);
    }
    log_.end_round(now);
    if (now >= next_squads_) {
        next_squads_ = now + 1;
        tell_squads(now);
        g.squads_wanted = true;
    }
}

}  // namespace fl
