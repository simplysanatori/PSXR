// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#if defined(__linux__)
#define VK_USE_PLATFORM_XLIB_KHR
#define VK_USE_PLATFORM_WAYLAND_KHR
#elif defined(_WIN32)
#define VK_USE_PLATFORM_WIN32_KHR
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#endif
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "vr/flat/flat_presenter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <thread>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <utility>

#include "vr/frame_passes.h"
#include "vr/log.h"
#include "vr/ui/png_write.h"
#include "vr/screen_present.h"
#include "vr/settings_keys.h"

namespace PSXR::VR::Flat {

#define PSXR_FLAT_FNS(X)                                                                           \
    X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR)                    \
    X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) X(vkCreateCommandPool) X(vkDestroyCommandPool)   \
    X(vkAllocateCommandBuffers) X(vkResetCommandBuffer) X(vkBeginCommandBuffer)                    \
    X(vkEndCommandBuffer) X(vkCmdPipelineBarrier) X(vkQueueSubmit) X(vkCreateFence)                \
    X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkDeviceWaitIdle) X(vkCreateSemaphore)              \
    X(vkDestroySemaphore) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements)            \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkUnmapMemory)          \
    X(vkCmdCopyImageToBuffer)

namespace {

constexpr uint64_t kWait = 2'000'000'000ull;

// The shared queue's lock for a scope (submits, presents, waits for the device).
struct LockGuard {
    explicit LockGuard(QueueLock& l) : lock(l) { lock.Lock(); }
    ~LockGuard() { lock.Unlock(); }
    LockGuard(const LockGuard&) = delete;
    LockGuard& operator=(const LockGuard&) = delete;
    QueueLock& lock;
};

} // namespace

std::vector<const char*> InstanceExtensions() {
    std::vector<const char*> out{VK_KHR_SURFACE_EXTENSION_NAME};
#if defined(__linux__)
    out.push_back(VK_KHR_XLIB_SURFACE_EXTENSION_NAME);
    out.push_back(VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME);
#elif defined(_WIN32)
    out.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#endif
    return out;
}

int Regions(const Layout& layout, bool stereo, float aspect, uint32_t width, uint32_t height,
            float out[2][4]) {
    const bool two = stereo && layout.flat_3d != Keys::kFlat3DOff;
    const bool full = two && layout.flat_3d == Keys::kFlat3DSideBySide;
    if (aspect <= 0.0f) {
        aspect = 4.0f / 3.0f;
    }
    // The picture's box: one eye's shape, or two side by side at full width.
    const float box = full ? aspect * 2.0f : aspect;
    const float window = height ? static_cast<float>(width) / static_cast<float>(height) : box;
    float w = 1.0f, h = 1.0f;
    if (window > box) {
        w = box / window;
    } else {
        h = window / box;
    }
    const float x = (1.0f - w) * 0.5f, y = (1.0f - h) * 0.5f;
    if (!two) {
        out[0][0] = x, out[0][1] = y, out[0][2] = w, out[0][3] = h;
        return 1;
    }
    const int l = layout.swap_eyes ? 1 : 0;
    out[l][0] = x, out[l][1] = y, out[l][2] = w * 0.5f, out[l][3] = h;
    out[1 - l][0] = x + w * 0.5f, out[1 - l][1] = y, out[1 - l][2] = w * 0.5f, out[1 - l][3] = h;
    return 2;
}

struct FlatPresenter::Impl {
#define PSXR_FLAT_DECLARE(name) PFN_##name name = nullptr;
    PSXR_FLAT_FNS(PSXR_FLAT_DECLARE)
#undef PSXR_FLAT_DECLARE
    PFN_vkDestroySurfaceKHR vkDestroySurfaceKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR vkGetPhysicalDeviceSurfaceCapabilitiesKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR vkGetPhysicalDeviceSurfaceFormatsKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR vkGetPhysicalDeviceSurfacePresentModesKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR vkGetPhysicalDeviceSurfaceSupportKHR = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties = nullptr;
#if defined(__linux__)
    PFN_vkCreateXlibSurfaceKHR vkCreateXlibSurfaceKHR = nullptr;
    PFN_vkCreateWaylandSurfaceKHR vkCreateWaylandSurfaceKHR = nullptr;
#elif defined(_WIN32)
    PFN_vkCreateWin32SurfaceKHR vkCreateWin32SurfaceKHR = nullptr;
#endif

    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    VkQueue queue = VK_NULL_HANDLE;
    QueueLock* queue_lock = nullptr;
    SettingsStore* settings = nullptr;

