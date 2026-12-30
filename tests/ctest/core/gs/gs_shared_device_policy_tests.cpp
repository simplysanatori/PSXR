// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Which renderer opens while the GS draws on the headset's (or the Flat presenter's) Vulkan device.
// See GSSharedDevicePolicy.h.

#include "GS/Renderers/Common/GSSharedDevicePolicy.h"

#include <gtest/gtest.h>

// PSXR 0.1.0 on Windows: Automatic was Direct3D, the game drew into the window and the headset
// stayed black.
TEST(GSSharedDevicePolicy, EveryHardwareChoiceIsVulkanOnTheSharedDevice)
{
	for (const GSRendererType r : {GSRendererType::Auto, GSRendererType::DX11, GSRendererType::DX12, GSRendererType::OGL,
			 GSRendererType::Metal, GSRendererType::VK})
	{
		EXPECT_TRUE(GSNeedsSharedDevice(r, true));
		EXPECT_EQ(GSRendererOnSharedDevice(r, true), GSRendererType::VK);
	}
}

// The software renderer stays, but presents through the Vulkan device.
TEST(GSSharedDevicePolicy, SoftwareStaysSoftwareOnTheVulkanDevice)
{
	EXPECT_TRUE(GSNeedsSharedDevice(GSRendererType::SW, true));
	EXPECT_EQ(GSRendererOnSharedDevice(GSRendererType::SW, true), GSRendererType::SW);
}

TEST(GSSharedDevicePolicy, NullRenderersHaveNoDevice)
{
	for (const GSRendererType r : {GSRendererType::Null, GSRendererType::NullHW})
	{
		EXPECT_FALSE(GSNeedsSharedDevice(r, true));
		EXPECT_EQ(GSRendererOnSharedDevice(r, true), r);
	}
}

// Plain Flat: the player's own Graphics API, untouched.
TEST(GSSharedDevicePolicy, TheWindowKeepsThePlayersChoice)
{
	for (const GSRendererType r : {GSRendererType::Auto, GSRendererType::DX11, GSRendererType::DX12, GSRendererType::OGL,
			 GSRendererType::Metal, GSRendererType::VK, GSRendererType::SW, GSRendererType::Null, GSRendererType::NullHW})
	{
		EXPECT_FALSE(GSNeedsSharedDevice(r, false));
		EXPECT_EQ(GSRendererOnSharedDevice(r, false), r);
	}
}
