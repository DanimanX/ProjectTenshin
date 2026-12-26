// SPDX-License-Identifier: GPL-3.0-or-later
// ProjectTenshin — Nintendo Switch Vulkan presenter & hardware probe backed by
// Turbo Switch Vulkan (Mesa 26.2.3 NVK / libvulkan.a) over libnx NWindow (VK_NN_vi_surface).
#pragma once
#if defined(__SWITCH__) && defined(TENSHIN_SWITCH_VULKAN)

#include <cstdint>
#include <string>

namespace projecttenshin::nintendo_switch {

struct SwitchVulkanCaps {
    bool initialized = false;
    std::string device_name = "unavailable";
    uint32_t api_version = 0;
    uint32_t driver_version = 0;
    uint32_t swapchain_w = 1280;
    uint32_t swapchain_h = 720;
    bool fmt_bgra8 = false;
    bool fmt_bc1 = false;
    bool fmt_bc2 = false;
    bool fmt_bc3 = false;
    bool fmt_d24s8 = false;
    bool fmt_d32s8 = false;
    bool fmt_d32f = false;
    bool msaa_2x = false;
    bool msaa_4x = false;
};

class SwitchVkPresenter {
public:
    SwitchVkPresenter() = default;
    ~SwitchVkPresenter();

    SwitchVkPresenter(const SwitchVkPresenter &) = delete;
    SwitchVkPresenter &operator=(const SwitchVkPresenter &) = delete;

    // Initializes Turbo Switch Vulkan instance, VI surface, device, and swapchain.
    // Returns false if Vulkan cannot be initialized (e.g. launched in Applet Mode).
    bool init(bool immediate_present = false);
    void shutdown();

    bool active() const { return active_; }
    const SwitchVulkanCaps &caps() const { return caps_; }
    int output_width() const { return out_w_; }
    int output_height() const { return out_h_; }

    // Presents a 32-bit RGBA8 (0xAABBGGRR in little-endian) framebuffer via GPU vkCmdBlitImage.
    void present(const uint32_t *pixels, int src_w, int src_h, bool linear = true);

private:
    struct Impl;
    Impl *impl_ = nullptr;
    SwitchVulkanCaps caps_{};
    bool active_ = false;
    int out_w_ = 1280;
    int out_h_ = 720;
};

} // namespace projecttenshin::nintendo_switch

#endif
