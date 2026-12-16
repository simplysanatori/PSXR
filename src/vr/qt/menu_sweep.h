// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR display: Azahar VR's menu sweep test driver (src/citra_qt/frame_menu_sweep.*, release/
// v1.6.0-rc3 c00087c07) for PCSX2's main window: every action of the menu bar that opens a window
// is checked (it shows, fits the screen with its buttons, every control can be reached with the
// pad's D-pad, the pad's B closes it) and closed again; the settings window's every page too
// (pad_sweep.h). Actions that quit, delete, download, reach the internet or change the app's mode
// are only listed. PSXR's addition to Azahar's: B tried first on each window.

#pragma once

#include <QtCore/QString>

#include <functional>

class QMainWindow;

namespace PSXR::VR::QtUi
{
/// Logs "xr test: sweep NN <menu > item> (<objectName>): ..." per action and pictures each window
/// as `dir`/sweep-NN-K.png. `vr`: the windows show on PSXR's window in the headset (only their
/// size has to fit then, as Azahar's). `back`: B as the mode has it (the pad's, or the headset
/// window's in VR); may be empty.
void MenuSweep(QMainWindow* main, const QString& dir, const std::function<void()>& back, bool vr);
}  // namespace PSXR::VR::QtUi
