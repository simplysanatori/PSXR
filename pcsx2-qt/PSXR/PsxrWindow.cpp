// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PsxrWindow.h"
#include "PsxrVrHost.h"
#include "frame_mirror.h"
#include "frame_log.h"

#include "vr/shell/vr_shell.h"

#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtWidgets/QWidget>

namespace
{
QPointer<FrameMirror> s_mirror;
QPointer<QTimer> s_follow;
bool s_vr = false;
bool s_game = false;

// What the mirror follows, as Azahar's GMainWindow tells it (citra_qt.cpp: SetVrShowing on each
// switch, SetGameRunning as a game starts and stops). Checked often rather than at each of
// PCSX2's and the PS1/PSP slot's own places: a game is running for the mirror when the VR shell
// has one (its window is not shown then).
void Follow()
{
	if (!s_mirror)
		return;
	const bool vr = PsxrVrHost::Active();
	if (vr != s_vr)
	{
		s_vr = vr;
		// The shell went with VR (Switch to Flat, the bumpers) and the menu with it: the mirror's
		// in-game menu shuts too (Azahar's DestroyXr: the menu's placement and window go).
		if (!vr && s_mirror->MenuOpen())
			s_mirror->SetMenuOpen(false);
		LOG_INFO(Frontend, "xr: PSXR's window: {}", vr ? "VR" : "Flat");
		s_mirror->SetVrShowing(vr);
	}
	const bool game = PsxrVrHost::GameRunning();
	if (game != s_game)
	{
		s_game = game;
		LOG_INFO(Frontend, "xr: PSXR's window: {}", game ? "a game runs" : "no game");
		// Azahar's game stop: an open in-game menu shuts with the game.
		if (!game && s_mirror->MenuOpen())
			s_mirror->SetMenuOpen(false);
		s_mirror->SetGameRunning(game);
	}
}
} // namespace

namespace PsxrWindow
{
	void Start(QWidget* main_window)
	{
		if (s_mirror || !main_window || !FrameMirror::Wanted())
			return;
		QPointer<QWidget> main = main_window;
		QTimer::singleShot(0, main_window, [main] {
			if (!main || s_mirror)
				return;
			s_mirror = new FrameMirror(main);
			// B with nothing open in the in-game menu (Azahar's SetCloseMenuHandler).
			s_mirror->SetCloseMenuHandler([] {
				if (PSXR::VR::VrShell* shell = PsxrVrHost::Shell())
					shell->CloseMenu();
			});
			// The mirror starts as in VR (Azahar's start state): Flat at once if not.
			s_vr = true;
			s_game = false;
			Follow();
			s_follow = new QTimer(s_mirror);
			s_follow->setInterval(100);
			QObject::connect(s_follow, &QTimer::timeout, s_mirror, [] { Follow(); });
			s_follow->start();
		});
	}

	void Stop()
	{
		delete s_mirror;
		s_mirror = nullptr;
	}

	void SetMenuOpen(bool open)
	{
		Follow(); // the game as the shell has it, before the menu
		if (s_mirror)
			s_mirror->SetMenuOpen(open);
	}

	void ShowInMenu()
	{
		if (s_mirror && s_mirror->MenuOpen())
			s_mirror->SetMenuWindow(true);
	}

	void Back()
	{
		if (s_mirror)
			s_mirror->Back();
	}

	bool ListTakesPad()
	{
		return s_mirror && s_mirror->ListTakesPad();
	}

	bool Started()
	{
		return s_mirror != nullptr;
	}
} // namespace PsxrWindow
