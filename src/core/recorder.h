// The recorder: every log line of this game (the detail level too, which the log file leaves out) kept in memory for
// the last minutes, and thrown away unless someone reports a problem (sim/systems/report_system.h). Then it is the
// record of what this game saw, cut to the minutes asked for.
// Two lanes, each with its own room: the log's lines, and what every unit did (sim/unit_log.h) - far more lines, which
// would push the log's out.
#pragma once
#include "types.h"
#include <string>

namespace fl {

enum class Lane { Log, Units };

// a line as the log writes it ("  1234.567 info  text"), at its time (now_seconds); called by logf for every level
void recorder_add(double t, const std::string &line, Lane lane = Lane::Log);
// the lines of the last `seconds`, oldest first, at most max_bytes (the newest kept when it is more)
std::string recorder_take(double now, double seconds, size_t max_bytes, Lane lane = Lane::Log);
// the same for a program that has just crashed: false when the recorder is in use and stays so for wait_ms (the crash
// may be in the thread that holds it)
bool recorder_try_take(double now, double seconds, size_t max_bytes, Lane lane, std::string &out, unsigned wait_ms = 300);
void recorder_clear();                                      // both lanes
// how long lines are kept, and how much at most (the oldest go first)
void recorder_limits(double keep_seconds, size_t max_bytes, Lane lane = Lane::Log);
size_t recorder_bytes(Lane lane = Lane::Log);

}  // namespace fl
