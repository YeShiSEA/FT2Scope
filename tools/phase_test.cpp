// Synthetic phase-lock acceptance test for ScopeView::triggerIndex().
// Feeds deterministic waveforms into the capture ring, renders frames exactly
// like the audio callback would slide the window, and measures how far the
// trigger position drifts per frame (in samples).  A locked trace drifts by an
// integer number of periods, i.e. phase residual ~ 0.
//
// build: g++ -std=c++17 -O2 -I../src phase_test.cpp ../src/scope_view.cpp \
//            ../src/scope_capture.cpp ../src/applog.cpp -lpthread -o phase_test

#include "scope_view.h"
#include "scope_capture.h"
#include "applog.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>
#include <algorithm>

namespace FT2Scope {

struct ScopeProbe
{
    static void render(ScopeView &v, std::vector<uint32_t> &px, int w, int h, const ScopeConfig &cfg)
    {
        v.renderInto(px, w, h, cfg, 0xFF000000u, 0xFF2A2A2A, 0xFF696969u);
    }
    static int mode(ScopeView &v) { return v.m_triggerMode.load(std::memory_order_relaxed); }
    static double period(ScopeView &v) { return (double)v.m_trigger[0].period; }
    static int64_t lastAbs(ScopeView &v) { return v.m_trigger[0].lastAbs; }
};

} // namespace FT2Scope

using namespace FT2Scope;

static const double kPi = 3.14159265358979323846;

struct Wave
{
    std::string name;
    double periodSamples = 0.0;              // nominal period, for the metric
    double rangeMs = 10.0;                   // visible time span used for the test
    std::function<float(double)> fn;         // absolute sample index -> sample
};

struct Stats
{
    double meanErr = 0.0;
    double maxErr = 0.0;
    int jumps = 0;
    int frames = 0;
    int modeCount[4] = {0, 0, 0, 0};
    double estPeriod = 0.0;
    bool locked = false;
};

static Stats run(const Wave &w, bool forceZero, int frames = 240, int algo = TRIGGER_PHASELOCK)
{
    g_capture.clear();
    ScopeView view;                       // never started: renderInto is called directly
    ScopeConfig cfg;
    cfg.numChannels = 1;
    cfg.center = true;
    cfg.forceZero = forceZero;
    cfg.triggerAlgo = algo;
    cfg.timeRangeMs = (float)w.rangeMs;
    cfg.sampleRate = 44100;
    cfg.precision = 1;

    std::vector<uint32_t> px;
    const int span = std::clamp((int)std::lround(w.rangeMs * cfg.sampleRate / 1000.0), 32, kCaptureLen / 2);
    const int n = std::min(kCaptureLen, span * 2);
    const uint32_t chunk = 512;

    uint32_t wpos = 0;
    int64_t prev = -1;
    Stats st;
    double sumErr = 0.0;
    int measured = 0;
    const double P = w.periodSamples;

    // Prefill so the whole capture window already carries signal at frame 0.
    const uint32_t prefill = (uint32_t)n + chunk * 4;
    for (uint32_t i = 0; i < prefill; i++)
    {
        g_capture.m_ring[0][wpos & (kCaptureLen - 1)] = w.fn((double)wpos);
        wpos++;
    }
    g_capture.m_write[0].store(wpos, std::memory_order_release);

    for (int fr = 0; fr < frames; fr++)
    {
        for (uint32_t i = 0; i < chunk; i++)
        {
            g_capture.m_ring[0][wpos & (kCaptureLen - 1)] = w.fn((double)wpos);
            wpos++;
        }
        g_capture.m_write[0].store(wpos, std::memory_order_release);

        ScopeProbe::render(view, px, 200, 100, cfg);
        const int m = std::clamp(ScopeProbe::mode(view), 0, 3);
        st.modeCount[m]++;
        st.frames++;

        const int64_t cur = ScopeProbe::lastAbs(view);
        if (fr > 30 && prev > 0 && P > 0.0)
        {
            double d = (double)(cur - prev);
            double res = d - std::floor(d / P + 0.5) * P;   // drift from whole periods
            const double ae = std::fabs(res);
            sumErr += ae;
            st.maxErr = std::max(st.maxErr, ae);
            if (ae > P * 0.125) st.jumps++;
            measured++;
        }
        prev = cur;
        st.estPeriod = ScopeProbe::period(view);
    }

    st.meanErr = sumErr / std::max(1, measured);
    st.locked = (measured > 0) && (st.maxErr < P * 0.12);
    return st;
}

