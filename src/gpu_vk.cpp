/* Vulkan GPU backend for FT2Scope.
 * - Loads Vulkan dynamically (libvulkan.so.1 / vulkan-1.dll) via vkGetInstanceProcAddr.
 * - Uses pure offscreen rendering (color attachment + copy to host buffer):
 *   no WSI surface, no swapchain, so it works identically on Win32 and Linux and
 *   never conflicts with the native GTK/Win32 window system.
 * - Selects the exact VkPhysicalDevice chosen in Settings (multi-GPU).
 * - Draws background texture quad + waveform lines with two graphics pipelines.
 * - Includes a Vulkan compute pipeline for waveform statistics.
 * - All device resources are released deterministically in the destructor.
 */
#include "gpu.h"
#include "vk_min.h"
#include "gpu_spv.h"
#include "applog.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
static void *vkLibOpen() { return (void *)LoadLibraryA("vulkan-1.dll"); }
static void *vkLibSym(void *h, const char *n) { return (void *)GetProcAddress((HMODULE)h, n); }
#else
#include <dlfcn.h>
static void *vkLibOpen() {
    void *h = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!h) h = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    return h;
}
static void *vkLibSym(void *h, const char *n) { return dlsym(h, n); }
#endif

namespace FT2Gpu {
namespace {

constexpr uint32_t kFmt = VK_FORMAT_R8G8B8A8_UNORM; /* 37: bytes R,G,B,A = uint32 0xAABBGGRR (ABGR) */
constexpr uint32_t kGraphicsQueueBit = 1u;
constexpr uint32_t kComputeQueueBit = 2u;
constexpr uint32_t kQueueComputeBind = 1u;          /* VK_PIPELINE_BIND_POINT_COMPUTE */

/* Instance-level API subset */
struct VkInstApi {
    PFN_vkGetInstanceProcAddr getInstanceProcAddr = 0;
    PFN_vkDestroyInstance DestroyInstance = 0;
    PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices = 0;
    PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties = 0;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = 0;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties = 0;
    PFN_vkCreateDevice CreateDevice = 0;
    PFN_vkGetDeviceProcAddr getDeviceProcAddr = 0;
};

/* Device-level API subset loaded through vkGetDeviceProcAddr */
struct VkDevApi {
#define VKD_LIST(X) \
    X(void, DestroyDevice, VkDevice, const void*) \
    X(void, GetDeviceQueue, VkDevice, uint32_t, uint32_t, VkQueue*) \
    X(VkResult, DeviceWaitIdle, VkDevice) \
    X(VkResult, QueueSubmit, VkQueue, uint32_t, const VkSubmitInfo*, VkFence) \
    X(VkResult, AllocateMemory, VkDevice, const VkMemoryAllocateInfo*, const void*, VkDeviceMemory*) \
    X(void, FreeMemory, VkDevice, VkDeviceMemory, const void*) \
    X(VkResult, MapMemory, VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkFlags, void**) \
    X(void, UnmapMemory, VkDevice, VkDeviceMemory) \
    X(VkResult, CreateImage, VkDevice, const VkImageCreateInfo*, const void*, VkImage*) \
    X(void, DestroyImage, VkDevice, VkImage, const void*) \
    X(void, GetImageMemoryRequirements, VkDevice, VkImage, VkMemoryRequirements*) \
    X(VkResult, BindImageMemory, VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) \
    X(VkResult, CreateImageView, VkDevice, const VkImageViewCreateInfo*, const void*, VkImageView*) \
    X(void, DestroyImageView, VkDevice, VkImageView, const void*) \
    X(VkResult, CreateSampler, VkDevice, const VkSamplerCreateInfo*, const void*, VkSampler*) \
    X(void, DestroySampler, VkDevice, VkSampler, const void*) \
    X(VkResult, CreateBuffer, VkDevice, const VkBufferCreateInfo*, const void*, VkBuffer*) \
    X(void, DestroyBuffer, VkDevice, VkBuffer, const void*) \
    X(void, GetBufferMemoryRequirements, VkDevice, VkBuffer, VkMemoryRequirements*) \
    X(VkResult, BindBufferMemory, VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize) \
    X(VkResult, CreateCommandPool, VkDevice, const VkCommandPoolCreateInfo*, const void*, VkCommandPool*) \
    X(void, DestroyCommandPool, VkDevice, VkCommandPool, const void*) \
    X(void, FreeCommandBuffers, VkDevice, VkCommandPool, uint32_t, const VkCommandBuffer*) \
    X(VkResult, AllocateCommandBuffers, VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer*) \
    X(VkResult, BeginCommandBuffer, VkCommandBuffer, const VkCommandBufferBeginInfo*) \
    X(VkResult, EndCommandBuffer, VkCommandBuffer) \
    X(VkResult, ResetCommandBuffer, VkCommandBuffer, VkFlags) \
    X(VkResult, CreateRenderPass, VkDevice, const VkRenderPassCreateInfo*, const void*, VkRenderPass*) \
    X(void, DestroyRenderPass, VkDevice, VkRenderPass, const void*) \
    X(VkResult, CreateFramebuffer, VkDevice, const VkFramebufferCreateInfo*, const void*, VkFramebuffer*) \
    X(void, DestroyFramebuffer, VkDevice, VkFramebuffer, const void*) \
    X(VkResult, CreateShaderModule, VkDevice, const VkShaderModuleCreateInfo*, const void*, VkShaderModule*) \
    X(void, DestroyShaderModule, VkDevice, VkShaderModule, const void*) \
    X(VkResult, CreatePipelineLayout, VkDevice, const VkPipelineLayoutCreateInfo*, const void*, VkPipelineLayout*) \
    X(void, DestroyPipelineLayout, VkDevice, VkPipelineLayout, const void*) \
    X(VkResult, CreateGraphicsPipelines, VkDevice, uint64_t, uint32_t, const VkGraphicsPipelineCreateInfo*, const void*, VkPipeline*) \
    X(VkResult, CreateComputePipelines, VkDevice, uint64_t, uint32_t, const VkComputePipelineCreateInfo*, const void*, VkPipeline*) \
    X(void, DestroyPipeline, VkDevice, VkPipeline, const void*) \
    X(VkResult, CreateDescriptorSetLayout, VkDevice, const VkDescriptorSetLayoutCreateInfo*, const void*, VkDescriptorSetLayout*) \
    X(void, DestroyDescriptorSetLayout, VkDevice, VkDescriptorSetLayout, const void*) \
    X(VkResult, CreateDescriptorPool, VkDevice, const VkDescriptorPoolCreateInfo*, const void*, VkDescriptorPool*) \
    X(void, DestroyDescriptorPool, VkDevice, VkDescriptorPool, const void*) \
    X(VkResult, AllocateDescriptorSets, VkDevice, const VkDescriptorSetAllocateInfo*, VkDescriptorSet*) \
    X(void, UpdateDescriptorSets, VkDevice, uint32_t, const VkWriteDescriptorSet*, uint32_t, const void*) \
    X(VkResult, CreateFence, VkDevice, const VkFenceCreateInfo*, const void*, VkFence*) \
    X(void, DestroyFence, VkDevice, VkFence, const void*) \
    X(VkResult, WaitForFences, VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) \
    X(VkResult, ResetFences, VkDevice, uint32_t, const VkFence*) \
    X(void, CmdBeginRenderPass, VkCommandBuffer, const VkRenderPassBeginInfo*, uint32_t) \
    X(void, CmdEndRenderPass, VkCommandBuffer) \
    X(void, CmdBindPipeline, VkCommandBuffer, uint32_t, VkPipeline) \
    X(void, CmdSetViewport, VkCommandBuffer, uint32_t, uint32_t, const VkViewport*) \
    X(void, CmdSetScissor, VkCommandBuffer, uint32_t, uint32_t, const VkRect2D*) \
    X(void, CmdBindDescriptorSets, VkCommandBuffer, uint32_t, VkPipelineLayout, uint32_t, uint32_t, const VkDescriptorSet*, uint32_t, const uint32_t*) \
    X(void, CmdBindVertexBuffers, VkCommandBuffer, uint32_t, uint32_t, const VkBuffer*, const VkDeviceSize*) \
    X(void, CmdDraw, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) \
    X(void, CmdDispatch, VkCommandBuffer, uint32_t, uint32_t, uint32_t) \
    X(void, CmdPushConstants, VkCommandBuffer, VkPipelineLayout, uint32_t, uint32_t, uint32_t, const void*) \
    X(void, CmdPipelineBarrier, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t, const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*, uint32_t, const VkImageMemoryBarrier*) \
    X(void, CmdCopyBufferToImage, VkCommandBuffer, VkBuffer, VkImage, uint32_t, uint32_t, const VkBufferImageCopy*) \
    X(void, CmdCopyImageToBuffer, VkCommandBuffer, VkImage, uint32_t, VkBuffer, uint32_t, const VkBufferImageCopy*)

#define VKD_DECL(ret, name, ...) PFN_vk##name name = 0;
    VKD_LIST(VKD_DECL)
#undef VKD_DECL
};

struct QueueFamilyProps {
    uint32_t queueFlags, queueCount, timestampValidBits;
    VkExtent3D minImageTransferGranularity;
};

/* Shared process-wide Vulkan instance & loader. */
struct VkRuntime {
    void *lib = 0;
    VkInstance inst = 0;
    VkInstApi ia;
    PFN_vkGetInstanceProcAddr gipa = 0;
    std::vector<VkPhysicalDevice> phys;
    std::vector<std::string> names;

