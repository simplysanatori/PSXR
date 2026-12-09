// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/overlay_images.h"

#include <cstring>

#include "vr/log.h"
#include "vr/retired_swapchains.h"
#include "vr/xr_loader.h"

namespace PSXR::VR {

#define PSXR_VR_OVERLAY_FNS(X)                                                                     \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers)                     \
    X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence)         \
    X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkQueueSubmit)                         \
    X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) X(vkCreateBuffer) X(vkDestroyBuffer)         \
    X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory)     \
    X(vkMapMemory) X(vkUnmapMemory)

struct OverlayImages::Fns {
#define PSXR_VR_DECLARE(name) PFN_##name name = nullptr;
    PSXR_VR_OVERLAY_FNS(PSXR_VR_DECLARE)
#undef PSXR_VR_DECLARE
};

namespace {

const char* Name(OverlayImage image) {
    return image == OverlayImage::Panel ? "menu" : "beam";
}

bool IsBgra(VkFormat format) {
    return format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
}

} // namespace

OverlayImages::~OverlayImages() {
    Shutdown();
}

bool OverlayImages::Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
                         VkDevice device_, uint32_t queue_family, VkQueue queue_,
                         QueueLock* queue_lock_) {
    device = device_;
    queue = queue_;
    queue_lock = queue_lock_;
    vk = new Fns;
    auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    auto memory_props = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        gipa(instance, "vkGetPhysicalDeviceMemoryProperties"));
    bool ok = gdpa != nullptr && memory_props != nullptr;
#define PSXR_VR_LOAD(name)                                                                         \
    vk->name = reinterpret_cast<PFN_##name>(gdpa ? gdpa(device, #name) : nullptr);                 \
    if (!vk->name) {                                                                               \
        VR_LOG_ERROR("overlay: no " #name);                                                        \
        ok = false;                                                                                \
    }
    PSXR_VR_OVERLAY_FNS(PSXR_VR_LOAD)
#undef PSXR_VR_LOAD
    if (!ok) {
        return false;
    }
    memory_props(gpu, &memory);
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = queue_family;
    if (vk->vkCreateCommandPool(device, &pci, nullptr, &pool) != VK_SUCCESS) {
        return false;
    }
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    if (vk->vkAllocateCommandBuffers(device, &ai, &cmd) != VK_SUCCESS) {
        return false;
    }
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    return vk->vkCreateFence(device, &fci, nullptr, &fence) == VK_SUCCESS;
}

bool OverlayImages::EnsureStaging(VkDeviceSize size) {
    if (staging && staging_size >= size) {
        return true;
    }
    if (staging) {
        vk->vkUnmapMemory(device, staging_memory);
        vk->vkDestroyBuffer(device, staging, nullptr);
        vk->vkFreeMemory(device, staging_memory, nullptr);
        staging = VK_NULL_HANDLE;
        staging_memory = VK_NULL_HANDLE;
        mapped = nullptr;
        staging_size = 0;
    }
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vk->vkCreateBuffer(device, &bci, nullptr, &staging) != VK_SUCCESS) {
        staging = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements req{};
    vk->vkGetBufferMemoryRequirements(device, staging, &req);
    constexpr VkMemoryPropertyFlags kWant =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < memory.memoryTypeCount; i++) {
        if ((req.memoryTypeBits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & kWant) == kWant) {
            type = i;
            break;
        }
    }
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    if (type == UINT32_MAX ||
        vk->vkAllocateMemory(device, &mai, nullptr, &staging_memory) != VK_SUCCESS ||
        vk->vkBindBufferMemory(device, staging, staging_memory, 0) != VK_SUCCESS ||
        vk->vkMapMemory(device, staging_memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
        VR_LOG_ERROR("overlay: no staging memory for %llu bytes",
                     static_cast<unsigned long long>(size));
        if (staging_memory) {
            vk->vkFreeMemory(device, staging_memory, nullptr);
            staging_memory = VK_NULL_HANDLE;
        }
        vk->vkDestroyBuffer(device, staging, nullptr);
        staging = VK_NULL_HANDLE;
        mapped = nullptr;
        return false;
    }
    staging_size = size;
    return true;
}

bool OverlayImages::EnsureChain(XrSession session, VkFormat format, Chain& chain, uint32_t w,
                                uint32_t h) {
    if (chain.handle && chain.width == w && chain.height == h) {
        return true;
    }
    auto& xr = Xr();
    if (chain.handle) {
        queue_lock->With([&] { return xr.xrDestroySwapchain(chain.handle); });
        RetiredSwapchains::Note(reinterpret_cast<uint64_t>(chain.handle));
        chain = {};
    }
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    // The copy writes it; the colour attachment bit for the layout OpenXR wants it in at release.
    ci.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
                    XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    ci.format = format;
    ci.sampleCount = 1;
    ci.width = w;
    ci.height = h;
    ci.faceCount = 1;
    ci.arraySize = 1;
    ci.mipCount = 1;
    XrSwapchain made = XR_NULL_HANDLE;
    const XrResult r = queue_lock->With([&] { return xr.xrCreateSwapchain(session, &ci, &made); });
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("overlay: xrCreateSwapchain %ux%u: %s", w, h, ResultName(r));
        return false;
    }
    uint32_t count = 0;
    xr.xrEnumerateSwapchainImages(made, 0, &count, nullptr);
    std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    xr.xrEnumerateSwapchainImages(made, count, &count,
                                  reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
    chain.handle = made;
    chain.width = w;
    chain.height = h;
    for (const auto& image : images) {
        chain.images.push_back(image.image);
    }
    return true;
}

