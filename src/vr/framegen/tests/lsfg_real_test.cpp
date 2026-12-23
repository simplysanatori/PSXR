// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR frame gen, tests: the LSFG chain (lsfg_chain.c) with the player's own Lossless.dll, as the
// runner drives it, on two eyes of a made-up stereo scene. Skipped (exit 0) unless PSXR_LSFG_DLL
// names a Lossless.dll: nothing of Lossless Scaling is in the tree.
//
// The scene, per eye: a checker background and a bright square that moves 48 px right between two
// game frames; the right eye's square is 12 px left of the left eye's (its parallax). Checked, for
// 2x (one frame) and 4x (three frames): each generated frame has the square (real pixels, not left
// unwritten), between the two real positions in order; and the two eyes' generated squares keep
// the real frames' 12 px between them (both eyes interpolate alike). Plus the GPU time a generated
// frame takes (both eyes).
//
// With a second DLL in PSXR_LSFG_DLL_OLD everything runs with each, and the frames they make are
// compared: an older DLL's shaders are Lossless Scaling's own SPIR-V, a newer one's are translated
// (lsfg_dxbc.c). There is a busier scene for that, four game frames long.

#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <vulkan/vulkan.h>

#include "vr/framegen/lsfg/lsfg.h"

namespace {

int g_failed = 0;
int g_checks = 0;

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        g_checks++;                                                                       \
        if (!(cond)) {                                                                    \
            std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);          \
            g_failed++;                                                                   \
        }                                                                                 \
    } while (0)

constexpr uint32_t kW = 320, kH = 240, kSquare = 40, kX0 = 80, kMove = 48, kParallax = 12;

PFN_vkGetInstanceProcAddr gipa = nullptr;
VkInstance instance = VK_NULL_HANDLE;
VkDevice device = VK_NULL_HANDLE;
PFN_vkGetDeviceProcAddr gdpa = nullptr;

#define FN(name) auto name = reinterpret_cast<PFN_##name>(gdpa(device, #name))

/// `busy`: every pixel its own pattern, moving at three speeds, instead of the checker.
std::vector<uint8_t> Scene(int frame, int eye, bool busy = false) {
    std::vector<uint8_t> px(kW * kH * 4);
    const int sx = static_cast<int>(kX0) + frame * static_cast<int>(kMove) -
                   eye * static_cast<int>(kParallax);
    for (uint32_t y = 0; y < kH; y++) {
        for (uint32_t x = 0; x < kW; x++) {
            uint8_t v = ((x / 16 + y / 16) & 1) ? 70 : 40; // still checker
            const bool sq = static_cast<int>(x) >= sx && static_cast<int>(x) < sx + int(kSquare) &&
                            y >= 100 && y < 100 + kSquare;
            uint8_t* p = &px[(y * kW + x) * 4];
            p[0] = sq ? 250 : v;
            p[1] = sq ? 240 : v;
            p[2] = sq ? 40 : v;
            p[3] = 255;
            for (int c = 0; c < 3 && busy && !sq; c++) {
                const float at = float(x) + float(frame * (2 + 3 * c) - eye * 4 * c);
                p[c] = uint8_t(128 + 60 * std::sin(at * 0.13f + float(y) * 0.05f * float(c + 1)) +
                               50 * std::cos(at * 0.041f - float(y) * 0.17f));
            }
        }
    }
    return px;
}

/// The square's centre x (pixels with red over 200 and blue under 100), or -1.
double SquareX(const uint8_t* px) {
    double sum = 0;
    int n = 0;
    for (uint32_t y = 0; y < kH; y++) {
        for (uint32_t x = 0; x < kW; x++) {
            const uint8_t* p = &px[(y * kW + x) * 4];
            if (p[0] > 200 && p[2] < 100) {
                sum += x;
                n++;
            }
        }
    }
    return n > static_cast<int>(kSquare * kSquare / 3) ? sum / n + 0.5 : -1.0;
}

