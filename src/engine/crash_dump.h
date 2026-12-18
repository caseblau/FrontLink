// Crash dumps: when the game crashes while FrontLink is in it, a small minidump goes to
// out\frontlink_crash_<program>_<date>_<time>_<pid>.dmp beside FrontLink's log, and the log says where the crash was. It
// holds the threads' stacks and the memory the crash's own registers point at (some tens of KB each: the lists and
// records the crashing code was reading), not the heap: full-memory dumps run to gigabytes. Stacks alone named the place
// of the two crashes of 2026-12-18 (the game's spotting code reading a pair of numbers where a pointer belongs) and not
// what had been written there. The game's recording of its last minutes (core/recorder.h, cleaned as a report's is)
// goes beside the dump, as <the same name>.log: a crashed game cannot answer when a report is gathered, and its side of
// those minutes was lost. The newest 5 crashes are kept.
// A player attaches the files to a bug report himself, or his game hands them to the host of the next game he joins
// (sim/systems/report_system.h: he is asked first).
//
// The game, or a program it loads, may put its own crash handler in later: keep() puts FrontLink's back in front of it
// (and still hands the crash on to it after writing the dump).
#pragma once
#include <string>

struct _EXCEPTION_POINTERS;

namespace fl {

// recording_seconds: how much of the recorder goes beside a dump (0: none)
void crash_dump_install(const std::string &dir, const char *program, double recording_seconds = 0);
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
// Deletes all but the newest `keep` frontlink_crash_*.dmp in dir, each with its .log; returns how many are left.
int prune_crash_dumps(const std::string &dir, int keep = 5);
// the recording kept beside a dump: "x.dmp" -> "x.log"
std::string crash_log_path(const std::string &dump_path);
// Writes it: the recorder's last `seconds`, cleaned (sim/report.h). False when there is nothing to write, the recorder
// is in use by a thread that does not let go (the crash may be in it), or the file cannot be written.
bool write_crash_recording(const std::string &dump_path, double seconds);

}  // namespace fl
