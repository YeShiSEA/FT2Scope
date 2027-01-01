#pragma once

#include <stdint.h>
#include <atomic>

namespace FT2Scope {

constexpr int kMaxChannels = 32;
constexpr int kCaptureLen = 65536;  // ~1.49 s at 44.1 kHz

class ScopeCapture {
public:
    ScopeCapture();
    void clear();
    // Copy the newest n samples (chronological order) for one channel.
    void snapshot(int ch, float *out, int n) const;
    uint32_t writePosition(int ch) const { return m_write[ch].load(std::memory_order_acquire); }

    float m_ring[kMaxChannels][kCaptureLen];
    std::atomic<uint32_t> m_write[kMaxChannels];
};

extern ScopeCapture g_capture;

} // namespace FT2Scope

extern "C" void ft2scope_capture_channel(int32_t ch, const float *left, const float *right, uint32_t count);
