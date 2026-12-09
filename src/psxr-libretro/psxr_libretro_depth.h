// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR's private libretro call for the shown frame's depth (Wave 2 contract, notes/WAVE2-CONTRACT.md; the host's
// copy is src/vr/libretro/psxr_libretro_vr.h). Layouts must match the host's.

#pragma once

#include "libretro.h"

struct retro_vulkan_image;

#ifndef RETRO_ENVIRONMENT_PSXR_SET_DEPTH_IMAGE
#define RETRO_ENVIRONMENT_PSXR_SET_DEPTH_IMAGE (0x5058 | RETRO_ENVIRONMENT_PRIVATE)
#define RETRO_PSXR_DEPTH_REVERSED (1u << 0) /* 1 near, 0 far */
#define RETRO_PSXR_DEPTH_LINEAR   (1u << 1) /* already linear 0..1 eye distance */
struct retro_psxr_depth_image {
   unsigned version;                        /* 1 */
   const struct retro_vulkan_image *image;  /* sampled view of the depth (or a colour copy, R16/R32F), same size and rectangles as the colour image */
   float near_z, far_z;                     /* 0, 0: unknown */
   unsigned flags;
};
#endif
