// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/vis/controller_pass.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <utility>

#include "frame_xr/vis/model_shaders.h"
#include "vr/dynamic_res.h" // PSXR next-scale: the XR pass's GPU time for the GPU stat
#include "vr/log.h"
#include "vr/post/glsl_compile.h"
#include "vr/vis/controller_files.h"
#include "vr/xr_loader.h"

namespace PSXR::VR::Vis {

namespace {

namespace Fx = FrameXr::Input;
using namespace FrameXr::Vis;
using Mat = std::array<float, 16>; // column major

// Azahar's controller_models.cpp constants.
constexpr float kNear = 0.05f;
constexpr float kFar = 20.0f;
constexpr uint32_t kMaxEyeHeight = 2048;
constexpr uint32_t kPairShortRefreshes = 240;
constexpr int64_t kGpuLogNs = 10'000'000'000;
constexpr float kOccluderBehindM = 0.3f; // app.cpp add_occluder's bias

int64_t NowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

/// PSXR's test switches, as Azahar's FrameTestSwitches (read at each use).
bool Switch(const char* name, bool fallback) {
    const char* v = std::getenv(name);
    return v && *v ? std::strcmp(v, "0") != 0 : fallback;
}

Mat Multiply(const Mat& a, const Mat& b) {
    Mat m{};
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++) {
                s += a[k * 4 + r] * b[c * 4 + k];
            }
            m[c * 4 + r] = s;
        }
    }
    return m;
}

Mat FromPose(const XrQuaternionf& q, const XrVector3f& p) {
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    Mat m{};
    m[0] = 1 - 2 * (y * y + z * z);
    m[1] = 2 * (x * y + z * w);
    m[2] = 2 * (x * z - y * w);
    m[4] = 2 * (x * y - z * w);
    m[5] = 1 - 2 * (x * x + z * z);
    m[6] = 2 * (y * z + x * w);
    m[8] = 2 * (x * z + y * w);
    m[9] = 2 * (y * z - x * w);
    m[10] = 1 - 2 * (x * x + y * y);
    m[12] = p.x;
    m[13] = p.y;
    m[14] = p.z;
    m[15] = 1.0f;
    return m;
}

Mat InverseRigid(const Mat& m) {
    Mat r{};
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            r[j * 4 + i] = m[i * 4 + j];
        }
    }
    for (int i = 0; i < 3; i++) {
        r[12 + i] = -(r[i] * m[12] + r[4 + i] * m[13] + r[8 + i] * m[14]);
    }
    r[15] = 1.0f;
    return r;
}

// OpenGL style; the vertex shader flips y and maps z to 0..1 for Vulkan.
Mat Projection(const XrFovf& fov) {
    const float l = std::tan(fov.angleLeft), r = std::tan(fov.angleRight);
    const float u = std::tan(fov.angleUp), d = std::tan(fov.angleDown);
    Mat m{};
    m[0] = 2.0f / (r - l);
    m[5] = 2.0f / (u - d);
    m[8] = (r + l) / (r - l);
    m[9] = (u + d) / (u - d);
    m[10] = -(kFar + kNear) / (kFar - kNear);
    m[11] = -1.0f;
    m[14] = -(2.0f * kFar * kNear) / (kFar - kNear);
    return m;
}

std::array<float, 4> Apply(const Mat& m, float x, float y, float z, float w) {
    return {m[0] * x + m[4] * y + m[8] * z + m[12] * w, m[1] * x + m[5] * y + m[9] * z + m[13] * w,
            m[2] * x + m[6] * y + m[10] * z + m[14] * w, w};
}

Fx::Posef FromXr(const XrPosef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}

XrPosef ToXr(const Fx::Posef& p) {
    return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w},
            {p.position.x, p.position.y, p.position.z}};
}

struct PushConstants {
    Mat mvp;
    std::array<float, 4> eye;
    std::array<float, 4> key;
    std::array<float, 4> up;
    std::array<float, 4> params;
};
static_assert(sizeof(PushConstants) == 128);
static_assert(kModelInputs <= 32, "frame_hooks.h ControllerHand::input");

constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

} // namespace

void AddOccluder(std::vector<Occluder>& out, const XrPosef& pose, XrExtent2Df size, float curve,
                 XrEyeVisibility eye, bool always, const XrPosef& head) {
    Fx::Posef p = FromXr(pose);
    const uint8_t eyes = eye == XR_EYE_VISIBILITY_LEFT ? 1 : eye == XR_EYE_VISIBILITY_RIGHT ? 2 : 3;
    float width = size.width, height = size.height;
    if (!always) {
        const Fx::Vec3f eye_at{head.position.x, head.position.y, head.position.z};
        const Fx::Vec3f to = p.position - eye_at;
        const float d = Fx::Length(to);
        if (d > 0.05f) {
            const float k = (d + kOccluderBehindM) / d;
            p.position = eye_at + to * k;
            width *= k;
            height *= k;
            curve *= k;
        }
    }
    out.push_back({p, width, height, curve, eyes, always});
}

struct ControllerPass::Gpu {
    /// 4 the pipelines and targets made (the swapchain next refresh), 5 the swapchain made (the
    /// textures next refresh), 1 the textures on their way, 2 ready, 3 failed
    int state = 0;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;        ///< the image in flight's
    VkFence upload_fence = VK_NULL_HANDLE; ///< the textures'
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    void* staging_map = nullptr;
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipeline pipeline_occluder = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkQueryPool queries = VK_NULL_HANDLE;
    uint64_t timestamp_mask = ~0ull;
    struct Hand {
        VkBuffer vertices = VK_NULL_HANDLE, indices = VK_NULL_HANDLE;
        VkDeviceMemory vertex_memory = VK_NULL_HANDLE, index_memory = VK_NULL_HANDLE;
        void* vertex_map = nullptr;
        void* index_map = nullptr;
        std::array<VkImage, 2> image{};
        std::array<VkDeviceMemory, 2> image_memory{};
        std::array<VkImageView, 2> view{};
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    std::array<Hand, 2> hands{};

    // Both eyes side by side, at the recommended size.
    uint32_t eye_w = 0, eye_h = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImage msaa = VK_NULL_HANDLE, depth = VK_NULL_HANDLE;
    VkDeviceMemory msaa_memory = VK_NULL_HANDLE, depth_memory = VK_NULL_HANDLE;
    VkImageView msaa_view = VK_NULL_HANDLE, depth_view = VK_NULL_HANDLE;
    struct Chain {
        XrSwapchain swapchain = XR_NULL_HANDLE;
        std::vector<VkImageView> views;
        std::vector<VkFramebuffer> framebuffers;
        bool acquired = false;
        uint32_t index = 0;
        bool ready = false;  ///< the second: an image released into it
        bool failed = false; ///< the second: could not be made, one canvas only
    };
    Chain first, second;
    XrSwapchain SwapchainOf(int side) const {
        return side == 1 ? second.swapchain : first.swapchain;
    }

    bool in_flight = false;
    bool drawn_blank = false;
    int drawn_side = 0, shown_side = 0;
    Views drawn_views, shown_views;
    bool has_image = false, shown_fresh = false;
    float drawn_plane = kModelPlaneDefault, shown_plane = kModelPlaneDefault;
    uint32_t drawn_occluders = 0;

    // Azahar's ctrlglitch and ctrl2: the eye quads' world-locked canvases.
    struct Canvas {
        uint32_t id = 0;
        std::array<EyePlane, 2> eye{};
    };
    std::array<Canvas, 4> canvases{};
    uint32_t next_canvas = 1;
    uint32_t drawn_canvas = 0, shown_canvas = 0;
    CanvasHandover handover;
    CanvasFrame step;
    bool canvas_on = false;
    uint32_t canvas_moves = 0, canvas_projection = 0, canvas_switches = 0;
    std::array<uint32_t, 2> side_canvas{};
    std::array<bool, 2> side_fresh{};
    int single_side = 0;
    bool double_on = false;
    CanvasDouble pair;
    CanvasPairFrame pair_step;
    uint32_t pair_short = 0;
    std::array<uint32_t, 2> Released() const {
        return {side_fresh[0] ? side_canvas[0] : 0u, side_fresh[1] ? side_canvas[1] : 0u};
    }
    const Canvas* FindCanvas(uint32_t id) const {
        for (const Canvas& c : canvases) {
            if (id != 0 && c.id == id) {
                return &c;
            }
        }
        return nullptr;
    }

