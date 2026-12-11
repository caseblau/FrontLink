// Logging: one file per process (out\frontlink_<program>_<pid>.log in the game) and optionally the console (tests).
#pragma once

namespace fl {

enum class LogLevel { Debug, Info, Warn, Error };

void log_open_file(const char *path);
void log_close(void);
void log_set_console(bool on);
void log_set_level(LogLevel min);
void log_set_recording(bool on);        // every line into the recorder (core/recorder.h); on by default
void logf(LogLevel level, const char *fmt, ...);

}  // namespace fl

#define FL_DEBUG(...) ::fl::logf(::fl::LogLevel::Debug, __VA_ARGS__)
#define FL_INFO(...)  ::fl::logf(::fl::LogLevel::Info, __VA_ARGS__)
#define FL_WARN(...)  ::fl::logf(::fl::LogLevel::Warn, __VA_ARGS__)
#define FL_ERROR(...) ::fl::logf(::fl::LogLevel::Error, __VA_ARGS__)
