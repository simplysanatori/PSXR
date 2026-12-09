// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/diorama/diorama_vk.h"

#include "vr/log.h"

namespace PSXR::VR::Diorama {

bool Vk::Load(PFN_vkGetInstanceProcAddr gipa, VkInstance instance_, VkPhysicalDevice gpu_,
              VkDevice device_, uint32_t queue_family_, VkQueue queue_) {
    instance = instance_;
    gpu = gpu_;
    device = device_;
    queue_family = queue_family_;
    queue = queue_;
    auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance, "vkGetDeviceProcAddr"));
    bool ok = gdpa != nullptr;
#define PSXR_DIORAMA_LOAD(name)                                                                    \
    name = reinterpret_cast<PFN_##name>(gdpa ? gdpa(device, #name) : nullptr);                     \
    if (!name) {                                                                                   \
        VR_LOG_ERROR("diorama: no " #name);                                                        \
        ok = false;                                                                                \
    }
    PSXR_DIORAMA_VK_FNS(PSXR_DIORAMA_LOAD)
#undef PSXR_DIORAMA_LOAD
    vkGetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        gipa(instance, "vkGetPhysicalDeviceMemoryProperties"));
    vkGetPhysicalDeviceProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        gipa(instance, "vkGetPhysicalDeviceProperties"));
    vkGetPhysicalDeviceFormatProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(
        gipa(instance, "vkGetPhysicalDeviceFormatProperties"));
    ok = ok && vkGetPhysicalDeviceMemoryProperties && vkGetPhysicalDeviceProperties &&
         vkGetPhysicalDeviceFormatProperties;
    if (ok) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu, &props);
        timestamp_ns = props.limits.timestampComputeAndGraphics ? props.limits.timestampPeriod : 0.0f;
    }
    return ok;
}

uint32_t Vk::FindMemoryType(uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if ((bits & (1u << i)) != 0 && (props.memoryTypes[i].propertyFlags & flags) == flags) {
            return i;
        }
    }
    return UINT32_MAX;
}

bool Vk::MakeBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags flags,
                    VkBuffer* buffer, VkDeviceMemory* memory, void** mapped) const {
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &bci, nullptr, buffer) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, *buffer, &req);
    const uint32_t type = FindMemoryType(req.memoryTypeBits, flags);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    if (type == UINT32_MAX || vkAllocateMemory(device, &mai, nullptr, memory) != VK_SUCCESS) {
        vkDestroyBuffer(device, *buffer, nullptr);
        *buffer = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(device, *buffer, *memory, 0);
    if (mapped) {
        vkMapMemory(device, *memory, 0, size, 0, mapped);
    }
    return true;
}

void Vk::FreeBuffer(VkBuffer* buffer, VkDeviceMemory* memory, void** mapped) const {
    if (mapped && *mapped && *memory) {
        vkUnmapMemory(device, *memory);
        *mapped = nullptr;
    }
    if (*buffer) {
        vkDestroyBuffer(device, *buffer, nullptr);
        *buffer = VK_NULL_HANDLE;
    }
    if (*memory) {
        vkFreeMemory(device, *memory, nullptr);
        *memory = VK_NULL_HANDLE;
    }
}

VkShaderModule Vk::Module(const uint32_t* words, size_t bytes) const {
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = bytes;
    ci.pCode = words;
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &ci, nullptr, &m) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return m;
}

} // namespace PSXR::VR::Diorama