    XrSpace space = XR_NULL_HANDLE;
    XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    std::array<XrCompositionLayerProjectionView, 2> layer_views{
        {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};

    // The GPU time log (Azahar's NoteGpuTime) and the per-second line.
    int64_t gpu_log_ns = 0;
    double gpu_sum_ms = 0.0, gpu_max_ms = 0.0;
    uint32_t gpu_images = 0;
    uint64_t occluder_sum = 0;
    uint32_t s_draws = 0, s_shown = 0;
};

ControllerPass::ControllerPass() = default;

ControllerPass::~ControllerPass() {
    Shutdown();
}

bool ControllerPass::Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu_,
                          VkDevice device, uint32_t queue_family, VkQueue queue,
                          QueueLock* queue_lock_, std::string models_dir) {
    queue_lock = queue_lock_;
    dir = std::move(models_dir);
    if (const char* env = std::getenv("PSXR_MODELS"); env && *env) {
        dir = env;
    }
    if (dir.empty() || !vk.Load(gipa, instance, gpu_, device, queue_family, queue)) {
        return false;
    }
    for (VkFormat f : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
        VkFormatProperties props{};
        vk.vkGetPhysicalDeviceFormatProperties(gpu_, f, &props);
        if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            depth_format = f;
            break;
        }
    }
    // Azahar's: 4x MSAA where colour and depth both have it.
    VkPhysicalDeviceProperties props{};
    vk.vkGetPhysicalDeviceProperties(gpu_, &props);
    if ((props.limits.framebufferColorSampleCounts & VK_SAMPLE_COUNT_4_BIT) &&
        (props.limits.framebufferDepthSampleCounts & VK_SAMPLE_COUNT_4_BIT)) {
        samples = VK_SAMPLE_COUNT_4_BIT;
    }
    ready = depth_format != VK_FORMAT_UNDEFINED;
    return ready;
}

void ControllerPass::StartLoading() {
    files = std::make_unique<Loaded>();
    load_state = 1;
    loader = std::thread([this] {
        Loaded& f = *files;
        std::string error;
        if (!EnsureControllerModels(dir, &error)) {
            VR_LOG_WARNING("xr: controller models: %s: none are drawn", error.c_str());
            load_state = 3;
            return;
        }
        if (!ReadControllerModels(dir, f.hand, error)) {
            VR_LOG_WARNING("xr: controller models: %s: none are drawn", error.c_str());
            load_state = 3;
            return;
        }
        using Post::ShaderStage;
        f.vert = Post::CompileGLSL(std::string{"#version 450\n"} + Shaders::kModelVert,
                                   ShaderStage::Vertex, &error);
        f.frag_linear = Post::CompileGLSL(
            std::string{"#version 450\n#define OUT_LINEAR true\n"} + Shaders::kModelFrag,
            ShaderStage::Fragment, &error);
        f.frag = Post::CompileGLSL(
            std::string{"#version 450\n#define OUT_LINEAR false\n"} + Shaders::kModelFrag,
            ShaderStage::Fragment, &error);
        if (f.vert.empty() || f.frag.empty() || f.frag_linear.empty()) {
            VR_LOG_ERROR("xr: controller models: the shaders did not compile: %s", error.c_str());
            load_state = 3;
            return;
        }
        f.occluder = Post::CompileGLSL(std::string{"#version 450\n"} + Shaders::kOccluderVert,
                                       ShaderStage::Vertex, &error);
        if (f.occluder.empty()) {
            VR_LOG_WARNING("xr: controller models: the occluder shader did not compile; the "
                           "controllers go over every screen");
        }
        for (std::size_t h = 0; h < 2; h++) {
            f.sphere[h] = ModelBoundingSphere(f.hand[h].vertices, kModelVertexFloats, kMovingPartsMargin);
        }
        VR_LOG_INFO("xr: controller models read (%zu and %zu triangles, textures %ux%u) from %s",
                    f.hand[0].indices.size() / 3, f.hand[1].indices.size() / 3,
                    f.hand[0].tex_width, f.hand[0].tex_height, dir.c_str());
        load_state = 2;
    });
}

