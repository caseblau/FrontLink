// What every unit did, for a problem report: a line for each soldier, gun, vehicle and squad whenever something about it
// changed, in the recorder's second lane (core/recorder.h). A report then tells what one man did, second by second, in
// every game - the totals in the log ("4 seats changed") cannot.
//
//   unit hum_1a2b GER in tec_1a20/2 pos 812.4,-340.1 v 0.0 life 1.00 mode 1 place 0.3 ...     the whole unit: when it is
//                                                          first seen, and every two minutes (a recording's start is cut)
//   unit hum_1a2b pos 815.0,-338.2 v 2.9 mode 1>5 place 0.3>6.1                               what changed since its last line
//
// Besides the place, the speed, the condition and the seat, a line has the game's own values of the unit: the fields
// listed in offsets\gtmf.ini ([record.man.<build>], .vehicle, .squad), so one more can be noted without a new build.
//
// CrewWatch tells, in the log itself, of a man who serves a gun and is away from it.
#pragma once
#include "../core/types.h"
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace fl {

static const u32 kSquadKind = 3;            // a key's kind for a squad (its id: its units' without the last five bits)

// "hum_1a2b", "tec_1a2b", "squad_1a20" - the game's own names, without the leading noughts
std::string unit_name(EntityKey key);
// an order's units, by squad: "squad_1a20(h0,h1,t5) squad_1a40(h0)" - h a soldier, t a gun or vehicle, its last five bits
std::string units_text(const std::vector<EntityKey> &units, size_t most = 24);

struct LogField {
    enum Type : u8 { Int, Byte, Float, Pointer };
    std::string name;
    u32 offset = 0;
    Type type = Int;
    double step = 0;                        // a smaller change than this is not noted
    bool quiet = false;                     // no line of its own for it: a timer that always runs
    bool crew = false;                      // a change is noted only of a man who serves a gun
};
// "0x297c float 0.2", "0x2590 int", "0x2aac float quiet", "0xc00 float 2 crew", "0x1378 ptr"; false: not a field
bool parse_log_field(const std::string &name, const std::string &text, LogField &out);
size_t log_field_bytes(LogField::Type type);
// a field's bytes as a value; a pointer is not for here (the unit it points to, as its key; 1: something else; 0: null)
double log_field_value(LogField::Type type, const void *bytes);

struct UnitSample {
    EntityKey key = 0;
    u32 side = 0;
    bool crew = false;                      // serves a gun in the open: noted more finely
    bool placed = false;                    // x, z and speed are known
    double x = 0, z = 0, speed = 0;
    double life = -1;                       // below 0: none
    EntityKey vehicle = 0;
    int station = -1;
    std::vector<double> values;             // of the fields, in their order
    std::string model;                      // told with a whole line
};

class UnitLog {
public:
    std::function<void(double t, const std::string &line)> out;
    double whole_every = 120;

    void set_fields(u32 kind, std::vector<LogField> list) { fields_[kind] = std::move(list); }
    const std::vector<LogField> &fields(u32 kind) const;

    void add(double now, const UnitSample &s);
    // the round is over: units that were not in it are gone
    void end_round(double now);
    // a line at once, with every value (a crew member's mode changed within the game's step)
    void note(double now, const UnitSample &s, const std::string &what);
    void clear() { units_.clear(); }
    size_t size() const { return units_.size(); }

private:
    struct Seen {
        UnitSample last;
        double whole_at = 0;
        u32 round = 0;
    };
    std::string values_text(const UnitSample &s) const;
    std::unordered_map<EntityKey, Seen> units_;
    std::unordered_map<u32, std::vector<LogField>> fields_;
    u32 round_ = 1;
};

// Who serves a gun: a man the game decides for step by step although he has a seat - or one who was at this gun and stands
// away from it with the seat still his, whichever of its two ways the game takes for him just then. (One inside a closed
// vehicle is neither: he moves with it, or is parked far off the map.)
class CrewSeats {
public:
    double at_gun = 8, beside = 3, off_map = 300;         // metres from the gun
    bool serves(EntityKey man, EntityKey gun, bool stepped, bool placed, double metres);
    void clear() { seen_.clear(); }

private:
    std::unordered_map<EntityKey, EntityKey> seen_;       // the man -> the gun he was at
};

// A man who serves a gun and is away from it: told once as he goes, once when he is back.
class CrewWatch {
public:
    double away_at = 8, back_at = 4;        // metres from the gun
    enum class Says { Nothing, Left, Back };
    Says look(EntityKey man, EntityKey gun, double metres);
    void forget(EntityKey man) { away_.erase(man); }
    void clear() { away_.clear(); }
    size_t away() const { return away_.size(); }

private:
    std::unordered_map<EntityKey, EntityKey> away_;       // the man -> the gun he is away from
};

}  // namespace fl
