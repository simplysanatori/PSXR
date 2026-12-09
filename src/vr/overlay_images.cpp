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
    X(vkMapMemory) X(vkUnmapMemory) X(vkGetFenceStatus)

struct OverlayImages::Fns {
#define PSXR_VR_DECLARE(name) PFN_##name name = nullptr;
    PSXR_VR_OVERLAY_FNS(PSXR_VR_DECLARE)
#undef PSXR_VR_DECLARE
};

namespace {

const char* Name(OverlayImage image) {
    return image == OverlayImage::Panel ? "menu" : image == OverlayImage::Beam ? "beam" : "toast";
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
        pool = VK_NULL_HANDLE;
        return false;
    }
    // A command buffer and a fence for each image: their copies run side by side.
    for (Chain& c : chains) {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vk->vkAllocateCommandBuffers(device, &ai, &c.cmd) != VK_SUCCESS ||
            vk->vkCreateFence(device, &fci, nullptr, &c.fence) != VK_SUCCESS) {
            return false;
        }
    }
    return true;
}

bool OverlayImages::EnsureStaging(Staging& st, VkDeviceSize size) {
    if (st.buffer && st.size >= size) {
        return true;
    }
    FreeStaging(st);
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vk->vkCreateBuffer(device, &bci, nullptr, &st.buffer) != VK_SUCCESS) {
        st.buffer = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements req{};
    vk->vkGetBufferMemoryRequirements(device, st.buffer, &req);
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
        vk->vkAllocateMemory(device, &mai, nullptr, &st.memory) != VK_SUCCESS ||
        vk->vkBindBufferMemory(device, st.buffer, st.memory, 0) != VK_SUCCESS ||
        vk->vkMapMemory(device, st.memory, 0, VK_WHOLE_SIZE, 0, &st.mapped) != VK_SUCCESS) {
        VR_LOG_ERROR("overlay: no staging memory for %llu bytes",
                     static_cast<unsigned long long>(size));
        st.mapped = nullptr; // not mapped: FreeStaging must not unmap it
        if (st.memory) {
            vk->vkFreeMemory(device, st.memory, nullptr);
            st.memory = VK_NULL_HANDLE;
        }
        vk->vkDestroyBuffer(device, st.buffer, nullptr);
        st.buffer = VK_NULL_HANDLE;
        return false;
    }
    st.size = size;
    return true;
}

void OverlayImages::FreeStaging(Staging& st) {
    if (st.mapped) {
        vk->vkUnmapMemory(device, st.memory);
    }
    if (st.buffer) {
        vk->vkDestroyBuffer(device, st.buffer, nullptr);
    }
    if (st.memory) {
        vk->vkFreeMemory(device, st.memory, nullptr);
    }
    st = {};
}

bool OverlayImages::EnsureChain(XrSession session, VkFormat format_, Chain& chain, uint32_t w,
                                uint32_t h) {
    if (chain.handle && chain.width == w && chain.height == h) {
        return true;
    }
    auto& xr = Xr();
    if (chain.handle) {
        DestroyChain(chain); // another size (rare): its copy finishes first
    }
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    // The copy writes it; the colour attachment bit for the layout OpenXR wants it in at release.
    ci.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
                    XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    ci.format = format_;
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
    chain.images.clear();
    for (const auto& image : images) {
        chain.images.push_back(image.image);
    }
    return true;
}

void OverlayImages::DestroyChain(Chain& chain) {
    if (!chain.handle) {
        return;
    }
    if (chain.copying >= 0) {
        Finish(chain, static_cast<OverlayImage>(&chain - chains.data()), true);
    }
    queue_lock->With([&] { return Xr().xrDestroySwapchain(chain.handle); });
    RetiredSwapchains::Note(reinterpret_cast<uint64_t>(chain.handle));
    chain.handle = XR_NULL_HANDLE;
    chain.images.clear();
    chain.width = chain.height = 0;
    chain.has_image = false;
    chain.pending = -1;
    chain.acquired = false;
}

bool OverlayImages::Prepare(XrSession session, VkFormat format_, OverlayImage image,
                            uint32_t width, uint32_t height) {
    if (!vk || !pool || width == 0 || height == 0) {
        return false;
    }
    Chain& chain = chains[static_cast<int>(image)];
    if (!EnsureChain(session, format_, chain, width, height)) {
        return false;
    }
    const VkDeviceSize bytes = VkDeviceSize{width} * height * 4;
    for (size_t slot = 0; slot < chain.staging.size(); slot++) {
        Staging& st = chain.staging[slot];
        if (static_cast<int>(slot) == chain.copying || st.buffer) {
            continue; // in use or made already
        }
        if (!EnsureStaging(st, bytes)) {
            return false;
        }
        std::memset(st.mapped, 0, static_cast<size_t>(bytes)); // its pages now, not at the copy
    }
    return true;
}

