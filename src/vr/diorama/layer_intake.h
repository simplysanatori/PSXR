// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: the GPU side of Azahar VR's Mailbox (src/common/diorama_layers.h). Azahar's cores
// hand over CPU pixels, which Publish copies, FillHidden fixes and the XR thread uploads. PSXR's
// cores hand over a GPU image that is theirs again after the call (CoreLayers), so on the core's
// thread one compute pass (shaders/fill_hidden.comp) copies it into one of the host's own arrays,
// with FillHidden on the way, and writes each layer's alpha at the console's resolution into a
// small host-visible buffer: the CPU copy (Azahar's OwnedStack, alpha only) that the By Role
// router and Extruded's walls read, unchanged. The XR thread draws the newest slot whose pass has
// finished (slot_ring.h). The array is as large as the art needs (pass_scale.h).
//
// Depth: the core gives 0 back .. 1 front (the contract); Azahar's depth_norm is 0 at the screen
// .. 1 farthest. Converted once here (1 - d), so everything after is Azahar's.

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <tuple>

#include "common/diorama_layers.h"
#include "vr/core_frame.h"
#include "vr/diorama/diorama_vk.h"
#include "vr/diorama/layer_shader.h"
#include "vr/diorama/pass_scale.h"
#include "vr/diorama/slot_ring.h"
#include "vr/queue_lock.h"

namespace PSXR::VR::Diorama {

class LayerIntake {
public:
    static constexpr uint32_t kSlots = SlotRing::kSlots;
    /// Azahar's Mailbox::kFillReach.
    static constexpr uint32_t kFillReach = Common::Diorama::Mailbox::kFillReach;

    /// What the XR thread draws.
    struct View {
        uint32_t slot = 0;
        VkImageView srgb_view = VK_NULL_HANDLE; ///< 2D array, sRGB
        VkImageView styled_view = VK_NULL_HANDLE; ///< layer_shader.h's; null: none
        uint64_t generation = 0;  ///< changes when one of the slot's images is made again
        /// The layers at the console's resolution, alpha only (Azahar's OwnedStack, depth_norm
        /// Azahar's way, layer_id the core's id). Its serial is the intake's.
        const Common::Diorama::OwnedStack* stack = nullptr;
        float tex_scale = 1.0f; ///< image pixels per console pixel
        float aspect = 4.0f / 3.0f;
    };

    LayerIntake() = default;
    ~LayerIntake();
    LayerIntake(const LayerIntake&) = delete;
    LayerIntake& operator=(const LayerIntake&) = delete;

    bool Init(const Vk& vk, QueueLock* queue_lock, PFN_vkGetInstanceProcAddr gipa = nullptr);
    void Shutdown();

    /// The core's thread: copies and fills `layers` into a slot and submits. False: not taken (or
    /// left out: the GPU is still on the sets before it). `look`: the Shader on the layers, drawn
    /// in the same submit.
    bool Submit(const CoreLayers& layers, const LayerShaderParams& look = {});
    /// The core stops: waits for its passes, forgets the views of its images, and the XR thread
    /// shows nothing until new layers come.
    void CoreStopped();
    /// The core stopped sending layers while it runs (its game turned 3D): as after CoreStopped,
    /// nothing is shown until newer layers come, without waiting for anything. Any thread.
    void Forget();
    /// The serial of the last Submit (0: none since the core started).
    uint64_t LastSerial() const;

    /// The XR thread: the newest slot whose pass finished (it stays the drawn one until a newer
    /// one finished). False: none yet.
    bool Acquire(View* out);
    /// Whether Acquire would give one, and its aspect, without taking it.
    bool Peek(float* aspect);
    /// The XR thread: a draw on the GPU reads this slot (-1: none does any more).
    void Hold(int slot);
    /// How wide the screen is in an eye image: detail finer than that isn't kept (pass_scale.h).
    void SetEyePixels(uint32_t width) {
        eye_pixels.store(width, std::memory_order_relaxed);
    }

