// Crash dumps: when the game crashes while FrontLink is in it, a small minidump (the threads' stacks, no heap: full-memory
// dumps run to gigabytes) goes to out\frontlink_crash_<date>_<pid>.dmp beside FrontLink's log, and the log says where
// the crash was. Nothing is sent anywhere: a player attaches the file to a bug report himself. The newest 5 are kept.
//
// The game, or a program it loads, may put its own crash handler in later: keep() puts FrontLink's back in front of it
// (and still hands the crash on to it after writing the dump).
#pragma once
#include <string>

struct _EXCEPTION_POINTERS;

namespace fl {

void crash_dump_install(const std::string &dir, const char *program);
void crash_dump_keep();              // now and then from the game's frame
void crash_dump_remove();

// The dump itself (also for tests: ep may be null - then this thread's own state). The written path in *file.
bool write_crash_dump(const std::string &dir, const char *program, _EXCEPTION_POINTERS *ep, std::string *file = nullptr);
// Deletes all but the newest `keep` frontlink_crash_*.dmp in dir; returns how many are left.
int prune_crash_dumps(const std::string &dir, int keep = 5);

}  // namespace fl
