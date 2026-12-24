// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PsxrAchievements.h"

#include "PsxrCoreHost.h"
#include "PsxrVrHost.h"
#include "QtHost.h"

#include "pcsx2/Achievements.h"
#include "pcsx2/BuildVersion.h"
#include "pcsx2/Config.h"
#include "pcsx2/Host.h"
#include "pcsx2/VMManager.h"

#include "common/Error.h"
#include "common/Path.h"

#include "IconsFontAwesome.h"

#include "vr/achievements/achievements.h"
#include "vr/qt/achievements_page.h"
#include "vr/shell/vr_shell.h"

#include <chrono>
#include <thread>
#include <utility>

namespace Ach = PSXR::VR::Achievements;

namespace
{
	bool s_ps2_game = false; // the CPU thread: the session's game is PCSX2's

	void GameChanged(const std::string& hash)
	{
		if (hash.empty())
		{
			if (std::exchange(s_ps2_game, false))
				Ach::GameStopped();
			return;
		}
		Ach::Game game;
		game.console = Ach::Console::PS2;
		game.hash = hash;
		game.read = Achievements::ReadMemory;
		game.from_start = false; // VMManager calls reset as it boots
		s_ps2_game = true;
		Ach::GameStarted(std::move(game));
	}

	/// PCSX2's Big Picture waits for its answer on a thread of its own.
	bool Login(const char* username, const char* password, Error* error)
	{
		Ach::SignIn(username, password);
		for (int i = 0; i < 400 && Ach::GetView()->signing_in; i++)
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		const auto view = Ach::GetView();
		if (view->user.empty())
			Error::SetStringView(error, view->message);
		return !view->user.empty();
	}

	constexpr Achievements::HostClient kClient{
		.is_active = Ach::Active,
		.is_hardcore = Ach::HardcoreActive,
		.game_changed = GameChanged,
		.frame = Ach::Frame,
		.reset = Ach::GameReset,
		.disable_hardcore = Ach::DisableHardcore,
		.save_progress = Ach::SaveProgress,
		.load_progress = Ach::LoadProgress,
		.login = Login,
		.logout = Ach::SignOut,
	};

	/// The Qt thread. In Flat: PCSX2's own message on a PS2 game, the status bar on the others.
	void Show(const Ach::Notice& notice)
	{
		const bool vr = PsxrCoreHost::Running() ? PsxrCoreHost::InVr() : PsxrVrHost::Active();
		if (PSXR::VR::VrShell* shell = PsxrVrHost::Shell(); shell && vr)
		{
			shell->ShowNotice(notice);
			return;
		}
		const std::string text = notice.detail.empty() ? notice.title : notice.title + "\n" + notice.detail;
		if (VMManager::HasValidVM())
		{
			static int s_key = 0; // each its own: they stack
			Host::AddIconOSDMessage("PsxrAchievement" + std::to_string(s_key++ % 8), ICON_FA_TROPHY, text, Host::OSD_INFO_DURATION);
		}
		else
			PsxrCoreHost::ShowMessage(notice.detail.empty() ? notice.title : notice.title + ": " + notice.detail);
	}
} // namespace

void PsxrAchievements::Start(PSXR::VR::SettingsStore& store)
{
	Ach::Host host;
	host.version = BuildVersion::GitRev;
	host.settings = &store;
	host.unlock_sound = Path::Combine(EmuFolders::Resources, "sounds/achievements/unlock.wav");
	host.hardcore_changed = [](bool on) {
		// Load State's menus, and PCSX2's settings again: what Hardcore Mode takes away or gives back
		Host::OnAchievementsHardcoreModeChanged(on);
		if (VMManager::HasValidVM())
			Host::RunOnCPUThread([] {
				if (VMManager::HasValidVM())
					VMManager::ApplySettings();
			});
	};
	Ach::Init(std::move(host));
	Ach::SetNotice([](const Ach::Notice& notice) { QtHost::RunOnUIThread([notice] { Show(notice); }); });
	Achievements::SetHostClient(&kClient);
}

void PsxrAchievements::Stop()
{
	Achievements::SetHostClient(nullptr);
	Ach::Shutdown();
}

QWidget* PsxrAchievements::CreatePage(QWidget* parent, bool with_list)
{
	return new PSXR::VR::QtUi::AchievementsPage(with_list, parent);
}
