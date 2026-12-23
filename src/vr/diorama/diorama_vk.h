// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: the Vulkan functions the Diorama uses, loaded from the shared device (PSXR has no
// vulkan.hpp; Azahar's renderer used vk:: types, here the C calls through this table). PSXR
// next-visuals: the controller models' pass (vr/vis/controller_pass.cpp) uses it too.

#pragma once

#include "vr/xr_includes.h"

namespace PSXR::VR::Diorama {

#define PSXR_DIORAMA_VK_FNS(X)                                                                     \
    X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout)                          \
    X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout)           \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets)               \
    X(vkUpdateDescriptorSets) X(vkCreateShaderModule) X(vkDestroyShaderModule)                     \
    X(vkCreateRenderPass) X(vkDestroyRenderPass) X(vkCreateGraphicsPipelines)                      \
    X(vkCreateComputePipelines) X(vkDestroyPipeline) X(vkCreateImage) X(vkDestroyImage)            \
    X(vkGetImageMemoryRequirements) X(vkBindImageMemory) X(vkCreateBuffer) X(vkDestroyBuffer)      \
    X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkAllocateMemory) X(vkFreeMemory)     \
    X(vkMapMemory) X(vkUnmapMemory) X(vkCreateImageView) X(vkDestroyImageView)                     \
    X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCreateCommandPool) X(vkDestroyCommandPool)  \
    X(vkAllocateCommandBuffers) X(vkResetCommandBuffer) X(vkBeginCommandBuffer)                    \
    X(vkEndCommandBuffer) X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences)   \
    X(vkGetFenceStatus) X(vkQueueSubmit) X(vkDeviceWaitIdle) X(vkCmdPipelineBarrier)               \
    X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets)  \
    X(vkCmdPushConstants) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdDraw)                      \
    X(vkCmdBindVertexBuffers) X(vkCmdDispatch) X(vkCmdFillBuffer) X(vkCmdCopyBuffer) X(vkCreateQueryPool) \
    X(vkDestroyQueryPool) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) X(vkGetQueryPoolResults) \
    X(vkCmdBindIndexBuffer) X(vkCmdDrawIndexed) X(vkCmdCopyBufferToImage) X(vkCmdBlitImage)

struct Vk {
#define PSXR_DIORAMA_DECLARE(name) PFN_##name name = nullptr;
    PSXR_DIORAMA_VK_FNS(PSXR_DIORAMA_DECLARE)
#undef PSXR_DIORAMA_DECLARE
    PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties = nullptr;
    PFN_vkGetPhysicalDeviceProperties vkGetPhysicalDeviceProperties = nullptr;
    PFN_vkGetPhysicalDeviceFormatProperties vkGetPhysicalDeviceFormatProperties = nullptr;

    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    VkQueue queue = VK_NULL_HANDLE;
    float timestamp_ns = 0.0f; ///< nanoseconds per timestamp tick (0: no timestamps)

    bool Load(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice gpu,
              VkDevice device, uint32_t queue_family, VkQueue queue);
    /// A memory type with these flags, or UINT32_MAX.
    uint32_t FindMemoryType(uint32_t bits, VkMemoryPropertyFlags flags) const;
    /// A buffer with memory bound (host visible ones mapped to `mapped`).
    bool MakeBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags flags,
                    VkBuffer* buffer, VkDeviceMemory* memory, void** mapped) const;
    void FreeBuffer(VkBuffer* buffer, VkDeviceMemory* memory, void** mapped) const;
    VkShaderModule Module(const uint32_t* words, size_t bytes) const;
};

} // namespace PSXR::VR::Diorama
