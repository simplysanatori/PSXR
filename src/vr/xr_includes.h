// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: copied from Azahar VR src/frame_xr/xr_includes.h (b10dbbfca); the Vulkan headers
// are 3rdparty/vulkan's, with no prototypes, in place of Azahar's vk_common.h.

// OpenXR with the Vulkan platform types and no prototypes (the loader is opened at run time,
// vr/xr_loader.h). Vulkan comes first.

#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

#ifdef __ANDROID__
#include <jni.h>
#define XR_USE_PLATFORM_ANDROID 1
#endif
#define XR_NO_PROTOTYPES 1
#define XR_USE_GRAPHICS_API_VULKAN 1
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
