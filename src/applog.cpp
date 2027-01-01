#include "applog.h"
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace AppLog {

namespace {
std::mutex g_mutex;
std::vector<Entry> g_entries;
unsigned long long g_seq = 0;
unsigned long long g_generation = 0;
unsigned long long g_epoch = 0;
constexpr size_t kMaxEntries = 120000; // bound memory & snapshot cost under full DEBUG logging
bool g_enabled = true;
bool g_debugEnabled = false;
std::atomic<bool> g_renderDebug{false};
std::atomic<bool> g_uiDebug{false};

/* Only high-frequency oscilloscope phase tracing is "render" DEBUG.
   Everything else (ui, engine, scope, tracker, note, sample) is "UI" DEBUG. */
static bool isRenderDebugTag(const char *tag)
{
    return tag && !strcmp(tag, "phase");
}
std::chrono::steady_clock::time_point g_start = std::chrono::steady_clock::now();

std::string format(const char *fmt, va_list ap)
{
    char buf[8192];
    va_list copy;
    va_copy(copy, ap);
    int n = std::vsnprintf(buf, sizeof (buf), fmt, copy);
    va_end(copy);
    if (n < 0) return std::string("(log formatting error)");
    if ((size_t)n < sizeof (buf)) return std::string(buf, (size_t)n);
    std::string big((size_t)n + 1, '\0');
    std::vsnprintf(&big[0], big.size(), fmt, ap);
    big.resize((size_t)n);
    return big;
}
} // namespace

void setEnabled(bool on) { g_enabled = on; }
bool enabled() { return g_enabled; }
void setDebugEnabled(bool on) { g_debugEnabled = on; }
bool debugEnabled() { return g_debugEnabled; }
void setRenderDebug(bool on) { g_renderDebug.store(on, std::memory_order_relaxed); }
bool renderDebug() { return g_renderDebug.load(std::memory_order_relaxed); }
void setUIDebug(bool on) { g_uiDebug.store(on, std::memory_order_relaxed); }
bool uiDebug() { return g_uiDebug.load(std::memory_order_relaxed); }

void addv(const char *tag, const char *level, const char *fmt, va_list ap)
{
    // Reject before formatting/allocating anything when logging is disabled.
    // DEBUG entries are ALWAYS stored: the log window's level filter controls
    // which levels are displayed, so dropping DEBUG here would make the
    // DEBUG filter checkbox show nothing (even for already-logged events).
    // g_debugEnabled only controls whether DEBUG is mirrored to stderr.
    if (!g_enabled) return;
    /* Reject DEBUG at the source when its category is disabled.  High-volume
       phase tracing would otherwise format thousands of strings/second and
       saturate the log widget even though none of them are shown. */
    if (level && !strcmp(level, "DEBUG")) {
        const bool want = isRenderDebugTag(tag) ? g_renderDebug.load(std::memory_order_relaxed)
                                                : g_uiDebug.load(std::memory_order_relaxed);
        if (!want) return;
    }
    const std::string text = format(fmt, ap);
    Entry e;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        e.seq = ++g_seq;
        e.seconds = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - g_start).count();
        e.level = level ? level : "INFO";
        e.tag = tag ? tag : "app";
        e.text = text;
        // Mirror BEFORE moving the strings into the store.
        static const bool mirrorDebug = std::getenv("FT2SCOPE_MIRROR_DEBUG") != nullptr;
        if (e.level != "DEBUG" || mirrorDebug || g_debugEnabled)
            std::fprintf(stderr, "[%llu][%09.3f][%s][%s] %s\n",
                         e.seq, e.seconds, e.level.c_str(), e.tag.c_str(), e.text.c_str());
        if (g_entries.size() >= kMaxEntries) {
            // Drop the oldest quarter in one batch (amortized O(1) per entry).
            g_entries.erase(g_entries.begin(), g_entries.begin() + kMaxEntries / 4);
        }
        g_entries.push_back(std::move(e));
        g_generation++;
    }
}

void add(const char *tag, const char *level, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    addv(tag, level, fmt, ap);
    va_end(ap);
}

unsigned long long generation()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_generation;
}

unsigned long long epoch()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_epoch;
}

unsigned long long lastSeq()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_seq;
}

std::vector<Entry> snapshot()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_entries;
}

std::vector<Entry> snapshotSince(unsigned long long afterSeq)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    std::vector<Entry> out;
    auto it = std::lower_bound(g_entries.begin(), g_entries.end(), afterSeq,
        [](const Entry &e, unsigned long long seq) { return e.seq <= seq; });
    if (it != g_entries.end()) out.assign(it, g_entries.end());
    return out;
}

void clear()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_entries.clear();
    g_generation++;
    g_epoch++;
}

size_t count()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_entries.size();
}

bool exportToFile(const char *path)
{
    FILE *fp = std::fopen(path, "wb");
    if (!fp) return false;
    std::vector<Entry> all = snapshot();
    for (const Entry &e : all)
        std::fprintf(fp, "[%llu][%09.3f][%s][%s] %s\n",
                     e.seq, e.seconds, e.level.c_str(), e.tag.c_str(), e.text.c_str());
    std::fclose(fp);
    return true;
}

} // namespace AppLog

extern "C" void ft2scope_log(const char *tag, const char *level, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    AppLog::addv(tag, level, fmt, ap);
    va_end(ap);
}

extern "C" void ft2scope_logv(const char *tag, const char *level, const char *fmt, va_list ap)
{
    AppLog::addv(tag, level, fmt, ap);
}
