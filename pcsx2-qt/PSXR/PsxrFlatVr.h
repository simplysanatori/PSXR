// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-visuals: Azahar VR's "Switch to VR?" (c00087c07: frame_xr/controls.cpp FlatFrame and
// FlatPromptFrame, citra_qt/citra_qt.cpp FrameVrPrompt). In Flat with a headset at hand, Menu held
// 3 s asks; it never switches by itself. A answers Yes (VR), B No. PSXR has no Flat menu, so the
// game a hold began in waits paused under the question, as Azahar's Flat menu holds it, and goes
// on after either answer, once A or B is let go. Start, as Azahar's mapper sends it in Flat: a tap
// only, as it is let go.

#pragma once

#include <cstdint>

class QWidget;

namespace PsxrFlatVr
{
	/// The main window is up: Menu is checked 60 times a second from now on (the Qt thread).
	void Start(QWidget* main_window);
	void Stop();
	/// The pad's pressed bindings, a bit per GenericInputBinding (PsxrDesktop's OnPad; any thread).
	/// True: the question takes this change (it shows, or this is the answer being let go).
	bool SetPad(uint32_t down);
	/// Start pressed or let go (Menu on the Frame's controllers; OnPad, the pad thread). In Flat with
	/// a headset at hand the game never sees it held: a tap (under 0.3 s) goes to it as it is let
	/// go, a 0.1 s Start (Azahar's mapper). True: PCSX2's bindings don't get the press.
	bool MenuButton(bool pressed);
	/// "Switch to VR?" shows, or the A or B that answered it is still held: the question takes the
	/// pad (any thread).
	bool TakesPad();
} // namespace PsxrFlatVr
