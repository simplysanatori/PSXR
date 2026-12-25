// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv2 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: the frame contract between a core and the VR module. ScreenImage and the eyes
// come from Azahar VR's AltScreenImage / AltEyes (src/video_core/renderer_vulkan/alt_xr_renderer.h,
// fix/super-res-stabilise b10dbbfca), extended for PSXR: a VkImage with its view, format and
// layout (libretro's retro_vulkan_image, PCSX2's GSTextureVK), a rectangle per eye in one packed
// image or an image per eye, an optional depth image, the mono/stereo and tracked flags, and the
// semaphores the core wants waited on. No libretro or PCSX2 types here.

#pragma once

#include <cmath>
#include <cstdint>
#include <memory>

#include "vr/xr_includes.h"

namespace PSXR::VR {

/// A rectangle of an image, in its pixels.
struct PixelRect {
    int32_t x = 0;
    int32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    bool Empty() const {
        return width == 0 || height == 0;
    }
};

/// One picture a core drew: a VkImage on the shared device (the usual case), or CPU pixels.
/// AltScreenImage's fields, plus what a Vulkan image needs to be sampled.
struct ScreenImage {
    // CPU pixels (Azahar's software cores). Not drawn by the screen pass yet.
    const uint32_t* pixels = nullptr; ///< RGBA8888 (bytes R, G, B, A) or BGRA8888 if bgra=true
    uint32_t stride_pixels = 0;       ///< 0 means tightly packed (= width)
    bool bgra = false;

    // A Vulkan image on the shared device.
    VkImage image = VK_NULL_HANDLE;
    /// A view of it the core keeps alive (libretro hands one over); null: the screen pass makes
    /// its own for the frame.
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    /// The layout the image is in when the frame is handed over, and must be in again after the
    /// screen pass read it (SHADER_READ_ONLY_OPTIMAL or GENERAL are read in place).
    VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    uint32_t layer = 0;           ///< array layer
    uint32_t src_queue_family = VK_QUEUE_FAMILY_IGNORED; ///< ownership transfer from (logged only)

    /// The whole image's size (the eyes' rectangles are inside it).
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t scale = 1;     ///< pixels per console pixel (internal resolution)
    uint32_t max_scale = 1; ///< what `scale` may become (Dynamic Resolution's ceiling)
    /// The image stays valid while this is alive (empty: for the frame's hand-over only).
    std::weak_ptr<const void> alive{};
    /// AzaharVR passthrough: alpha 0 is the backmost layer, which the Background shows through;
    /// else the alpha is ignored.
    bool keyed = false;

    bool HasPicture() const {
        return (pixels != nullptr || image != VK_NULL_HANDLE) && width > 0 && height > 0;
    }
};

enum class Eye : uint32_t { Left = 0, Right = 1 };

/// What one core frame shows. Mono: both eyes see `eye_rect[0]` of `color` (Stereo Screen).
/// Stereo: the left eye sees `eye_rect[0]` of `color`; the right eye `eye_rect[1]` of `right` if
/// it has a picture of its own, else `eye_rect[1]` of `color` (a packed image: PPSSPP's
/// SET_VIDEO_VIEWS halves, PCSX2-stereoscopic's packed atlas).
struct CoreFrame {
    ScreenImage color;
    ScreenImage right; ///< AltEyes::right: the right eye's own picture (optional)
    PixelRect eye_rect[2];
    bool stereo = false;
    /// The picture was drawn for the head pose the host handed out (libretro's
    /// RETRO_VIDEO_VIEWS_FLAG_TRACKED): shown as a projection layer with `view` (host3d), not on
    /// the screen. A tracked frame with one view (mono) shows `eye_rect[0]` to both eyes.
    bool tracked = false;
    /// Each eye's pose and field of view the tracked picture was drawn for (LOCAL space): what
    /// the host handed out in GET_VR_FRAME_STATE. `view_valid` false: none handed out yet.
    struct EyeView {
        float position[3] = {0.0f, 0.0f, 0.0f};
        float orientation[4] = {0.0f, 0.0f, 0.0f, 1.0f}; ///< x, y, z, w
        float fov_tan[4] = {1.0f, 1.0f, 1.0f, 1.0f};     ///< left, right, up, down (magnitudes)
    };
    EyeView view[2];
    bool view_valid = false;
    /// Depth of `color` (same rectangles), from RETRO_ENVIRONMENT_PSXR_SET_DEPTH_IMAGE: Z-Buffer
    /// 3D makes the eyes from it (vr/stereo/depth_shift_pass.h). No image: none this frame.
    ScreenImage depth;
    float depth_near = 0.0f, depth_far = 0.0f;
    bool depth_reversed = false; ///< RETRO_PSXR_DEPTH_REVERSED: 1 near, 0 far
    bool depth_linear = false;   ///< RETRO_PSXR_DEPTH_LINEAR: linear 0..1 eye distance
    /// Width / height of one eye's picture as the console shows it (4:3, 16:9, PSP's 480:272):
    /// the screen's shape, whatever the image's pixels are.
    float aspect = 4.0f / 3.0f;
    /// Counts the core's new pictures: the same value again is the picture before again (a duped
    /// frame, a 30 fps game's repeat). The pacing gate keys on it.
    uint64_t picture = 0;
    /// Semaphores the core signalled for this frame (libretro set_image); the screen pass waits
    /// on them once.
    const VkSemaphore* wait_semaphores = nullptr;
    uint32_t wait_semaphore_count = 0;

