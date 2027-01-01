#pragma once

#include <vector>
#include <mutex>
#include <thread>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdint.h>
#include "scope_capture.h"

namespace FT2Scope {

enum ScopePalette
{
    PALETTE_MONO = 0,       // black background, white trace (default)
    PALETTE_WINDOWS,
    PALETTE_NEON,
    PALETTE_PHOSPHOR,
    PALETTE_HEAT,
    PALETTE_CUSTOM,
    PALETTE_LIGHT,      // light mode: white background, dark traces
    PALETTE_DARK,       // dark mode: black background, bright traces
    PALETTE_COUNT
};

// Stabilization algorithm used to align each channel's trace.
enum TriggerAlgo
{
    TRIGGER_PHASELOCK = 0,   // period-stepped predictive zero-crossing (original)
    TRIGGER_CORRELATION = 1, // Corrscope waveform correlation (cross-frame history buffer)
    TRIGGER_CYCLEFOLD = 2,   // single-frame cycle-fold template lock (stateless, own design)
    TRIGGER_ALGO_COUNT
};

struct ScopeConfig
{
    bool center = true;             // phase-locked zero-crossing trigger
    bool forceZero = true;          // force every trace through the zero line
    float sensitivity = 1.0f;       // amplitude gain
    float timeRangeMs = 10.0f;      // visible time window
    int precision = 1;              // pixels per waveform point (1 = highest)
    int timeZoom = 1;               // derived samples per pixel (read-only in UI)
    int sampleRate = 44100;
    float rotationDeg = 0.0f;       // waveform rotation around the zero line
    float decay = 0.0f;             // phosphor persistence (0..0.95)
    int palette = PALETTE_MONO;
    float accent[3] = {1.0f, 1.0f, 1.0f}; // custom palette RGB
    int triggerAlgo = TRIGGER_PHASELOCK; // stabilization algorithm
    bool linedScopes = false;       // FT2.LINED_SCOPES: thin lined scope cells
    int numChannels = 1;
    bool muted[kMaxChannels] = {};

    // Short track name shown in the top-left corner of every scope cell.
    // Empty entries fall back to a generated "01".."NN" label.
    char trackNames[kMaxChannels][24] = {};

