// Chat and the player list. A client's chat line goes to the host, which stamps who said it and relays it to everyone
// (so a client cannot speak as someone else). The host sends the roster every second and whenever it changes.
#pragma once
#include "../system.h"
#include "../messages.h"
#include <deque>
#include <string>

namespace fl {

class ChatSystem : public ISystem {
public:
    struct Line { int from; std::string name, text; };

    const char *name() const override { return "chat"; }
    void on_player_joined(Session &, int, bool) override { roster_dirty_ = true; }
    void on_player_left(Session &, int) override { roster_dirty_ = true; }
    bool on_message(Session &s, int from, const ReceivedMessage &m) override;
    void net_tick(Session &s, double now) override;

    void say(Session &s, const std::string &text);
    const std::deque<Line> &lines() const { return lines_; }
    const RosterMsg &roster() const { return roster_; }

private:
    void add_line(int from, const std::string &name, const std::string &text);
    std::deque<Line> lines_;
    RosterMsg roster_;
    bool roster_dirty_ = true;
    double next_roster_ = 0;
};

// A player's name as this game knows it: the host's own list, or on a client the roster's.
std::string shown_name(Session &s, int slot);

}  // namespace fl
