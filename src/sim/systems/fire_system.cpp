#include "fire_system.h"
#include "../session.h"
#include "../../core/log.h"
#include <algorithm>

namespace fl {

static const size_t kMaxIn = 1 << 16;

void FireSystem::set_access(IFires *a)
{
    if (access_ && following_ && a != access_) access_->follow(false);
    access_ = a;
    following_ = false;
    in_.clear();
}

// ---------------------------------------------------------------- host
void FireSystem::net_tick(Session &s, double now)
{
    if (access_ && s.is_host()) {
        std::vector<FireStart> out;
        access_->started(out);                      // (taken every tick: none piles up without players)
        if (!out.empty() && !s.remote_slots().empty()) {
            size_t players = s.remote_slots().size();
            for (size_t at = 0; at < out.size(); at += kMaxFiresPerMessage) {
                FiresMsg m;
                m.fires.assign(out.begin() + at, out.begin() + std::min(out.size(), at + kMaxFiresPerMessage));
                stats_.bytes += encode(m).size() * players;
                stats_.sent += m.fires.size() * players;
                stats_.messages++;
                s.broadcast_msg(CH_EVENTS, MSG_FIRES, m);
            }
        }
    }
    if (now < next_report_) return;
    next_report_ = now + report_every;
    const Stats &a = stats_, &b = reported_;
    if (a.sent != b.sent || a.started != b.started)
        FL_INFO("fires: %.0f s: %llu fires on open ground sent (%llu bytes); %llu of the host's started here, %llu not, %llu "
                "came outside the battle", report_every, a.sent - b.sent, a.bytes - b.bytes, a.started - b.started,
                a.failed - b.failed, a.late - b.late);
    reported_ = stats_;
}

// ---------------------------------------------------------------- joining game
bool FireSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type != MSG_FIRES) return false;
    FiresMsg msg;
    if (!decode(m.data, msg)) return true;
    if (from != kHostSlot || !s.is_client()) { stats_.not_host++; return true; }
    stats_.received += msg.fires.size();
    if (in_.size() < kMaxIn) in_.insert(in_.end(), msg.fires.begin(), msg.fires.end());
    return true;
}

void FireSystem::pre_step(Session &s, double)
{
    if (!access_ || !s.is_client()) return;
    IWorld *w = s.world();
    bool follow = s.connected() && w && w->in_battle();
    if (follow != following_) {
        access_->follow(follow);
        following_ = follow;
    }
    if (in_.empty()) return;
    if (!follow) {                                  // (a fire from a battle that is not this game's now)
        stats_.late += in_.size();
        in_.clear();
        return;
    }
    std::vector<FireStart> in;
    in.swap(in_);
    for (const FireStart &f : in) {
        if (access_->start(f)) stats_.started++;
        else stats_.failed++;
    }
}

}  // namespace fl