    template <typename T> T gi(const char *n) const {
        return reinterpret_cast<T>(gipa(inst, n));
    }

    bool init() {
        if (inst) return true;
        lib = vkLibOpen();
        if (!lib) return false;
        gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(vkLibSym(lib, "vkGetInstanceProcAddr"));
        if (!gipa) return false;
        ia.getInstanceProcAddr = gipa;
        auto giGlobal = [&](const char *n) -> void * { return (void *)gipa(0, n); };
        auto vkCreateInstanceFn = reinterpret_cast<PFN_vkCreateInstance>(vkLibSym(lib, "vkCreateInstance"));
        if (!vkCreateInstanceFn) vkCreateInstanceFn = reinterpret_cast<PFN_vkCreateInstance>(giGlobal("vkCreateInstance"));
        if (!vkCreateInstanceFn) return false;

        VkApplicationInfo app{};
        app.s_type = 0; /* VK_STRUCTURE_TYPE_APPLICATION_INFO */
        app.p_application_name = "FT2Scope";
        app.application_version = 1;
        app.p_engine_name = "FT2ScopeGPU";
        app.engine_version = 1;
        app.api_version = VK_API_VERSION_1_0; /* core 1.0 instance for max compatibility */
        VkInstanceCreateInfo ci{};
        ci.s_type = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ci.p_application_info = &app;
        VkResult r = vkCreateInstanceFn(&ci, 0, &inst);
        if (r != 0 || !inst) { inst = 0; return false; }

        ia.DestroyInstance = gi<PFN_vkDestroyInstance>("vkDestroyInstance");
        ia.EnumeratePhysicalDevices = gi<PFN_vkEnumeratePhysicalDevices>("vkEnumeratePhysicalDevices");
        ia.GetPhysicalDeviceProperties = gi<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties");
        ia.GetPhysicalDeviceMemoryProperties = gi<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties");
        ia.GetPhysicalDeviceQueueFamilyProperties = gi<PFN_vkGetPhysicalDeviceQueueFamilyProperties>("vkGetPhysicalDeviceQueueFamilyProperties");
        ia.CreateDevice = gi<PFN_vkCreateDevice>("vkCreateDevice");
        ia.getDeviceProcAddr = gi<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr");

        uint32_t count = 0;
        if (ia.EnumeratePhysicalDevices(inst, &count, 0) != 0 || count == 0) return false;
        phys.resize(count);
        if (ia.EnumeratePhysicalDevices(inst, &count, phys.data()) != 0) return false;
        phys.resize(count);
        names.resize(count);
        for (uint32_t i = 0; i < count; i++) {
            VkPhysicalDeviceProperties props{};
            ia.GetPhysicalDeviceProperties(phys[i], &props);
            names[i] = props.deviceName;
        }
        AppLog::add("ui", "INFO", "Vulkan runtime ready: %u physical device(s)", count);
        return true;
    }
};

static VkRuntime &runtime()
{
    static VkRuntime *rt = new VkRuntime(); /* process-lifetime singleton */
    return *rt;
}

/* Enumerate Vulkan physical devices into GpuDeviceInfo entries. */
void enumerateVulkanDevices(std::vector<GpuDeviceInfo> &out)
{
    VkRuntime &rt = runtime();
    if (!rt.init()) return;
    for (size_t i = 0; i < rt.phys.size(); i++) {
        GpuDeviceInfo d;
        VkPhysicalDeviceProperties p{};
        rt.ia.GetPhysicalDeviceProperties(rt.phys[i], &p);
        d.name = rt.names[i];
        d.vendorId = p.vendorID;
        d.deviceId = p.deviceID;
        d.deviceType = p.deviceType;
        d.supportsVulkan = true;
        d.vkIndex = (int)i;
        VkPhysicalDeviceMemoryProperties mp{};
        rt.ia.GetPhysicalDeviceMemoryProperties(rt.phys[i], &mp);
        for (uint32_t h = 0; h < mp.memory_heap_count; h++)
            if (mp.memory_heaps[h].flags & 1u) /* VK_MEMORY_HEAP_DEVICE_LOCAL_BIT */
                d.vramMB += (uint64_t)(mp.memory_heaps[h].size / (1024u * 1024u));
        out.push_back(d);
    }
}

class VkRenderer final : public Renderer {
public:
    struct TexRes { VkImage image = 0; VkDeviceMemory mem = 0; VkImageView view = 0; };
    explicit VkRenderer(const GpuDeviceInfo &info) : info_(info) {}
    ~VkRenderer() override { destroy(); }

    bool valid() const override { return ready_; }
    std::string backendInfo() const override { return backendInfo_; }

