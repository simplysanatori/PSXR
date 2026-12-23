// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR host3d: Z-Buffer 3D on the host, Azahar VR's Depth Shift passes (src/video_core/
// renderer_vulkan/vk_depth_shift.{h,cpp}, fix/super-res-stabilise db2951904) over a core's frame
// instead of a 3DS display transfer. A core that shows one picture to both eyes hands over its
// depth (RETRO_ENVIRONMENT_PSXR_SET_DEPTH_IMAGE, CoreFrame::depth); the shift map pass reads it once
// at the picture's pixels, then one pass per eye writes that eye's picture, both side by side in an
// image of the pass's own. The frame goes on to the screen pass as a stereo frame of that image
// (Full SBS, as a core's Geometry 3D), so the screen path is the same for every 3D mode.
//
// Cost (Azahar's notes): the shift map at the picture's pixels (one depth fetch a pixel, 24 more
// for an edge, the middle's 9 for the convergence), then per eye one map fetch per search step
// (12-28 steps) and one colour fetch; nothing while Z-Buffer 3D is off.
//
// Left out from Azahar's: the middle's convergence read back and eased over frames (the map pass
// works the middle's convergence out each frame instead, Azahar's own fallback), the layer test
// against the scene before its 2D layers (PSXR's cores have no such picture: a layer is what the
// core leaves at the near plane, or at its clear depth with `clear_is_layer`), 2x vertical AA.
// Eye-Tracked Convergence's probe is its own (gaze_probe.h) and comes in as convergence_depth.
// The core's thread (Runtime::SubmitFrame); one frame in flight.

#pragma once

#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#include "vr/core_frame.h"
#include "vr/queue_lock.h"
#include "vr/stereo/vr_depth_shift.h"

namespace PSXR::VR {

/// What the menu's rows say for Z-Buffer 3D (vr/stereo/stereo_screen.h fills it).
struct ZBufferSettings {
    bool on = false;
    int depth_pct = DepthShift::kDefaultDepth; ///< 3D Depth, 0..100
    int convergence = 0;                      ///< Convergence, -100..100
    int hud_depth = 0;                        ///< HUD Depth, -50..50
    DepthShift::DominantEye dominant = DepthShift::DominantEye::Balanced;
    bool parallax = false; ///< Window Parallax
    /// Not a setting: 0..1, how much of the shift is shown. The host eases Z-Buffer 3D in when a
    /// core starts sending depth and out when it stops (a 2D menu), Runtime::SubmitFrame.
    float strength = 1.0f;
    /// Not a setting: Eye-Tracked Convergence's depth at the screen (eye_convergence.h), in the
    /// shift map's terms; 0: the map works out the middle of the picture's (every frame without it).
    float convergence_depth = 0.0f;
};

/// One eye's push constants as the passes take them (depth_shift_info.glsl), worked out on the CPU
/// so the unit tests can check them.
struct DepthShiftPush {
    float map[4];
    float src[4];
    float shift[4];
    float conv[4];
    float extra[4];
    float layer[4];
    float more[4];
};
static_assert(sizeof(DepthShiftPush) == 112);

/// The passes' numbers for an eye of a picture `rect` (in its image), its depth flags and the
/// settings. `eye` -1: the shift map pass. `holo`: Window Parallax's move (-1..1, 0 off).
/// `max_shift`: the widest the eyes' pictures may be apart, a share of the picture's width
/// (vr_depth_shift.h MaxShift); the 3D Depth and Convergence are scaled down together to stay
/// within it.
DepthShiftPush DepthShiftPushFor(const PixelRect& rect, bool reversed, bool linear,
                                 bool clear_is_layer, const ZBufferSettings& s, int eye, float holo,
                                 float max_shift);

class DepthShiftPass {
public:
    DepthShiftPass() = default;
    ~DepthShiftPass();
    DepthShiftPass(const DepthShiftPass&) = delete;
    DepthShiftPass& operator=(const DepthShiftPass&) = delete;

    bool Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock);
    void Shutdown();

    /// Both eyes of `frame` (one picture, `frame.depth` its depth) side by side into the pass's
    /// image: `out` is `frame` showing them (stereo, no depth, no semaphores: the pass waited on
    /// them). False: nothing made, show `frame` as it is. A frame without depth reuses the last
    /// shift map (the easing out after the core stopped sending depth) if it is the same size.
    /// `strength` above (ZBufferSettings) scales the shift either way.
    bool Make(const CoreFrame& frame, const ZBufferSettings& s, float holo, float max_shift,
              CoreFrame* out);
    /// Waits for the last Make's GPU work and frees the views made for the core's images.
    void Idle();
    /// Idle, and the shift map is no longer the last picture's (a core stopped).
    void Forget();
    /// Whether a frame of this picture size without depth can be eased out (a shift map of it).
    bool CanReuseMap(const CoreFrame& frame) const;

private:
    struct Fns;
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        uint32_t width = 0, height = 0;
    };

    bool MakeImage(Image& image, VkFormat format, uint32_t width, uint32_t height,
                   VkRenderPass render_pass);
    void FreeImage(Image& image);
    VkRenderPass RenderPassFor(VkFormat format);
    VkPipeline PipelineFor(VkFormat format, VkShaderModule fragment);
    VkImageView ViewOf(const ScreenImage& image, bool depth_aspect);

    Fns* vk = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    QueueLock* queue_lock = nullptr;
    VkPhysicalDeviceMemoryProperties memory_properties{};

    VkSampler linear = VK_NULL_HANDLE, nearest = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet map_set = VK_NULL_HANDLE, eye_set = VK_NULL_HANDLE;
    VkShaderModule vert = VK_NULL_HANDLE, map_frag = VK_NULL_HANDLE, eye_frag = VK_NULL_HANDLE;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool in_flight = false;
    VkQueryPool timestamps = VK_NULL_HANDLE; ///< the pass's GPU time (DynamicRes, Optimize)
    float timestamp_period = 0.0f;           ///< 0: the queue has no timestamps

    std::map<VkFormat, VkRenderPass> render_passes;
    std::map<std::pair<VkFormat, VkShaderModule>, VkPipeline> pipelines;
    Image shift_map; ///< R16G16 float, the picture's size
    Image eyes;      ///< both eyes, side by side, the core's format
    std::vector<VkImageView> frame_views;
    int logged = 0;
    bool map_valid = false; ///< shift_map holds the last depth frame's map
    bool map_reversed = false, map_linear = false; ///< that frame's depth flags
};

} // namespace PSXR::VR
