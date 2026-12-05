/* WKC local (hotbar P2): a tiny Vulkan harness for the overlay GPU tests (no window, no game data). */
#pragma once
#ifdef NDEBUG
#undef NDEBUG
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#include "rsx_shader_spirv.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

#define OVT_FNS(X) \
 X(vkCreateInstance) X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) \
 X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkCreateDevice) X(vkDestroyDevice) \
 X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkCreateImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) \
 X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImageView) X(vkDestroyImage) X(vkFreeMemory) X(vkCreateBuffer) \
 X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkDestroyBuffer) X(vkMapMemory) X(vkUnmapMemory) \
 X(vkCreateRenderPass) X(vkDestroyRenderPass) X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCreateShaderModule) \
 X(vkDestroyShaderModule) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateComputePipelines) \
 X(vkDestroyPipeline) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) X(vkCreateDescriptorPool) \
 X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreateCommandPool) \
 X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
 X(vkResetCommandBuffer) X(vkQueueSubmit) X(vkQueueWaitIdle) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) \
 X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdDispatch) X(vkCmdCopyImageToBuffer) X(vkCmdCopyBufferToImage) \
 X(vkCmdPipelineBarrier) X(vkCmdClearColorImage) X(vkGetInstanceProcAddr)
#define OVT_DECL(name) static PFN_##name name;
OVT_FNS(OVT_DECL)

