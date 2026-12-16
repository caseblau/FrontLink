// What every unit does, read from the game for the recorder (sim/unit_log.h): twice a second each soldier, gun and
// vehicle, once a second each squad, and the moment the game changes what a gun's crew member does.
//
// Only reads. The fields are the database's ([record.<man|vehicle|squad>.<build>]); a build without them still has the
// places, speeds, conditions and seats. man_before / man_after are called around the game's own step of a soldier and
// squads before its watch of the crews (engine_commander.cpp has both hooks), on the game's threads.
#pragma once
#include "gamedb.h"
#include "../game/engine_world.h"
#include "../sim/unit_log.h"

namespace fl {

class EngineUnitLog {
public:
    EngineUnitLog(const GameDb &db, EngineWorld &world);
    ~EngineUnitLog();
    void update(double now);

    static void man_before(const char *man);
    // held: FrontLink kept him at his gun this step (commander.h keep_at_gun), and his suppression and flight before that
    static void man_after(const char *man, bool held, float suppression, u8 runs);
    static void squads(const char *divisions);

private:
    std::vector<LogField> read_fields(const char *what) const;
    void values(const char *object, const std::vector<LogField> &fields, std::vector<double> &out);
    void resolve(const std::vector<LogField> &fields, const std::vector<u64> &raw, std::vector<double> &out);
    void tell_changes(double now);
    void tell_squads(double now);
    const GameDb &db_;
    EngineWorld &world_;
    UnitLog log_, squads_log_;
    CrewSeats seats_;
    CrewWatch crews_;
    size_t vehicle_ = 0, station_ = 0;
    double next_ = 0, next_squads_ = 0, told_since_ = 0;
    u32 told_ = 0, untold_ = 0;
    std::unordered_map<u32, u32> squad_ids_;              // a squad's place in the game's list -> its id
    std::vector<UnitInfo> units_;
};

}  // namespace fl