bool OverlayImages::Upload(XrSession session, VkFormat format, OverlayImage image,
                           const OverlayPixels& px) {
    if (!vk || !cmd || !px.pixels || px.width == 0 || px.height == 0) {
        return false;
    }
    Chain& chain = chains[static_cast<int>(image)];
    if (!EnsureChain(session, format, chain, px.width, px.height)) {
        return false;
    }
    const VkDeviceSize bytes = VkDeviceSize{px.width} * px.height * 4;
    if (!EnsureStaging(bytes)) {
        return false;
    }
    if (IsBgra(format)) {
        auto* out = static_cast<uint32_t*>(mapped);
        const size_t n = size_t{px.width} * px.height;
        for (size_t i = 0; i < n; i++) {
            const uint32_t p = px.pixels[i];
            out[i] = (p & 0xFF00FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
        }
    } else {
        std::memcpy(mapped, px.pixels, static_cast<size_t>(bytes));
    }

    auto& xr = Xr();
    uint32_t index = 0;
    XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    XrResult r = queue_lock->With([&] { return xr.xrAcquireSwapchainImage(chain.handle, &acquire, &index); });
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("overlay: xrAcquireSwapchainImage (%s): %s", Name(image), ResultName(r));
        return chain.has_image;
    }
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = 1'000'000'000;
    r = xr.xrWaitSwapchainImage(chain.handle, &wait);
    if (r != XR_SUCCESS) {
        // An acquired image that was never waited cannot be released: the chain goes.
        VR_LOG_ERROR("overlay: xrWaitSwapchainImage (%s): %s", Name(image), ResultName(r));
        queue_lock->With([&] { return xr.xrDestroySwapchain(chain.handle); });
        RetiredSwapchains::Note(reinterpret_cast<uint64_t>(chain.handle));
        chain = {};
        return false;
    }

    vk->vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk->vkBeginCommandBuffer(cmd, &bi);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = chain.images[index];
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    // All of it is written: what it held does not matter.
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {px.width, px.height, 1};
    vk->vkCmdCopyBufferToImage(cmd, staging, chain.images[index],
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    // XR_KHR_vulkan_enable2: a colour image goes back in COLOR_ATTACHMENT_OPTIMAL.
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1,
                             &barrier);
    vk->vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    const VkResult vr = queue_lock->With([&] { return vk->vkQueueSubmit(queue, 1, &si, fence); });
    if (vr == VK_SUCCESS) {
        vk->vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
        vk->vkResetFences(device, 1, &fence);
    } else {
        VR_LOG_ERROR("overlay: vkQueueSubmit (%s): %d", Name(image), static_cast<int>(vr));
    }
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    r = queue_lock->With([&] { return xr.xrReleaseSwapchainImage(chain.handle, &release); });
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("overlay: xrReleaseSwapchainImage (%s): %s", Name(image), ResultName(r));
    }
    chain.has_image = chain.has_image || vr == VK_SUCCESS;
    return chain.has_image;
}

XrSwapchain OverlayImages::Swapchain(OverlayImage image) const {
    const Chain& c = chains[static_cast<int>(image)];
    return c.has_image ? c.handle : XR_NULL_HANDLE;
}

void OverlayImages::Size(OverlayImage image, uint32_t* width, uint32_t* height) const {
    const Chain& c = chains[static_cast<int>(image)];
    *width = c.width;
    *height = c.height;
}

void OverlayImages::DestroySwapchains() {
    for (Chain& c : chains) {
        if (c.handle) {
            queue_lock->With([&] { return Xr().xrDestroySwapchain(c.handle); });
            RetiredSwapchains::Note(reinterpret_cast<uint64_t>(c.handle));
        }
        c = {};
    }
}

void OverlayImages::Shutdown() {
    if (!vk) {
        return;
    }
    if (staging) {
        vk->vkUnmapMemory(device, staging_memory);
        vk->vkDestroyBuffer(device, staging, nullptr);
        vk->vkFreeMemory(device, staging_memory, nullptr);
    }
    if (fence) {
        vk->vkDestroyFence(device, fence, nullptr);
    }
    if (pool) {
        vk->vkDestroyCommandPool(device, pool, nullptr); // and its buffer
    }
    staging = VK_NULL_HANDLE;
    staging_memory = VK_NULL_HANDLE;
    mapped = nullptr;
    staging_size = 0;
    fence = VK_NULL_HANDLE;
    pool = VK_NULL_HANDLE;
    cmd = VK_NULL_HANDLE;
    delete vk;
    vk = nullptr;
}

} // namespace PSXR::VR
