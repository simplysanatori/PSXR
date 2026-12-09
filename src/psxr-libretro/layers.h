// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR layers for PS1 (ps1-layers lane): a 2D game's frame in Diorama layers (WAVE2-CONTRACT.md "Layers").
// The split is GPU_HW's (core/psxr_stereo.h "PSXR layers"); this file has the core option and hands the layers to
// the frontend with RETRO_ENVIRONMENT_PSXR_SET_LAYERS.

#pragma once

#include "libretro.h"

#include <vector>

class GPUTexture;

namespace PSXRLayers {

/// The core options this feature adds (psxr_layers).
void AppendVariables(std::vector<retro_variable>& vars);

/// Reads the options (load and every option update).
void ApplyOptions(retro_environment_t env);

/// After video_refresh of a presented frame: splits `shown` (the frame just handed over, flat, not side by side)
/// and sends the layers. Nothing while psxr_layers is off, the game has 3D or the frontend said no.
void AfterPresent(retro_environment_t env, GPUTexture* shown);

/// The Vulkan device is going away.
void DestroyDeviceObjects();

/// Game unloaded: the frontend may take layers again next session.
void Reset();

} // namespace PSXRLayers
