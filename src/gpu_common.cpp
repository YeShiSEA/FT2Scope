/* Cross-platform GPU enumeration and renderer factory. */
#include "gpu.h"
#include "applog.h"

#include <cstring>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace FT2Gpu {

void listVulkanGpuDevices(std::vector<GpuDeviceInfo> &out);
std::unique_ptr<Renderer> createGlRenderer(const GpuDeviceInfo &dev);
std::unique_ptr<Renderer> createVkRenderer(const GpuDeviceInfo &dev);

std::string GpuDeviceInfo::label() const
{
    std::string s = name;
    s += " [";
    if (supportsVulkan && supportsOpenGL) s += "Vulkan+OpenGL";
    else if (supportsVulkan) s += "Vulkan";
    else s += "OpenGL";
    s += "]";
    return s;
}

static uint32_t hexVal(char c)
{
    if (c >= '0' && c <= '9') return (uint32_t)(c - '0');
    if (c >= 'a' && c <= 'f') return (uint32_t)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (uint32_t)(c - 'A' + 10);
    return 0xFFFFFFFFu;
}

static bool parsePciIds(const std::string &s, uint32_t &ven, uint32_t &dev)
{
    size_t vp = s.find("VEN_");
    size_t dp = s.find("DEV_");
    if (vp == std::string::npos || dp == std::string::npos) return false;
    uint32_t v = 0, d = 0;
    for (int i = 0; i < 4; i++) {
        uint32_t hv = hexVal(s[vp + 4 + i]);
        uint32_t hd = hexVal(s[dp + 4 + i]);
        if (hv > 15 || hd > 15) return false;
        v = (v << 4) | hv;
        d = (d << 4) | hd;
    }
    ven = v; dev = d;
    return true;
}

std::vector<GpuDeviceInfo> enumerateDevices()
{
    std::vector<GpuDeviceInfo> out;
    listVulkanGpuDevices(out);

#if defined(_WIN32)
    int dispIdx = 0;
    for (DWORD i = 0;; i++) {
        DISPLAY_DEVICEW dd{};
        dd.cb = sizeof(dd);
        if (!EnumDisplayDevicesW(nullptr, i, &dd, 0)) break;
        if (dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) continue;
        std::string name;
        for (int k = 0; dd.DeviceString[k] && k < 128; k++) name += (char)dd.DeviceString[k];
        if (name.empty()) continue;
        uint32_t ven = 0, devId = 0;
        std::string idStr;
        for (int k = 0; dd.DeviceID[k] && k < 512; k++) idStr += (char)dd.DeviceID[k];
        parsePciIds(idStr, ven, devId);

        int foundIdx = -1;
        for (size_t j = 0; j < out.size(); j++) {
            if (ven != 0 && out[j].vendorId == ven && out[j].deviceId == devId) { foundIdx = (int)j; break; }
        }
        if (foundIdx >= 0) {
            out[foundIdx].supportsOpenGL = true;
            if (out[foundIdx].glDisplayIndex == 0) out[foundIdx].glDisplayIndex = dispIdx;
        } else {
            GpuDeviceInfo g;
            g.name = name;
            g.vendorId = ven;
            g.deviceId = devId;
            g.supportsOpenGL = true;
            g.glDisplayIndex = dispIdx;
            out.push_back(g);
        }
        if (dd.StateFlags & DISPLAY_DEVICE_ACTIVE) dispIdx++;
    }
    // If only Vulkan entries were found, mark default OpenGL availability on them.
    bool anyGl = false;
    for (auto &g : out) if (g.supportsOpenGL) anyGl = true;
    if (!anyGl && !out.empty()) {
        out[0].supportsOpenGL = true;
    }
#else
    // Linux: OpenGL renders on the default DRM device; expose Vulkan-capable GPUs
    // (each can be driven through OpenGL on Mesa or through its dedicated driver).
    for (auto &g : out) {
        if (g.deviceType == 1 || g.deviceType == 2) g.supportsOpenGL = true;
    }
    if (out.empty()) {
        GpuDeviceInfo g;
        g.name = "System OpenGL renderer";
        g.supportsOpenGL = true;
        out.push_back(g);
    }
#endif
    AppLog::add("ui", "INFO", "enumerated %u GPU device(s)", (unsigned)out.size());
    return out;
}

std::unique_ptr<Renderer> createRenderer(GpuApi api, const GpuDeviceInfo &dev)
{
    if (api == GPU_API_VULKAN) {
        GpuDeviceInfo vd = dev;
        if (!vd.supportsVulkan) {
            AppLog::add("ui", "WARN", "device '%s' does not support Vulkan, falling back to first Vulkan device", dev.name.c_str());
            vd.vkIndex = 0;
        }
        return createVkRenderer(vd);
    }
    if (api == GPU_API_OPENGL) {
        return createGlRenderer(dev);
    }
    return nullptr;
}

} // namespace FT2Gpu
