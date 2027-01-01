#!/usr/bin/env python3
"""Generate a minimal, self-contained Vulkan C header (vk_min.h) from the
authoritative `ash` Rust bindings in the local cargo registry.

Structure field order, pointer types, array sizes, and enum constants are
parsed from the official bindings (not typed by hand), so the C struct layout
matches the Vulkan ABI exactly on 64-bit platforms.
"""
import os
import re
import sys

REG = os.path.expanduser("~/.cargo/registry/src")
ash_dir = None
for root in [os.path.join(REG, d) for d in os.listdir(REG)]:
    cand = os.path.join(root, "ash-0.38.0+1.3.281", "src", "vk")
    if os.path.isdir(cand):
        ash_dir = cand
        break
if not ash_dir:
    sys.exit("ash not found")

defs_txt = open(os.path.join(ash_dir, "definitions.rs")).read()
enums_txt = open(os.path.join(ash_dir, "enums.rs")).read()
flags_txt = open(os.path.join(ash_dir, "bitflags.rs")).read()
aliases_txt = open(os.path.join(ash_dir, "aliases.rs")).read()
prelude_txt = open(os.path.join(ash_dir, "prelude.rs")).read()
constants_txt = open(os.path.join(ash_dir, "constants.rs")).read()

# Collect type aliases (e.g. type Flags = u32, type ImageView = Image?)
# In ash 0.38 non-dispatchable handles are defined in prelude/definitions as
# `handle_nondispatchable!(Image)` macro or `pub type ...`.  We handle handles
# explicitly by name below.

DISPATCHABLE = {"Instance", "PhysicalDevice", "Device", "Queue", "CommandBuffer"}

STRUCT_NAMES = [
    "ApplicationInfo", "InstanceCreateInfo",
    "PhysicalDeviceFeatures",
    "DeviceQueueCreateInfo", "DeviceCreateInfo",
    "MemoryType", "MemoryHeap", "PhysicalDeviceMemoryProperties",
    "MemoryAllocateInfo", "MemoryRequirements",
    "Extent2D", "Extent3D", "Offset2D", "Offset3D", "Rect2D",
    "ImageCreateInfo", "ComponentMapping", "ImageSubresourceRange",
    "ImageSubresourceLayers", "ImageViewCreateInfo", "SamplerCreateInfo",
    "BufferCreateInfo", "BufferCopy",
    "BufferImageCopy", "ImageMemoryBarrier", "BufferMemoryBarrier", "MemoryBarrier",
    "CommandPoolCreateInfo", "CommandBufferAllocateInfo", "CommandBufferBeginInfo", "FenceCreateInfo",
    "AttachmentDescription", "AttachmentReference", "SubpassDescription",
    "RenderPassCreateInfo", "FramebufferCreateInfo", "RenderPassBeginInfo",
    "Viewport", "SubmitInfo",
    "ShaderModuleCreateInfo", "SpecializationInfo", "PipelineShaderStageCreateInfo",
    "VertexInputBindingDescription", "VertexInputAttributeDescription",
    "PipelineVertexInputStateCreateInfo", "PipelineInputAssemblyStateCreateInfo",
    "PipelineViewportStateCreateInfo", "PipelineRasterizationStateCreateInfo",
    "PipelineMultisampleStateCreateInfo", "PipelineColorBlendAttachmentState",
    "PipelineColorBlendStateCreateInfo", "PipelineDynamicStateCreateInfo",
    "PushConstantRange", "PipelineLayoutCreateInfo", "GraphicsPipelineCreateInfo",
    "ComputePipelineCreateInfo",
    "DescriptorSetLayoutBinding", "DescriptorSetLayoutCreateInfo",
    "DescriptorPoolSize", "DescriptorPoolCreateInfo", "DescriptorSetAllocateInfo",
    "DescriptorImageInfo", "DescriptorBufferInfo", "WriteDescriptorSet",
    "PhysicalDeviceProperties",
]
# PhysicalDeviceProperties contains PhysicalDeviceLimits + SparseProperties;
# we declare it as a fixed byte buffer big enough (we only read the header
# fields: apiVersion, driverVersion, vendorID, deviceID, deviceType, deviceName).
STRUCT_NAMES.remove("PhysicalDeviceProperties")

