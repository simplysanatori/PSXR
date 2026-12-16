// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR display: PSXR's window in the headset (Azahar VR's FrameMirror, frame_mirror.h): made
// once the main window is there, told when VR shows, when a game runs (no picture of the window
// then), and when the in-game menu opens, closes or asks for PSXR's Window. The XR side is
// src/vr/qt_mirror (the panel) and src/vr/keyboard (the headset keyboard). The Qt thread only.
// No Qt keywords and no Qt headers here.

#pragma once

class QWidget;

namespace PsxrWindow
{
	/// The main window is there (MainWindow's setup): the mirror is made on the next turn of the
	/// event loop, and follows VR and the game from then on.
	void Start(QWidget* main_window);
	/// Before the main window goes.
	void Stop();
	/// The in-game menu opened or closed (the VR shell's menu_open_changed).
	void SetMenuOpen(bool open);
	/// The in-game menu's PSXR's Window tile (the VR shell's show_window).
	void ShowInMenu();
	/// B in Flat (Azahar's FrameMirror::Back): Escape to the open popup or dialog.
	void Back();
	/// The game list takes the pad's steps now (Azahar's ListTakesPad).
	bool ListTakesPad();
	/// The mirror exists (a Qt window for the headset).
	bool Started();
} // namespace PsxrWindow
