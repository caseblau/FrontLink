#include "log.h"
#include "clock.h"
#include <cstdio>
#include <cstdarg>
#include <mutex>

namespace fl {

static std::mutex g_mutex;
static FILE *g_file;
static bool g_console;
static LogLevel g_min = LogLevel::Info;

void log_open_file(const char *path)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) fclose(g_file);
    g_file = _fsopen(path, "w", _SH_DENYNO);
}

void log_close(void)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) fclose(g_file);
    g_file = nullptr;
}

void log_set_console(bool on) { g_console = on; }
void log_set_level(LogLevel min) { g_min = min; }

void logf(LogLevel level, const char *fmt, ...)
{
    if (level < g_min || (!g_file && !g_console)) return;
    static const char *const tags[] = { "debug", "info ", "WARN ", "ERROR" };
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    double t = now_seconds();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) {
        fprintf(g_file, "%10.3f %s %s\n", t, tags[(int)level], line);
        fflush(g_file);
    }
    if (g_console) printf("%10.3f %s %s\n", t, tags[(int)level], line);
}

}  // namespace fl
