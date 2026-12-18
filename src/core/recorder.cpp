#include "recorder.h"
#include <chrono>
#include <deque>
#include <mutex>
#include <thread>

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

static std::string take_locked(double now, double seconds, size_t max_bytes, Lane lane)
{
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

std::string recorder_take(double now, double seconds, size_t max_bytes, Lane lane)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return take_locked(now, seconds, max_bytes, lane);
}

bool recorder_try_take(double now, double seconds, size_t max_bytes, Lane lane, std::string &out, unsigned wait_ms)
{
    std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
    for (unsigned waited = 0; !lock.owns_lock() && waited < wait_ms; waited += 10) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (lock.try_lock()) break;
    }
    if (!lock.owns_lock()) return false;
    out = take_locked(now, seconds, max_bytes, lane);
    return true;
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
