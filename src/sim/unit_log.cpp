#include "unit_log.h"
#include "../core/config.h"
#include "../game/battle_file.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

namespace fl {

std::string unit_name(EntityKey key)
{
    char t[32];
    const u32 kind = key_kind(key);
    snprintf(t, sizeof t, "%s_%x", kind == ENTITY_SOLDIER ? "hum" : kind == ENTITY_VEHICLE ? "tec" : kind == kSquadKind ? "squad" : "unit", key_id(key));
    return t;
}

std::string units_text(const std::vector<EntityKey> &units, size_t most)
{
    std::map<u32, std::string> squads;
    for (EntityKey k : units) {
        std::string &s = squads[key_id(k) & ~31u];
        s += (s.empty() ? "" : ",") + std::string(key_kind(k) == ENTITY_SOLDIER ? "h" : "t") + std::to_string(key_id(k) & 31);
    }
    std::string text;
    size_t n = 0;
    for (auto &kv : squads) {
        if (n++ == most) return text + " and " + std::to_string(squads.size() - most) + " squads more";
        text += (text.empty() ? "" : " ") + unit_name(make_key(kSquadKind, kv.first)) + "(" + kv.second + ")";
    }
    return text;
}

size_t log_field_bytes(LogField::Type type) { return type == LogField::Byte ? 1 : type == LogField::Pointer ? 8 : 4; }

bool parse_log_field(const std::string &name, const std::string &text, LogField &out)
{
    std::vector<std::string> words;
    for (const std::string &w : split(text, ' ')) if (!trim(w).empty()) words.push_back(lower(trim(w)));
    if (name.empty() || words.size() < 2 || words.size() > 4) return false;
    LogField f;
    f.name = name;
    char *end = nullptr;
    f.offset = (u32)strtoul(words[0].c_str(), &end, 0);
    if (*end || !f.offset || f.offset > 0x10000) return false;
    if (words[1] == "int") f.type = LogField::Int;
    else if (words[1] == "byte") f.type = LogField::Byte;
    else if (words[1] == "float") f.type = LogField::Float;
    else if (words[1] == "ptr") f.type = LogField::Pointer;
    else return false;
    for (size_t i = 2; i < words.size(); i++) {
        if (words[i] == "quiet") f.quiet = true;
        else if (words[i] == "crew") f.crew = true;
        else {
            f.step = strtod(words[i].c_str(), &end);
            if (*end || !(f.step >= 0)) return false;
        }
    }
    out = f;
    return true;
}

double log_field_value(LogField::Type type, const void *bytes)
{
    if (type == LogField::Byte) return *(const u8 *)bytes;
    if (type == LogField::Float) {
        float f;
        memcpy(&f, bytes, 4);
        return f;
    }
    i32 i;
    memcpy(&i, bytes, 4);
    return i;
}

static std::string value_text(const LogField &f, double v)
{
    if (f.type == LogField::Pointer) return v == 0 ? "-" : v == 1 ? "set" : unit_name((EntityKey)v);
    char t[48];
    if (f.type == LogField::Float) snprintf(t, sizeof t, "%.2f", v);
    else snprintf(t, sizeof t, "%.0f", v);
    return t;
}

// (a value that is not a number equals itself here, or it would be noted every time)
static bool changed(const LogField &f, double a, double b)
{
    if (std::isnan(a) || std::isnan(b)) return std::isnan(a) != std::isnan(b);
    if (a == b) return false;
    return f.type != LogField::Float || std::fabs(a - b) >= f.step;
}

static std::string place_text(const UnitSample &s)
{
    char t[96];
    snprintf(t, sizeof t, " pos %.1f,%.1f v %.1f", s.x, s.z, s.speed);
    return t;
}

static std::string seat_text(const UnitSample &s)
{
    return s.vehicle ? unit_name(s.vehicle) + "/" + std::to_string(s.station) : std::string("-");
}

const std::vector<LogField> &UnitLog::fields(u32 kind) const
{
    static const std::vector<LogField> none;
    auto it = fields_.find(kind);
    return it == fields_.end() ? none : it->second;
}

std::string UnitLog::values_text(const UnitSample &s) const
{
    const std::vector<LogField> &f = fields(key_kind(s.key));
    std::string line;
    for (size_t i = 0; i < f.size() && i < s.values.size(); i++)
        if (s.values[i] != 0) line += " " + f[i].name + " " + value_text(f[i], s.values[i]);        // (one not listed is 0)
    return line;
}

void UnitLog::note(double now, const UnitSample &s, const std::string &what)
{
    std::string line = "unit " + unit_name(s.key);
    if (s.vehicle) line += " in " + seat_text(s);
    line += " " + what + ":" + values_text(s);
    if (s.placed) line += place_text(s);
    if (out) out(now, line);
}

void UnitLog::add(double now, const UnitSample &s)
{
    const u32 kind = key_kind(s.key);
    const std::vector<LogField> &f = fields(kind);
    const bool first = !units_.count(s.key);
    Seen &u = units_[s.key];
    u.round = round_;
    char t[64];
    if (first || now - u.whole_at >= whole_every || u.last.values.size() != s.values.size()) {
        std::string line = "unit " + unit_name(s.key) + " " + (s.side ? side_name(s.side) : "?");
        if (!s.model.empty()) line += " " + s.model;
        if (s.crew) line += " crew";
        if (kind == ENTITY_SOLDIER) line += " in " + seat_text(s);
        if (s.placed) line += place_text(s);
        if (s.life >= 0) {
            snprintf(t, sizeof t, " life %.2f", s.life);
            line += t;
        }
        line += values_text(s);
        u.last = s;
        u.whole_at = now;
        if (out) out(now, line);
        return;
    }
    UnitSample &was = u.last;
    std::string line;
    if (s.vehicle != was.vehicle || s.station != was.station) {
        line += " seat " + seat_text(was) + ">" + seat_text(s);
        was.vehicle = s.vehicle;
        was.station = s.station;
    }
    if (s.crew != was.crew) {
        line += s.crew ? " crew" : " not crew";
        was.crew = s.crew;
    }
    if (std::fabs(s.life - was.life) >= 0.02) {
        snprintf(t, sizeof t, " life %.2f>%.2f", was.life, s.life);
        line += t;
        was.life = s.life;
    }
    for (size_t i = 0; i < f.size() && i < s.values.size(); i++)
        if (!f[i].quiet && (s.crew || !f[i].crew) && changed(f[i], was.values[i], s.values[i])) {
            line += " " + f[i].name + " " + value_text(f[i], was.values[i]) + ">" + value_text(f[i], s.values[i]);
            was.values[i] = s.values[i];
        }
    if (s.placed) {
        const double least = s.crew ? 1 : kind == ENTITY_VEHICLE ? 3 : 8;
        const double moved = was.placed ? std::hypot(s.x - was.x, s.z - was.z) : least;
        const bool stopped = was.speed >= 0.3 && s.speed < 0.3 && moved >= 0.3;
        if (moved >= least || stopped || !line.empty()) {
            if (moved >= 0.1 || std::fabs(s.speed - was.speed) >= 0.1) line += place_text(s);
            was.placed = true;
            was.x = s.x;
            was.z = s.z;
            was.speed = s.speed;
        }
    }
    if (!line.empty() && out) out(now, "unit " + unit_name(s.key) + line);
}

void UnitLog::end_round(double now)
{
    for (auto it = units_.begin(); it != units_.end();) {
        if (it->second.round == round_) { ++it; continue; }
        if (out) out(now, "unit " + unit_name(it->first) + " is gone");
        it = units_.erase(it);
    }
    round_++;
}

bool CrewSeats::serves(EntityKey man, EntityKey gun, bool stepped, bool placed, double metres)
{
    if (!gun) {
        seen_.erase(man);
        return false;
    }
    if (stepped || (placed && metres <= at_gun)) seen_[man] = gun;
    if (stepped) return true;
    auto it = seen_.find(man);
    return it != seen_.end() && it->second == gun && placed && metres > beside && metres <= off_map;
}

CrewWatch::Says CrewWatch::look(EntityKey man, EntityKey gun, double metres)
{
    auto it = away_.find(man);
    if (it != away_.end()) {
        if (it->second == gun && !(metres < back_at)) return Says::Nothing;
        const bool same = it->second == gun;
        away_.erase(it);
        if (same) return Says::Back;
    }
    if (!gun || !(metres > away_at)) return Says::Nothing;
    away_[man] = gun;
    return Says::Left;
}

}  // namespace fl
