#include "report_system.h"
#include "../session.h"
#include "../net_detail.h"
#include "../../core/clock.h"
#include "../../core/log.h"
#include "clock_system.h"
#include "drift_system.h"
#include "file_transfer.h"
#include <cstddef>
#include <cstdio>
#include <ctime>

namespace fl {

static std::string system_utc()
{
    time_t t = time(nullptr);
    tm g;
    gmtime_s(&g, &t);
    char b[32];
    strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &g);
    return b;
}

void ReportSystem::on_start(Session &s)
{
    if (auto *ft = s.system<FileTransferSystem>())
        ft->listen([this, &s](int from, u32 id, const std::string &, std::vector<u8> &data) {
            if (!s.is_host() || !is_report_file(id) || !collecting_ || id != report_file_id(report_.id)) return;
            auto it = part_of_.find(from);
            if (it == part_of_.end()) return;
            ReportPart &p = report_.parts[it->second];
            // a player's own game cleaned it; cleaned here again (an older or changed game may not have)
            p.text = clean_log(std::string(data.begin(), data.end()));
            p.status = "sent";
            FL_INFO("report %u: %s's recording is here (%u KB)", report_.id, p.who.c_str(), (unsigned)(data.size() / 1024));
        });
    if (auto *ft = s.system<FileTransferSystem>())
        ft->listen([this, &s](int from, u32 id, const std::string &name, std::vector<u8> &data) {
            if (!s.is_host() || !is_crash_file(id)) return;
            const std::string who = s.player_name(from), keep = crash_file_name(name, who);
            if (keep.empty() || data.empty() || data.size() > kMaxCrashFile) {
                FL_WARN("report: %s's game sent a crash file that is not one (%u KB) - not kept", who.c_str(), (unsigned)(data.size() / 1024));
                return;
            }
            if (!keep.compare(keep.size() - 4, 4, ".log")) {
                const std::string clean = clean_log(std::string(data.begin(), data.end()));
                data.assign(clean.begin(), clean.end());
            }
            FL_WARN("report: %s's game crashed in an earlier session - its crash data is here: %s (%u KB)", who.c_str(), keep.c_str(),
                    (unsigned)(data.size() / 1024));
            if (on_crash_file) on_crash_file(from, keep, data);
            say(who + "'s game crashed earlier - its crash data is in out\\frontlink_reports", s.now());
        });
    next_sample_ = 0;
}

static bool is_log_name(const std::string &name) { return name.size() > 4 && !name.compare(name.size() - 4, 4, ".log"); }

void ReportSystem::send_crash(Session &s)
{
    auto *ft = s.system<FileTransferSystem>();
    size_t bytes = 0;
    for (const std::string &name : crash_names_) {
        std::vector<u8> data;
        if (!ft || !crash_read || !crash_read(name, data) || data.empty() || data.size() > kMaxCrashFile) continue;
        if (is_log_name(name)) {
            const std::string clean = clean_log(std::string(data.begin(), data.end()));
            data.assign(clean.begin(), clean.end());
        }
        const u32 id = crash_file_id(crash_next_++);
        bytes += data.size();
        ft->send_file(s, kHostSlot, id, name, std::move(data));
        crash_going_.push_back({ id, name });
    }
    crash_names_.clear();
    if (crash_going_.empty()) return;
    FL_INFO("report: this game crashed in an earlier session - %u crash files go to the host (%u KB)", (unsigned)crash_going_.size(),
            (unsigned)(bytes / 1024));
    say("Your game's crash data goes to the host...", s.now());
}

void ReportSystem::crash_tick(Session &s, double now)
{
    if (!s.is_client()) return;
    if (!s.connected()) {                       // what was on its way, or asked about, comes up again once joined
        crash_going_.clear();
        crash_names_.clear();
        crash_looked_ = crash_ask_ = false;
        crash_at_ = -1;
        return;
    }
    if (!crash_looked_) {
        if (crash_at_ < 0) crash_at_ = now + crash_after;
        if (now < crash_at_) return;
        crash_looked_ = true;
        crash_names_ = crash_files ? crash_files() : std::vector<std::string>();
        if (crash_names_.empty()) return;
        if (share == Share::Yes) send_crash(s);
        else if (share == Share::No) {
            FL_INFO("report: this game crashed in an earlier session - its crash data stays here ([report] share = no)");
            crash_names_.clear();
        } else {
            crash_ask_ = true;
            crash_ask_at_ = now;
            FL_INFO("report: this game crashed in an earlier session - the player is asked whether its crash data goes to the host");
        }
    }
    if (crash_ask_ && now - crash_ask_at_ > wait * 3) {
        FL_INFO("report: the question about the earlier crash was not answered - asked again in the next game");
        crash_ask_ = false;
        crash_names_.clear();
    }
    auto *ft = s.system<FileTransferSystem>();
    for (size_t i = 0; i < crash_going_.size();) {
        if (ft && ft->sending(kHostSlot, crash_going_[i].first)) { i++; continue; }
        if (crash_done) crash_done(crash_going_[i].second);
        crash_going_.erase(crash_going_.begin() + (std::ptrdiff_t)i);
        if (crash_going_.empty()) {
            FL_INFO("report: this game's crash data went to the host");
            say("The crash data went to the host - thank you", now);
        }
    }
}

