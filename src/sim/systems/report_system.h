// Problem reports (report.h) in a session: every game samples its line once a second into the recorder; a report
// gathers every game's recording at the host.
//   Host: report() (or a player's MSG_REPORT_REQUEST) takes its own recording and asks every player for theirs; when all
//         have answered, sent or declined (or `wait` has gone by: an older FrontLink does not answer) on_report gets the
//         whole report.
//   Joining game: report() asks the host to gather; the host's question is answered by share (Yes: sent, No: declined,
//         Ask: pending_from() names who asks until answer() is called; unanswered for `wait`: declined).
// Crash data. A game that crashed cannot answer, and its side of those minutes was lost. It keeps a dump and its
// recording beside its log (engine/crash_dump.h), and the next game its player joins hands them to the host:
//   Joining game: a little after joining, crash_files names what no host has had yet. By `share` it goes at once (Yes),
//         not at all (No), or the player is asked (crash_pending() until answer(); unanswered for three times `wait`:
//         not now, asked again in the next game). crash_done: the file went, or the player said no - not again.
//   Host: on_crash_file gets each file under the name it is kept by (report.h crash_file_name).
#pragma once
#include "../system.h"
#include "../messages.h"
#include "../report.h"
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace fl {

class ReportSystem : public ISystem {
public:
    enum class Share { Ask, Yes, No };

    const char *name() const override { return "report"; }
    void on_start(Session &s) override;
    void on_player_left(Session &s, int slot) override;
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;

    void report(Session &s, const std::string &note);
    const std::string &pending_from() const { return pending_from_; }
    void answer(Session &s, bool send);
    std::string status(double now) const { return now - status_at_ < 12 ? status_ : std::string(); }
    bool collecting() const { return collecting_; }
    bool crash_pending() const { return crash_ask_; }

    Share share = Share::Ask;
    std::string version;                     // this game's FrontLink
    std::string game_build, mode;            // for the report's summary (host)
    double seconds = 600;                    // how much of each recorder a report takes
    size_t max_bytes = 1536u << 10;          // and at most this much of it (the newest)
    size_t max_unit_bytes = 3u << 20;        // and of what every unit did (sim/unit_log.h)
    double wait = 45;                        // how long the host waits for the players' answers
    double sample_every = 1.0;
    float fps = 0;                           // the runtime's, for the samples
    // the recording (default: the recorder's last `seconds`); clean_log is applied to it
    std::function<std::string(double seconds, size_t max_bytes)> take_recording;
    std::function<std::string()> battle_before;            // the battle that ended before this program: goes first
    std::function<void(Report &)> on_report;               // host: complete
    std::function<std::string()> utc_now;                  // "2026-12-11 14:32:05" (default: the system clock)
    // crash data (above). The names are file names without a path; a .log is cleaned again before it goes and as it comes
    std::function<std::vector<std::string>()> crash_files;
    std::function<bool(const std::string &name, std::vector<u8> &data)> crash_read;
    std::function<void(const std::string &name)> crash_done;
    std::function<void(int slot, const std::string &name, std::vector<u8> &data)> on_crash_file;      // host
    double crash_after = 5;                  // so long after joining (what the game itself needs goes first)
    static const size_t kMaxCrashFile = 24u << 20;

private:
    void start(Session &s, int by_slot, const std::string &note);
    void send_part(Session &s, const ReportAskMsg &ask);
    void finish(Session &s);
    void sample(Session &s);
    void crash_tick(Session &s, double now);
    void send_crash(Session &s);
    std::string recording(Session &s);
    void say(const std::string &text, double now) { status_ = text; status_at_ = now; }

    u32 next_id_ = 1;
    bool collecting_ = false;
    Report report_;
    std::map<int, size_t> part_of_;          // slot -> its part in report_
    double started_at_ = 0, next_sample_ = 0;
    // joining game
    ReportAskMsg pending_;
    std::string pending_from_;
    double pending_at_ = 0;
    std::string status_;
    double status_at_ = -100;
    std::vector<std::string> crash_names_;                   // found, and not sent yet
    std::vector<std::pair<u32, std::string>> crash_going_;   // on their way: file id, name
    bool crash_looked_ = false, crash_ask_ = false;
    double crash_at_ = -1, crash_ask_at_ = 0;
    u32 crash_next_ = 1;
};

}  // namespace fl