    bool HasPicture() const {
        return color.HasPicture() && !eye_rect[0].Empty();
    }
    /// AltShowsStereo: the right eye has a picture of its own, which can be drawn just as the
    /// left eye's.
    bool RightHasOwnImage() const {
        return stereo && right.HasPicture();
    }
    const ScreenImage& ImageOf(Eye eye) const {
        return eye == Eye::Right && RightHasOwnImage() ? right : color;
    }
    PixelRect RectOf(Eye eye) const {
        return stereo && eye == Eye::Right ? eye_rect[1] : eye_rect[0];
    }
};

/// PSXR diorama: a 2D game's layers (RETRO_ENVIRONMENT_PSXR_SET_LAYERS), back to front, for the
/// Diorama (vr/diorama). One 2D array image on the shared device, RGBA8 sRGB, alpha 0 where empty,
/// the shown frame's size; read on the GPU in queue order, never held past the call.
struct CoreLayers {
    static constexpr uint32_t kMaxLayers = 8;
    struct Layer {
        uint32_t id = 0;         ///< stable across frames, 0..7
        float depth_norm = 0.0f; ///< as the core gives it: 0 back .. 1 front
        bool backdrop = false, hud = false, sprite = false;
    };
    VkImage image = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    uint32_t base_layer = 0; ///< the first array layer of the stack
    uint32_t width = 0, height = 0;
    uint32_t count = 0;
    Layer layers[kMaxLayers];
    uint64_t serial = 0;
    float aspect = 4.0f / 3.0f; ///< the screen's shape (CoreFrame::aspect)
};

/// Where a core hands its frames: the VR module's screen (vr/session.h Runtime), or a test sink.
/// Called on the core's own thread, once per frame the core presents, right after the core
/// submitted its GPU work for it (a duped frame is not handed over). The image may be drawn into
/// again by the core's next frame: the sink reads it on the GPU in queue order before that, and
/// must not hold on to it.
class CoreFrameSink {
public:
    virtual ~CoreFrameSink() = default;
    /// True while the headset shows the screen (a session runs); false: frames are dropped.
    virtual bool WantsFrames() const = 0;
    virtual void SubmitFrame(const CoreFrame& frame) = 0;
    /// PSXR diorama: the frame's layers (the core's thread, once per presented frame). False: the
    /// sink takes none (the core stops sending them).
    virtual bool SubmitLayers(const CoreLayers&) {
        return false;
    }
    /// The core stops (unload): the sink lets go of everything it holds of the core's images
    /// (waits for the GPU) before this returns. `core`: what CoreStarting gave it. Another core may
    /// have started since (PCSX2's device goes a moment after its game): that one's frames go on.
    virtual void CoreStopped(uint64_t core) = 0;
};

} // namespace PSXR::VR
