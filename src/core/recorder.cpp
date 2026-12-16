#include "recorder.h"
#include <deque>
#include <mutex>

namespace fl {

namespace {
struct Line { double t; std::string text; };
struct Kept {
    std::deque<Line> lines;
    size_t bytes = 0, max = 6u << 20;
    double keep = 600;
};
std::mutex g_mutex;
Kept g_lanes[2];
Kept &of(Lane lane) { return g_lanes[lane == Lane::Units ? 1 : 0]; }
}  // namespace

void recorder_add(double t, const std::string &line, Lane lane)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    Kept &k = of(lane);
    k.lines.push_back({ t, line });
    k.bytes += line.size() + 1;
    while (!k.lines.empty() && (k.bytes > k.max || t - k.lines.front().t > k.keep)) {
        k.bytes -= k.lines.front().text.size() + 1;
        k.lines.pop_front();
    }
}

std::string recorder_take(double now, double seconds, size_t max_bytes, Lane lane)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    const std::deque<Line> &lines = of(lane).lines;
    size_t first = lines.size(), bytes = 0;
    while (first > 0 && now - lines[first - 1].t <= seconds && bytes + lines[first - 1].text.size() + 1 <= max_bytes) {
        bytes += lines[first - 1].text.size() + 1;
        first--;
    }
    std::string out;
    out.reserve(bytes);
    for (size_t i = first; i < lines.size(); i++) {
        out += lines[i].text;
        out += '\n';
    }
    return out;
}

void recorder_clear()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    for (Kept &k : g_lanes) {
        k.lines.clear();
        k.bytes = 0;
    }
}

void recorder_limits(double keep_seconds, size_t max_bytes, Lane lane)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    of(lane).keep = keep_seconds;
    of(lane).max = max_bytes;
}

size_t recorder_bytes(Lane lane)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return of(lane).bytes;
}

}  // namespace fl
