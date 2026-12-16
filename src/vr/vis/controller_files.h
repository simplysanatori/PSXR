// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-visuals: Show Controllers' files. The Steam Frame controllers' render models are only
// read from the player's own SteamVR (the Frame's /opt/steamvr, a PC's SteamVR install) and
// converted on first use into the data folder (Azahar VR: its installer on the Frame, citra_qt's
// EnsureControllerModels on a PC), with lodepng reading SteamVR's images. Nothing of Valve's
// ships with PSXR.

#pragma once

#include <array>
#include <string>
#include <vector>

#include "core/frame_controller_models.h"
#include "frame_xr/vis/model_file.h"

namespace PSXR::VR::Vis {

/// lodepng: a PNG file into tight RGB rows from the top (the converter's ImageLoader).
bool LoadPngRgb(const std::string& path, FrameControllerModels::Image* out);

/// The SteamVR folders on this machine with the Steam Frame controllers' render models, the
/// likeliest first: the Frame's (FrameControllerModels::kRenderModels), then each SteamVR install
/// (FrameControllerModels::SteamVrRoots). PSXR_STEAMVR (a SteamVR folder): that one only.
std::vector<std::string> FrameControllerSources();

/// `dir`/frame_controller_left.model and _right.model, converted from the first source that has
/// them unless both are already there. Not on the XR thread (a conversion takes a second or so).
/// False with the reason in `error` (no SteamVR, no models in it, a file that fails).
bool EnsureControllerModels(const std::string& dir, std::string* error);

/// Both hands' files from `dir` (Azahar VR's ReadControllerModels). False with the file and the
/// reason in `error`.
bool ReadControllerModels(const std::string& dir, std::array<FrameXr::Vis::ModelFile, 2>& files,
                          std::string& error);

} // namespace PSXR::VR::Vis
