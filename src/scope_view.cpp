#include "scope_view.h"
#include "scope_capture.h"
#include "applog.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <chrono>
#include <limits>
#include <cstdio>
#include <cstdlib>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace FT2Scope {

static inline uint32_t abgr(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255)
{
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

uint32_t abgrColor(float r, float g, float b)
{
    auto q = [](float v) -> uint8_t {
        if (v < 0.0f) v = 0.0f;
        if (v > 1.0f) v = 1.0f;
        return (uint8_t)std::lround(v * 255.0f);
    };
    return abgr(q(r), q(g), q(b));
}

uint32_t channelColor(int ch, const ScopeConfig &cfg)
{
    static const uint32_t windows[] = {
        0xff0078d4, 0xffd13438, 0xff107c10, 0xff7661c1,
        0xfff29b21, 0xff038387, 0xff8764b8, 0xff498205,
        0xffc239b3, 0xff00b7c3, 0xffe8114c, 0xff6b4fbb
    };
    static const uint32_t neon[] = {
        0xff00ffff, 0xffff00ff, 0xff39ff14, 0xffffff00,
        0xffff5f00, 0xff00ff9f, 0xffff0078, 0xff7cff00,
        0xff00a8ff, 0xffff3ec1, 0xffb6ff00, 0xffff00d0
    };

    switch (cfg.palette)
    {
    case PALETTE_MONO:
        /* Uniform brightness across every scope cell (no per-channel dimming). */
        return abgr(255, 255, 255);
    case PALETTE_LIGHT:
        return (ch % 4 == 3) ? abgr(40, 60, 120) : abgr(20, 20, 28);
    case PALETTE_DARK:
        return abgr(255, 255, 255);
    case PALETTE_NEON:
        return neon[ch % (int)(sizeof (neon) / sizeof (neon[0]))];
    case PALETTE_PHOSPHOR:
    {
        const uint8_t g = (uint8_t)std::min(255, 160 + ch * 7);
        return abgr((uint8_t)(ch * 3), g, (uint8_t)(40 + ch * 2));
    }
    case PALETTE_HEAT:
    {
        const uint8_t r = 255;
        const uint8_t g = (uint8_t)std::min(255, 60 + ch * 16);
        const uint8_t b = (uint8_t)std::max(0, 40 - ch * 4);
        return abgr(r, g, b);
    }
    case PALETTE_CUSTOM:
    {
        const float k = 0.75f + 0.02f * (ch % 8);
        return abgrColor(cfg.accent[0] * k, cfg.accent[1] * k, cfg.accent[2] * k);
    }
    case PALETTE_WINDOWS:
    default:
        return windows[ch % (int)(sizeof (windows) / sizeof (windows[0]))];
    }
}


/* ------------------------------------------------------------------------ */
/* Tiny 5x7 bitmap font used for the per-cell track caption.  Only the glyphs
   that can appear in an FT2 instrument name / channel number are included;
   no font file or ImGui state is needed on the render thread.               */
struct Glyph5x7 { unsigned char c, col[5]; };
static const Glyph5x7 kFont5x7[] = {
    {' ', {0x00,0x00,0x00,0x00,0x00}},
    {'0', {0x3E,0x51,0x49,0x45,0x3E}}, {'1', {0x00,0x42,0x7F,0x40,0x00}},
    {'2', {0x42,0x61,0x51,0x49,0x46}}, {'3', {0x21,0x41,0x45,0x4B,0x31}},
    {'4', {0x18,0x14,0x12,0x7F,0x10}}, {'5', {0x27,0x45,0x45,0x45,0x39}},
    {'6', {0x3C,0x4A,0x49,0x49,0x30}}, {'7', {0x01,0x71,0x09,0x05,0x03}},
    {'8', {0x36,0x49,0x49,0x49,0x36}}, {'9', {0x06,0x49,0x49,0x29,0x1E}},
    {'A', {0x7E,0x11,0x11,0x11,0x7E}}, {'B', {0x7F,0x49,0x49,0x49,0x36}},
    {'C', {0x3E,0x41,0x41,0x41,0x22}}, {'D', {0x7F,0x41,0x41,0x22,0x1C}},
    {'E', {0x7F,0x49,0x49,0x49,0x41}}, {'F', {0x7F,0x09,0x09,0x01,0x01}},
    {'G', {0x3E,0x41,0x49,0x49,0x7A}}, {'H', {0x7F,0x08,0x08,0x08,0x7F}},
    {'I', {0x00,0x41,0x7F,0x41,0x00}}, {'J', {0x20,0x40,0x41,0x3F,0x01}},
    {'K', {0x7F,0x08,0x14,0x22,0x41}}, {'L', {0x7F,0x40,0x40,0x40,0x40}},
    {'M', {0x7F,0x02,0x0C,0x02,0x7F}}, {'N', {0x7F,0x04,0x08,0x10,0x7F}},
    {'O', {0x3E,0x41,0x41,0x41,0x3E}}, {'P', {0x7F,0x09,0x09,0x09,0x06}},
    {'Q', {0x3E,0x41,0x51,0x21,0x5E}}, {'R', {0x7F,0x09,0x19,0x29,0x46}},
    {'S', {0x46,0x49,0x49,0x49,0x31}}, {'T', {0x01,0x01,0x7F,0x01,0x01}},
    {'U', {0x3F,0x40,0x40,0x40,0x3F}}, {'V', {0x1F,0x20,0x40,0x20,0x1F}},
    {'W', {0x3F,0x40,0x38,0x40,0x3F}}, {'X', {0x63,0x14,0x08,0x14,0x63}},
    {'Y', {0x07,0x08,0x70,0x08,0x07}}, {'Z', {0x61,0x51,0x49,0x45,0x43}},
    {'-', {0x08,0x08,0x08,0x08,0x08}}, {'.', {0x00,0x60,0x60,0x00,0x00}},
    {':', {0x00,0x36,0x36,0x00,0x00}}, {'/', {0x20,0x10,0x08,0x04,0x02}},
    {'_', {0x20,0x20,0x20,0x20,0x20}},
};
static const Glyph5x7 *fontGlyph(unsigned char c)
{
    if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 'a' + 'A');
    for (const Glyph5x7 &g : kFont5x7) if (g.c == c) return &g;
    return &kFont5x7[0];
}

ScopeView::ScopeView()
{
    m_targetFps.store(60, std::memory_order_relaxed);
}

ScopeView::~ScopeView()
{
    stop();
}

void ScopeView::start()
{
    if (m_running.exchange(true))
        return;
    AppLog::add("scope", "INFO", "render thread starting");
    m_thread = std::thread(&ScopeView::workerLoop, this);
}

void ScopeView::stop()
{
    if (!m_running.exchange(false))
        return;
    AppLog::add("scope", "INFO", "render thread stopping");
    if (m_thread.joinable())
        m_thread.join();
}

void ScopeView::setConfig(const ScopeConfig &cfg)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_config = cfg;
}

void ScopeView::retrigger()
{
    AppLog::add("scope", "INFO", "phase retrigger requested");
    for (int i = 0; i < kMaxChannels; i++)
    {
        m_trigger[i].have = false;
        m_trigger[i].period = 0.0f;
        m_trigger[i].dcInit = false;
        m_trigger[i].edgeLock = false;
        m_trigger[i].slopeRef = 0.0f;
        m_trigger[i].corrInit = false;
        m_trigger[i].corrPeriod = 0.0f;
        m_trigger[i].corrPrevTrigger = -1;
        std::fill(m_trigger[i].corrBuffer.begin(), m_trigger[i].corrBuffer.end(), 0.0f);
    }
}

void ScopeView::resize(int w, int h)
{
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (w == m_w && h == m_h)
        return;
    m_w = w;
    m_h = h;
    AppLog::add("scope", "INFO", "scope resized to %dx%d", w, h);
}

const void *ScopeView::beginFrame(int &w, int &h)
{
    m_mutex.lock();
    w = m_readyW;
    h = m_readyH;
    return m_front.empty() ? nullptr : m_front.data();
}

void ScopeView::endFrame()
{
    m_mutex.unlock();
}

float ScopeView::sampleAt(const float *s, int n, float idx) const
{
    if (idx <= 0.0f) return s[0];
    if (idx >= n - 1) return s[n - 1];
    const int i = (int)idx;
    const float f = idx - i;
    return s[i] + (s[i + 1] - s[i]) * f;
}

