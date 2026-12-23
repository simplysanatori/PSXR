// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
//
// PSXR shaders: Azahar VR's post-process pass (src/video_core/renderer_vulkan/vk_post_process.*,
// fix/super-res-stabilise db2951904) on PSXR's shared VR host, so PS1, PS2 and PSP get the same
// shaders from one place. The curated one-pass shaders and the RetroArch .slang / .slangp chain
// (glslang, #include next to the file) are Azahar's; the Vulkan side is rewritten from Azahar's
// vulkan.hpp / VMA / scheduler onto the plain Vulkan calls the screen pass uses (vr/screen_present).
//
// Where it runs: on each eye's finished picture, after the 3D is made (the core's Geometry 3D,
// the host's Z-Buffer 3D), before the screen pass. Each eye gets its own target of the same size,
// so a scanline or a mask column lands on the same pixel row and column in both eyes. Its output
// is a CoreFrame of its own images that the screen pass draws like a core's (vr/session.cpp,
// Runtime::SubmitFrame, "PSXR shaders").
//
// One frame in flight, like the screen pass: Apply waits for its own last submit first. Its
// command buffer is submitted on its own before the screen pass's, under the queue lock; the
// render pass's end dependency makes the targets readable to the screen pass's fragment shader.

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "vr/core_frame.h"
#include "vr/post/post_shaders.h"
#include "vr/queue_lock.h"

namespace PSXR::VR::Post {

struct PostParams {
    PostShaderId shader = PostShaderId::Off;
    float strength = 1.0f;  ///< Shader Strength, 0..1
    float curvature = 0.5f; ///< CRT Curvature, 0..1
    bool flat = false;      ///< no curve, corners or vignette (CRT Geom has some at 0 too)
    std::filesystem::path custom; ///< Custom: the .slang / .slangp file
};

class PostProcess {
public:
    PostProcess();
    ~PostProcess();
    PostProcess(const PostProcess&) = delete;
    PostProcess& operator=(const PostProcess&) = delete;

    /// `layers`: for DrawLayer only (Shader in the Diorama): no curated shaders are compiled, and
    /// a custom chain's curvature is off.
    bool Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue, QueueLock* queue_lock,
              bool layers = false);
    void Shutdown();

    /// Runs the shader over each eye of `in` and submits. True: `out` is the frame to show (this
    /// pass's own images, one per eye, the same size; `in`'s semaphores were waited on and `out`
    /// has none). False: nothing was drawn (Off, or a shader that failed): show `in`.
    bool Apply(const CoreFrame& in, const PostParams& params, CoreFrame* out);
    /// The output size for an eye picture of `src_w` x `src_h` at `scale` pixels per console
    /// pixel (the swapchain is made this size).
    static std::pair<uint32_t, uint32_t> OutputSize(const PostParams& params, uint32_t src_w,
                                                    uint32_t src_h, uint32_t scale);

    /// Waits for the last Apply's GPU work, then frees the views made for the core's images.
    void Idle();

    /// GPU time of the pass (both eyes), the average since the last call, in ms; -1 when none ran.
    double TakeGpuMs();

    // PSXR diorama: Shader Custom on the Diorama's layers (vr/diorama/layer_shader.h, Init's `layers`).
    static constexpr uint32_t kMaxPictures = 24; ///< its three slots of eight layers
    /// A framebuffer for DrawLayer's `out` (an RGBA8 UNORM view); the caller destroys it.
    VkFramebuffer MakeLayerFramebuffer(VkImageView view, uint32_t width, uint32_t height);
    /// Whether the file's chain is compiled and made, for targets of this size.
    bool LayerChainReady(const std::filesystem::path& custom, uint32_t width, uint32_t height);
    /// Records the chain from `source` (2D, SHADER_READ_ONLY) into `out`, which it leaves readable.
    /// `picture`: 0..kMaxPictures - 1, whose last use is done with. After LayerChainReady only.
    void DrawLayer(VkCommandBuffer into, uint32_t picture, VkImageView source, uint32_t src_w,
                   uint32_t src_h, VkFramebuffer out);

private:
    struct Fns;
    struct Image;
    struct CustomPass;
    struct CustomChain;

