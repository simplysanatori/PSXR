// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR frame gen, tests: what lsfg_dxbc.c's shaders compute, on the GPU.
//
// 1. The hand-made shaders of dxbc_asm.h, in 16 and 32 bits, against the values they should write.
// 2. LSFG's 25 shaders from two Lossless.dll files on the same inputs: PSXR_LSFG_DLL_OLD names one
//    with SPIR-V (Lossless Scaling's own translation), PSXR_LSFG_DLL one with DXBC only
//    (lsfg_dxbc.c's). Skipped without both: nothing of Lossless Scaling is in the tree.
//    Inputs: made-up textures (noise, soft shapes, signed 16-bit floats) and five constant blocks.
//    Compared: every texel of every output, in steps of 1/255 (8-bit outputs) or as floats. Two
//    compilations of 16-bit float code may round differently, so the limits are on the average and
//    on how many texels are off by more than two steps.
// Skipped (exit 0) without a GPU that has what LSFG needs.

#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <vulkan/vulkan.h>

#include "vr/framegen/lsfg/lsfg.h"
#include "vr/framegen/lsfg/lsfg_dxbc.h"
#include "vr/framegen/tests/dxbc_asm.h"

namespace {

constexpr uint32_t kW = 96, kH = 64;

struct Pass {
    uint32_t id;
    uint32_t ubo, samplers, textures, outputs;
    VkFormat format;
};
constexpr VkFormat R8 = VK_FORMAT_R8_UNORM, C8 = VK_FORMAT_R8G8B8A8_UNORM,
                   F16 = VK_FORMAT_R16G16B16A16_SFLOAT;
// lsfg_chain.c's passes
constexpr Pass kPasses[] = {
    {255, 1, 1, 1, 7, R8},  {256, 1, 2, 5, 1, C8},  {280, 1, 2, 5, 3, C8},  {281, 1, 2, 6, 1, C8},
    {282, 0, 1, 3, 2, C8},  {283, 0, 1, 2, 2, C8},  {284, 0, 1, 2, 2, C8},  {285, 1, 2, 4, 1, F16},
    {286, 0, 1, 3, 2, C8},  {287, 0, 1, 2, 2, C8},  {288, 0, 1, 2, 2, C8},  {289, 1, 2, 4, 1, F16},
    {290, 0, 1, 1, 1, C8},  {291, 0, 1, 1, 1, C8},  {292, 0, 1, 1, 2, C8},  {293, 0, 1, 2, 2, C8},
    {294, 0, 1, 1, 1, C8},  {295, 0, 1, 1, 1, C8},  {296, 0, 1, 1, 1, C8},  {297, 1, 2, 2, 1, F16},
    {298, 0, 1, 6, 2, C8},  {299, 0, 1, 2, 2, C8},  {300, 0, 1, 2, 2, C8},  {301, 0, 1, 2, 2, C8},
    {302, 1, 1, 2, 6, R8},
};

struct Block { // lsfg_chain.c's lconst
    uint32_t input_offset[2];
    uint32_t first_iter, first_iter_s, advanced_color_kind, hdr_support;
    float resolution_inv_scale, timestamp, ui_threshold;
    uint32_t pad[3];
};
constexpr Block kBlocks[] = {
    {{0, 0}, 0, 0, 0, 0, 1.0f, 0.5f, 0.5f, {}},
    {{0, 0}, 1, 1, 0, 0, 1.25f, 0.2f, 0.5f, {}},
    {{0, 0}, 1, 0, 1, 1, 1.0f, 0.75f, 0.3f, {}},
    {{0, 0}, 0, 0, 0, 0, 1.0f, 0.25f, 0.5f, {}},
    {{0, 0}, 0, 1, 0, 0, 1.25f, 0.9f, 0.5f, {}},
};
constexpr uint32_t kBlockCount = sizeof(kBlocks) / sizeof(kBlocks[0]);

PFN_vkGetDeviceProcAddr gdpa = nullptr;
VkDevice device = VK_NULL_HANDLE;
VkPhysicalDeviceMemoryProperties mp{};

#define FN(name) auto name = reinterpret_cast<PFN_##name>(gdpa(device, #name))
#define VK(x)                                                                                      \
    do {                                                                                           \
        const VkResult r_ = (x);                                                                   \
        if (r_ != VK_SUCCESS) {                                                                    \
            std::printf("%s:%d: %s: %d\n", __FILE__, __LINE__, #x, int(r_));                       \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

uint32_t MemType(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) {
            return i;
        }
    }
    std::exit(1);
}

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};

Image MakeImage(VkFormat format, VkImageUsageFlags usage) {
    FN(vkCreateImage);
    FN(vkGetImageMemoryRequirements);
    FN(vkAllocateMemory);
    FN(vkBindImageMemory);
    FN(vkCreateImageView);
    Image out;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent = {kW, kH, 1};
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = usage;
    VK(vkCreateImage(device, &ci, nullptr, &out.image));
    VkMemoryRequirements r{};
    vkGetImageMemoryRequirements(device, out.image, &r);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = r.size;
    ai.memoryTypeIndex = MemType(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VK(vkAllocateMemory(device, &ai, nullptr, &mem));
    VK(vkBindImageMemory(device, out.image, mem, 0));
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = out.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VK(vkCreateImageView(device, &vci, nullptr, &out.view));
    return out;
}

VkBuffer MakeBuffer(VkDeviceSize size, VkBufferUsageFlags usage, uint8_t** map) {
    FN(vkCreateBuffer);
    FN(vkGetBufferMemoryRequirements);
    FN(vkAllocateMemory);
    FN(vkBindBufferMemory);
    FN(vkMapMemory);
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = size;
    ci.usage = usage;
    VkBuffer b = VK_NULL_HANDLE;
    VK(vkCreateBuffer(device, &ci, nullptr, &b));
    VkMemoryRequirements r{};
    vkGetBufferMemoryRequirements(device, b, &r);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = r.size;
    ai.memoryTypeIndex = MemType(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VK(vkAllocateMemory(device, &ai, nullptr, &mem));
    VK(vkBindBufferMemory(device, b, mem, 0));
    VK(vkMapMemory(device, mem, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(map)));
    return b;
}

uint16_t Half(float f) { // the test's values only: normal numbers and 0
    uint32_t u;
    std::memcpy(&u, &f, 4);
    if (std::fabs(f) < 6.2e-5f) {
        return 0;
    }
    return static_cast<uint16_t>((u >> 16 & 0x8000) | (((u & 0x7FFFFFFF) >> 13) - (112 << 10)));
}
float FromHalf(uint16_t h) {
    const int e = h >> 10 & 31, m = h & 1023;
    const float v = e == 31  ? (m ? NAN : INFINITY)
                    : e == 0 ? std::ldexp(float(m), -24)
                             : std::ldexp(float(m + 1024), e - 25);
    return h & 0x8000 ? -v : v;
}

/// Texture `t` of input set `set`, 0: noise, 1: soft moving shapes, 2: signed floats.
std::vector<uint8_t> Texture(int set, uint32_t t) {
    std::vector<uint8_t> px(kW * kH * (set == 2 ? 8 : 4));
    uint32_t seed = 12345u + t * 7919u;
    for (uint32_t y = 0; y < kH; y++) {
        for (uint32_t x = 0; x < kW; x++) {
            for (uint32_t c = 0; c < 4; c++) {
                const size_t i = (y * kW + x) * 4 + c;
                seed = seed * 1664525u + 1013904223u;
                const float wave = std::sin(0.11f * (x + 5.0f * t) + 0.7f * c) *
                                   std::cos(0.07f * (y - 3.0f * t) + 0.3f * c);
                if (set == 0) {
                    px[i] = uint8_t(seed >> 24);
                } else if (set == 1) {
                    px[i] = uint8_t(127.5f + 110.0f * wave);
                } else {
                    const uint16_t h = Half(1.5f * wave + float(int(seed >> 24) - 128) / 512.0f);
                    std::memcpy(&px[i * 2], &h, 2);
                }
            }
        }
    }
    return px;
}

} // namespace

int main() {
    const char* paths[2] = {std::getenv("PSXR_LSFG_DLL_OLD"), std::getenv("PSXR_LSFG_DLL")};
    const bool have_dlls = paths[0] && *paths[0] && paths[1] && *paths[1];
    lsfg_modules mods[2]{};
    for (int i = 0; i < 2 && have_dlls; i++) {
        const int r = lsfg_dll_load(paths[i], &mods[i]);
        if (r != LSFG_OK) {
            std::printf("lsfg_shader_test: %s\n", lsfg_status_name(r));
            return 1;
        }
    }
    void* lib = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!lib) {
        std::printf("lsfg_shader_test: skipped (no libvulkan.so.1)\n");
        return 0;
    }
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
    VkInstance instance = VK_NULL_HANDLE;
    {
        auto vkCreateInstance =
            reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"));
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion = VK_API_VERSION_1_2;
        const char* layers[] = {"VK_LAYER_KHRONOS_validation"};
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &app;
        ici.enabledLayerCount = std::getenv("PSXR_TEST_VALIDATE") ? 1 : 0;
        ici.ppEnabledLayerNames = layers;
        if (const VkResult r = vkCreateInstance(&ici, nullptr, &instance); r != VK_SUCCESS) {
            std::printf("lsfg_shader_test: %s (vkCreateInstance %d)\n",
                        ici.enabledLayerCount ? "no validation layer" : "skipped", int(r));
            return ici.enabledLayerCount ? 1 : 0;
        }
    }
#define IFN(name) auto name = reinterpret_cast<PFN_##name>(gipa(instance, #name))
    IFN(vkEnumeratePhysicalDevices);
    IFN(vkGetPhysicalDeviceQueueFamilyProperties);
    IFN(vkGetPhysicalDeviceMemoryProperties);
    IFN(vkGetPhysicalDeviceProperties);
    IFN(vkCreateDevice);
    gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    uint32_t n = 1;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    vkEnumeratePhysicalDevices(instance, &n, &gpu);
    if (!gpu) {
        std::printf("lsfg_shader_test: skipped (no GPU)\n");
        return 0;
    }
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(gpu, &props);
    vkGetPhysicalDeviceMemoryProperties(gpu, &mp);
    n = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, nullptr);
    std::vector<VkQueueFamilyProperties> qf(n);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, qf.data());
    uint32_t family = 0;
    while (family + 1 < n && !(qf[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
        family++;
    }
    VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    v12.shaderFloat16 = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    f2.pNext = &v12;
    f2.features.shaderStorageImageExtendedFormats = VK_TRUE;
    f2.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &f2;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    if (vkCreateDevice(gpu, &dci, nullptr, &device) != VK_SUCCESS) {
        std::printf("lsfg_shader_test: skipped (%s lacks what LSFG needs)\n", props.deviceName);
        return 0;
    }
    std::printf("lsfg_shader_test: %s\n", props.deviceName);
    FN(vkGetDeviceQueue);
    FN(vkCreateCommandPool);
    FN(vkAllocateCommandBuffers);
    FN(vkBeginCommandBuffer);
    FN(vkEndCommandBuffer);
    FN(vkQueueSubmit);
    FN(vkQueueWaitIdle);
    FN(vkCmdPipelineBarrier);
    FN(vkCmdCopyBufferToImage);
    FN(vkCmdCopyImageToBuffer);
    FN(vkCmdClearColorImage);
    FN(vkCmdBindPipeline);
    FN(vkCmdBindDescriptorSets);
    FN(vkCmdDispatch);
    FN(vkCreateSampler);
    FN(vkCreateDescriptorPool);
    FN(vkCreateDescriptorSetLayout);
    FN(vkCreatePipelineLayout);
    FN(vkCreateShaderModule);
    FN(vkCreateComputePipelines);
    FN(vkAllocateDescriptorSets);
    FN(vkUpdateDescriptorSets);
    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(device, family, 0, &queue);
    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = family;
    VkCommandPool cpool = VK_NULL_HANDLE;
    VK(vkCreateCommandPool(device, &cpci, nullptr, &cpool));
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = cpool;
    cbai.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VK(vkAllocateCommandBuffers(device, &cbai, &cb));

    constexpr VkDeviceSize kSlot = kW * kH * 8;
    uint8_t *up = nullptr, *down = nullptr, *ubo = nullptr;
    const VkBuffer up_buf = MakeBuffer(kSlot * 6, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &up);
    const VkBuffer down_buf = MakeBuffer(kSlot * 7, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &down);
    const VkDeviceSize ubo_step =
        std::max<VkDeviceSize>(props.limits.minUniformBufferOffsetAlignment, 64);
    const VkBuffer ubo_buf = MakeBuffer(ubo_step * kBlockCount, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &ubo);
    for (uint32_t i = 0; i < kBlockCount; i++) {
        std::memcpy(ubo + i * ubo_step, &kBlocks[i], sizeof(Block));
    }
    VkSampler samplers[2] = {};
    for (int i = 0; i < 2; i++) {
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW =
            i ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        si.maxLod = VK_LOD_CLAMP_NONE;
        VK(vkCreateSampler(device, &si, nullptr, &samplers[i]));
    }
    Image textures[2][6];
    for (int f = 0; f < 2; f++) {
        for (Image& im : textures[f]) {
            im = MakeImage(f ? F16 : C8, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        }
    }
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 512},
                                          {VK_DESCRIPTOR_TYPE_SAMPLER, 1024},
                                          {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4096},
                                          {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4096}};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 512;
    dpci.poolSizeCount = 4;
    dpci.pPoolSizes = sizes;
    VkDescriptorPool dpool = VK_NULL_HANDLE;
    VK(vkCreateDescriptorPool(device, &dpci, nullptr, &dpool));

    const auto barrier = [&] {
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
    };
    const auto to_general = [&](VkImage image) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    };
    const auto copy_at = [&](VkDeviceSize offset) {
        return VkBufferImageCopy{offset, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0},
                                 {kW, kH, 1}};
    };

    // A pass as lsfg_chain.c builds it.
    struct Layout {
        std::vector<VkDescriptorSetLayoutBinding> binds;
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        VkPipelineLayout pl = VK_NULL_HANDLE;
    };
    // `as_written`: the translator's own binding numbers, which lsfg_dll.c renumbers in order.
    const auto make_layout = [&](const Pass& p, bool as_written) {
        Layout l;
        const auto add = [&](uint32_t count, VkDescriptorType type) {
            const uint32_t base = type == VK_DESCRIPTOR_TYPE_SAMPLER         ? 16
                                  : type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ? 32
                                  : type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE ? 48
                                                                             : 0;
            for (uint32_t i = 0; i < count; i++) {
                l.binds.push_back({as_written ? base + i : uint32_t(l.binds.size()), type, 1,
                                   VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
            }
        };
        add(p.ubo, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        add(p.samplers, VK_DESCRIPTOR_TYPE_SAMPLER);
        add(p.textures, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
        add(p.outputs, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
        VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dl.bindingCount = uint32_t(l.binds.size());
        dl.pBindings = l.binds.data();
        VK(vkCreateDescriptorSetLayout(device, &dl, nullptr, &l.dsl));
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = 1;
        li.pSetLayouts = &l.dsl;
        VK(vkCreatePipelineLayout(device, &li, nullptr, &l.pl));
        return l;
    };
    const auto make_pipeline = [&](VkPipelineLayout pl, const uint32_t* words, uint32_t nwords) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = nwords * 4u;
        mi.pCode = words;
        VkShaderModule sm = VK_NULL_HANDLE;
        VK(vkCreateShaderModule(device, &mi, nullptr, &sm));
        VkComputePipelineCreateInfo pi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pi.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pi.stage.module = sm;
        pi.stage.pName = "main";
        pi.layout = pl;
        VkPipeline pipe = VK_NULL_HANDLE;
        VK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &pipe));
        return pipe;
    };
    const auto make_set = [&](const Pass& p, const Layout& l, const Image* tex, const Image* outs,
                              uint32_t block) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = dpool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &l.dsl;
        VkDescriptorSet ds = VK_NULL_HANDLE;
        VK(vkAllocateDescriptorSets(device, &ai, &ds));
        for (uint32_t i = 0; i < l.binds.size(); i++) {
            VkDescriptorImageInfo ii{};
            ii.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            const VkDescriptorBufferInfo bi{ubo_buf, block * ubo_step, sizeof(Block)};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = ds;
            w.dstBinding = l.binds[i].binding;
            w.descriptorCount = 1;
            w.descriptorType = l.binds[i].descriptorType;
            w.pImageInfo = &ii;
            w.pBufferInfo = &bi;
            if (i >= p.ubo && i < p.ubo + p.samplers) {
                ii.sampler = samplers[i - p.ubo];
            } else if (i >= p.ubo + p.samplers) {
                const uint32_t k = i - p.ubo - p.samplers;
                ii.imageView = k < p.textures ? tex[k].view : outs[k - p.textures].view;
            }
            vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
        }
        return ds;
    };
    // The textures from the upload buffer, the outputs cleared, the pass, and what it wrote.
    const auto run = [&](VkPipeline pipe, VkPipelineLayout pl, VkDescriptorSet ds, const Image* tex,
                         uint32_t ntex, const Image* outs, uint32_t nouts) {
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        VK(vkBeginCommandBuffer(cb, &bi));
        for (uint32_t t = 0; t < ntex; t++) {
            to_general(tex[t].image);
            const VkBufferImageCopy r = copy_at(t * kSlot);
            vkCmdCopyBufferToImage(cb, up_buf, tex[t].image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
        }
        const VkClearColorValue clear{{0.2f, 0.4f, 0.6f, 0.8f}};
        const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        for (uint32_t i = 0; i < nouts; i++) {
            to_general(outs[i].image);
            vkCmdClearColorImage(cb, outs[i].image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &whole);
        }
        barrier();
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, nullptr);
        vkCmdDispatch(cb, (kW + 7) / 8, (kH + 7) / 8, 1);
        barrier();
        for (uint32_t i = 0; i < nouts; i++) {
            const VkBufferImageCopy r = copy_at(i * kSlot);
            vkCmdCopyImageToBuffer(cb, outs[i].image, VK_IMAGE_LAYOUT_GENERAL, down_buf, 1, &r);
        }
        VK(vkEndCommandBuffer(cb));
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        VK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
        VK(vkQueueWaitIdle(queue));
        return std::vector<uint8_t>(down, down + nouts * kSlot);
    };

    int failed = 0;
    { // 1. The hand-made shaders.
        namespace T = PSXR::VR::FrameGen::Test;
        const Pass p{T::kCaseShader, 0, 1, 1, 1, C8};
        const Layout l = make_layout(p, true);
        const Image out = MakeImage(C8, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                            VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        for (uint32_t i = 0; i < kW * kH; i++) {
            const uint8_t px[4] = {uint8_t(i % kW), uint8_t(i / kW), 127, 255};
            std::memcpy(up + i * 4, px, 4);
        }
        const VkDescriptorSet ds = make_set(p, l, textures[0], &out, 0);
        const auto cases = T::Cases();
        int wrong = 0;
        for (const T::Case& c : cases) {
            for (const int fp16 : {1, 0}) {
                uint32_t nwords = 0;
                uint32_t* words =
                    lsfg_dxbc_translate(p.id, c.dxbc.data(), c.dxbc.size(), fp16, &nwords);
                if (!words) {
                    std::printf("%s (fp16 %d): not translated\n", c.name, fp16);
                    wrong++;
                    continue;
                }
                const auto got = run(make_pipeline(l.pl, words, nwords), l.pl, ds, textures[0], 1,
                                     &out, 1);
                std::free(words);
                const uint8_t* const row = &got[10 * kW * 4];
                for (int odd = 0; odd < 2; odd++) {
                    const float* want = odd ? c.odd : c.even;
                    const uint8_t* q = row + (20 + odd) * 4;
                    for (int k = 0; k < 4; k++) {
                        if (std::fabs(q[k] - want[k] * 255.0f) > 1.01f) {
                            std::printf("%s (fp16 %d), %s x, %c: %.4f, should be %.4f\n", c.name, fp16,
                                        odd ? "odd" : "even", "rgba"[k], q[k] / 255.0f, want[k]);
                            wrong++;
                        }
                    }
                }
            }
        }
        std::printf("%zu hand-made shaders, %d values wrong\n", cases.size(), wrong);
        failed += wrong != 0;
    }
    if (!have_dlls) {
        std::printf("LSFG's own shaders: skipped (needs PSXR_LSFG_DLL_OLD and PSXR_LSFG_DLL)\n");
        return failed ? 1 : 0;
    }
    int different = 0;
    for (const Pass& p : kPasses) {
        const Layout l = make_layout(p, false);
        const VkPipelineLayout pl = l.pl;
        VkPipeline pipe[2] = {};
        for (int m = 0; m < 2; m++) {
            const lsfg_module* mod = lsfg_module_get(&mods[m], p.id);
            pipe[m] = make_pipeline(pl, mod->words, mod->nwords);
        }
        Image outs[7];
        for (uint32_t i = 0; i < p.outputs; i++) {
            outs[i] = MakeImage(p.format, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                              VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        }
        const uint32_t channels = p.format == R8 ? 1 : 4;
        double sum = 0, worst = 0;
        size_t count = 0, off = 0, written = 0, nans = 0;
        for (int set = 0; set < 3; set++) {
            for (uint32_t t = 0; t < p.textures; t++) {
                const auto px = Texture(set, t);
                std::memcpy(up + t * kSlot, px.data(), px.size());
            }
            for (uint32_t block = 0; block < (p.ubo ? kBlockCount : 1u); block++) {
                const Image* tex = textures[set == 2];
                const VkDescriptorSet ds = make_set(p, l, tex, outs, block);
                std::vector<uint8_t> got[2];
                for (int m = 0; m < 2; m++) {
                    got[m] = run(pipe[m], pl, ds, tex, p.textures, outs, p.outputs);
                }
                for (uint32_t i = 0; i < p.outputs; i++) {
                    for (size_t j = 0; j < size_t(kW) * kH * channels; j++) {
                        double v[2];
                        for (int m = 0; m < 2; m++) {
                            const uint8_t* q = got[m].data() + i * kSlot;
                            uint16_t h;
                            std::memcpy(&h, q + (p.format == F16 ? j * 2 : 0), 2);
                            v[m] = p.format == F16 ? FromHalf(h) * 255.0 : q[j];
                        }
                        const double cleared[4] = {0.2 * 255, 0.4 * 255, 0.6 * 255, 0.8 * 255};
                        written += std::fabs(v[0] - cleared[channels == 1 ? 0 : j & 3]) > 1.0;
                        count++;
                        if (std::isnan(v[0]) || std::isnan(v[1]) || std::isinf(v[0]) ||
                            std::isinf(v[1])) {
                            nans += !(std::isnan(v[0]) && std::isnan(v[1])) && v[0] != v[1];
                            continue;
                        }
                        // 16-bit floats: relative above 1
                        const double d = std::fabs(v[0] - v[1]) /
                                         (p.format == F16 ? std::max(1.0, std::fabs(v[0]) / 255) : 1);
                        sum += d;
                        worst = std::max(worst, d);
                        off += d > 2.0;
                    }
                }
            }
        }
        const double mean = sum / double(count), off_pct = 100.0 * double(off) / double(count);
        const bool ok = mean <= 0.1 && off_pct <= 0.1 && nans == 0 && written > count / 20;
        different += !ok;
        std::printf("shader %u: %s  average %.4f/255, worst %.2f, over two steps %.4f %%, "
                    "one side not a number %zu, written %.0f %%\n",
                    p.id, ok ? "same" : "DIFFERENT", mean, worst, off_pct, nans,
                    100.0 * double(written) / double(count));
    }
    for (lsfg_modules& m : mods) {
        lsfg_modules_free(&m);
    }
    std::printf("lsfg_shader_test: 25 shaders, %d different\n", different);
    return failed || different ? 1 : 0;
}