float ScopeView::triggerIndex(const float *s, int n, int span, int ch, int64_t absStart,
                              const ScopeConfig &cfg, float peak, float maxSlope)
{
    TriggerState &st = m_trigger[ch];
    if (!cfg.center)
    {
        st.have = false;
        st.period = 0.0f;
        st.edgeLock = false;
        return -1.0f;
    }

    // Trigger must stay where a full span of samples exists on BOTH sides.
    const int loRel = span / 2;
    const int hiRel = n - span / 2;
    const int64_t fullLo = absStart + loRel;
    const int64_t fullHi = absStart + hiRel;
    const auto clampRel = [&](float v) {
        return std::clamp(v, (float)loRel, (float)hiRel);
    };

    if (peak < 0.002f)
    {
        if (st.have && st.lastAbs >= fullLo && st.lastAbs <= fullHi)
            return (float)(st.lastAbs - absStart);
        return (float)(n / 2);
    }

    // Hysteresis is now relative to the FORCED-SYMMETRIC peak, so it behaves
    // identically on quiet and loud channels.  The slope gate rejects noise
    // riding on the baseline: those shallow crossings used to steal the
    // trigger and made the trace look unlocked on noisy/odd waveforms.
    const float hyst = std::max(0.0015f, peak * 0.08f);
    // The gate is relative to the slope of the crossings we have been locking
    // on (self-calibrating EMA), NOT to the steepest edge in the window: one
    // drum hit would otherwise inflate maxSlope and reject the real crossing.
    // A relaxed gate is retried below for odd shapes.
    const bool haveRef = (st.slopeRef > 0.0f);
    const float slopeGate = haveRef ? (st.slopeRef * 0.40f) : (maxSlope * 0.35f);

    auto slopeAt = [&](int64_t a) -> float {
        const int i = (int)(a - absStart);
        return (i >= 1 && i < n) ? (s[i] - s[i - 1]) : -1.0e9f;
    };
    // Schmitt-trigger zero crossing with a proper ARM state.
    //
    // The old test ("the sample right before the crossing must already be
    // below -hyst") is impossible to satisfy when the waveform is sampled
    // finely: one sample before the crossing the signal is only ONE step below
    // zero (~f/fs of the peak), which is smaller than any useful hysteresis.
    // That is exactly why fast / high-pitched waveforms never locked.
    // Arming state fixes it and still rejects noise: the signal must have been
    // below -hyst at some point since the previous accepted crossing.
    auto nearestCross = [&](int64_t lo, int64_t hi, int64_t ref, float gate) -> int64_t {
        lo = std::max<int64_t>(lo, fullLo);
        hi = std::min<int64_t>(hi, fullHi);
        if (hi - lo < 1) return -1;

        // Walk back to the most recent negative excursion to seed the arm
        // state.  Bounded to ~one period (that is all a Schmitt trigger needs)
        // so the per-frame cost stays low even on long windows.
        int64_t from = lo;
        bool armed = false;
        const int64_t back = (st.period > 4.0f)
            ? std::clamp<int64_t>((int64_t)(st.period * 1.5f), 64, 2048)
            : 512;
        const int64_t backLimit = std::max<int64_t>(fullLo, lo - back);
        for (; from > backLimit; from--)
        {
            const int i = (int)(from - absStart);
            if (i < 1) break;
            if (s[i] <= -hyst) { armed = true; break; }
        }

        int64_t best = -1, bestDist = std::numeric_limits<int64_t>::max();
        const int iStart = std::max(1, (int)(from - absStart));
        const int iEnd = std::min(n - 1, (int)(hi - absStart));
        const int iLo = (int)(lo - absStart);
        for (int i = iStart; i <= iEnd; i++)
        {
            const float y0 = s[i - 1], y1 = s[i];
            if (y1 <= -hyst) armed = true;
            if (!armed) continue;
            if (!(y0 <= 0.0f && y1 > 0.0f && y1 > y0)) continue;
            armed = false;                       // one trigger per half cycle
            if (i < iLo) continue;
            if (gate > 0.0f && (y1 - y0) < gate) continue;
            const int64_t a = absStart + (int64_t)i;
            const int64_t d = std::llabs(a - ref);
            if (d < bestDist) { bestDist = d; best = a; }
        }
        return best;
    };
    // Final fallback: lock on the steepest rising edge.  Every periodic
    // waveform has one, including the ones that never cross zero inside the
    // visible span (period longer than the time window, heavily offset, or
    // dominated by a one-sided envelope).
    auto nearestEdge = [&](int64_t lo, int64_t hi, int64_t ref) -> int64_t {
        lo = std::max<int64_t>(lo, fullLo);
        hi = std::min<int64_t>(hi, fullHi);
        if (hi - lo < 2) return -1;
        float best = 0.0f;
        for (int64_t a = lo + 1; a <= hi; a++)
        {
            const float d = slopeAt(a);
            if (d > best) best = d;
        }
        if (best <= 1.0e-7f) return -1;
        const float th = best * 0.85f;
        int64_t bestA = -1, bestDist = std::numeric_limits<int64_t>::max();
        for (int64_t a = lo + 1; a <= hi; a++)
        {
            if (slopeAt(a) < th) continue;
            const int64_t d = std::llabs(a - ref);
            if (d < bestDist) { bestDist = d; bestA = a; }
        }
        return bestA;
    };

    // ---- Period-stepped predictive trigger (unchanged core) --------------
    const int64_t target = fullHi - span / 4;
    int64_t pred = target;
    int mode = 2; // 0 = predictive lock, 1 = re-acquire, 2 = acquisition, 3 = edge lock
    if (st.have && st.period > 4.0f)
    {
        const double steps = std::floor((double)(target - st.lastAbs) / st.period);
        pred = st.lastAbs + (int64_t)(std::max(1.0, steps) * st.period);
        pred = std::clamp(pred, fullLo, fullHi);
        mode = 0;
    }

    // Narrower than half a period on purpose: a half-period search window lets
    // the trigger jump onto the *other* zero crossing of waveforms that cross
    // twice per cycle (pulse + 2nd harmonic), which looks like a 180° flip.
    const int search = (st.period > 4.0f)
        ? std::clamp((int)(st.period * 0.35f), 6, 96)
        : 64;

    int64_t cand = -1;
    // 1) predictive window, slope-gated crossing (cleanest phase reference)
    cand = nearestCross(pred - search, pred + search, pred, slopeGate);
    // 2) same window, gate relaxed (asymmetric / shallow-zeroing waveforms)
    if (cand < 0) cand = nearestCross(pred - search, pred + search, pred, 0.0f);
    // 3) wider re-acquisition, anchored on the PREDICTED phase (not on the
    //    fresh target) so a momentary loss of the crossing does not re-phase
    //    the trace by a fraction of a period.
    const int64_t anchor = st.have ? pred : target;
    if (cand < 0)
    {
        const int64_t wlo = std::max<int64_t>(fullLo, anchor - 256);
        const int64_t whi = std::min<int64_t>(fullHi, anchor + 256);
        cand = nearestCross(wlo, whi, anchor, slopeGate);
        if (cand >= 0) mode = 1;
    }
    if (cand < 0)
    {
        const int64_t wlo = std::max<int64_t>(fullLo, anchor - 256);
        const int64_t whi = std::min<int64_t>(fullHi, anchor + 256);
        cand = nearestCross(wlo, whi, anchor, 0.0f);
        if (cand >= 0) mode = 1;
    }
    // 4) whole visible span (single O(n) pass, only when nothing was found)
    if (cand < 0)
    {
        cand = nearestCross(fullLo, fullHi, target, 0.0f);
        if (cand >= 0) mode = 1;
    }
    // 5) steepest rising edge — guarantees a lock instead of a frozen trace
    if (cand < 0)
    {
        cand = nearestEdge(pred - search, pred + search, pred);
        if (cand < 0) cand = nearestEdge(fullLo, fullHi, target);
        if (cand >= 0) { mode = 3; st.edgeLock = true; }
    }
    if (cand < 0)
    {
        st.edgeLock = false;
        return st.have ? clampRel(st.smooth) : (float)(n / 2);
    }
    if (mode != 3)
    {
        st.edgeLock = false;
        const float sl = slopeAt(cand);
        if (sl > 0.0f)
            st.slopeRef = (st.slopeRef > 0.0f) ? (st.slopeRef * 0.9f + sl * 0.1f) : sl;
    }

    // Period estimate from the NEXT crossing that has a COMPARABLE SLOPE.
    // Waveforms that cross zero twice per cycle (pulse + 2nd harmonic) would
    // otherwise report half a period and the phase flips by 180° every frame.
    const int64_t pWin = std::min<int64_t>(fullHi,
        cand + std::max<int64_t>(2048, (int64_t)span * 2));
    const float refSlope = slopeAt(cand);
    auto nextCrossLike = [&](int64_t from, int64_t limit, float ref) -> int64_t {
        bool armed2 = false;
        const int i0 = std::max(1, (int)(from - absStart));
        const int i1 = std::min(n - 1, (int)(limit - absStart));
        for (int i = i0; i <= i1; i++)
        {
            const float y0 = s[i - 1], y1 = s[i];
            if (y1 <= -hyst) armed2 = true;
            if (!armed2) continue;
            if (!(y0 <= 0.0f && y1 > 0.0f && y1 > y0)) continue;
            armed2 = false;
            const float sl = y1 - y0;
            if (ref <= 0.0f || (sl >= ref * 0.55f && sl <= ref * 1.8f))
                return absStart + (int64_t)i;
        }
        return -1;
    };
    int64_t next = -1;
    if (mode == 3)
        next = nearestEdge(cand + 4, pWin, cand + 4);
    else
    {
        next = nextCrossLike(cand + 4, pWin, refSlope);
        if (next < 0) next = nextCrossLike(cand + 4, pWin, 0.0f);
    }
    if (next > 0)
    {
        const double p = (double)(next - cand);
        const bool ok = (p > 4.0 && p <= (double)std::max(span, n / 2));
        if (ok && st.period > 4.0f)
        {
            const double r = p / st.period;
            if (r > 0.7 && r < 1.45)
                st.period = (float)(st.period * 0.8 + p * 0.2);
            else if (r > 0.4 && r < 2.5)
                st.period = (float)(st.period * 0.97 + p * 0.03); // slow drift only
            // far outside the octave band -> ignore (bogus crossing)
        }
        else if (ok)
            st.period = (float)p;
    }
    st.period = std::clamp(st.period, 0.0f, (float)std::max(span, n / 2));

    if (ch == 0)
    {
        m_triggerMode.store(mode, std::memory_order_relaxed);
        m_triggerPeriod.store((int)std::lround(st.period), std::memory_order_relaxed);
    }

    AppLog::add("phase", "DEBUG",
        "ch=%d mode=%d last=%lld cand=%lld step=%lld period=%.1f peak=%.4f slope=%.4f hyst=%.4f",
            ch + 1, mode, (long long)st.lastAbs, (long long)cand,
            st.have ? (long long)(cand - st.lastAbs) : 0LL,
            st.period, (double)peak, (double)maxSlope, hyst);

    // Sub-sample interpolation to the exact zero crossing (crossing modes).
    float fineAbs = (float)cand;
    if (mode != 3)
    {
        const int ci = (int)(cand - absStart);
        const float y0 = s[ci - 1], y1 = s[ci];
        const float t = (y1 != y0) ? std::clamp(-y0 / (y1 - y0), 0.0f, 1.0f) : 0.0f;
        fineAbs = (float)(cand - 1) + t;
    }
    const float rel = fineAbs - (float)absStart;

    st.lastAbs = (int64_t)std::lround(fineAbs);
    st.lastWrite = g_capture.writePosition(ch);
    st.smooth = st.have ? (st.smooth * 0.65f + rel * 0.35f) : rel;
    st.have = true;

    return clampRel(rel);
}

