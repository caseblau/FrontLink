#include "chat_system.h"
#include "../session.h"
#include "../../core/log.h"
#include "../../core/utf8.h"

namespace fl {

void ChatSystem::add_line(int from, const std::string &name, const std::string &text)
{
    lines_.push_back({ from, name, text });
    while (lines_.size() > 100) lines_.pop_front();
    FL_INFO("chat: <%s> %s", name.c_str(), text.c_str());
}

std::string shown_name(Session &s, int slot)
{
    if (slot != kHostSlot && !s.is_host())
        if (auto *chat = s.system<ChatSystem>())
            for (auto &e : chat->roster().players) if (e.slot == slot) return e.name;
    return s.player_name(slot);
}

void ChatSystem::say(Session &s, const std::string &text)
{
    if (text.empty()) return;
    ChatMsg m;
    m.from = (u8)(s.local_slot() < 0 ? 0 : s.local_slot());
    m.text = utf8_cut(text, 200);
    if (s.is_host()) {
        add_line(kHostSlot, s.player_name(kHostSlot), m.text);
        s.broadcast_msg(CH_EVENTS, MSG_CHAT, m);
    } else {
        s.send_msg(kHostSlot, CH_EVENTS, MSG_CHAT, m);      // shown when the host's relay comes back
    }
}

bool ChatSystem::on_message(Session &s, int from, const ReceivedMessage &m)
{
    if (m.type == MSG_CHAT) {
        ChatMsg c;
        if (!decode(m.data, c)) return true;
        if (s.is_host()) {
            c.from = (u8)from;                               // the host says who spoke, not the sender
            add_line(from, s.player_name(from), c.text);
            s.broadcast_msg(CH_EVENTS, MSG_CHAT, c);
        } else {
            std::string name = "player " + std::to_string(c.from);
            for (const auto &p : roster_.players) if (p.slot == c.from) name = p.name;
            add_line(c.from, name, c.text);
        }
        return true;
    }
    if (m.type == MSG_ROSTER) {
        if (!s.is_host()) decode(m.data, roster_);
        return true;
    }
    return false;
}

void ChatSystem::net_tick(Session &s, double now)
{
    if (!s.is_host() || (!roster_dirty_ && now < next_roster_)) return;
    roster_dirty_ = false;
    next_roster_ = now + 1.0;
    RosterMsg r;
    RosterEntry host;
    host.slot = kHostSlot;
    host.name = s.player_name(kHostSlot);
    host.flags = 1;
    r.players.push_back(host);
    for (int slot : s.remote_slots()) {
        RosterEntry e;
        e.slot = (u8)slot;
        e.name = s.player_name(slot);
        e.side = s.player_wanted_side(slot);
        e.flags = 1;
        if (Connection *c = s.connection(slot)) e.ping_ms = (u16)clamp(c->stats().rtt * 1000.0, 0.0, 9999.0);
        r.players.push_back(e);
    }
    roster_ = r;
    s.broadcast_msg(CH_LATEST, MSG_ROSTER, r);
}

}  // namespace fl
