#include "force_system.h"
#include "../messages.h"
#include "../session.h"
#include "../../core/log.h"

namespace fl {

void ForceSystem::on_player_joined(Session &s, int slot, bool)
{
    if (s.is_host()) told_.erase(slot);
    else { says_ = ForceBattleMsg(); send_ = !mine_.picks.empty(); }
}

void ForceSystem::on_player_left(Session &s, int slot)
{
    if (!s.is_host()) return;
    forces_.erase(slot);
    told_.erase(slot);
}

bool ForceSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type == MSG_FORCE) {
        ForceMsg f;
        if (!s.is_host() || from <= 0 || from >= 64 || !decode(m.data, f)) return true;
        forces_[from] = f.force;
        FL_INFO("force: %s picked %s", s.player_name(from).c_str(), force_label(f.force).c_str());
        return true;
    }
    if (m.type == MSG_FORCE_BATTLE) {
        ForceBattleMsg b;
        if (s.is_client() && from == kHostSlot && decode(m.data, b)) says_ = b;
        return true;
    }
    return false;
}

void ForceSystem::net_tick(Session &s, double)
{
    if (s.is_host()) {
        for (int slot : s.remote_slots()) {
            ForceBattleMsg b;
            b.open = open_;
            if (open_) {
                b.battle = battle_;
                const Force *f = of(slot);
                if (f && force_fits(*f, battle_, b.why)) b.taken = (u32)picks_for(*f, battle_.size).size();
            }
            auto t = told_.find(slot);
            if (t == told_.end() ? !open_ : t->second == b) continue;       // (nothing to say, or said already)
            told_[slot] = b;
            s.send_msg(slot, CH_EVENTS, MSG_FORCE_BATTLE, b);
        }
        return;
    }
    if (!send_ || !s.connected()) return;
    send_ = false;
    ForceMsg f;
    f.force = mine_;
    s.send_msg(kHostSlot, CH_EVENTS, MSG_FORCE, f);
}

void ForceSystem::set_battle(bool open, const ForceBattle &b)
{
    open_ = open;
    battle_ = open ? b : ForceBattle();
}

const Force *ForceSystem::of(int slot) const
{
    auto it = forces_.find(slot);
    return it == forces_.end() ? nullptr : &it->second;
}

const Force *ForceSystem::chosen(int *slot) const
{
    std::string why;
    if (open_)
        for (auto &f : forces_)
            if (force_fits(f.second, battle_, why)) {
                if (slot) *slot = f.first;
                return &f.second;
            }
    return nullptr;
}

void ForceSystem::offer(const Force &f)
{
    mine_ = f;
    send_ = !f.picks.empty();
}

}  // namespace fl
