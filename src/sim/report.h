// Problem reports. A player who sees something wrong presses F8 (or REPORT in the lobby) and says what in a line; the
// host's game then gathers the last minutes of every game's recorder (core/recorder.h): its own, and each player's,
// asked for with MSG_REPORT_ASK and sent back as a file (with MSG_REPORT_ANSWER: whether, and the clock offset that puts
// that game's times on the host's clock). Every side of the same minutes ends in one zip (report_zip): the developer
// sees where the games began to differ (tools/report_view.html). Older games ignore these messages: their part says
// "no answer".
//
// Nothing leaves a game uncleaned (clean_log): passwords and keys, public IP addresses and Steam ids are taken out on
// the player's own PC. A player is asked each time (SEND / ALWAYS / NO, [report] share), unless he reported himself.
#pragma once
#include "../core/types.h"
#include "../core/zip.h"
#include "../net/serialize.h"
#include <string>
#include <vector>

namespace fl {

struct ReportRequestMsg {            // MSG_REPORT_REQUEST: joining game -> host, a player reports
    std::string note;
    template <class S> bool serialize(S &s) { FL_SER(s.string(note, 300)); return true; }
};

struct ReportAskMsg {                // MSG_REPORT_ASK: host -> every joining game
    u32 id = 0;
    u32 by_slot = 0;                 // who reported (his own game sends without asking him)
    std::string by, note;
    u64 host_us = 0;                 // the host's clock when it asked (microseconds): each game's offset to it
    u32 seconds = 600;               // how much of the recorder
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(id));
        FL_SER(s.uint(by_slot, 0, 255));
        FL_SER(s.string(by, 40));
        FL_SER(s.string(note, 300));
        FL_SER(s.u64_(host_us));
        FL_SER(s.uint(seconds, 1, 3600));
        return true;
    }
};

struct ReportAnswerMsg {             // MSG_REPORT_ANSWER: joining game -> host; when sent, the recording follows as a file
    enum { Sending = 0, Declined = 1 };
    u32 id = 0;
    u8 status = Sending;
    i32 offset_ms = 0;               // add to this game's times to put them on the host's clock
    std::string version;             // its FrontLink
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.u32_(id));
        FL_SER(s.uint(status, 0, 3));
        FL_SER(s.sint(offset_ms, -1000000000, 1000000000));
        FL_SER(s.string(version, 15));
        return true;
    }
};

// the file id a game's recording travels with (FileTransferSystem; the lobby's are 1..2 << 24, the operation's 3 << 24)
inline u32 report_file_id(u32 report) { return 0x52000000u | (report & 0xffffff); }
inline bool is_report_file(u32 id) { return (id >> 24) == 0x52; }

// A game that crashed keeps a dump and its recording (engine/crash_dump.h); they go to the host of the next game its
// player joins, as files with these ids (older hosts take the file and drop it).
inline u32 crash_file_id(u32 n) { return 0x53000000u | (n & 0xffffff); }
inline bool is_crash_file(u32 id) { return (id >> 24) == 0x53; }
// The name the host keeps a player's crash file under: "frontlink_crash_from_<player>_<the rest of its name>". "" for a
// name that is not a crash file's ("frontlink_crash_" + letters, digits and _ + ".dmp" or ".log"): it comes from
// another PC and names a file on this one.
std::string crash_file_name(const std::string &name, const std::string &player);

// passwords, keys and tokens ("password = x" keeps its key), public IPv4 addresses (x.x.x.<last>; LAN and loopback
// addresses stay: they tell about LAN problems) and Steam ids (steam-<hash>, the same one for the same id in a report)
std::string clean_log(const std::string &text);

// this game's recording: the log's lines, then what every unit did (core/recorder.h), each with its own room
std::string take_whole_recording(double now, double seconds, size_t log_bytes, size_t unit_bytes);

// A battle runs in a program of its own, and its recorder goes with it. So it is kept in a file as that program ends, and a
// report made in the menus afterwards has it too. zero: the PC's clock, in seconds, when the program's own clock
// (now_seconds) was 0 - the next program turns the times into its own (those before its start are below 0).
std::string recording_to_keep(const std::string &text, double zero);
// "" when it is not one, or its last line is older than max_age seconds
std::string recording_kept(const std::string &file, double zero, double now, double max_age);

struct ReportPart {
    int slot = 0;                    // 0: the host
    std::string who, version;
    std::string status;              // "sent", "declined", "no answer", "left the game"
    double offset = 0;               // seconds added to its times to put them on the host's clock
    std::string text;                // its recording, cleaned
};

struct Report {
    u32 id = 0;
    std::string note, by, created;   // created: UTC, "2026-12-11 14:32:05"
    double host_time = 0;            // the host's clock (log times) when it was reported
    std::string game_build, mode, frontlink;
    std::vector<ReportPart> parts;
};

// report.json (for report_view.html), summary.txt (to read), and one .log per game
std::vector<u8> report_zip(const Report &r);
std::string report_summary(const Report &r);
std::string json_text(const std::string &s);           // a JSON string literal

}  // namespace fl