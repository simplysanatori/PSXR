// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: a synthetic 2D "game" as a libretro core, to prove the Diorama without the real
// cores' layer split. It does what a core must (WAVE2-CONTRACT.md "Layers"):
//   - declares psxr_layers (disabled|enabled) and psxrtest_has_3d, which it sets to false with
//     RETRO_ENVIRONMENT_SET_VARIABLE when the game loads (a 2D game);
//   - draws its frame into a Vulkan image on the host's device and presents it (set_image);
//   - while psxr_layers = enabled, hands the same frame split into six layers, back to front, in one
//     2D array image (RGBA8 sRGB, alpha 0 where a layer is empty), with RETRO_ENVIRONMENT_PSXR_SET_LAYERS
//     after set_image: 0 backdrop (sky, BACKDROP), 1 far plane (hills), 2 near plane (ground and
//     platforms), 3 sprites (a walker on the ground, one on a platform; SPRITE, the near plane's depth
//     plus a lift), 4 foreground (bushes at the bottom), 5 HUD (score blocks and hearts; HUD).
// As a game leaves it, a pixel belongs to its top layer only: every layer is empty (alpha 0) where a
// nearer one is opaque, so the eyes see "black slits" past a near layer's edge without FillHidden.
//
// Options: psxrtest_scale 1|2 (internal resolution: 320x240 or 640x480), psxrtest_still
// false|true (the walker stands still, for repeatable dumps), psxrtest_layers 6|5 (5: no
// foreground).

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

#include "libretro.h"
#include "libretro_vulkan.h"
#include "vr/libretro/psxr_libretro_vr.h"

#define EXPORT extern "C" __attribute__((visibility("default")))

namespace {

constexpr unsigned kW = 320, kH = 240, kLayers = 6;

retro_environment_t env_cb;
retro_video_refresh_t video_cb;
retro_input_poll_t poll_cb;
retro_log_printf_t log_cb;
retro_hw_render_callback hw{};
const retro_hw_render_interface_vulkan* vulkan = nullptr;

struct Fns {
    PFN_vkCreateImage CreateImage;
    PFN_vkDestroyImage DestroyImage;
    PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements;
    PFN_vkAllocateMemory AllocateMemory;
    PFN_vkFreeMemory FreeMemory;
    PFN_vkBindImageMemory BindImageMemory;
    PFN_vkCreateImageView CreateImageView;
    PFN_vkDestroyImageView DestroyImageView;
    PFN_vkCreateBuffer CreateBuffer;
    PFN_vkDestroyBuffer DestroyBuffer;
    PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements;
    PFN_vkBindBufferMemory BindBufferMemory;
    PFN_vkMapMemory MapMemory;
    PFN_vkCreateCommandPool CreateCommandPool;
    PFN_vkDestroyCommandPool DestroyCommandPool;
    PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
    PFN_vkBeginCommandBuffer BeginCommandBuffer;
    PFN_vkEndCommandBuffer EndCommandBuffer;
    PFN_vkResetCommandBuffer ResetCommandBuffer;
    PFN_vkCmdPipelineBarrier CmdPipelineBarrier;
    PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage;
    PFN_vkCreateFence CreateFence;
    PFN_vkDestroyFence DestroyFence;
    PFN_vkWaitForFences WaitForFences;
    PFN_vkResetFences ResetFences;
    PFN_vkQueueSubmit QueueSubmit;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties;
} vk{};

struct Gpu {
    VkImage color = VK_NULL_HANDLE, layers = VK_NULL_HANDLE;
    VkDeviceMemory color_mem = VK_NULL_HANDLE, layers_mem = VK_NULL_HANDLE;
    VkImageView color_view = VK_NULL_HANDLE, layers_view = VK_NULL_HANDLE;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    uint8_t* mapped = nullptr;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    unsigned w = 0, h = 0;
    bool first = true;
} gpu;

unsigned scale = 1;
bool layers_on = false;
bool layers_refused = false;
bool still = false;
unsigned layer_count = kLayers;
unsigned frame = 0;
unsigned long long serial = 0;

void Log(const char* fmt, ...) {
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (log_cb) {
        log_cb(RETRO_LOG_INFO, "[diorama-test] %s\n", text);
    }
}

uint32_t MemType(uint32_t bits, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties p{};
    vk.GetPhysicalDeviceMemoryProperties(vulkan->gpu, &p);
    for (uint32_t i = 0; i < p.memoryTypeCount; i++) {
        if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & flags) == flags) {
            return i;
        }
    }
    return 0;
}

