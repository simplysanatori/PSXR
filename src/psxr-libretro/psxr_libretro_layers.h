// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR_SET_LAYERS as the PSXR frontend declares it (src/vr/libretro/psxr_libretro_vr.h on PSXR's diorama branch),
// copied verbatim. Its own header so a later copy in test_host/psxr_libretro_vr.h doesn't clash (same guard).

#pragma once

#include "libretro.h"
#include "libretro_vulkan.h"

/* PSXR diorama: a 2D game's layers for the Diorama (notes/WAVE2-CONTRACT.md "Layers"). Copied
 * verbatim into each core. Only while the core option psxr_layers = enabled; once per presented
 * frame, after set_image. `false` from the host: don't call again this session. */
#ifndef RETRO_ENVIRONMENT_PSXR_SET_LAYERS
#define RETRO_ENVIRONMENT_PSXR_SET_LAYERS (0x5059 | RETRO_ENVIRONMENT_PRIVATE)
#define RETRO_PSXR_LAYER_BACKDROP (1u << 0)
#define RETRO_PSXR_LAYER_HUD      (1u << 1)
#define RETRO_PSXR_LAYER_SPRITE   (1u << 2)
struct retro_psxr_layer {
   unsigned id;        /* stable across frames (the router's arrays are indexed by it), 0..7 */
   float depth_norm;   /* 0 back .. 1 front, the core's guess; By Role may bias it */
   unsigned flags;
};
struct retro_psxr_layers {
   unsigned version;                        /* 1 */
   const struct retro_vulkan_image *image;  /* one 2D array image, `count` array layers, RGBA8 sRGB, alpha 0 where empty, same size as the shown frame, back to front */
   unsigned count;                          /* <= 8 */
   const struct retro_psxr_layer *layers;
   unsigned long long serial;               /* new each frame */
};
#endif
