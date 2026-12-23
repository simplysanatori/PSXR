// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: LayerIntake's GPU pass (fill_hidden.comp) against Azahar's CPU FillHidden
// (Mailbox::FillHidden, diorama_layers.h) on the same stacks: every byte of every layer the same,
// and the alpha copy the router reads the same as the CPU stack's alpha. Needs a Vulkan device
// (the desktop's GPU, or lavapipe); none: skipped (exit 0, says so).
//
// The stacks are as a game leaves them: random runs of opaque pixels per layer, each layer empty
// where a nearer one is opaque, a HUD (never filled) and a sprite layer (filled only where nothing
// behind it is: PSXR's, FillSprites below), the core's depths 0 back .. 1 front.

// The loader's own functions here (vr/xr_includes.h asks for none): first.
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
#include <chrono>
#include <thread>
#include <vector>

#include "common/diorama_layers.h"
#include "vr/stereo/immersive_resolution.h"
#include "vr/diorama/layer_intake.h"

namespace {

using namespace PSXR::VR;

int g_failed = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                   \
            g_failed++;                                                                            \
        }                                                                                          \
    } while (0)

struct Device {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;

    bool Make() {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &app;
        if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) {
            return false;
        }
        uint32_t n = 0;
        vkEnumeratePhysicalDevices(instance, &n, nullptr);
        if (n == 0) {
            return false;
        }
        std::vector<VkPhysicalDevice> gpus(n);
        vkEnumeratePhysicalDevices(instance, &n, gpus.data());
        gpu = gpus[0];
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu, &props);
        std::printf("GPU: %s\n", props.deviceName);
        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qf(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qn, qf.data());
        for (uint32_t i = 0; i < qn; i++) {
            if ((qf[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
                (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) {
                family = i;
                break;
            }
        }
        const float prio = 1.0f;
        VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        q.queueFamilyIndex = family;
        q.queueCount = 1;
        q.pQueuePriorities = &prio;
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &q;
        if (vkCreateDevice(gpu, &dci, nullptr, &device) != VK_SUCCESS) {
            return false;
        }
        vkGetDeviceQueue(device, family, 0, &queue);
        return true;
    }
    ~Device() {
        if (device) {
            vkDestroyDevice(device, nullptr);
        }
        if (instance) {
            vkDestroyInstance(instance, nullptr);
        }
    }
};

uint32_t MemType(VkPhysicalDevice gpu, uint32_t bits, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties p{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &p);
    for (uint32_t i = 0; i < p.memoryTypeCount; i++) {
        if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & flags) == flags) {
            return i;
        }
    }
    return 0;
}

struct Buffer {
    VkDevice device = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    Buffer(const Device& d, VkDeviceSize size) : device(d.device) {
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = size;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        vkCreateBuffer(device, &bci, nullptr, &buffer);
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, buffer, &req);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = MemType(d.gpu, req.memoryTypeBits,
                                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        vkAllocateMemory(device, &mai, nullptr, &memory);
        vkBindBufferMemory(device, buffer, memory, 0);
        vkMapMemory(device, memory, 0, size, 0, &mapped);
    }
    ~Buffer() {
        vkDestroyBuffer(device, buffer, nullptr);
        vkFreeMemory(device, memory, nullptr);
    }
};