    bool init() {
        VkRuntime &rt = runtime();
        if (!rt.init()) return false;
        if (rt.phys.empty()) return false;
        int idx = info_.vkIndex;
        if (idx < 0 || idx >= (int)rt.phys.size()) idx = 0;
        pd_ = rt.phys[idx];
        ia_ = rt.ia;
        gipa_ = rt.gipa;
        physName_ = rt.names[idx];

        uint32_t qcount = 0;
        ia_.GetPhysicalDeviceQueueFamilyProperties(pd_, &qcount, 0);
        std::vector<QueueFamilyProps> qprops(qcount);
        ia_.GetPhysicalDeviceQueueFamilyProperties(pd_, &qcount, qprops.data());
        qfi_ = 0;
        bool found = false;
        for (uint32_t i = 0; i < qcount; i++) {
            if ((qprops[i].queueFlags & kGraphicsQueueBit) && (qprops[i].queueFlags & kComputeQueueBit)) {
                qfi_ = i; found = true; break;
            }
        }
        if (!found) {
            for (uint32_t i = 0; i < qcount; i++)
                if (qprops[i].queueFlags & kGraphicsQueueBit) { qfi_ = i; found = true; break; }
        }
        if (!found) return false;

        float prio = 1.0f;
        VkDeviceQueueCreateInfo qci{};
        qci.s_type = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queue_family_index = qfi_;
        qci.queue_count = 1;
        qci.p_queue_priorities = &prio;
        VkDeviceCreateInfo dci{};
        dci.s_type = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.queue_create_info_count = 1;
        dci.p_queue_create_infos = &qci;
        if (ia_.CreateDevice(pd_, &dci, 0, &dev_) != 0 || !dev_) return false;

        gdipa_ = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
            reinterpret_cast<void *>(ia_.getDeviceProcAddr));
        if (!loadDeviceFuncs()) return false;
        d_.GetDeviceQueue(dev_, qfi_, 0, &queue_);

        VkPhysicalDeviceMemoryProperties mp{};
        ia_.GetPhysicalDeviceMemoryProperties(pd_, &mp);
        memProps_ = mp;

        VkCommandPoolCreateInfo cpci{};
        cpci.s_type = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cpci.queue_family_index = qfi_;
        cpci.flags = 0x00000002u; /* RESET_COMMAND_BUFFER_BIT */
        if (d_.CreateCommandPool(dev_, &cpci, 0, &cmdPool_) != 0) return false;

        VkFenceCreateInfo fci{};
        fci.s_type = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (d_.CreateFence(dev_, &fci, 0, &fence_) != 0) return false;

        VkSamplerCreateInfo sci{};
        sci.s_type = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.mag_filter = VK_FILTER_NEAREST;
        sci.min_filter = VK_FILTER_NEAREST;
        sci.address_mode_u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.address_mode_v = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.address_mode_w = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.max_lod = 1.0f;
        if (d_.CreateSampler(dev_, &sci, 0, &sampler_) != 0) return false;

        if (!createLayoutsAndPipelines()) return false;
        if (!createWhiteTexture()) return false;
        updateImageSet(whiteSet_, whiteTex_.view, sampler_);
        if (!allocateVertexBuffer(1u << 20)) return false;

        VkCommandBufferAllocateInfo cbai{};
        cbai.s_type = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.command_pool = cmdPool_;
        cbai.level = 0; /* PRIMARY */
        cbai.command_buffer_count = 1;
        VkCommandBuffer cbs[2] = { 0, 0 };
        if (d_.AllocateCommandBuffers(dev_, &cbai, &cbs[0]) != 0) return false;
        cbMain_ = cbs[0];
        if (d_.AllocateCommandBuffers(dev_, &cbai, &cbs[0]) != 0) return false;
        cbCompute_ = cbs[0];

        ready_ = true;
        // Create a small initial background texture in SHADER_READ_ONLY_OPTIMAL
        if (createSampledTexture(bgTex_, 64, 64)) {
            bgW_ = 64; bgH_ = 64;
            bgNeedsInitBarrier_ = true;
            uploadBackgroundWhitePlaceholder();
        }
        updateImageSet(bgSet_, bgTex_.view, sampler_);
        if (!createComputeObjects()) {
            AppLog::add("ui", "WARN", "Vulkan GPU compute unavailable (graphics still active)");
        }
        if (!resize(256, 256)) { destroy(); return false; }
        backendInfo_ = std::string("Vulkan | ") + physName_;
        AppLog::add("ui", "INFO", "Vulkan GPU renderer active on device '%s' (qfi=%u)", physName_.c_str(), qfi_);
        return true;
    }

    bool resize(int w, int h) override
    {
        if (!dev_ || w < 1 || h < 1) return false;
        if (w == targetW_ && h == targetH_ && targetImg_) return true;
        d_.DeviceWaitIdle(dev_);
        destroyTarget();

        targetW_ = w; targetH_ = h;
        if (!createImage(targetImg_, targetMem_, targetView_, w, h,
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
            destroyTarget();
            return false;
        }
        VkImageView views[1] = { targetView_ };
        VkFramebufferCreateInfo fbci{};
        fbci.s_type = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.render_pass = renderPass_;
        fbci.attachment_count = 1;
        fbci.p_attachments = views;
        fbci.width = (uint32_t)w;
        fbci.height = (uint32_t)h;
        fbci.layers = 1;
        if (d_.CreateFramebuffer(dev_, &fbci, 0, &targetFb_) != 0) return false;

        // Readback host-visible buffer
        if (!createBuffer(rbBuf_, rbMem_, rbSize_ = (VkDeviceSize)w * h * 4,
                          VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                          &rbMap_)) {
            destroyTarget();
            return false;
        }

        // One-time command to transition target image to COLOR_ATTACHMENT_OPTIMAL
        VkCommandBuffer cb = beginOneShot();
        if (cb) {
            VkImageMemoryBarrier b{};
            b.s_type = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.src_access_mask = 0;
            b.dst_access_mask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            b.old_layout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.new_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            b.src_queue_family_index = 0xFFFFFFFFu;
            b.dst_queue_family_index = 0xFFFFFFFFu;
            b.image = targetImg_;
            b.subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            d_.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, 0, 0, 0, 1, &b);
            endOneShot(cb);
        }
        return true;
    }

    bool uploadBackground(const uint32_t *pixels, int w, int h) override
    {
        if (!ready_ || !pixels || w < 1 || h < 1) return false;
        if (bgW_ != w || bgH_ != h || !bgTex_.image) {
            d_.DeviceWaitIdle(dev_);
            destroyTexture(bgTex_);
            if (!createSampledTexture(bgTex_, w, h)) return false;
            bgW_ = w; bgH_ = h;
            updateImageSet(bgSet_, bgTex_.view, sampler_);
            bgNeedsInitBarrier_ = true;
        }
        VkDeviceSize bytes = (VkDeviceSize)w * h * 4;
        if (!stageBuf_ || stageCap_ < bytes) {
            destroyBuffer(stageBuf_, stageMem_);
            stageBuf_ = 0; stageMem_ = 0; stageMap_ = 0;
            stageCap_ = bytes * 2;
            if (!createBuffer(stageBuf_, stageMem_, stageCap_, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &stageMap_))
                return false;
        }
        std::memcpy(stageMap_, pixels, (size_t)bytes);
        bgPendingUpload_ = true;
        return true;
    }

