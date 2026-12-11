#include "recorder.h"
#include <deque>
#include <mutex>

namespace fl {

namespace {
struct Line { double t; std::string text; };
std::mutex g_mutex;
std::deque<Line> g_lines;
size_t g_bytes = 0, g_max = 6u << 20;
double g_keep = 600;
}  // namespace

void recorder_add(double t, const std::string &line)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_lines.push_back({ t, line });
    g_bytes += line.size() + 1;
    while (!g_lines.empty() && (g_bytes > g_max || t - g_lines.front().t > g_keep)) {
        g_bytes -= g_lines.front().text.size() + 1;
        g_lines.pop_front();
    }
}

std::string recorder_take(double now, double seconds, size_t max_bytes)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    size_t first = g_lines.size(), bytes = 0;
    while (first > 0 && now - g_lines[first - 1].t <= seconds && bytes + g_lines[first - 1].text.size() + 1 <= max_bytes) {
        bytes += g_lines[first - 1].text.size() + 1;
        first--;
    }
    std::string out;
    out.reserve(bytes);
    for (size_t i = first; i < g_lines.size(); i++) {
        out += g_lines[i].text;
        out += '\n';
    }
    return out;
}

void recorder_clear()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_lines.clear();
    g_bytes = 0;
}

void recorder_limits(double keep_seconds, size_t max_bytes)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_keep = keep_seconds;
    g_max = max_bytes;
}

size_t recorder_bytes()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_bytes;
}

}  // namespace fl