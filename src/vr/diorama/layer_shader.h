// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: Shader in the Diorama, Azahar VR's diorama_shader: the Shader on each layer but the HUD, with
// Shader Strength and no CRT Curvature (CRT Geom keeps its vignette per layer). Azahar draws the patterns in
// diorama.frag for every eye pixel of every headset frame; here they are drawn once for each new layer set,
// on the core's thread in LayerIntake's own command buffer, into an array of kScale texels a console pixel
// (however big the layers come), and diorama.frag samples that once, with two smaller levels so a pattern
// finer than the eye's pixels fades into its mean instead of crawling as the head moves.
//
// Custom, which Azahar leaves out of its layers: the layers at the console's resolution, their colours
// carried a few pixels past their edges, go through the .slang chain (post/post_process.h), its curvature
// parameters at 0. Either way only colour is taken from here: a layer's alpha, so its edges and its empty
// places, stay its own.

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

#include "vr/diorama/diorama_vk.h"
#include "vr/post/post_process.h"
#include "vr/queue_lock.h"

namespace PSXR::VR::Diorama {

struct LayerShaderParams {
    uint32_t shader = 0; ///< Post::PostShaderId, 0: none
    float strength = 1.0f; ///< 0: not drawn; diorama.frag mixes by it
    std::filesystem::path custom; ///< Custom's file
};

/// A curated shader's gain in a console pixel, averaged over its 3 columns and 3 rows
/// (shaders/layer_shader.comp): rgb * (base[x] + amp[x] * mix(row_dark[y], row_bright[y], brightness)).
struct LayerGain {
    std::array<std::array<float, 3>, 3> base{}, amp{};
    std::array<float, 3> row_dark{}, row_bright{};
};
LayerGain GainOf(uint32_t shader);

class LayerShader {
public:
    static constexpr uint32_t kSlots = 5; ///< at least LayerIntake's; one unused costs nothing
    static constexpr uint32_t kScale = 3;
    static constexpr uint32_t kLevels = 3;

    /// A slot's layers: a 2D array view, sRGB, readable by a compute shader when the pass runs.
    struct Source {
        VkImageView srgb_view = VK_NULL_HANDLE;
        uint32_t console_w = 0, console_h = 0;
        uint32_t count = 0;
        uint32_t hud = 0; ///< bits
    };

    ~LayerShader();
    /// `gipa` null: Custom isn't there (the tests).
    void Init(const Vk& vk, QueueLock* queue_lock, PFN_vkGetInstanceProcAddr gipa);
    void Shutdown(); ///< the slots' work is done with

    /// The core's thread, in the slot's command buffer, whose last use is done with and which the XR
    /// thread doesn't draw. Off (or a chain still compiling): the slot has no picture, and Off frees it.
    void Record(VkCommandBuffer cmd, uint32_t slot, const Source& in, const LayerShaderParams& params);
    /// The slot's shaded layers (2D array, sRGB); null: none.
    VkImageView View(uint32_t slot) const {
        return slots[slot].drawn ? slots[slot].out_view : VK_NULL_HANDLE;
    }
    /// Goes up when the slot's image is made again or freed, or drawn after a set without it.
    uint64_t Generation(uint32_t slot) const {
        return slots[slot].generation;
    }
    /// Once a second: a log line with the GPU time a layer set took, if any was shaded.
    void LogSecond(double seconds);

private:
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView array = VK_NULL_HANDLE; ///< UNORM, level 0, all layers
        std::array<VkImageView, 8> layers{}; ///< UNORM, level 0
        uint32_t width = 0, height = 0, count = 0;
        VkImageUsageFlags usage = 0;
    };
    struct Slot {
        Image out;
        VkImageView out_view = VK_NULL_HANDLE; ///< sRGB, all levels
        std::array<VkFramebuffer, 8> framebuffers{}; ///< Custom's
        Image custom_src;                      ///< Custom: the padded layers
        VkDescriptorSet set = VK_NULL_HANDLE;
        bool drawn = false;
        bool timed = false;
        uint64_t generation = 0;
    };
    bool Prepare();
    bool MakeImage(Image* img, uint32_t w, uint32_t h, uint32_t count, uint32_t levels,
                   VkImageUsageFlags usage);
    void FreeImage(Image* img);
    bool EnsureSlot(Slot& s, const Source& in, bool custom);
    void FreeSlot(Slot& s);
    void Smaller(VkCommandBuffer cmd, const Image& img, VkImageLayout from,
                 VkPipelineStageFlags stage, VkAccessFlags access);

    const Vk* vk = nullptr;
    QueueLock* queue_lock = nullptr;
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    bool prepared = false, failed = false;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkQueryPool queries = VK_NULL_HANDLE; ///< two a slot
    std::array<Slot, kSlots> slots{};
    std::unique_ptr<Post::PostProcess> chain; ///< Custom's, made with the first one
    bool chain_failed = false;

    std::mutex stats_mutex;
    double gpu_sum = 0.0, gpu_max = 0.0;
    uint32_t gpu_count = 0;
    uint32_t log_shader = 0, log_w = 0, log_h = 0, log_layers = 0;
};

} // namespace PSXR::VR::Diorama