    bool Wait();
    bool EnsureTargets(uint32_t width, uint32_t height, uint32_t src_w, uint32_t src_h,
                       bool custom);
    VkPipeline BuiltinPipeline(PostShaderId shader);
    struct CompiledPass {
        SlangSplitResult meta;
        bool filter_linear = true;
        std::vector<uint32_t> vert, frag;
    };
    struct CompiledChain {
        std::vector<CompiledPass> passes;
        bool ok = false;
    };
    static CompiledChain CompileChain(const std::filesystem::path& path);
    /// False until the file's chain is compiled (on its own thread) and made.
    bool LoadCustomChain(const std::filesystem::path& path);
    void FreeChain(CustomChain* chain);
    bool MakeImage(Image& img, uint32_t width, uint32_t height);
    void DestroyImage(Image& img);
    bool MakeBuffer(VkBufferUsageFlags usage, VkDeviceSize size, VkBuffer* buffer,
                    VkDeviceMemory* memory, void** mapped);
    VkShaderModule Module(const std::vector<uint32_t>& spv);
    VkPipeline MakePipeline(VkShaderModule vert, VkShaderModule frag, VkPipelineLayout layout,
                            bool vertex_input);
    VkImageView SourceView(const ScreenImage& image);
    void BeginPass(VkCommandBuffer into, VkFramebuffer fb, uint32_t w, uint32_t h);
    /// Azahar's DrawCustom: `original` through the chain into `out`; `set`: the picture's
    /// descriptor sets and uniforms (0..kMaxPictures - 1, one use a submit).
    void DrawChain(VkCommandBuffer into, uint32_t set, VkImageView original, uint32_t src_w,
                   uint32_t src_h, VkFramebuffer out, uint32_t dst_w, uint32_t dst_h);
    void FreeFrameViews();

    Fns* vk = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    QueueLock* queue_lock = nullptr;
    VkPhysicalDeviceMemoryProperties memory_props{};
    VkDeviceSize ubo_align = 256;
    float timestamp_period = 0.0f; ///< 0: no timestamps on this queue

    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkSampler linear_sampler = VK_NULL_HANDLE;
    VkSampler nearest_sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[4] = {}; ///< [eye], [2 + eye]: the custom chain's copy pass
    VkShaderModule builtin_vert = VK_NULL_HANDLE;
    std::array<VkShaderModule, 9> builtin_frags{};
    std::array<VkPipeline, 9> builtin_pipelines{};
    std::array<bool, 9> builtin_failed{};
    /// The curated shaders' SPIR-V, compiled on spv_thread (Init); read once spv_ready.
    std::thread spv_thread;
    std::atomic<bool> spv_ready{false};
    std::vector<uint32_t> spv_vert;
    std::array<std::vector<uint32_t>, 9> spv_frags{};
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkQueryPool timestamps = VK_NULL_HANDLE;
    bool in_flight = false;
    bool timed = false;
    double gpu_ms_sum = 0.0;
    uint32_t gpu_ms_count = 0;

    std::unique_ptr<Image> eyes[2];   ///< the output, one per eye
    std::unique_ptr<Image> copies[2]; ///< Custom: each eye's picture on its own (OriginalSize)
    std::unique_ptr<Image> ping[2];   ///< Custom: the chain's ping-pong targets
    uint32_t frame_count = 0;

    std::filesystem::path loaded_custom_path;
    bool custom_failed = false;
    bool for_layers = false; ///< Init's `layers`
    std::future<CompiledChain> custom_pending;
    CustomChain* custom_chain = nullptr; ///< FreeChain
    std::vector<VkImageView> frame_views;
};

} // namespace PSXR::VR::Post
