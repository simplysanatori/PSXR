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

// PSXR Wave 2 (notes/WAVE2-CONTRACT.md): the shown frame's depth, a private call. Copied verbatim
// into each core; layouts must match.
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

// The per-eye poses (frontend space) and field of view the presented tracked frame was drawn for:
// data const struct retro_vr_frame_state *, sent once per presented tracked frame before it is shown.
#ifndef RETRO_ENVIRONMENT_PSXR_SET_VIEW_POSES
#define RETRO_ENVIRONMENT_PSXR_SET_VIEW_POSES (0x505A | RETRO_ENVIRONMENT_PRIVATE)
#endif

// PSXR's own input id: the DualShock's Analog button (the mode switch on PS1 and PS2 pads), read
// as input_state(port, RETRO_DEVICE_JOYPAD, 0, PSXR_DEVICE_ID_JOYPAD_ANALOG). libretro has no id
// for it. The PS1 core reads it, and sets its option psxr_ps1_pad_mode to the mode. TODO: ARMSX2's
// libretro core doesn't (its bmap needs PadDualshock2::Inputs::PAD_ANALOG); pcsx2-qt has its own way.
#ifndef PSXR_DEVICE_ID_JOYPAD_ANALOG
#define PSXR_DEVICE_ID_JOYPAD_ANALOG 16
#endif

/* PSXR achievements: retro_get_memory_data's id for the console's scratchpad (PS1 1 KB, PS2 16 KB).
 * A core without one gives null. */
#ifndef PSXR_MEMORY_SCRATCHPAD
#define PSXR_MEMORY_SCRATCHPAD 0x5053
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

/* PSXR next-scale: World Scale (Azahar VR's), how big the game world feels in Immersive, eased by the
 * host (notes/WAVE2-CONTRACT.md "World Scale"). Copied verbatim into each core. data: float *, the
 * percent now: 100 is the game's own scale, 10..400, more is bigger (the core's game units a metre
 * are its own times 100 / percent, for the head's movement and the eyes alike). Ask once per
 * retro_run while Immersive runs. false: no value from this host now; use the core option
 * <prefix>_world_scale (the same percent, not eased). */
#ifndef RETRO_ENVIRONMENT_PSXR_GET_WORLD_SCALE
#define RETRO_ENVIRONMENT_PSXR_GET_WORLD_SCALE (0x505C | RETRO_ENVIRONMENT_PRIVATE)
#endif

/* PSXR: the size of Immersive's picture for a core that draws a window of its own rather than the headset's
 * whole view (the PS2): Azahar VR's Screen Size times Horizontal and Vertical Scale, eased by the host. data:
 * float[2], how much wider and taller than the game's own lens the picture is to be drawn (tangents); the
 * poses the core sends back carry the lens it drew with. Ask once per retro_run while Immersive runs. false: 1, 1. */
#ifndef RETRO_ENVIRONMENT_PSXR_GET_LENS_SCALE
#define RETRO_ENVIRONMENT_PSXR_GET_LENS_SCALE (0x505E | RETRO_ENVIRONMENT_PRIVATE)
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

/* PSXR next-memory: the memory check of a core's texture preload (Azahar VR's preload stop). Copied
 * verbatim into each core that preloads (PS1: psxr-libretro/psxr_libretro_memory.h). A core preloading
 * its texture pack asks every 8 textures or 64 MiB whether memory runs too low to go on (data: struct
 * retro_psxr_preload_check *): the host sets `stop`. Once the core stopped (and dropped what it
 * preloaded), it calls again with `stopped` set: the host tells the player. NULL data: is the call
 * there? */
#ifndef RETRO_ENVIRONMENT_PSXR_PRELOAD_CHECK
#define RETRO_ENVIRONMENT_PSXR_PRELOAD_CHECK (0x5070 | RETRO_ENVIRONMENT_PRIVATE)
struct retro_psxr_preload_check
{
  uint32_t loaded; /* textures preloaded so far */
  uint32_t total;  /* of how many */
  uint64_t bytes;  /* what they hold */
  bool stopped;    /* the core stopped the preload (the host only tells the player) */
  bool stop;       /* the host: stop now */
};
#endif