/* Estimate the fundamental period (in samples) by autocorrelation, following
   Corrscope's get_period(): take the first autocorrelation peak after the
   central peak's first negative crossing, with a max-frequency floor to avoid
   latching onto FM/noise harmonics.  Also returns the peak strength so callers
   can fall back when no periodicity exists. */
float ScopeView::estimatePeriod(const float *s, int n, float maxFreq, float sampleRate,
                                float &outStrength)
{
    outStrength = 0.0f;
    if (n < 32) return 0.0f;
    float peak = 0.0f;
    for (int i = 0; i < n; i++) peak = std::max(peak, std::fabs(s[i]));
    if (peak < 0.01f) return 0.0f;

    // Decimate to at most 320 points before autocorrelation: O(n^2) would be
    // ~2.8e9 ops/frame on a 600 ms window, and 12 channels x 240 fps makes
    // even 1024 points too costly. 320 is plenty for pitch detection.
    const int stride = std::max(1, (n + 319) / 320);
    const int m = n / stride;
    if (m < 16) return 0.0f;
    std::vector<float> d(m);
    for (int i = 0; i < m; i++) d[i] = s[i * stride];

    std::vector<float> corr(m, 0.0f);
    for (int lag = 0; lag < m; lag++)
    {
        double acc = 0.0;
        const int len = m - lag;
        for (int i = 0; i < len; i++) acc += (double)d[i] * d[i + lag];
        corr[lag] = (float)acc;
    }
    const float c0 = corr[0];
    if (c0 <= 1.0e-9f) return 0.0f;

    int zc = 0;
    while (zc < m && corr[zc] >= 0.0f) zc++;
    if (zc >= m) return 0.0f;

    const int minPeriod = std::max(1, (int)std::lround(sampleRate / std::max(1.0f, maxFreq) / stride));
    const int minX = std::min(m - 1, std::max(minPeriod, zc));
    int best = minX;
    for (int lag = minX + 1; lag < m; lag++)
        if (corr[lag] > corr[best]) best = lag;

    // Compensate for window edge attenuation on long periods.
    if (best > 0.1f * m)
    {
        int bestComp = minX;
        for (int lag = minX; lag < m; lag++)
        {
            const float comp = corr[lag] / std::max(0.45f, 1.0f - 0.55f * (float)lag / (float)m);
            if (comp > corr[bestComp] / std::max(0.45f, 1.0f - 0.55f * (float)bestComp / (float)m))
                bestComp = lag;
        }
        best = bestComp;
    }
    outStrength = corr[best] / c0;
    return (float)best * (float)stride;
}

/* Find the rising zero crossing nearest refAbs inside [lo, hi], using a Schmitt
   arm state and linear sub-sample interpolation. Returns absolute position as
   a float, or -1 if none exists. Used to refine the period from the distance
   between two adjacent rising crossings (sub-sample accurate). */
static float nearestRisingCrossing(const float *s, int n, int64_t absStart,
                                   int64_t lo, int64_t hi, float hyst, float refAbs)
{
    lo = std::max<int64_t>(lo, absStart + 1);
    hi = std::min<int64_t>(hi, absStart + n - 1);
    if (hi - lo < 1) return -1.0f;
    const int iStart = (int)(lo - absStart);
    const int iEnd = (int)(hi - absStart);
    bool armed = false;
    float best = -1.0f;
    double bestDist = 1.0e30;
    for (int i = iStart; i <= iEnd; i++)
    {
        const float y0 = s[i - 1], y1 = s[i];
        if (y1 <= -hyst) armed = true;
        if (!armed) continue;
        if (!(y0 <= 0.0f && y1 > 0.0f && y1 > y0)) continue;
        armed = false;
        const float t = (y1 != y0) ? std::clamp(-y0 / (y1 - y0), 0.0f, 1.0f) : 0.0f;
        const float a = (float)(absStart + i - 1) + t;
        const double d = std::fabs(a - (double)refAbs);
        if (d < bestDist) { bestDist = d; best = a; }
    }
    return best;
}

/* Refine a coarse autocorrelation period by measuring the sub-sample distance
   to the next rising crossing of the same polarity. */
static float refinePeriod(const float *s, int n, int64_t absStart,
                          float trigRel, float roughP, float hyst)
{
    if (roughP < 4.0f) return roughP;
    const float refAbs = (float)(absStart) + trigRel;
    const int64_t searchLo = (int64_t)std::floor(refAbs + roughP * 0.85f);
    const int64_t searchHi = (int64_t)std::ceil(refAbs + roughP * 1.30f);
    const float next = nearestRisingCrossing(s, n, absStart, searchLo, searchHi,
                                             hyst, refAbs + roughP);
    if (next < 0.0f) return roughP;
    const float p = next - refAbs;
    return (p > 4.0f && p < roughP * 1.45f) ? p : roughP;
}

/* Update the EMA of the accepted crossing's rising slope.  Both new triggers
   use this as a self-calibrating gate so shallow secondary crossings (e.g. the
   180-degree rising edge of a fundamental + 2nd harmonic) and noise crossings
   cannot steal the trigger. */
void ScopeView::updateSlopeRef(int ch, const float *s, int n,
                               int64_t absStart, float fineAbs, float peak)
{
    TriggerState &st = m_trigger[ch];
    const int ci = (int)std::lround(fineAbs) - (int)absStart;
    if (ci >= 1 && ci < n)
    {
        const float sl = s[ci] - s[ci - 1];
        // Ignore one-sided attack/transient spikes (slope comparable to the
        // whole peak) so they cannot poison the self-calibrating slope gate.
        if (sl > 0.0f && sl <= peak * 0.4f)
            st.slopeRef = (st.slopeRef > 0.0f) ? (st.slopeRef * 0.9f + sl * 0.1f) : sl;
    }
}