void ReportSystem::on_player_left(Session &s, int slot)
{
    if (!collecting_) return;
    auto it = part_of_.find(slot);
    if (it != part_of_.end() && report_.parts[it->second].status == "asked") report_.parts[it->second].status = "left the game";
    (void)s;
}

std::string ReportSystem::recording(Session &s)
{
    (void)s;
    std::string r = battle_before ? battle_before() : std::string();
    r += take_recording ? take_recording(seconds, max_bytes) : take_whole_recording(now_seconds(), seconds, max_bytes, max_unit_bytes);
    return clean_log(r);
}

void ReportSystem::report(Session &s, const std::string &note)
{
    double now = s.now();
    if (s.is_host()) {
        if (collecting_) { say("A report is being gathered already - this one waits until it is done", now); return; }
        start(s, kHostSlot, note);
    } else if (s.is_client() && s.connected()) {
        ReportRequestMsg m;
        m.note = note;
        FL_INFO("report: asked the host to gather every game's recording (\"%s\")", note.c_str());
        s.send_msg(kHostSlot, CH_EVENTS, MSG_REPORT_REQUEST, m);
        say("The host gathers every player's log for your report...", now);
    }
}

void ReportSystem::start(Session &s, int by_slot, const std::string &note)
{
    report_ = Report();
    report_.id = next_id_++;
    report_.note = note;
    report_.by = s.player_name(by_slot);
    report_.created = utc_now ? utc_now() : system_utc();
    report_.host_time = s.now();
    report_.game_build = game_build;
    report_.mode = mode;
    report_.frontlink = version;
    part_of_.clear();
    FL_WARN("report %u by %s: \"%s\" - every game's recording is gathered", report_.id, report_.by.c_str(), note.c_str());
    ReportPart own;
    own.slot = kHostSlot;
    own.who = s.player_name(kHostSlot);
    own.version = version;
    own.status = "sent";
    own.text = recording(s);
    report_.parts.push_back(own);
    ReportAskMsg ask;
    ask.id = report_.id;
    ask.by_slot = (u32)by_slot;
    ask.by = report_.by;
    ask.note = note;
    ask.host_us = (u64)(s.now() * 1e6);
    ask.seconds = (u32)seconds;
    for (int slot : s.remote_slots()) {
        ReportPart p;
        p.slot = slot;
        p.who = s.player_name(slot);
        p.status = "asked";
        part_of_[slot] = report_.parts.size();
        report_.parts.push_back(p);
        s.send_msg(slot, CH_EVENTS, MSG_REPORT_ASK, ask);
    }
    collecting_ = true;
    started_at_ = s.now();
    say(report_.parts.size() > 1 ? "Gathering every player's log for the report..." : "Saving the report...", s.now());
    if (report_.parts.size() == 1) finish(s);
}

void ReportSystem::send_part(Session &s, const ReportAskMsg &ask)
{
    ReportAnswerMsg a;
    a.id = ask.id;
    a.version = version;
    Connection *c = s.connection(kHostSlot);
    double rtt = c ? c->stats().rtt : 0;
    // the host's clock now: when it asked, plus half the round trip, plus the time the question has waited here
    double host_now = ask.host_us / 1e6 + rtt / 2 + (s.now() - pending_at_);
    a.offset_ms = (i32)((host_now - s.now()) * 1000);
    a.status = ReportAnswerMsg::Sending;
    s.send_msg(kHostSlot, CH_EVENTS, MSG_REPORT_ANSWER, a);
    std::string rec = recording(s);
    if (auto *ft = s.system<FileTransferSystem>()) ft->send_file(s, kHostSlot, report_file_id(ask.id), "report.log", std::vector<u8>(rec.begin(), rec.end()));
    FL_INFO("report %u: this game's recording went to the host (%u KB)", ask.id, (unsigned)(rec.size() / 1024));
    say("Your log went to the host for the report - thank you", s.now());
}

void ReportSystem::answer(Session &s, bool send)
{
    if (crash_ask_) {                           // the question about an earlier crash is the one on the screen
        crash_ask_ = false;
        if (send) { send_crash(s); return; }
        for (const std::string &name : crash_names_)
            if (crash_done) crash_done(name);
        crash_names_.clear();
        FL_INFO("report: the player keeps the earlier crash's data here");
        return;
    }
    if (pending_from_.empty()) return;
    pending_from_.clear();
    if (send) { send_part(s, pending_); return; }
    ReportAnswerMsg a;
    a.id = pending_.id;
    a.status = ReportAnswerMsg::Declined;
    a.version = version;
    s.send_msg(kHostSlot, CH_EVENTS, MSG_REPORT_ANSWER, a);
    FL_INFO("report %u: the player did not send this game's recording", pending_.id);
}

