// Mock OpenXR runtime, Vulkan side (xrmock_gfx.h): XR_KHR_vulkan_enable2.
// Ported from GalaxyFrame's tools/xrmock (Unlicense).
// The instance and device are made with the app's own vkGetInstanceProcAddr
// (no libvulkan link); swapchain images are VkImages on the app's device.
// At each release the mock checks that the GPU had finished the app's work
// (SteamVR on the Frame shows a released image at once, finished or not):
// it waits for the app's queue to go idle and reports a release that had to
// wait (the app released before its GPU work was done).
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#define XR_USE_GRAPHICS_API_VULKAN
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include "xrmock_gfx.h"

static PFN_vkGetInstanceProcAddr gGipa;
static VkInstance gInstance;
static VkPhysicalDevice gPhys;
static VkDevice gDevice;
static VkQueue gQueue;
static uint32_t gQueueFamily;
static PFN_vkGetDeviceProcAddr gGdpa;
static int gReqCalled;  // xrGetVulkanGraphicsRequirements2KHR was called (on this instance)

void mock_vk_instance_made(void) { gReqCalled = 0; }  // AzaharFrame flat2

#define DEV(name) ((PFN_##name)gGdpa(gDevice, #name))
#define INST(name) ((PFN_##name)gGipa(gInstance, #name))

static int ownsBinding(XrStructureType t) { return t == XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR; }

static int describeBinding(const XrBaseInStructure* n, char* out, size_t cap) {
    const XrGraphicsBindingVulkan2KHR* b = (const XrGraphicsBindingVulkan2KHR*)n;
    if (!gReqCalled) mock_error("createSession before xrGetVulkanGraphicsRequirements2KHR");
    int ok = b->instance == gInstance && b->physicalDevice == gPhys && b->device == gDevice;
    if (gDevice && b->device == gDevice) {
        gGdpa = (PFN_vkGetDeviceProcAddr)gGipa(gInstance, "vkGetDeviceProcAddr");
        DEV(vkGetDeviceQueue)(gDevice, b->queueFamilyIndex, b->queueIndex, &gQueue);
        gQueueFamily = b->queueFamilyIndex;
    }
    return snprintf(out, cap, "binding=VULKAN2 handles=%s queueFamily=%u queueIndex=%u", ok ? "made-by-runtime" : "FOREIGN", b->queueFamilyIndex,
                    b->queueIndex);
}

