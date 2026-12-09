// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR foveation, the Vulkan side (util/psxr_foveation.h): the shading rate attachment's images, the pipeline state
// that takes its rate, and the v2 render pass for devices without dynamic rendering (as the PS2 core's
// GSFoveationVK::CreateRenderPass).

#pragma once

#include "vulkan_loader.h"

#include "common/types.h"

namespace PSXRFoveationVK {

/// SelectDeviceExtensions: the host said yes. The extensions are asked for only then.
bool WantExtensions();
/// CreateDevice: the feature struct to chain (pipeline and attachment rates, never per primitive), after
/// SupportsAttachmentRate said yes.
void* DeviceFeatures();
/// Before the device: whether this GPU has the attachment rate.
bool SupportsAttachmentRate(VkPhysicalDevice gpu);

/// After the device and its functions: the properties, the texel size, the entry points. False: no foveation on
/// this device (the core stays as it was).
bool Init(VkInstance instance, VkPhysicalDevice gpu, VkDevice device, VmaAllocator allocator, bool dynamic_rendering);
/// VulkanDevice::DestroyDevice, before the allocator goes (the GPU is idle).
void Shutdown();
bool Enabled();
u32 Texel();

/// A pipeline that takes the attachment's rate (combiner KEEP, REPLACE), to chain on it.
const VkPipelineFragmentShadingRateStateCreateInfoKHR& PipelineState();

/// CreateCachedRenderPass with the foveation bit: the v1 description made with vkCreateRenderPass2 and a shading
/// rate attachment after the others.
VkResult CreateRenderPass(VkDevice device, const VkRenderPassCreateInfo& info, VkRenderPass* pass);

/// The rate image's view for a target of this size and eye (made on first use).
VkImageView RateView(u32 width, u32 height, int eye);
/// Outside a render pass, before a pass on a target of this size and eye: this frame's rate image (uploaded only
/// when what it is made from changed).
void Refresh(VkCommandBuffer cmd, u32 width, u32 height, int eye);

} // namespace PSXRFoveationVK