    // FT2-style two-row oscilloscope framework (ft2_scopes.c / ft2_tables.c):
    // channels are split into two rows of numChannels/2 cells, widths taken
    // from scopeLenTab so every cell is proportional to the original FT2
    // layout while filling the full available width (no trailing blank area).
    bool ft2Layout = true;
    bool ft2FitWidth = true; // stretch scopeLenTab proportions to fill width
    int startX = 0;          // kept for source compatibility
    int cellWidth = 0;       // kept for source compatibility
    int lastCellExtra = 0;   // kept for source compatibility
    int channelOffset = 0;   // kept for source compatibility
    int channelCount = 0;    // kept for source compatibility
};

/* FT2 scopeLenTab[chansPerRow-1][i] from ft2_tables.c.  These are the exact
   per-channel cell widths FT2 uses inside its 291x81 oscilloscope framework.
   ft2ScopeCellRect tiles [0,w) x [0,h) with two rows of numChannels/2 cells
   and no trailing blank area; ft2ScopeCellAt is its exact inverse. */
namespace detail {
/* Exact FT2 scopeLenTab[16][32] from ft2-clone/src/ft2_tables.c. */
static const uint16_t kFt2ScopeLenTab[16][32] =
{
    /*  2 ch */ {285,285},
    /*  4 ch */ {141,141,141,141},
    /*  6 ch */ {93,93,93,93,93,93},
    /*  8 ch */ {69,69,69,69,69,69,69,69},
    /* 10 ch */ {55,55,55,54,54,55,55,55,54,54},
    /* 12 ch */ {45,45,45,45,45,45,45,45,45,45,45,45},
    /* 14 ch */ {39,38,38,38,38,38,38,39,38,38,38,38,38,38},
    /* 16 ch */ {33,33,33,33,33,33,33,33,33,33,33,33,33,33,33,33},
    /* 18 ch */ {29,29,29,29,29,29,29,29,29,29,29,29,29,29,29,29,29,29},
    /* 20 ch */ {26,26,26,26,26,26,26,26,25,25,26,26,26,26,26,26,26,26,25,25},
    /* 22 ch */ {24,24,23,23,23,23,23,23,23,23,23,24,24,23,23,23,23,23,23,23,23,23},
    /* 24 ch */ {21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21,21},
    /* 26 ch */ {20,20,19,19,19,19,19,19,19,19,19,19,19,20,20,19,19,19,19,19,19,19,19,19,19,19},
    /* 28 ch */ {18,18,18,18,18,18,18,18,17,17,17,17,17,17,18,18,18,18,18,18,18,18,17,17,17,17,17,17},
    /* 30 ch */ {17,17,17,16,16,16,16,16,16,16,16,16,16,16,16,17,17,17,16,16,16,16,16,16,16,16,16,16,16,16},
    /* 32 ch */ {15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15}
};
} // namespace detail

inline const uint16_t *ft2ScopeLenRow(int chansPerRow)
{
    return detail::kFt2ScopeLenTab[std::clamp(chansPerRow - 1, 0, 15)];
}

inline bool ft2ScopeCellRect(int ch, int numChannels, int w, int h,
                             int &x0, int &y0, int &x1, int &y1, bool fitWidth = true)
{
    if (ch < 0 || ch >= numChannels || w < 4 || h < 4) return false;
    const int rows = (numChannels <= 1) ? 1 : 2;
    const int chansPerRow = (numChannels + rows - 1) / rows;
    const int row = (rows == 1) ? 0 : (ch < chansPerRow ? 0 : 1);
    const int col = ch - row * chansPerRow;
    const int inRow = std::min(chansPerRow, numChannels - row * chansPerRow);
    if (inRow <= 0 || col < 0 || col >= inRow) return false;

    /* FT2 uses the SAME scopeLenTab[chansPerRow-1] row for both rows so the
       two rows of cells align vertically even for odd channel counts. */
    const uint16_t *lens = ft2ScopeLenRow(chansPerRow);
    long long total = 0;
    for (int i = 0; i < inRow; i++) total += lens[i];
    const int gap = 3; /* FT2: x += scopeLen + 3 */
    const int avail = fitWidth ? std::max(inRow, w - gap * (inRow - 1)) : (int)total;
    const int left = fitWidth ? 0 : 2;

    auto edgeEnd = [&](int i) -> int {
        long long s = 0;
        for (int j = 0; j <= i; j++) s += lens[j];
        return (int)((long long)avail * s / total + 0.5);
    };
    const int cx = left + ((col == 0) ? 0 : edgeEnd(col - 1) + gap);
    const int cw = (col == inRow - 1)
        ? std::max(1, w - cx)
        : std::max(1, edgeEnd(col) - (cx - left));

    const int cellH = h / rows;
    x0 = cx;
    x1 = std::min(w - 1, cx + cw - 1);
    y0 = row * cellH + 1;
    y1 = (row == rows - 1) ? h - 1 : (row + 1) * cellH - 1;
    return x1 >= x0 && y1 >= y0;
}

inline int ft2ScopeCellAt(int px, int py, int numChannels, int w, int h,
                          bool fitWidth = true)
{
    if (px < 0 || py < 0 || px >= w || py >= h || numChannels <= 0) return -1;
    for (int ch = 0; ch < std::min(numChannels, kMaxChannels); ch++)
    {
        int x0, y0, x1, y1;
        if (ft2ScopeCellRect(ch, numChannels, w, h, x0, y0, x1, y1, fitWidth) &&
            px >= x0 && px <= x1 && py >= y0 && py <= y1)
            return ch;
    }
    return -1;
}

/* Pure helper: pick the classic-grid column count from the render size.
   Each cell is (w/cols) x (h/rows); we choose the (cols,rows) that makes cells
   closest to square, with a light penalty for empty slots in the last row.
   This makes a wide/short window show more cells per row and a narrow/tall
   window fewer, instead of a fixed sqrt(channels) layout. */
inline int scopeGridColumns(int channels, int width, int height)
{
    const int n = std::max(1, channels);
    const int w = std::max(1, width);
    const int h = std::max(1, height);
    int bestCols = 1;
    float bestScore = 1.0e30f;
    for (int cols = 1; cols <= n; ++cols)
    {
        const int rows = (n + cols - 1) / cols;
        const float cellW = (float)w / (float)cols;
        const float cellH = (float)h / (float)rows;
        const float ratio = cellW / std::max(1.0f, cellH);
        const float aspect = std::fabs(std::log(ratio));          // 0 = square
        const float empty = (float)(cols * rows - n) / (float)n;  // prefer full rows
        const float score = aspect + 0.35f * empty;
        if (score < bestScore) { bestScore = score; bestCols = cols; }
    }
    return bestCols;
}

/* Pure helper mirroring ScopeView::renderInto()'s classic-grid cell geometry.
   The UI uses this for click-to-mute hit testing; keeping it next to the grid
   helper prevents the click mapping from drifting away from the renderer. */
inline int scopeCellAt(int px, int py, int w, int h, int numChannels)
{
    if (px < 0 || py < 0 || px >= w || py >= h || numChannels <= 0)
        return -1;
    const int cols = scopeGridColumns(numChannels, w, h);
    const int rows = (numChannels + cols - 1) / cols;
    if (rows <= 0) return -1;
    const int cellH = h / rows;
    if (cellH <= 0) return -1;
    const int row = std::clamp(py / cellH, 0, rows - 1);
    const int inRow = std::min(cols, numChannels - row * cols);
    if (inRow <= 0) return -1;
    const int rowCellW = (w - (inRow - 1)) / inRow;
    if (rowCellW <= 0) return -1;
    const int col = std::clamp(px / (rowCellW + 1), 0, inRow - 1);
    return row * cols + col;
}

/* FT2 track-aligned scope layout: one horizontal strip of cells, each cell
   `cellWidth` wide and starting at `channelOffset` in the visible channel
   window. Returns the global channel index, or -1 when outside any cell. */
inline int scopeCellAtAligned(int px, int py, int w, int h, int numChannels,
                              int cellWidth, int channelOffset, int channelCount,
                              int startX = 0)
{
    if (px < startX || py < 0 || px >= w || py >= h || numChannels <= 0 ||
        cellWidth <= 0 || channelCount <= 0)
        return -1;
    const int shown = std::min(channelCount, numChannels - std::max(0, channelOffset));
    const int col = (px - startX) / cellWidth;
    if (col < 0 || col >= shown) return -1;
    return channelOffset + col;
}

class ScopeView {
public:
    ScopeView();
    ~ScopeView();

