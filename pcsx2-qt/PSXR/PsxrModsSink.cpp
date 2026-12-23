// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PsxrModsSink.h"

#include "MainWindow.h"
#include "PsxrVrHost.h"
#include "QtHost.h"

#include <QtCore/QTimer>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>

#include "pcsx2/Config.h"
#include "pcsx2/Host.h"
#include "pcsx2/INISettingsInterface.h"
#include "pcsx2/Memory.h"
#include "pcsx2/MTGS.h"
#include "pcsx2/Patch.h"
#include "pcsx2/GS/Renderers/HW/GSTextureReplacements.h"
#include "pcsx2/GS/Renderers/Common/GSRenderer.h"
#include "pcsx2/VMManager.h"

#include "common/Console.h"
#include "common/Path.h"
#include "common/StringUtil.h"

#include "vr/covers/cover_feed.h"
#include "vr/mods/mods_bus.h"
#include "vr/mods/mods_service.h"

#include <atomic>
#include <optional>
#include <memory>
#include <mutex>
#include <cstdlib>

namespace Mods = PSXR::VR::Mods;

namespace
{
	bool s_init = false;
	std::string s_ps2; // the PS2 game this side gave the service ("" none)
	std::atomic<unsigned> s_frames{0};
	uint64_t s_packs = 0; // Wanted::packs last seen (the service's thread)
	// PSXR next-files: the game whose ini Preload set Precache on in (UI thread). The next boot reads
	// that ini before the service can look at the room, so it goes back off when the game stops
	// and the service sets it again for the new start.
	std::string s_precache_serial;
	u32 s_precache_crc = 0;

	/// The game's LoadTextureReplacements or PrecacheTextureReplacements (PSXR next-files: Azahar's
	/// Preload), in its own settings (as the Qt pages write them).
	void SetGameGsBool(const std::string& serial, u32 crc, const char* key, bool on)
	{
		const std::string path = VMManager::GetGameSettingsPath(serial, crc);
		INISettingsInterface ini(path);
		ini.Load();
		if (ini.ContainsValue("EmuCore/GS", key) && ini.GetBoolValue("EmuCore/GS", key, false) == on)
			return;
		ini.SetBoolValue("EmuCore/GS", key, on);
		ini.Save();
		Console.WriteLnFmt("PSXR mods: {} {} = {}", path, key, on);
		g_emu_thread->reloadGameSettings();
	}

	/// The service's texture settings into the running game's ini, then a switched pack read again.
	/// While the game is still starting (the first Wanted comes then) it's tried again every 250 ms:
	/// the settings are applied only to a running game (PSXR next-files: Preload's Precache is set
	/// for each start, as Azahar decides at each).
	/// PSXR next-memory: what the game's ini said before Turn Off Custom Textures wrote it (Azahar's
	/// custom_textures_off_for_memory): put back once the service stops asking (the game stopped),
	/// unless the player set Custom Textures meanwhile.
	struct MemoryOff
	{
		std::string path;
		bool had = false, value = false;
	};
	std::optional<MemoryOff> s_memory_off;

	void ApplyGameSettings(const std::string& key, int custom, int preload, bool repack, bool memory_off, int tries)
	{
		if (!VMManager::HasValidVM() && VMManager::GetState() == VMState::Initializing && tries > 0)
		{
			QTimer::singleShot(250, [key, custom, preload, repack, memory_off, tries] {
				ApplyGameSettings(key, custom, preload, repack, memory_off, tries - 1);
			});
			return;
		}
		const bool ours = VMManager::HasValidVM() && VMManager::GetDiscSerial() == key;
		if (ours && memory_off && !s_memory_off)
		{
			MemoryOff m;
			m.path = VMManager::GetGameSettingsPath(key, VMManager::GetDiscCRC());
			INISettingsInterface ini(m.path);
			ini.Load();
			m.had = ini.ContainsValue("EmuCore/GS", "LoadTextureReplacements");
			m.value = m.had && ini.GetBoolValue("EmuCore/GS", "LoadTextureReplacements", false);
			s_memory_off = m;
		}
		else if (!memory_off && s_memory_off)
		{
			if (custom < 0)
			{
				INISettingsInterface ini(s_memory_off->path);
				ini.Load();
				if (s_memory_off->had)
					ini.SetBoolValue("EmuCore/GS", "LoadTextureReplacements", s_memory_off->value);
				else
					ini.DeleteValue("EmuCore/GS", "LoadTextureReplacements");
				ini.Save();
				Console.WriteLnFmt("PSXR mods: {} LoadTextureReplacements as before Turn Off Custom Textures ({})",
					s_memory_off->path, s_memory_off->had ? (s_memory_off->value ? "true" : "false") : "not set");
				if (ours)
					g_emu_thread->reloadGameSettings();
			}
			s_memory_off.reset(); // custom >= 0: the player's own value is written below
		}
		if (ours && custom >= 0)
			SetGameGsBool(key, VMManager::GetDiscCRC(), "LoadTextureReplacements", custom != 0);
		if (ours && preload >= 0)
		{
			SetGameGsBool(key, VMManager::GetDiscCRC(), "PrecacheTextureReplacements", preload != 0);
			s_precache_serial = preload != 0 ? key : std::string();
			s_precache_crc = VMManager::GetDiscCRC();
		}
		if (!repack)
			return;
		// A pack switched or deleted: the folder read again, as the Reload Texture Replacements
		// hotkey does
		Host::RunOnCPUThread([] {
			MTGS::RunOnGSThread([]() {
				if (!g_gs_renderer || !GSConfig.LoadTextureReplacements)
					return;
				GSTextureReplacements::ReloadReplacementMap();
				g_gs_renderer->PurgeTextureCache(true, false, true);
			});
		});
	}