# Parse struct bodies
struct_bodies = {}
for m in re.finditer(r"pub struct (\w+)(?:<'a>)?\s*\{(.*?)\n\}", defs_txt, re.S):
    name, body = m.group(1), m.group(2)
    fields = []
    for line in body.splitlines():
        line = line.strip()
        if not line.startswith("pub ") or "_marker" in line:
            continue
        fm = re.match(r"pub (\w+):\s*(.+?),?$", line)
        if fm:
            fields.append((fm.group(1), fm.group(2).rstrip(",").strip()))
    struct_bodies[name] = fields

handle_names = set()
for s in ["Image", "Buffer", "DeviceMemory", "CommandPool", "RenderPass",
          "Framebuffer", "ShaderModule", "PipelineLayout", "Pipeline",
          "DescriptorSetLayout", "DescriptorPool", "DescriptorSet",
          "ImageView", "Sampler", "Fence", "SurfaceKHR", "BufferView",
          "PipelineCache", "QueryPool", "Event", "DescriptorUpdateTemplate",
          "SamplerYcbcrConversion", "DebugReportCallbackEXT"]:
    handle_names.add(s)

ALL_C_TYPEDEFS = {n for n in STRUCT_NAMES}

def c_type(ty):
    ty = ty.strip()
    m = re.match(r"\[(.+?);\s*(\w+)\]$", ty)
    if m:
        return None  # handled as array by caller
    if ty.startswith("*const ") or ty.startswith("*mut "):
        inner = ty[7:] if ty.startswith("*const ") else ty[5:]
        const_kw = "const " if ty.startswith("*const ") else ""
        if inner == "c_void":
            return f"{const_kw}void *"
        return f"{const_kw}{c_scalar_type(inner)} *"
    return c_scalar_type(ty)

def c_scalar_type(t):
    t = re.sub(r"<[^>]*>", "", t).strip()
    simple = {
        "u32": "uint32_t", "i32": "int32_t", "u64": "uint64_t", "u16": "uint16_t",
        "u8": "uint8_t", "usize": "size_t", "f32": "float", "f64": "double",
        "c_char": "char", "c_void": "void", "StructureType": "VkStructureType",
        "Bool32": "VkBool32", "DeviceSize": "VkDeviceSize", "SampleMask": "uint32_t",
    }
    if t in simple:
        return simple[t]
    if t in DISPATCHABLE:
        return f"Vk{t}"
    if t in handle_names:
        return f"Vk{t}"
    if t in ALL_C_TYPEDEFS:
        return f"Vk{t}"
    # enums, flags, and aliases (all 32-bit except Flags64)
    if t == "Flags64":
        return "uint64_t"
    return f"VkFlags" if t == "Flags" else f"uint32_t"

out = []
out.append("// Generated by tools/gen_vk_min.py from ash 0.38 (Vulkan 1.3.281).")
out.append("// Self-contained minimal Vulkan core types/constants (64-bit ABI).")
out.append("#pragma once")
out.append("#include <stdint.h>")
out.append("#include <stddef.h>")
out.append("#include <stdbool.h>")
out.append("#ifdef __cplusplus")
out.append('extern "C" {')
out.append("#endif")
out.append("#define VKAPI_CALL")
out.append("typedef uint32_t VkBool32;")
out.append("typedef uint32_t VkFlags;")
out.append("typedef uint64_t VkDeviceSize;")
out.append("typedef uint32_t VkSampleMask;")
out.append("typedef uint32_t VkStructureType;")
out.append("typedef uint32_t VkResult;")
for d in sorted(DISPATCHABLE):
    out.append(f"typedef struct Vk{d}_T *Vk{d};")
for h in sorted(handle_names):
    out.append(f"typedef uint64_t Vk{h};")
out.append("typedef void (*PFN_vkVoidFunction)(void);")
out.append("typedef PFN_vkVoidFunction (*PFN_vkGetInstanceProcAddr)(VkInstance, const char*);")
out.append("typedef PFN_vkVoidFunction (*PFN_vkGetDeviceProcAddr)(VkDevice, const char*);")

