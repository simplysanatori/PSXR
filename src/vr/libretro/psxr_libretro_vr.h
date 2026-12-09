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

// PSXR's own input id: the DualShock's Analog button (the mode switch on PS1 and PS2 pads), read
// as input_state(port, RETRO_DEVICE_JOYPAD, 0, PSXR_DEVICE_ID_JOYPAD_ANALOG). libretro has no id
// for it. TODO: neither PS1 nor PS2 core reads it yet: the DuckStation wrapper's button_map needs
// AnalogController::Button::Analog, ARMSX2's bmap PadDualshock2::Inputs::PAD_ANALOG.
#ifndef PSXR_DEVICE_ID_JOYPAD_ANALOG
#define PSXR_DEVICE_ID_JOYPAD_ANALOG 16
#endif
