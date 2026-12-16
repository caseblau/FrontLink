// Problem reports (report.h) in a session: every game samples its line once a second into the recorder; a report
// gathers every game's recording at the host.
//   Host: report() (or a player's MSG_REPORT_REQUEST) takes its own recording and asks every player for theirs; when all
//         have answered, sent or declined (or `wait` has gone by: an older FrontLink does not answer) on_report gets the
//         whole report.
//   Joining game: report() asks the host to gather; the host's question is answered by share (Yes: sent, No: declined,
//         Ask: pending_from() names who asks until answer() is called; unanswered for `wait`: declined).
#pragma once
#include "../system.h"
#include "../messages.h"
#include "../report.h"
#include <functional>
#include <map>
#include <string>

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

private:
    void start(Session &s, int by_slot, const std::string &note);
    void send_part(Session &s, const ReportAskMsg &ask);
    void finish(Session &s);
    void sample(Session &s);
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
};

}  // namespace fl