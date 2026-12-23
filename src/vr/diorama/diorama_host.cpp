// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/diorama/diorama_host.h"
#include "vr/eye_size.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "common/layer_depth.h"
#include "vr/diorama/diorama_settings.h"
#include "vr/dynamic_res.h"
#include "vr/log.h"
#include "vr/test_gpu.h"
#include "vr/xr_loader.h"

namespace PSXR::VR::Diorama {
namespace {

using Mat = std::array<float, 16>; // column-major, as GLSL's mat4

Mat Multiply(const Mat& a, const Mat& b) {
    Mat r{};
    for (int c = 0; c < 4; c++) {
        for (int row = 0; row < 4; row++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++) {
                s += a[k * 4 + row] * b[c * 4 + k];
            }
            r[c * 4 + row] = s;
        }
    }
    return r;
}

/// The pose as a matrix (rotation, then translation).
Mat FromPose(const XrPosef& p) {
    const float x = p.orientation.x, y = p.orientation.y, z = p.orientation.z,
                w = p.orientation.w;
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
    m[12] = p.position.x;
    m[13] = p.position.y;
    m[14] = p.position.z;
    m[15] = 1.0f;
    return m;
}

/// The inverse of a rigid pose matrix (the view matrix of an eye).
Mat InvertRigid(const Mat& m) {
    Mat r{};
    for (int c = 0; c < 3; c++) {
        for (int row = 0; row < 3; row++) {
            r[c * 4 + row] = m[row * 4 + c];
        }
    }
    for (int row = 0; row < 3; row++) {
        r[12 + row] = -(r[row] * m[12] + r[4 + row] * m[13] + r[8 + row] * m[14]);
    }
    r[15] = 1.0f;
    return r;
}

/// OpenGL-style projection (clip z -w..w, y up): Azahar's diorama.vert flips y and maps z itself.
Mat ProjectionFov(const XrFovf& fov, float n, float f) {
    const float l = std::tan(fov.angleLeft), r = std::tan(fov.angleRight);
    const float u = std::tan(fov.angleUp), d = std::tan(fov.angleDown);
    const float w = r - l, h = u - d;
    Mat m{};
    m[0] = 2.0f / w;
    m[5] = 2.0f / h;
    m[8] = (r + l) / w;
    m[9] = (u + d) / h;
    m[10] = -(f + n) / (f - n);
    m[11] = -1.0f;
    m[14] = -(2.0f * f * n) / (f - n);
    return m;
}

const char* ResultText(XrResult r) {
    static thread_local char text[32];
    std::snprintf(text, sizeof(text), "XrResult %d", static_cast<int>(r));
    return text;
}

} // namespace

DioramaHost::~DioramaHost() {
    Shutdown();
}

bool DioramaHost::Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
                       VkDevice device, uint32_t queue_family, VkQueue queue,
                       QueueLock* queue_lock_, SettingsStore* settings_) {
    queue_lock = queue_lock_;
    settings = settings_;
    if (!vk.Load(gipa, instance, gpu, device, queue_family, queue) ||
        !intake.Init(vk, queue_lock, gipa)) {
        VR_LOG_ERROR("diorama: not available");
        return false;
    }
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = queue_family;
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ca.commandBufferCount = 1;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vk.vkCreateCommandPool(device, &cpi, nullptr, &command_pool) != VK_SUCCESS) {
        return false;
    }
    ca.commandPool = command_pool;
    if (vk.vkAllocateCommandBuffers(device, &ca, &cmd) != VK_SUCCESS ||
        vk.vkCreateFence(device, &fi, nullptr, &fence) != VK_SUCCESS) {
        return false;
    }
    if (vk.timestamp_ns > 0.0f) {
        VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        q.queryType = VK_QUERY_TYPE_TIMESTAMP;
        q.queryCount = 2;
        vk.vkCreateQueryPool(device, &q, nullptr, &queries);
    }
    // The depth format: D32 where the GPU has it as an attachment, else D16.
    for (VkFormat f : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
        VkFormatProperties props{};
        vk.vkGetPhysicalDeviceFormatProperties(gpu, f, &props);
        if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            depth_format = f;
            break;
        }
    }
    const char* full = std::getenv("PSXR_DIORAMA_FULL");
    whole = full && full[0] == '1';
    ready = depth_format != VK_FORMAT_UNDEFINED;
    return ready;
}