    FramePasses passes;
    ScreenPresenter screen;
    bool passes_ok = false, screen_ok = false;

    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer before = VK_NULL_HANDLE, after = VK_NULL_HANDLE;
    VkFence acquire_fence = VK_NULL_HANDLE, done_fence = VK_NULL_HANDLE;
    bool done_pending = false; ///< the last frame's submit, its fence not waited yet (one in flight)
    std::vector<VkSemaphore> rendered; ///< per swapchain image: drawn, the present waits on it

    // The window: `present_mutex` is held through Present, SetWindow and ClearWindow.
    std::mutex present_mutex;
    Window window;           ///< present_mutex
    bool window_changed = false;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    std::vector<VkImage> images;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0;
    std::atomic<bool> stale{false}; ///< out of date or suboptimal: made again at the next Present

    // The present (vkQueuePresentKHR) on a thread of its own, so a slow window system (an X server
    // that copies every picture) never holds up the core: while one is under way, the next frames
    // are not drawn for the window. On its own queue when there is one (no wait on the shared lock).
    std::thread present_thread;
    std::mutex present_job_mutex;
    std::condition_variable present_cv;
    bool present_busy = false, present_quit = false; ///< present_job_mutex
    uint32_t present_index = 0;                       ///< present_job_mutex
    VkQueue present_queue = VK_NULL_HANDLE;           ///< the shared queue when VK_NULL_HANDLE
    QueueLock* present_queue_lock = nullptr;          ///< present_queue's (SetPresentQueue)
    unsigned skipped = 0;                             ///< frames not drawn: a present under way