    void start();
    void stop();

    void setConfig(const ScopeConfig &cfg);
    void retrigger();
    void setTargetFps(int fps) { m_targetFps.store(std::clamp(fps, 1, 480), std::memory_order_relaxed); }
    void resize(int w, int h);
    int width() const { return m_w; }
    int height() const { return m_h; }

    // Lock the latest completed frame for texture upload; call endFrame()
    // immediately after SDL_UpdateTexture.  Avoids a per-frame buffer copy.
    const void *beginFrame(int &w, int &h);
    void endFrame();
    int renderedFps() const { return m_fps.load(std::memory_order_relaxed); }

    /* ---- GPU layered rendering interface (additive; original CPU path intact) ---- */
    struct WaveStat4 { float mn, mx, sum, maxSlope; };
    using StatsProviderFn = bool (*)(void *ctx, const float *packed, int numCh, int n,
                                     int stride, WaveStat4 *out);
    /* When true, the background CPU worker stops rasterising pixels so the GPU
       pipeline owns waveform rendering without double-updating trigger state. */
    void setExternalRenderMode(bool on) { m_externalRenderMode.store(on, std::memory_order_relaxed); }
    bool externalRenderMode() const { return m_externalRenderMode.load(std::memory_order_relaxed); }
    void reportExternalFps(int fps) { m_fps.store(fps, std::memory_order_relaxed); }
    void setStatsProvider(StatsProviderFn fn, void *ctx) { m_statsFn = fn; m_statsCtx = ctx; }
    /* Static scope artwork (cell frames, zero lines, captions, mute cross). */
    bool renderStaticLayer(std::vector<uint32_t> &outPixels, int w, int h, const ScopeConfig &cfg);
    /* Dynamic waveform segments in canvas-scope local pixel coords.
       outSegXY gets 4 floats per segment (x0,y0,x1,y1); outSegCol gets 4 floats (r,g,b,a). */
    /* Lock-free-style double buffered segment access (lock held between
       beginGpuSegments/endGpuSegments, like beginFrame/endFrame). */
    void beginGpuSegments(int &segCount) {
        m_mutex.lock();
        segCount = (int)(m_frontSegXY.size() / 4);
        m_readSegXY = &m_frontSegXY;
        m_readSegCol = &m_frontSegCol;
    }
    const std::vector<float> *gpuSegXY() const { return m_readSegXY; }
    const std::vector<float> *gpuSegCol() const { return m_readSegCol; }
    void endGpuSegments() { m_mutex.unlock(); m_readSegXY = nullptr; m_readSegCol = nullptr; }
    void buildWaveGeometry(const ScopeConfig &cfg, int w, int h,
                           std::vector<float> &outSegXY, std::vector<float> &outSegCol,
                           bool useGpuCompute);
    int triggerMode() const { return m_triggerMode.load(std::memory_order_relaxed); }
    int triggerPeriod() const { return m_triggerPeriod.load(std::memory_order_relaxed); }

private:
    void workerLoop();
    void renderInto(std::vector<uint32_t> &pixels, int w, int h,
                    const ScopeConfig &cfg, uint32_t bg, uint32_t grid, uint32_t zero);
    float sampleAt(const float *s, int n, float idx) const;
    float triggerIndex(const float *s, int n, int span, int ch, int64_t absStart,
                       const ScopeConfig &cfg, float peak, float maxSlope);
    float triggerCorrelation(const float *s, int n, int span, int ch, int64_t absStart,
                             const ScopeConfig &cfg, float peak);
    float triggerCycleFold(const float *s, int n, int span, int ch, int64_t absStart,
                           const ScopeConfig &cfg, float peak);
    std::vector<float> collectCandidates(const float *s, int n, int span, int ch,
                                         int64_t absStart, const ScopeConfig &cfg,
                                         float period, float peak, int64_t &outPred);
    void updateSlopeRef(int ch, const float *s, int n,
                        int64_t absStart, float fineAbs, float peak);
    static float estimatePeriod(const float *s, int n, float maxFreq, float sampleRate,
                                float &outStrength);