/* Collect at most one rising zero crossing per integer-period step from the
   previous trigger.  Scanning a single wide window lets waveforms with several
   rising edges per cycle flip by half a period whenever the predicted position
   lands between two of them; stepping by whole periods keeps the phase anchored
   to the same edge.  outPred receives the phase-coherent prediction nearest the
   target position, used as a gentle tie-break by the caller. */
std::vector<float> ScopeView::collectCandidates(const float *s, int n, int span, int ch,
                                                int64_t absStart, const ScopeConfig &cfg,
                                                float period, float peak, int64_t &outPred)
{
    TriggerState &st = m_trigger[ch];
    std::vector<float> out;
    const int loRel = span / 2, hiRel = n - span / 2;
    const int64_t fullLo = absStart + loRel, fullHi = absStart + hiRel;
    const int64_t target = fullHi - span / 4;
    outPred = target;
    if (period < 4.0f) return out;

    const float hyst = std::max(0.0015f, peak * 0.06f);
    const float minSlope = (st.slopeRef > 0.0f) ? (st.slopeRef * 0.35f) : 0.0f;
    const float maxSlope = (st.slopeRef > 0.0f) ? (st.slopeRef * 4.0f) : 0.0f;
    const int w = std::clamp((int)std::lround(period * 0.35f), 6, 160);
    const int64_t base = st.have ? st.lastAbs : target;
    const int kMin = std::max(st.have ? 1 : -16, -16);
    const int kTarget = std::max(kMin,
        (int)std::lround((double)(target - base) / (double)period));
    outPred = std::clamp<int64_t>(base + (int64_t)std::lround(kTarget * (double)period),
                                  fullLo, fullHi);

    for (int k = std::max(kMin, kTarget - 16); k <= kTarget + 16; k++)
    {
        const double pos = (double)base + k * (double)period;
        const int64_t lo = std::max<int64_t>(fullLo, (int64_t)std::floor(pos - w));
        const int64_t hi = std::min<int64_t>(fullHi, (int64_t)std::ceil (pos + w));
        if (hi - lo < 1) continue;
        const int i0 = std::max(1, (int)(lo - absStart));
        const int i1 = std::min(n - 1, (int)(hi - absStart));
        // Seed the Schmitt arm state from before the window so the first
        // crossing is not missed when the window starts mid-half-cycle.
        bool armed = false;
        const int back = std::clamp((int)std::lround(period * 1.5f), 64, 1024);
        for (int i = std::max(1, i0 - back); i < i0; i++)
            if (s[i] <= -hyst) { armed = true; break; }
        float best = -1.0f;
        double bestDist = 1.0e30;
        for (int i = i0; i <= i1; i++)
        {
            const float y0 = s[i - 1], y1 = s[i];
            if (y1 <= -hyst) armed = true;
            if (!armed) continue;
            if (!(y0 <= 0.0f && y1 > 0.0f && y1 > y0)) continue;
            armed = false;
            if (minSlope > 0.0f && (y1 - y0) < minSlope) continue;
            if (maxSlope > 0.0f && (y1 - y0) > maxSlope) continue;
            const float t = (y1 != y0) ? std::clamp(-y0 / (y1 - y0), 0.0f, 1.0f) : 0.0f;
            const float a = (float)(absStart + i - 1) + t;
            const double d = std::fabs(a - pos);
            if (d < bestDist) { bestDist = d; best = a; }
        }
        if (best >= 0.0f) out.push_back(best);
    }
    return out;
}

/* Corrscope "waveform correlation" trigger (corrscope/corrscope, BSD-2-Clause).
   Cross-correlates the incoming wave with a kernel made of (a) a Gaussian-
   windowed positive-slope finder, and (b) a history buffer of the previous
   frames' aligned waveforms.  Candidate trigger points are restricted to local
   maxima of the edge + buffer-match score, and the final pick maximizes the
   combined correlation.  This remembers the phase across frames, so complex
   SNES/FM waves that have several rising edges stay locked instead of jumping.
   Ported to the ring-buffer window model used by ScopeView. */
float ScopeView::triggerCorrelation(const float *s, int n, int span, int ch,
                                    int64_t absStart, const ScopeConfig &cfg, float peak)
{
    TriggerState &st = m_trigger[ch];
    if (!cfg.center || peak < 0.002f)
    {
        st.corrInit = false;
        st.corrPrevTrigger = -1;
        return -1.0f;
    }

    const int loRel = span / 2;
    const int hiRel = n - span / 2;
    const int64_t fullLo = absStart + loRel;
    const int64_t fullHi = absStart + hiRel;
    const auto clampRel = [&](float v) {
        return std::clamp(v, (float)loRel, (float)hiRel);
    };

    const uint32_t nowWrite = g_capture.writePosition(ch);
    auto at = [&](int idx) -> float { return s[std::clamp(idx, 0, n - 1)]; };

    // Estimate the fundamental period by autocorrelation (Corrscope get_period),
    // but anchor the phase step on the previous trigger to keep integer-period
    // continuity across frames (same skeleton as the phase-lock trigger).
    float periodStrength = 0.0f;
    float periodEst = estimatePeriod(s, n, 4000.0f, (float)cfg.sampleRate, periodStrength);
    float period = (periodEst > 4.0f) ? periodEst : st.corrPeriod;
    if (period < 4.0f) period = (float)std::max(16, span / 4);
    if (st.corrPeriod > 4.0f)
    {
        const float r = period / st.corrPeriod;
        if (r > 0.85f && r < 1.18f) period = st.corrPeriod * 0.7f + period * 0.3f;
    }
    st.corrPeriod = period;

    // Corrscope's trigger width is a fixed ~40 ms (independent of span). Cap
    // the kernel so cost stays ~O(K^2) with K <= 384 even on long spans.
    const int K = std::clamp((int)std::lround(0.04f * cfg.sampleRate), 64, 384);
    const int A = K / 2;
    if ((int)st.corrBuffer.size() != K)
    {
        st.corrBuffer.assign(K, 0.0f);
        st.corrInit = false;
    }

    // Corrscope's core idea: find candidate rising edges, then score each by
    // edge strength + cross-correlation against the previous frame's aligned
    // waveform (the history buffer).  The buffer disambiguates complex waves
    // with multiple rising edges per cycle (SNES/FM), keeping the same edge
    // from frame to frame.
    const float hyst = std::max(0.0015f, peak * 0.06f);

    // Slope finder kernel (Gaussian-windowed step) and normalized history
    // buffer are both correlated with the wave around each candidate.
    const float slopeWidth = std::clamp(0.25f * period, 1.0f, (float)A / 3.0f);
    float slopeNorm = 0.0f;
    std::vector<float> kernel(K, 0.0f);
    for (int i = 0; i < K; i++)
    {
        const float d = (float)(i - (K - 1) * 0.5f);
        const float g = std::exp(-0.5f * (d / slopeWidth) * (d / slopeWidth));
        kernel[i] = ((i < A) ? -1.0f : 1.0f) * g;
        slopeNorm += std::fabs(kernel[i]);
    }
    const float bufferStrength = 1.0f;
    const float responsiveness = 0.5f;
    const bool corrEnabled = st.corrInit;

    // Enumerate one rising crossing per integer-period step, then score each
    // with the slope finder + history buffer correlation.
    int64_t pred = fullHi - span / 4;
    const std::vector<float> cands = collectCandidates(s, n, span, ch, absStart, cfg,
                                                       period, peak, pred);
    float bestScore = -1.0e30f, fineAbs = -1.0f;
    for (float cand : cands)
    {
        const int ci = (int)std::lround(cand) - (int)absStart - A;
        double edge = 0.0, buf = 0.0;
        for (int j = 0; j < K; j++)
        {
            const int idx = ci + j;
            if (idx < 0 || idx >= n) continue;
            edge += (double)s[idx] * kernel[j];
            if (corrEnabled) buf += (double)s[idx] * st.corrBuffer[j];
        }
        const float score = (float)(edge / std::max(1.0f, slopeNorm))
                          + (corrEnabled ? bufferStrength * (float)buf : 0.0f)
                          - 0.012f * std::fabs(cand - (float)pred); // gentle phase tie-break
        if (score > bestScore) { bestScore = score; fineAbs = cand; }
    }
    if (fineAbs < 0.0f)
        return st.have ? clampRel(st.smooth) : (float)(n / 2);
    fineAbs = std::max(fineAbs, (float)st.corrPrevTrigger); // never time-travel
    const float rel = clampRel(fineAbs - (float)absStart);

    // Update the history buffer with the aligned, windowed waveform.
    {
        const int centerRel = (int)std::lround(rel);
        const float stdWin = std::max(2.0f, 0.5f * period); // buffer_falloff
        std::vector<float> aligned(K);
        float bufPeak = 0.0f;
        for (int i = 0; i < K; i++)
        {
            aligned[i] = at(centerRel - A + i);
            bufPeak = std::max(bufPeak, std::fabs(aligned[i]));
        }
        const float scale = 1.0f / std::max(0.01f, bufPeak);
        for (int i = 0; i < K; i++)
        {
            const float d = (float)(i - (K - 1) * 0.5f);
            const float w = std::exp(-0.5f * (d / stdWin) * (d / stdWin));
            const float targetVal = aligned[i] * scale * w;
            st.corrBuffer[i] = st.corrInit
                ? (st.corrBuffer[i] * (1.0f - responsiveness) + targetVal * responsiveness)
                : targetVal;
        }
        st.corrInit = true;
    }

    // Refine the period from the sub-sample distance to the next rising edge,
    // so integer-period stepping tracks the true frequency without drift.
    const float refined = refinePeriod(s, n, absStart, rel, period, hyst);
    if (refined > 4.0f)
        period = (st.corrPeriod > 4.0f) ? (st.corrPeriod * 0.4f + refined * 0.6f) : refined;
    st.corrPeriod = period;

    st.lastAbs = (int64_t)std::lround(fineAbs);
    st.lastWrite = nowWrite;
    updateSlopeRef(ch, s, n, absStart, fineAbs, peak);
    st.smooth = st.have ? (st.smooth * 0.65f + rel * 0.35f) : rel;
    st.have = true;
    st.corrPrevTrigger = st.lastAbs;

    m_triggerMode.store(4, std::memory_order_relaxed);
    m_triggerPeriod.store((int)std::lround(period), std::memory_order_relaxed);
    AppLog::add("phase", "DEBUG",
        "corr ch=%d rel=%.1f period=%.1f strength=%.3f peak=%.4f",
            ch + 1, rel, period, periodStrength, peak);
    return rel;
}