struct OvtImage { VkImage img = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; };
struct OvtBuffer { VkBuffer buf = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; void* ptr = nullptr; };
struct Ovt {
    HMODULE lib = nullptr; VkInstance instance = VK_NULL_HANDLE; VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE; VkQueue queue = VK_NULL_HANDLE; uint32_t family = 0;
    VkPhysicalDeviceMemoryProperties memory{}; VkCommandPool pool = VK_NULL_HANDLE; VkCommandBuffer cmd = VK_NULL_HANDLE;
};
static Ovt G;
static void ovt_ok(VkResult r) { assert(r == VK_SUCCESS); (void)r; }
static uint32_t ovt_type(uint32_t bits, VkMemoryPropertyFlags f)
{
    for (uint32_t i = 0; i < G.memory.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (G.memory.memoryTypes[i].propertyFlags & f) == f) return i;
    assert(!"memory type"); return 0;
}
static void ovt_init()
{
    G.lib = LoadLibraryA("vulkan-1.dll"); assert(G.lib);
#define OVT_LOAD(name) name = reinterpret_cast<PFN_##name>(GetProcAddress(G.lib, #name)); assert(name);
    OVT_FNS(OVT_LOAD)
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ic.pApplicationInfo = &app;
    ovt_ok(vkCreateInstance(&ic, nullptr, &G.instance));
    uint32_t n = 0; ovt_ok(vkEnumeratePhysicalDevices(G.instance, &n, nullptr)); assert(n);
    std::vector<VkPhysicalDevice> d(n); ovt_ok(vkEnumeratePhysicalDevices(G.instance, &n, d.data()));
    G.phys = d[0];
    for (auto c : d) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(c, &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) { G.phys = c; break; } }
    vkGetPhysicalDeviceMemoryProperties(G.phys, &G.memory);
    vkGetPhysicalDeviceQueueFamilyProperties(G.phys, &n, nullptr);
    std::vector<VkQueueFamilyProperties> f(n); vkGetPhysicalDeviceQueueFamilyProperties(G.phys, &n, f.data());
    while (G.family < n && !(f[G.family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) G.family++;
    assert(G.family < n);
    float pr = 1; VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qi.queueFamilyIndex = G.family; qi.queueCount = 1; qi.pQueuePriorities = &pr;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi;
    ovt_ok(vkCreateDevice(G.phys, &di, nullptr, &G.device));
    vkGetDeviceQueue(G.device, G.family, 0, &G.queue);
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pi.queueFamilyIndex = G.family;
    ovt_ok(vkCreateCommandPool(G.device, &pi, nullptr, &G.pool));
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ai.commandPool = G.pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
    ovt_ok(vkAllocateCommandBuffers(G.device, &ai, &G.cmd));
}
static void ovt_done()
{
    ovt_ok(vkDeviceWaitIdle(G.device));
    vkDestroyCommandPool(G.device, G.pool, nullptr);
    vkDestroyDevice(G.device, nullptr); vkDestroyInstance(G.instance, nullptr); FreeLibrary(G.lib);
}
static OvtImage ovt_image(VkFormat fmt, uint32_t w, uint32_t h, VkImageUsageFlags usage)
{
    OvtImage im;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ci.imageType = VK_IMAGE_TYPE_2D; ci.format = fmt; ci.extent = {w, h, 1};
    ci.mipLevels = ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.usage = usage;
    ovt_ok(vkCreateImage(G.device, &ci, nullptr, &im.img));
    VkMemoryRequirements r; vkGetImageMemoryRequirements(G.device, im.img, &r);
    VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; a.allocationSize = r.size; a.memoryTypeIndex = ovt_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ovt_ok(vkAllocateMemory(G.device, &a, nullptr, &im.mem)); ovt_ok(vkBindImageMemory(G.device, im.img, im.mem, 0));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = im.img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = fmt;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    ovt_ok(vkCreateImageView(G.device, &vi, nullptr, &im.view));
    return im;
}
static void ovt_free(OvtImage& im) { vkDestroyImageView(G.device, im.view, nullptr); vkDestroyImage(G.device, im.img, nullptr); vkFreeMemory(G.device, im.mem, nullptr); im = OvtImage(); }
static OvtBuffer ovt_buffer(VkDeviceSize size)
{
    OvtBuffer b;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = size; bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    ovt_ok(vkCreateBuffer(G.device, &bi, nullptr, &b.buf));
    VkMemoryRequirements r; vkGetBufferMemoryRequirements(G.device, b.buf, &r);
    VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; a.allocationSize = r.size;
    a.memoryTypeIndex = ovt_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    ovt_ok(vkAllocateMemory(G.device, &a, nullptr, &b.mem)); ovt_ok(vkBindBufferMemory(G.device, b.buf, b.mem, 0));
    ovt_ok(vkMapMemory(G.device, b.mem, 0, VK_WHOLE_SIZE, 0, &b.ptr));
    return b;
}
static void ovt_free(OvtBuffer& b) { vkUnmapMemory(G.device, b.mem); vkDestroyBuffer(G.device, b.buf, nullptr); vkFreeMemory(G.device, b.mem, nullptr); b = OvtBuffer(); }
static void ovt_begin()
{
    ovt_ok(vkResetCommandBuffer(G.cmd, 0));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; ovt_ok(vkBeginCommandBuffer(G.cmd, &bi));
}
static void ovt_submit()
{
    ovt_ok(vkEndCommandBuffer(G.cmd));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &G.cmd;
    ovt_ok(vkQueueSubmit(G.queue, 1, &si, VK_NULL_HANDLE)); ovt_ok(vkQueueWaitIdle(G.queue));
}
/* The production backend's barrier: everything in GENERAL, all commands to all commands. */
static void ovt_barrier(VkImage img, VkImageLayout old_layout = VK_IMAGE_LAYOUT_GENERAL)
{
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = old_layout; b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(G.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}
static void ovt_upload(const OvtImage& im, uint32_t w, uint32_t h, const void* px, uint32_t bpp)
{
    OvtBuffer b = ovt_buffer((VkDeviceSize)w * h * bpp); std::memcpy(b.ptr, px, (size_t)w * h * bpp);
    ovt_begin(); ovt_barrier(im.img, VK_IMAGE_LAYOUT_UNDEFINED);
    VkBufferImageCopy r{}; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(G.cmd, b.buf, im.img, VK_IMAGE_LAYOUT_GENERAL, 1, &r); ovt_barrier(im.img); ovt_submit(); ovt_free(b);
}
static std::vector<uint8_t> ovt_read(const OvtImage& im, uint32_t w, uint32_t h, uint32_t bpp = 4)
{
    OvtBuffer b = ovt_buffer((VkDeviceSize)w * h * bpp);
    ovt_begin(); ovt_barrier(im.img);
    VkBufferImageCopy r{}; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(G.cmd, im.img, VK_IMAGE_LAYOUT_GENERAL, b.buf, 1, &r); ovt_submit();
    std::vector<uint8_t> out((size_t)w * h * bpp); std::memcpy(out.data(), b.ptr, out.size()); ovt_free(b);
    return out;
}
/* A compute pass like the backend's vk_cpass: HLSL through the production translator, bindings 0..n-1. */
struct OvtPass { VkDescriptorSetLayout dsl{}; VkPipelineLayout pl{}; VkPipeline pipe{}; VkDescriptorPool pool{}; VkDescriptorSet set{}; std::vector<VkDescriptorType> types; };
static OvtPass ovt_pass(const char* hlsl, std::vector<VkDescriptorType> types)
{
    OvtPass p; p.types = types;
    static uint32_t spv[131072]; uint32_t n = 0; char log[4096] = {};
    if (rsx_hlsl_to_spirv(hlsl, RSX_SHADER_STAGE_COMPUTE, spv, 131072, &n, log, sizeof log)) { std::fprintf(stderr, "shader: %s\n", log); assert(!"shader"); }
    std::vector<VkDescriptorSetLayoutBinding> b; std::vector<VkDescriptorPoolSize> s;
    for (uint32_t i = 0; i < types.size(); i++) { b.push_back({i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}); s.push_back({types[i], 1}); }
    VkDescriptorSetLayoutCreateInfo dc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; dc.bindingCount = (uint32_t)b.size(); dc.pBindings = b.data();
    ovt_ok(vkCreateDescriptorSetLayout(G.device, &dc, nullptr, &p.dsl));
    VkPipelineLayoutCreateInfo lc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; lc.setLayoutCount = 1; lc.pSetLayouts = &p.dsl;
    ovt_ok(vkCreatePipelineLayout(G.device, &lc, nullptr, &p.pl));
    VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; sm.codeSize = n * 4; sm.pCode = spv;
    VkShaderModule mod; ovt_ok(vkCreateShaderModule(G.device, &sm, nullptr, &mod));
    VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr}; cp.layout = p.pl;
    ovt_ok(vkCreateComputePipelines(G.device, VK_NULL_HANDLE, 1, &cp, nullptr, &p.pipe)); vkDestroyShaderModule(G.device, mod, nullptr);
    VkDescriptorPoolCreateInfo pc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pc.maxSets = 1; pc.poolSizeCount = (uint32_t)s.size(); pc.pPoolSizes = s.data();
    ovt_ok(vkCreateDescriptorPool(G.device, &pc, nullptr, &p.pool));
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = p.pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &p.dsl;
    ovt_ok(vkAllocateDescriptorSets(G.device, &ai, &p.set));
    return p;
}
static void ovt_run(OvtPass& p, std::vector<VkImageView> views, uint32_t gx, uint32_t gy)
{
    std::vector<VkDescriptorImageInfo> ii(views.size()); std::vector<VkWriteDescriptorSet> w(views.size());
    for (size_t i = 0; i < views.size(); i++) {
        ii[i] = {VK_NULL_HANDLE, views[i], VK_IMAGE_LAYOUT_GENERAL};
        w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w[i].dstSet = p.set; w[i].dstBinding = (uint32_t)i; w[i].descriptorCount = 1;
        w[i].descriptorType = p.types[i]; w[i].pImageInfo = &ii[i];
    }
    vkUpdateDescriptorSets(G.device, (uint32_t)w.size(), w.data(), 0, nullptr);
    vkCmdBindPipeline(G.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipe);
    vkCmdBindDescriptorSets(G.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pl, 0, 1, &p.set, 0, nullptr);
    vkCmdDispatch(G.cmd, gx, gy, 1);
}
static void ovt_free(OvtPass& p)
{
    vkDestroyPipeline(G.device, p.pipe, nullptr); vkDestroyPipelineLayout(G.device, p.pl, nullptr);
    vkDestroyDescriptorPool(G.device, p.pool, nullptr); vkDestroyDescriptorSetLayout(G.device, p.dsl, nullptr);
}
/* Clears the 1x1 rect parameter image like vk_overlay_pass. */
static void ovt_rect(const OvtImage& im, const uint32_t r[4])
{
    VkClearColorValue v{}; std::memcpy(v.uint32, r, 16);
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    ovt_barrier(im.img); vkCmdClearColorImage(G.cmd, im.img, VK_IMAGE_LAYOUT_GENERAL, &v, 1, &range); ovt_barrier(im.img);
}
