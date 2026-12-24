// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A newer PSXR on GitHub: once a day, when the window opens, a release build (PSXR_RELEASE_BUILD) on a PC asks
// for the latest release and offers its page. Nothing is downloaded or replaced. PCSX2's and ARMSX2's own
// updater stays off (AutoUpdaterDialog::isSupported). The Frame's and the Android builds never ask.

class QWidget;

namespace PsxrUpdate
{
	bool IsSupported();
	/// asked: the player pressed Check for Updates (any time, and it says so when there is nothing newer).
	void Check(QWidget* window, bool asked);
} // namespace PsxrUpdate
