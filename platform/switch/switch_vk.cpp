// SPDX-License-Identifier: GPL-3.0-or-later
// ProjectTenshin — Nintendo Switch Vulkan presenter backed by Turbo Switch Vulkan
// (Mesa 26.2.3 NVK static libvulkan.a over libnx NWindow / VK_NN_vi_surface).
#if defined(__SWITCH__) && defined(TENSHIN_SWITCH_VULKAN)

#include "switch_vk.h"

#include <switch.h>
#define VK_USE_PLATFORM_VI_NN 1
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace projecttenshin::nintendo_switch {

namespace {

constexpr uint32_t kFramesInFlight = 2;
constexpr uint32_t kMaxUploadW = 1280;
constexpr uint32_t kMaxUploadH = 720;
constexpr VkDeviceSize kStagingBytes = static_cast<VkDeviceSize>(kMaxUploadW) * kMaxUploadH * 4;

uint32_t find_mem_type(const VkPhysicalDeviceMemoryProperties &mp,
                       uint32_t type_bits,
                       VkMemoryPropertyFlags req) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & req) == req) {
            return i;
        }
    }
    return UINT32_MAX;
}

void cmd_barrier_image(VkCommandBuffer cmd, VkImage img, VkImageLayout old_l, VkImageLayout new_l,
                       VkAccessFlags src_acc, VkAccessFlags dst_acc,
                       VkPipelineStageFlags src_stg, VkPipelineStageFlags dst_stg) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = old_l;
    b.newLayout = new_l;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.srcAccessMask = src_acc;
    b.dstAccessMask = dst_acc;
    vkCmdPipelineBarrier(cmd, src_stg, dst_stg, 0, 0, nullptr, 0, nullptr, 1, &b);
}

bool format_has_optimal(VkPhysicalDevice pdev, VkFormat fmt, VkFormatFeatureFlags feat) {
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(pdev, fmt, &fp);
    return (fp.optimalTilingFeatures & feat) == feat;
}

} // namespace

struct SwitchVkPresenter::Impl {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice pdev = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties mem_props{};
    VkDevice dev = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkExtent2D extent{1280, 720};
    bool immediate = false;

    std::vector<VkImage> sw_imgs;

    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmds[kFramesInFlight]{};
    VkFence fences[kFramesInFlight]{};
    VkSemaphore sem_acq[kFramesInFlight]{};
    VkSemaphore sem_ren[kFramesInFlight]{};
    uint32_t frame_idx = 0;

    VkBuffer staging_buf = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    uint32_t *staging_ptr = nullptr;

    VkImage upload_img = VK_NULL_HANDLE;
    VkDeviceMemory upload_mem = VK_NULL_HANDLE;
    int upload_w = 0;
    int upload_h = 0;

    bool create_swapchain() {
        VkSurfaceCapabilitiesKHR caps{};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pdev, surface, &caps) != VK_SUCCESS) return false;
        extent = (caps.currentExtent.width != UINT32_MAX && caps.currentExtent.width > 0)
                     ? caps.currentExtent
                     : VkExtent2D{1280, 720};

        VkSwapchainCreateInfoKHR swci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        swci.surface = surface;
        swci.minImageCount = std::max(3u, caps.minImageCount);
        if (caps.maxImageCount > 0 && swci.minImageCount > caps.maxImageCount) {
            swci.minImageCount = caps.maxImageCount;
        }
        swci.imageFormat = VK_FORMAT_R8G8B8A8_UNORM;
        swci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        swci.imageExtent = extent;
        swci.imageArrayLayers = 1;
        swci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        swci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        swci.preTransform = caps.currentTransform;
        swci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        swci.presentMode = immediate ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_FIFO_KHR;
        swci.clipped = VK_TRUE;
        swci.oldSwapchain = swapchain;

        VkSwapchainKHR next_sc = VK_NULL_HANDLE;
        if (vkCreateSwapchainKHR(dev, &swci, nullptr, &next_sc) != VK_SUCCESS) return false;
        if (swapchain) vkDestroySwapchainKHR(dev, swapchain, nullptr);
        swapchain = next_sc;

        uint32_t n = 0;
        vkGetSwapchainImagesKHR(dev, swapchain, &n, nullptr);
        sw_imgs.resize(n);
        vkGetSwapchainImagesKHR(dev, swapchain, &n, sw_imgs.data());
        return n > 0;
    }

    bool ensure_upload_image(int w, int h) {
        if (upload_img && upload_w == w && upload_h == h) return true;
        vkDeviceWaitIdle(dev);
        if (upload_img) { vkDestroyImage(dev, upload_img, nullptr); upload_img = VK_NULL_HANDLE; }
        if (upload_mem) { vkFreeMemory(dev, upload_mem, nullptr); upload_mem = VK_NULL_HANDLE; }

        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = {static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(dev, &ici, nullptr, &upload_img) != VK_SUCCESS) return false;

        VkMemoryRequirements mr{};
        vkGetImageMemoryRequirements(dev, upload_img, &mr);
        uint32_t mt = find_mem_type(mem_props, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (mt == UINT32_MAX) mt = find_mem_type(mem_props, mr.memoryTypeBits, 0);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = mt;
        if (vkAllocateMemory(dev, &mai, nullptr, &upload_mem) != VK_SUCCESS) return false;
        if (vkBindImageMemory(dev, upload_img, upload_mem, 0) != VK_SUCCESS) return false;
        upload_w = w;
        upload_h = h;
        return true;
    }
};

