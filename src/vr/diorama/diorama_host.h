// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: the Diorama in the VR module. The core's thread hands each frame's layers to
// LayerIntake (copy + FillHidden on the GPU); the XR thread draws the newest ones with Azahar's
// DioramaRenderer into a projection layer of its own, at the screen's place and size, with the
// head's views of that frame (Azahar draws it in its controller models' projection pass; PSXR had
// no projection layer yet). Shown instead of the screen's quad while Diorama is chosen and the
// core sends layers; the menu's quads stay over it. layer_plan.h: it is the frame's one projection
// layer (a later tracked-frame or models' layer has to share it).
//
// Azahar's per-frame order kept (controller_models.cpp, the diorama draw): the stack, the config
// from the settings, By Role's biases added to it (the router runs every XR frame), the IPD from
// the two eyes, the distance from the head to the screen, Record once per eye.

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "common/dynamic_depth_router.h"
#include "vr/core_frame.h"
#include "vr/diorama/diorama_renderer.h"
#include "vr/diorama/diorama_vk.h"
#include "vr/diorama/layer_intake.h"
#include "vr/queue_lock.h"
#include "vr/settings_store.h"
#include "vr/xr_includes.h"

namespace PSXR::VR::Diorama {

/// Where the screen is this frame (session.cpp computes it as for the quad).
struct ScreenPlace {
    XrPosef pose{};
    XrExtent2Df size{};
    float curve_radius = 0.0f; ///< 0: flat
};

class DioramaHost {
public:
    DioramaHost() = default;
    ~DioramaHost();
    DioramaHost(const DioramaHost&) = delete;
    DioramaHost& operator=(const DioramaHost&) = delete;

    /// The shared device is made (Runtime::Start).
    bool Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock,
              SettingsStore* settings);
    /// Waits for the GPU and frees everything (the swapchain first: DestroySession).
    void Shutdown();

    // The core's thread.
    bool SubmitLayers(const CoreLayers& layers);
    void CoreStopped();

    // The XR thread.
    /// The aspect of the layers' frame (the screen's shape while the Diorama shows), if any.
    bool Active(const std::string& game, float* aspect);
    /// Draws this frame's Diorama; null: nothing to show (the screen's quad shows instead).
    /// `may_create`: the session is FOCUSED (swapchains are only made then, Frame lesson).
    const XrCompositionLayerBaseHeader* Frame(XrSession session, XrSystemId system,
                                              XrInstance instance, XrSpace space, XrTime time,
                                              VkFormat format, const ScreenPlace& place,
                                              const std::string& game, bool may_create);
    /// The session goes: its swapchain too.
    void DestroySwapchain();
    /// The layers on view: LayerIntake's serial.
    uint64_t ShownSerial() const {
        return shown_serial;
    }
    /// One line per second (Runtime::LogSummary).
    void LogSecond(double seconds);

private:
    bool EnsureSwapchain(XrSession session, XrSystemId system, XrInstance instance,
                         VkFormat format);
    bool EnsureTargets(VkFormat format);
    void FreeTargets();

    Vk vk;
    QueueLock* queue_lock = nullptr;
    SettingsStore* settings = nullptr;
    LayerIntake intake;
    Vis::DioramaRenderer renderer;
    Common::Diorama::DynamicDepthRouter router;
    Common::Diorama::OwnedStack router_stack{}; ///< by layer id (the router's tracks are by index)
    uint64_t router_serial = 0;
    bool router_used = false; ///< this second (the summary line)
    std::array<float, Common::Diorama::kMaxLayers> last_bias{};
    std::array<uint64_t, LayerIntake::kSlots> bound_generation{};
    bool ready = false;

    // The projection swapchain: both eyes side by side.
    XrSwapchain swapchain = XR_NULL_HANDLE;
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> framebuffers;
    uint32_t eye_w = 0, eye_h = 0;
    VkFormat color_format = VK_FORMAT_UNDEFINED;
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    VkImage depth = VK_NULL_HANDLE;
    VkDeviceMemory depth_memory = VK_NULL_HANDLE;
    VkImageView depth_view = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkQueryPool queries = VK_NULL_HANDLE;
    bool swapchain_failed = false;
    uint64_t shown_serial = 0;

    XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    std::array<XrCompositionLayerProjectionView, 2> proj_views{};

    // Per second.
    uint32_t s_draws = 0;
    double s_gpu_sum = 0, s_gpu_max = 0, s_cpu_sum = 0, s_router_sum = 0;
    uint32_t s_gpu_count = 0;
    std::atomic<bool> logged_first{false};
};

} // namespace PSXR::VR::Diorama
