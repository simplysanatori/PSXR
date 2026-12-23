// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PsxrOnline.h"

#include "MainWindow.h"
#include "PsxrDesktop.h"
#include "PsxrVrHost.h"
#include "QtHost.h"

#include "pcsx2/BuildVersion.h"
#include "pcsx2/Config.h"
#include "pcsx2/VMManager.h"

#include "vr/online/key_files.h"
#include "vr/online/online_http.h"
#include "vr/online/romm_session.h"
#include "vr/qt/games_folders_page.h"

#include <cstdlib>
#include <utility>

namespace Online = PSXR::VR::Online;
namespace QtUi = PSXR::VR::QtUi;

namespace
{
	/// The Games tab's list, and PCSX2's own once no game holds its disc reader (as Add Folder's).
	void ReadListsAgain()
	{
		QtHost::RunOnUIThread([] {
			PsxrVrHost::RescanGames();
			if (!g_main_window)
				return;
			if (VMManager::HasValidVM())
			{
				static bool s_waits = false;
				if (std::exchange(s_waits, true))
					return;
				QObject::connect(g_emu_thread, &EmuThread::onVMStopped, g_main_window,
					[] {
						s_waits = false;
						g_main_window->refreshGameList(false, false);
					},
					Qt::SingleShotConnection);
				return;
			}
			g_main_window->refreshGameList(false, false);
		});
	}
} // namespace

void PsxrOnline::Start(PSXR::VR::SettingsStore& store)
{
	Online::SetDataDir(EmuFolders::DataRoot);
#ifdef PSXR_DESKTOP_TEST_DRIVER
	// The runs' fake servers on this machine, in place of the names they answer for.
	if (const char* hosts = std::getenv("PSXR_ONLINE_TEST_HOSTS"); hosts && *hosts)
		Online::SetTestHosts(hosts);
#endif
	Online::RomM::Host host;
	host.version = BuildVersion::GitRev;
	host.folders = [&store] {
		std::vector<Online::RomM::Folder> out;
		for (QtUi::GameFolder& folder : QtUi::ReadGameFolders(store))
			out.push_back({std::move(folder.path), folder.subfolders});
		return out;
	};
	host.add_folder = [&store](const std::string& path) {
		std::vector<QtUi::GameFolder> folders = QtUi::ReadGameFolders(store);
		folders.push_back({path, true});
		QtUi::WriteGameFolders(store, folders);
		ReadListsAgain();
	};
	host.rescan = ReadListsAgain;
	Online::RomM::Init(std::move(host));
}

void PsxrOnline::Stop()
{
	Online::RomM::Shutdown();
}
