#include "scope_capture.h"
#include <string.h>

namespace FT2Scope {

ScopeCapture g_capture;

ScopeCapture::ScopeCapture()
{
    clear();
}

void ScopeCapture::clear()
{
    memset(m_ring, 0, sizeof (m_ring));
    for (int i = 0; i < kMaxChannels; i++)
        m_write[i].store(0, std::memory_order_release);
}

void ScopeCapture::snapshot(int ch, float *out, int n) const
{
    if (ch < 0 || ch >= kMaxChannels)
        return;
    if (n > kCaptureLen)
        n = kCaptureLen;

    const uint32_t w = m_write[ch].load(std::memory_order_acquire);
    const float *src = m_ring[ch];
    for (int i = 0; i < n; i++)
    {
        uint32_t idx = (w + (uint32_t)i - (uint32_t)n) & (kCaptureLen - 1);
        out[i] = src[idx];
    }
}

} // namespace FT2Scope

extern "C" void ft2scope_capture_channel(int32_t ch, const float *left, const float *right, uint32_t count)
{
    if (ch < 0 || ch >= FT2Scope::kMaxChannels || left == nullptr || right == nullptr)
        return;

    float *dst = FT2Scope::g_capture.m_ring[ch];
    uint32_t w = FT2Scope::g_capture.m_write[ch].load(std::memory_order_relaxed);

    for (uint32_t i = 0; i < count; i++)
    {
        // Mono display of the already volume/pan attenuated channel output.
        dst[w & (FT2Scope::kCaptureLen - 1)] = (left[i] + right[i]) * 0.5f;
        w++;
    }

    FT2Scope::g_capture.m_write[ch].store(w, std::memory_order_release);
}