/* Cycle-fold phase lock (original design, stateless).
   Folds the whole capture window onto one estimated period to build a noise-
   averaged single-cycle template, then aligns the visible window to the
   template's steepest rising edge.  Unlike Corrscope's correlation trigger it
   keeps no cross-frame history buffer, so it responds immediately to note
   changes and never carries a stale phase; folding suppresses non-periodic
   noise by ~sqrt(cycles).  Period comes from autocorrelation with a smooth
   continuity bias toward the previous frame's period. */
float ScopeView::triggerCycleFold(const float *s, int n, int span, int ch,
                                  int64_t absStart, const ScopeConfig &cfg, float peak)
{
    TriggerState &st = m_trigger[ch];
    if (!cfg.center || peak < 0.002f)
    {
        st.have = false;
        st.period = 0.0f;
        return -1.0f;
    }
    const int loRel = span / 2;
    const int hiRel = n - span / 2;
    const auto clampRel = [&](float v) {
        return std::clamp(v, (float)loRel, (float)hiRel);
    };

    float strength = 0.0f;
    float p = estimatePeriod(s, n, 4000.0f, (float)cfg.sampleRate, strength);
    if (p < 4.0f) p = st.period;
    if (p < 4.0f) p = (float)std::max(16, span / 4);
    // Continuity bias: prefer the previous period when the new estimate is near
    // it (prevents octave flips on evolving waves).
    if (st.period > 4.0f)
    {
        const float r = p / st.period;
        if (r > 0.82f && r < 1.22f) p = st.period * 0.75f + p * 0.25f;
    }
    st.period = std::clamp(p, 4.0f, (float)(n / 2));

    const int P = std::max(4, (int)std::lround(st.period));
    // Fold the whole capture window modulo P to build a noise-averaged single-
    // cycle template (folding suppresses uncorrelated noise by ~sqrt(cycles)).
    std::vector<double> fold(P, 0.0);
    std::vector<int> cnt(P, 0);
    for (int i = 0; i < n; i++)
    {
        const int bin = i % P;
        fold[bin] += s[i];
        cnt[bin]++;
    }
    std::vector<float> tmpl(P, 0.0f);
    for (int b = 0; b < P; b++)
        tmpl[b] = (float)(fold[b] / std::max(1, cnt[b]));
    for (int pass = 0; pass < 2; pass++)
    {
        std::vector<float> sm(P);
        for (int b = 0; b < P; b++)
            sm[b] = 0.25f * tmpl[(b - 1 + P) % P] + 0.5f * tmpl[b]
                    + 0.25f * tmpl[(b + 1) % P];
        tmpl.swap(sm);
    }
    float tmplPeak = 0.0f, tmplEnergy = 0.0f;
    for (int b = 0; b < P; b++)
    {
        tmplPeak = std::max(tmplPeak, std::fabs(tmpl[b]));
        tmplEnergy += (double)tmpl[b] * tmpl[b];
    }
    const float tmplScale = 1.0f / std::max(0.01f, tmplPeak);
    const float tmplNorm = (float)std::sqrt(std::max(1.0e-9f, tmplEnergy));

    // Integer-period prediction toward the target, then pick the rising zero
    // crossing whose surrounding waveform best matches the folded template.
    // Using crossings as candidates keeps phase locked even when P is off by a
    // sample or two; template matching makes this stateless (no history buffer).
    const uint32_t nowWrite = g_capture.writePosition(ch);
    const float hyst = std::max(0.0015f, peak * 0.06f);
    int64_t pred = absStart + hiRel - span / 4;
    const std::vector<float> cands = collectCandidates(s, n, span, ch, absStart, cfg,
                                                       st.period, peak, pred);
    float fineAbs = -1.0f, bestScore = -1.0e30f;
    for (float cand : cands)
    {
        const int i = (int)std::lround(cand) - (int)absStart;
        // Normalized cross-correlation of one cycle starting at this candidate
        // against the folded template (amplitude-invariant).
        double dot = 0.0, energy = 0.0;
        for (int b = 0; b < P; b++)
        {
            const int idx = i + b;
            if (idx >= n) break;
            const float v = s[idx];
            dot += (double)v * tmpl[b];
            energy += (double)v * v;
        }
        const float corr = (float)(dot / std::max(1.0e-6, std::sqrt(energy) * tmplNorm));
        const float score = corr - 0.004f * std::fabs(cand - (float)pred);
        if (score > bestScore) { bestScore = score; fineAbs = cand; }
    }
    if (fineAbs < 0.0f)
        return st.have ? clampRel(st.smooth) : (float)(n / 2);
    if (st.have) fineAbs = std::max(fineAbs, (float)st.lastAbs);
    const float rel = clampRel(fineAbs - (float)absStart);

    // Refine the period from the sub-sample distance to the next rising edge.
    const float refined = refinePeriod(s, n, absStart, rel, st.period, hyst);
    if (refined > 4.0f)
        st.period = (st.period > 4.0f) ? (st.period * 0.4f + refined * 0.6f) : refined;

    st.lastAbs = (int64_t)std::lround(fineAbs);
    st.lastWrite = nowWrite;
    updateSlopeRef(ch, s, n, absStart, fineAbs, peak);
    st.smooth = st.have ? (st.smooth * 0.65f + rel * 0.35f) : rel;
    st.have = true;

    m_triggerMode.store(5, std::memory_order_relaxed);
    m_triggerPeriod.store((int)std::lround(st.period), std::memory_order_relaxed);
    AppLog::add("phase", "DEBUG",
        "fold ch=%d rel=%.1f P=%.1f strength=%.3f peak=%.4f",
            ch + 1, rel, st.period, strength, peak);
    return rel;
}

