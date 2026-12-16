// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR next-rows: Dynamic Resolution's GPU timer for the libretro cores: Vulkan timestamps around
// each of the core's submits on the shared queue (a command buffer before its first and one after
// its last), summed per game frame (DynamicRes::GameFrames() when it was submitted) and given to
// DynamicRes::NoteGameGpu once the GPU wrote them. Only the core's own work: the XR pass and the
// runtime submit elsewhere. Native PS2 has PCSX2's own timestamps (GSDeviceVK's GPU timing).
//
// Submit runs under the shared queue's lock (libretro/vulkan_device.cpp HostQueueSubmit).

#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

#include <cstdint>

namespace PSXR::VR::DynamicRes {

/// The shared device came (its queue family's timestampValidBits, the GPU's timestampPeriod).
/// Nothing is made until a submit is timed.
void TimerDevice(VkDevice device, uint32_t family, PFN_vkGetDeviceProcAddr gdpa, uint32_t valid_bits,
                 float period_ns);
/// Before the device goes (under the queue's lock, the queue idle or about to be waited on).
void TimerDeviceGone(VkQueue queue);

/// The core's submit on the shared queue, timed while Dynamic Resolution or Show Stats is on (Timing()).
VkResult TimedSubmit(PFN_vkQueueSubmit real, VkQueue queue, uint32_t count, const VkSubmitInfo* submits,
                     VkFence fence);
VkResult TimedSubmit2(PFN_vkQueueSubmit2 real, VkQueue queue, uint32_t count, const VkSubmitInfo2* submits,
                      VkFence fence);

} // namespace PSXR::VR::DynamicRes
