// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-visuals: Show Controllers' drawing, Azahar VR's ControllerModels
// (frame_xr/vis/controller_models.cpp, c00087c07) for the Steam Frame's controllers, without its
// Kid Icarus parts (weapons, Pit's arm, flashes, shots) and its screens in projection; the shared
// rules (vis/model_plane.h) and shaders (vis/model_shaders.h) byte for byte.
//
// As Azahar's: each refresh draws the next image (no wait: its fence is looked at the refresh
// after, TryRelease) and shows the one released last.
// - Controllers in Front of Screen Off: that image is a projection layer at the eyes it was drawn
//   for, under every screen and panel (layer_plan.h: the frame's one projection layer).
// - Primary, Secondary, Both: it goes out as eye quads on world-locked canvases (model_plane.h
//   ctrlglitch: CanvasHandover, and two canvases, CanvasDouble, with a second swapchain), after
//   the screen and the panels and under the beams; each eye's pass first writes the depth of the
//   screen and the panels (Occluder, 0.3 m behind them). PSXR has one screen, the Primary: with
//   Secondary it covers the controllers wherever they are (Occluder::always).
// - PSXR: a tracked frame (Immersive) or the Diorama is already the frame's projection layer: the
//   image goes out as the eye quads then too, Off's under the panels.
//
// The models are read once from the data folder, converted on first use from the player's own
// SteamVR (controller_files.h), on a thread of their own; none there: nothing is drawn and the
// rows stay as they are.

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "frame_xr/vis/model_file.h"
#include "frame_xr/vis/model_plane.h"
#include "vr/diorama/diorama_vk.h"
#include "vr/frame_hooks.h"
#include "vr/queue_lock.h"
#include "vr/xr_includes.h"

namespace PSXR::VR::Vis {

/// Azahar VR app.cpp's add_occluder: a screen or panel (LOCAL) that hides the parts of a
/// controller behind it; one not `always` is moved 0.3 m further from the head (`head`) and
/// scaled with it (1.2.0 RC2: a screen hides a controller only past that far behind it).
void AddOccluder(std::vector<FrameXr::Vis::Occluder>& out, const XrPosef& pose, XrExtent2Df size,
                 float curve, XrEyeVisibility eye, bool always, const XrPosef& head);

class ControllerPass {
public:
    ControllerPass();
    ~ControllerPass();
    ControllerPass(const ControllerPass&) = delete;
    ControllerPass& operator=(const ControllerPass&) = delete;

    /// The shared device is made. `models_dir`: where the converted models are kept (PSXR_MODELS
    /// overrides it; neither: nothing is drawn).
    bool Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock,
              std::string models_dir);
    /// Waits for the GPU and frees everything.
    void Shutdown();
    /// The session goes: its swapchains too (the files stay read).
    void DestroySwapchain();

    /// The eyes this refresh (LOCAL, at its display time).
    struct Views {
        std::array<XrPosef, 2> eye{};
        std::array<XrFovf, 2> fov{};
        XrPosef head{{0, 0, 0, 1}, {0, 0, 0}};
        bool valid = false;
    };
    /// XR thread, each refresh, before the layers. `other_projection`: a tracked frame or the
    /// Diorama is the frame's projection layer. `may_create`: the session is FOCUSED (swapchains
    /// only then).
    void Frame(XrSession session, XrSystemId system, XrInstance instance, XrSpace space,
               VkFormat format, const Views& views, const ControllerFrame& frame,
               bool other_projection, bool may_create);
    /// After the layers: the screen and the panels this refresh, for the next picture (Azahar's
    /// Visuals::SetOccluders; AddOccluder).
    void SetOccluders(std::vector<FrameXr::Vis::Occluder>&& occluders) {
        occluders_ = std::move(occluders);
    }

    /// The layer for this refresh's xrEndFrame, or null (also when the image goes out as the eye
    /// quads). Valid until the next Frame.
    const XrCompositionLayerBaseHeader* Layer() const;
    /// This refresh's eye quads: one canvas's two, or both canvases' four (the first canvas's
    /// pair first, always in that order).
    struct EyeQuadSet {
        std::array<XrCompositionLayerQuad, 4> quad{};
        std::size_t count = 0;
        std::size_t keep = 0; ///< of four, the first of the pair on view (alone when two fit)
    };
    bool EyeQuads(EyeQuadSet& out) const;
    /// The image goes out as the eye quads.
    bool AsEyeQuads() const;
    /// ... under the panels (Off over another projection layer), else over them.
    bool QuadsUnderPanels() const {
        return !FrameXr::Vis::ModelsAsQuads(over_);
    }
    /// Of the four quads only the pair on view had room: one canvas for a while.
    void NoteNoRoom(bool pair) {
        pair_no_room = pair_no_room || pair;
    }
    /// One line a second while they show (Runtime::LogSummary).
    void LogSecond(double seconds);

private:
    struct Gpu;
    struct Loaded {
        std::array<FrameXr::Vis::ModelFile, 2> hand;
        std::array<FrameXr::Vis::ModelSphere, 2> sphere{};
        std::vector<uint32_t> vert, frag, frag_linear, occluder;
    };

    void StartLoading();
    bool Setup(XrSession session, XrSystemId system, XrInstance instance, VkFormat format);
    bool Upload();
    bool MakeTargets(VkFormat format);
    bool MakeImage(uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage,
                   VkSampleCountFlagBits sample_count, uint32_t levels, VkImageAspectFlags aspect,
                   VkImage* image, VkDeviceMemory* memory, VkImageView* view);
    XrResult MakeChain(XrSession session, VkFormat format, int side);
    void TryRelease();
    void MakeSecond(XrSession session, VkFormat format);
    void DrawBlankSecond();
    void Record(const Views& views, const ControllerFrame& frame,
                const std::vector<FrameXr::Vis::Occluder>& occluders);
    std::array<FrameXr::Vis::ModelSphere, 2> Spheres(const ControllerFrame& frame) const;
    static std::size_t SphereCount(const ControllerFrame& frame);

    Diorama::Vk vk;
    QueueLock* queue_lock = nullptr;
    std::string dir;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    bool ready = false;

    std::thread loader;
    std::atomic<int> load_state{0}; ///< 0 not asked, 1 reading, 2 read, 3 none (logged)
    std::unique_ptr<Loaded> files;
    std::unique_ptr<Gpu> gpu;
    bool layer_ready = false;
    FrameXr::Vis::ControllersInFront over_ = FrameXr::Vis::ControllersInFront::Both;
    bool other_projection_ = false;
    bool pair_no_room = false;
    std::vector<FrameXr::Vis::Occluder> occluders_;
};

} // namespace PSXR::VR::Vis