# Structs: emit Vk-prefixed types, keeping field order and array dims
for name in STRUCT_NAMES:
    fields = struct_bodies.get(name)
    if not fields:
        sys.exit(f"missing struct {name} in ash definitions")
    out.append(f"typedef struct Vk{name} {{")
    for fname, fty in fields:
        arr = re.match(r"\[(.+?);\s*(\w+)\]$", fty)
        if arr:
            elem_ty, n = arr.group(1), arr.group(2)
            out.append(f"    {c_scalar_type(elem_ty)} {fname}[{n}];")
        else:
            out.append(f"    {c_type(fty)} {fname};")
    out.append(f"}} Vk{name};")

# VkClearValue union (float color[4] / depthStencil)
out.append("typedef union VkClearColorValue { float float32[4]; int32_t int32[4]; uint32_t uint32[4]; } VkClearColorValue;")
out.append("typedef union VkClearValue { VkClearColorValue color; struct { float depth; uint32_t stencil; } depthStencil; } VkClearValue;")

# Constants from enums.rs and bitflags.rs
ENUM_PREFIX = {
    "StructureType": "VK_STRUCTURE_TYPE_", "Result": "VK_", "Format": "VK_FORMAT_",
    "ImageLayout": "VK_IMAGE_LAYOUT_", "SharingMode": "VK_SHARING_MODE_",
    "ImageType": "VK_IMAGE_TYPE_", "ImageViewType": "VK_IMAGE_VIEW_TYPE_",
    "ComponentSwizzle": "VK_COMPONENT_SWIZZLE_", "Filter": "VK_FILTER_",
    "SamplerAddressMode": "VK_SAMPLER_ADDRESS_MODE_", "PipelineBindPoint": "VK_PIPELINE_BIND_POINT_",
    "PrimitiveTopology": "VK_PRIMITIVE_TOPOLOGY_", "PolygonMode": "VK_POLYGON_MODE_",
    "FrontFace": "VK_FRONT_FACE_", "AttachmentLoadOp": "VK_ATTACHMENT_LOAD_OP_",
    "AttachmentStoreOp": "VK_ATTACHMENT_STORE_OP_", "SubpassContents": "VK_SUBPASS_CONTENTS_",
    "DescriptorType": "VK_DESCRIPTOR_TYPE_", "DynamicState": "VK_DYNAMIC_STATE_",
    "VertexInputRate": "VK_VERTEX_INPUT_RATE_",
}
FLAG_PREFIX = {
    "ImageUsageFlags": "VK_IMAGE_USAGE_", "BufferUsageFlags": "VK_BUFFER_USAGE_",
    "MemoryPropertyFlags": "VK_MEMORY_PROPERTY_", "ImageAspectFlags": "VK_IMAGE_ASPECT_",
    "SampleCountFlags": "VK_SAMPLE_COUNT_", "CullModeFlags": "VK_CULL_MODE_",
    "ShaderStageFlags": "VK_SHADER_STAGE_", "PipelineStageFlags": "VK_PIPELINE_STAGE_",
    "AccessFlags": "VK_ACCESS_", "CommandPoolCreateFlags": "VK_COMMAND_POOL_CREATE_",
    "FenceCreateFlags": "VK_FENCE_CREATE_", "QueueFlags": "VK_QUEUE_",
    "ColorComponentFlags": "VK_COLOR_COMPONENT_", "CommandBufferUsageFlags": "VK_COMMAND_BUFFER_USAGE_",
}

def extract_consts(text, enum_name, prefix, is_flag=False):
    res = {}
    for m in re.finditer(r"impl " + re.escape(enum_name) + r"\s*\{(.*?)\n\}", text, re.S):
        body = m.group(1)
        for cm in re.finditer(r"pub const (\w+):\s*Self\s*=\s*Self\(\s*([0-9a-zA-Z_x]+)\s*\)", body):
            nm, val = cm.group(1), cm.group(2).replace("_", "")
            if nm.endswith("_KHR") or nm.endswith("_EXT") or nm.endswith("_AMD") or nm.endswith("_NV"):
                continue
            try:
                v = int(val, 0)
            except ValueError:
                continue
            macro = prefix + nm + ("_BIT" if is_flag and not nm.endswith("_BIT") else "")
            res[macro] = v
    return res

