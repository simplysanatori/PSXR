// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR desktop: what pcsx2-qt's own files call. The VR page in the settings window (global and a
// game's Properties), the one settings store it shares with the VR menu (PCSX2's INI files), VR
// or Flat, the Toggle Immersive Mode hotkey. No Qt keywords and no PSXR headers here: pcsx2-qt
// builds with Qt's keywords, PSXR's Qt code without (pcsx2-qt/PSXR/*.cpp only).

#pragma once

#include <string>

class QMenu;
class QWidget;
class SettingsInterface;
namespace PSXR::VR
{
	class SettingsStore;
}

namespace PsxrDesktop
{
	/// After pcsx2-qt read its settings, before the main window: the store over PCSX2.ini.
	void Initialize();
	/// Before pcsx2-qt goes: the VR host stops, the store goes.
	void Shutdown();
	/// The one settings store (null before Initialize).
	PSXR::VR::SettingsStore* Store();

	/// The VR page for the settings window. `serial` empty: the global values; else that game's
	/// own (its Properties window).
	QWidget* CreateVrPage(QWidget* parent, const std::string& serial);

	/// A game's Properties window is open (its INI in memory) or shut: the store writes that game's
	/// values through it while it is open, so the two never overwrite each other.
	void GameWindowOpened(const std::string& serial, SettingsInterface* sif);
	void GameWindowClosed(SettingsInterface* sif);
	/// The window's other pages changed that INI under the store (Clear Settings, Copy Global
	/// Settings): it reads the game's values again.
	void GameSettingsReloaded(const std::string& serial);
	/// PCSX2's Game List page changed the folders.
	void GameListFoldersChanged();

	/// The menu bar's View menu: a Flat check item, linked to the store like the VR page's box.
	void AddMenuActions(QMenu* view_menu);

	/// VR or Flat: the store's Flat row (the VR page's box, the menu bar, the VR menu's Switch to
	/// Flat). Any thread.
	bool IsFlat();
	void SetFlat(bool flat);
	/// No runtime or headset answered: Flat for this session, not saved (the VR host).
	void FallBackToFlat();
	/// The Toggle Immersive Mode hotkey (and View then L3 in the headset): the game's own value,
	/// with a toast in the headset or an OSD message in Flat. Any thread.
	void ToggleImmersiveMode();
	/// The VR host could start (an OpenXR runtime and a headset are there).
	bool VrAvailable();

	/// pcsx2-qt's EmuThread: a game starts or stops (its serial, empty when none).
	void GameChanged(const std::string& serial);
} // namespace PsxrDesktop
