// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR's private libretro calls for World Scale and Window Parallax (Wave 2 contract, notes/WAVE2-CONTRACT.md; the
// host's copy is src/vr/libretro/psxr_libretro_vr.h). The blocks below are the contract's, verbatim.

#pragma once

#include "libretro.h"

/* PSXR next-scale: World Scale (Azahar VR's), how big the game world feels in Immersive, eased by the
 * host (notes/WAVE2-CONTRACT.md "World Scale"). Copied verbatim into each core. data: float *, the
 * percent now: 100 is the game's own scale, 10..400, more is bigger (the core's game units a metre
 * are its own times 100 / percent, for the head's movement and the eyes alike). Ask once per
 * retro_run while Immersive runs. false: no value from this host now; use the core option
 * <prefix>_world_scale (the same percent, not eased). */
#ifndef RETRO_ENVIRONMENT_PSXR_GET_WORLD_SCALE
#define RETRO_ENVIRONMENT_PSXR_GET_WORLD_SCALE (0x505C | RETRO_ENVIRONMENT_PRIVATE)
#endif

/* PSXR window parallax: the head's sideways move from in front of the screen, for Window Parallax in the
 * core's own stereo 3D (Azahar VR's g_holo_x; notes/WAVE2-CONTRACT.md "Window Parallax"). Copied verbatim
 * into each core. data: float *, -1..1 in half eye distances, right positive, smoothed by the host. An
 * eye's shift at a depth is then (its side + this) * the shift of that depth, for the 3D draws only (not
 * the HUD, not the Convergence move). Ask once per retro_run while <prefix>_window_parallax is enabled and
 * use one value for a whole game picture. false: no headset, 0. */
#ifndef RETRO_ENVIRONMENT_PSXR_GET_HEAD_OFFSET
#define RETRO_ENVIRONMENT_PSXR_GET_HEAD_OFFSET (0x505D | RETRO_ENVIRONMENT_PRIVATE)
#endif