	void Ps2Sink(const Mods::Wanted& w)
	{
		std::vector<std::string> texts;
		for (const Mods::Code& c : w.codes)
			texts.push_back(c.text);
		Host::RunOnCPUThread([texts = std::move(texts)] { Patch::SetFrontendCheats(texts); });
		// The game's settings first, then a switched pack read again (PSXR next-files): both queue on
		// the CPU thread in this order, so a pack too large to preload is read with Precache off
		// already (read first, the old Precache would load all of it)
		const bool repack = w.packs != s_packs;
		s_packs = w.packs;
		const std::string key = w.key;
		const int custom = w.custom_textures;
		const int preload = w.preload;
		const bool memory_off = w.textures_off_for_memory;
		QtHost::RunOnUIThread([key, custom, preload, repack, memory_off] { ApplyGameSettings(key, custom, preload, repack, memory_off, 40); });
	}

	// The crash guard turned mods or packs off (the service's thread): in VR the menu opens on the
	// Mods tab; in Flat Azahar's message box (frame_crash_guard.cpp ShowNotice).
	void TurnedOff(const std::string& text)
	{
		QtHost::RunOnUIThread([text] {
			if (PsxrVrHost::Active())
			{
				Mods::TheBus().AskOpenMenu();
				return;
			}
			auto* box = new QMessageBox(QMessageBox::Information, QObject::tr("Game Closed Unexpectedly"),
				QString::fromStdString(text), QMessageBox::NoButton, g_main_window);
			box->setAttribute(Qt::WA_DeleteOnClose);
			QPushButton* on = box->addButton(QObject::tr("Turn Back On"), QMessageBox::AcceptRole);
			box->addButton(QObject::tr("OK"), QMessageBox::RejectRole);
			box->setDefaultButton(on);
			QObject::connect(box, &QMessageBox::finished, box, [box, on](int) {
				Mods::TheBus().Send({Mods::Command::TurnBackOn, {}, box->clickedButton() == on ? 1 : 0});
			});
			box->open();
		});
	}
} // namespace

void PsxrMods::Init()
{
	if (s_init)
		return;
	s_init = true;
	Mods::Config c;
	c.data_dir = Path::Combine(EmuFolders::DataRoot, "mods");
	c.textures_ps2 = EmuFolders::Textures;
	// The cores' folders (PsxrVrHost's FillFrontendOptions: saves/): DuckStation's textures under
	// its data, PPSSPP's memory stick's PSP/TEXTURES.
	const std::string saves = Path::Combine(EmuFolders::DataRoot, "saves");
	c.textures_ps1 = Path::Combine(saves, "psxr_ps1/textures");
	c.textures_psp = Path::Combine(saves, "PSP/TEXTURES");
	Mods::SetPs2Sink(Ps2Sink);
	Mods::SetTurnedOffHook(TurnedOff);
	Mods::Configure(c);
}

void PsxrMods::GameChanged(const std::string& serial)
{
	Init();
	if (serial.empty())
	{
		QtHost::RunOnUIThread([] {
			if (s_precache_serial.empty())
				return;
			SetGameGsBool(s_precache_serial, s_precache_crc, "PrecacheTextureReplacements", false);
			s_precache_serial.clear();
		});
		if (!s_ps2.empty() && Mods::CurrentGame().key == s_ps2 && Mods::CurrentGame().console == "PS2")
			Mods::SetGame({}); // only the PS2 game this side gave (a PS1 or PSP core's is CoreGame's)
		s_ps2.clear();
		return;
	}
	Mods::Game g;
	g.console = "PS2";
	g.key = serial;
	g.title = VMManager::GetTitle(true);
	g.path = VMManager::GetDiscPath();
	g.crc = StringUtil::StdStringFromFormat("%08X", VMManager::GetDiscCRC());
	s_ps2 = serial;
	Mods::SetGame(g);
}

void PsxrMods::VSync()
{
	Mods::GameFrame();
	if ((s_frames.fetch_add(1) % 60) != 0 || !std::getenv("PSXR_MODS_PEEK"))
		return;
	Mods::PeekLog([](u32 addr, int bytes, u32* value) {
		if (bytes == 1)
			*value = memRead8(addr);
		else if (bytes == 2)
			*value = memRead16(addr);
		else
			*value = memRead32(addr);
		return true;
	});
}

namespace
{
	std::mutex s_covers_mutex;
	std::unique_ptr<PSXR::VR::Covers::CoverFeed> s_covers;
} // namespace

std::function<void(FrameXr::Menu::GamesList)> PsxrMods::Covers(PSXR::VR::SettingsStore& store,
	std::function<void(FrameXr::Menu::GamesList)> to_shell)
{
	std::string dir = Path::Combine(Path::Combine(EmuFolders::DataRoot, "covers"), "vr");
	dir += '/';
	{
		std::scoped_lock lock(s_covers_mutex);
		s_covers = std::make_unique<PSXR::VR::Covers::CoverFeed>(store, dir, std::move(to_shell));
	}
	return [](FrameXr::Menu::GamesList list) {
		std::scoped_lock lock(s_covers_mutex);
		if (s_covers)
			s_covers->Listed(std::move(list));
	};
}

void PsxrMods::StopCovers()
{
	std::unique_ptr<PSXR::VR::Covers::CoverFeed> gone;
	{
		std::scoped_lock lock(s_covers_mutex);
		gone = std::move(s_covers);
	}
	gone.reset(); // joins its thread, outside the lock
}