SwitchVkPresenter::~SwitchVkPresenter() {
    shutdown();
}

bool SwitchVkPresenter::init(bool immediate_present) {
    shutdown();
    NWindow *nw = nwindowGetDefault();
    if (!nw || !nwindowIsValid(nw)) {
        std::fprintf(stderr, "[switch_vk] NWindow is not valid\n");
        return false;
    }

    auto *m = new Impl;
    m->immediate = immediate_present;

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "ProjectTenshin";
    app.applicationVersion = VK_MAKE_VERSION(1, 2, 0);
    app.pEngineName = "ProjectTenshin";
    app.engineVersion = VK_MAKE_VERSION(1, 2, 0);
    app.apiVersion = VK_API_VERSION_1_3;

    const char *inst_exts[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_NN_VI_SURFACE_EXTENSION_NAME};
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = inst_exts;

    if (vkCreateInstance(&ici, nullptr, &m->instance) != VK_SUCCESS) {
        std::fprintf(stderr, "[switch_vk] vkCreateInstance failed\n");
        delete m;
        return false;
    }

    uint32_t pdev_count = 0;
    vkEnumeratePhysicalDevices(m->instance, &pdev_count, nullptr);
    if (pdev_count == 0) {
        std::fprintf(stderr, "[switch_vk] no Vulkan physical device\n");
        vkDestroyInstance(m->instance, nullptr);
        delete m;
        return false;
    }
    pdev_count = 1;
    vkEnumeratePhysicalDevices(m->instance, &pdev_count, &m->pdev);
    vkGetPhysicalDeviceMemoryProperties(m->pdev, &m->mem_props);

    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(m->pdev, &props);
    caps_.device_name = props.deviceName;
    caps_.api_version = props.apiVersion;
    caps_.driver_version = props.driverVersion;

    caps_.fmt_bgra8 = format_has_optimal(m->pdev, VK_FORMAT_B8G8R8A8_UNORM,
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
    caps_.fmt_bc1 = format_has_optimal(m->pdev, VK_FORMAT_BC1_RGBA_UNORM_BLOCK,
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
    caps_.fmt_bc2 = format_has_optimal(m->pdev, VK_FORMAT_BC2_UNORM_BLOCK,
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
    caps_.fmt_bc3 = format_has_optimal(m->pdev, VK_FORMAT_BC3_UNORM_BLOCK,
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
    caps_.fmt_d24s8 = format_has_optimal(m->pdev, VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
    caps_.fmt_d32s8 = format_has_optimal(m->pdev, VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
    caps_.fmt_d32f = format_has_optimal(m->pdev, VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);

    const VkSampleCountFlags sc =
        props.limits.framebufferColorSampleCounts & props.limits.framebufferDepthSampleCounts;
    caps_.msaa_2x = (sc & VK_SAMPLE_COUNT_2_BIT) != 0;
    caps_.msaa_4x = (sc & VK_SAMPLE_COUNT_4_BIT) != 0;

    std::fprintf(stderr, "[switch_vk] GPU %s (Turbo Switch Vulkan / Mesa NVK)\n", props.deviceName);

    auto pfnCreateViSurface = reinterpret_cast<PFN_vkCreateViSurfaceNN>(
        vkGetInstanceProcAddr(m->instance, "vkCreateViSurfaceNN"));
    VkViSurfaceCreateInfoNN sci{VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN};
    sci.window = nw;
    if (!pfnCreateViSurface || pfnCreateViSurface(m->instance, &sci, nullptr, &m->surface) != VK_SUCCESS) {
        std::fprintf(stderr, "[switch_vk] vkCreateViSurfaceNN failed\n");
        vkDestroyInstance(m->instance, nullptr);
        delete m;
        return false;
    }

    float qprio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = 0;
    qci.queueCount = 1;
    qci.pQueuePriorities = &qprio;

    const char *dev_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = dev_exts;

    if (vkCreateDevice(m->pdev, &dci, nullptr, &m->dev) != VK_SUCCESS) {
        std::fprintf(stderr, "[switch_vk] vkCreateDevice failed\n");
        vkDestroySurfaceKHR(m->instance, m->surface, nullptr);
        vkDestroyInstance(m->instance, nullptr);
        delete m;
        return false;
    }
    vkGetDeviceQueue(m->dev, 0, 0, &m->queue);

    impl_ = m;
    if (!m->create_swapchain()) {
        std::fprintf(stderr, "[switch_vk] swapchain creation failed\n");
        shutdown();
        return false;
    }

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = 0;
    if (vkCreateCommandPool(m->dev, &cpci, nullptr, &m->pool) != VK_SUCCESS) { shutdown(); return false; }

    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = m->pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = kFramesInFlight;
    if (vkAllocateCommandBuffers(m->dev, &cbai, m->cmds) != VK_SUCCESS) { shutdown(); return false; }

    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkSemaphoreCreateInfo smci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < kFramesInFlight; ++i) {
        if (vkCreateFence(m->dev, &fci, nullptr, &m->fences[i]) != VK_SUCCESS ||
            vkCreateSemaphore(m->dev, &smci, nullptr, &m->sem_acq[i]) != VK_SUCCESS ||
            vkCreateSemaphore(m->dev, &smci, nullptr, &m->sem_ren[i]) != VK_SUCCESS) {
            shutdown();
            return false;
        }
    }

    // Persistent host-visible staging buffer for framebuffer uploads
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = kStagingBytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m->dev, &bci, nullptr, &m->staging_buf) != VK_SUCCESS) { shutdown(); return false; }

    VkMemoryRequirements bmr{};
    vkGetBufferMemoryRequirements(m->dev, m->staging_buf, &bmr);
    uint32_t bmt = find_mem_type(m->mem_props, bmr.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (bmt == UINT32_MAX) {
        bmt = find_mem_type(m->mem_props, bmr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    }
    VkMemoryAllocateInfo bmai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    bmai.allocationSize = bmr.size;
    bmai.memoryTypeIndex = bmt;
    if (vkAllocateMemory(m->dev, &bmai, nullptr, &m->staging_mem) != VK_SUCCESS ||
        vkBindBufferMemory(m->dev, m->staging_buf, m->staging_mem, 0) != VK_SUCCESS ||
        vkMapMemory(m->dev, m->staging_mem, 0, kStagingBytes, 0, reinterpret_cast<void **>(&m->staging_ptr)) != VK_SUCCESS) {
        shutdown();
        return false;
    }

    out_w_ = static_cast<int>(m->extent.width);
    out_h_ = static_cast<int>(m->extent.height);
    caps_.swapchain_w = m->extent.width;
    caps_.swapchain_h = m->extent.height;
    caps_.initialized = true;
    active_ = true;
    return true;
}

void SwitchVkPresenter::shutdown() {
    active_ = false;
    if (!impl_) return;
    Impl *m = impl_;
    impl_ = nullptr;

    if (m->dev) {
        vkDeviceWaitIdle(m->dev);
        if (m->staging_ptr) { vkUnmapMemory(m->dev, m->staging_mem); m->staging_ptr = nullptr; }
        if (m->staging_buf) vkDestroyBuffer(m->dev, m->staging_buf, nullptr);
        if (m->staging_mem) vkFreeMemory(m->dev, m->staging_mem, nullptr);
        if (m->upload_img) vkDestroyImage(m->dev, m->upload_img, nullptr);
        if (m->upload_mem) vkFreeMemory(m->dev, m->upload_mem, nullptr);
        for (uint32_t i = 0; i < kFramesInFlight; ++i) {
            if (m->fences[i]) vkDestroyFence(m->dev, m->fences[i], nullptr);
            if (m->sem_acq[i]) vkDestroySemaphore(m->dev, m->sem_acq[i], nullptr);
            if (m->sem_ren[i]) vkDestroySemaphore(m->dev, m->sem_ren[i], nullptr);
        }
        if (m->pool) vkDestroyCommandPool(m->dev, m->pool, nullptr);
        if (m->swapchain) vkDestroySwapchainKHR(m->dev, m->swapchain, nullptr);
        vkDestroyDevice(m->dev, nullptr);
    }
    if (m->surface && m->instance) vkDestroySurfaceKHR(m->instance, m->surface, nullptr);
    if (m->instance) vkDestroyInstance(m->instance, nullptr);
    delete m;
}

void SwitchVkPresenter::present(const uint32_t *pixels, int src_w, int src_h, bool linear) {
    if (!active_ || !impl_ || !pixels || src_w <= 0 || src_h <= 0) return;
    if (static_cast<uint32_t>(src_w) > kMaxUploadW || static_cast<uint32_t>(src_h) > kMaxUploadH) return;

    Impl *m = impl_;
    const uint32_t f = m->frame_idx;
    vkWaitForFences(m->dev, 1, &m->fences[f], VK_TRUE, UINT64_MAX);

    uint32_t img_idx = 0;
    VkResult ar = vkAcquireNextImageKHR(m->dev, m->swapchain, UINT64_MAX, m->sem_acq[f], VK_NULL_HANDLE, &img_idx);
    if (ar == VK_ERROR_OUT_OF_DATE_KHR || ar == VK_SUBOPTIMAL_KHR) {
        vkDeviceWaitIdle(m->dev);
        if (m->create_swapchain()) {
            out_w_ = static_cast<int>(m->extent.width);
            out_h_ = static_cast<int>(m->extent.height);
            caps_.swapchain_w = m->extent.width;
            caps_.swapchain_h = m->extent.height;
        }
        return;
    }
    if (ar != VK_SUCCESS) return;

    if (!m->ensure_upload_image(src_w, src_h)) return;
    std::memcpy(m->staging_ptr, pixels, static_cast<size_t>(src_w) * static_cast<size_t>(src_h) * 4u);

    vkResetFences(m->dev, 1, &m->fences[f]);
    VkCommandBuffer cmd = m->cmds[f];
    vkResetCommandBuffer(cmd, 0);

    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);

    cmd_barrier_image(cmd, m->upload_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      0, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkBufferImageCopy bic{};
    bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bic.imageExtent = {static_cast<uint32_t>(src_w), static_cast<uint32_t>(src_h), 1};
    vkCmdCopyBufferToImage(cmd, m->staging_buf, m->upload_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);

    cmd_barrier_image(cmd, m->upload_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkImage dst_img = m->sw_imgs[img_idx];
    cmd_barrier_image(cmd, dst_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      0, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[0] = {0, 0, 0};
    blit.srcOffsets[1] = {src_w, src_h, 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[0] = {0, 0, 0};
    blit.dstOffsets[1] = {static_cast<int32_t>(m->extent.width), static_cast<int32_t>(m->extent.height), 1};
    vkCmdBlitImage(cmd, m->upload_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   dst_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &blit, linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);

    cmd_barrier_image(cmd, dst_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                      VK_ACCESS_TRANSFER_WRITE_BIT, 0,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);

    vkEndCommandBuffer(cmd);

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &m->sem_acq[f];
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &m->sem_ren[f];
    vkQueueSubmit(m->queue, 1, &si, m->fences[f]);

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &m->sem_ren[f];
    pi.swapchainCount = 1;
    pi.pSwapchains = &m->swapchain;
    pi.pImageIndices = &img_idx;
    vkQueuePresentKHR(m->queue, &pi);

    m->frame_idx = (m->frame_idx + 1u) % kFramesInFlight;
}

} // namespace projecttenshin::nintendo_switch

#endif