void DioramaHost::Shutdown() {
    if (!vk.device) {
        return;
    }
    if (fence) {
        vk.vkWaitForFences(vk.device, 1, &fence, VK_TRUE, UINT64_MAX);
    }
    DestroySwapchain();
    renderer.Destroy();
    if (render_pass) {
        vk.vkDestroyRenderPass(vk.device, render_pass, nullptr);
        render_pass = VK_NULL_HANDLE;
    }
    intake.Shutdown();
    if (queries) {
        vk.vkDestroyQueryPool(vk.device, queries, nullptr);
    }
    if (fence) {
        vk.vkDestroyFence(vk.device, fence, nullptr);
    }
    if (command_pool) {
        vk.vkDestroyCommandPool(vk.device, command_pool, nullptr);
    }
    queries = VK_NULL_HANDLE;
    fence = VK_NULL_HANDLE;
    command_pool = VK_NULL_HANDLE;
    cmd = VK_NULL_HANDLE;
    ready = false;
    vk.device = VK_NULL_HANDLE;
}

bool DioramaHost::SubmitLayers(const CoreLayers& layers, const std::string& game) {
    if (!ready) {
        return false;
    }
    const bool ok = intake.Submit(layers, settings ? ReadLayerShader(*settings, game) : LayerShaderParams{});
    if (ok && !logged_first.exchange(true)) {
        VR_LOG_INFO("diorama: first layers, %u of %ux%u", layers.count, layers.width,
                    layers.height);
    }
    return ok;
}

void DioramaHost::CoreStopped() {
    if (ready) {
        intake.CoreStopped();
    }
    logged_first = false;
}

bool DioramaHost::Active(const std::string& game, float* aspect) {
    if (!ready || !settings || !LayersShown(ReadConfig(*settings, game))) {
        Hide();
        return false;
    }
    // Only while the core sends layers: when its game turns 3D (or it says nothing) the screen
    // shows the game, and the last layers are forgotten so they never come back. On the Frame
    // they stayed in front of Castlevania from its prologue on, through Restart, until Close
    // Game (the owner's test 2026-12-17).
    if (CurrentCoreState() != CoreLayersState::Is2D) {
        intake.Forget();
        Hide();
        return false;
    }
    if (!intake.Peek(aspect)) {
        Hide(); // a new game's first layers are still on the way
        return false;
    }
    return true;
}

void DioramaHost::Hide() {
    have_picture = false;
    stale = in_flight;
    drawn_from = {};
}

bool DioramaHost::Same(const Inputs& a, const Inputs& b) {
    const auto& c = a.cfg;
    const auto& d = b.cfg;
    const auto pose = [](const XrPosef& p) {
        return std::array<float, 7>{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w,
                                    p.position.x,    p.position.y,    p.position.z};
    };
    bool same = a.serial == b.serial && a.generation == b.generation && a.crop_m == b.crop_m &&
                pose(a.place.pose) == pose(b.place.pose) && a.place.size.width == b.place.size.width &&
                a.place.size.height == b.place.size.height &&
                a.place.curve_radius == b.place.curve_radius && c.style == d.style &&
                c.volume == d.volume && c.shadow_mode == d.shadow_mode &&
                c.debug_tint == d.debug_tint && c.depth_level == d.depth_level &&
                c.invert_depth == d.invert_depth && c.see_through_sky == d.see_through_sky &&
                c.color_correction == d.color_correction && c.shader_id == d.shader_id &&
                c.shader_strength == d.shader_strength && c.slice_count == d.slice_count &&
                c.slice_thickness_m == d.slice_thickness_m &&
                c.relief_strength_m == d.relief_strength_m;
    for (std::size_t i = 0; i < Common::Diorama::kMaxLayers; i++) {
        // By Role's biases glide: a step of a thousandth of the depth doesn't show.
        same = same && std::abs(c.layer_depth_bias[i] - d.layer_depth_bias[i]) < 0.001f;
    }
    for (std::size_t e = 0; e < 2; e++) {
        same = same && a.shift[e].stretch == b.shift[e].stretch && a.shift[e].shift_m == b.shift[e].shift_m;
    }
    return same;
}