void ScopeView::renderInto(std::vector<uint32_t> &pixels, int w, int h,
                           const ScopeConfig &cfg, uint32_t bg, uint32_t grid, uint32_t zero)
{
    const size_t count = (size_t)w * (size_t)h;
    if (pixels.size() != count) pixels.resize(count);
    if (m_persist.size() != count) m_persist.resize(count);

    const int numChannels = std::clamp(cfg.numChannels, 1, kMaxChannels);

    // FT2 two-row oscilloscope framework (ft2_scopes.c / ft2_tables.c):
    // channels are split into two rows of numChannels/2 cells whose widths
    // follow scopeLenTab, stretched to fill the whole strip (no trailing blank
    // area).  Both the docked strip and the detached window use this layout.
    const bool fitWidth = cfg.ft2FitWidth;

    // Base image: black (or faded phosphor), cached across frames.
    if (m_background.size() != count || m_bgW != w || m_bgH != h)
    {
        m_background.assign(count, bg);
        m_bgW = w;
        m_bgH = h;
    }
    if (cfg.decay > 0.001f && !m_persist.empty())
    {
        const uint32_t k = (uint32_t)std::lround(std::clamp(cfg.decay, 0.0f, 0.95f) * 256.0f);
        const uint32_t inv = 256 - k;
        const uint32_t *src = m_persist.data();
        uint32_t *dst = pixels.data();
        const uint32_t br = bg & 255, bgc = (bg >> 8) & 255, bbg = (bg >> 16) & 255;
        for (size_t i = 0; i < count; i++)
        {
            const uint32_t o = src[i];
            const uint32_t r = (((o & 255) * k) + (br * inv)) >> 8;
            const uint32_t g = ((((o >> 8) & 255) * k) + (bgc * inv)) >> 8;
            const uint32_t b = ((((o >> 16) & 255) * k) + (bbg * inv)) >> 8;
            dst[i] = 0xFF000000u | (b << 16) | (g << 8) | r;
        }
    }
    else
    {
        std::memcpy(pixels.data(), m_background.data(), count * sizeof (uint32_t));
    }

    auto put = [&](int x, int y, uint32_t c) {
        if (x < 0 || x >= w || y < 0 || y >= h) return;
        pixels[(size_t)y * (size_t)w + (size_t)x] = c;
    };
    // 5x7 text used only for the track caption in each cell's top-left corner.
    auto drawText = [&](int x, int y, const char *text, uint32_t c, int clipRight = 1 << 30) {
        if (!text) return;
        for (const char *p = text; *p; ++p)
        {
            if (x >= clipRight) break;
            const Glyph5x7 *g = fontGlyph((unsigned char)*p);
            for (int cx = 0; cx < 5 && x + cx < clipRight; cx++)
                for (int cy = 0; cy < 7; cy++)
                    if (g->col[cx] & (1u << cy)) put(x + cx, y + cy, c);
            x += 6;
        }
    };
    auto line = [&](int x1, int y1, int x2, int y2, uint32_t c) {
        int dx = std::abs(x2 - x1), dy = std::abs(y2 - y1);
        int sx = (x1 < x2) ? 1 : -1, sy = (y1 < y2) ? 1 : -1;
        int err = dx - dy;
        while (true)
        {
            put(x1, y1, c);
            if (x1 == x2 && y1 == y2) break;
            const int e2 = err * 2;
            if (e2 > -dy) { err -= dy; x1 += sx; }
            if (e2 < dx)  { err += dx; y1 += sy; }
        }
    };

    const float angle = cfg.rotationDeg * (float)M_PI / 180.0f;
    const float ca = std::cos(angle), sa = std::sin(angle);
    const int span = std::clamp(
        (int)std::lround((double)cfg.timeRangeMs * (double)std::max(1, cfg.sampleRate) / 1000.0),
        32, kCaptureLen / 2);
    const int n = std::min(kCaptureLen, span * 2);
    const float sensitivity = std::clamp(cfg.sensitivity, 0.05f, 8.0f);
    const uint32_t cellHi = abgr(96, 96, 96);
    const uint32_t cellLo = abgr(36, 36, 36);

    if (m_samples.size() != (size_t)kCaptureLen) m_samples.assign(kCaptureLen, 0.0f);
    float *samples = m_samples.data();

    for (int ch = 0; ch < numChannels; ch++)
    {
        int cx0, cy0, cx1, cy1;
        if (!ft2ScopeCellRect(ch, numChannels, w, h, cx0, cy0, cx1, cy1, fitWidth))
            continue;
        const int mid = (cy0 + cy1) / 2;

        // Bevelled FT2-style cell frame and internal zero/graticule lines.
        // When FT2 "Lined scopes" is enabled, draw only the divider + zero line.
        if (cfg.linedScopes) {
            for (int y = cy0; y <= cy1; y++) put(cx0, y, cellHi);
            for (int x = cx0 + 1; x < cx1; x++) put(x, mid, zero);
        } else {
            for (int x = cx0; x <= cx1; x++) { put(x, cy0, cellHi); put(x, cy1, cellLo); }
            for (int y = cy0; y <= cy1; y++) { put(cx0, y, cellHi); put(cx1, y, cellLo); }
            for (int x = cx0 + 1; x < cx1; x++) put(x, mid, zero);
        }

        // Track caption in the cell's top-left corner (FT2 draws the channel
        // number here when ptnChnNumbers is enabled).
        {
            char label[24];
            const char *src = cfg.trackNames[ch][0] ? cfg.trackNames[ch] : nullptr;
            if (src) snprintf(label, sizeof (label), "%s", src);
            else snprintf(label, sizeof (label), "%d", ch + 1);
            const uint32_t labelCol = cfg.muted[ch] ? abgr(105, 105, 105)
                                                    : channelColor(ch, cfg);
            drawText(cx0 + 4, cy0 + 3, label, labelCol, cx1 - 2);
        }
        if (cfg.muted[ch]) {
            /* FT2-style mute graphic: a large X (crossed diagonals) plus a
               small "Mute" label, shown when the channel/scope is toggled off. */
            const uint32_t xCol = abgr(150, 150, 150);
            const int ax = cx0 + 4, bx = cx1 - 4;
            const int ay = cy0 + 4, by = cy1 - 4;
            for (int o = 0; o <= 1; o++) {
                line(ax, ay + o, bx, by + o, xCol);
                line(ax, by - o, bx, ay - o, xCol);
            }
            const int tx = (cx0 + cx1) / 2 - 12;
            const int ty = (cy0 + cy1) / 2 - 3;
            drawText(tx, ty, "Mute", abgr(120, 120, 120), cx1 - 2);
            continue;
        }

        const uint32_t write = g_capture.writePosition(ch);
        const int64_t absStart = (int64_t)write - n;
        g_capture.snapshot(ch, samples, n);

        // ---- Force the trace through zero ---------------------------------
        // Two centring modes:
        //   mean : classic DC blocker (only correct for symmetric signals)
        //   mid  : (min+max)/2 — makes EVERY waveform symmetric about the zero
        //          line, so pulse/asymmetric/offset waveforms always produce a
        //          clean rising zero crossing once per cycle.
        float mn = samples[0], mx = samples[0], maxSlope = 0.0f;
        double sum = 0.0;
        for (int i = 0; i < n; i++)
        {
            const float v = samples[i];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
            sum += v;
            if (i > 0)
            {
                const float d = v - samples[i - 1];
                if (d > maxSlope) maxSlope = d;
            }
        }
        const float dcRaw = cfg.forceZero ? 0.5f * (mn + mx) : (float)(sum / n);

        // Per-channel offset smoothing: window statistics jitter as the capture
        // slides, and an un-smoothed offset moves the zero crossing every frame
        // (visible phase wobble).  A short EMA removes it with no visible lag.
        TriggerState &ts = m_trigger[ch];
        const float p2p = std::max(1.0e-6f, mx - mn);
        if (!ts.dcInit) { ts.dc = dcRaw; ts.p2p = p2p; ts.dcInit = true; }
        else
        {
            // A sudden jump in peak-to-peak is an attack/transient (drum hit,
            // click).  Chasing it would drag the centre line and make the
            // crossing — and therefore the whole trace — jump sideways, so the
            // centre is held for that frame while the reference level adapts
            // slowly.
            const bool transient = (p2p > ts.p2p * 1.6f);
            if (!transient)
                ts.dc += (dcRaw - ts.dc) * (cfg.forceZero ? 0.15f : 0.40f);
            ts.p2p += (p2p - ts.p2p) * (transient ? 0.05f : 0.30f);
        }

        float peak = 0.0f;
        for (int i = 0; i < n; i++)
        {
            samples[i] -= ts.dc;
            const float a = std::fabs(samples[i]);
            if (a > peak) peak = a;
        }

        float trig;
        if (cfg.triggerAlgo == TRIGGER_CORRELATION)
            trig = triggerCorrelation(samples, n, span, ch, absStart, cfg, peak);
        else if (cfg.triggerAlgo == TRIGGER_CYCLEFOLD)
            trig = triggerCycleFold(samples, n, span, ch, absStart, cfg, peak);
        else
            trig = triggerIndex(samples, n, span, ch, absStart, cfg, peak, maxSlope);
        // Live display: every frame reads the newest capture window, merely
        // aligning its horizontal origin to the predicted trigger crossing.
        float *drawSamples = samples;
        const int drawN = n;
        const float baseIdx = (cfg.center && trig >= 0.0f) ? trig : (float)(n - span);

        const uint32_t color = channelColor(ch, cfg);
        const int ix0 = cx0 + 3, ix1 = cx1 - 3;
        const int iy0 = cy0 + 3, iy1 = cy1 - 3;
        const int stepW = std::clamp(cfg.precision, 1, 8);
        const int steps = std::max(4, (ix1 - ix0 + 1) / stepW);
        const int cmidX = (ix0 + ix1) / 2;

        bool first = true;
        int px = ix0, py = mid;
        for (int st = 0; st < steps; st++)
        {
            const float frac = (st + 0.5f) / (float)steps - 0.5f;
            const float idxF = baseIdx + frac * (float)span;
            float v = sampleAt(drawSamples, drawN, idxF) * sensitivity;
            if (v > 1.0f) v = 1.0f;
            if (v < -1.0f) v = -1.0f;
            int y = mid - (int)std::lround(v * ((iy1 - iy0) * 0.45f));
            if (y < iy0) y = iy0;
            if (y > iy1) y = iy1;

            int x = ix0 + st * stepW;
            if (x > ix1) x = ix1;

            // Rotate around the cell centre, then draw a chunky staircase.
            const float dx = (float)x - cmidX;
            const float dy = (float)y - mid;
            int rx = (int)std::lround(cmidX + dx * ca - dy * sa);
            int ry = (int)std::lround(mid + dx * sa + dy * ca);
            if (rx < ix0) rx = ix0;
            if (rx > ix1) rx = ix1;
            if (ry < iy0) ry = iy0;
            if (ry > iy1) ry = iy1;

            if (!first)
            {
                if (stepW <= 1)
                    line(px, py, rx, ry, color); // per-pixel interpolated trace
                else
                {
                    line(px, py, rx, py, color); // horizontal hold
                    line(rx, py, rx, ry, color); // vertical step
                }
            }
            px = rx;
            py = ry;
            first = false;
        }
    }

    m_persist.swap(pixels);
}

