// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PsxrModsSink.h"

#include "QtHost.h"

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
#include "vr/mods/mods_service.h"

#include <atomic>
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

	/// The game's LoadTextureReplacements, in its own settings (as the Qt pages write them).
	void SetTextureReplacements(const std::string& serial, u32 crc, bool on)
	{
		const std::string path = VMManager::GetGameSettingsPath(serial, crc);
		INISettingsInterface ini(path);
		ini.Load();
		if (ini.ContainsValue("EmuCore/GS", "LoadTextureReplacements") &&
			ini.GetBoolValue("EmuCore/GS", "LoadTextureReplacements", false) == on)
			return;
		ini.SetBoolValue("EmuCore/GS", "LoadTextureReplacements", on);
		ini.Save();
		Console.WriteLnFmt("PSXR mods: {} LoadTextureReplacements = {}", path, on);
		g_emu_thread->reloadGameSettings();
	}

	void Ps2Sink(const Mods::Wanted& w)
	{
		std::vector<std::string> texts;
		for (const Mods::Code& c : w.codes)
			texts.push_back(c.text);
		Host::RunOnCPUThread([texts = std::move(texts)] { Patch::SetFrontendCheats(texts); });
		if (w.packs != s_packs)
		{
			// A pack switched or deleted: the folder read again, as the Reload Texture
			// Replacements hotkey does
			s_packs = w.packs;
			MTGS::RunOnGSThread([]() {
				if (!g_gs_renderer || !GSConfig.LoadTextureReplacements)
					return;
				GSTextureReplacements::ReloadReplacementMap();
				g_gs_renderer->PurgeTextureCache(true, false, true);
			});
		}
		if (w.custom_textures >= 0)
		{
			const std::string key = w.key;
			const bool on = w.custom_textures != 0;
			QtHost::RunOnUIThread([key, on] {
				if (VMManager::HasValidVM() && VMManager::GetDiscSerial() == key)
					SetTextureReplacements(key, VMManager::GetDiscCRC(), on);
			});
		}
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
	Mods::Configure(c);
}

void PsxrMods::GameChanged(const std::string& serial)
{
	Init();
	if (serial.empty())
	{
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