uint32_t MemType(VkPhysicalDeviceMemoryProperties& mp, uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) {
            return i;
        }
    }
    return UINT32_MAX;
}

} // namespace

int main() {
    const char* dll = std::getenv("PSXR_LSFG_DLL");
    if (!dll || !*dll) {
        std::printf("lsfg_real_test: skipped (PSXR_LSFG_DLL names no Lossless.dll)\n");
        return 0;
    }
    const char* old_dll = std::getenv("PSXR_LSFG_DLL_OLD");
    const int ndlls = old_dll && *old_dll ? 2 : 1;
    lsfg_modules all_mods[2]{};
    for (int i = 0; i < ndlls; i++) {
        const int lr = lsfg_dll_load(i ? old_dll : dll, &all_mods[i]);
        if (lr != LSFG_OK) {
            std::printf("lsfg_real_test: %s\n", lsfg_status_name(lr));
            return 1;
        }
    }
    void* lib = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!lib) {
        std::printf("lsfg_real_test: skipped (no libvulkan.so.1)\n");
        return 0;
    }
    gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
    auto create_instance =
        reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"));
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_2;
    const char* layers[] = {"VK_LAYER_KHRONOS_validation"};
    const bool validate = std::getenv("PSXR_TEST_VALIDATE") != nullptr;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledLayerCount = validate ? 1 : 0;
    ici.ppEnabledLayerNames = layers;
    if (create_instance(&ici, nullptr, &instance) != VK_SUCCESS) {
        std::printf("lsfg_real_test: no Vulkan instance%s\n", validate ? " (validation layer?)" : "");
        return 1;
    }
    auto enum_gpus = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
        gipa(instance, "vkEnumeratePhysicalDevices"));
    auto get_qf = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
        gipa(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
    auto get_mem = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        gipa(instance, "vkGetPhysicalDeviceMemoryProperties"));
    auto get_props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        gipa(instance, "vkGetPhysicalDeviceProperties"));
    auto create_device =
        reinterpret_cast<PFN_vkCreateDevice>(gipa(instance, "vkCreateDevice"));
    gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    uint32_t ngpu = 1;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    enum_gpus(instance, &ngpu, &gpu);
    uint32_t nq = 0;
    get_qf(gpu, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> qf(nq);
    get_qf(gpu, &nq, qf.data());
    uint32_t family = 0;
    while (family < nq && !(qf[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
        family++;
    }
    VkPhysicalDeviceMemoryProperties mp{};
    get_mem(gpu, &mp);
    VkPhysicalDeviceProperties props{};
    get_props(gpu, &props);
    std::printf("lsfg_real_test: %s, %d shaders from the DLL\n", props.deviceName, all_mods[0].n);

    // What lsfg_chain.c needs on (the runner's CheckDeviceCaps).
    VkPhysicalDeviceRobustness2FeaturesEXT rob{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
    rob.nullDescriptor = VK_TRUE;
    VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    v12.shaderFloat16 = VK_TRUE;
    v12.pNext = &rob;
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    f2.pNext = &v12;
    f2.features.shaderStorageImageExtendedFormats = VK_TRUE;
    f2.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    const char* exts[] = {"VK_EXT_robustness2"};
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &f2;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = exts;
    if (create_device(gpu, &dci, nullptr, &device) != VK_SUCCESS) {
        std::printf("lsfg_real_test: no device with LSFG's features\n");
        return 1;
    }
    FN(vkGetDeviceQueue);
    FN(vkCreateImage);
    FN(vkGetImageMemoryRequirements);
    FN(vkAllocateMemory);
    FN(vkBindImageMemory);
    FN(vkCreateImageView);
    FN(vkCreateBuffer);
    FN(vkGetBufferMemoryRequirements);
    FN(vkBindBufferMemory);
    FN(vkMapMemory);
    FN(vkCreateCommandPool);
    FN(vkAllocateCommandBuffers);
    FN(vkBeginCommandBuffer);
    FN(vkEndCommandBuffer);
    FN(vkQueueSubmit);
    FN(vkQueueWaitIdle);
    FN(vkCmdPipelineBarrier);
    FN(vkCmdCopyBufferToImage);
    FN(vkCmdCopyImageToBuffer);
    FN(vkCreateQueryPool);
    FN(vkCmdResetQueryPool);
    FN(vkCmdWriteTimestamp);
    FN(vkGetQueryPoolResults);
    FN(vkDeviceWaitIdle);
    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(device, family, 0, &queue);

    const auto make_image = [&](VkImageUsageFlags usage, VkImage* img, VkImageView* view) {
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = VK_FORMAT_R8G8B8A8_UNORM;
        ci.extent = {kW, kH, 1};
        ci.mipLevels = ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.usage = usage;
        vkCreateImage(device, &ci, nullptr, img);
        VkMemoryRequirements r{};
        vkGetImageMemoryRequirements(device, *img, &r);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = r.size;
        ai.memoryTypeIndex = MemType(mp, r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkDeviceMemory mem = VK_NULL_HANDLE;
        vkAllocateMemory(device, &ai, nullptr, &mem);
        vkBindImageMemory(device, *img, mem, 0);
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = *img;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = VK_FORMAT_R8G8B8A8_UNORM;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCreateImageView(device, &vci, nullptr, view);
    };
    const VkDeviceSize frame_bytes = kW * kH * 4;
    VkBuffer buf = VK_NULL_HANDLE;
    uint8_t* mapped = nullptr;
    {
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = frame_bytes * (2 + 2 * LSFG_MAX_GENERATIONS); // 2 inputs, then the outputs
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        vkCreateBuffer(device, &bci, nullptr, &buf);
        VkMemoryRequirements r{};
        vkGetBufferMemoryRequirements(device, buf, &r);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = r.size;
        ai.memoryTypeIndex = MemType(mp, r.memoryTypeBits,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                         VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkDeviceMemory mem = VK_NULL_HANDLE;
        vkAllocateMemory(device, &ai, nullptr, &mem);
        vkBindBufferMemory(device, buf, mem, 0);
        vkMapMemory(device, mem, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&mapped));
    }
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = family;
    vkCreateCommandPool(device, &cpci, nullptr, &pool);
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = pool;
    cbai.commandBufferCount = 1;
    vkAllocateCommandBuffers(device, &cbai, &cb);
    VkQueryPool ts_pool = VK_NULL_HANDLE;
    VkQueryPoolCreateInfo qpci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qpci.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qpci.queryCount = 2;
    vkCreateQueryPool(device, &qpci, nullptr, &ts_pool);

    const auto barrier = [&](VkImage img, VkImageLayout from, VkImageLayout to) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = img;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    const auto submit = [&] {
        vkEndCommandBuffer(cb);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE);
        vkQueueWaitIdle(queue);
    };
    const auto begin = [&] {
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vkBeginCommandBuffer(cb, &bi);
    };
    const VkBufferImageCopy region{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0},
                                   {kW, kH, 1}};

    // Azahar's 2x and 4x at its own times; PSXR's extension: 6x (5 frames) and frames at chosen
    // times (lsfg_chain_set_timestamp), as placed at a PAL game's refreshes (50 -> 120: 0.2, 0.62).
    struct Case {
        int ngen;
        std::vector<float> ts; ///< empty: the chain's own (g + 1) / (ngen + 1)
        bool busy = false;     ///< four frames of the busier scene (with two DLLs only)
    };
    std::vector<uint8_t> made; // what the first DLL's shaders made
    const auto run_case = [&](const Case& cs, int which) {
        const lsfg_modules& mods = all_mods[which];
        const int ngen = cs.ngen;
        const int last = cs.busy ? 3 : 1;
        std::printf("-- %d generated frame%s%s%s%s\n", ngen, ngen > 1 ? "s" : "",
                    cs.ts.empty() ? " at the chain's own times" : " at chosen times",
                    cs.busy ? ", the busier scene" : "", which ? ", the older DLL" : "");
        lsfg_chain* chains[2] = {};
        VkImage outs[2][LSFG_MAX_GENERATIONS] = {};
        for (int e = 0; e < 2; e++) {
            VkImageView views[LSFG_MAX_GENERATIONS] = {};
            for (int g = 0; g < LSFG_MAX_GENERATIONS; g++) {
                make_image(VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                           &outs[e][g], &views[g]);
            }
            lsfg_vk_ctx ctx{};
            ctx.device = device;
            ctx.queue = queue;
            ctx.queue_family = family;
            ctx.ubo_align = std::max<VkDeviceSize>(props.limits.minUniformBufferOffsetAlignment, 16);
            ctx.mem_props = mp;
            ctx.get_device_proc_addr = gdpa;
            ctx.log_msg = [](int is_error, const char* msg, void*) {
                if (is_error) {
                    std::printf("   %s\n", msg);
                }
            };
            chains[e] = lsfg_chain_new(&ctx, &mods, VkExtent2D{kW, kH}, 1.0f, views);
            CHECK(chains[e] != nullptr);
        }
        if (!chains[0] || !chains[1]) {
            return;
        }
        double gen_ms = 0;
        for (int frame = 0; frame <= last; frame++) {
            for (int e = 0; e < 2; e++) {
                const auto px = Scene(frame, e, cs.busy);
                std::memcpy(mapped + e * frame_bytes, px.data(), frame_bytes);
            }
            begin();
            for (int e = 0; e < 2; e++) {
                VkBufferImageCopy r = region;
                r.bufferOffset = e * frame_bytes;
                vkCmdCopyBufferToImage(cb, buf, lsfg_chain_input(chains[e], frame),
                                       VK_IMAGE_LAYOUT_GENERAL, 1, &r);
            }
            for (int e = 0; e < 2; e++) {
                lsfg_chain_shared(chains[e], cb, frame);
            }
            if (frame == last) {
                for (int e = 0; e < 2 && !cs.ts.empty(); e++) {
                    for (int g = 0; g < ngen; g++) {
                        lsfg_chain_set_timestamp(chains[e], ngen, g, cs.ts[g]);
                    }
                }
                vkCmdResetQueryPool(cb, ts_pool, 0, 2);
                for (int e = 0; e < 2; e++) {
                    for (int g = 0; g < ngen; g++) {
                        barrier(outs[e][g], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
                    }
                }
                vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, ts_pool, 0);
                for (int e = 0; e < 2; e++) {
                    for (int g = 0; g < ngen; g++) {
                        lsfg_chain_generate(chains[e], cb, frame, ngen, g);
                    }
                }
                vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, ts_pool, 1);
                for (int e = 0; e < 2; e++) {
                    for (int g = 0; g < ngen; g++) {
                        barrier(outs[e][g], VK_IMAGE_LAYOUT_GENERAL,
                                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                        VkBufferImageCopy r = region;
                        r.bufferOffset = (2 + e * LSFG_MAX_GENERATIONS + g) * frame_bytes;
                        vkCmdCopyImageToBuffer(cb, outs[e][g],
                                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &r);
                    }
                }
            }
            submit();
            if (frame == last) {
                uint64_t ts[2] = {};
                vkGetQueryPoolResults(device, ts_pool, 0, 2, sizeof(ts), ts, sizeof(uint64_t),
                                      VK_QUERY_RESULT_64_BIT);
                gen_ms = static_cast<double>(ts[1] - ts[0]) * props.limits.timestampPeriod * 1e-6;
            }
        }
        const double real[2][2] = {{SquareX(Scene(0, 0).data()), SquareX(Scene(1, 0).data())},
                                   {SquareX(Scene(0, 1).data()), SquareX(Scene(1, 1).data())}};
        double prev[2] = {real[0][0], real[1][0]};
        const uint8_t* const out = mapped + 2 * frame_bytes;
        const size_t out_bytes = 2 * LSFG_MAX_GENERATIONS * frame_bytes;
        if (!which) {
            made.assign(out, out + out_bytes);
        } else {
            for (int e = 0; e < 2; e++) {
                for (int g = 0; g < ngen; g++) {
                    const size_t at = (e * LSFG_MAX_GENERATIONS + g) * frame_bytes;
                    double sum = 0;
                    int worst = 0;
                    size_t off = 0;
                    for (size_t i = at; i < at + frame_bytes; i++) {
                        const int d = std::abs(int(made[i]) - int(out[i]));
                        sum += d;
                        worst = std::max(worst, d);
                        off += d > 2;
                    }
                    std::printf("   %s eye, frame %d, the two DLLs: average %.4f/255 apart, worst %d, "
                                "over two steps %.4f %%\n",
                                e ? "right" : "left", g + 1, sum / double(frame_bytes), worst,
                                100.0 * double(off) / double(frame_bytes));
                    // The busier scene has patterns a flow can match in more than one place, so a
                    // last bit in 16-bit floats can move a texel: Lossless Scaling's own 16 and
                    // 32-bit shaders are up to 1.8/255 apart on it (0.04 on the plain one).
                    // Printed only on a software driver: on lavapipe one DLL does not make the same
                    // frames twice either.
                    if (props.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU) {
                        CHECK(sum / double(frame_bytes) <= (cs.busy ? 0.9 : 0.04));
                        CHECK(double(off) <= (cs.busy ? 0.1 : 0.002) * double(frame_bytes));
                    }
                }
            }
        }
        for (int g = 0; g < ngen && !cs.busy; g++) {
            double x[2];
            for (int e = 0; e < 2; e++) {
                x[e] = SquareX(mapped + (2 + e * LSFG_MAX_GENERATIONS + g) * frame_bytes);
            }
            const double t = cs.ts.empty() ? static_cast<double>(g + 1) / (ngen + 1) : cs.ts[g];
            const double want = real[0][0] + t * kMove;
            std::printf("   frame %d (t=%.2f): left square at x=%.1f (linear %.1f), right %.1f; "
                        "parallax %.1f px (real %u)\n",
                        g + 1, t, x[0], want, x[1], x[0] - x[1], kParallax);
            for (int e = 0; e < 2; e++) {
                CHECK(x[e] > 0); // the square is there: real pixels
                CHECK(x[e] > prev[e] && x[e] < real[e][1]); // between the real ones, in order
                prev[e] = x[e];
            }
            CHECK(std::fabs((x[0] - x[1]) - kParallax) <= 3.0); // both eyes alike
            CHECK(std::fabs(x[0] - want) <= 4.0);                 // at its time
        }
        std::printf("   GPU %.3f ms for %d generated frame%s, both eyes %ux%u (%.3f ms each)\n",
                    gen_ms, ngen, ngen > 1 ? "s" : "", kW, kH, gen_ms / ngen);
        for (lsfg_chain* c : chains) {
            lsfg_chain_free(c);
        }
    };
    for (const Case& cs : {Case{1, {}}, Case{3, {}}, Case{5, {}}, Case{2, {0.2f, 0.625f}},
                           Case{3, {0.1f, 0.45f, 0.9f}}, Case{1, {}, true}, Case{3, {}, true}}) {
        for (int which = 0; which < ndlls && (!cs.busy || ndlls == 2); which++) {
            run_case(cs, which);
        }
    }
    vkDeviceWaitIdle(device);
    for (lsfg_modules& m : all_mods) {
        lsfg_modules_free(&m);
    }
    std::printf("lsfg_real_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