void ScopeView::workerLoop()
{
    using clock = std::chrono::steady_clock;
    auto next = clock::now();
    int frames = 0;
    auto fpsMark = clock::now();

    while (m_running.load(std::memory_order_relaxed))
    {
        if (m_externalRenderMode.load(std::memory_order_relaxed))
        {
            /* Background thread computes trigger phase + waveform segment
               geometry on CPU while the main thread rasterises on the GPU,
               preserving the original overlap of CPU analysis & rendering. */
            ScopeConfig cfg;
            int w, h;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                cfg = m_config;
                w = m_w;
                h = m_h;
            }
            buildWaveGeometry(cfg, w, h, m_backSegXY, m_backSegCol, false);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_frontSegXY.swap(m_backSegXY);
                m_frontSegCol.swap(m_backSegCol);
            }
            const auto now2 = clock::now();
            frames++;
            if (now2 - fpsMark >= std::chrono::seconds(1))
            {
                m_fps.store(frames, std::memory_order_relaxed);
                frames = 0;
                fpsMark = now2;
            }
            const int target = m_targetFps.load(std::memory_order_relaxed);
            next += std::chrono::microseconds(1000000 / std::clamp(target, 1, 480));
            if (next < now2) next = now2;
            std::this_thread::sleep_until(next);
            continue;
        }
        ScopeConfig cfg;
        int w, h;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            cfg = m_config;
            w = m_w;
            h = m_h;
        }

        const bool light = (cfg.palette == PALETTE_LIGHT);
        const uint32_t bg = light ? abgr(244, 244, 246) : abgr(0, 0, 0);
        const uint32_t grid = light ? abgr(200, 200, 206) : abgr(42, 42, 42);
        const uint32_t zero = light ? abgr(150, 150, 160) : abgr(105, 105, 105);
        renderInto(m_back, w, h, cfg, bg, grid, zero);

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_front.swap(m_back);
            m_readyW = w;
            m_readyH = h;
        }

        frames++;
        const auto now = clock::now();
        if (now - fpsMark >= std::chrono::seconds(1))
        {
            m_fps.store(frames, std::memory_order_relaxed);
            frames = 0;
            fpsMark = now;
        }

        const int target = m_targetFps.load(std::memory_order_relaxed);
        next += std::chrono::microseconds(1000000 / std::clamp(target, 1, 480));
        if (next < now) next = now;
        std::this_thread::sleep_until(next);
    }
}

/* ------------------------------------------------------------------------ */
/* GPU layered rendering helpers (additive; mirror renderInto pixel formulas) */
/* ------------------------------------------------------------------------ */
static inline uint64_t fnvMix(uint64_t h, uint64_t v)
{
    h ^= v;
    h *= 0x100000001b3ULL;
    return h;
}

bool ScopeView::renderStaticLayer(std::vector<uint32_t> &outPixels, int w, int h, const ScopeConfig &cfg)
{
    if (w < 1 || h < 1) { outPixels.clear(); return true; }
    uint64_t key = 0xcbf29ce484222325ULL;
    key = fnvMix(key, (uint64_t)w);
    key = fnvMix(key, (uint64_t)h);
    key = fnvMix(key, (uint64_t)cfg.palette);
    key = fnvMix(key, (uint64_t)cfg.linedScopes);
    key = fnvMix(key, (uint64_t)cfg.ft2FitWidth);
    const int numChannels = std::clamp(cfg.numChannels, 1, kMaxChannels);
    key = fnvMix(key, (uint64_t)numChannels);
    for (int i = 0; i < 3; i++) {
        uint32_t bits = 0;
        std::memcpy(&bits, &cfg.accent[i], 4);
        key = fnvMix(key, bits);
    }
    for (int ch = 0; ch < numChannels; ch++) {
        key = fnvMix(key, cfg.muted[ch] ? 1u : 0u);
        for (int k = 0; k < 24 && cfg.trackNames[ch][k]; k++)
            key = fnvMix(key, (uint8_t)cfg.trackNames[ch][k]);
    }
    if (m_staticW == w && m_staticH == h && m_staticKey == key && m_staticCache.size() == (size_t)w * h) {
        outPixels = m_staticCache;
        return false;
    }

    outPixels.assign((size_t)w * (size_t)h, 0u);
    const bool light = (cfg.palette == PALETTE_LIGHT);
    const uint32_t bg = light ? abgr(244, 244, 246) : abgr(0, 0, 0);
    const uint32_t zero = light ? abgr(150, 150, 160) : abgr(105, 105, 105);
    std::fill(outPixels.begin(), outPixels.end(), bg);

    auto put = [&](int x, int y, uint32_t c) {
        if (x < 0 || x >= w || y < 0 || y >= h) return;
        outPixels[(size_t)y * (size_t)w + (size_t)x] = c;
    };
    auto drawText = [&](int x, int y, const char *text, uint32_t c, int clipRight) {
        if (!text) return;
        for (const char *p = text; *p; ++p) {
            if (x >= clipRight) break;
            const Glyph5x7 *g = fontGlyph((unsigned char)*p);
            for (int cx = 0; cx < 5 && x + cx < clipRight; cx++)
                for (int cy = 0; cy < 7; cy++)
                    if (g->col[cx] & (1u << cy)) put(x + cx, y + cy, c);
            x += 6;
        }
    };
    auto line = [&](int x1, int y1, int x2, int y2, uint32_t c) {
        int dx = std::abs(x2 - x1), dy = std::abs(y2 - y1);
        int sx = (x1 < x2) ? 1 : -1, sy = (y1 < y2) ? 1 : -1;
        int err = dx - dy;
        while (true) {
            put(x1, y1, c);
            if (x1 == x2 && y1 == y2) break;
            const int e2 = err * 2;
            if (e2 > -dy) { err -= dy; x1 += sx; }
            if (e2 < dx)  { err += dx; y1 += sy; }
        }
    };

    const uint32_t cellHi = abgr(96, 96, 96);
    const uint32_t cellLo = abgr(36, 36, 36);
    const bool fitWidth = cfg.ft2FitWidth;

    for (int ch = 0; ch < numChannels; ch++) {
        int cx0, cy0, cx1, cy1;
        if (!ft2ScopeCellRect(ch, numChannels, w, h, cx0, cy0, cx1, cy1, fitWidth)) continue;
        const int mid = (cy0 + cy1) / 2;
        if (cfg.linedScopes) {
            for (int y = cy0; y <= cy1; y++) put(cx0, y, cellHi);
            for (int x = cx0 + 1; x < cx1; x++) put(x, mid, zero);
        } else {
            for (int x = cx0; x <= cx1; x++) { put(x, cy0, cellHi); put(x, cy1, cellLo); }
            for (int y = cy0; y <= cy1; y++) { put(cx0, y, cellHi); put(cx1, y, cellLo); }
            for (int x = cx0 + 1; x < cx1; x++) put(x, mid, zero);
        }
        char label[24];
        if (cfg.trackNames[ch][0]) snprintf(label, sizeof(label), "%s", cfg.trackNames[ch]);
        else snprintf(label, sizeof(label), "%d", ch + 1);
        const uint32_t labelCol = cfg.muted[ch] ? abgr(105, 105, 105) : channelColor(ch, cfg);
        drawText(cx0 + 4, cy0 + 3, label, labelCol, cx1 - 2);

        if (cfg.muted[ch]) {
            const uint32_t xCol = abgr(150, 150, 150);
            const int ax = cx0 + 4, bx = cx1 - 4, ay = cy0 + 4, by = cy1 - 4;
            for (int o = 0; o <= 1; o++) {
                line(ax, ay + o, bx, by + o, xCol);
                line(ax, by - o, bx, ay - o, xCol);
            }
            const int tx = (cx0 + cx1) / 2 - 12, ty = (cy0 + cy1) / 2 - 3;
            drawText(tx, ty, "Mute", abgr(120, 120, 120), cx1 - 2);
        }
    }
    m_staticCache = outPixels;
    m_staticKey = key;
    m_staticW = w;
    m_staticH = h;
    return true;
}