void DioramaHost::Finish(int64_t wait_ns) {
    if (!in_flight) {
        return;
    }
    const int64_t until = TestGpu::NowNs() + wait_ns;
    if (vk.vkWaitForFences(vk.device, 1, &fence, VK_TRUE, static_cast<uint64_t>(wait_ns)) != VK_SUCCESS) {
        return;
    }
    while (!TestGpu::Done(test_done_ns)) {
        if (TestGpu::NowNs() >= until) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    in_flight = false;
    intake.Hold(-1);
    if (queries) {
        uint64_t t[2] = {};
        if (vk.vkGetQueryPoolResults(vk.device, queries, 0, 2, sizeof(t), t, sizeof(uint64_t),
                                     VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
            t[1] >= t[0]) {
            draw_ms = static_cast<double>(t[1] - t[0]) * vk.timestamp_ns / 1e6;
            DynamicRes::NotePassGpu(draw_ms);
            s_gpu_sum += draw_ms;
            s_gpu_max = std::max(s_gpu_max, draw_ms);
            s_gpu_count++;
        }
    }
    // Azahar's rule: an image goes to the runtime only once its GPU work finished.
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    queue_lock->With([&] { return Xr().xrReleaseSwapchainImage(swapchain, &ri); });
    shown = drawing;
    have_picture = !stale;
    stale = false;
}

const XrCompositionLayerBaseHeader* DioramaHost::Shown(XrSpace space) {
    if (!have_picture) {
        return nullptr;
    }
    for (std::size_t e = 0; e < 2; e++) {
        const XrView& eye = shown.eyes[e];
        const EyeRect& r = shown.rect[e];
        const auto fov = RectFov({eye.fov.angleLeft, eye.fov.angleRight, eye.fov.angleUp, eye.fov.angleDown},
                                 r, eye_w, eye_h);
        XrCompositionLayerProjectionView& pv = proj_views[e];
        pv = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
        pv.pose = eye.pose;
        pv.fov = {fov[0], fov[1], fov[2], fov[3]};
        pv.subImage.swapchain = swapchain;
        pv.subImage.imageRect = {{static_cast<int32_t>(shown.at[e]), 0},
                                 {static_cast<int32_t>(r.width), static_cast<int32_t>(r.height)}};
        pv.subImage.imageArrayIndex = 0;
    }
    layer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    // Premultiplied, clear round the layers: what is behind (the Background) shows there.
    layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    layer.space = space;
    layer.viewCount = 2;
    layer.views = proj_views.data();
    shown_serial = shown.serial;
    return reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer);
}

bool DioramaHost::EnsureTargets(VkFormat format) {
    if (render_pass && color_format == format) {
        return true;
    }
    VkAttachmentDescription att[2]{};
    att[0].format = format;
    att[0].samples = VK_SAMPLE_COUNT_1_BIT;
    att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; // as OpenXR hands them out
    att[1] = att[0];
    att[1].format = depth_format;
    att[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &color_ref;
    sub.pDepthStencilAttachment = &depth_ref;
    VkSubpassDependency deps[2]{};
    // The layers written by LayerIntake's pass (an earlier submission) before the draws read them,
    // and the attachments' last use before this pass.
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    deps[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    // The colour written before the runtime reads it (Frame lesson: the pass-end barrier in the
    // render pass's external dependency).
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = 0;
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = 2;
    rp.pAttachments = att;
    rp.subpassCount = 1;
    rp.pSubpasses = &sub;
    rp.dependencyCount = 2;
    rp.pDependencies = deps;
    if (vk.vkCreateRenderPass(vk.device, &rp, nullptr, &render_pass) != VK_SUCCESS) {
        return false;
    }
    color_format = format;
    if (!renderer.Init(vk, render_pass, VK_SAMPLE_COUNT_1_BIT)) {
        VR_LOG_ERROR("diorama: the renderer's pipelines failed");
        return false;
    }
    bound_generation.fill(0);
    return true;
}

bool DioramaHost::EnsureSwapchain(XrSession session, XrSystemId system, XrInstance instance,
                                  VkFormat format) {
    if (swapchain) {
        return true;
    }
    auto& xr = Xr();
    uint32_t count = 0;
    xr.xrEnumerateViewConfigurationViews(instance, system,
                                         XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &count,
                                         nullptr);
    std::vector<XrViewConfigurationView> cv(count, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    xr.xrEnumerateViewConfigurationViews(instance, system,
                                         XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, count, &count,
                                         cv.data());
    if (count < 2) {
        return false;
    }
    // PSXR display: the runtime's recommended eye (was at most 2048), both eyes side by side
    // within the GPU's image limit (eye_size.h: 1728 wide each on the Frame's Turnip).
    const EyeSize eye = EyeFor(cv[0].recommendedImageRectWidth, cv[0].recommendedImageRectHeight,
                               cv[0].maxImageRectWidth, cv[0].maxImageRectHeight, 2);
    eye_w = eye.width;
    eye_h = eye.height;
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    ci.format = format;
    ci.sampleCount = 1;
    ci.width = eye_w * 2; // both eyes side by side (xrmock takes no array swapchains)
    ci.height = eye_h;
    ci.faceCount = 1;
    ci.arraySize = 1;
    ci.mipCount = 1;
    XrResult r = queue_lock->With([&] { return xr.xrCreateSwapchain(session, &ci, &swapchain); });
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("diorama: xrCreateSwapchain %ux%u: %s", ci.width, ci.height, ResultText(r));
        swapchain = XR_NULL_HANDLE;
        return false;
    }
    uint32_t n = 0;
    xr.xrEnumerateSwapchainImages(swapchain, 0, &n, nullptr);
    std::vector<XrSwapchainImageVulkan2KHR> imgs(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    xr.xrEnumerateSwapchainImages(swapchain, n, &n,
                                  reinterpret_cast<XrSwapchainImageBaseHeader*>(imgs.data()));
    if (!EnsureTargets(format)) {
        return false;
    }
    // The depth image, as big as the swapchain.
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = depth_format;
    ici.extent = {eye_w * 2, eye_h, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vk.vkCreateImage(vk.device, &ici, nullptr, &depth) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vk.vkGetImageMemoryRequirements(vk.device, depth, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk.FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vk.vkAllocateMemory(vk.device, &mai, nullptr, &depth_memory) != VK_SUCCESS) {
        return false;
    }
    vk.vkBindImageMemory(vk.device, depth, depth_memory, 0);
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.image = depth;
    vci.format = depth_format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    if (vk.vkCreateImageView(vk.device, &vci, nullptr, &depth_view) != VK_SUCCESS) {
        return false;
    }
    for (const auto& img : imgs) {
        images.push_back(img.image);
        vci.image = img.image;
        vci.format = format;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView view = VK_NULL_HANDLE;
        vk.vkCreateImageView(vk.device, &vci, nullptr, &view);
        views.push_back(view);
        const VkImageView atts[2] = {view, depth_view};
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = render_pass;
        fb.attachmentCount = 2;
        fb.pAttachments = atts;
        fb.width = eye_w * 2;
        fb.height = eye_h;
        fb.layers = 1;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        vk.vkCreateFramebuffer(vk.device, &fb, nullptr, &framebuffer);
        framebuffers.push_back(framebuffer);
    }
    VR_LOG_INFO("diorama: projection swapchain %ux%u (two eyes of %ux%u), %u images, depth %s",
                eye_w * 2, eye_h, eye_w, eye_h, n,
                depth_format == VK_FORMAT_D32_SFLOAT ? "D32" : "D16");
    return true;
}

void DioramaHost::FreeTargets() {
    for (VkFramebuffer f : framebuffers) {
        vk.vkDestroyFramebuffer(vk.device, f, nullptr);
    }
    for (VkImageView v : views) {
        vk.vkDestroyImageView(vk.device, v, nullptr);
    }
    framebuffers.clear();
    views.clear();
    images.clear();
    if (depth_view) {
        vk.vkDestroyImageView(vk.device, depth_view, nullptr);
    }
    if (depth) {
        vk.vkDestroyImage(vk.device, depth, nullptr);
    }
    if (depth_memory) {
        vk.vkFreeMemory(vk.device, depth_memory, nullptr);
    }
    depth_view = VK_NULL_HANDLE;
    depth = VK_NULL_HANDLE;
    depth_memory = VK_NULL_HANDLE;
}

void DioramaHost::DestroySwapchain() {
    if (!vk.device) {
        return;
    }
    if (fence) {
        vk.vkWaitForFences(vk.device, 1, &fence, VK_TRUE, UINT64_MAX);
    }
    in_flight = have_picture = stale = false; // an image not released yet goes with the swapchain
    drawn_from = {};
    if (vk.device && ready) {
        intake.Hold(-1);
    }
    FreeTargets();
    if (swapchain) {
        queue_lock->With([&] { return Xr().xrDestroySwapchain(swapchain); });
        swapchain = XR_NULL_HANDLE;
    }
    swapchain_failed = false;
}

const XrCompositionLayerBaseHeader* DioramaHost::Frame(XrSession session, XrSystemId system,
                                                       XrInstance instance, XrSpace space,
                                                       XrTime time, XrDuration period,
                                                       VkFormat format,
                                                       const ScreenPlace& place,
                                                       const std::string& game, bool may_create) {
    if (!ready || !settings) {
        return nullptr;
    }
    const auto cpu_start = std::chrono::steady_clock::now();
    s_frames++;
    struct Cpu { // whichever way out
        std::chrono::steady_clock::time_point start;
        double& sum;
        ~Cpu() {
            sum += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        }
    } cpu{cpu_start, s_cpu_sum};
    Finish(0);
    if (in_flight) {
        s_busy++;
        return Shown(space);
    }
    Common::Diorama::Config cfg = ReadConfig(*settings, game);
    if (!LayersShown(cfg)) {
        router.Reset();
        return nullptr;
    }
    LayerIntake::View view;
    if (!intake.Acquire(&view) || !view.stack || !view.stack->Valid()) {
        return nullptr;
    }
    if (!swapchain) {
        if (!may_create || swapchain_failed) {
            return nullptr;
        }
        if (!EnsureSwapchain(session, system, instance, format)) {
            swapchain_failed = true; // not again this session
            DestroySwapchain();
            swapchain_failed = true;
            return nullptr;
        }
    }
    if (bound_generation[view.slot] != view.generation) {
        // No draw is on the GPU here (Finish).
        renderer.BindLayers(view.slot, view.srgb_view, view.styled_view);
        bound_generation[view.slot] = view.generation;
    }
    if (!view.styled_view) {
        cfg.shader_id = 0; // not drawn (yet): the layers as they are
    }

    // Azahar: By Role's biases added to the layers' own (by layer id).
    const auto router_start = std::chrono::steady_clock::now();
    const bool diorama = cfg.style == Common::Diorama::StereoStyle::Diorama3D;
    if (diorama && cfg.auto_depth != Common::Diorama::AutoDepthMode::Off) {
        const Common::Diorama::OwnedStack& st = *view.stack;
        if (router_serial != st.serial) {
            // The router's tracks are by index: a stack by layer id keeps a layer on its track
            // when another one is missing (in Azahar the index is the id).
            router_stack.width = st.width;
            router_stack.height = st.height;
            router_stack.serial = st.serial;
            router_stack.count = 0;
            for (auto& l : router_stack.layers) {
                l.pixels.clear();
                l.depth_norm = -1.0f; // a gap: never the surface a sprite stands on
                l.is_backdrop = l.is_hud = l.is_sprite = false;
            }
            for (uint32_t i = 0; i < st.count; i++) {
                const auto& l = st.layers[i];
                router_stack.layers[l.layer_id] = l;
                router_stack.count = std::max<uint32_t>(router_stack.count, l.layer_id + 1u);
            }
            router_serial = st.serial;
        }
        const auto auto_bias = router.Update(router_stack, cfg.auto_depth);
        router_used = true;
        last_bias = auto_bias;
        for (std::size_t i = 0; i < Common::Diorama::kMaxLayers; ++i) {
            cfg.layer_depth_bias[i] =
                std::clamp(cfg.layer_depth_bias[i] + auto_bias[i], -0.5f, 0.5f);
        }
    } else {
        router.Reset();
        router_serial = 0;
    }
    const double router_ms = std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() - router_start)
                                 .count();

    auto& xr = Xr();
    XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    // A draw that isn't done within this refresh shows in the next one.
    const bool quick = late == 0 && draw_ms < static_cast<double>(kQuickWaitNs) / 1e6;
    li.displayTime = quick ? time : time + period;
    li.space = space;
    XrViewState vs{XR_TYPE_VIEW_STATE};
    std::array<XrView, 2> eyes{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
    uint32_t located = 0;
    if (XR_FAILED(xr.xrLocateViews(session, &li, &vs, 2, &located, eyes.data())) || located < 2 ||
        !(vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
        return nullptr;
    }

    // Azahar's IPD: the eyes' distance, 45..85 mm, else 64 mm.
    const float dx = eyes[1].pose.position.x - eyes[0].pose.position.x;
    const float dy = eyes[1].pose.position.y - eyes[0].pose.position.y;
    const float dz = eyes[1].pose.position.z - eyes[0].pose.position.z;
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    const float ipd = d >= 0.045f && d <= 0.085f ? d : 0.064f;
    // From the head (the eyes' middle) to the screen.
    const float hx = place.pose.position.x - 0.5f * (eyes[0].pose.position.x + eyes[1].pose.position.x);
    const float hy = place.pose.position.y - 0.5f * (eyes[0].pose.position.y + eyes[1].pose.position.y);
    const float hz = place.pose.position.z - 0.5f * (eyes[0].pose.position.z + eyes[1].pose.position.z);
    const float dist = std::max(0.2f, std::sqrt(hx * hx + hy * hy + hz * hz));
    const Mat model = FromPose(place.pose);

    // PSXR: 3D Style Stereo Screen, Azahar's layer shift (layer_depth.h, as gba_eyes.cpp does it
    // in the core) done here: every layer on the screen, moved sideways for each eye by its depth
    // (the HUD, at depth 0, not at all; Invert Depth: the other way), split between the eyes as
    // Dominant Eye says, never farther apart than the eyes (MaxShift). Flat, no shadows (Azahar's
    // Stereo Screen has neither). Edge Fill: Black leaves the strip a moved layer leaves at the
    // screen's edge empty, Stretch repeats the layer's edge column there, Crop trims both eyes'
    // pictures by the most any eye's layer moves, on both sides (Azahar's EdgeShift).
    std::array<Vis::LayerShift, 2> shift{};
    Common::Diorama::Config draw_cfg = cfg;
    float crop_m = 0.0f; // each side of the screen, both eyes
    if (diorama) {
        intake.SetFillReach(LayerIntake::kFillReach); // Azahar's
    } else {
        const StereoScreenRows rows = ReadStereoScreen(*settings, game);
        const auto dominant = static_cast<Common::LayerDepth::DominantEye>(rows.dominant_eye);
        const Common::Diorama::OwnedStack& st = *view.stack;
        // GBA's steps: the farthest of its four priorities is 3 steps back.
        constexpr float kFarthestStep = 3.0f;
        const float width_px = static_cast<float>(std::max<uint32_t>(st.width, 1));
        const float max_shift = Common::LayerDepth::MaxShift(ipd, place.size.width);
        const float per_step = std::min(static_cast<float>(cfg.depth_level),
                                        max_shift * width_px / kFarthestStep);
        for (uint32_t i = 0; i < st.count && i < Common::Diorama::kMaxLayers; i++) {
            const auto& l = st.layers[i];
            const float d = std::clamp(l.depth_norm + cfg.layer_depth_bias[l.layer_id], 0.0f, 1.0f);
            float px = per_step * d * kFarthestStep;
            if (cfg.invert_depth) {
                px = -px; // LayerDepth::Directed
            }
            const float metres = px / width_px * place.size.width;
            // LayerDepth::EyeShift: the disparity (right - left) is the whole shift either way.
            switch (dominant) {
            case Common::LayerDepth::DominantEye::Left:
                shift[0].shift_m[i] = 0.0f;
                shift[1].shift_m[i] = metres;
                break;
            case Common::LayerDepth::DominantEye::Right:
                shift[0].shift_m[i] = -metres;
                shift[1].shift_m[i] = 0.0f;
                break;
            case Common::LayerDepth::DominantEye::Balanced:
                shift[0].shift_m[i] = -0.5f * metres;
                shift[1].shift_m[i] = 0.5f * metres;
                break;
            }
            for (const auto& eye : shift) {
                crop_m = std::max(crop_m, std::abs(eye.shift_m[i]));
            }
        }
        // FillHidden must reach as far as one eye sees past a layer's edge: the most any layer
        // moves for one eye, in console pixels.
        float most_px = 0.0f;
        for (const auto& eye : shift) {
            for (const float m : eye.shift_m) {
                most_px = std::max(most_px, std::abs(m) / place.size.width * width_px);
            }
        }
        intake.SetFillReach(static_cast<uint32_t>(std::ceil(most_px)) + 1);
        const bool stretch = rows.edge_fill ==
                             static_cast<uint32_t>(Common::LayerDepth::EdgeMode::Stretch);
        shift[0].stretch = shift[1].stretch = stretch;
        if (rows.edge_fill != static_cast<uint32_t>(Common::LayerDepth::EdgeMode::Crop)) {
            crop_m = 0.0f;
        }
        draw_cfg.depth_level = 0; // every layer on the screen
        draw_cfg.volume = Common::Diorama::VolumeMode::Flat;
        draw_cfg.shadow_mode = 0;
    }

    // How wide the screen is in an eye image: the layers need no more detail than that.
    const float eye_span = std::tan(eyes[0].fov.angleRight) - std::tan(eyes[0].fov.angleLeft);
    if (eye_span > 0.1f) {
        intake.SetEyePixels(static_cast<uint32_t>(static_cast<float>(eye_w) * place.size.width /
                                                  (dist * eye_span)));
    }

    // Nothing new since the last picture: the runtime turns it with the head, and moves this
    // small aren't seen (a quarter of a millimetre is a tenth of a pixel on the Frame).
    const Inputs from{view.stack->serial, view.generation, place, draw_cfg, shift, crop_m};
    if (have_picture && Same(from, drawn_from)) {
        constexpr float kStillM = 0.00025f, kStillRad = 0.002f;
        bool still = true;
        for (std::size_t e = 0; e < 2; e++) {
            const XrPosef &a = eyes[e].pose, &b = shown.eyes[e].pose;
            const float mx = a.position.x - b.position.x, my = a.position.y - b.position.y,
                        mz = a.position.z - b.position.z;
            const float dot = a.orientation.x * b.orientation.x + a.orientation.y * b.orientation.y +
                              a.orientation.z * b.orientation.z + a.orientation.w * b.orientation.w;
            const float half = std::sqrt(std::max(0.0f, 1.0f - dot * dot)); // sin of half the angle
            still = still && mx * mx + my * my + mz * mz < kStillM * kStillM && 2.0f * half < kStillRad;
        }
        if (still) {
            s_same++;
            return Shown(space);
        }
    }

    uint32_t index = 0;
    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(queue_lock->With([&] { return xr.xrAcquireSwapchainImage(swapchain, &ai, &index); }))) {
        return Shown(space);
    }
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = 100'000'000; // 100 ms
    if (XR_FAILED(xr.xrWaitSwapchainImage(swapchain, &wi))) {
        return nullptr; // acquired, not waited: the runtime takes it back with the session
    }

    // Each eye's part of the image the layers cover, side by side in the swapchain's.
    drawing = {};
    drawing.eyes = eyes;
    drawing.serial = view.stack->serial;
    std::array<Mat, 2> mvps{};
    {
        const float span = Common::Diorama::ComputeSpanMeters(draw_cfg.depth_level, place.size.width,
                                                              dist, ipd);
        float z_far = 0.0f, z_near = 0.0f;
        for (uint32_t i = 0; i < view.stack->count && i < Common::Diorama::kMaxLayers; i++) {
            const float z = Common::Diorama::LayerZOffsetMeters(view.stack->layers[i], draw_cfg, span);
            z_far = std::min(z_far, z);
            z_near = std::max(z_near, z);
        }
        // Slices and walls go back up to 0.055 m, Bas-Relief and Stereo Screen's steps come
        // forward up to 0.012 m (DioramaRenderer::Record).
        z_far -= 0.055f;
        z_near += 0.012f;
        for (std::size_t e = 0; e < 2; e++) {
            mvps[e] = Multiply(Multiply(ProjectionFov(eyes[e].fov, 0.05f, 100.0f),
                                        InvertRigid(FromPose(eyes[e].pose))),
                               model);
            drawing.rect[e] = whole ? EyeRect{0, 0, eye_w, eye_h}
                                    : CoveredRect(mvps[e], place.size.width, place.size.height,
                                                  place.curve_radius, dist, z_far, z_near, eye_w, eye_h);
        }
        drawing.at = {0, drawing.rect[0].width};
    }
    const uint32_t area_w = drawing.rect[0].width + drawing.rect[1].width;
    const uint32_t area_h = std::max(drawing.rect[0].height, drawing.rect[1].height);

    vk.vkResetFences(vk.device, 1, &fence);
    vk.vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.vkBeginCommandBuffer(cmd, &bi);
    if (queries) {
        vk.vkCmdResetQueryPool(cmd, queries, 0, 2);
    }
    VkClearValue clears[2]{};
    clears[0].color = {{0.0f, 0.0f, 0.0f, 0.0f}};
    clears[1].depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo rbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rbi.renderPass = render_pass;
    rbi.framebuffer = framebuffers[index];
    rbi.renderArea = {{0, 0}, {area_w, area_h}};
    rbi.clearValueCount = 2;
    rbi.pClearValues = clears;
    if (queries) {
        // Before the pass, once what is ahead of it on the queue is done: a tiler (the Frame's)
        // runs the subpass's commands per tile, so inside it this read 0.01 ms.
        vk.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, 0);
    }
    vk.vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    for (int e = 0; e < 2; e++) {
        const EyeRect& part = drawing.rect[static_cast<std::size_t>(e)];
        const auto at_x = static_cast<int32_t>(drawing.at[static_cast<std::size_t>(e)]);
        const int32_t move_x = at_x - static_cast<int32_t>(part.x), move_y = -static_cast<int32_t>(part.y);
        const VkViewport vp{static_cast<float>(move_x), static_cast<float>(move_y),
                            static_cast<float>(eye_w), static_cast<float>(eye_h), 0.0f, 1.0f};
        const Mat& mvp = mvps[static_cast<std::size_t>(e)];
        VkRect2D sc{{at_x, 0}, {part.width, part.height}};
        if (!diorama && place.size.width > 2.0f * crop_m) {
            // Stereo Screen: each eye's picture is the screen's frame (Azahar's are the game's
            // picture, as wide as ever: a layer moved out past its edge is cut there), Edge Fill
            // Crop's window narrower. Its corners on the screen, in this eye's pixels.
            const float u = 1.0f - 2.0f * crop_m / place.size.width;
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
            for (const float cu : {-u, u}) {
                for (const float cv : {-1.0f, 1.0f}) {
                    const auto p = Common::Diorama::CurvedDioramaPoint(
                        cu, cv, place.size.width, place.size.height, place.curve_radius, 0.0f);
                    const float cx = mvp[0] * p[0] + mvp[4] * p[1] + mvp[8] * p[2] + mvp[12];
                    const float cy = mvp[1] * p[0] + mvp[5] * p[1] + mvp[9] * p[2] + mvp[13];
                    const float cw = mvp[3] * p[0] + mvp[7] * p[1] + mvp[11] * p[2] + mvp[15];
                    if (cw <= 0.0f) {
                        continue;
                    }
                    const float px = (cx / cw * 0.5f + 0.5f) * static_cast<float>(eye_w);
                    const float py = (-cy / cw * 0.5f + 0.5f) * static_cast<float>(eye_h);
                    x0 = std::min(x0, px);
                    x1 = std::max(x1, px);
                    y0 = std::min(y0, py);
                    y1 = std::max(y1, py);
                }
            }
            const auto clampi = [](float v, uint32_t hi) {
                return static_cast<int32_t>(std::clamp(v, 0.0f, static_cast<float>(hi)));
            };
            const auto px0 = static_cast<int32_t>(part.x), py0 = static_cast<int32_t>(part.y);
            const int32_t l = std::max(clampi(std::floor(x0), eye_w), px0);
            const int32_t r = std::min(clampi(std::ceil(x1), eye_w), px0 + static_cast<int32_t>(part.width));
            const int32_t t = std::max(clampi(std::floor(y0), eye_h), py0);
            const int32_t b = std::min(clampi(std::ceil(y1), eye_h), py0 + static_cast<int32_t>(part.height));
            if (r > l && b > t) {
                sc = {{move_x + l, move_y + t},
                      {static_cast<uint32_t>(r - l), static_cast<uint32_t>(b - t)}};
            }
        }
        vk.vkCmdSetViewport(cmd, 0, 1, &vp);
        vk.vkCmdSetScissor(cmd, 0, 1, &sc);
        renderer.Record(cmd, mvp, place.size.width, place.size.height, place.curve_radius, dist,
                        ipd, e, *view.stack, draw_cfg, view.slot, view.tex_scale,
                        diorama ? nullptr : &shift[static_cast<std::size_t>(e)]);
    }
    vk.vkCmdEndRenderPass(cmd);
    if (queries) {
        vk.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, 1);
    }
    vk.vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    const VkResult sr = queue_lock->With([&] { return vk.vkQueueSubmit(vk.queue, 1, &si, fence); });
    if (sr != VK_SUCCESS) {
        VR_LOG_ERROR("diorama: draw submit failed: %d", static_cast<int>(sr));
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        queue_lock->With([&] { return xr.xrReleaseSwapchainImage(swapchain, &ri); });
        have_picture = false; // its image may be the one just given back
        return nullptr;
    }
    in_flight = true;
    stale = false;
    drawn_from = from;
    intake.Hold(static_cast<int>(view.slot));
    test_done_ns = TestGpu::Queue(TestGpu::Work::Draw, uint64_t{area_w} * area_h);
    s_draws++;
    s_pixels += uint64_t{area_w} * area_h;
    s_router_sum += router_ms;
    if (quick) {
        // A GPU with time to spare (PC VR) finishes it for this refresh.
        Finish(kQuickWaitNs);
        if (in_flight) {
            late = 30;
        }
    } else if (late > 0) {
        late--;
    }
    return Shown(space);
}

void DioramaHost::LogSecond(double seconds) {
    if (!ready) {
        return;
    }
    const LayerIntake::Stats st = intake.TakeStats();
    if (st.passes == 0 && s_frames == 0) {
        return;
    }
    if (router_used && router_stack.count > 0) {
        // By Role's view of the layers (by id): role and the bias it adds.
        static constexpr const char* kRoles[] = {"default", "HUD", "sprite", "scene"};
        std::string line;
        for (uint32_t id = 0; id < router_stack.count && id < Common::Diorama::kMaxLayers; id++) {
            if (router_stack.layers[id].pixels.empty()) {
                continue;
            }
            const auto role = static_cast<std::size_t>(router.RoleOf(id));
            char part[64];
            std::snprintf(part, sizeof(part), " %u:%s %+.2f", id, role < 4 ? kRoles[role] : "?",
                          last_bias[id]);
            line += part;
        }
        VR_LOG_INFO("diorama: By Role%s", line.c_str());
    }
    router_used = false;
    VR_LOG_INFO("diorama: %.1fs: %u layer passes (GPU %.3f ms avg, %.3f max; CPU %.3f ms), "
                "%u draws (GPU %.3f ms avg, %.3f max for both eyes; XR thread %.3f ms, router "
                "%.3f ms)",
                seconds, st.passes, st.gpu_avg_ms, st.gpu_max_ms, st.cpu_avg_ms, s_draws,
                s_gpu_count ? s_gpu_sum / s_gpu_count : 0.0, s_gpu_max,
                s_frames ? s_cpu_sum / s_frames : 0.0, s_draws ? s_router_sum / s_draws : 0.0);
    VR_LOG_INFO("diorama: layers at %ux%u (%ux of the picture's %ux, %u blocks with detail), %u "
                "pictures left out; draws of %.2f Mpx, %u refreshes without one: %u nothing moved, "
                "%u the GPU still at the last",
                st.width, st.height, st.scale, st.factor, st.detail, st.left_out,
                s_draws ? static_cast<double>(s_pixels) / s_draws / 1e6 : 0.0, s_same + s_busy, s_same,
                s_busy);
    intake.shader.LogSecond(seconds);
    s_draws = s_frames = s_same = s_busy = 0;
    s_pixels = 0;
    s_gpu_sum = s_gpu_max = s_cpu_sum = s_router_sum = 0;
    s_gpu_count = 0;
}

} // namespace PSXR::VR::Diorama
