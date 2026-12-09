#include "sight_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>

namespace fl {

static const size_t kPerMessage = 512;

void SightSystem::set_access(ISight *a)
{
    if (access_ && using_ && a != access_) access_->use(nullptr);
    access_ = a;
    using_ = false;
    dirty_ = have_;
}

void SightSystem::on_player_joined(Session &s, int slot, bool)
{
    sent_.erase(slot);                             // all of his side's list again
    if (s.is_client()) {
        held_.clear();                             // (a new host, or the same again: its list comes whole)
        have_ = false;
        dirty_ = true;
    }
}

// ---------------------------------------------------------------- host
void SightSystem::send_list(Session &s, int slot, const std::vector<SightEntry> &list)
{
    auto known = sent_.find(slot);
    bool whole = known == sent_.end();
    std::unordered_map<EntityKey, SightEntry> &had = sent_[slot];
    std::vector<SightEntry> diff;
    std::unordered_map<EntityKey, SightEntry> now;
    now.reserve(list.size());
    for (const SightEntry &e : list) {
        now[e.unit] = e;
        auto it = had.find(e.unit);
        if (whole || it == had.end() || !(it->second == e)) diff.push_back(e);
    }
    if (!whole)
        for (auto &kv : had)
            if (!now.count(kv.first)) diff.push_back({ kv.first, 0, 0 });       // gone from the list
    if (diff.empty() && !whole) return;
    std::sort(diff.begin(), diff.end(), [](const SightEntry &x, const SightEntry &y) { return x.unit < y.unit; });
    size_t at = 0;
    do {
        SightMsg msg;
        msg.list = list_;
        msg.whole = whole && at == 0;
        size_t n = std::min(kPerMessage, diff.size() - at);
        msg.entries.assign(diff.begin() + at, diff.begin() + at + n);
        if (!s.send_msg(slot, CH_EVENTS, MSG_SIGHT, msg)) {
            sent_.erase(slot);                     // (not queued: he gets all of it next time)
            return;
        }
        stats_.sent++;
        stats_.entries_sent += n;
        at += n;
    } while (at < diff.size());
    had.swap(now);
}

void SightSystem::net_tick(Session &s, double now)
{
    if (s.is_host() && access_ && !s.remote_slots().empty()) {
        u32 g = access_->generation();
        if (g && g != generation_) {
            generation_ = g;
            list_++;
            const Authority &auth = s.authority();
            auto host_side = auth.side_of_slot.find(kHostSlot);
            std::vector<SightEntry> lists[2];
            bool built[2] = { false, false };
            for (int slot : s.remote_slots()) {
                auto side = auth.side_of_slot.find(slot);
                bool own = !auth.versus || side == auth.side_of_slot.end() || host_side == auth.side_of_slot.end() ||
                           side->second == host_side->second;
                if (!built[own]) {
                    built[own] = true;
                    if (!access_->build(own, lists[own])) lists[own].clear();
                    stats_.lists_built++;
                }
                std::unordered_map<EntityKey, double> &seen = seen_[slot];
                for (const SightEntry &e : lists[own]) seen[e.unit] = now;
                listed_[slot] = true;
                send_list(s, slot, lists[own]);
            }
        }
    }
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.lists_built != b.lists_built)
        FL_INFO("sight: %.0f s: %llu lists built for the other players' sides, %llu changes sent (%llu messages)", report_every,
                a.lists_built - b.lists_built, a.entries_sent - b.entries_sent, a.sent - b.sent);
    if (a.received != b.received)
        FL_INFO("sight: %.0f s: %llu of the host's list changes received; %zu enemies spotted in it now; used %llu times",
                report_every, a.received - b.received, held_.size(), a.used - b.used);
    reported_ = stats_;
}

int SightSystem::other_sees(Session &s, int slot, EntityKey key) const
{
    if (!s.is_host()) return -1;
    auto l = listed_.find(slot);
    if (l == listed_.end()) return -1;
    if (s.authority().commands(slot, key)) return 1;
    auto p = seen_.find(slot);
    if (p == seen_.end()) return 0;
    auto it = p->second.find(key);
    return it != p->second.end() && s.now() - it->second < keep_seen ? 1 : 0;
}

// ---------------------------------------------------------------- joining game
bool SightSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type != MSG_SIGHT) return false;
    SightMsg msg;
    if (!decode(m.data, msg)) return true;
    if (from != kHostSlot || !s.is_client()) {
        stats_.not_host++;
        return true;
    }
    if (msg.whole) held_.clear();
    for (const SightEntry &e : msg.entries) {
        if (!e.a && !e.b) held_.erase(e.unit);
        else held_[e.unit] = e;
    }
    stats_.received += msg.entries.size();
    have_ = true;
    dirty_ = true;
    return true;
}

void SightSystem::pre_step(Session &s, double)
{
    if (!access_ || !s.is_client()) return;
    bool want = have_ && s.connected();
    if (want && (dirty_ || !using_)) {
        std::vector<SightEntry> list;
        list.reserve(held_.size());
        for (auto &kv : held_) list.push_back(kv.second);
        std::sort(list.begin(), list.end(), [](const SightEntry &x, const SightEntry &y) { return x.unit < y.unit; });
        access_->use(&list);
        using_ = true;
        stats_.used++;
    } else if (!want && using_) {                  // no host: this game spots for itself again
        access_->use(nullptr);
        using_ = false;
        stats_.own_again++;
    }
    dirty_ = false;
}

}  // namespace fl