static XrResult XRAPI_CALL vkRequirements(XrInstance i, XrSystemId s, XrGraphicsRequirementsVulkanKHR* r) {
    (void)i;
    (void)s;
    gReqCalled = 1;
    // As SteamVR: instances of Vulkan 1.0 to 1.2.
    r->minApiVersionSupported = XR_MAKE_VERSION(1, 0, 0);
    r->maxApiVersionSupported = XR_MAKE_VERSION(1, 2, 0);
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL vkCreateInstanceXr(XrInstance i, const XrVulkanInstanceCreateInfoKHR* ci, VkInstance* out, VkResult* vr) {
    (void)i;
    gGipa = ci->pfnGetInstanceProcAddr;
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)gGipa(VK_NULL_HANDLE, "vkCreateInstance");
    const VkApplicationInfo* app = ci->vulkanCreateInfo->pApplicationInfo;
    if (app && app->apiVersion > VK_API_VERSION_1_2) {
        mock_error("instance apiVersion above 1.2");
        *vr = VK_ERROR_INCOMPATIBLE_DRIVER;
        return XR_SUCCESS;
    }
    *vr = create(ci->vulkanCreateInfo, ci->vulkanAllocator, out);
    gInstance = *out;
    gGdpa = NULL; // PSXR desktop: a second instance in the process (VR again after Flat) has its own
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL vkGetDevice(XrInstance i, const XrVulkanGraphicsDeviceGetInfoKHR* gi, VkPhysicalDevice* out) {
    (void)i;
    PFN_vkEnumeratePhysicalDevices en = (PFN_vkEnumeratePhysicalDevices)gGipa(gi->vulkanInstance, "vkEnumeratePhysicalDevices");
    // PSXR: MOCK_XR_GPU=<n>, the headset on another GPU than the first (a PC with two).
    VkPhysicalDevice d[8] = {VK_NULL_HANDLE};
    uint32_t n = 8;
    VkResult r = en(gi->vulkanInstance, &n, d);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || n == 0) return XR_ERROR_RUNTIME_FAILURE;
    const char* gpu = getenv("MOCK_XR_GPU");
    const uint32_t want = gpu ? (uint32_t)atoi(gpu) : 0;
    gPhys = *out = d[want < n ? want : 0];
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL vkCreateDeviceXr(XrInstance i, const XrVulkanDeviceCreateInfoKHR* ci, VkDevice* out, VkResult* vr) {
    (void)i;
    PFN_vkCreateDevice create = (PFN_vkCreateDevice)ci->pfnGetInstanceProcAddr(gInstance, "vkCreateDevice");
    *vr = create(ci->vulkanPhysicalDevice, ci->vulkanCreateInfo, ci->vulkanAllocator, out);
    gDevice = *out;
    gGdpa = NULL; // the new device's dispatch
    return XR_SUCCESS;
}

static PFN_xrVoidFunction getProc(const char* name) {
    if (!strcmp(name, "xrGetVulkanGraphicsRequirements2KHR")) return (PFN_xrVoidFunction)vkRequirements;
    if (!strcmp(name, "xrCreateVulkanInstanceKHR")) return (PFN_xrVoidFunction)vkCreateInstanceXr;
    if (!strcmp(name, "xrGetVulkanGraphicsDevice2KHR")) return (PFN_xrVoidFunction)vkGetDevice;
    if (!strcmp(name, "xrCreateVulkanDeviceKHR")) return (PFN_xrVoidFunction)vkCreateDeviceXr;
    return NULL;
}

// As SteamVR offers them on the Frame.
static const int64_t kFormats[] = {VK_FORMAT_R8G8B8A8_SRGB,   VK_FORMAT_B8G8R8A8_SRGB,    VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                                   VK_FORMAT_D32_SFLOAT,      VK_FORMAT_D16_UNORM,        VK_FORMAT_D24_UNORM_S8_UINT,   VK_FORMAT_D32_SFLOAT_S8_UINT};

static int formats(const int64_t** list) {
    // PSXR: MOCK_XR_FORMATS=<VkFormat>,...: another runtime's list, in its order (50,44: BGRA only).
    static int64_t given[16];
    static int count = -1;
    if (count < 0) {
        count = 0;
        const char* env = getenv("MOCK_XR_FORMATS");
        while (env && *env && count < 16) {
            given[count++] = atoi(env);
            env = strchr(env, ',');
            if (env) env++;
        }
    }
    if (count > 0) {
        *list = given;
        return count;
    }
    *list = kFormats;
    return (int)(sizeof(kFormats) / sizeof(kFormats[0]));
}

static int64_t formatOf(MockFormatKind kind) {
    switch (kind) {
    case MOCK_FMT_EYE:
    case MOCK_FMT_UI: return VK_FORMAT_R8G8B8A8_SRGB;
    case MOCK_FMT_MOTION: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case MOCK_FMT_DEPTH: return VK_FORMAT_D24_UNORM_S8_UINT;
    }
    return VK_FORMAT_R8G8B8A8_SRGB;
}

static void* createImages(int64_t format, uint64_t usage, int width, int height, int mips, int count, int layers) {
    if (!gDevice) return NULL;
    if (!gGdpa) gGdpa = (PFN_vkGetDeviceProcAddr)gGipa(gInstance, "vkGetDeviceProcAddr");
    // PSXR vr-menu: the images, then their memory (destroyImages).
    VkImage* images = (VkImage*)calloc((size_t)count * 2, sizeof(VkImage));
    VkDeviceMemory* memory = (VkDeviceMemory*)(images + count);
    int depth = format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_D16_UNORM || format == VK_FORMAT_D32_SFLOAT_S8_UINT;
    VkImageUsageFlags u = 0;
    if (usage & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) u |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (usage & XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) u |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (usage & XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT) u |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (usage & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) u |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (usage & XR_SWAPCHAIN_USAGE_SAMPLED_BIT) u |= VK_IMAGE_USAGE_SAMPLED_BIT;
    // The compositor samples every image; the mock reads them back for dumps.
    u |= VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkPhysicalDeviceMemoryProperties mp;
    INST(vkGetPhysicalDeviceMemoryProperties)(gPhys, &mp);
    for (int i = 0; i < count; i++) {
        VkImageCreateInfo ci;
        memset(&ci, 0, sizeof(ci));
        ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = (VkFormat)format;
        ci.extent.width = (uint32_t)width;
        ci.extent.height = (uint32_t)height;
        ci.extent.depth = 1;
        ci.mipLevels = (uint32_t)mips;
        ci.arrayLayers = (uint32_t)(layers > 1 ? layers : 1);
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = u;
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (DEV(vkCreateImage)(gDevice, &ci, NULL, &images[i]) != VK_SUCCESS) {
            fprintf(stderr, "xrmock: vkCreateImage failed\n");
            continue;
        }
        VkMemoryRequirements req;
        DEV(vkGetImageMemoryRequirements)(gDevice, images[i], &req);
        uint32_t type = 0;
        int found = 0;
        for (uint32_t t = 0; t < mp.memoryTypeCount && !found; t++) {
            if ((req.memoryTypeBits & (1u << t)) && (mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                type = t;
                found = 1;
            }
        }
        for (uint32_t t = 0; t < mp.memoryTypeCount && !found; t++) {
            if (req.memoryTypeBits & (1u << t)) {
                type = t;
                found = 1;
            }
        }
        VkMemoryAllocateInfo ai;
        memset(&ai, 0, sizeof(ai));
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = type;
        VkDeviceMemory mem;
        if (DEV(vkAllocateMemory)(gDevice, &ai, NULL, &mem) == VK_SUCCESS) {
            DEV(vkBindImageMemory)(gDevice, images[i], mem, 0);
            memory[i] = mem;
        }
    }
    // As a runtime hands them out: color images in COLOR_ATTACHMENT_OPTIMAL,
    // depth in DEPTH_STENCIL_ATTACHMENT_OPTIMAL (XR_KHR_vulkan_enable2).
    if (gQueue) {
        VkCommandPoolCreateInfo pci;
        memset(&pci, 0, sizeof(pci));
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.queueFamilyIndex = gQueueFamily;
        VkCommandPool pool;
        DEV(vkCreateCommandPool)(gDevice, &pci, NULL, &pool);
        VkCommandBufferAllocateInfo ai;
        memset(&ai, 0, sizeof(ai));
        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool = pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkCommandBuffer cb;
        DEV(vkAllocateCommandBuffers)(gDevice, &ai, &cb);
        VkCommandBufferBeginInfo bi;
        memset(&bi, 0, sizeof(bi));
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        DEV(vkBeginCommandBuffer)(cb, &bi);
        for (int i = 0; i < count; i++) {
            VkImageMemoryBarrier b;
            memset(&b, 0, sizeof(b));
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.dstAccessMask = depth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = images[i];
            b.subresourceRange.aspectMask = depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
            b.subresourceRange.levelCount = (uint32_t)mips;
            b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS; // every layer handed out in COLOR_ATTACHMENT_OPTIMAL
            DEV(vkCmdPipelineBarrier)(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
        }
        DEV(vkEndCommandBuffer)(cb);
        VkSubmitInfo si;
        memset(&si, 0, sizeof(si));
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        DEV(vkQueueSubmit)(gQueue, 1, &si, VK_NULL_HANDLE);
        DEV(vkQueueWaitIdle)(gQueue);
        DEV(vkDestroyCommandPool)(gDevice, pool, NULL);
    }
    return images;
}

static void destroyImages(void* images, int count) {
    if (!images || !gDevice) return;
    VkImage* im = (VkImage*)images;
    VkDeviceMemory* memory = (VkDeviceMemory*)(im + count);
    for (int i = 0; i < count; i++) {
        if (im[i]) DEV(vkDestroyImage)(gDevice, im[i], NULL);
        if (memory[i]) DEV(vkFreeMemory)(gDevice, memory[i], NULL);
    }
    free(images);
}

static XrResult fillImages(void* images, int count, XrSwapchainImageBaseHeader* out) {
    const VkImage* im = (const VkImage*)images;
    XrSwapchainImageVulkan2KHR* v = (XrSwapchainImageVulkan2KHR*)out;
    for (int i = 0; i < count; i++) {
        if (v[i].type != XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR) return XR_ERROR_VALIDATION_FAILURE;
        v[i].image = im[i];
    }
    return XR_SUCCESS;
}

// How long the app's queue took to go idle at a release (ms).
static double releaseWaitMs(void) {
    if (!gQueue) return 0.0;
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    DEV(vkQueueWaitIdle)(gQueue);
    clock_gettime(CLOCK_MONOTONIC, &b);
    return (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6;
}

// Copies image `index` to a host buffer on the app's queue.  The image is in
// COLOR_ATTACHMENT_OPTIMAL (the layout an app releases it in).  Debug only:
// it submits on the app's queue from the caller's thread.
static int readImage(void* images, int index, int w, int h, int layers, int64_t format, uint8_t* rgba) {
    if (layers < 1) layers = 1;
    int bgra = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
    if (!gQueue || !images || !(bgra || format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM)) return -1;
    VkImage image = ((const VkImage*)images)[index];
    VkDeviceSize size = (VkDeviceSize)w * (VkDeviceSize)h * 4 * (VkDeviceSize)layers;
    VkBufferCreateInfo bci;
    memset(&bci, 0, sizeof(bci));
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buf;
    if (DEV(vkCreateBuffer)(gDevice, &bci, NULL, &buf) != VK_SUCCESS) return -1;
    VkMemoryRequirements req;
    DEV(vkGetBufferMemoryRequirements)(gDevice, buf, &req);
    VkPhysicalDeviceMemoryProperties mp;
    INST(vkGetPhysicalDeviceMemoryProperties)(gPhys, &mp);
    uint32_t type = UINT32_MAX;
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t t = 0; t < mp.memoryTypeCount; t++) {
        if ((req.memoryTypeBits & (1u << t)) && (mp.memoryTypes[t].propertyFlags & want) == want) {
            type = t;
            break;
        }
    }
    int rc = -1;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    if (type != UINT32_MAX) {
        VkMemoryAllocateInfo ai;
        memset(&ai, 0, sizeof(ai));
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = type;
        if (DEV(vkAllocateMemory)(gDevice, &ai, NULL, &mem) == VK_SUCCESS) {
            DEV(vkBindBufferMemory)(gDevice, buf, mem, 0);
            VkCommandPoolCreateInfo pci;
            memset(&pci, 0, sizeof(pci));
            pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            pci.queueFamilyIndex = gQueueFamily;
            DEV(vkCreateCommandPool)(gDevice, &pci, NULL, &pool);
            VkCommandBufferAllocateInfo cai;
            memset(&cai, 0, sizeof(cai));
            cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cai.commandPool = pool;
            cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cai.commandBufferCount = 1;
            VkCommandBuffer cb;
            DEV(vkAllocateCommandBuffers)(gDevice, &cai, &cb);
            VkCommandBufferBeginInfo bi;
            memset(&bi, 0, sizeof(bi));
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            DEV(vkBeginCommandBuffer)(cb, &bi);
            VkImageMemoryBarrier b;
            memset(&b, 0, sizeof(b));
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image;
            b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            b.subresourceRange.levelCount = 1;
            b.subresourceRange.layerCount = (uint32_t)layers;
            DEV(vkCmdPipelineBarrier)(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
            VkBufferImageCopy cp;
            memset(&cp, 0, sizeof(cp));
            cp.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            cp.imageSubresource.layerCount = (uint32_t)layers; // layer after layer: one below the other
            cp.imageExtent.width = (uint32_t)w;
            cp.imageExtent.height = (uint32_t)h;
            cp.imageExtent.depth = 1;
            DEV(vkCmdCopyImageToBuffer)(cb, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &cp);
            b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            DEV(vkCmdPipelineBarrier)(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
            DEV(vkEndCommandBuffer)(cb);
            VkSubmitInfo si;
            memset(&si, 0, sizeof(si));
            si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cb;
            DEV(vkQueueSubmit)(gQueue, 1, &si, VK_NULL_HANDLE);
            DEV(vkQueueWaitIdle)(gQueue);
            void* map = NULL;
            if (DEV(vkMapMemory)(gDevice, mem, 0, VK_WHOLE_SIZE, 0, &map) == VK_SUCCESS) {
                memcpy(rgba, map, (size_t)size);
                DEV(vkUnmapMemory)(gDevice, mem);
                if (bgra) {
                    for (VkDeviceSize i = 0; i < size; i += 4) {
                        uint8_t t = rgba[i];
                        rgba[i] = rgba[i + 2];
                        rgba[i + 2] = t;
                    }
                }
                rc = 0;
            }
        }
    }
    if (pool) DEV(vkDestroyCommandPool)(gDevice, pool, NULL);
    if (mem) DEV(vkFreeMemory)(gDevice, mem, NULL);
    DEV(vkDestroyBuffer)(gDevice, buf, NULL);
    return rc;
}

// AzaharFrame projscreen: MOCK_XR_PROJ_SCAN's copies (copy_regions, read_copy, free_copy).
typedef struct {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkCommandPool pool;
    VkFence fence;
    VkDeviceSize size;
    int bgra;
} ScanCopy;

static void freeCopy(void* h) {
    ScanCopy* c = (ScanCopy*)h;
    if (!c) return;
    if (c->fence) DEV(vkDestroyFence)(gDevice, c->fence, NULL);
    if (c->pool) DEV(vkDestroyCommandPool)(gDevice, c->pool, NULL);
    if (c->mem) DEV(vkFreeMemory)(gDevice, c->mem, NULL);
    if (c->buf) DEV(vkDestroyBuffer)(gDevice, c->buf, NULL);
    free(c);
}

static void* copyRegions(void* images, int index, int64_t format, const int* rects, int n) {
    int bgra = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
    if (!gQueue || !images || index < 0 || n <= 0 || n > 8 ||
        !(bgra || format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM))
        return NULL;
    VkImage image = ((const VkImage*)images)[index];
    ScanCopy* c = (ScanCopy*)calloc(1, sizeof(ScanCopy));
    if (!c) return NULL;
    c->bgra = bgra;
    for (int i = 0; i < n; i++) c->size += (VkDeviceSize)rects[4 * i + 2] * (VkDeviceSize)rects[4 * i + 3] * 4;
    VkBufferCreateInfo bci;
    memset(&bci, 0, sizeof(bci));
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = c->size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (DEV(vkCreateBuffer)(gDevice, &bci, NULL, &c->buf) != VK_SUCCESS) {
        free(c);
        return NULL;
    }
    VkMemoryRequirements req;
    DEV(vkGetBufferMemoryRequirements)(gDevice, c->buf, &req);
    VkPhysicalDeviceMemoryProperties mp;
    INST(vkGetPhysicalDeviceMemoryProperties)(gPhys, &mp);
    uint32_t type = UINT32_MAX;
    // Cached host memory first (the pixels are read by the CPU), then any host-visible.
    const VkMemoryPropertyFlags wants[2] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                                VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
    for (int k = 0; k < 2 && type == UINT32_MAX; k++)
        for (uint32_t t = 0; t < mp.memoryTypeCount; t++)
            if ((req.memoryTypeBits & (1u << t)) && (mp.memoryTypes[t].propertyFlags & wants[k]) == wants[k]) {
                type = t;
                break;
            }
    VkMemoryAllocateInfo ai;
    memset(&ai, 0, sizeof(ai));
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (type == UINT32_MAX || DEV(vkAllocateMemory)(gDevice, &ai, NULL, &c->mem) != VK_SUCCESS) {
        freeCopy(c);
        return NULL;
    }
    DEV(vkBindBufferMemory)(gDevice, c->buf, c->mem, 0);
    VkCommandPoolCreateInfo pci;
    memset(&pci, 0, sizeof(pci));
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.queueFamilyIndex = gQueueFamily;
    DEV(vkCreateCommandPool)(gDevice, &pci, NULL, &c->pool);
    VkFenceCreateInfo fci;
    memset(&fci, 0, sizeof(fci));
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    DEV(vkCreateFence)(gDevice, &fci, NULL, &c->fence);
    VkCommandBufferAllocateInfo cai;
    memset(&cai, 0, sizeof(cai));
    cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cai.commandPool = c->pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    VkCommandBuffer cb;
    DEV(vkAllocateCommandBuffers)(gDevice, &cai, &cb);
    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    DEV(vkBeginCommandBuffer)(cb, &bi);
    VkImageMemoryBarrier b;
    memset(&b, 0, sizeof(b));
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.layerCount = 1;
    DEV(vkCmdPipelineBarrier)(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy cp[8];
    VkDeviceSize off = 0;
    memset(cp, 0, sizeof(cp));
    for (int i = 0; i < n; i++) {
        cp[i].bufferOffset = off;
        cp[i].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        cp[i].imageSubresource.layerCount = 1;
        cp[i].imageOffset.x = rects[4 * i];
        cp[i].imageOffset.y = rects[4 * i + 1];
        cp[i].imageExtent.width = (uint32_t)rects[4 * i + 2];
        cp[i].imageExtent.height = (uint32_t)rects[4 * i + 3];
        cp[i].imageExtent.depth = 1;
        off += (VkDeviceSize)rects[4 * i + 2] * (VkDeviceSize)rects[4 * i + 3] * 4;
    }
    DEV(vkCmdCopyImageToBuffer)(cb, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c->buf, (uint32_t)n, cp);
    b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    DEV(vkCmdPipelineBarrier)(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    DEV(vkEndCommandBuffer)(cb);
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    if (DEV(vkQueueSubmit)(gQueue, 1, &si, c->fence) != VK_SUCCESS) {
        freeCopy(c);
        return NULL;
    }
    return c;
}

static int readCopy(void* h, uint8_t* rgba) {
    ScanCopy* c = (ScanCopy*)h;
    if (!c || DEV(vkWaitForFences)(gDevice, 1, &c->fence, VK_TRUE, 2000000000ull) != VK_SUCCESS) return -1;
    void* map = NULL;
    if (DEV(vkMapMemory)(gDevice, c->mem, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS) return -1;
    memcpy(rgba, map, (size_t)c->size);
    DEV(vkUnmapMemory)(gDevice, c->mem);
    if (c->bgra) {
        for (VkDeviceSize i = 0; i < c->size; i += 4) {
            uint8_t t = rgba[i];
            rgba[i] = rgba[i + 2];
            rgba[i + 2] = t;
        }
    }
    return 0;
}

const MockGfx kMockGfxVk = {"vk", ownsBinding, describeBinding, getProc, formats, formatOf, createImages, fillImages, releaseWaitMs, readImage,
                            copyRegions, readCopy, freeCopy, destroyImages};
