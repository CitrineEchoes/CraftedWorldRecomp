// Dear ImGui's Vulkan backend on our device (the in-game menu; both draw inside the window image's
// dynamic rendering begun by vk_frame_begin).
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include <stdlib.h>
#include <string.h>

extern "C" {
#include "vk.h"
void vk_queue_lock(void);  // (exec.c; one thread may hold it twice)
void vk_queue_unlock(void);
}

// Per ImGui context (each UI has one, and a UI may come back after an
// in-place reboot while the menu's context lives on): the backend keeps its data in the current context.
extern "C" bool vk_imgui_backend_init(void) {
    if (ImGui::GetIO().BackendRendererUserData) return true;
    ImGui_ImplVulkan_InitInfo ii = {};
    ii.ApiVersion = VK_API_VERSION_1_3;
    ii.Instance = g_vk.inst;
    ii.PhysicalDevice = g_vk.phys;
    ii.Device = g_vk.dev;
    ii.QueueFamily = g_vk.qfam;
    ii.Queue = g_vk.queue;
    ii.DescriptorPoolSize = 1024;  // (the menu's button pictures: one texture each, at each size drawn - Controls has ~100)
    ii.MinImageCount = 2;
    // vertex buffers rotate per draw: cover frames in flight, twice (the menu's book draws in two parts a frame: menu.mm)
    ii.ImageCount = 2 * ((g_vk.sc_count > 3 ? g_vk.sc_count : 3) + 1);
    ii.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    ii.PipelineCache = g_vk.pcache;
    ii.UseDynamicRendering = true;
    ii.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
    ii.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    ii.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_vk.ui_format;  // (the SDR window's: with HDR output the menu
    // is drawn into an SDR image of its own, device.c overlay_draw)
    bool ok = ImGui_ImplVulkan_Init(&ii);
    if (!ok) LOG("[vk] ImGui Vulkan backend init failed\n");
    return ok;
}

// An image of ours (kept in GENERAL) as an ImGui texture, and its end
extern "C" uint64_t vk_imgui_add_texture(VkImageView view) {
    return (uint64_t)ImGui_ImplVulkan_AddTexture(vk_default_sampler(true), view, VK_IMAGE_LAYOUT_GENERAL);
}
extern "C" void vk_imgui_remove_texture(uint64_t tex) { ImGui_ImplVulkan_RemoveTexture((VkDescriptorSet)tex); }

extern "C" void vk_imgui_backend_shutdown(void) {
    if (!ImGui::GetIO().BackendRendererUserData) return;
    vkDeviceWaitIdle(g_vk.dev);
    ImGui_ImplVulkan_Shutdown();
}

// A picture's upload on its own, waited for. The presenter draws the FPS counter without the render lock (device.c
// present_fast), and the menu opening just then drew its icons there: their upload went into the render thread's command
// buffer while that one recorded too - a crash in the driver, now and then (2026-12-23). The queue's lock is held.
extern "C" { thread_local bool vk_menu_own_upload = false; }
static bool own_upload(VkImage img, const void *rgba, int w, int h) {
    static bool told;
    if (!told) told = true, LOG("[vk] the menu's pictures: uploaded from the presenter\n");
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = (VkDeviceSize)w * h * 4;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo ai = {};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer buf = VK_NULL_HANDLE;
    VmaAllocation mem;
    VmaAllocationInfo info;
    if (vmaCreateBuffer(g_vk.vma, &bi, &ai, &buf, &mem, &info) != VK_SUCCESS) return false;
    memcpy(info.pMappedData, rgba, (size_t)bi.size);
    vmaFlushAllocation(g_vk.vma, mem, 0, VK_WHOLE_SIZE);
    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.queueFamilyIndex = g_vk.qfam;
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkCommandPool pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    bool ok = vkCreateCommandPool(g_vk.dev, &pi, NULL, &pool) == VK_SUCCESS && vkCreateFence(g_vk.dev, &fi, NULL, &fence) == VK_SUCCESS;
    if (ok) {
        VkCommandBufferAllocateInfo ci = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ci.commandPool = pool, ci.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, ci.commandBufferCount = 1;
        ok = vkAllocateCommandBuffers(g_vk.dev, &ci, &cb) == VK_SUCCESS;
    }
    if (ok) {
        VkCommandBufferBeginInfo b = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        b.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cb, &b);
        VkImageMemoryBarrier2 im = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        im.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, im.dstAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        im.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, im.newLayout = VK_IMAGE_LAYOUT_GENERAL, im.image = img;
        im.srcQueueFamilyIndex = im.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        im.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &im;
        vkCmdPipelineBarrier2(cb, &di);
        VkBufferImageCopy rg = {};
        rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        rg.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
        vkCmdCopyBufferToImage(cb, buf, img, VK_IMAGE_LAYOUT_GENERAL, 1, &rg);
        vk_full_barrier(cb);
        ok = vkEndCommandBuffer(cb) == VK_SUCCESS;
        VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1, si.pCommandBuffers = &cb;
        vk_queue_lock();
        ok = ok && vkQueueSubmit(g_vk.queue, 1, &si, fence) == VK_SUCCESS;
        vk_queue_unlock();
        ok = ok && vkWaitForFences(g_vk.dev, 1, &fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
    }
    if (fence) vkDestroyFence(g_vk.dev, fence, NULL);
    if (pool) vkDestroyCommandPool(g_vk.dev, pool, NULL);
    vmaDestroyBuffer(g_vk.vma, buf, mem);
    return ok;
}

// A static RGBA8 image for ImGui. Returns the ImTextureID.
extern "C" uint64_t vk_imgui_texture_rgba(const void *rgba, int w, int h) {
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {(uint32_t)w, (uint32_t)h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo ai = {};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkImage img;
    VmaAllocation mem;
    if (vmaCreateImage(g_vk.vma, &ci, &ai, &img, &mem, NULL) != VK_SUCCESS) return 0;
    static const bool always = getenv("RECOMP_MENU_OWN_UPLOAD") != NULL;  // (tests)
    if (vk_menu_own_upload || always) {
        if (!own_upload(img, rgba, w, h)) { vmaDestroyImage(g_vk.vma, img, mem); return 0; }
    } else {
    VkCommandBuffer cb = vk_upload_cmd();
    vk_image_init_layout(cb, img, VK_IMAGE_ASPECT_COLOR_BIT);
    VkSpan s = vk_transient_copy(rgba, (uint64_t)w * h * 4, 16);
    VkBufferImageCopy rg = {};
    rg.bufferOffset = s.off;
    rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    rg.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
    vkCmdCopyBufferToImage(cb, s.buf, img, VK_IMAGE_LAYOUT_GENERAL, 1, &rg);
    }
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view;
    if (vkCreateImageView(g_vk.dev, &vi, NULL, &view) != VK_SUCCESS) return 0;
    return (uint64_t)ImGui_ImplVulkan_AddTexture(vk_default_sampler(true), view, VK_IMAGE_LAYOUT_GENERAL);
}
