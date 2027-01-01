#pragma once

#include <cstdarg>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>
#include <chrono>

namespace AppLog {

struct Entry
{
    unsigned long long seq = 0;
    double seconds = 0.0;
    std::string level;
    std::string tag;
    std::string text;
};

void setEnabled(bool on);
bool enabled();
void setDebugEnabled(bool on);
bool debugEnabled();
/* Two independent DEBUG categories:
   - "render": high-frequency oscilloscope/phase tracing (thousands of lines/s)
   - "ui":     window/editor/engine control events
   Disabled categories are rejected at the source (no formatting, no lock),
   so turning off render DEBUG eliminates the log-window bottleneck. */
void setRenderDebug(bool on);
bool renderDebug();
void setUIDebug(bool on);
bool uiDebug();

void add(const char *tag, const char *level, const char *fmt, ...);
void addv(const char *tag, const char *level, const char *fmt, va_list ap);

// Thread-safe snapshot.  generation changes whenever a line is appended or
// the buffer is cleared, so the UI can avoid copying every frame.
unsigned long long generation();
unsigned long long epoch();
unsigned long long lastSeq();
std::vector<Entry> snapshot();
std::vector<Entry> snapshotSince(unsigned long long afterSeq);
void clear();
size_t count();
bool exportToFile(const char *path);

} // namespace AppLog

extern "C" {
void ft2scope_log(const char *tag, const char *level, const char *fmt, ...);
void ft2scope_logv(const char *tag, const char *level, const char *fmt, va_list ap);
}