    QueueLock& PresentLock() { return present_queue ? *present_queue_lock : *queue_lock; }
    VkQueue PresentQueue() const { return present_queue ? present_queue : queue; }
    bool PresentBusy() {
        std::scoped_lock lock{present_job_mutex};
        return present_busy;
    }
    void WaitPresentIdle() {
        std::unique_lock lock{present_job_mutex};
        present_cv.wait(lock, [this] { return !present_busy; });
    }
    void PresentLoop() {
        for (;;) {
            uint32_t index = 0;
            VkSwapchainKHR chain = VK_NULL_HANDLE;
            {
                std::unique_lock lock{present_job_mutex};
                present_cv.wait(lock, [this] { return present_quit || present_busy; });
                if (present_quit) {
                    return;
                }
                index = present_index;
                chain = swapchain;
            }
            VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            pi.waitSemaphoreCount = 1;
            pi.pWaitSemaphores = &rendered[index];
            pi.swapchainCount = 1;
            pi.pSwapchains = &chain;
            pi.pImageIndices = &index;
            VkResult r;
            {
                LockGuard guard{PresentLock()};
                r = vkQueuePresentKHR(PresentQueue(), &pi);
            }
            if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) {
                stale = true;
            } else if (r != VK_SUCCESS) {
                VR_LOG_ERROR("flat: vkQueuePresentKHR: %d", static_cast<int>(r));
            }
            {
                std::scoped_lock lock{present_job_mutex};
                present_busy = false;
            }
            present_cv.notify_all();
        }
    }
    double time_wait = 0.0, time_passes = 0.0, time_draw = 0.0, time_present = 0.0; ///< the log's sums
    unsigned timed = 0;
    bool logged_size = false;

    std::mutex game_mutex;
    std::string game; ///< game_mutex

    void DeviceWaitIdle() {
        LockGuard guard{*queue_lock};
        if (present_queue) {
            LockGuard present_guard{*present_queue_lock};
            vkDeviceWaitIdle(device);
        } else {
            vkDeviceWaitIdle(device);
        }
    }
    void DestroySwapchain() {
        if (swapchain) {
            WaitPresentIdle();
            DeviceWaitIdle();
            WaitDone();
            screen.ForgetTargets(images);
            for (VkSemaphore sem : rendered) {
                vkDestroySemaphore(device, sem, nullptr);
            }
            rendered.clear();
            vkDestroySwapchainKHR(device, swapchain, nullptr);
            swapchain = VK_NULL_HANDLE;
            images.clear();
        }
    }
    // The last frame's GPU work is done: its command buffers and the core's images are free.
    void WaitDone() {
        if (done_pending) {
            vkWaitForFences(device, 1, &done_fence, VK_TRUE, kWait);
            vkResetFences(device, 1, &done_fence);
            done_pending = false;
        }
    }
    // ---- Screenshots of the window: the swapchain image as drawn, copied to the CPU ----
    bool can_capture = false;
    std::mutex shot_mutex;
    std::string shot_path;                   ///< shot_mutex: the next Present writes it
    std::function<void(bool)> shot_done;     ///< shot_mutex
    VkCommandBuffer shot_cmd = VK_NULL_HANDLE;

    uint32_t HostMemoryType(uint32_t bits) {
        VkPhysicalDeviceMemoryProperties mp{};
        vkGetPhysicalDeviceMemoryProperties(gpu, &mp);
        for (uint32_t t = 0; t < mp.memoryTypeCount; t++) {
            const auto want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            if ((bits & (1u << t)) && (mp.memoryTypes[t].propertyFlags & want) == want) {
                return t;
            }
        }
        return UINT32_MAX;
    }

    // The drawn image (COLOR_ATTACHMENT_OPTIMAL, left so) to `path` as PNG; waits for the GPU.
    bool Capture(VkImage image, const std::string& path) {
        if (!can_capture || !vkGetPhysicalDeviceMemoryProperties) {
            return false;
        }
        const VkDeviceSize size = VkDeviceSize(width) * height * 4;
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = size;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        if (vkCreateBuffer(device, &bci, nullptr, &buffer) != VK_SUCCESS) {
            return false;
        }
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, buffer, &req);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = HostMemoryType(req.memoryTypeBits);
        bool ok = mai.memoryTypeIndex != UINT32_MAX &&
                  vkAllocateMemory(device, &mai, nullptr, &memory) == VK_SUCCESS &&
                  vkBindBufferMemory(device, buffer, memory, 0) == VK_SUCCESS;
        if (ok) {
            vkResetCommandBuffer(shot_cmd, 0);
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(shot_cmd, &bi);
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(shot_cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {width, height, 1};
            vkCmdCopyImageToBuffer(shot_cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
            b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            vkCmdPipelineBarrier(shot_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            vkEndCommandBuffer(shot_cmd);
            ok = Submit(shot_cmd, acquire_fence) &&
                 vkWaitForFences(device, 1, &acquire_fence, VK_TRUE, kWait) == VK_SUCCESS;
            vkResetFences(device, 1, &acquire_fence);
        }
        void* data = nullptr;
        if (ok && vkMapMemory(device, memory, 0, size, 0, &data) == VK_SUCCESS) {
            std::vector<uint8_t> rgba(static_cast<size_t>(size));
            const auto* px = static_cast<const uint8_t*>(data);
            const bool bgr = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
            for (size_t i = 0; i < rgba.size(); i += 4) {
                rgba[i] = px[i + (bgr ? 2 : 0)];
                rgba[i + 1] = px[i + 1];
                rgba[i + 2] = px[i + (bgr ? 0 : 2)];
                rgba[i + 3] = 255;
            }
            vkUnmapMemory(device, memory);
            ok = Png::Write(path, rgba, width, height);
        } else {
            ok = false;
        }
        vkDestroyBuffer(device, buffer, nullptr);
        if (memory) {
            vkFreeMemory(device, memory, nullptr);
        }
        return ok;
    }

    void DestroySurface() {
        DestroySwapchain();
        if (surface) {
            vkDestroySurfaceKHR(instance, surface, nullptr);
            surface = VK_NULL_HANDLE;
        }
    }

    bool MakeSurface() {
        VkResult r = VK_ERROR_INITIALIZATION_FAILED;
#if defined(__linux__)
        if (window.type == Window::Type::Xlib && vkCreateXlibSurfaceKHR) {
            VkXlibSurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR};
            ci.dpy = static_cast<Display*>(window.display);
            ci.window = static_cast<::Window>(reinterpret_cast<uintptr_t>(window.window));
            r = vkCreateXlibSurfaceKHR(instance, &ci, nullptr, &surface);
        } else if (window.type == Window::Type::Wayland && vkCreateWaylandSurfaceKHR) {
            VkWaylandSurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR};
            ci.display = static_cast<wl_display*>(window.display);
            ci.surface = static_cast<wl_surface*>(window.window);
            r = vkCreateWaylandSurfaceKHR(instance, &ci, nullptr, &surface);
        }
#elif defined(_WIN32)
        if (window.type == Window::Type::Win32 && vkCreateWin32SurfaceKHR) {
            VkWin32SurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
            ci.hinstance = GetModuleHandleW(nullptr);
            ci.hwnd = static_cast<HWND>(window.window);
            r = vkCreateWin32SurfaceKHR(instance, &ci, nullptr, &surface);
        }
#endif
        if (r != VK_SUCCESS) {
            VR_LOG_ERROR("flat: no surface for the window (%d)", static_cast<int>(r));
            surface = VK_NULL_HANDLE;
            return false;
        }
        VkBool32 supported = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(gpu, queue_family, surface, &supported);
        if (!supported) {
            VR_LOG_ERROR("flat: the shared queue cannot present to the window");
            DestroySurface();
            return false;
        }
        return true;
    }

    bool MakeSwapchain() {
        WaitPresentIdle(); // the old chain is the next create's oldSwapchain
        VkSurfaceCapabilitiesKHR caps{};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps) != VK_SUCCESS) {
            return false;
        }
        VkExtent2D extent = caps.currentExtent;
        if (extent.width == 0xFFFFFFFFu) {
            extent = {window.width, window.height};
        }
        extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
        if (extent.width == 0 || extent.height == 0) {
            return false; // minimised
        }
        uint32_t count = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(count);
        vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats.data());
        VkSurfaceFormatKHR chosen = formats.empty() ? VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR} : formats[0];
        // sRGB like the headset's chain: the screen pass writes linear light into it.
        for (const VkFormat want : {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB}) {
            for (const VkSurfaceFormatKHR& f : formats) {
                if (f.format == want && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                    chosen = f;
                    goto found;
                }
            }
        }
    found:
        uint32_t nmodes = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &nmodes, nullptr);
        std::vector<VkPresentModeKHR> modes(nmodes);
        vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &nmodes, modes.data());
        // The core keeps its own pace: a present never waits for the display.
        VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
        for (const VkPresentModeKHR want : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR}) {
            if (std::find(modes.begin(), modes.end(), want) != modes.end()) {
                mode = want;
                break;
            }
        }
        VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        ci.surface = surface;
        ci.minImageCount = std::max(caps.minImageCount, 3u);
        if (caps.maxImageCount) {
            ci.minImageCount = std::min(ci.minImageCount, caps.maxImageCount);
        }
        ci.imageFormat = chosen.format;
        ci.imageColorSpace = chosen.colorSpace;
        ci.imageExtent = extent;
        ci.imageArrayLayers = 1;
        ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        // Screenshots of the window (RequestScreenshot) copy from it.
        can_capture = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
        if (can_capture) {
            ci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        }
        ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                              ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                              : caps.currentTransform;
        ci.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                                ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        ci.presentMode = mode;
        ci.clipped = VK_TRUE;
        ci.oldSwapchain = swapchain;
        VkSwapchainKHR made = VK_NULL_HANDLE;
        const VkResult r = vkCreateSwapchainKHR(device, &ci, nullptr, &made);
        DestroySwapchain(); // the old one, retired by the new one's create
        if (r != VK_SUCCESS) {
            VR_LOG_ERROR("flat: vkCreateSwapchainKHR %ux%u: %d", extent.width, extent.height,
                         static_cast<int>(r));
            return false;
        }
        swapchain = made;
        uint32_t n = 0;
        vkGetSwapchainImagesKHR(device, swapchain, &n, nullptr);
        images.resize(n);
        vkGetSwapchainImagesKHR(device, swapchain, &n, images.data());
        format = chosen.format;
        width = extent.width;
        height = extent.height;
        stale = false;
        rendered.assign(n, VK_NULL_HANDLE);
        for (VkSemaphore& sem : rendered) {
            VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            vkCreateSemaphore(device, &sci, nullptr, &sem);
        }
        if (!screen.AddTargets(images, format, width, height)) {
            VR_LOG_ERROR("flat: the screen pass cannot draw into the window's images");
            DestroySwapchain();
            return false;
        }
        VR_LOG_INFO("flat: swapchain %ux%u, %u images, format %d, present mode %d", width, height, n,
                    static_cast<int>(format), static_cast<int>(mode));
        return true;
    }

    bool Submit(VkCommandBuffer cmd, VkFence fence, VkSemaphore signal = VK_NULL_HANDLE) {
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        si.signalSemaphoreCount = signal ? 1 : 0;
        si.pSignalSemaphores = &signal;
        LockGuard guard{*queue_lock};
        return vkQueueSubmit(queue, 1, &si, fence) == VK_SUCCESS;
    }

    // The swapchain image from `from` to `to` (one command buffer, its own submit).
    bool Transition(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                    VkFence fence, VkSemaphore signal = VK_NULL_HANDLE) {
        vkResetCommandBuffer(cmd, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkPipelineStageFlags src = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkPipelineStageFlags dst = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        if (to == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
            b.srcAccessMask = 0;
            b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
        } else {
            b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            b.dstAccessMask = 0;
            dst = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        }
        vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
        vkEndCommandBuffer(cmd);
        return Submit(cmd, fence, signal);
    }
};

