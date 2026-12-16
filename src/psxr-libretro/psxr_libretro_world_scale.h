// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR's private libretro call for World Scale (Wave 2 contract, notes/WAVE2-CONTRACT.md "World Scale"; the host's
// copy is src/vr/libretro/psxr_libretro_vr.h). The block below is the contract's, verbatim.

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