    /// Per second: GPU time of the passes (ms, average and max), their count and size; resets.
    struct Stats {
        double gpu_avg_ms = 0, gpu_max_ms = 0, cpu_avg_ms = 0;
        uint32_t passes = 0, left_out = 0;
        uint32_t width = 0, height = 0; ///< the last pass's array
        uint32_t factor = 1, scale = 1; ///< the picture's resolution, the array's
        uint32_t detail = 0; ///< blocks of more than one colour in the last finished one
    };
    Stats TakeStats();

    LayerShader shader; ///< Shader in the Diorama

    /// Tests: the newest submitted slot's array image (8 layers, R8G8B8A8, SHADER_READ_ONLY after
    /// its pass; it can be copied from) and its alpha copy (Acquire's stack); null: none.
    VkImage NewestImage() const;

    /// How far FillHidden reaches, console pixels (Azahar's kFillReach unless set: Stereo Screen
    /// moves a layer farther with Dominant Eye at high Layer Separation). Any thread.
    void SetFillReach(uint32_t pixels) {
        fill_reach.store(std::clamp<uint32_t>(pixels, kFillReach, 64), std::memory_order_relaxed);
    }

    /// FillHidden on (the default; PSXR_DIORAMA_FILL=0 turns it off, for the slit count).
    void SetFill(bool on) {
        fill = on;
    }

private:
    struct Slot {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView storage_view = VK_NULL_HANDLE; ///< UNORM
        VkImageView srgb_view = VK_NULL_HANDLE;
        uint32_t width = 0, height = 0;
        /// The pass's: atomic writes, in the GPU's own memory (in the CPU's they took nine tenths of
        /// the pass on the desktop). Copied to `mask` once after it.
        VkBuffer mask_gpu = VK_NULL_HANDLE;
        VkDeviceMemory mask_gpu_memory = VK_NULL_HANDLE;
        VkBuffer mask = VK_NULL_HANDLE;
        VkDeviceMemory mask_memory = VK_NULL_HANDLE;
        void* mask_mapped = nullptr;
        uint32_t mask_w = 0, mask_h = 0, mask_step = 1, mask_words = 0; ///< words per layer
        uint32_t factor = 1; ///< of the picture last copied
        bool detail_read = true;
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        bool submitted = false; ///< the fence will signal
        bool stats_pending = false;
        int64_t test_done_ns = 0; ///< test_gpu.h
        uint64_t generation = 0;
        // What it holds.
        uint64_t serial = 0;
        uint32_t count = 0;
        std::array<CoreLayers::Layer, CoreLayers::kMaxLayers> meta{};
        float aspect = 4.0f / 3.0f;
        Common::Diorama::OwnedStack stack{}; ///< built by Acquire, once per serial
        uint64_t stack_serial = 0;
    };

    bool MakeSlot(Slot& s, uint32_t width, uint32_t height);
    void FreeSlot(Slot& s);
    VkImageView CoreView(const CoreLayers& layers);
    void FreeCoreViews();
    void ReadStats(uint32_t slot);
    void BuildStack(Slot& s);
    void ReadDetail();
    bool SlotDone(const Slot& s) const; ///< its pass finished
    uint32_t DetailWord(const Slot& s) const {
        return s.mask_words * CoreLayers::kMaxLayers;
    }

    const Vk* vk = nullptr;
    QueueLock* queue_lock = nullptr;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkQueryPool queries = VK_NULL_HANDLE; ///< two per slot
    bool fill = true;
    bool native = true; ///< pass_scale.h (PSXR_DIORAMA_FULL=1: off)
    std::atomic<uint32_t> fill_reach{kFillReach};
    std::atomic<uint32_t> eye_pixels{0};
    DetailGate gate; ///< the core's thread

    mutable std::mutex mutex; ///< the ring, the slots' meta
    SlotRing ring;
    std::array<Slot, kSlots> slots{};
    int newest = -1; ///< the last submitted (NewestImage)
    uint64_t serial = 0;
    uint64_t serial_at_stop = 0; ///< the stopped core's last serial
    std::map<std::tuple<VkImage, VkFormat, uint32_t, uint32_t>, VkImageView> core_views;

    // Stats (mutex).
    double gpu_sum_ms = 0, gpu_max_ms = 0, cpu_sum_ms = 0;
    uint32_t gpu_count = 0;
    Stats stats;
};

} // namespace PSXR::VR::Diorama
