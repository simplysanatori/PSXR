// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR achievements: one short sound file over the game's own sound, on an Output of its own that
// closes after it (Volume and Mute apply).

#pragma once

#include <string>

namespace PSXR::VR {
class SettingsStore;
}

namespace PSXR::VR::Audio {

/// A .wav of 16-bit PCM, mono or stereo. Returns at once; one at a time (another is dropped).
void PlayWav(const std::string& path, SettingsStore* settings);

} // namespace PSXR::VR::Audio
