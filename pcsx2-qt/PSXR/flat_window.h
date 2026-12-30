// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/WindowInfo.h"
#include "vr/flat/flat_presenter.h"

// pcsx2-qt's display window for the Flat presenter: the same for a PS2 game (PsxrVrHost) and a PS1
// or PSP one (PsxrCoreHost).
inline PSXR::VR::Flat::Window FlatWindowOf(const WindowInfo& wi)
{
	using Window = PSXR::VR::Flat::Window;
	Window w;
	if (wi.type == WindowInfo::Type::X11)
		w.type = Window::Type::Xlib;
	else if (wi.type == WindowInfo::Type::Wayland)
		w.type = Window::Type::Wayland;
	else if (wi.type == WindowInfo::Type::Win32)
		w.type = Window::Type::Win32;
	w.display = wi.display_connection;
	w.window = wi.window_handle;
	w.width = wi.surface_width;
	w.height = wi.surface_height;
	return w;
}