    bool renderFrame(const GpuVertex *lineVerts, int lineVertCount,
                     std::vector<uint32_t> &outPixels) override
    {
        if (!ready_ || !targetImg_) return false;
        const size_t neededBytes = 256 + (size_t)std::max(0, lineVertCount) * sizeof(GpuVertex);
        if (neededBytes > vboCap_) {
            d_.DeviceWaitIdle(dev_);
            destroyBuffer(vbo_, vboMem_);
            vbo_ = 0; vboMem_ = 0; vboMap_ = 0;
            if (!allocateVertexBuffer(std::max(neededBytes * 2, vboCap_ * 2))) return false;
        }
        // Background quad at byte offset 0 (6 vertices)
        GpuVertex quad[6];
        auto mk = [](float x, float y, float u, float v) -> GpuVertex {
            GpuVertex q{ x, y, u, v, 1.0f, 1.0f, 1.0f, 1.0f }; return q;
        };
        const float fw = (float)targetW_, fh = (float)targetH_;
        quad[0] = mk(0, 0, 0, 0); quad[1] = mk(fw, 0, 1, 0); quad[2] = mk(0, fh, 0, 1);
        quad[3] = quad[1]; quad[4] = quad[2]; quad[5] = mk(fw, fh, 1, 1);
        uint8_t *vbase = (uint8_t *)vboMap_;
        std::memcpy(vbase, quad, sizeof(quad));
        if (lineVerts && lineVertCount > 0)
            std::memcpy(vbase + 256, lineVerts, (size_t)lineVertCount * sizeof(GpuVertex));

        if (d_.ResetCommandBuffer(cbMain_, 0) != 0) return false;
        VkCommandBufferBeginInfo bi{};
        bi.s_type = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = 0x00000001u; /* ONE_TIME_SUBMIT */
        if (d_.BeginCommandBuffer(cbMain_, &bi) != 0) return false;

        if (bgPendingUpload_ && stageBuf_) {
            VkImageMemoryBarrier b{};
            b.s_type = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.src_access_mask = bgNeedsInitBarrier_ ? 0 : VK_ACCESS_SHADER_READ_BIT;
            b.dst_access_mask = VK_ACCESS_TRANSFER_WRITE_BIT;
            b.old_layout = bgNeedsInitBarrier_ ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b.new_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.src_queue_family_index = 0xFFFFFFFFu;
            b.dst_queue_family_index = 0xFFFFFFFFu;
            b.image = bgTex_.image;
            b.subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            d_.CmdPipelineBarrier(cbMain_, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b);
            VkBufferImageCopy region{};
            region.image_subresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            region.image_extent = { (uint32_t)bgW_, (uint32_t)bgH_, 1 };
            d_.CmdCopyBufferToImage(cbMain_, stageBuf_, bgTex_.image,
                                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            b.src_access_mask = VK_ACCESS_TRANSFER_WRITE_BIT;
            b.dst_access_mask = VK_ACCESS_SHADER_READ_BIT;
            b.old_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.new_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            d_.CmdPipelineBarrier(cbMain_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, 0, 0, 0, 1, &b);
            bgPendingUpload_ = false;
            bgNeedsInitBarrier_ = false;
        }

        VkClearValue cv{}; cv.color.float32[0] = 0.0f; cv.color.float32[1] = 0.0f;
        cv.color.float32[2] = 0.0f; cv.color.float32[3] = 1.0f;
        VkRenderPassBeginInfo rbi{};
        rbi.s_type = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rbi.render_pass = renderPass_;
        rbi.framebuffer = targetFb_;
        rbi.render_area = { {0, 0}, {(uint32_t)targetW_, (uint32_t)targetH_} };
        rbi.clear_value_count = 1;
        rbi.p_clear_values = reinterpret_cast<const uint32_t *>(&cv);
        d_.CmdBeginRenderPass(cbMain_, &rbi, VK_SUBPASS_CONTENTS_INLINE);

        VkViewport vp{ 0.0f, 0.0f, (float)targetW_, (float)targetH_, 0.0f, 1.0f };
        VkRect2D sc{ {0, 0}, {(uint32_t)targetW_, (uint32_t)targetH_} };
        d_.CmdSetViewport(cbMain_, 0, 1, &vp);
        d_.CmdSetScissor(cbMain_, 0, 1, &sc);

        float pc[4] = { 2.0f / fw, 2.0f / fh, -1.0f, -1.0f };
        const VkDeviceSize offsets[2] = { 0, 256 };
        VkDescriptorSet dsets[1] = { bgSet_ };
        d_.CmdBindPipeline(cbMain_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeTri_);
        d_.CmdPushConstants(cbMain_, pipeLayout_, VK_SHADER_STAGE_VERTEX_BIT, 0, 16, pc);
        d_.CmdBindDescriptorSets(cbMain_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 0, 1, dsets, 0, 0);
        d_.CmdBindVertexBuffers(cbMain_, 0, 1, &vbo_, &offsets[0]);
        d_.CmdDraw(cbMain_, 6, 1, 0, 0);

        if (lineVerts && lineVertCount > 0) {
            VkDescriptorSet wsets[1] = { whiteSet_ };
            d_.CmdBindPipeline(cbMain_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLine_);
            d_.CmdBindDescriptorSets(cbMain_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 0, 1, wsets, 0, 0);
            d_.CmdBindVertexBuffers(cbMain_, 0, 1, &vbo_, &offsets[1]);
            d_.CmdDraw(cbMain_, (uint32_t)lineVertCount, 1, 0, 0);
        }
        d_.CmdEndRenderPass(cbMain_);

        // Transition target COLOR_ATTACHMENT_OPTIMAL -> TRANSFER_SRC_OPTIMAL
        VkImageMemoryBarrier b{};
        b.s_type = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.src_access_mask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        b.dst_access_mask = VK_ACCESS_TRANSFER_READ_BIT;
        b.old_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        b.new_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.src_queue_family_index = 0xFFFFFFFFu;
        b.dst_queue_family_index = 0xFFFFFFFFu;
        b.image = targetImg_;
        b.subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        d_.CmdPipelineBarrier(cbMain_, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                              VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b);

        VkBufferImageCopy region{};
        region.image_subresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.image_extent = { (uint32_t)targetW_, (uint32_t)targetH_, 1 };
        d_.CmdCopyImageToBuffer(cbMain_, targetImg_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbBuf_, 1, &region);

        // Transition back for next frame
        b.src_access_mask = VK_ACCESS_TRANSFER_READ_BIT;
        b.dst_access_mask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        b.old_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.new_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        d_.CmdPipelineBarrier(cbMain_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, 0, 0, 0, 1, &b);
        if (d_.EndCommandBuffer(cbMain_) != 0) return false;

        if (d_.ResetFences(dev_, 1, &fence_) != 0) return false;
        VkSubmitInfo si{};
        si.s_type = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.command_buffer_count = 1;
        si.p_command_buffers = &cbMain_;
        if (d_.QueueSubmit(queue_, 1, &si, fence_) != 0) return false;
        if (d_.WaitForFences(dev_, 1, &fence_, VK_TRUE, 2000000000ull) != 0) return false;

        outPixels.resize((size_t)targetW_ * (size_t)targetH_);
        std::memcpy(outPixels.data(), rbMap_, (size_t)rbSize_);
        return true;
    }

    bool computeWaveStats(const float *data, int numCh, int n, int stride,
                          std::vector<WaveStats> &out) override
    {
        if (!computeReady_ || !data || numCh <= 0 || n <= 0 || stride < n) return false;
        const size_t inBytes = (size_t)numCh * (size_t)stride * sizeof(float);
        const uint32_t blocks = (uint32_t)((n + 31) / 32);
        const size_t outFloats = (size_t)numCh * blocks * 4;
        const size_t outBytes = outFloats * sizeof(float);

        if (csInCap_ < inBytes || csOutCap_ < outBytes) {
            d_.DeviceWaitIdle(dev_);
            if (csInCap_ < inBytes) {
                destroyBuffer(csInBuf_, csInMem_);
                csInBuf_ = 0; csInMap_ = 0;
                csInCap_ = inBytes * 2;
                if (!createBuffer(csInBuf_, csInMem_, csInCap_, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &csInMap_))
                    return false;
            }
            if (csOutCap_ < outBytes) {
                destroyBuffer(csOutBuf_, csOutMem_);
                csOutBuf_ = 0; csOutMap_ = 0;
                csOutCap_ = outBytes * 2;
                if (!createBuffer(csOutBuf_, csOutMem_, csOutCap_, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &csOutMap_))
                    return false;
            }
            bindComputeDescriptors();
        }
        std::memcpy(csInMap_, data, inBytes);

        if (d_.ResetCommandBuffer(cbCompute_, 0) != 0) return false;
        VkCommandBufferBeginInfo bi{};
        bi.s_type = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = 0x00000001u;
        if (d_.BeginCommandBuffer(cbCompute_, &bi) != 0) return false;
        d_.CmdBindPipeline(cbCompute_, VK_PIPELINE_BIND_POINT_COMPUTE, csPipe_);
        VkDescriptorSet cds[1] = { csSet_ };
        d_.CmdBindDescriptorSets(cbCompute_, VK_PIPELINE_BIND_POINT_COMPUTE, csPipeLayout_, 0, 1, cds, 0, 0);
        uint32_t pc[4] = { (uint32_t)n, (uint32_t)stride, blocks, 0 };
        d_.CmdPushConstants(cbCompute_, csPipeLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, pc);
        d_.CmdDispatch(cbCompute_, blocks, (uint32_t)numCh, 1);
        if (d_.EndCommandBuffer(cbCompute_) != 0) return false;

        if (d_.ResetFences(dev_, 1, &fence_) != 0) return false;
        VkSubmitInfo si{};
        si.s_type = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.command_buffer_count = 1;
        si.p_command_buffers = &cbCompute_;
        if (d_.QueueSubmit(queue_, 1, &si, fence_) != 0) return false;
        if (d_.WaitForFences(dev_, 1, &fence_, VK_TRUE, 2000000000ull) != 0) return false;

        const float *res = (const float *)csOutMap_;
        out.assign((size_t)numCh, WaveStats{ 1.0e30f, -1.0e30f, 0.0f, 0.0f });
        for (int ch = 0; ch < numCh; ch++) {
            WaveStats s{ 1.0e30f, -1.0e30f, 0.0f, 0.0f };
            for (uint32_t b = 0; b < blocks; b++) {
                const float *q = res + ((size_t)ch * blocks + b) * 4;
                if (q[0] < s.mn) s.mn = q[0];
                if (q[1] > s.mx) s.mx = q[1];
                s.sum += q[2];
                if (q[3] > s.maxSlope) s.maxSlope = q[3];
            }
            out[ch] = s;
        }
        return true;
    }

private:
    template <typename T> T gd(const char *n) const {
        return reinterpret_cast<T>(ia_.getDeviceProcAddr(dev_, n));
    }
    bool loadDeviceFuncs() {
#define VKD_LOAD(ret, name, ...) \
        d_.name = reinterpret_cast<PFN_vk##name>(ia_.getDeviceProcAddr(dev_, "vk" #name)); \
        if (!d_.name) return false;
        VKD_LIST(VKD_LOAD)
#undef VKD_LOAD
        return true;
    }

    uint32_t findMemoryType(uint32_t bits, uint32_t props) const {
        for (uint32_t i = 0; i < memProps_.memory_type_count; i++)
            if ((bits & (1u << i)) && (memProps_.memory_types[i].property_flags & props) == props)
                return i;
        return 0xFFFFFFFFu;
    }

    bool createBuffer(VkBuffer &buf, VkDeviceMemory &mem, VkDeviceSize size,
                      uint32_t usage, uint32_t memProps, void **mapOut) {
        VkBufferCreateInfo bci{};
        bci.s_type = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = size;
        bci.usage = usage;
        bci.sharing_mode = VK_SHARING_MODE_EXCLUSIVE;
        if (d_.CreateBuffer(dev_, &bci, 0, &buf) != 0) return false;
        VkMemoryRequirements mr{};
        d_.GetBufferMemoryRequirements(dev_, buf, &mr);
        uint32_t mt = findMemoryType(mr.memory_type_bits, memProps);
        if (mt == 0xFFFFFFFFu) { destroyBuffer(buf, mem); return false; }
        VkMemoryAllocateInfo mai{};
        mai.s_type = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocation_size = mr.size;
        mai.memory_type_index = mt;
        if (d_.AllocateMemory(dev_, &mai, 0, &mem) != 0) { destroyBuffer(buf, mem); return false; }
        if (d_.BindBufferMemory(dev_, buf, mem, 0) != 0) { destroyBuffer(buf, mem); return false; }
        if (mapOut) {
            if (d_.MapMemory(dev_, mem, 0, size, 0, mapOut) != 0) {
                destroyBuffer(buf, mem); return false;
            }
        }
        return true;
    }

    void destroyBuffer(VkBuffer &buf, VkDeviceMemory &mem) {
        if (buf && d_.DestroyBuffer) d_.DestroyBuffer(dev_, buf, 0);
        if (mem && d_.FreeMemory) d_.FreeMemory(dev_, mem, 0);
        buf = 0; mem = 0;
    }

    bool createImage(VkImage &img, VkDeviceMemory &mem, VkImageView &view,
                     uint32_t w, uint32_t h, uint32_t usage) {
        VkImageCreateInfo ici{};
        ici.s_type = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.image_type = 1; /* VK_IMAGE_TYPE_2D */
        ici.format = kFmt;
        ici.extent = { w, h, 1 };
        ici.mip_levels = 1;
        ici.array_layers = 1;
        ici.samples = 1; /* VK_SAMPLE_COUNT_1_BIT */
        ici.tiling = 0;  /* VK_IMAGE_TILING_OPTIMAL */
        ici.usage = usage;
        ici.sharing_mode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initial_layout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (d_.CreateImage(dev_, &ici, 0, &img) != 0) return false;
        VkMemoryRequirements mr{};
        d_.GetImageMemoryRequirements(dev_, img, &mr);
        uint32_t mt = findMemoryType(mr.memory_type_bits, 1u /* DEVICE_LOCAL */);
        if (mt == 0xFFFFFFFFu) mt = findMemoryType(mr.memory_type_bits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        VkMemoryAllocateInfo mai{};
        mai.s_type = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocation_size = mr.size;
        mai.memory_type_index = mt;
        if (d_.AllocateMemory(dev_, &mai, 0, &mem) != 0) return false;
        if (d_.BindImageMemory(dev_, img, mem, 0) != 0) return false;

        VkImageViewCreateInfo vci{};
        vci.s_type = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = img;
        vci.view_type = 1; /* VK_IMAGE_VIEW_TYPE_2D */
        vci.format = kFmt;
        vci.components = { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                           VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY };
        vci.subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        if (d_.CreateImageView(dev_, &vci, 0, &view) != 0) return false;
        return true;
    }

    bool createSampledTexture(TexRes &t, uint32_t w, uint32_t h) {
        if (!createImage(t.image, t.mem, t.view, w, h,
                         VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return false;
        return true;
    }

    void destroyTexture(TexRes &t) {
        if (t.view) d_.DestroyImageView(dev_, t.view, 0);
        if (t.image) d_.DestroyImage(dev_, t.image, 0);
        if (t.mem) d_.FreeMemory(dev_, t.mem, 0);
        t = {};
    }

    void uploadBackgroundWhitePlaceholder() {
        std::vector<uint32_t> black(64 * 64, 0xFF000000u);
        uploadBackground(black.data(), 64, 64);
    }

    bool createWhiteTexture() {
        if (!createSampledTexture(whiteTex_, 1, 1)) return false;
        const uint32_t px = 0xFFFFFFFFu;
        VkBuffer sb = 0; VkDeviceMemory sm = 0; void *smPtr = 0;
        if (!createBuffer(sb, sm, 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &smPtr))
            return false;
        std::memcpy(smPtr, &px, 4);
        VkCommandBuffer cb = beginOneShot();
        VkImageMemoryBarrier b{};
        b.s_type = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.src_access_mask = 0; b.dst_access_mask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.old_layout = VK_IMAGE_LAYOUT_UNDEFINED; b.new_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.src_queue_family_index = 0xFFFFFFFFu; b.dst_queue_family_index = 0xFFFFFFFFu;
        b.image = whiteTex_.image; b.subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        d_.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              0, 0, 0, 0, 0, 1, &b);
        VkBufferImageCopy region{};
        region.image_subresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.image_extent = { 1, 1, 1 };
        d_.CmdCopyBufferToImage(cb, sb, whiteTex_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        b.src_access_mask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dst_access_mask = VK_ACCESS_SHADER_READ_BIT;
        b.old_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.new_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        d_.CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                              0, 0, 0, 0, 0, 1, &b);
        endOneShot(cb);
        destroyBuffer(sb, sm);
        return true;
    }

    bool allocateVertexBuffer(size_t bytes) {
        if (!createBuffer(vbo_, vboMem_, bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &vboMap_))
            return false;
        vboCap_ = bytes;
        return true;
    }

    VkCommandBuffer beginOneShot() {
        VkCommandBufferAllocateInfo cbai{};
        cbai.s_type = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.command_pool = cmdPool_;
        cbai.level = 0;
        cbai.command_buffer_count = 1;
        VkCommandBuffer cb = 0;
        if (d_.AllocateCommandBuffers(dev_, &cbai, &cb) != 0 || !cb) return 0;
        VkCommandBufferBeginInfo bi{};
        bi.s_type = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = 0x00000001u;
        if (d_.BeginCommandBuffer(cb, &bi) != 0) {
            if (d_.FreeCommandBuffers) d_.FreeCommandBuffers(dev_, cmdPool_, 1, &cb);
            return 0;
        }
        oneShotCmd_ = cb;
        return cb;
    }

    void endOneShot(VkCommandBuffer cb) {
        d_.EndCommandBuffer(cb);
        VkSubmitInfo si{};
        si.s_type = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.command_buffer_count = 1;
        si.p_command_buffers = &cb;
        d_.ResetFences(dev_, 1, &fence_);
        d_.QueueSubmit(queue_, 1, &si, fence_);
        d_.WaitForFences(dev_, 1, &fence_, VK_TRUE, 2000000000ull);
        // Free one-shot command buffer
        if (d_.FreeCommandBuffers) d_.FreeCommandBuffers(dev_, cmdPool_, 1, &cb);
        oneShotCmd_ = 0;
    }

    bool createShader(const uint32_t *words, uint32_t count, VkShaderModule &out) {
        VkShaderModuleCreateInfo smci{};
        smci.s_type = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci.code_size = (size_t)count * 4;
        smci.p_code = words;
        return d_.CreateShaderModule(dev_, &smci, 0, &out) == 0;
    }

    bool createLayoutsAndPipelines() {
        // Graphics descriptor set layout: 1 combined image sampler
        VkDescriptorSetLayoutBinding b{};
        b.binding = 0;
        b.descriptor_type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b.descriptor_count = 1;
        b.stage_flags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo dslci{};
        dslci.s_type = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dslci.binding_count = 1;
        dslci.p_bindings = &b;
        if (d_.CreateDescriptorSetLayout(dev_, &dslci, 0, &dsl_) != 0) return false;

        VkPushConstantRange pcr{ VK_SHADER_STAGE_VERTEX_BIT, 0, 16 };
        VkPipelineLayoutCreateInfo plci{};
        plci.s_type = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci.set_layout_count = 1;
        plci.p_set_layouts = &dsl_;
        plci.push_constant_range_count = 1;
        plci.p_push_constant_ranges = &pcr;
        if (d_.CreatePipelineLayout(dev_, &plci, 0, &pipeLayout_) != 0) return false;

        // Render pass
        VkAttachmentDescription att{};
        att.format = kFmt;
        att.samples = 1;
        att.load_op = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att.store_op = VK_ATTACHMENT_STORE_OP_STORE;
        att.stencil_load_op = 0;
        att.stencil_store_op = 0;
        att.initial_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att.final_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkAttachmentReference ref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkSubpassDescription sub{};
        sub.pipeline_bind_point = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.color_attachment_count = 1;
        sub.p_color_attachments = &ref;
        VkRenderPassCreateInfo rpci{};
        rpci.s_type = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachment_count = 1;
        rpci.p_attachments = &att;
        rpci.subpass_count = 1;
        rpci.p_subpasses = &sub;
        if (d_.CreateRenderPass(dev_, &rpci, 0, &renderPass_) != 0) return false;

        VkShaderModule vs = 0, fs = 0;
        if (!createShader(kVsSpv, kVsSpvWords, vs) || !createShader(kFsSpv, kFsSpvWords, fs)) return false;

        VkPipelineShaderStageCreateInfo stages[2]{};
        for (int i = 0; i < 2; i++) {
            stages[i].s_type = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[i].stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[i].module = i == 0 ? vs : fs;
            stages[i].p_name = "main";
        }
        VkVertexInputBindingDescription vib{ 0, sizeof(GpuVertex), VK_VERTEX_INPUT_RATE_VERTEX };
        VkVertexInputAttributeDescription via[3] = {
            { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 },
            { 1, 0, VK_FORMAT_R32G32_SFLOAT, 8 },
            { 2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16 }
        };
        VkPipelineVertexInputStateCreateInfo vis{};
        vis.s_type = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vis.vertex_binding_description_count = 1;
        vis.p_vertex_binding_descriptions = &vib;
        vis.vertex_attribute_description_count = 3;
        vis.p_vertex_attribute_descriptions = via;

        VkPipelineInputAssemblyStateCreateInfo iasTri{};
        iasTri.s_type = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        iasTri.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineInputAssemblyStateCreateInfo iasLine = iasTri;
        iasLine.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;

        VkPipelineViewportStateCreateInfo vps{};
        vps.s_type = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vps.viewport_count = 1; vps.scissor_count = 1;

        VkPipelineRasterizationStateCreateInfo rs{};
        rs.s_type = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygon_mode = VK_POLYGON_MODE_FILL;
        rs.cull_mode = 0;
        rs.front_face = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.line_width = 1.0f;

        VkPipelineMultisampleStateCreateInfo ms{};
        ms.s_type = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterization_samples = 1;

        VkPipelineColorBlendAttachmentState cba{};
        cba.blend_enable = 0;
        cba.color_write_mask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cbs{};
        cbs.s_type = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cbs.attachment_count = 1;
        cbs.p_attachments = &cba;

        uint32_t dynStates[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dss{};
        dss.s_type = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dss.dynamic_state_count = 2;
        dss.p_dynamic_states = dynStates;

        VkGraphicsPipelineCreateInfo gpci{};
        gpci.s_type = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gpci.stage_count = 2;
        gpci.p_stages = stages;
        gpci.p_vertex_input_state = &vis;
        gpci.p_viewport_state = &vps;
        gpci.p_rasterization_state = &rs;
        gpci.p_multisample_state = &ms;
        gpci.p_color_blend_state = &cbs;
        gpci.p_dynamic_state = &dss;
        gpci.layout = pipeLayout_;
        gpci.render_pass = renderPass_;
        gpci.subpass = 0;

        VkGraphicsPipelineCreateInfo triCI = gpci; triCI.p_input_assembly_state = &iasTri;
        VkGraphicsPipelineCreateInfo lineCI = gpci; lineCI.p_input_assembly_state = &iasLine;
        VkResult r1 = d_.CreateGraphicsPipelines(dev_, 0, 1, &triCI, 0, &pipeTri_);
        VkResult r2 = d_.CreateGraphicsPipelines(dev_, 0, 1, &lineCI, 0, &pipeLine_);
        d_.DestroyShaderModule(dev_, vs, 0);
        d_.DestroyShaderModule(dev_, fs, 0);
        if (r1 != 0 || r2 != 0) {
            AppLog::add("ui", "WARN", "Vulkan graphics pipeline creation failed (%d, %d)", (int)r1, (int)r2);
            return false;
        }

        // Descriptor pool & sets for graphics (bg + white)
        VkDescriptorPoolSize ps{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 };
        VkDescriptorPoolCreateInfo dpci{};
        dpci.s_type = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpci.max_sets = 8;
        dpci.pool_size_count = 1;
        dpci.p_pool_sizes = &ps;
        if (d_.CreateDescriptorPool(dev_, &dpci, 0, &descPool_) != 0) return false;

        VkDescriptorSetLayout layouts[2] = { dsl_, dsl_ };
        VkDescriptorSetAllocateInfo dsai{};
        dsai.s_type = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptor_pool = descPool_;
        dsai.descriptor_set_count = 2;
        dsai.p_set_layouts = layouts;
        VkDescriptorSet sets[2] = { 0, 0 };
        if (d_.AllocateDescriptorSets(dev_, &dsai, sets) != 0) return false;
        bgSet_ = sets[0]; whiteSet_ = sets[1];
        updateImageSet(bgSet_, 0, 0);
        updateImageSet(whiteSet_, whiteTex_.view, sampler_);
        return true;
    }

    void updateImageSet(VkDescriptorSet set, VkImageView view, VkSampler samp) {
        VkDescriptorImageInfo ii{};
        ii.sampler = samp ? samp : sampler_;
        ii.image_view = view ? view : whiteTex_.view;
        ii.image_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkWriteDescriptorSet w{};
        w.s_type = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dst_set = set;
        w.dst_binding = 0;
        w.descriptor_count = 1;
        w.descriptor_type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.p_image_info = &ii;
        d_.UpdateDescriptorSets(dev_, 1, &w, 0, 0);
    }

    bool createComputeObjects() {
        VkDescriptorSetLayoutBinding binds[2]{};
        for (int i = 0; i < 2; i++) {
            binds[i].binding = (uint32_t)i;
            binds[i].descriptor_type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            binds[i].descriptor_count = 1;
            binds[i].stage_flags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo dslci{};
        dslci.s_type = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dslci.binding_count = 2;
        dslci.p_bindings = binds;
        if (d_.CreateDescriptorSetLayout(dev_, &dslci, 0, &csDsl_) != 0) return false;

        VkPushConstantRange pcr{ VK_SHADER_STAGE_COMPUTE_BIT, 0, 16 };
        VkPipelineLayoutCreateInfo plci{};
        plci.s_type = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci.set_layout_count = 1;
        plci.p_set_layouts = &csDsl_;
        plci.push_constant_range_count = 1;
        plci.p_push_constant_ranges = &pcr;
        if (d_.CreatePipelineLayout(dev_, &plci, 0, &csPipeLayout_) != 0) return false;

        VkShaderModule sm = 0;
        if (!createShader(kStatsCsSpv, kStatsCsSpvWords, sm)) return false;
        VkComputePipelineCreateInfo cpci{};
        cpci.s_type = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpci.stage.s_type = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpci.stage.module = sm;
        cpci.stage.p_name = "main";
        cpci.layout = csPipeLayout_;
        VkResult r = d_.CreateComputePipelines(dev_, 0, 1, &cpci, 0, &csPipe_);
        d_.DestroyShaderModule(dev_, sm, 0);
        if (r != 0) {
            AppLog::add("ui", "WARN", "Vulkan compute pipeline failed (%d)", (int)r);
            return false;
        }

        VkDescriptorPoolSize ps{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 };
        VkDescriptorPoolCreateInfo dpci{};
        dpci.s_type = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpci.max_sets = 1;
        dpci.pool_size_count = 1;
        dpci.p_pool_sizes = &ps;
        if (d_.CreateDescriptorPool(dev_, &dpci, 0, &csPool_) != 0) return false;
        VkDescriptorSetAllocateInfo dsai{};
        dsai.s_type = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptor_pool = csPool_;
        dsai.descriptor_set_count = 1;
        dsai.p_set_layouts = &csDsl_;
        if (d_.AllocateDescriptorSets(dev_, &dsai, &csSet_) != 0) return false;

        // Allocate initial buffers
        csInCap_ = 16 * 2048 * 4;
        csOutCap_ = 16 * 64 * 16;
        if (!createBuffer(csInBuf_, csInMem_, csInCap_, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &csInMap_)) return false;
        if (!createBuffer(csOutBuf_, csOutMem_, csOutCap_, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &csOutMap_)) return false;
        bindComputeDescriptors();
        computeReady_ = true;
        return true;
    }

    void bindComputeDescriptors() {
        VkDescriptorBufferInfo bi[2] = {
            { csInBuf_, 0, csInCap_ }, { csOutBuf_, 0, csOutCap_ }
        };
        VkWriteDescriptorSet w[2]{};
        for (int i = 0; i < 2; i++) {
            w[i].s_type = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dst_set = csSet_;
            w[i].dst_binding = (uint32_t)i;
            w[i].descriptor_count = 1;
            w[i].descriptor_type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[i].p_buffer_info = &bi[i];
        }
        d_.UpdateDescriptorSets(dev_, 2, w, 0, 0);
    }

    void destroyTarget() {
        if (targetFb_) d_.DestroyFramebuffer(dev_, targetFb_, 0);
        targetFb_ = 0;
        if (targetView_) d_.DestroyImageView(dev_, targetView_, 0);
        targetView_ = 0;
        if (targetImg_) d_.DestroyImage(dev_, targetImg_, 0);
        targetImg_ = 0;
        if (targetMem_) d_.FreeMemory(dev_, targetMem_, 0);
        targetMem_ = 0;
        destroyBuffer(rbBuf_, rbMem_);
        rbMap_ = 0; rbSize_ = 0;
        targetW_ = targetH_ = 0;
    }

    void destroy() {
        if (!dev_) return;
        if (d_.DeviceWaitIdle) d_.DeviceWaitIdle(dev_);
        destroyTarget();
        destroyTexture(bgTex_);
        destroyTexture(whiteTex_);
        destroyBuffer(vbo_, vboMem_);
        destroyBuffer(stageBuf_, stageMem_);
        destroyBuffer(csInBuf_, csInMem_);
        destroyBuffer(csOutBuf_, csOutMem_);
        if (csPipe_) d_.DestroyPipeline(dev_, csPipe_, 0);
        if (csPool_) d_.DestroyDescriptorPool(dev_, csPool_, 0);
        if (csPipeLayout_) d_.DestroyPipelineLayout(dev_, csPipeLayout_, 0);
        if (csDsl_) d_.DestroyDescriptorSetLayout(dev_, csDsl_, 0);
        if (pipeTri_) d_.DestroyPipeline(dev_, pipeTri_, 0);
        if (pipeLine_) d_.DestroyPipeline(dev_, pipeLine_, 0);
        if (descPool_) d_.DestroyDescriptorPool(dev_, descPool_, 0);
        if (pipeLayout_) d_.DestroyPipelineLayout(dev_, pipeLayout_, 0);
        if (dsl_) d_.DestroyDescriptorSetLayout(dev_, dsl_, 0);
        if (renderPass_) d_.DestroyRenderPass(dev_, renderPass_, 0);
        if (fence_) d_.DestroyFence(dev_, fence_, 0);
        if (sampler_) d_.DestroySampler(dev_, sampler_, 0);
        if (cmdPool_) d_.DestroyCommandPool(dev_, cmdPool_, 0);
        if (d_.DestroyDevice) d_.DestroyDevice(dev_, 0);
        dev_ = 0;
        ready_ = false;
    }


    GpuDeviceInfo info_;
    VkPhysicalDevice pd_ = 0;
    VkDevice dev_ = 0;
    VkQueue queue_ = 0;
    uint32_t qfi_ = 0;
    VkInstApi ia_;
    VkDevApi d_;
    PFN_vkGetInstanceProcAddr gipa_ = 0;
    PFN_vkGetDeviceProcAddr gdipa_ = 0;
    VkPhysicalDeviceMemoryProperties memProps_{};

    VkRenderPass renderPass_ = 0;
    VkDescriptorSetLayout dsl_ = 0;
    VkPipelineLayout pipeLayout_ = 0;
    VkDescriptorPool descPool_ = 0;
    VkDescriptorSet bgSet_ = 0, whiteSet_ = 0;
    VkPipeline pipeTri_ = 0, pipeLine_ = 0;
    VkSampler sampler_ = 0;

    VkCommandPool cmdPool_ = 0;
    VkCommandBuffer cbMain_ = 0, cbCompute_ = 0, oneShotCmd_ = 0;
    VkFence fence_ = 0;

    TexRes bgTex_, whiteTex_;
    int bgW_ = 0, bgH_ = 0;

    VkImage targetImg_ = 0;
    VkImageView targetView_ = 0;
    VkDeviceMemory targetMem_ = 0;
    VkFramebuffer targetFb_ = 0;
    int targetW_ = 0, targetH_ = 0;

    VkBuffer rbBuf_ = 0; VkDeviceMemory rbMem_ = 0; void *rbMap_ = 0;
    VkDeviceSize rbSize_ = 0;

    VkBuffer stageBuf_ = 0; VkDeviceMemory stageMem_ = 0; void *stageMap_ = 0;
    VkDeviceSize stageCap_ = 0;
    bool bgPendingUpload_ = false, bgNeedsInitBarrier_ = false;

    VkBuffer vbo_ = 0; VkDeviceMemory vboMem_ = 0; void *vboMap_ = 0;
    size_t vboCap_ = 0;

    // Compute
    bool computeReady_ = false;
    VkPipeline csPipe_ = 0;
    VkPipelineLayout csPipeLayout_ = 0;
    VkDescriptorSetLayout csDsl_ = 0;
    VkDescriptorPool csPool_ = 0;
    VkDescriptorSet csSet_ = 0;
    VkBuffer csInBuf_ = 0, csOutBuf_ = 0;
    VkDeviceMemory csInMem_ = 0, csOutMem_ = 0;
    void *csInMap_ = 0, *csOutMap_ = 0;
    size_t csInCap_ = 0, csOutCap_ = 0;

    std::string physName_, backendInfo_;
    bool ready_ = false;

public:
    // Hook called after initial resize to bind bg descriptor and create compute
    bool finishInit() {
        return true;
    }
};

} // namespace

void listVulkanGpuDevices(std::vector<GpuDeviceInfo> &out)
{
    enumerateVulkanDevices(out);
}

std::unique_ptr<Renderer> createVkRenderer(const GpuDeviceInfo &dev)
{
    auto r = std::make_unique<VkRenderer>(dev);
    if (!r->init()) return 0;
    return r;
}

} // namespace FT2Gpu