FlatPresenter::FlatPresenter() : d(std::make_unique<Impl>()) {}

FlatPresenter::~FlatPresenter() {
    Shutdown();
}

bool FlatPresenter::Init(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
                         VkDevice device, uint32_t queue_family, VkQueue queue,
                         QueueLock* queue_lock, SettingsStore* settings) {
    Impl& s = *d;
    s.instance = instance;
    s.gpu = gpu;
    s.device = device;
    s.queue_family = queue_family;
    s.queue = queue;
    s.queue_lock = queue_lock;
    s.settings = settings;
    auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    bool ok = gdpa != nullptr;
#define PSXR_FLAT_LOAD(name)                                                                       \
    s.name = reinterpret_cast<PFN_##name>(gdpa ? gdpa(device, #name) : nullptr);                   \
    if (!s.name) {                                                                                 \
        VR_LOG_ERROR("flat: no " #name);                                                           \
        ok = false;                                                                                \
    }
    PSXR_FLAT_FNS(PSXR_FLAT_LOAD)
#undef PSXR_FLAT_LOAD
#define PSXR_FLAT_INSTANCE(name) s.name = reinterpret_cast<PFN_##name>(gipa(instance, #name));
    PSXR_FLAT_INSTANCE(vkDestroySurfaceKHR)
    PSXR_FLAT_INSTANCE(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
    PSXR_FLAT_INSTANCE(vkGetPhysicalDeviceSurfaceFormatsKHR)
    PSXR_FLAT_INSTANCE(vkGetPhysicalDeviceSurfacePresentModesKHR)
    PSXR_FLAT_INSTANCE(vkGetPhysicalDeviceSurfaceSupportKHR)
    PSXR_FLAT_INSTANCE(vkGetPhysicalDeviceMemoryProperties)
#if defined(__linux__)
    PSXR_FLAT_INSTANCE(vkCreateXlibSurfaceKHR)
    PSXR_FLAT_INSTANCE(vkCreateWaylandSurfaceKHR)
#elif defined(_WIN32)
    PSXR_FLAT_INSTANCE(vkCreateWin32SurfaceKHR)
#endif
#undef PSXR_FLAT_INSTANCE
    if (!s.vkDestroySurfaceKHR || !s.vkGetPhysicalDeviceSurfaceCapabilitiesKHR) {
        VR_LOG_ERROR("flat: the instance has no VK_KHR_surface");
        ok = false;
    }
    if (!ok) {
        return false;
    }
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = queue_family;
    ok &= s.vkCreateCommandPool(device, &pci, nullptr, &s.pool) == VK_SUCCESS;
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = s.pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 3;
    VkCommandBuffer cmds[3] = {};
    ok = ok && s.vkAllocateCommandBuffers(device, &ai, cmds) == VK_SUCCESS;
    s.before = cmds[0];
    s.after = cmds[1];
    s.shot_cmd = cmds[2];
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    ok &= s.vkCreateFence(device, &fci, nullptr, &s.acquire_fence) == VK_SUCCESS;
    ok &= s.vkCreateFence(device, &fci, nullptr, &s.done_fence) == VK_SUCCESS;
    s.screen_ok = ok && s.screen.Init(gipa, instance, gpu, device, queue_family, queue, queue_lock);
    s.passes_ok = s.screen_ok && s.passes.Init(gipa, instance, gpu, device, queue_family, queue, queue_lock);
    if (!s.screen_ok) {
        VR_LOG_ERROR("flat: no screen pass");
        Shutdown();
        return false;
    }
    s.present_quit = false;
    s.present_thread = std::thread([&s] { s.PresentLoop(); });
    return true;
}

void FlatPresenter::Shutdown() {
    Impl& s = *d;
    if (!s.device) {
        return;
    }
    {
        std::scoped_lock lock{s.present_mutex};
        s.DestroySurface();
        s.window = {};
    }
    if (s.present_thread.joinable()) {
        {
            std::scoped_lock lock{s.present_job_mutex};
            s.present_quit = true;
        }
        s.present_cv.notify_all();
        s.present_thread.join();
    }
    if (s.vkDeviceWaitIdle) {
        LockGuard guard{*s.queue_lock};
        s.vkDeviceWaitIdle(s.device);
    }
    s.passes.Shutdown();
    s.screen.Shutdown();
    if (s.acquire_fence) {
        s.vkDestroyFence(s.device, s.acquire_fence, nullptr);
    }
    if (s.done_fence) {
        s.vkDestroyFence(s.device, s.done_fence, nullptr);
    }
    if (s.pool) {
        s.vkDestroyCommandPool(s.device, s.pool, nullptr);
    }
    s.acquire_fence = s.done_fence = VK_NULL_HANDLE;
    s.pool = VK_NULL_HANDLE;
    s.screen_ok = s.passes_ok = false;
    s.device = VK_NULL_HANDLE;
}

void FlatPresenter::SetWindow(const Window& window) {
    Impl& s = *d;
    std::scoped_lock lock{s.present_mutex};
    const bool same_window = window.type == s.window.type && window.display == s.window.display &&
                             window.window == s.window.window;
    if (same_window && window.width == s.window.width && window.height == s.window.height) {
        return;
    }
    if (!same_window) {
        s.DestroySurface();
        s.window_changed = true;
    } else {
        s.stale = true; // a new size
    }
    s.window = window;
}

void FlatPresenter::ClearWindow() {
    Impl& s = *d;
    std::scoped_lock lock{s.present_mutex};
    s.DestroySurface();
    s.window = {};
    s.window_changed = false;
}

void FlatPresenter::SetZBuffer(const ZBufferSettings& settings) {
    d->passes.SetZBuffer(settings);
}

void FlatPresenter::SetPresentQueue(VkQueue queue, QueueLock* lock) {
    d->present_queue = lock ? queue : VK_NULL_HANDLE;
    d->present_queue_lock = lock;
}

void FlatPresenter::RequestScreenshot(const std::string& path, std::function<void(bool)> done) {
    std::scoped_lock lock{d->shot_mutex};
    if (d->shot_done) {
        d->shot_done(false); // replaced by this one
    }
    d->shot_path = path;
    d->shot_done = std::move(done);
}

void FlatPresenter::SetGame(const std::string& key) {
    std::scoped_lock lock{d->game_mutex};
    d->game = key;
}

bool FlatPresenter::Present(const CoreFrame& frame) {
    Impl& s = *d;
    if (!s.screen_ok || !frame.HasPicture()) {
        return false;
    }
    std::scoped_lock lock{s.present_mutex};
    bool waited = false;
    if (!PresentLocked(frame, &waited)) {
        // Not shown: the frame's semaphores are still waited, so the core may signal them again.
        if (!waited && frame.wait_semaphore_count > 0) {
            std::vector<VkPipelineStageFlags> stages(frame.wait_semaphore_count,
                                                     VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            si.waitSemaphoreCount = frame.wait_semaphore_count;
            si.pWaitSemaphores = frame.wait_semaphores;
            si.pWaitDstStageMask = stages.data();
            LockGuard guard{*s.queue_lock};
            s.vkQueueSubmit(s.queue, 1, &si, VK_NULL_HANDLE);
        }
        return false;
    }
    return true;
}

bool FlatPresenter::PresentLocked(const CoreFrame& frame, bool* waited) {
    Impl& s = *d;
    if (s.window.type == Window::Type::NoWindow) {
        return false;
    }
    if (!s.surface && !s.MakeSurface()) {
        s.window = {}; // logged; a new SetWindow tries again
        return false;
    }
    if ((!s.swapchain || s.stale) && !s.MakeSwapchain()) {
        return false;
    }
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::time_point a, Clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    const Clock::time_point t0 = Clock::now();
    // A present still under way: this frame is not drawn for the window (the core goes on).
    if (s.PresentBusy()) {
        s.skipped++;
        return false;
    }
    // One frame in flight, as the headset's: the one before is done before its command buffers
    // are recorded again.
    s.WaitDone();
    const Clock::time_point t1 = Clock::now();
    std::string game;
    {
        std::scoped_lock game_lock{s.game_mutex};
        game = s.game;
    }
    // The headset's order (Runtime::SubmitFrame): Z-Buffer 3D's eyes, then Super Resolution and
    // the Shader. No head here: no Window Parallax, and the eyes held to the picture's own limit.
    CoreFrame eyes = frame;
    if (s.passes_ok) {
        eyes = s.passes.MakeEyes(frame, 0.0f, 1.0f);
    }
    CoreFrame shaded;
    const CoreFrame& shown = s.passes_ok && s.passes.Shade(eyes, s.settings, game, &shaded) ? shaded : eyes;
    // A pass that drew waited on the frame's semaphores (its output has none).
    *waited = shown.color.image != frame.color.image;
    const Clock::time_point t2 = Clock::now();
    // A test of the cost (PSXR_FLAT_NO_WINDOW=1): the passes run, nothing goes to the window.
    static const bool no_window = std::getenv("PSXR_FLAT_NO_WINDOW") != nullptr;
    if (no_window) {
        presented++;
        return true;
    }

    uint32_t index = 0;
    VkResult r = s.vkAcquireNextImageKHR(s.device, s.swapchain, kWait, VK_NULL_HANDLE, s.acquire_fence, &index);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        s.stale = true;
        return false;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        VR_LOG_ERROR("flat: vkAcquireNextImageKHR: %d", static_cast<int>(r));
        return false;
    }
    if (r == VK_SUBOPTIMAL_KHR) {
        s.stale = true;
    }
    s.vkWaitForFences(s.device, 1, &s.acquire_fence, VK_TRUE, kWait);
    s.vkResetFences(s.device, 1, &s.acquire_fence);
    const VkImage target = s.images[index];

    // Flat 3D's layout as the store has it now.
    Layout layout;
    if (s.settings) {
        layout.flat_3d = static_cast<int>(s.settings->GetInt(Keys::kFlat3D, Keys::kFlat3DDefault));
        layout.swap_eyes = s.settings->GetBool(Keys::kFlatSwapEyes, Keys::kFlatSwapEyesDefault);
    }
    const PixelRect right = shown.RectOf(Eye::Right);
    const bool stereo = shown.stereo && !right.Empty();
    float regions_f[2][4] = {};
    const int n = Regions(layout, stereo, shown.aspect, s.width, s.height, regions_f);
    ScreenPresenter::Region regions[2];
    for (int i = 0; i < 2; i++) {
        regions[i] = {regions_f[i][0], regions_f[i][1], regions_f[i][2], regions_f[i][3]};
    }

    bool ok = s.Transition(s.before, target, VK_IMAGE_LAYOUT_UNDEFINED,
                           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_NULL_HANDLE);
    ok = ok && s.screen.Draw(shown, target, regions, n == 2);
    *waited = *waited || ok;
    {
        std::string path;
        std::function<void(bool)> done;
        {
            std::scoped_lock shot_lock{s.shot_mutex};
            path = std::exchange(s.shot_path, {});
            done = std::exchange(s.shot_done, {});
        }
        if (!path.empty()) {
            const bool shot = ok && s.Capture(target, path);
            VR_LOG_INFO("flat: screenshot %s %ux%u: %s", path.c_str(), s.width, s.height, shot ? "written" : "FAILED");
            if (done) {
                done(shot);
            }
        }
    }
    ok = ok && s.Transition(s.after, target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, s.done_fence, s.rendered[index]);
    if (!ok) {
        VR_LOG_ERROR("flat: drawing the frame failed");
        LockGuard guard{*s.queue_lock};
        s.vkDeviceWaitIdle(s.device);
        s.vkResetFences(s.device, 1, &s.done_fence);
        return false;
    }
    // The core draws its next frame meanwhile: the shared queue keeps the order (the headset's
    // way, Runtime::SubmitFrame); the next Present waits for this one first.
    s.done_pending = true;
    const Clock::time_point t3 = Clock::now();
    {
        std::scoped_lock lock{s.present_job_mutex};
        s.present_index = index;
        s.present_busy = true;
    }
    s.present_cv.notify_all();
    const Clock::time_point t4 = Clock::now();
    s.time_wait += ms(t0, t1);
    s.time_passes += ms(t1, t2);
    s.time_draw += ms(t2, t3);
    (void)t4;
    s.timed++;
    if (s.timed == 600) {
        // Where a Present's time goes, on the presenting thread (the core's): the GPU's last frame,
        // the passes, the acquire and the drawing's submits, the present call.
        VR_LOG_INFO("flat: per frame %.2f ms waiting for the last one, %.2f ms passes, %.2f ms acquire and draw "
                    "(the present on its own thread); %u frames not drawn, a present under way",
                    s.time_wait / s.timed, s.time_passes / s.timed, s.time_draw / s.timed, s.skipped);
        s.skipped = 0;
        s.time_wait = s.time_passes = s.time_draw = s.time_present = 0.0;
        s.timed = 0;
    }
    if (!s.logged_size || presented % 600 == 0) {
        s.logged_size = true;
        VR_LOG_INFO("flat: picture %ux%u%s (layout %d%s) in %ux%u, %llu shown", shown.eye_rect[0].width,
                    shown.eye_rect[0].height, stereo ? " stereo" : "", layout.flat_3d,
                    layout.swap_eyes ? ", swapped" : "", s.width, s.height,
                    static_cast<unsigned long long>(presented));
    }
    presented++;
    return true;
}

void FlatPresenter::CoreStopped() {
    Impl& s = *d;
    std::scoped_lock lock{s.present_mutex};
    s.WaitDone();
    s.screen.Idle();
    if (s.passes_ok) {
        s.passes.CoreStopped();
        s.passes.ResetHistory();
    }
}

} // namespace PSXR::VR::Flat