consts = {}
for en, pref in ENUM_PREFIX.items():
    consts.update(extract_consts(enums_txt, en, pref))
for en, pref in FLAG_PREFIX.items():
    consts.update(extract_consts(flags_txt, en, pref, True))

# SampleCountFlagBits also defined in bitflags? verify critical constants exist
required_keys = [
    "VK_FORMAT_R8G8B8A8_UNORM", "VK_FORMAT_R32G32_SFLOAT", "VK_FORMAT_R32G32B32A32_SFLOAT",
    "VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT", "VK_IMAGE_USAGE_TRANSFER_SRC_BIT", "VK_IMAGE_USAGE_TRANSFER_DST_BIT",
    "VK_IMAGE_USAGE_SAMPLED_BIT", "VK_IMAGE_USAGE_STORAGE_BIT", "VK_BUFFER_USAGE_VERTEX_BUFFER_BIT",
    "VK_BUFFER_USAGE_STORAGE_BUFFER_BIT", "VK_BUFFER_USAGE_TRANSFER_SRC_BIT", "VK_BUFFER_USAGE_TRANSFER_DST_BIT",
    "VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT", "VK_MEMORY_PROPERTY_HOST_COHERENT_BIT",
    "VK_IMAGE_LAYOUT_UNDEFINED", "VK_IMAGE_LAYOUT_GENERAL", "VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL",
    "VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL", "VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL",
    "VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL",
]
missing = [k for k in required_keys if k not in consts]
if missing:
    sys.exit(f"missing constants: {missing}")

for k in sorted(consts):
    out.append(f"#define {k} {consts[k]}u")

# Extra non-enum constants
extra = {
    "VK_QUEUE_GRAPHICS_BIT": 1,
    "VK_COMPUTE_STAGE": 0,
    "VK_REMAINING_ARRAY_LAYERS": "0xFFFFFFFFu",
    "VK_REMAINING_MIP_LEVELS": "0xFFFFFFFFu",
    "VK_WHOLE_SIZE": "0xFFFFFFFFFFFFFFFFULL",
    "VK_API_VERSION_1_0": "(1u<<22)",
    "VK_API_VERSION_1_1": "((1u<<22)|(1u<<12))",
    "VK_TRUE": "1",
    "VK_FALSE": "0",
}
# Override specific flag bit value names (ash bitflags include e.g. HOST_COHERENT_BIT already)
for k in ["VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT", "VK_MEMORY_PROPERTY_HOST_COHERENT_BIT",
          "VK_QUEUE_GRAPHICS_BIT", "VK_IMAGE_ASPECT_COLOR_BIT"]:
    if k in consts:
        extra.pop(k, None)

for k, v in extra.items():
    out.append(f"#define {k} {v}")

out.append("typedef struct VkPhysicalDevicePropertiesHeader { uint32_t apiVersion; uint32_t driverVersion; uint32_t vendorID; uint32_t deviceID; uint32_t deviceType; char deviceName[256]; } VkPhysicalDevicePropertiesHeader;")
out.append("/* vkGetPhysicalDeviceProperties writes the full struct; pass a >=2048 byte buffer and cast to VkPhysicalDevicePropertiesHeader for the header fields. */")
out.append("typedef struct VkPhysicalDeviceProperties { uint32_t apiVersion; uint32_t driverVersion; uint32_t vendorID; uint32_t deviceID; uint32_t deviceType; char deviceName[256]; uint8_t _tail[2048]; } VkPhysicalDeviceProperties;")

