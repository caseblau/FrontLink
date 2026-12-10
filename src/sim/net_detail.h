// The overlay's network detail (the player panel, hovered): what the line is doing, in a few short lines, so a player
// can say "my loss is 8%" or "the host's upload is full" instead of "it lags". Built from the session's own numbers.
#pragma once
#include <string>
#include <vector>

namespace fl {

class Session;

// Host: one line per joining player; joining game: the line to the host. Then how units are drawn here.
std::vector<std::string> net_detail_lines(Session &s);

}  // namespace fl