void ScopeView::buildWaveGeometry(const ScopeConfig &cfg, int w, int h,
                                  std::vector<float> &outSegXY, std::vector<float> &outSegCol,
                                  bool useGpuCompute)
{
    outSegXY.clear();
    outSegCol.clear();
    const int numChannels = std::clamp(cfg.numChannels, 1, kMaxChannels);
    const float angle = cfg.rotationDeg * (float)M_PI / 180.0f;
    const float ca = std::cos(angle), sa = std::sin(angle);
    const int span = std::clamp(
        (int)std::lround((double)cfg.timeRangeMs * (double)std::max(1, cfg.sampleRate) / 1000.0),
        32, kCaptureLen / 2);
    const int n = std::min(kCaptureLen, span * 2);
    const float sensitivity = std::clamp(cfg.sensitivity, 0.05f, 8.0f);
    const int stepW = std::clamp(cfg.precision, 1, 8);
    const bool fitWidth = cfg.ft2FitWidth;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_samples.size() != (size_t)kCaptureLen) m_samples.assign(kCaptureLen, 0.0f);
    float *samples = m_samples.data();

    /* Pre-fetch per-channel windows and optionally run stats on GPU compute. */
    std::vector<std::vector<float>> wins((size_t)numChannels);
    std::vector<int64_t> absStarts((size_t)numChannels, 0);
    std::vector<uint32_t> writes((size_t)numChannels, 0);
    const int stride = (n + 31) & ~31;
    m_computeBuf.assign((size_t)numChannels * (size_t)stride, 0.0f);
    for (int ch = 0; ch < numChannels; ch++) {
        if (cfg.muted[ch]) continue;
        int cx0, cy0, cx1, cy1;
        if (!ft2ScopeCellRect(ch, numChannels, w, h, cx0, cy0, cx1, cy1, fitWidth)) continue;
        const uint32_t write = g_capture.writePosition(ch);
        writes[ch] = write;
        absStarts[ch] = (int64_t)write - n;
        wins[ch].assign((size_t)n, 0.0f);
        g_capture.snapshot(ch, wins[ch].data(), n);
        std::memcpy(&m_computeBuf[(size_t)ch * stride], wins[ch].data(), (size_t)n * sizeof(float));
    }

    m_statsTmp.assign((size_t)numChannels, WaveStat4{0, 0, 0, 0});
    bool haveGpuStats = false;
    if (useGpuCompute && m_statsFn)
        haveGpuStats = m_statsFn(m_statsCtx, m_computeBuf.data(), numChannels, n, stride, m_statsTmp.data());

    const int count = n;
    for (int ch = 0; ch < numChannels; ch++) {
        if (cfg.muted[ch] || wins[ch].empty()) continue;
        int cx0, cy0, cx1, cy1;
        if (!ft2ScopeCellRect(ch, numChannels, w, h, cx0, cy0, cx1, cy1, fitWidth)) continue;
        const int mid = (cy0 + cy1) / 2;
        float *s = wins[ch].data();

        float mn, mx, maxSlope;
        double sum = 0.0;
        if (haveGpuStats) {
            const WaveStat4 &gs = m_statsTmp[ch];
            mn = gs.mn; mx = gs.mx; sum = gs.sum; maxSlope = gs.maxSlope;
        } else {
            mn = s[0]; mx = s[0]; maxSlope = 0.0f;
            for (int i = 0; i < count; i++) {
                const float v = s[i];
                if (v < mn) mn = v;
                if (v > mx) mx = v;
                sum += v;
                if (i > 0) { const float d = v - s[i - 1]; if (d > maxSlope) maxSlope = d; }
            }
        }
        const float dcRaw = cfg.forceZero ? 0.5f * (mn + mx) : (float)(sum / n);
        TriggerState &ts = m_trigger[ch];
        const float p2p = std::max(1.0e-6f, mx - mn);
        if (!ts.dcInit) { ts.dc = dcRaw; ts.p2p = p2p; ts.dcInit = true; }
        else {
            const bool transient = (p2p > ts.p2p * 1.6f);
            if (!transient) ts.dc += (dcRaw - ts.dc) * (cfg.forceZero ? 0.15f : 0.40f);
            ts.p2p += (p2p - ts.p2p) * (transient ? 0.05f : 0.30f);
        }
        float peak = 0.0f;
        for (int i = 0; i < n; i++) {
            s[i] -= ts.dc;
            const float a = std::fabs(s[i]);
            if (a > peak) peak = a;
        }
        float trig;
        if (cfg.triggerAlgo == TRIGGER_CORRELATION)
            trig = triggerCorrelation(s, n, span, ch, absStarts[ch], cfg, peak);
        else if (cfg.triggerAlgo == TRIGGER_CYCLEFOLD)
            trig = triggerCycleFold(s, n, span, ch, absStarts[ch], cfg, peak);
        else
            trig = triggerIndex(s, n, span, ch, absStarts[ch], cfg, peak, maxSlope);

        const float baseIdx = (cfg.center && trig >= 0.0f) ? trig : (float)(n - span);
        const uint32_t col = channelColor(ch, cfg);
        const float cr = (float)(col & 255u) / 255.0f;
        const float cg = (float)((col >> 8) & 255u) / 255.0f;
        const float cb = (float)((col >> 16) & 255u) / 255.0f;
        const int ix0 = cx0 + 3, ix1 = cx1 - 3, iy0 = cy0 + 3, iy1 = cy1 - 3;
        const int steps = std::max(4, (ix1 - ix0 + 1) / stepW);
        const int cmidX = (ix0 + ix1) / 2;

        bool first = true;
        int px = ix0, py = mid;
        for (int st = 0; st < steps; st++) {
            const float frac = (st + 0.5f) / (float)steps - 0.5f;
            const float idxF = baseIdx + frac * (float)span;
            float v = sampleAt(s, n, idxF) * sensitivity;
            if (v > 1.0f) v = 1.0f;
            if (v < -1.0f) v = -1.0f;
            int y = mid - (int)std::lround(v * ((iy1 - iy0) * 0.45f));
            if (y < iy0) y = iy0;
            if (y > iy1) y = iy1;
            int x = ix0 + st * stepW;
            if (x > ix1) x = ix1;
            const float dx = (float)x - cmidX, dy = (float)y - mid;
            int rx = (int)std::lround(cmidX + dx * ca - dy * sa);
            int ry = (int)std::lround(mid + dx * sa + dy * ca);
            if (rx < ix0) rx = ix0;
            if (rx > ix1) rx = ix1;
            if (ry < iy0) ry = iy0;
            if (ry > iy1) ry = iy1;

            auto pushSeg = [&](int x1, int y1, int x2, int y2) {
                /* Nudge +0.5 so 1px lines sample pixel centres identically. */
                outSegXY.push_back((float)x1 + 0.5f);
                outSegXY.push_back((float)y1 + 0.5f);
                outSegXY.push_back((float)x2 + 0.5f);
                outSegXY.push_back((float)y2 + 0.5f);
                for (int k = 0; k < 2; k++) {
                    outSegCol.push_back(cr); outSegCol.push_back(cg);
                    outSegCol.push_back(cb); outSegCol.push_back(1.0f);
                }
            };
            if (!first) {
                if (stepW <= 1) pushSeg(px, py, rx, ry);
                else { pushSeg(px, py, rx, py); pushSeg(rx, py, rx, ry); }
            }
            px = rx; py = ry; first = false;
        }
    }
}

} // namespace FT2Scope

