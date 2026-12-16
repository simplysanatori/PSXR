// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// SPDX-FileCopyrightText: 2026 PSXR contributors

// PSXR: PSXR's own common/frame_product.h for the shared VR menu (src/vr_shared), after Azahar
// VR's (c00087c07): the product's name and headset in what players read. One PSXR codebase
// makes the Frame build (Linux aarch64), the PC VR build (Linux x86-64) and the Quest build
// (Android).

#pragma once

namespace Common::FrameProduct {

#if defined(__ANDROID__)
#if defined(__ANDROID_API__) && __ANDROID_API__ < 32 // the XR Elite's APK
inline constexpr const char* kHeadset = "XR Elite";
#else
inline constexpr const char* kHeadset = "Quest";
#endif
inline constexpr bool kPc = false;
inline constexpr bool kQuest = true;
inline constexpr bool kHasControllerSchemes = true;
#elif defined(__aarch64__)
inline constexpr bool kPc = false;
inline constexpr bool kQuest = false;
inline constexpr bool kHasControllerSchemes = false;
inline constexpr const char* kHeadset = "Frame";
#else
inline constexpr bool kPc = true;
inline constexpr bool kQuest = false;
inline constexpr bool kHasControllerSchemes = true;
inline constexpr const char* kHeadset = "Frame";
#endif
/// The name players see.
inline constexpr const char* kName = "PSXR";
/// The name in texts and in "<name>'s Window" (Azahar's "Azahar").
inline constexpr const char* kShortName = "PSXR";

} // namespace Common::FrameProduct
