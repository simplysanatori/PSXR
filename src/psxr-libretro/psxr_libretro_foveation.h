// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR's private libretro call for Foveated Rendering (Wave 2 contract, notes/WAVE2-CONTRACT.md "Foveation"; the
// host's copy is src/vr/libretro/psxr_libretro_vr.h). The block below is the contract's, verbatim.

#pragma once

#include "libretro.h"

/* PSXR foveation: where each eye looks and the rings of Foveated Rendering (notes/WAVE2-CONTRACT.md
 * "Foveation"). Copied verbatim into each core. data: struct retro_psxr_foveation *, version set by
 * the core; the host fills the rest. Ask once in retro_load_game, before the core's Vulkan device is
 * made (false: this host or its device can never foveate, don't set anything up, don't ask again),
 * then once per retro_run (it changes live; level 0 is Off). */
#ifndef RETRO_ENVIRONMENT_PSXR_GET_FOVEATION
#define RETRO_ENVIRONMENT_PSXR_GET_FOVEATION (0x505B | RETRO_ENVIRONMENT_PRIVATE)
#define RETRO_PSXR_FOVEATION_GAZE (1u << 0) /* the centres follow the eyes; else fixed where the head points */
struct retro_psxr_foveation_eye {
   float u, v;                 /* the full rate centre in this eye's picture: 0..1 across, 0..1 down (may be -0.1..1.1) */
};
struct retro_psxr_foveation {
   unsigned version;           /* 1 */
   unsigned level;             /* 0 Off, 1 Low, 2 Medium, 3 High */
   float inner_radius;         /* full rate inside this ellipse; 1.0 = half the picture's width and half its height */
   float middle_radius;        /* the middle ring's outer edge, same units, >= inner_radius */
   unsigned middle_rate;       /* a shading rate attachment texel: log2(fragment width) << 2 | log2(fragment height) */
   unsigned outer_rate;        /* the same, past the middle ring */
   struct retro_psxr_foveation_eye eye[2]; /* 0 left, 1 right (the eye rectangles of SET_VIDEO_VIEWS); mono: the same */
   unsigned flags;             /* RETRO_PSXR_FOVEATION_* */
   unsigned long long serial;  /* new when the host has a new answer */
};
#endif
