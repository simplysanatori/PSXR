// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR online: pcsx2-qt's side of the RomM session (src/vr/online/romm_session.h): the logins'
// files in PCSX2's data folder, the games folders of its settings, and the lists read again after
// a download.

#pragma once

namespace PSXR::VR
{
	class SettingsStore;
}

namespace PsxrOnline
{
	void Start(PSXR::VR::SettingsStore& store);
	void Stop(); ///< joins its threads; before the store goes
} // namespace PsxrOnline