    friend struct ScopeProbe; // tools/phase_test.cpp only

    struct TriggerState
    {
        int64_t lastAbs = -1;
        uint32_t lastWrite = 0;
        float smooth = 0.0f;
        float period = 0.0f; // estimated samples per waveform cycle
        float dc = 0.0f;     // smoothed DC/centring offset
        float p2p = 1.0f;    // smoothed peak-to-peak (transient detector)
        float slopeRef = 0.0f; // EMA of the accepted crossing slope
        bool have = false;
        bool dcInit = false;
        bool edgeLock = false;

        // Corrscope waveform-correlation state (per channel).
        std::vector<float> corrBuffer; // history of the aligned waveform, windowed
        float corrPeriod = 0.0f;       // period used to build the slope kernel
        int64_t corrPrevTrigger = -1;  // prevents time-travelling backwards
        bool corrInit = false;
    } m_trigger[kMaxChannels];

    int m_w = 640, m_h = 320;
    ScopeConfig m_config;
    std::vector<uint32_t> m_back, m_front, m_persist, m_background;
    std::vector<float> m_samples;
    int m_bgW = 0, m_bgH = 0, m_bgChannels = 0;

    std::mutex m_mutex;
    std::thread m_thread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_externalRenderMode{false};
    StatsProviderFn m_statsFn = nullptr;
    void *m_statsCtx = nullptr;
    std::vector<uint32_t> m_staticCache;
    uint64_t m_staticKey = 0;
    int m_staticW = 0, m_staticH = 0;
    std::vector<float> m_computeBuf;
    std::vector<WaveStat4> m_statsTmp;
    std::vector<float> m_backSegXY, m_backSegCol, m_frontSegXY, m_frontSegCol;
    const std::vector<float> *m_readSegXY = nullptr, *m_readSegCol = nullptr;
    std::atomic<int> m_fps{0};
    std::atomic<int> m_targetFps{120};
    std::atomic<int> m_triggerMode{0};
    std::atomic<int> m_triggerPeriod{0};
    int m_readyW = 0, m_readyH = 0;
};

uint32_t channelColor(int ch, const ScopeConfig &cfg);
uint32_t abgrColor(float r, float g, float b);

} // namespace FT2Scope
