// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR achievements: the session (vr/achievements) in pcsx2-qt: PCSX2's own PS2 games go to it
// through pcsx2/Achievements.h's SetHostClient, PS1 and PSP games come from CoreGame. What it says
// shows in the headset, else on the window.

#pragma once

namespace PSXR::VR
{
class SettingsStore;
}
class QWidget;

namespace PsxrAchievements
{
	/// The Qt thread, after PsxrOnline::Start (its data folder), before the shell and the pages.
	void Start(PSXR::VR::SettingsStore& store);
	void Stop();
	/// The settings window's Achievements page; the setup wizard's has no list.
	QWidget* CreatePage(QWidget* parent, bool with_list);
} // namespace PsxrAchievements