int main()
{
    AppLog::setEnabled(false);

    const double fs = 44100.0;
    std::vector<Wave> waves;

    auto sine = [&](double f, double a, double dc) {
        return [=](double t) { return (float)(dc + a * std::sin(2.0 * kPi * f * t / fs)); };
    };
    auto pulse = [&](double f, double duty, double a) {
        return [=](double t) {
            const double ph = std::fmod(t * f / fs, 1.0);
            return (float)((ph < duty) ? a : -a);
        };
    };
    auto saw = [&](double f, double a) {
        return [=](double t) {
            double ph = std::fmod(t * f / fs, 1.0);
            return (float)(a * (2.0 * ph - 1.0));
        };
    };
    auto tri = [&](double f, double a) {
        return [=](double t) {
            double ph = std::fmod(t * f / fs, 1.0);
            return (float)(a * (4.0 * std::fabs(ph - 0.5) - 1.0));
        };
    };

    auto add = [&](const char *n, double P, double rangeMs, std::function<float(double)> f) {
        waves.push_back(Wave{n, P, rangeMs, f});
    };

    add("sine 220Hz", fs / 220.0, 10.0, sine(220.0, 0.5, 0.0));
    add("pulse 50% 110Hz", fs / 110.0, 10.0, pulse(110.0, 0.5, 0.5));
    add("pulse 12.5% 110Hz", fs / 110.0, 10.0, pulse(110.0, 0.125, 0.5));
    add("pulse 4% 110Hz", fs / 110.0, 10.0, pulse(110.0, 0.04, 0.5));
    add("saw 110Hz", fs / 110.0, 10.0, saw(110.0, 0.5));
    add("tri 110Hz", fs / 110.0, 10.0, tri(110.0, 0.5));
    add("sine+DC 0.7", fs / 220.0, 10.0, sine(220.0, 0.12, 0.7));
    add("bass sine 27.5Hz (10ms window)", fs / 27.5, 10.0, sine(27.5, 0.5, 0.0));
    add("bass sine 27.5Hz (300ms window)", fs / 27.5, 300.0, sine(27.5, 0.5, 0.0));
    add("very low 3Hz (600ms window)", fs / 3.0, 600.0, sine(3.0, 0.5, 0.0));
    add("sine + drum transient", fs / 220.0, 10.0,
        [&](double t) {
            double v = 0.35 * std::sin(2.0 * kPi * 220.0 * t / fs);
            const double k = std::fmod(t, 8000.0);
            if (k < 40.0) v += 0.9 * (1.0 - k / 40.0);   // sharp one-sided transient
            return (float)v;
        });
    add("two-tone (fundamental + 2nd harmonic)", fs / 110.0, 10.0,
        [&](double t) {
            return (float)(0.3 * std::sin(2.0 * kPi * 110.0 * t / fs)
                         + 0.2 * std::sin(4.0 * kPi * 110.0 * t / fs));
        });
    add("noisy sine (SNR 20dB)", fs / 220.0, 10.0,
        [&](double t) {
            static uint32_t seed = 12345;
            seed = seed * 1664525u + 1013904223u;
            const double noise = ((double)(seed >> 8) / 16777216.0 - 0.5) * 0.1;
            return (float)(0.5 * std::sin(2.0 * kPi * 220.0 * t / fs) + noise);
        });
    add("AM tone (slow envelope)", fs / 160.0, 10.0,
        [&](double t) {
            const double env = 0.55 - 0.45 * std::cos(2.0 * kPi * t / 12000.0);
            return (float)(env * 0.6 * std::sin(2.0 * kPi * 160.0 * t / fs));
        });

    printf("== Phase-lock acceptance (30-frame warmup + 210-frame measure, error in samples) ==\n");
    printf("%-22s %10s %10s %8s %8s %6s  %s\n",
           "waveform", "mean:err", "zero:err", "mean:max", "zero:max", "skips", "mode0/1/2/3");

    int okOld = 0, okNew = 0, feasible = 0;
    for (const Wave &w : waves)
    {
        Stats a = run(w, false);
        Stats b = run(w, true);
        char modes[64];
        snprintf(modes, sizeof (modes), "%d/%d/%d/%d P=%.0f",
                 b.modeCount[0], b.modeCount[1], b.modeCount[2], b.modeCount[3], b.estPeriod);
        // A period longer than the visible span cannot be phase locked: there
        // is no repeated feature on screen to align to.
        const bool canLock = w.periodSamples <= w.rangeMs * 44.1;
        if (canLock)
        {
            feasible++;
            if (a.locked) okOld++;
            if (b.locked) okNew++;
        }
        printf("%-22s %10.2f %10.2f %8.2f %8.2f %6d  %-9s %s\n",
               w.name.c_str(), a.meanErr, b.meanErr, a.maxErr, b.maxErr, b.jumps,
               !canLock ? "N/A" : (b.locked ? "LOCK" : "FAIL"), modes);
    }
    printf("\nLockable waveforms: mean-center %d/%d passed, forced-zero %d/%d passed\n", okOld, feasible, okNew, feasible);

    // Acceptance for all stabilization algorithms (baseline + two new ones).
    const char *algoNames[] = {"PhaseLock", "Correlation", "CycleFold"};
    int allOk = (okNew == feasible) ? 0 : 1;
    for (int algo = 1; algo < TRIGGER_ALGO_COUNT; algo++)
    {
        int ok = 0, nFeasible = 0;
        printf("\n== %s (forced-zero) ==\n", algoNames[algo]);
        for (const Wave &w : waves)
        {
            Stats s = run(w, true, 240, algo);
            const bool canLock = w.periodSamples <= w.rangeMs * 44.1;
            if (canLock)
            {
                nFeasible++;
                if (s.locked) ok++;
            }
            printf("%-22s mean=%8.2f max=%8.2f skips=%4d  P=%.0f  %s\n",
                   w.name.c_str(), s.meanErr, s.maxErr, s.jumps, s.estPeriod,
                   !canLock ? "N/A" : (s.locked ? "LOCK" : "FAIL"));
        }
        printf("%s: %d/%d passed\n", algoNames[algo], ok, nFeasible);
        if (ok != nFeasible) allOk = 1;
    }
    return allOk;
}
