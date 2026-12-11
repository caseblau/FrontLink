// The recorder: every log line of this game (the detail level too, which the log file leaves out) kept in memory for
// the last minutes, and thrown away unless someone reports a problem (sim/systems/report_system.h). Then it is the
// record of what this game saw, cut to the minutes asked for.
#pragma once
#include "types.h"
#include <string>

namespace fl {

// a line as the log writes it ("  1234.567 info  text"), at its time (now_seconds); called by logf for every level
void recorder_add(double t, const std::string &line);
// the lines of the last `seconds`, oldest first, at most max_bytes (the newest kept when it is more)
std::string recorder_take(double now, double seconds, size_t max_bytes);
void recorder_clear();
// how long lines are kept, and how much at most (the oldest go first)
void recorder_limits(double keep_seconds, size_t max_bytes);
size_t recorder_bytes();

}  // namespace fl