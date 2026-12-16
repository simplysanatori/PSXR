// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-memory: Azahar VR's memwarn and memguard in pcsx2-qt: the memory watch (vr/shell/
// mem_warn.h) and what its levels do, for PS2 and for a PS1 or PSP game alike (Azahar's
// GMainWindow::FrameMemoryEvent, FrameMemoryAnswer, FrameMemoryTexturesOff, FrameMakeMemoryDialog),
// and the stop of a PS2 precache when memory runs low (Azahar's preload stop).
#pragma once

namespace PsxrMemWarn
{
	/// After the VR host started (PsxrDesktop::Initialize): the watch starts when the launcher's
	/// scope gives PSXR a memory limit (steam-frame/psxr.sh); the precache's stop is set up.
	void Start();
	/// Before the VR host goes.
	void Stop();
} // namespace PsxrMemWarn
