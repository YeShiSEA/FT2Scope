#pragma once
/* GPU backend abstraction for FT2Scope (OpenGL & Vulkan).
 *
 * Architecture:
 *  - Static/low-frequency artwork (pattern grid + scope cell frames/labels/mute)
 *    is prepared on CPU with caching and uploaded as a single background texture.
 *  - Every frame the selected GPU rasterises the background quad plus all
 *    oscilloscope waveforms as line geometry directly on the GPU (no CPU
 *    per-pixel waveform rasterisation).
 *  - The finished frame is read back from an offscreen render target and
 *    presented through the existing native canvas path, keeping every visual
 *    feature identical and guaranteeing a fallback to the original CPU path.
 *  - Optional GPU compute performs waveform statistics (min/max/sum/slope)
 *    on the GPU device selected by the user.
 */
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace FT2Gpu {

enum GpuApi {
    GPU_API_CPU = 0,      /* pure original CPU path */
    GPU_API_OPENGL = 1,   /* OpenGL backend */
    GPU_API_VULKAN = 2    /* Vulkan backend */
};

struct GpuDeviceInfo {
    std::string name;
    uint32_t vendorId = 0;
    uint32_t deviceId = 0;
    uint32_t deviceType = 0; /* Vulkan deviceType: 1 integrated, 2 discrete, 3 virtual, 4 cpu */
    bool supportsOpenGL = false;
    bool supportsVulkan = false;
    int vkIndex = -1;        /* index in vkEnumeratePhysicalDevices list */
    int glDisplayIndex = 0;  /* display/adapter hint for OpenGL */
    uint64_t vramMB = 0;

    std::string label() const;
};

/* Packed vertex: pos (pixel coords), uv (0..1), rgba color (0..1) -> 32 bytes. */
struct GpuVertex {
    float x, y;
    float u, v;
    float r, g, b, a;
};

struct WaveStats {
    float mn, mx, sum, maxSlope;
};

class Renderer {
public:
    virtual ~Renderer() = default;
    virtual bool valid() const = 0;
    virtual std::string backendInfo() const = 0; /* e.g. "Vulkan 1.2 | Intel HD 405" */

    virtual bool resize(int w, int h) = 0;
    /* Upload background RGBA/ABGR8888 pixels (w*h uint32s, uint32 = 0xAARRGGBB). */
    virtual bool uploadBackground(const uint32_t *pixels, int w, int h) = 0;
    /* Render background quad + `lineVerts` (pairs of vertices per segment) and
     * write w*h uint32 pixels (0xAARRGGBB) into outPixels. */
    virtual bool renderFrame(const GpuVertex *lineVerts, int lineVertCount,
                             std::vector<uint32_t> &outPixels) = 0;
    /* GPU compute waveform stats for numCh channels, each n samples with the
     * given stride inside data. Returns false when compute is unavailable. */
    virtual bool computeWaveStats(const float *data, int numCh, int n, int stride,
                                  std::vector<WaveStats> &out) = 0;
};

/* Enumerate GPUs (OpenGL displays + Vulkan physical devices, merged by name). */
std::vector<GpuDeviceInfo> enumerateDevices();

/* Create a GPU renderer for the given API on the chosen device. Returns nullptr
 * on failure (caller falls back cleanly). */
std::unique_ptr<Renderer> createRenderer(GpuApi api, const GpuDeviceInfo &dev);

/* Internal factory hooks implemented by gpu_gl.cpp / gpu_vk.cpp. */
std::unique_ptr<Renderer> createGlRenderer(const GpuDeviceInfo &dev);
std::unique_ptr<Renderer> createVkRenderer(const GpuDeviceInfo &dev);

} // namespace FT2Gpu