bool ControllerPass::MakeImage(uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage,
                               VkSampleCountFlagBits sample_count, uint32_t levels,
                               VkImageAspectFlags aspect, VkImage* image, VkDeviceMemory* memory,
                               VkImageView* view) {
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = {w, h, 1};
    ici.mipLevels = levels;
    ici.arrayLayers = 1;
    ici.samples = sample_count;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    if (vk.vkCreateImage(vk.device, &ici, nullptr, image) != VK_SUCCESS) {
        *image = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements req{};
    vk.vkGetImageMemoryRequirements(vk.device, *image, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk.FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vk.vkAllocateMemory(vk.device, &mai, nullptr, memory) != VK_SUCCESS) {
        *memory = VK_NULL_HANDLE;
        return false;
    }
    if (vk.vkBindImageMemory(vk.device, *image, *memory, 0) != VK_SUCCESS) {
        return false;
    }
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = *image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.subresourceRange = {aspect, 0, levels, 0, 1};
    if (vk.vkCreateImageView(vk.device, &vci, nullptr, view) != VK_SUCCESS) {
        *view = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

// Azahar's Setup, the models' part: their buffers, their two images each with mips (UploadImage),
// one descriptor set a hand; the copies go on their own fence, looked at each refresh.
bool ControllerPass::Upload() {
    Gpu& g = *gpu;
    const Loaded& f = *files;
    VkDeviceSize staging_size = 0;
    for (const ModelFile& m : f.hand) {
        staging_size += m.colour.size() + m.surface.size();
    }
    const VkMemoryPropertyFlags host =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!vk.MakeBuffer(staging_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, host, &g.staging,
                       &g.staging_memory, &g.staging_map)) {
        return false;
    }
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.vkBeginCommandBuffer(g.cmd, &bi);
    VkDeviceSize offset = 0;
    for (std::size_t h = 0; h < 2; h++) {
        const ModelFile& m = f.hand[h];
        Gpu::Hand& gh = g.hands[h];
        if (!vk.MakeBuffer(m.vertices.size() * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host,
                           &gh.vertices, &gh.vertex_memory, &gh.vertex_map) ||
            !vk.MakeBuffer(m.indices.size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                           host, &gh.indices, &gh.index_memory, &gh.index_map)) {
            vk.vkEndCommandBuffer(g.cmd);
            return false;
        }
        std::memcpy(gh.vertex_map, m.vertices.data(), m.vertices.size() * sizeof(float));
        std::memcpy(gh.index_map, m.indices.data(), m.indices.size() * sizeof(uint32_t));
        for (std::size_t t = 0; t < 2; t++) {
            const std::vector<uint8_t>& pixels = t == 0 ? m.colour : m.surface;
            const uint32_t w = t == 0 ? m.tex_width : m.SurfaceWidth();
            const uint32_t hgt = t == 0 ? m.tex_height : m.SurfaceHeight();
            // The colour in sRGB (AO in its alpha), the surface (normal, roughness) linear.
            const VkFormat tf = t == 0 ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
            std::memcpy(static_cast<uint8_t*>(g.staging_map) + offset, pixels.data(), pixels.size());
            const VkFormatFeatureFlags blit = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                              VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                              VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
            VkFormatProperties fp{};
            vk.vkGetPhysicalDeviceFormatProperties(vk.gpu, tf, &fp);
            uint32_t levels = 1;
            if ((fp.optimalTilingFeatures & blit) == blit) {
                levels = static_cast<uint32_t>(
                             std::floor(std::log2(static_cast<float>(std::max(w, hgt))))) + 1;
            }
            if (!MakeImage(w, hgt, tf,
                           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                           VK_SAMPLE_COUNT_1_BIT, levels, VK_IMAGE_ASPECT_COLOR_BIT, &gh.image[t],
                           &gh.image_memory[t], &gh.view[t])) {
                vk.vkEndCommandBuffer(g.cmd);
                return false;
            }
            const VkImage image = gh.image[t];
            const auto barrier = [&](uint32_t level, uint32_t n, VkImageLayout from,
                                     VkImageLayout to, VkAccessFlags src, VkAccessFlags dst,
                                     VkPipelineStageFlags ss, VkPipelineStageFlags ds) {
                VkImageMemoryBarrier mb{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                mb.srcAccessMask = src;
                mb.dstAccessMask = dst;
                mb.oldLayout = from;
                mb.newLayout = to;
                mb.srcQueueFamilyIndex = mb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                mb.image = image;
                mb.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, n, 0, 1};
                vk.vkCmdPipelineBarrier(g.cmd, ss, ds, 0, 0, nullptr, 0, nullptr, 1, &mb);
            };
            const VkPipelineStageFlags transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
            barrier(0, levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                    VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, transfer);
            VkBufferImageCopy copy{};
            copy.bufferOffset = offset;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {w, hgt, 1};
            vk.vkCmdCopyBufferToImage(g.cmd, g.staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                      1, &copy);
            int32_t lw = static_cast<int32_t>(w), lh = static_cast<int32_t>(hgt);
            for (uint32_t level = 1; level < levels; level++) {
                barrier(level - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                        VK_ACCESS_TRANSFER_READ_BIT, transfer, transfer);
                const int32_t nw = std::max(1, lw / 2), nh = std::max(1, lh / 2);
                VkImageBlit region{};
                region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
                region.srcOffsets[1] = {lw, lh, 1};
                region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
                region.dstOffsets[1] = {nw, nh, 1};
                vk.vkCmdBlitImage(g.cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_LINEAR);
                lw = nw;
                lh = nh;
            }
            const VkPipelineStageFlags shader = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            if (levels > 1) {
                barrier(0, levels - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                        VK_ACCESS_SHADER_READ_BIT, transfer, shader);
            }
            barrier(levels - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_ACCESS_SHADER_READ_BIT, transfer, shader);
            offset += pixels.size();
        }
        VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dai.descriptorPool = g.descriptor_pool;
        dai.descriptorSetCount = 1;
        dai.pSetLayouts = &g.set_layout;
        if (vk.vkAllocateDescriptorSets(vk.device, &dai, &gh.set) != VK_SUCCESS) {
            vk.vkEndCommandBuffer(g.cmd);
            return false;
        }
        VkDescriptorImageInfo ii[2]{};
        VkWriteDescriptorSet wr[2]{};
        for (uint32_t i = 0; i < 2; i++) {
            ii[i] = {g.sampler, gh.view[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            wr[i].dstSet = gh.set;
            wr[i].dstBinding = i;
            wr[i].descriptorCount = 1;
            wr[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            wr[i].pImageInfo = &ii[i];
        }
        vk.vkUpdateDescriptorSets(vk.device, 2, wr, 0, nullptr);
    }
    vk.vkEndCommandBuffer(g.cmd);
    VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    sub.commandBufferCount = 1;
    sub.pCommandBuffers = &g.cmd;
    return queue_lock->With([&] { return vk.vkQueueSubmit(vk.queue, 1, &sub, g.upload_fence); }) ==
           VK_SUCCESS;
}

bool ControllerPass::MakeTargets(VkFormat format) {
    Gpu& g = *gpu;
    const Loaded& f = *files;
    const bool msaa_on = samples != VK_SAMPLE_COUNT_1_BIT;
    VkAttachmentDescription att[3]{};
    att[0].format = format;
    att[0].samples = samples;
    att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[0].storeOp = msaa_on ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; // as OpenXR hands them out
    att[1] = att[0];
    att[1].format = depth_format;
    att[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    att[2] = att[0];
    att[2].samples = VK_SAMPLE_COUNT_1_BIT;
    att[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    const VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference depth_ref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference resolve_ref{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &color_ref;
    sub.pResolveAttachments = msaa_on ? &resolve_ref : nullptr;
    sub.pDepthStencilAttachment = &depth_ref;
    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = msaa_on ? 3 : 2;
    rp.pAttachments = att;
    rp.subpassCount = 1;
    rp.pSubpasses = &sub;
    rp.dependencyCount = 2;
    rp.pDependencies = deps;
    if (vk.vkCreateRenderPass(vk.device, &rp, nullptr, &g.render_pass) != VK_SUCCESS) {
        return false;
    }

    // Azahar's pipelines: the models (depth tested and written, no blending: each pixel is the
    // nearest model's, premultiplied by its fade) and the occluders (depth only).
    const bool srgb = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_SRGB;
    const std::vector<uint32_t>& fs = srgb ? f.frag_linear : f.frag;
    const VkShaderModule vert = vk.Module(f.vert.data(), f.vert.size() * 4);
    const VkShaderModule frag = vk.Module(fs.data(), fs.size() * 4);
    const VkShaderModule occ =
        f.occluder.empty() ? VK_NULL_HANDLE : vk.Module(f.occluder.data(), f.occluder.size() * 4);
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1] = stages[0];
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    const VkVertexInputBindingDescription vb{0, kModelVertexFloats * 4, VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription va[4] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
                                                     {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12},
                                                     {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 24},
                                                     {3, 0, VK_FORMAT_R32G32_SFLOAT, 40}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &vb;
    vi.vertexAttributeDescriptionCount = 4;
    vi.pVertexAttributeDescriptions = va;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = samples;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState ba{};
    ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &ba;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.stageCount = 2;
    gp.pStages = stages;
    gp.pVertexInputState = &vi;
    gp.pInputAssemblyState = &ia;
    gp.pViewportState = &vp;
    gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms;
    gp.pDepthStencilState = &ds;
    gp.pColorBlendState = &cb;
    gp.pDynamicState = &dy;
    gp.layout = g.pipeline_layout;
    gp.renderPass = g.render_pass;
    bool ok = vert && frag &&
              vk.vkCreateGraphicsPipelines(vk.device, VK_NULL_HANDLE, 1, &gp, nullptr, &g.pipeline) ==
                  VK_SUCCESS;
    if (ok && occ) {
        // A triangle strip from the vertex index alone, depth only (no colour written).
        VkPipelineVertexInputStateCreateInfo none{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo strip{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        strip.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        VkPipelineColorBlendAttachmentState no_colour{};
        VkPipelineColorBlendStateCreateInfo cb_none{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb_none.attachmentCount = 1;
        cb_none.pAttachments = &no_colour;
        stages[0].module = occ;
        gp.stageCount = 1;
        gp.pVertexInputState = &none;
        gp.pInputAssemblyState = &strip;
        gp.pColorBlendState = &cb_none;
        if (vk.vkCreateGraphicsPipelines(vk.device, VK_NULL_HANDLE, 1, &gp, nullptr,
                                         &g.pipeline_occluder) != VK_SUCCESS) {
            g.pipeline_occluder = VK_NULL_HANDLE;
        }
    }
    for (VkShaderModule m : {vert, frag, occ}) {
        if (m) {
            vk.vkDestroyShaderModule(vk.device, m, nullptr);
        }
    }
    return ok;
}

// A swapchain of the pass's size (side 0 the first, 1 the second canvas's), its views and
// framebuffers on the shared MSAA and depth targets.
XrResult ControllerPass::MakeChain(XrSession session, VkFormat format, int side) {
    Gpu& g = *gpu;
    Gpu::Chain& chain = side == 1 ? g.second : g.first;
    auto& xr = Xr();
    const bool msaa_on = samples != VK_SAMPLE_COUNT_1_BIT;
    XrSwapchainCreateInfo sci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    sci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    sci.format = format;
    sci.sampleCount = 1;
    sci.width = g.eye_w * 2;
    sci.height = g.eye_h;
    sci.faceCount = 1;
    sci.arraySize = 1;
    sci.mipCount = 1;
    const XrResult r =
        queue_lock->With([&] { return xr.xrCreateSwapchain(session, &sci, &chain.swapchain); });
    if (XR_FAILED(r)) {
        chain.swapchain = XR_NULL_HANDLE;
        return r;
    }
    uint32_t n = 0;
    xr.xrEnumerateSwapchainImages(chain.swapchain, 0, &n, nullptr);
    std::vector<XrSwapchainImageVulkan2KHR> list(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    xr.xrEnumerateSwapchainImages(chain.swapchain, n, &n,
                                  reinterpret_cast<XrSwapchainImageBaseHeader*>(list.data()));
    for (const auto& img : list) {
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = img.image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = format;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView v = VK_NULL_HANDLE;
        if (vk.vkCreateImageView(vk.device, &vci, nullptr, &v) != VK_SUCCESS) {
            return XR_ERROR_RUNTIME_FAILURE;
        }
        chain.views.push_back(v);
        const VkImageView atts[3] = {msaa_on ? g.msaa_view : v, g.depth_view, v};
        VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fci.renderPass = g.render_pass;
        fci.attachmentCount = msaa_on ? 3 : 2;
        fci.pAttachments = atts;
        fci.width = g.eye_w * 2;
        fci.height = g.eye_h;
        fci.layers = 1;
        VkFramebuffer fb = VK_NULL_HANDLE;
        if (vk.vkCreateFramebuffer(vk.device, &fci, nullptr, &fb) != VK_SUCCESS) {
            return XR_ERROR_RUNTIME_FAILURE;
        }
        chain.framebuffers.push_back(fb);
    }
    return XR_SUCCESS;
}

bool ControllerPass::Setup(XrSession session, XrSystemId system, XrInstance instance, VkFormat format) {
    Gpu& g = *gpu;
    g.format = format;
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = vk.queue_family;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; // unsignalled: TryRelease resets
    if (vk.vkCreateCommandPool(vk.device, &cpi, nullptr, &g.command_pool) != VK_SUCCESS ||
        vk.vkCreateFence(vk.device, &fi, nullptr, &g.fence) != VK_SUCCESS ||
        vk.vkCreateFence(vk.device, &fi, nullptr, &g.upload_fence) != VK_SUCCESS) {
        return false;
    }
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = g.command_pool;
    ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ca.commandBufferCount = 1;
    if (vk.vkAllocateCommandBuffers(vk.device, &ca, &g.cmd) != VK_SUCCESS) {
        return false;
    }
    if (vk.timestamp_ns > 0.0f) {
        VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        q.queryType = VK_QUERY_TYPE_TIMESTAMP;
        q.queryCount = 2;
        if (vk.vkCreateQueryPool(vk.device, &q, nullptr, &g.queries) != VK_SUCCESS) {
            g.queries = VK_NULL_HANDLE;
        }
    }
    VkDescriptorSetLayoutBinding b[2]{};
    for (uint32_t i = 0; i < 2; i++) {
        b[i].binding = i;
        b[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 2;
    dl.pBindings = b;
    const VkPushConstantRange push{kStages, 0, sizeof(PushConstants)};
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 2;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = VK_LOD_CLAMP_NONE;
    if (vk.vkCreateDescriptorSetLayout(vk.device, &dl, nullptr, &g.set_layout) != VK_SUCCESS) {
        return false;
    }
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &g.set_layout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &push;
    if (vk.vkCreatePipelineLayout(vk.device, &pli, nullptr, &g.pipeline_layout) != VK_SUCCESS ||
        vk.vkCreateDescriptorPool(vk.device, &dpi, nullptr, &g.descriptor_pool) != VK_SUCCESS ||
        vk.vkCreateSampler(vk.device, &si, nullptr, &g.sampler) != VK_SUCCESS) {
        return false;
    }
    if (!MakeTargets(format)) {
        VR_LOG_ERROR("xr: controller models: the pipelines could not be made");
        return false;
    }

    // The swapchain: both eyes side by side, at the recommended size (at most kMaxEyeHeight high).
    auto& xr = Xr();
    uint32_t count = 0;
    xr.xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                         0, &count, nullptr);
    std::vector<XrViewConfigurationView> config(count, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    xr.xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                         count, &count, config.data());
    const uint32_t rec_w = count ? config[0].recommendedImageRectWidth : 2000;
    const uint32_t rec_h = count ? config[0].recommendedImageRectHeight : 2000;
    g.eye_h = std::min(kMaxEyeHeight, std::max(200u, rec_h));
    g.eye_w = std::max(200u, static_cast<uint32_t>(static_cast<float>(g.eye_h) * rec_w /
                                                   std::max(1u, rec_h)));
    if (count && config[0].maxImageRectWidth >= 400) {
        g.eye_w = std::min(g.eye_w, config[0].maxImageRectWidth / 2);
    }
    if (count && config[0].maxImageRectHeight >= 200) {
        g.eye_h = std::min(g.eye_h, config[0].maxImageRectHeight);
    }
    const bool msaa_on = samples != VK_SAMPLE_COUNT_1_BIT;
    if (!MakeImage(g.eye_w * 2, g.eye_h, depth_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                   samples, 1, VK_IMAGE_ASPECT_DEPTH_BIT, &g.depth, &g.depth_memory, &g.depth_view)) {
        return false;
    }
    if (msaa_on && !MakeImage(g.eye_w * 2, g.eye_h, format,
                              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                  VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                              samples, 1, VK_IMAGE_ASPECT_COLOR_BIT, &g.msaa, &g.msaa_memory,
                              &g.msaa_view)) {
        return false;
    }
    // PSXR: the swapchain and the textures' upload come on the next two refreshes (Frame).
    g.state = 4;
    return true;
}

// Azahar's ctrl2: the second canvas's swapchain, as Setup makes the first (the same size and
// format, its own image views and framebuffers on the same MSAA and depth targets: one image is
// drawn at a time). Failing, it stays one canvas for the session.
void ControllerPass::MakeSecond(XrSession session, VkFormat format) {
    Gpu& g = *gpu;
    const XrResult r = MakeChain(session, format, 1);
    if (XR_FAILED(r)) {
        if (g.second.swapchain) {
            Xr().xrDestroySwapchain(g.second.swapchain);
            g.second.swapchain = XR_NULL_HANDLE;
        }
        g.second.failed = true;
        VR_LOG_WARNING("xr: controller models: no second canvas (%d): one canvas, hidden while it "
                       "moves",
                       static_cast<int>(r));
        return;
    }
    VR_LOG_INFO("xr: controller models: a second canvas, %zu images of %ux%u", g.second.views.size(),
                g.eye_w * 2, g.eye_h);
}

// Azahar's ctrl2: the second swapchain's first image, cleared to nothing (the pass with no draws),
// released like any other; a quad of a swapchain with no image released is invalid.
void ControllerPass::DrawBlankSecond() {
    Gpu& g = *gpu;
    Gpu::Chain& sc = g.second;
    auto& xr = Xr();
    if (!sc.acquired) {
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (XR_SUCCEEDED(queue_lock->With(
                [&] { return xr.xrAcquireSwapchainImage(sc.swapchain, &ai, &sc.index); }))) {
            sc.acquired = true;
        }
    }
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = 0;
    if (!sc.acquired || xr.xrWaitSwapchainImage(sc.swapchain, &wi) != XR_SUCCESS) {
        return;
    }
    sc.acquired = false;
    vk.vkResetCommandBuffer(g.cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.vkBeginCommandBuffer(g.cmd, &bi);
    VkClearValue clears[3]{};
    clears[1].depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo rbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rbi.renderPass = g.render_pass;
    rbi.framebuffer = sc.framebuffers[sc.index];
    rbi.renderArea = {{0, 0}, {g.eye_w * 2, g.eye_h}};
    rbi.clearValueCount = samples != VK_SAMPLE_COUNT_1_BIT ? 3 : 2;
    rbi.pClearValues = clears;
    vk.vkCmdBeginRenderPass(g.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    vk.vkCmdEndRenderPass(g.cmd);
    vk.vkEndCommandBuffer(g.cmd);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &g.cmd;
    queue_lock->With([&] { return vk.vkQueueSubmit(vk.queue, 1, &submit, g.fence); });
    g.in_flight = true;
    g.drawn_side = 1;
    g.drawn_blank = true;
}

void ControllerPass::TryRelease() {
    Gpu& g = *gpu;
    if (!g.in_flight || vk.vkGetFenceStatus(vk.device, g.fence) != VK_SUCCESS) {
        return;
    }
    vk.vkResetFences(vk.device, 1, &g.fence);
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    const XrSwapchain sc = g.SwapchainOf(g.drawn_side);
    const XrResult r = queue_lock->With([&] { return Xr().xrReleaseSwapchainImage(sc, &ri); });
    g.in_flight = false;
    const bool blank = std::exchange(g.drawn_blank, false);
    if (XR_SUCCEEDED(r) && blank) {
        g.second.ready = true; // its quads can go out from now on
        return;
    }
    if (XR_SUCCEEDED(r)) {
        const std::size_t side = static_cast<std::size_t>(g.drawn_side);
        g.shown_side = g.drawn_side;
        g.side_canvas[side] = g.drawn_canvas;
        g.side_fresh[side] = true;
        g.has_image = true;
        g.shown_views = g.drawn_views;
        g.shown_fresh = true;
        g.shown_plane = g.drawn_plane;
        g.shown_canvas = g.drawn_canvas;
        g.s_shown++;
    }
    // Azahar's NoteGpuTime: the pass's GPU time (the fence has signalled: no wait).
    if (!g.queries) {
        return;
    }
    std::array<uint64_t, 2> t{};
    if (vk.vkGetQueryPoolResults(vk.device, g.queries, 0, 2, sizeof(t), t.data(), sizeof(uint64_t),
                                 VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        const uint64_t ticks = ((t[1] & g.timestamp_mask) - (t[0] & g.timestamp_mask)) & g.timestamp_mask;
        const double ms = static_cast<double>(ticks) * vk.timestamp_ns / 1e6;
        if (ms >= 0.0 && ms < 1000.0) {
            g.gpu_sum_ms += ms;
            g.gpu_max_ms = std::max(g.gpu_max_ms, ms);
            g.gpu_images++;
            g.occluder_sum += g.drawn_occluders;
            DynamicRes::NotePassGpu(ms); // PSXR next-scale: Azahar's GPU stat (the XR pass's part)
        }
    }
    const int64_t now_ns = NowNs();
    if (g.gpu_log_ns == 0) {
        g.gpu_log_ns = now_ns;
    }
    if (now_ns - g.gpu_log_ns >= kGpuLogNs && g.gpu_images > 0) {
        char tail[160] = "";
        if (ModelsAsQuads(over_) || other_projection_) {
            if (g.canvas_on && g.double_on) {
                std::snprintf(tail, sizeof(tail),
                              "; on two world-locked canvases, moved %u times (%u handed over)",
                              g.canvas_moves, g.canvas_switches);
            } else if (g.canvas_on) {
                std::snprintf(tail, sizeof(tail),
                              "; on a world-locked canvas, moved %u times, %u refreshes also as "
                              "the projection layer",
                              g.canvas_moves, g.canvas_projection);
            } else {
                std::snprintf(tail, sizeof(tail), "; at each image's eye views (PSXR_XR_CANVAS=0)");
            }
        }
        VR_LOG_INFO("xr: controller models: GPU %.3f ms a picture on average, %.3f at most, %u "
                    "pictures in %.0f s, %.1f occluders a picture, %s%s",
                    g.gpu_sum_ms / g.gpu_images, g.gpu_max_ms, g.gpu_images,
                    static_cast<double>(now_ns - g.gpu_log_ns) / 1e9,
                    static_cast<double>(g.occluder_sum) / g.gpu_images,
                    other_projection_ && !ModelsAsQuads(over_) ? "Off (eye quads: another projection layer)"
                    : over_ == ControllersInFront::Off         ? "Off (a projection layer)"
                    : over_ == ControllersInFront::Primary     ? "Primary (eye quads)"
                    : over_ == ControllersInFront::Secondary   ? "Secondary (eye quads)"
                                                               : "Both (eye quads)",
                    tail);
        g.canvas_moves = g.canvas_projection = g.canvas_switches = 0;
        g.gpu_sum_ms = g.gpu_max_ms = 0.0;
        g.gpu_images = 0;
        g.occluder_sum = 0;
        g.gpu_log_ns = now_ns;
    }
}

std::array<ModelSphere, 2> ControllerPass::Spheres(const ControllerFrame& frame) const {
    const Loaded& f = *files;
    std::array<ModelSphere, 2> spheres{};
    std::size_t n = 0;
    for (std::size_t h = 0; h < 2; h++) {
        const ControllerHand& hand = frame.hands[h];
        if (hand.shown) {
            spheres[n++] = ModelSphere{Fx::Transform(FromXr(hand.aim), f.sphere[h].centre),
                                       f.sphere[h].radius};
        }
    }
    return spheres;
}

std::size_t ControllerPass::SphereCount(const ControllerFrame& frame) {
    return static_cast<std::size_t>(frame.hands[0].shown) +
           static_cast<std::size_t>(frame.hands[1].shown);
}

bool ControllerPass::AsEyeQuads() const {
    return ModelsAsQuads(over_) || other_projection_;
}

void ControllerPass::Frame(XrSession session, XrSystemId system, XrInstance instance, XrSpace space,
                           VkFormat format, const Views& views, const ControllerFrame& frame,
                           bool other_projection, bool may_create) {
    const std::vector<Occluder>& occluders = occluders_;
    layer_ready = false;
    over_ = ControllersInFrontFrom(frame.choice);
    other_projection_ = other_projection;
    const bool any = frame.wanted && (frame.hands[0].shown || frame.hands[1].shown);
    if (!ready) {
        return;
    }
    if (load_state == 0) {
        if (!any) {
            return; // nothing wanted yet: read nothing
        }
        StartLoading();
        return;
    }
    if (load_state != 2) {
        return;
    }
    if (loader.joinable()) {
        loader.join();
    }
    if (!gpu) {
        if (!any || !may_create) {
            return;
        }
        gpu = std::make_unique<Gpu>();
        if (!Setup(session, system, instance, format)) {
            gpu->state = 3;
        }
        return;
    }
    Gpu& g = *gpu;
    if (g.state == 3) {
        return;
    }
    g.space = space;
    // PSXR: Azahar's Setup is one refresh's work; here it takes three (the pipelines and
    // targets, then the swapchain, then the textures' upload), as in one refresh it cost a
    // missed refresh at first use (xrmock with MOCK_XR_SKIP=1).
    if (g.state == 4) {
        if (const XrResult r = MakeChain(session, format, 0); XR_FAILED(r)) {
            VR_LOG_ERROR("xr: controller models: xrCreateSwapchain %ux%u: %d", g.eye_w * 2,
                         g.eye_h, static_cast<int>(r));
            g.state = 3;
            return;
        }
        VR_LOG_INFO("xr: controller models: their pass %ux%u (%zu images, %ux MSAA)",
                    g.eye_w * 2, g.eye_h, g.first.views.size(), static_cast<unsigned>(samples));
        g.state = 5;
        return;
    }
    if (g.state == 5) {
        if (!Upload()) {
            VR_LOG_ERROR("xr: controller models: could not be put on the GPU");
            g.state = 3;
            return;
        }
        g.state = 1;
        return;
    }
    if (g.state == 1) {
        if (vk.vkGetFenceStatus(vk.device, g.upload_fence) != VK_SUCCESS) {
            return;
        }
        vk.FreeBuffer(&g.staging, &g.staging_memory, &g.staging_map);
        g.state = 2;
        VR_LOG_INFO("xr: controller models on the GPU");
    }
    auto& xr = Xr();

    TryRelease();
    if (!any) {
        g.shown_fresh = false; // when they come back, a new image first
        g.side_fresh = {};
        g.handover.Absent();
        g.pair.Absent();
        g.canvas_on = false;
        return;
    }

    // Azahar's ctrlglitch: the quads' canvas (model_plane.h): moved when it no longer serves the
    // view, through the handover; then this refresh's step. PSXR_XR_CANVAS=0 puts the quads at
    // each image's eye views again, for an A/B.
    const bool as_quads = AsEyeQuads();
    const bool canvas_wanted = as_quads && Switch("PSXR_XR_CANVAS", true);
    const bool canvas_was_on = g.canvas_on;
    g.canvas_on = canvas_wanted;
    // ctrl2: two canvases, so a move no longer hides the models; one with PSXR_XR_CANVAS_DOUBLE=0,
    // when the second swapchain could not be made, and for a while after four quads had no room.
    if (pair_no_room) {
        pair_no_room = false;
        g.pair_short = kPairShortRefreshes;
    }
    const bool double_wanted = g.canvas_on && Switch("PSXR_XR_CANVAS_DOUBLE", true) &&
                               !g.second.failed && g.pair_short == 0;
    if (g.pair_short > 0) {
        g.pair_short--;
    }
    if (double_wanted && g.second.swapchain == XR_NULL_HANDLE && !g.second.failed) {
        MakeSecond(session, format);
    }
    if (!g.canvas_on) {
        if (as_quads) {
            g.handover.Elsewhere();
            g.pair.Reset();
            g.double_on = false;
        } else {
            g.handover.Absent();
            g.pair.Absent();
        }
    } else {
        if (!double_wanted && g.double_on) {
            const int front = g.pair.Front();
            if (front >= 0) {
                g.single_side = front;
                g.handover.Adopt(g.pair.FrontCanvas(), g.pair.FrontShown());
            } else {
                g.handover.Reset();
            }
            g.double_on = false;
        } else if (double_wanted && !g.double_on && g.second.ready && canvas_was_on &&
                   !g.handover.Busy() && !g.step.projection) {
            g.pair.Adopt(g.single_side, g.handover.Canvas(), g.handover.Shown());
            g.double_on = true;
        }
        const uint32_t newest = g.double_on ? g.pair.Canvas() : g.handover.Canvas();
        const bool busy = g.double_on ? g.pair.Busy() : g.handover.Busy();
        bool serves = newest != 0 && canvas_was_on;
        const Gpu::Canvas* current = g.FindCanvas(newest);
        const std::array<ModelSphere, 2> spheres = Spheres(frame);
        const std::size_t n = SphereCount(frame);
        for (int e = 0; e < 2 && serves; e++) {
            const XrFovf& fov = views.fov[static_cast<std::size_t>(e)];
            const Fx::Posef eye = FromXr(views.eye[static_cast<std::size_t>(e)]);
            const auto models = ModelsViewBounds(eye, fov.angleLeft, fov.angleRight, fov.angleUp,
                                                 fov.angleDown, spheres.data(), n, kNear);
            serves = current && CanvasServes(current->eye[static_cast<std::size_t>(e)], eye,
                                             fov.angleLeft, fov.angleRight, fov.angleUp,
                                             fov.angleDown, models);
        }
        if (views.valid && !busy && (newest == 0 || !serves)) {
            std::array<std::optional<Fx::Vec3f>, 2> at{};
            for (std::size_t h = 0; h < 2; h++) {
                if (frame.hands[h].shown) {
                    const XrVector3f& p = frame.hands[h].aim.position;
                    at[h] = Fx::Vec3f{p.x, p.y, p.z};
                }
            }
            const float distance = ModelPlaneDistance(FromXr(views.head), at);
            Gpu::Canvas& c = g.canvases[g.next_canvas % g.canvases.size()];
            c.id = g.next_canvas++;
            // 1.2.0 RC2 and ctrl2: 3 degrees round the view with two canvases, 10 with one.
            float margin_deg = g.double_on ? 3.0f : 10.0f;
            if (const char* v = std::getenv("PSXR_XR_CANVAS_MARGIN_DEG")) {
                char* end = nullptr;
                const float fv = std::strtof(v, &end);
                if (end != v && fv >= 1.0f && fv <= 30.0f) {
                    margin_deg = fv;
                }
            }
            const float margin = margin_deg * 3.14159265f / 180.0f;
            for (std::size_t e = 0; e < 2; e++) {
                const XrFovf& fov = views.fov[e];
                c.eye[e] = PlaceCanvas(FromXr(views.eye[e]), fov.angleLeft, fov.angleRight,
                                       fov.angleUp, fov.angleDown, distance, margin);
            }
            g.double_on ? g.pair.Request(c.id) : g.handover.Request(c.id);
            g.canvas_moves++;
        }
        if (g.double_on) {
            const int front_before = g.pair.Front();
            g.pair_step = g.pair.Step(g.Released());
            g.step = {};
            g.step.canvas = g.pair_step.front >= 0
                                ? g.pair_step.canvas[static_cast<std::size_t>(g.pair_step.front)]
                                : 0;
            g.step.quads_shown = g.pair_step.shown[0] || g.pair_step.shown[1];
            if (front_before >= 0 && g.pair_step.front != front_before) {
                g.canvas_switches++;
            }
        } else {
            const std::size_t ss = static_cast<std::size_t>(g.single_side);
            g.step = g.handover.Step(g.has_image && g.shown_fresh,
                                     g.side_fresh[ss] ? g.side_canvas[ss] : 0);
            if (g.step.projection) {
                g.canvas_projection++;
            }
        }
    }

    // The views the next image is drawn with: onto the quads' canvas, seen from where the eyes are
    // now (CanvasView); the eyes' own views without one. With a canvas the eye is not in front
    // of, none is drawn (the canvas is about to move). ctrl2: onto the side the pair names.
    std::optional<Views> draw_views;
    uint32_t draw_canvas = 0;
    int draw_side = g.single_side;
    uint32_t target = g.step.canvas;
    if (g.canvas_on && g.double_on) {
        draw_side = g.pair_step.draw;
        target = draw_side >= 0 ? g.pair_step.canvas[static_cast<std::size_t>(draw_side)] : 0;
    }
    if (!g.canvas_on) {
        draw_views = views;
    } else if (const Gpu::Canvas* c = g.FindCanvas(target); c && views.valid) {
        std::array<std::optional<CanvasEye>, 2> ce{};
        for (std::size_t e = 0; e < 2; e++) {
            const XrVector3f& p = views.eye[e].position;
            ce[e] = CanvasView(c->eye[e], {p.x, p.y, p.z});
        }
        if (ce[0] && ce[1]) {
            draw_views = views;
            for (std::size_t e = 0; e < 2; e++) {
                draw_views->eye[e] = ToXr(ce[e]->pose);
                draw_views->fov[e] = {ce[e]->angle_left, ce[e]->angle_right, ce[e]->angle_up,
                                      ce[e]->angle_down};
            }
            draw_canvas = c->id;
        }
    }

    if (!g.in_flight && g.second.swapchain != XR_NULL_HANDLE && !g.second.ready) {
        DrawBlankSecond();
    }

    // ---- Draw the next one ----
    if (!g.in_flight && views.valid && draw_views && draw_side >= 0) {
        Gpu::Chain& chain = draw_side == 1 ? g.second : g.first;
        if (!chain.acquired) {
            XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            if (XR_SUCCEEDED(queue_lock->With(
                    [&] { return xr.xrAcquireSwapchainImage(chain.swapchain, &ai, &chain.index); }))) {
                chain.acquired = true;
            }
        }
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = 0;
        if (chain.acquired && xr.xrWaitSwapchainImage(chain.swapchain, &wi) == XR_SUCCESS) {
            chain.acquired = false;
            g.drawn_side = draw_side;
            static const std::vector<Occluder> kNone;
            const std::vector<Occluder>& occ = as_quads && g.pipeline_occluder ? occluders : kNone;
            std::array<std::optional<Fx::Vec3f>, 2> at{};
            for (std::size_t h = 0; h < 2; h++) {
                if (frame.hands[h].shown) {
                    const XrVector3f& p = frame.hands[h].aim.position;
                    at[h] = Fx::Vec3f{p.x, p.y, p.z};
                }
            }
            g.drawn_plane = ModelPlaneDistance(FromXr(views.head), at);
            g.drawn_occluders = static_cast<uint32_t>(occ.size());
            g.drawn_canvas = draw_canvas;
            Record(*draw_views, frame, occ);
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &g.cmd;
            queue_lock->With([&] { return vk.vkQueueSubmit(vk.queue, 1, &submit, g.fence); });
            g.in_flight = true;
            g.drawn_views = *draw_views;
            g.s_draws++;
        }
    }

    // ---- The layer: the image released last, at the eyes it was drawn for ----
    if (g.has_image && g.shown_fresh) {
        for (std::size_t e = 0; e < 2; e++) {
            auto& v = g.layer_views[e];
            v = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
            v.pose = g.shown_views.eye[e];
            v.fov = g.shown_views.fov[e];
            v.subImage.swapchain = g.SwapchainOf(g.shown_side);
            v.subImage.imageRect = {{static_cast<int32_t>(g.eye_w * e), 0},
                                    {static_cast<int32_t>(g.eye_w), static_cast<int32_t>(g.eye_h)}};
            v.subImage.imageArrayIndex = 0;
        }
        g.layer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        g.layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        g.layer.space = space;
        g.layer.viewCount = 2;
        g.layer.views = g.layer_views.data();
        layer_ready = true;
    }
}

void ControllerPass::Record(const Views& views, const ControllerFrame& frame,
                            const std::vector<Occluder>& occluders) {
    Gpu& g = *gpu;
    const Loaded& f = *files;
    VkCommandBuffer c = g.cmd;
    vk.vkResetCommandBuffer(c, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.vkBeginCommandBuffer(c, &bi);
    if (g.queries) {
        vk.vkCmdResetQueryPool(c, g.queries, 0, 2);
        vk.vkCmdWriteTimestamp(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g.queries, 0);
    }
    VkClearValue clears[3]{}; // colour: zero, nothing round the models
    clears[1].depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo rbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rbi.renderPass = g.render_pass;
    rbi.framebuffer = g.drawn_side == 1 ? g.second.framebuffers[g.second.index]
                                        : g.first.framebuffers[g.first.index];
    rbi.renderArea = {{0, 0}, {g.eye_w * 2, g.eye_h}};
    rbi.clearValueCount = samples != VK_SAMPLE_COUNT_1_BIT ? 3 : 2;
    rbi.pClearValues = clears;
    vk.vkCmdBeginRenderPass(c, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    vk.vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipeline);
    const Mat head = FromPose(views.head.orientation, views.head.position);
    for (int e = 0; e < 2; e++) {
        const std::size_t ei = static_cast<std::size_t>(e);
        const VkViewport vp{static_cast<float>(g.eye_w * e), 0.0f, static_cast<float>(g.eye_w),
                            static_cast<float>(g.eye_h), 0.0f, 1.0f};
        const VkRect2D sc{{static_cast<int32_t>(g.eye_w * e), 0}, {g.eye_w, g.eye_h}};
        vk.vkCmdSetViewport(c, 0, 1, &vp);
        vk.vkCmdSetScissor(c, 0, 1, &sc);
        const Mat view_proj =
            Multiply(Projection(views.fov[ei]),
                     InverseRigid(FromPose(views.eye[ei].orientation, views.eye[ei].position)));
        // Azahar's ctrlfront: the depth of the screens and panels this eye sees first (a screen
        // the choice leaves out at the nearest depth), only where the models can be in this
        // eye's image (ModelsViewBounds).
        std::optional<std::array<float, 4>> bounds;
        if (!occluders.empty()) {
            const std::array<ModelSphere, 2> spheres = Spheres(frame);
            const XrFovf& fov = views.fov[ei];
            bounds = ModelsViewBounds(FromXr(views.eye[ei]), fov.angleLeft, fov.angleRight,
                                      fov.angleUp, fov.angleDown, spheres.data(),
                                      SphereCount(frame), kNear);
        }
        bool occluded = false;
        for (const Occluder& o : occluders) {
            if (!bounds || !(o.eyes & (1u << e)) || o.width_m <= 0.0f || o.height_m <= 0.0f) {
                continue;
            }
            if (!occluded) {
                vk.vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipeline_occluder);
                const auto px = [](float t, uint32_t size) {
                    return static_cast<int32_t>(std::clamp(t, 0.0f, 1.0f) * static_cast<float>(size));
                };
                const int32_t x0 = px((*bounds)[0], g.eye_w), y0 = px((*bounds)[1], g.eye_h);
                const int32_t x1 = std::min<int32_t>(px((*bounds)[2], g.eye_w) + 1,
                                                     static_cast<int32_t>(g.eye_w));
                const int32_t y1 = std::min<int32_t>(px((*bounds)[3], g.eye_h) + 1,
                                                     static_cast<int32_t>(g.eye_h));
                const VkRect2D os{{static_cast<int32_t>(g.eye_w * e) + x0, y0},
                                  {static_cast<uint32_t>(std::max(x1 - x0, 0)),
                                   static_cast<uint32_t>(std::max(y1 - y0, 0))}};
                vk.vkCmdSetScissor(c, 0, 1, &os);
                occluded = true;
            }
            PushConstants pc{};
            const XrPosef op = ToXr(o.pose);
            pc.mvp = Multiply(view_proj, FromPose(op.orientation, op.position));
            const int segments = OccluderSegments(o);
            pc.params = {o.width_m, o.height_m, o.curve_radius, static_cast<float>(segments)};
            pc.eye = {o.always ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
            vk.vkCmdPushConstants(c, g.pipeline_layout, kStages, 0, sizeof(pc), &pc);
            vk.vkCmdDraw(c, static_cast<uint32_t>(2 * (segments + 1)), 1, 0, 0);
        }
        if (occluded) {
            vk.vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipeline);
            vk.vkCmdSetScissor(c, 0, 1, &sc);
        }
        for (std::size_t h = 0; h < 2; h++) {
            const ControllerHand& hand = frame.hands[h];
            if (!hand.shown) {
                continue;
            }
            const ModelFile& m = f.hand[h];
            const Gpu::Hand& gh = g.hands[h];
            const Mat model = FromPose(hand.aim.orientation, hand.aim.position);
            const Mat to_model = InverseRigid(model);
            PushConstants pc{};
            const XrVector3f& ep = views.eye[ei].position;
            const auto eye = Apply(to_model, ep.x, ep.y, ep.z, 1.0f);
            pc.eye = {eye[0], eye[1], eye[2], 0.0f};
            // The key light from above and a little behind the head (world), into model space.
            const auto back = Apply(head, 0.0f, 0.0f, 1.0f, 0.0f);
            const auto key = Apply(to_model, back[0] * 0.6f, 1.0f + back[1] * 0.6f, back[2] * 0.6f, 0.0f);
            pc.key = {key[0], key[1], key[2], 0.0f};
            const auto up = Apply(to_model, 0.0f, 1.0f, 0.0f, 0.0f);
            pc.up = {up[0], up[1], up[2], 0.0f};
            pc.params = {0.0f, 1.0f, std::clamp(hand.fade, 0.0f, 1.0f), 0.0f};
            vk.vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipeline_layout, 0, 1,
                                       &gh.set, 0, nullptr);
            const VkDeviceSize zero = 0;
            vk.vkCmdBindVertexBuffers(c, 0, 1, &gh.vertices, &zero);
            vk.vkCmdBindIndexBuffer(c, gh.indices, 0, VK_INDEX_TYPE_UINT32);
            const Mat view_proj_model = Multiply(view_proj, model);
            ModelInputs inputs{};
            std::copy_n(hand.input.begin(), inputs.size(), inputs.begin());
            for (const ModelPart& part : PoseModel(m, inputs)) {
                pc.mvp = Multiply(view_proj_model, part.transform);
                vk.vkCmdPushConstants(c, g.pipeline_layout, kStages, 0, sizeof(pc), &pc);
                vk.vkCmdDrawIndexed(c, part.index_count, 1, part.first_index, 0, 0);
            }
        }
    }
    vk.vkCmdEndRenderPass(c);
    if (g.queries) {
        vk.vkCmdWriteTimestamp(c, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g.queries, 1);
    }
    vk.vkEndCommandBuffer(c);
}

const XrCompositionLayerBaseHeader* ControllerPass::Layer() const {
    return layer_ready && !AsEyeQuads()
               ? reinterpret_cast<const XrCompositionLayerBaseHeader*>(&gpu->layer)
               : nullptr;
}

bool ControllerPass::EyeQuads(EyeQuadSet& out) const {
    out.count = 0;
    out.keep = 0;
    if (!layer_ready || !AsEyeQuads()) {
        return false;
    }
    const Gpu& g = *gpu;
    const auto quad = [&](XrCompositionLayerQuad& q, int side, std::size_t e, const EyePlane& plane,
                          float k) {
        q = {XR_TYPE_COMPOSITION_LAYER_QUAD};
        q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        q.space = g.space;
        q.eyeVisibility = e == 0 ? XR_EYE_VISIBILITY_LEFT : XR_EYE_VISIBILITY_RIGHT;
        q.subImage.swapchain = g.SwapchainOf(side);
        q.subImage.imageRect = {{static_cast<int32_t>(g.eye_w * e), 0},
                                {static_cast<int32_t>(g.eye_w), static_cast<int32_t>(g.eye_h)}};
        q.pose = ToXr(plane.pose);
        q.size = {plane.width_m * k, plane.height_m * k};
    };
    // The canvas's place in the room, which changes only through the handover, shrunk to
    // nothing in place while it is not shown.
    const auto canvas_quads = [&](int side, const EyePlane* planes, bool shown) {
        for (std::size_t e = 0; e < 2; e++) {
            quad(out.quad[out.count++], side, e, planes[e], shown ? 1.0f : kCanvasShrink);
        }
    };
    // ctrl2: the two canvases' pairs, side 0's first, every refresh (so they keep their
    // overlays); a side with no canvas yet goes out shrunk at the other's place.
    if (g.canvas_on && g.double_on) {
        const CanvasPairFrame& p = g.pair_step;
        const std::array<const Gpu::Canvas*, 2> c{g.FindCanvas(p.canvas[0]), g.FindCanvas(p.canvas[1])};
        if (!c[0] && !c[1]) {
            return false;
        }
        for (int s = 0; s < 2; s++) {
            const Gpu::Canvas* own = c[static_cast<std::size_t>(s)];
            canvas_quads(s, (own ? own : c[static_cast<std::size_t>(1 - s)])->eye.data(),
                         own && p.shown[static_cast<std::size_t>(s)]);
        }
        out.keep = p.front == 1 ? 2 : 0;
        return true;
    }
    if (g.canvas_on) {
        const Gpu::Canvas* canvas = g.FindCanvas(g.step.canvas);
        if (!canvas) {
            return false;
        }
        canvas_quads(g.single_side, canvas->eye.data(), g.step.quads_shown);
        return true;
    }
    for (std::size_t e = 0; e < 2; e++) {
        const XrFovf& fov = g.shown_views.fov[e];
        const EyePlane plane = PlaneForEye(FromXr(g.shown_views.eye[e]), fov.angleLeft,
                                           fov.angleRight, fov.angleUp, fov.angleDown, g.shown_plane);
        quad(out.quad[e], g.shown_side, e, plane, 1.0f);
    }
    out.count = 2;
    return true;
}

void ControllerPass::LogSecond(double seconds) {
    if (!gpu || (gpu->s_draws == 0 && gpu->s_shown == 0)) {
        return;
    }
    VR_LOG_INFO("xr: controller models %.1fs: %u drawn, %u released%s", seconds, gpu->s_draws,
                gpu->s_shown,
                AsEyeQuads() ? (gpu->canvas_on && gpu->double_on ? " (eye quads, two canvases)"
                                : gpu->canvas_on                 ? " (eye quads, one canvas)"
                                                                 : " (eye quads at the eye views)")
                             : " (a projection layer)");
    gpu->s_draws = gpu->s_shown = 0;
}

void ControllerPass::DestroySwapchain() {
    layer_ready = false;
    if (!gpu) {
        return;
    }
    Gpu& g = *gpu;
    if (vk.device) {
        // Azahar's DestroyXr: the image in flight released once its work is done; PSXR: one
        // acquired and not yet waited for (its wait timed out) waited for and released too, so
        // no swapchain goes with an image still held.
        if (g.in_flight) {
            vk.vkWaitForFences(vk.device, 1, &g.fence, VK_TRUE, 1'000'000'000ull);
            const XrSwapchain sc = g.SwapchainOf(g.drawn_side);
            XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            queue_lock->With([&] { return Xr().xrReleaseSwapchainImage(sc, &ri); });
            g.in_flight = false;
        }
        for (Gpu::Chain* chain : {&g.first, &g.second}) {
            if (chain->swapchain && chain->acquired) {
                XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                wi.timeout = 100'000'000;
                if (Xr().xrWaitSwapchainImage(chain->swapchain, &wi) == XR_SUCCESS) {
                    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                    queue_lock->With([&] { return Xr().xrReleaseSwapchainImage(chain->swapchain, &ri); });
                }
                chain->acquired = false;
            }
        }
        if (g.state == 1) {
            vk.vkWaitForFences(vk.device, 1, &g.upload_fence, VK_TRUE, 1'000'000'000ull);
        }
        const auto free_chain = [&](Gpu::Chain& chain) {
            for (VkFramebuffer fb : chain.framebuffers) {
                vk.vkDestroyFramebuffer(vk.device, fb, nullptr);
            }
            for (VkImageView v : chain.views) {
                vk.vkDestroyImageView(vk.device, v, nullptr);
            }
            if (chain.swapchain) {
                Xr().xrDestroySwapchain(chain.swapchain);
            }
            chain = {};
        };
        free_chain(g.first);
        free_chain(g.second);
        const auto free_image = [&](VkImage& i, VkDeviceMemory& m, VkImageView& v) {
            if (v) {
                vk.vkDestroyImageView(vk.device, v, nullptr);
            }
            if (i) {
                vk.vkDestroyImage(vk.device, i, nullptr);
            }
            if (m) {
                vk.vkFreeMemory(vk.device, m, nullptr);
            }
            i = VK_NULL_HANDLE;
            m = VK_NULL_HANDLE;
            v = VK_NULL_HANDLE;
        };
        free_image(g.depth, g.depth_memory, g.depth_view);
        free_image(g.msaa, g.msaa_memory, g.msaa_view);
        for (Gpu::Hand& h : g.hands) {
            vk.FreeBuffer(&h.vertices, &h.vertex_memory, &h.vertex_map);
            vk.FreeBuffer(&h.indices, &h.index_memory, &h.index_map);
            for (std::size_t t = 0; t < 2; t++) {
                free_image(h.image[t], h.image_memory[t], h.view[t]);
            }
        }
        vk.FreeBuffer(&g.staging, &g.staging_memory, &g.staging_map);
        if (g.pipeline) {
            vk.vkDestroyPipeline(vk.device, g.pipeline, nullptr);
        }
        if (g.pipeline_occluder) {
            vk.vkDestroyPipeline(vk.device, g.pipeline_occluder, nullptr);
        }
        if (g.render_pass) {
            vk.vkDestroyRenderPass(vk.device, g.render_pass, nullptr);
        }
        if (g.sampler) {
            vk.vkDestroySampler(vk.device, g.sampler, nullptr);
        }
        if (g.descriptor_pool) {
            vk.vkDestroyDescriptorPool(vk.device, g.descriptor_pool, nullptr);
        }
        if (g.pipeline_layout) {
            vk.vkDestroyPipelineLayout(vk.device, g.pipeline_layout, nullptr);
        }
        if (g.set_layout) {
            vk.vkDestroyDescriptorSetLayout(vk.device, g.set_layout, nullptr);
        }
        if (g.queries) {
            vk.vkDestroyQueryPool(vk.device, g.queries, nullptr);
        }
        for (VkFence fence : {g.fence, g.upload_fence}) {
            if (fence) {
                vk.vkDestroyFence(vk.device, fence, nullptr);
            }
        }
        if (g.command_pool) {
            vk.vkDestroyCommandPool(vk.device, g.command_pool, nullptr);
        }
    }
    gpu.reset();
}

void ControllerPass::Shutdown() {
    if (loader.joinable()) {
        loader.join();
    }
    DestroySwapchain();
    ready = false;
}

} // namespace PSXR::VR::Vis