bool ReportSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    switch (m.type) {
    case MSG_REPORT_REQUEST: {
        ReportRequestMsg r;
        if (!s.is_host() || !decode(m.data, r)) return true;
        if (collecting_) return true;
        start(s, from, r.note);
        return true;
    }
    case MSG_REPORT_ASK: {
        ReportAskMsg a;
        if (!s.is_client() || from != kHostSlot || !decode(m.data, a)) return true;
        pending_ = a;
        pending_at_ = s.now();
        if ((int)a.by_slot == s.local_slot() || share == Share::Yes) send_part(s, a);
        else if (share == Share::No) {
            pending_from_ = a.by;
            answer(s, false);
        } else {
            pending_from_ = a.by;
            FL_INFO("report %u: %s reported a problem, the player is asked for this game's recording", a.id, a.by.c_str());
        }
        return true;
    }
    case MSG_REPORT_ANSWER: {
        ReportAnswerMsg a;
        if (!s.is_host() || !decode(m.data, a) || !collecting_ || a.id != report_.id) return true;
        auto it = part_of_.find(from);
        if (it == part_of_.end()) return true;
        ReportPart &p = report_.parts[it->second];
        p.version = a.version;
        p.offset = a.offset_ms / 1000.0;
        if (a.status == ReportAnswerMsg::Declined) p.status = "declined";
        else if (p.status == "asked") p.status = "sending";
        return true;
    }
    default: return false;
    }
}

void ReportSystem::finish(Session &s)
{
    collecting_ = false;
    int sent = 0;
    for (auto &p : report_.parts) {
        if (p.status == "asked") p.status = "no answer (an older FrontLink, or the player did not answer)";
        if (p.status == "sending") p.status = "no answer (the recording did not arrive)";
        if (p.status == "sent") sent++;
    }
    FL_INFO("report %u: complete, %d of %u games' recordings", report_.id, sent, (unsigned)report_.parts.size());
    say("Report saved: " + std::to_string(sent) + " of " + std::to_string(report_.parts.size()) + " games' logs", s.now());
    if (on_report) on_report(report_);
}

void ReportSystem::sample(Session &s)
{
    // one line a second of what the line is doing (the overlay's network detail), what went over it, and the frame rate
    std::string line = "sample:";
    char t[96];
    sprintf_s(t, " fps %.0f;", fps);
    line += t;
    for (auto &l : net_detail_lines(s)) line += " " + l + ";";
    if (auto *d = s.system<DriftSystem>()) {
        const DriftSystem::Stats &st = d->stats();
        sprintf_s(t, " drift checks %llu, groups differing %llu, units off %llu, missing %llu;", (unsigned long long)st.groups_checked,
                  (unsigned long long)st.groups_differ, (unsigned long long)st.units_off, (unsigned long long)st.units_missing);
        line += t;
    }
    if (auto *c = s.system<ClockSystem>()) {
        sprintf_s(t, " clock speed %.2f%s;", c->speed(), c->paused() ? " paused" : "");
        line += t;
    }
    auto counts = s.take_counts();
    std::string out, in;
    for (auto &kv : counts) {
        if (kv.second.out) { sprintf_s(t, " %u:%u", kv.first, kv.second.out); out += t; }
        if (kv.second.in) { sprintf_s(t, " %u:%u", kv.first, kv.second.in); in += t; }
    }
    line += " msgs out" + out + "; in" + in;
    for (int slot : s.remote_slots())
        if (Connection *c = s.connection(slot)) {
            const ConnectionStats &st = c->stats();
            sprintf_s(t, "; packets to %d sent %llu lost %llu resent %llu", slot, (unsigned long long)st.packets_sent,
                      (unsigned long long)st.packets_lost, (unsigned long long)st.resends);
            line += t;
        }
    FL_DEBUG("%s", line.c_str());
}

void ReportSystem::net_tick(Session &s, double now)
{
    if (now >= next_sample_) {
        next_sample_ = now + sample_every;
        if (s.connected()) sample(s);
    }
    crash_tick(s, now);
    if (!pending_from_.empty() && now - pending_at_ > wait) {
        FL_INFO("report %u: not answered in time - not sent", pending_.id);
        answer(s, false);
    }
    if (!collecting_) return;
    bool done = true, moving = false;
    auto *ft = s.system<FileTransferSystem>();
    for (auto &kv : part_of_) {
        const ReportPart &p = report_.parts[kv.second];
        if (p.status == "asked" || p.status == "sending") done = false;
        if (p.status == "sending" && ft && ft->receiving(kv.first, report_file_id(report_.id))) moving = true;
    }
    // a recording on its way gets longer (a big one over a slow line)
    if (done || now - started_at_ > (moving ? wait * 6 : wait)) finish(s);
}

}  // namespace fl