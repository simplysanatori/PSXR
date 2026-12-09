// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR frame gen: where the player's own Lossless.dll is, for the menu and the runner. The list
// of places is Azahar VR's (frame_gen_logic.h CandidateLosslessDllPaths); the user folder is
// PSXR's (the host's --save folder). Nothing of Lossless.dll is bundled, downloaded or copied
// anywhere but the player's own user folder, and only when the player imports it.

#pragma once

#include <string>
#include <vector>

#include "vr/framegen/frame_gen_logic.h"

namespace PSXR::VR::FrameGen {

/// The host's user folder (where Import Lossless.dll copies to: <folder>/lsfg/Lossless.dll).
void SetUserFolder(const std::string& folder);
std::string UserFolder();
/// Azahar's places, in order: PSXR_LSFG_DLL, the user folder, Steam's Lossless Scaling folders.
std::vector<std::string> CandidatePaths();

/// True once a probe found a Lossless.dll with the LSFG shaders in one of CandidatePaths. The
/// first call starts the probe on its own thread (it reads the file); false until it has
/// answered. RequestFrameGenRecheck (an import) makes the next call look again.
bool LosslessDllFound();
/// Waits for a probe that is running (tests).
void WaitDllProbe();

/// Import Lossless.dll's choices: Lossless.dll files that exist in CandidatePaths (but the user
/// folder's own copy) and in the home folder's Downloads and Desktop.
std::vector<std::string> ImportChoices();
/// A path as the menu shows it: the home folder as "~".
std::string ShownPath(const std::string& path);
/// ImportLosslessDll(from, UserFolder()) on its own thread (Azahar: off the GUI and XR threads).
void ImportLosslessDllAsync(const std::string& from);
/// The last import's result, once it finished (NotRead before any).
LosslessImport LastImport(bool* done);

} // namespace PSXR::VR::FrameGen