# Function pointer typedefs (core subset used by our backend)
PFN_SIGS = [
    ("VkResult", "vkCreateInstance", "const VkInstanceCreateInfo *, const void *, VkInstance *"),
    ("void", "vkDestroyInstance", "VkInstance, const void *"),
    ("VkResult", "vkEnumeratePhysicalDevices", "VkInstance, uint32_t *, VkPhysicalDevice *"),
    ("void", "vkGetPhysicalDeviceProperties", "VkPhysicalDevice, VkPhysicalDeviceProperties *"),
    ("void", "vkGetPhysicalDeviceMemoryProperties", "VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *"),
    ("void", "vkGetPhysicalDeviceQueueFamilyProperties", "VkPhysicalDevice, uint32_t *, void *"),
    ("VkResult", "vkCreateDevice", "VkPhysicalDevice, const VkDeviceCreateInfo *, const void *, VkDevice *"),
    ("void", "vkDestroyDevice", "VkDevice, const void *"),
    ("void", "vkGetDeviceQueue", "VkDevice, uint32_t, uint32_t, VkQueue *"),
    ("VkResult", "vkDeviceWaitIdle", "VkDevice"),
    ("VkResult", "vkQueueSubmit", "VkQueue, uint32_t, const VkSubmitInfo *, VkFence"),
    ("VkResult", "vkQueueWaitIdle", "VkQueue"),
    ("VkResult", "vkAllocateMemory", "VkDevice, const VkMemoryAllocateInfo *, const void *, VkDeviceMemory *"),
    ("void", "vkFreeMemory", "VkDevice, VkDeviceMemory, const void *"),
    ("VkResult", "vkMapMemory", "VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkFlags, void **"),
    ("void", "vkUnmapMemory", "VkDevice, VkDeviceMemory"),
    ("VkResult", "vkCreateImage", "VkDevice, const VkImageCreateInfo *, const void *, VkImage *"),
    ("void", "vkDestroyImage", "VkDevice, VkImage, const void *"),
    ("void", "vkGetImageMemoryRequirements", "VkDevice, VkImage, VkMemoryRequirements *"),
    ("VkResult", "vkBindImageMemory", "VkDevice, VkImage, VkDeviceMemory, VkDeviceSize"),
    ("VkResult", "vkCreateImageView", "VkDevice, const VkImageViewCreateInfo *, const void *, VkImageView *"),
    ("void", "vkDestroyImageView", "VkDevice, VkImageView, const void *"),
    ("VkResult", "vkCreateSampler", "VkDevice, const VkSamplerCreateInfo *, const void *, VkSampler *"),
    ("void", "vkDestroySampler", "VkDevice, VkSampler, const void *"),
    ("VkResult", "vkCreateBuffer", "VkDevice, const VkBufferCreateInfo *, const void *, VkBuffer *"),
    ("void", "vkDestroyBuffer", "VkDevice, VkBuffer, const void *"),
    ("void", "vkGetBufferMemoryRequirements", "VkDevice, VkBuffer, VkMemoryRequirements *"),
    ("VkResult", "vkBindBufferMemory", "VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize"),
    ("VkResult", "vkCreateCommandPool", "VkDevice, const VkCommandPoolCreateInfo *, const void *, VkCommandPool *"),
    ("void", "vkDestroyCommandPool", "VkDevice, VkCommandPool, const void *"),
    ("void", "vkFreeCommandBuffers", "VkDevice, VkCommandPool, uint32_t, const VkCommandBuffer *"),
    ("VkResult", "vkAllocateCommandBuffers", "VkDevice, const VkCommandBufferAllocateInfo *, VkCommandBuffer *"),
    ("VkResult", "vkBeginCommandBuffer", "VkCommandBuffer, const VkCommandBufferBeginInfo *"),
    ("VkResult", "vkEndCommandBuffer", "VkCommandBuffer"),
    ("VkResult", "vkResetCommandBuffer", "VkCommandBuffer, VkFlags"),
    ("VkResult", "vkCreateRenderPass", "VkDevice, const VkRenderPassCreateInfo *, const void *, VkRenderPass *"),
    ("void", "vkDestroyRenderPass", "VkDevice, VkRenderPass, const void *"),
    ("VkResult", "vkCreateFramebuffer", "VkDevice, const VkFramebufferCreateInfo *, const void *, VkFramebuffer *"),
    ("void", "vkDestroyFramebuffer", "VkDevice, VkFramebuffer, const void *"),
    ("VkResult", "vkCreateShaderModule", "VkDevice, const VkShaderModuleCreateInfo *, const void *, VkShaderModule *"),
    ("void", "vkDestroyShaderModule", "VkDevice, VkShaderModule, const void *"),
    ("VkResult", "vkCreatePipelineLayout", "VkDevice, const VkPipelineLayoutCreateInfo *, const void *, VkPipelineLayout *"),
    ("void", "vkDestroyPipelineLayout", "VkDevice, VkPipelineLayout, const void *"),
    ("VkResult", "vkCreateGraphicsPipelines", "VkDevice, uint64_t, uint32_t, const VkGraphicsPipelineCreateInfo *, const void *, VkPipeline *"),
    ("VkResult", "vkCreateComputePipelines", "VkDevice, uint64_t, uint32_t, const VkComputePipelineCreateInfo *, const void *, VkPipeline *"),
    ("void", "vkDestroyPipeline", "VkDevice, VkPipeline, const void *"),
    ("VkResult", "vkCreateDescriptorSetLayout", "VkDevice, const VkDescriptorSetLayoutCreateInfo *, const void *, VkDescriptorSetLayout *"),
    ("void", "vkDestroyDescriptorSetLayout", "VkDevice, VkDescriptorSetLayout, const void *"),
    ("VkResult", "vkCreateDescriptorPool", "VkDevice, const VkDescriptorPoolCreateInfo *, const void *, VkDescriptorPool *"),
    ("void", "vkDestroyDescriptorPool", "VkDevice, VkDescriptorPool, const void *"),
    ("VkResult", "vkAllocateDescriptorSets", "VkDevice, const VkDescriptorSetAllocateInfo *, VkDescriptorSet *"),
    ("void", "vkUpdateDescriptorSets", "VkDevice, uint32_t, const VkWriteDescriptorSet *, uint32_t, const void *"),
    ("VkResult", "vkCreateFence", "VkDevice, const VkFenceCreateInfo *, const void *, VkFence *"),
    ("void", "vkDestroyFence", "VkDevice, VkFence, const void *"),
    ("VkResult", "vkWaitForFences", "VkDevice, uint32_t, const VkFence *, VkBool32, uint64_t"),
    ("VkResult", "vkResetFences", "VkDevice, uint32_t, const VkFence *"),
    ("void", "vkCmdBeginRenderPass", "VkCommandBuffer, const VkRenderPassBeginInfo *, uint32_t"),
    ("void", "vkCmdEndRenderPass", "VkCommandBuffer"),
    ("void", "vkCmdBindPipeline", "VkCommandBuffer, uint32_t, VkPipeline"),
    ("void", "vkCmdSetViewport", "VkCommandBuffer, uint32_t, uint32_t, const VkViewport *"),
    ("void", "vkCmdSetScissor", "VkCommandBuffer, uint32_t, uint32_t, const VkRect2D *"),
    ("void", "vkCmdBindDescriptorSets", "VkCommandBuffer, uint32_t, VkPipelineLayout, uint32_t, uint32_t, const VkDescriptorSet *, uint32_t, const uint32_t *"),
    ("void", "vkCmdBindVertexBuffers", "VkCommandBuffer, uint32_t, uint32_t, const VkBuffer *, const VkDeviceSize *"),
    ("void", "vkCmdDraw", "VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t"),
    ("void", "vkCmdDispatch", "VkCommandBuffer, uint32_t, uint32_t, uint32_t"),
    ("void", "vkCmdPushConstants", "VkCommandBuffer, VkPipelineLayout, uint32_t, uint32_t, uint32_t, const void *"),
    ("void", "vkCmdPipelineBarrier", "VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t, const VkMemoryBarrier *, uint32_t, const VkBufferMemoryBarrier *, uint32_t, const VkImageMemoryBarrier *"),
    ("void", "vkCmdCopyBufferToImage", "VkCommandBuffer, VkBuffer, VkImage, uint32_t, uint32_t, const VkBufferImageCopy *"),
    ("void", "vkCmdCopyImageToBuffer", "VkCommandBuffer, VkImage, uint32_t, VkBuffer, uint32_t, const VkBufferImageCopy *"),
    ("void", "vkCmdCopyBuffer", "VkCommandBuffer, VkBuffer, VkBuffer, uint32_t, const VkBufferCopy *"),
]
for ret, name, args in PFN_SIGS:
    out.append(f"typedef {ret} (VKAPI_CALL *PFN_{name})(" + (args if args else "void") + ");")

out.append("#ifdef __cplusplus")
out.append("}")
out.append("#endif")

dst = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "vk_min.h")
with open(dst, "w") as f:
    f.write("\n".join(out) + "\n")
print("wrote", dst)
