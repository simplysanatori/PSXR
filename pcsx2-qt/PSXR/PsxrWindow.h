// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR display: PSXR's window in the headset (Azahar VR's FrameMirror, frame_mirror.h): made
// once the main window is there, told when VR shows, when a game runs (no picture of the window
// then), and when the in-game menu opens, closes or asks for PSXR's Window. The XR side is
// src/vr/qt_mirror (the panel) and src/vr/keyboard (the headset keyboard). The Qt thread only.
// No Qt keywords and no Qt headers here.

#pragma once

#include <string>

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
	// PSXR next-picture: Azahar's MenuCommand::About: the window in the in-game menu (as
	// ShowInMenu; at home it shows anyway), then pcsx2-qt's About over it once that has run.
	void ShowAbout();
	/// Azahar's MenuCommand::MoreSettings: the same with pcsx2-qt's Settings open.
	void ShowSettings();
	/// PSXR next-files: the Games tab's Add Folder (Azahar's AddGameFolder): Qt's folder dialog in
	/// PSXR's Window in the in-game menu, then the menu again; the folder chosen joins the game
	/// folders (PCSX2's GameList/Paths, as Azahar adds it: not its subfolders) and the lists scan it.
	void AddGameFolder();
	/// PSXR next-files: a tile's Use My Own Image (Azahar's GameCover Own): Qt's image dialog there,
	/// the picture becomes the game's cover (`path`: the game's file as the Games tab has it).
	void UseOwnImage(const std::string& path);
	/// B in Flat (Azahar's FrameMirror::Back): Escape to the open popup or dialog.
	void Back();
	/// The game list takes the pad's steps now (Azahar's ListTakesPad).
	bool ListTakesPad();
	/// The mirror exists (a Qt window for the headset).
	bool Started();
	/// Azahar's Flat game list: in Flat with a headset at hand and no game, the D-pad, the left
	/// stick and A's double tap step and start the window's game list (`down`: PCSX2's generic
	/// pad buttons held, a bit per GenericInputBinding). True while the list takes those (PadNav
	/// steps aside for them then). PSXR: the system chips above the list are PSXR's (Azahar's list
	/// has none): the list has the pad while the window's focus is on it, and `up` on its first
	/// game leaves it to PadNav (the chips). The Qt thread.
	bool FlatTakesList(bool up);
	void SetFlatPad(unsigned down);
} // namespace PsxrWindow