bool OverlayImages::Upload(XrSession session, VkFormat format_, OverlayImage image,
                           const OverlayPixels& px) {
    if (!vk || !pool || !px.pixels || px.width == 0 || px.height == 0) {
        return false;
    }
    Chain& chain = chains[static_cast<int>(image)];
    if (!EnsureChain(session, format_, chain, px.width, px.height)) {
        return false;
    }
    if (px.fresh) {
        chain.has_image = false; // the old picture goes from view now
    }
    // The staging buffer no copy reads (at most one copy is in flight).
    const int slot = chain.copying == 0 ? 1 : 0;
    Staging& st = chain.staging[static_cast<size_t>(slot)];
    const VkDeviceSize bytes = VkDeviceSize{px.width} * px.height * 4;
    if (!EnsureStaging(st, bytes)) {
        return chain.has_image;
    }
    if (IsBgra(format_)) {
        auto* out = static_cast<uint32_t*>(st.mapped);
        const size_t n = size_t{px.width} * px.height;
        for (size_t i = 0; i < n; i++) {
            const uint32_t p = px.pixels[i];
            out[i] = (p & 0xFF00FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
        }
    } else {
        std::memcpy(st.mapped, px.pixels, static_cast<size_t>(bytes));
    }
    chain.pending = slot;
    if (chain.copying < 0) {
        Start(chain, image);
    }
    return true;
}

bool OverlayImages::Start(Chain& chain, OverlayImage image) {
    auto& xr = Xr();
    if (!chain.acquired) {
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        const XrResult r = queue_lock->With(
            [&] { return xr.xrAcquireSwapchainImage(chain.handle, &acquire, &chain.index); });
        if (XR_FAILED(r)) {
            VR_LOG_ERROR("overlay: xrAcquireSwapchainImage (%s): %s", Name(image), ResultName(r));
            return false;
        }
        chain.acquired = true;
    }
    // No waiting on the XR thread: an image the runtime still reads is tried again next frame.
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = 0;
    const XrResult w = xr.xrWaitSwapchainImage(chain.handle, &wait);
    if (w == XR_TIMEOUT_EXPIRED) {
        return false;
    }
    if (XR_FAILED(w)) {
        VR_LOG_ERROR("overlay: xrWaitSwapchainImage (%s): %s", Name(image), ResultName(w));
        return false;
    }
    chain.acquired = false;
    const int slot = chain.pending;
    chain.pending = -1;
    const VkImage target = chain.images[chain.index];
    VkCommandBuffer cmd = chain.cmd;

    vk->vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk->vkBeginCommandBuffer(cmd, &bi);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = target;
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
    copy.imageExtent = {chain.width, chain.height, 1};
    vk->vkCmdCopyBufferToImage(cmd, chain.staging[static_cast<size_t>(slot)].buffer, target,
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
    const VkResult vr =
        queue_lock->With([&] { return vk->vkQueueSubmit(queue, 1, &si, chain.fence); });
    if (vr != VK_SUCCESS) {
        // Nothing was copied: the image goes back as it is (the layer keeps the one before).
        VR_LOG_ERROR("overlay: vkQueueSubmit (%s): %d", Name(image), static_cast<int>(vr));
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        queue_lock->With([&] { return xr.xrReleaseSwapchainImage(chain.handle, &release); });
        return false;
    }
    chain.copying = slot;
    return true;
}

/// The copy in flight: once its fence has signalled (or, `wait`, at most 1 s later), its image
/// is released.
void OverlayImages::Finish(Chain& chain, OverlayImage image, bool wait) {
    const VkResult f = wait ? vk->vkWaitForFences(device, 1, &chain.fence, VK_TRUE, 1'000'000'000)
                            : vk->vkGetFenceStatus(device, chain.fence);
    if (f != VK_SUCCESS) {
        return;
    }
    vk->vkResetFences(device, 1, &chain.fence);
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    const XrResult r =
        queue_lock->With([&] { return Xr().xrReleaseSwapchainImage(chain.handle, &release); });
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("overlay: xrReleaseSwapchainImage (%s): %s", Name(image), ResultName(r));
    } else {
        chain.has_image = true;
    }
    chain.copying = -1;
}

void OverlayImages::Poll() {
    if (!vk) {
        return;
    }
    for (Chain& chain : chains) {
        const auto image = static_cast<OverlayImage>(&chain - chains.data());
        if (chain.handle && chain.copying >= 0) {
            Finish(chain, image, false);
        }
        if (chain.handle && chain.copying < 0 && chain.pending >= 0) {
            Start(chain, image);
        }
    }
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
    if (!vk) {
        return;
    }
    for (Chain& c : chains) {
        DestroyChain(c);
    }
}

void OverlayImages::Shutdown() {
    if (!vk) {
        return;
    }
    for (Chain& c : chains) {
        if (c.copying >= 0) {
            // A copy left in flight (no DestroySwapchains): the GPU is done with it first.
            vk->vkWaitForFences(device, 1, &c.fence, VK_TRUE, 1'000'000'000);
            c.copying = -1;
        }
        for (Staging& st : c.staging) {
            FreeStaging(st);
        }
        if (c.fence) {
            vk->vkDestroyFence(device, c.fence, nullptr);
        }
        c.fence = VK_NULL_HANDLE;
        c.cmd = VK_NULL_HANDLE; // with the pool
        c.pending = -1;
    }
    if (pool) {
        vk->vkDestroyCommandPool(device, pool, nullptr); // and its buffers
    }
    pool = VK_NULL_HANDLE;
    delete vk;
    vk = nullptr;
}

} // namespace PSXR::VR
