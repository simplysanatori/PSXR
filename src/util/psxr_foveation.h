// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR foveation, the PS1 side: Foveated Rendering on GPU_HW's upscaled VRAM target with a
// VK_KHR_fragment_shading_rate attachment, the same scheme as the PS2 core's GSFoveationVK (and Azahar VR's
// vk_render_manager.cpp before it). The host says what to do through RETRO_ENVIRONMENT_PSXR_GET_FOVEATION
// (notes/WAVE2-CONTRACT.md "Foveation"); the libretro core asks and hands the answer here.
//
// Off is the core as it was: with no yes from the host nothing here runs and no pipeline or pass changes. With
// a yes, the VRAM pipelines are made able to sit in a pass with the attachment, and only the 3D batches (PGXP
// polygons with a w per vertex that isn't the same at every vertex; not HUD, not shader blending, not interlaced)
// get pipelines that take its rate. VRAM writes, copies, fills, 2D draws and the display shaders stay at full rate.
//
// The rings are Azahar VR's (vk_foveation.h RateForDistance): ellipses of each eye's picture, radius 1 = half its
// size. PS1's picture is a rectangle of VRAM, and a game draws into the buffer it shows next, not the one shown
// now, so the rate image takes the finest rate over the rings in each of the last few displayed rectangles.

#pragma once

#include "common/types.h"

#include <vector>

namespace PSXRFoveation {

/// One answer of the host (the GET_FOVEATION call's fields).
struct Frame
{
  u32 level = 0;      ///< 0 Off, 1 Low, 2 Medium, 3 High
  float inner = 0.4f; ///< full rate inside this ellipse (1 = half the picture's size)
  float middle = 0.7f;
  u8 middle_rate = 0; ///< a rate texel: log2(width) << 2 | log2(height)
  u8 outer_rate = 0;
  float u[2] = {0.5f, 0.5f}; ///< each eye's centre in its picture, v down
  float v[2] = {0.5f, 0.5f};
  bool gaze = false;
  u64 serial = 0;
};

/// A picture in VRAM target pixels.
struct Rect
{
  float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
  bool operator==(const Rect&) const = default;
};

/// The host said yes in retro_load_game (before the device is made).
void SetFrontendCan(bool can);
bool FrontendCan();

/// The device has the attachment rate (set by the Vulkan side once the device is made), and what it allows.
void SetDeviceReady(bool ready, bool coarse_with_depth_writes, bool coarse_with_interlock);
bool DeviceReady();
/// Whether a pipeline may take the attachment's rate (else it shades every pixel).
bool PipelineMayCoarsen(bool reads_target, bool writes_depth, bool interlock);

/// Each retro_run's answer.
void SetFrame(const Frame& frame);
const Frame& GetFrame();

/// The device can foveate and the level is above Off.
bool Active();

/// GPU_HW::UpdateDisplay: the shown picture in the VRAM target (its size, the picture in target pixels). Kept
/// with the last few distinct ones.
void NotePicture(u32 target_width, u32 target_height, const Rect& picture);
/// A game, a reset or a new VRAM size: no pictures known.
void ForgetPictures();
/// Geometry 3D's convergence moves each eye's picture sideways: where each eye's picture is in VRAM against the
/// noted rectangle, in target pixels.
void SetEyeShift(float left_x, float right_x);

/// The rate of one rate-image texel at distance `d` (Azahar's RateForDistance).
u8 RateForDistance(const Frame& f, float d);
/// A value that changes when anything MakeRateImage reads for this target and eye does.
u64 InputsKey(const Frame& f, int eye, u32 width, u32 height);
/// The rate image of a `width` x `height` target in `texel`-pixel texels for `eye`: the finest rate over the
/// rings around that eye's centre in each known picture, all full rate where the target isn't the VRAM's size or
/// the level is Off.
void MakeRateImage(const Frame& f, int eye, u32 width, u32 height, u32 texel, std::vector<u8>* out);

} // namespace PSXRFoveation
