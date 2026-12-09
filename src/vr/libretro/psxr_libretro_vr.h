// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// The experimental libretro view/VR calls (95-98), as in PPSSPP's libretro-common libretro.h.
// DuckStation's bundled libretro.h predates them; layouts must match the cores' copies.

#pragma once

#include "libretro.h"

#ifndef RETRO_ENVIRONMENT_SET_VIDEO_VIEWS
#define RETRO_ENVIRONMENT_SET_VIDEO_VIEWS (95 | RETRO_ENVIRONMENT_EXPERIMENTAL)
#define RETRO_ENVIRONMENT_GET_VIDEO_VIEWS_STATUS (96 | RETRO_ENVIRONMENT_EXPERIMENTAL)
#define RETRO_ENVIRONMENT_GET_VR_FRAME_STATE (97 | RETRO_ENVIRONMENT_EXPERIMENTAL)
#define RETRO_ENVIRONMENT_GET_VR_HEAD_POSE (98 | RETRO_ENVIRONMENT_EXPERIMENTAL)

#define RETRO_VIDEO_VIEWS_STATUS_PRESENTS (1 << 0)
#define RETRO_VIDEO_VIEWS_STATUS_STEREO (1 << 1)
#define RETRO_VIDEO_VIEWS_STATUS_HMD (1 << 2)

#define RETRO_VIDEO_VIEW_EYE_NONE 0
#define RETRO_VIDEO_VIEW_EYE_LEFT 1
#define RETRO_VIDEO_VIEW_EYE_RIGHT 2
#define RETRO_VIDEO_VIEWS_MAX 8
#define RETRO_VIDEO_VIEWS_FLAG_TRACKED (1 << 0)

enum retro_vr_reference_space
{
  RETRO_VR_REFERENCE_SPACE_LOCAL = 0,
  RETRO_VR_REFERENCE_SPACE_STAGE = 1,
  RETRO_VR_REFERENCE_SPACE_DUMMY = INT_MAX
};

struct retro_video_view
{
  unsigned x;
  unsigned y;
  unsigned width;
  unsigned height;
  unsigned screen;
  unsigned eye;
  float aspect_ratio;
};

struct retro_video_views
{
  const struct retro_video_view* views;
  unsigned num_views;
  unsigned flags;
  enum retro_vr_reference_space reference_space;
  unsigned recommended_view_width;
  unsigned recommended_view_height;
};

#define RETRO_VR_FRAME_RECENTERED (1u << 0)
#define RETRO_VR_FRAME_TARGET_RESIZED (1u << 1)

struct retro_vr_eye_state
{
  float position[3];
  float orientation[4]; // x, y, z, w
  float fov_tan[4];     // left, right, up, down (positive magnitudes)
};

struct retro_vr_frame_state
{
  struct retro_vr_eye_state eyes[2];
  uint32_t flags;
};
#endif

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
