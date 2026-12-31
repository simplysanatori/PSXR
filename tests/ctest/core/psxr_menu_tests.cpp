// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR has no Big Picture: with PsxrHooks::OpenMenu set, nothing opens a page of it. The menu hotkeys (Escape is
// in every settings file) and the achievements ones ask for PSXR's menu, and a game that ends goes to no page.

#include "Achievements.h"
#include "GameList.h"
#include "GS/GS.h"
#include "GS/Renderers/Common/GSTexture.h"
#include "Host.h"
#include "INISettingsInterface.h"
#include "VMManager.h"

#include "ImGui/FullscreenUI.h"
#include "ImGui/FullscreenUI_Internal.h" // needs the ones above
#include "Input/InputManager.h"
#include "VR/PsxrHooks.h"

#include <gtest/gtest.h>

#include <string_view>

namespace
{
	int s_opened = 0;

	class PsxrMenuTest : public testing::Test
	{
	protected:
		void SetUp() override
		{
			s_opened = 0;
			FullscreenUI::s_current_main_window = FullscreenUI::MainWindowType::None;
			PsxrHooks::OpenMenu = [] { s_opened++; };
		}
		void TearDown() override
		{
			FullscreenUI::s_current_main_window = FullscreenUI::MainWindowType::None;
			PsxrHooks::OpenMenu = nullptr;
		}

		static void Press(std::string_view name)
		{
			for (const HotkeyInfo* hotkey : InputManager::GetHotkeyList())
			{
				if (hotkey->name == name)
				{
					hotkey->handler(1);
					hotkey->handler(0);
					return;
				}
			}
			FAIL() << "no hotkey " << name;
		}
	};
} // namespace

TEST_F(PsxrMenuTest, TheMenuHotkeysOpenPsxrsMenuOncePerPress)
{
	Press("OpenPauseMenu");
	EXPECT_EQ(s_opened, 1);
	Press("OpenAchievementsList");
	EXPECT_EQ(s_opened, 2);
	Press("OpenLeaderboardsList");
	EXPECT_EQ(s_opened, 3);
	EXPECT_EQ(FullscreenUI::s_current_main_window, FullscreenUI::MainWindowType::None);
}

TEST_F(PsxrMenuTest, AGameThatEndsLeavesNoPageBehind)
{
	FullscreenUI::s_current_main_window = FullscreenUI::MainWindowType::Achievements;
	FullscreenUI::ReturnToMainWindow();
	EXPECT_EQ(FullscreenUI::s_current_main_window, FullscreenUI::MainWindowType::None);
}
