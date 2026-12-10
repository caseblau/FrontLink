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
// One line naming a crash so that the same crash in many reports reads the same: its hash first (8 hex digits), then
// the exception code, where it happened (module+offset) and up to `frames` callers, e.g.
//   "3f9a12c0 c0000005 basic_network.codelib+0x1a2b3 < basic_network.codelib+0x9f00 < base_main.codelib+0x4410"
// Offsets within modules, not addresses: the same crash has the same line on every machine. Also written, with the
// time, to <dir>\frontlink_last_crash.txt, which the next start reports and "Collect logs" takes.
std::string crash_signature(_EXCEPTION_POINTERS *ep, int frames = 5);
// Safe mode's memory: crashes in a row with FrontLink's own code on the stack, the same crash each time.
// note_crash_streak (from the crash handler): ours - FrontLink's module among the signature's frames. Returns the
// streak now (0: not ours, the streak is over). crash_streak reads it; end_crash_streak ends it (kept as "_used").
int note_crash_streak(const std::string &dir, const std::string &signature, bool ours);
int crash_streak(const std::string &dir, std::string *signature = nullptr);
void end_crash_streak(const std::string &dir);
// Deletes all but the newest `keep` frontlink_crash_*.dmp in dir; returns how many are left.
int prune_crash_dumps(const std::string &dir, int keep = 5);

}  // namespace fl