/// Records `fn` into a one-off command buffer, submits and waits.
template <typename F>
void Run(const Device& d, F&& fn) {
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.queueFamilyIndex = d.family;
    VkCommandPool pool = VK_NULL_HANDLE;
    vkCreateCommandPool(d.device, &cpi, nullptr, &pool);
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = pool;
    ca.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(d.device, &ca, &cmd);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    vkBeginCommandBuffer(cmd, &bi);
    fn(cmd);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkQueueSubmit(d.queue, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(d.queue);
    vkDestroyCommandPool(d.device, pool, nullptr);
}

VkImageMemoryBarrier Barrier(VkImage image, uint32_t layers, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
    return b;
}

/// One random stack as a game leaves it. `depths`: the core's (0 back .. 1 front).
struct Stack {
    uint32_t w, h, count;
    std::vector<std::vector<uint32_t>> layers;
    std::vector<float> depths;
    std::vector<bool> hud, sprite;
};

Stack MakeStack(std::mt19937& rng, uint32_t w, uint32_t h) {
    Stack s{w, h, 5, {}, {0.0f, 0.3f, 0.6f, 0.65f, 1.0f}, {false, false, false, false, true},
            {false, false, false, true, false}};
    std::vector<std::vector<uint32_t>> full(s.count, std::vector<uint32_t>(std::size_t{w} * h, 0));
    for (uint32_t i = 0; i < s.count; i++) {
        for (uint32_t y = 0; y < h; y++) {
            uint32_t x = 0;
            while (x < w) {
                const uint32_t run = 1 + rng() % (i == 0 ? 40 : 14);
                const bool on = i == 0 || (rng() % 3) == 0;
                // Alphas around the threshold too (0x7F, 0x80), and 0 or 255 mostly.
                const uint32_t alpha_pick = rng() % 10;
                const uint32_t a = alpha_pick == 0 ? 0x7F : alpha_pick == 1 ? 0x80 : 0xFF;
                for (uint32_t k = 0; k < run && x < w; k++, x++) {
                    if (on) {
                        full[i][std::size_t{y} * w + x] = (a << 24) | (rng() & 0xFFFFFFu);
                    }
                }
            }
        }
    }
    s.layers = full;
    // Each pixel belongs to its top layer (any alpha above 0 counts as there).
    for (std::size_t p = 0; p < std::size_t{w} * h; p++) {
        int top = -1;
        for (int i = static_cast<int>(s.count) - 1; i >= 0; i--) {
            if (full[static_cast<std::size_t>(i)][p] >> 24) {
                top = i;
                break;
            }
        }
        for (uint32_t i = 0; i < s.count; i++) {
            if (static_cast<int>(i) != top) {
                s.layers[i][p] = 0;
            }
        }
    }
    return s;
}

// PSXR's own rule on top: an empty, covered pixel of a sprite layer takes the layer's nearest colour
// where no layer behind has one within reach. Returns how many it filled.
std::size_t FillSprites(const Stack& st, Common::Diorama::OwnedStack& cpu) {
    const int reach = static_cast<int>(Diorama::LayerIntake::kFillReach);
    const auto opaque = [](uint32_t c) { return (c >> 24) >= 0x80; };
    const auto nearest = [&](uint32_t layer, uint32_t x, uint32_t y) -> uint32_t {
        for (int d = 0; d <= reach; d++) {
            for (const int at : {static_cast<int>(x) - d, static_cast<int>(x) + d}) {
                if (at >= 0 && at < static_cast<int>(st.w)) {
                    const uint32_t c = st.layers[layer][std::size_t{y} * st.w + at];
                    if (opaque(c)) {
                        return c;
                    }
                }
            }
        }
        return 0;
    };
    std::size_t filled = 0;
    for (uint32_t i = 0; i < st.count; i++) {
        for (uint32_t y = 0; y < st.h && st.sprite[i] && !st.hud[i]; y++) {
            for (uint32_t x = 0; x < st.w; x++) {
                const std::size_t p = std::size_t{y} * st.w + x;
                if ((st.layers[i][p] >> 24) != 0) {
                    continue;
                }
                bool covered = false, behind = false;
                for (uint32_t j = 0; j < st.count; j++) {
                    covered |= st.depths[j] > st.depths[i] && opaque(st.layers[j][p]);
                    behind |= st.depths[j] < st.depths[i] && !st.hud[j] && nearest(j, x, y) != 0;
                }
                const uint32_t c = covered && !behind ? nearest(i, x, y) : 0;
                if (c != 0) {
                    cpu.layers[i].pixels[p] = c | 0xFF000000u;
                    filled++;
                }
            }
        }
    }
    return filled;
}

bool Compare(const Device& d, Diorama::LayerIntake& intake, const Stack& st, uint64_t serial,
             VkImage src, uint32_t factor) {
    // The CPU reference: Azahar's FillHidden on the same pixels (its depth: 0 at the screen).
    Common::Diorama::OwnedStack cpu{};
    cpu.width = st.w;
    cpu.height = st.h;
    cpu.count = st.count;
    for (uint32_t i = 0; i < st.count; i++) {
        cpu.layers[i].pixels = st.layers[i];
        cpu.layers[i].depth_norm = 1.0f - st.depths[i];
        cpu.layers[i].is_hud = st.hud[i];
        cpu.layers[i].is_sprite = st.sprite[i];
    }
    Common::Diorama::Mailbox::FillHidden(cpu);
    const std::size_t sprite_filled = FillSprites(st, cpu);

    CoreLayers in;
    in.image = src;
    in.format = VK_FORMAT_R8G8B8A8_SRGB;
    in.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    in.width = st.w * factor; // drawn at an Internal Resolution of `factor`
    in.height = st.h * factor;
    in.count = st.count;
    for (uint32_t i = 0; i < st.count; i++) {
        in.layers[i].id = i;
        in.layers[i].depth_norm = st.depths[i];
        in.layers[i].hud = st.hud[i];
        in.layers[i].sprite = st.sprite[i];
    }
    in.serial = serial;
    CHECK(intake.Submit(in));
    { // The XR thread shows these layers once their pass is done, and not after Forget (the core's
      // game turned 3D: Castlevania's prologue kept its title card on the Frame).
        Diorama::LayerIntake::View v;
        bool shown = false;
        for (int i = 0; i < 2000 && !(shown = intake.Acquire(&v)); i++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(shown);
        intake.Forget();
        CHECK(!intake.Acquire(&v));
    }
    intake.CoreStopped(); // waits for the pass (and lets go of the core's view)
    const Diorama::LayerIntake::Stats stats = intake.TakeStats();
    CHECK(stats.width == st.w && stats.height == st.h); // the array is the art's size
    CHECK(stats.factor == factor && stats.scale == 1);
    const VkImage out = intake.NewestImage();
    CHECK(out != VK_NULL_HANDLE);
    const VkDeviceSize plane = VkDeviceSize{st.w} * st.h * 4;
    Buffer back(d, plane * st.count);
    Run(d, [&](VkCommandBuffer cmd) {
        VkImageMemoryBarrier b = Barrier(out, CoreLayers::kMaxLayers,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        VkBufferImageCopy c{};
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, st.count};
        c.imageExtent = {st.w, st.h, 1};
        vkCmdCopyImageToBuffer(cmd, out, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.buffer, 1, &c);
        b = Barrier(out, CoreLayers::kMaxLayers, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    });
    const auto* gpu = static_cast<const uint32_t*>(back.mapped);
    std::size_t diffs = 0, filled = 0;
    for (uint32_t i = 0; i < st.count; i++) {
        for (std::size_t p = 0; p < std::size_t{st.w} * st.h; p++) {
            const uint32_t g = gpu[i * (plane / 4) + p];
            const uint32_t c = cpu.layers[i].pixels[p];
            // An empty pixel's colour is the core's own (alpha 0): only alpha must match there.
            const bool same = (c >> 24) == 0 ? (g >> 24) == 0 : g == c;
            if (!same && diffs++ < 5) {
                std::printf("layer %u pixel %zu: GPU %08x, CPU %08x\n", i, p, g, c);
            }
            filled += st.layers[i][p] >> 24 == 0 && (c >> 24) != 0;
        }
    }
    std::printf("%ux%u drawn at %ux, %u layers: %zu pixels filled by FillHidden, %zu differ; the "
                "pass took %.3f ms\n",
                st.w, st.h, factor, st.count, filled, diffs, stats.gpu_avg_ms);
    CHECK(diffs == 0);
    CHECK(filled > 0);
    CHECK(sprite_filled > 0);
    return diffs == 0;
}

} // namespace

int main() {
    Device d;
    if (!d.Make()) {
        std::printf("fill_hidden_gpu_test: no Vulkan device, skipped\n");
        return 0;
    }
    Diorama::Vk vk;
    if (!vk.Load(vkGetInstanceProcAddr, d.instance, d.gpu, d.device, d.family, d.queue)) {
        std::printf("fill_hidden_gpu_test: functions missing\n");
        return 1;
    }
    QueueLock lock;
    Diorama::LayerIntake intake;
    if (!intake.Init(vk, &lock)) {
        std::printf("fill_hidden_gpu_test: LayerIntake::Init failed\n");
        return 1;
    }
    std::mt19937 rng(20261209);
    uint64_t serial = 0;
    struct Case {
        uint32_t w, h, factor;
        bool detail;
        uint32_t spare = 0; ///< the core's image is this much larger, with an older picture's rest there
    };
    for (const auto& [art_w, art_h, factor, detail, spare] :
         {Case{97, 13, 1, false}, Case{320, 240, 1, false}, Case{640, 31, 1, false},
          Case{320, 224, 4, false}, Case{320, 240, 3, false},
          Case{256, 224, 1, false, 64}, Case{250, 220, 2, false, 6}, Case{320, 224, 4, true}}) {
        const Stack art = MakeStack(rng, art_w, art_h);
        const uint32_t w = art_w * factor, h = art_h * factor;
        Stack st = art; // as the core draws it: each of the art's pixels a block
        g_drawn_scale = factor;
        for (uint32_t i = 0; i < st.count && factor > 1; i++) {
            st.layers[i].resize(std::size_t{w} * h);
            for (std::size_t p = 0; p < st.layers[i].size(); p++) {
                st.layers[i][p] = art.layers[i][p / w / factor * art_w + p % w / factor];
            }
        }
        if (detail) { // something finer: a hundred blocks of the backdrop with a corner of their own
            for (uint32_t b = 0; b < 100; b++) {
                st.layers[0][std::size_t{b * factor} * w + b * factor] = 0xFF000000u | b;
                st.layers[0][std::size_t{b * factor} * w + b * factor + 1] = 0xFFFFFFFFu;
                st.layers[0][std::size_t{b * factor} * w + b * factor + factor - 1] = 0xFFFFFFFFu;
            }
        }
        // The core's image: an sRGB 2D array, sampled.
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_SRGB;
        ici.extent = {w + spare, h + spare, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = st.count;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        VkImage src = VK_NULL_HANDLE;
        vkCreateImage(d.device, &ici, nullptr, &src);
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(d.device, src, &req);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = MemType(d.gpu, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkDeviceMemory mem = VK_NULL_HANDLE;
        vkAllocateMemory(d.device, &mai, nullptr, &mem);
        vkBindImageMemory(d.device, src, mem, 0);
        const uint32_t full_w = w + spare, full_h = h + spare;
        const VkDeviceSize plane = VkDeviceSize{full_w} * full_h * 4;
        {
            Buffer up(d, plane * st.count);
            for (uint32_t i = 0; i < st.count; i++) {
                auto* to = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(up.mapped) + plane * i);
                std::fill_n(to, plane / 4, 0xFF0000FFu); // opaque red past the picture
                for (uint32_t y = 0; y < h; y++) {
                    std::memcpy(to + std::size_t{y} * full_w, st.layers[i].data() + std::size_t{y} * w,
                                std::size_t{w} * 4);
                }
            }
            Run(d, [&](VkCommandBuffer cmd) {
                VkImageMemoryBarrier b = Barrier(src, st.count, VK_IMAGE_LAYOUT_UNDEFINED,
                                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                     VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                                     1, &b);
                VkBufferImageCopy c{};
                c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, st.count};
                c.imageExtent = {full_w, full_h, 1};
                vkCmdCopyBufferToImage(cmd, up.buffer, src, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                       &c);
                b = Barrier(src, st.count, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                     VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                                     1, &b);
            });
        }
        if (!detail) {
            Compare(d, intake, art, ++serial, src, factor);
        } else {
            CoreLayers in;
            in.image = src;
            in.format = VK_FORMAT_R8G8B8A8_SRGB;
            in.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            in.width = w;
            in.height = h;
            in.count = st.count;
            const auto pass = [&] {
                CHECK(intake.Submit(in));
                intake.CoreStopped(); // waits for it
                return intake.TakeStats();
            };
            CHECK(pass().scale == 1); // not known yet
            const Diorama::LayerIntake::Stats full = pass();
            CHECK(full.scale == factor && full.detail >= 90);
            intake.SetEyePixels(700); // the screen on the Frame: 2x is as much as it shows
            const Diorama::LayerIntake::Stats eyes = pass();
            CHECK(eyes.scale == 2);
            std::printf("detail: %u blocks; %ux of %ux, %.3f ms; %ux with a screen of 700 eye "
                        "pixels, %.3f ms\n",
                        full.detail, full.scale, factor, full.gpu_avg_ms, eyes.scale, eyes.gpu_avg_ms);
        }
        vkDestroyImage(d.device, src, nullptr);
        vkFreeMemory(d.device, mem, nullptr);
    }
    intake.Shutdown();
    std::printf("fill_hidden_gpu_test: %s\n", g_failed ? "FAIL" : "PASS");
    return g_failed ? 1 : 0;
}
