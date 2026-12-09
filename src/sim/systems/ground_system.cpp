#include "ground_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>

namespace fl {

static const size_t kPerMessage = 2048;

void GroundSystem::set_access(IGround *a)
{
    if (access_ && following_ && a != access_) access_->follow(false);
    access_ = a;
    following_ = false;
}

void GroundSystem::on_player_joined(Session &s, int slot, bool)
{
    sent_.erase(slot);                              // every cell again
    if (s.is_client()) held_.clear();               // (the host's, whole, comes next)
}

// ---------------------------------------------------------------- host
void GroundSystem::send_changes(Session &s, const std::vector<u32> &now)
{
    for (int slot : s.remote_slots()) {
        std::vector<u32> &had = sent_[slot];
        bool whole = had.size() != now.size();
        std::vector<u32> changed;
        for (u32 i = 0; i < (u32)now.size(); i++)
            if (whole || had[i] != now[i]) changed.push_back(i);
        if (changed.empty()) continue;
        size_t at = 0;
        bool ok = true;
        do {
            GroundMsg msg;
            msg.cells = (u32)now.size();
            msg.whole = whole && at == 0;
            size_t end = std::min(changed.size(), at + kPerMessage);
            for (size_t k = at; k < end; k++) {
                u32 h = now[changed[k]];
                auto it = std::find(msg.holders.begin(), msg.holders.end(), h);
                if (it == msg.holders.end()) {
                    if (msg.holders.size() >= 16) { end = k; break; }        // (a message names 16 holders at most)
                    msg.holders.push_back(h);
                    it = msg.holders.end() - 1;
                }
                msg.changes.push_back({ changed[k], (u8)(it - msg.holders.begin()) });
            }
            if (!s.send_msg(slot, CH_EVENTS, MSG_GROUND, msg)) { ok = false; break; }
            stats_.messages++;
            stats_.changes_sent += end - at;
            at = end;
        } while (at < changed.size());
        if (ok) had = now;
        else sent_.erase(slot);                     // (not queued: all of it next time)
    }
}

void GroundSystem::flush(Session &s)
{
    if (!s.is_host() || !access_ || s.remote_slots().empty()) return;
    std::vector<u32> now;
    if (!access_->cells(now) || now.empty() || now.size() > kMaxCells) return;
    stats_.scans++;
    send_changes(s, now);
}

void GroundSystem::net_tick(Session &s, double now)
{
    if (s.is_host() && now >= next_scan_) {
        next_scan_ = now + scan_every;
        IWorld *w = s.world();
        if (w && w->in_battle()) flush(s);
    }
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.changes_sent != b.changes_sent || a.taken != b.taken || a.received != b.received)
        FL_INFO("ground: %.0f s: %llu cells' holders sent; %llu received, %llu cells taken here as the host has them",
                report_every, a.changes_sent - b.changes_sent, a.received - b.received, a.taken - b.taken);
    reported_ = stats_;
}

// ---------------------------------------------------------------- joining game
bool GroundSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type != MSG_GROUND) return false;
    GroundMsg msg;
    if (!decode(m.data, msg)) return true;
    if (from != kHostSlot || !s.is_client()) { stats_.not_host++; return true; }
    if (msg.whole || held_.size() != msg.cells) held_.assign(msg.cells, 0);
    for (auto &c : msg.changes) held_[c.first] = msg.holders[c.second];
    stats_.received += msg.changes.size();
    dirty_ = true;
    return true;
}

void GroundSystem::apply_now(Session &s)
{
    if (!access_ || !s.is_client() || held_.empty()) return;
    std::vector<u32> here;
    if (!access_->cells(here)) return;
    if (here.size() != held_.size()) {             // (another map: nothing to match cell by cell)
        if (!stats_.other_map++)
            FL_WARN("ground: the host's map has %zu cells, this one %zu - each game keeps its own ground", held_.size(), here.size());
        return;
    }
    stats_.taken += access_->hold(held_.data(), (u32)held_.size());
    dirty_ = false;
}

void GroundSystem::pre_step(Session &s, double)
{
    if (!access_ || !s.is_client()) return;
    IWorld *w = s.world();
    bool follow = s.connected() && !held_.empty() && w && w->in_battle();
    if (follow != following_) {                     // (without a host this game takes its own ground again)
        access_->follow(follow);
        following_ = follow;
    }
    if (follow) apply_now(s);                       // (every step: a capture the host made but this game's routine refused waits)
}

}  // namespace fl