bool MakeImage(unsigned w, unsigned h, unsigned layers, VkImage* image, VkDeviceMemory* mem,
               VkImageView* view) {
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_SRGB;
    ici.extent = {w, h, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = layers;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vk.CreateImage(vulkan->device, &ici, nullptr, image) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vk.GetImageMemoryRequirements(vulkan->device, *image, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = MemType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vk.AllocateMemory(vulkan->device, &mai, nullptr, mem) != VK_SUCCESS) {
        return false;
    }
    vk.BindImageMemory(vulkan->device, *image, *mem, 0);
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = *image;
    vci.viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    vci.format = ici.format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
    return vk.CreateImageView(vulkan->device, &vci, nullptr, view) == VK_SUCCESS;
}

void FreeGpu() {
    if (!vulkan || !vk.DestroyImage) {
        gpu = Gpu{};
        return;
    }
    const VkDevice d = vulkan->device;
    if (gpu.fence) {
        vk.WaitForFences(d, 1, &gpu.fence, VK_TRUE, UINT64_MAX);
        vk.DestroyFence(d, gpu.fence, nullptr);
    }
    if (gpu.pool) {
        vk.DestroyCommandPool(d, gpu.pool, nullptr);
    }
    for (VkImageView v : {gpu.color_view, gpu.layers_view}) {
        if (v) {
            vk.DestroyImageView(d, v, nullptr);
        }
    }
    for (VkImage i : {gpu.color, gpu.layers}) {
        if (i) {
            vk.DestroyImage(d, i, nullptr);
        }
    }
    if (gpu.staging) {
        vk.DestroyBuffer(d, gpu.staging, nullptr);
    }
    for (VkDeviceMemory m : {gpu.color_mem, gpu.layers_mem, gpu.staging_mem}) {
        if (m) {
            vk.FreeMemory(d, m, nullptr);
        }
    }
    gpu = Gpu{};
}

bool MakeGpu(unsigned w, unsigned h) {
    FreeGpu();
    const VkDevice d = vulkan->device;
    gpu.w = w;
    gpu.h = h;
    if (!MakeImage(w, h, 1, &gpu.color, &gpu.color_mem, &gpu.color_view) ||
        !MakeImage(w, h, kLayers, &gpu.layers, &gpu.layers_mem, &gpu.layers_view)) {
        return false;
    }
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = VkDeviceSize{w} * h * 4 * (kLayers + 1);
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    vk.CreateBuffer(d, &bci, nullptr, &gpu.staging);
    VkMemoryRequirements req{};
    vk.GetBufferMemoryRequirements(d, gpu.staging, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = MemType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    vk.AllocateMemory(d, &mai, nullptr, &gpu.staging_mem);
    vk.BindBufferMemory(d, gpu.staging, gpu.staging_mem, 0);
    vk.MapMemory(d, gpu.staging_mem, 0, bci.size, 0, reinterpret_cast<void**>(&gpu.mapped));
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = vulkan->queue_index;
    vk.CreateCommandPool(d, &cpi, nullptr, &gpu.pool);
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = gpu.pool;
    ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ca.commandBufferCount = 1;
    vk.AllocateCommandBuffers(d, &ca, &gpu.cmd);
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    vk.CreateFence(d, &fi, nullptr, &gpu.fence);
    gpu.first = true;
    Log("images %ux%u, %u layers", w, h, kLayers);
    return true;
}

// ---- The scene, in console pixels (320x240), drawn at `scale` ----

uint32_t Rgba(int r, int g, int b) {
    return 0xFF000000u | (uint32_t(b) << 16) | (uint32_t(g) << 8) | uint32_t(r);
}

/// What each layer has at console pixel (x, y); alpha 0: nothing.
uint32_t Backdrop(int x, int y) {
    const int dx = x - 250, dy = y - 50;
    if (dx * dx + dy * dy < 22 * 22) {
        return Rgba(255, 220, 90); // the sun
    }
    const int t = y * 255 / kH;
    return Rgba(60 + t / 3, 110 + t / 4, 230 - t / 4);
}

uint32_t FarPlane(int x, int y) {
    const float hill = 130.0f + 28.0f * std::sin(x * 0.045f) + 14.0f * std::sin(x * 0.13f + 1.0f);
    if (y < hill) {
        return 0;
    }
    // Stripes so each eye's shift shows.
    return ((x / 6 + y / 6) & 1) ? Rgba(70, 120, 90) : Rgba(55, 100, 75);
}

uint32_t Brick(int x, int y, int r, int g, int b) {
    const int row = y / 8;
    const int bx = (x + (row & 1) * 8) % 16;
    if (y % 8 == 0 || bx == 0) {
        return Rgba(r / 2, g / 2, b / 2); // mortar
    }
    return Rgba(r, g, b);
}

uint32_t NearPlane(int x, int y) {
    if (y >= 200) {
        return Brick(x, y, 180, 100, 60); // the ground
    }
    if (y >= 150 && y < 166 && x >= 40 && x < 136) {
        return Brick(x, y, 150, 150, 170); // a platform
    }
    if (y >= 110 && y < 126 && x >= 200 && x < 280) {
        return Brick(x, y, 150, 150, 170);
    }
    return 0;
}

uint32_t Walker(int x, int y, int left, int top) {
    const int u = x - left, v = y - top;
    if (u < 0 || v < 0 || u >= 20 || v >= 32) {
        return 0;
    }
    if (v < 10) {
        return (u >= 4 && u < 16) ? Rgba(250, 210, 170) : 0; // head
    }
    if (v < 24) {
        return Rgba(220, 40, 40); // body
    }
    return (u < 8 || u >= 12) ? Rgba(40, 40, 160) : 0; // legs
}

uint32_t Sprites(int x, int y) {
    const int walk = still ? 0 : static_cast<int>(frame % 240);
    const int left = 20 + (walk < 120 ? walk : 240 - walk) * 2;
    if (uint32_t c = Walker(x, y, left, 200 - 32)) {
        return c; // on the ground
    }
    return Walker(x, y, 230, 110 - 32); // on the right platform
}

uint32_t Foreground(int x, int y) {
    // Bushes along the bottom, over the ground.
    const int cx = ((x + 20) / 60) * 60 + 10, cy = 240;
    const int dx = x - cx, dy = y - cy;
    if (dx * dx + dy * dy < 18 * 18) {
        return ((x / 3 + y / 3) & 1) ? Rgba(30, 150, 40) : Rgba(20, 120, 30);
    }
    return 0;
}

uint32_t Hud(int x, int y) {
    // "SCORE" as five blocks and a bar of digits, top left; three hearts, top right.
    if (y >= 8 && y < 18) {
        for (int i = 0; i < 5; i++) {
            if (x >= 8 + i * 12 && x < 18 + i * 12) {
                return Rgba(255, 255, 255);
            }
        }
        if (x >= 74 && x < 130 && ((x - 74) % 8) < 6) {
            return Rgba(255, 230, 0);
        }
    }
    for (int i = 0; i < 3; i++) {
        const int cx = 270 + i * 16, cy = 14;
        const int dx = x - cx, dy = y - cy;
        if (dx * dx + dy * dy < 36) {
            return Rgba(240, 40, 80);
        }
    }
    return 0;
}

/// Fills the staging buffer: kLayers layers (each empty where a nearer one is opaque), then the
/// frame as the console shows it.
void DrawFrame() {
    const unsigned w = gpu.w, h = gpu.h;
    uint32_t* out = reinterpret_cast<uint32_t*>(gpu.mapped);
    const size_t plane = size_t{w} * h;
    for (unsigned py = 0; py < h; py++) {
        const int y = static_cast<int>(py / scale);
        for (unsigned px = 0; px < w; px++) {
            const int x = static_cast<int>(px / scale);
            uint32_t c[kLayers] = {Backdrop(x, y), FarPlane(x, y), NearPlane(x, y), Sprites(x, y),
                                   layer_count > 5 ? Foreground(x, y) : 0u, Hud(x, y)};
            int top = 0;
            for (int i = kLayers - 1; i >= 0; i--) {
                if (c[i] >> 24) {
                    top = i;
                    break;
                }
            }
            const size_t at = size_t{py} * w + px;
            // Array layer of each layer: without the foreground the HUD moves down to 4.
            for (unsigned i = 0, plane_index = 0; i < kLayers; i++) {
                if (layer_count == 5 && i == 4) {
                    continue;
                }
                out[plane_index++ * plane + at] = static_cast<int>(i) == top ? c[i] : 0u;
            }
            out[kLayers * plane + at] = c[top];
        }
    }
}

void Upload() {
    const VkDevice d = vulkan->device;
    vk.WaitForFences(d, 1, &gpu.fence, VK_TRUE, UINT64_MAX);
    vk.ResetFences(d, 1, &gpu.fence);
    vk.ResetCommandBuffer(gpu.cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.BeginCommandBuffer(gpu.cmd, &bi);
    VkImageMemoryBarrier b[2]{};
    for (int i = 0; i < 2; i++) {
        b[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b[i].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b[i].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b[i].oldLayout = gpu.first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b[i].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b[i].srcQueueFamilyIndex = b[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    }
    b[0].image = gpu.layers;
    b[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, kLayers};
    b[1].image = gpu.color;
    b[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    // The host's reads of the last frame (any stage) before these writes.
    vk.CmdPipelineBarrier(gpu.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          0, 0, nullptr, 0, nullptr, 2, b);
    const VkDeviceSize plane = VkDeviceSize{gpu.w} * gpu.h * 4;
    VkBufferImageCopy copies[kLayers]{};
    for (unsigned i = 0; i < kLayers; i++) {
        copies[i].bufferOffset = plane * i;
        copies[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, i, 1};
        copies[i].imageExtent = {gpu.w, gpu.h, 1};
    }
    vk.CmdCopyBufferToImage(gpu.cmd, gpu.staging, gpu.layers, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            kLayers, copies);
    VkBufferImageCopy color{};
    color.bufferOffset = plane * kLayers;
    color.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    color.imageExtent = {gpu.w, gpu.h, 1};
    vk.CmdCopyBufferToImage(gpu.cmd, gpu.staging, gpu.color, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                            &color);
    for (int i = 0; i < 2; i++) {
        b[i].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b[i].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b[i].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    vk.CmdPipelineBarrier(gpu.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                          0, 0, nullptr, 0, nullptr, 2, b);
    vk.EndCommandBuffer(gpu.cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &gpu.cmd;
    vulkan->lock_queue(vulkan->handle);
    vk.QueueSubmit(vulkan->queue, 1, &si, gpu.fence);
    vulkan->unlock_queue(vulkan->handle);
    gpu.first = false;
}

void ReadOptions() {
    retro_variable v{"psxr_layers", nullptr};
    const bool on = env_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &v) && v.value && !std::strcmp(v.value, "enabled");
    if (on != layers_on) {
        Log("psxr_layers %s", on ? "enabled" : "disabled");
    }
    layers_on = on;
    v = {"psxrtest_scale", nullptr};
    scale = env_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &v) && v.value && v.value[0] == '2' ? 2 : 1;
    v = {"psxrtest_still", nullptr};
    still = env_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &v) && v.value && !std::strcmp(v.value, "true");
    v = {"psxrtest_layers", nullptr};
    layer_count = env_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &v) && v.value && v.value[0] == '5' ? 5 : kLayers;
}

void ContextReset() {
    if (!env_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, &vulkan) || !vulkan ||
        vulkan->interface_type != RETRO_HW_RENDER_INTERFACE_VULKAN) {
        Log("no Vulkan interface");
        vulkan = nullptr;
        return;
    }
    const auto gdpa = vulkan->get_device_proc_addr;
    const VkDevice d = vulkan->device;
#define DEV(name) vk.name = reinterpret_cast<PFN_vk##name>(gdpa(d, "vk" #name))
    DEV(CreateImage);
    DEV(DestroyImage);
    DEV(GetImageMemoryRequirements);
    DEV(AllocateMemory);
    DEV(FreeMemory);
    DEV(BindImageMemory);
    DEV(CreateImageView);
    DEV(DestroyImageView);
    DEV(CreateBuffer);
    DEV(DestroyBuffer);
    DEV(GetBufferMemoryRequirements);
    DEV(BindBufferMemory);
    DEV(MapMemory);
    DEV(CreateCommandPool);
    DEV(DestroyCommandPool);
    DEV(AllocateCommandBuffers);
    DEV(BeginCommandBuffer);
    DEV(EndCommandBuffer);
    DEV(ResetCommandBuffer);
    DEV(CmdPipelineBarrier);
    DEV(CmdCopyBufferToImage);
    DEV(CreateFence);
    DEV(DestroyFence);
    DEV(WaitForFences);
    DEV(ResetFences);
    DEV(QueueSubmit);
#undef DEV
    vk.GetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        vulkan->get_instance_proc_addr(vulkan->instance, "vkGetPhysicalDeviceMemoryProperties"));
    ReadOptions();
    MakeGpu(kW * scale, kH * scale);
}

void ContextDestroy() {
    FreeGpu();
    vulkan = nullptr;
}

} // namespace

EXPORT void retro_set_environment(retro_environment_t cb) {
    env_cb = cb;
    static const retro_variable vars[] = {
        {"psxr_layers", "Diorama layers; disabled|enabled"},
        {"psxrtest_has_3d", "The game is 3D; true|false"}, // set to false at load (SET_VARIABLE)
        {"psxrtest_scale", "Internal resolution; 1|2"},
        {"psxrtest_still", "Walker stands still; false|true"},
        {"psxrtest_layers", "Layers; 6|5"},
        {nullptr, nullptr},
    };
    cb(RETRO_ENVIRONMENT_SET_VARIABLES, const_cast<retro_variable*>(vars));
    bool no_game = true;
    cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &no_game);
    retro_log_callback log{};
    if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log)) {
        log_cb = log.log;
    }
}
EXPORT void retro_set_video_refresh(retro_video_refresh_t cb) {
    video_cb = cb;
}
EXPORT void retro_set_audio_sample(retro_audio_sample_t) {}
EXPORT void retro_set_audio_sample_batch(retro_audio_sample_batch_t) {}
EXPORT void retro_set_input_poll(retro_input_poll_t cb) {
    poll_cb = cb;
}
EXPORT void retro_set_input_state(retro_input_state_t) {}
EXPORT void retro_init() {}
EXPORT void retro_deinit() {}
EXPORT unsigned retro_api_version() {
    return RETRO_API_VERSION;
}
EXPORT void retro_get_system_info(retro_system_info* info) {
    std::memset(info, 0, sizeof(*info));
    info->library_name = "PSXR Diorama Test";
    info->library_version = "1";
    info->valid_extensions = "";
    info->need_fullpath = true;
}
EXPORT void retro_get_system_av_info(retro_system_av_info* info) {
    std::memset(info, 0, sizeof(*info));
    info->geometry = {kW, kH, kW * 2, kH * 2, 4.0f / 3.0f};
    info->timing = {60.0, 44100.0};
}
EXPORT void retro_set_controller_port_device(unsigned, unsigned) {}
EXPORT void retro_reset() {
    frame = 0;
}
EXPORT bool retro_load_game(const retro_game_info*) {
    // The read-back (WAVE2-CONTRACT.md): this game is 2D.
    retro_variable has_3d{"psxrtest_has_3d", "false"};
    env_cb(RETRO_ENVIRONMENT_SET_VARIABLE, &has_3d);
    hw = {};
    hw.context_type = RETRO_HW_CONTEXT_VULKAN;
    hw.version_major = VK_API_VERSION_1_0;
    hw.context_reset = ContextReset;
    hw.context_destroy = ContextDestroy;
    return env_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw);
}
EXPORT bool retro_load_game_special(unsigned, const retro_game_info*, size_t) {
    return false;
}
EXPORT void retro_unload_game() {
    FreeGpu();
}
EXPORT unsigned retro_get_region() {
    return RETRO_REGION_NTSC;
}
EXPORT void retro_run() {
    if (poll_cb) {
        poll_cb();
    }
    bool updated = false;
    if (env_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
        ReadOptions();
    }
    if (!vulkan) {
        video_cb(nullptr, kW, kH, 0);
        return;
    }
    if (gpu.w != kW * scale) {
        vk.WaitForFences(vulkan->device, 1, &gpu.fence, VK_TRUE, UINT64_MAX);
        MakeGpu(kW * scale, kH * scale);
    }
    // The last frame's copies are done before the CPU writes the staging buffer again.
    vk.WaitForFences(vulkan->device, 1, &gpu.fence, VK_TRUE, UINT64_MAX);
    DrawFrame();
    Upload();
    frame++;

    retro_vulkan_image color{};
    color.image_view = gpu.color_view;
    color.image_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    color.create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    color.create_info.image = gpu.color;
    color.create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    color.create_info.format = VK_FORMAT_R8G8B8A8_SRGB;
    color.create_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vulkan->set_image(vulkan->handle, &color, 0, nullptr, VK_QUEUE_FAMILY_IGNORED);
    video_cb(RETRO_HW_FRAME_BUFFER_VALID, gpu.w, gpu.h, 0);

    if (layers_on && !layers_refused) {
        retro_vulkan_image image{};
        image.image_view = gpu.layers_view;
        image.image_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        image.create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        image.create_info.image = gpu.layers;
        image.create_info.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        image.create_info.format = VK_FORMAT_R8G8B8A8_SRGB;
        image.create_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, kLayers};
        // 0 back .. 1 front (the contract). The sprites stand on the near plane: its depth plus a
        // lift, so they are a little in front of it.
        static constexpr float kNear = 0.70f, kLift = 0.05f;
        // Five layers: the foreground's array layer stays empty and is left out (the HUD keeps
        // its id, 5: ids stay stable whichever layers there are).
        retro_psxr_layer layers[kLayers] = {
            {0, 0.0f, RETRO_PSXR_LAYER_BACKDROP},
            {1, 0.35f, 0},
            {2, kNear, 0},
            {3, kNear + kLift, RETRO_PSXR_LAYER_SPRITE},
            {4, 0.85f, 0},
            {5, 1.0f, RETRO_PSXR_LAYER_HUD},
        };
        retro_psxr_layers stack{};
        stack.version = 1;
        stack.image = &image;
        stack.count = layer_count;
        if (layer_count == 5) {
            layers[4] = layers[5]; // no foreground: the HUD is array layer 4, its id stays 5
        }
        stack.layers = layers;
        stack.serial = ++serial;
        if (!env_cb(RETRO_ENVIRONMENT_PSXR_SET_LAYERS, &stack)) {
            Log("the host takes no layers: not sent again");
            layers_refused = true;
        }
    }
}
EXPORT size_t retro_serialize_size() {
    return 0;
}
EXPORT bool retro_serialize(void*, size_t) {
    return false;
}
EXPORT bool retro_unserialize(const void*, size_t) {
    return false;
}
EXPORT void retro_cheat_reset() {}
EXPORT void retro_cheat_set(unsigned, bool, const char*) {}
EXPORT void* retro_get_memory_data(unsigned) {
    return nullptr;
}
EXPORT size_t retro_get_memory_size(unsigned) {
    return 0;
}
