// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Config.h"

// PSXR: which renderer the GS opens while its picture goes out through a device it shares
// (VKLibretro: the headset's, or the Flat presenter's). That device is a Vulkan one, and only
// GSDeviceVK hands its frames over, so any other API draws into the window and the headset stays
// black. Automatic is Direct3D on Windows for every GPU (D3D::GetPreferredRenderer), and OpenGL on
// Linux with a driver GSDeviceVK doesn't suggest; Graphics API may name one of them too.
// The setting stays as it is: a plain Flat window uses it.

/// A device of the shared kind is needed for `renderer`: the software renderer's too (it presents
/// through one); not the null renderers, which have no device.
constexpr bool GSNeedsSharedDevice(GSRendererType renderer, bool shared)
{
	return shared && renderer != GSRendererType::Null && renderer != GSRendererType::NullHW;
}

/// The renderer opened for the one asked for.
constexpr GSRendererType GSRendererOnSharedDevice(GSRendererType renderer, bool shared)
{
	return (GSNeedsSharedDevice(renderer, shared) && renderer != GSRendererType::SW) ? GSRendererType::VK : renderer;
}
