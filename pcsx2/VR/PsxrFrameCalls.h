// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0+

// PSXR: what the PS2 tells a VR frontend about each frame it presents, through libretro's
// environment calls: where each eye is (SET_VIDEO_VIEWS, when that changes), the head poses an
// Immersive frame was drawn for (PSXRImmersive), its depth for Z-Buffer 3D (PSXR_SET_DEPTH_IMAGE),
// and Foveated Rendering's rings (PSXR_GET_FOVEATION). The libretro core (pcsx2-libretro) calls it
// with its frontend's callback; pcsx2-qt's VR host with its own, answered by the same host code
// (src/vr/libretro/vr_calls.h). Layouts copied verbatim from src/vr/libretro/psxr_libretro_vr.h.

#pragma once

#include "GS/Renderers/Vulkan/VKLoader.h" // before libretro_vulkan.h (pcsx2-libretro/Main.cpp)
#include "libretro_vulkan.h"

#include <climits>

#ifndef RETRO_ENVIRONMENT_SET_VIDEO_VIEWS
#define RETRO_ENVIRONMENT_SET_VIDEO_VIEWS (95 | RETRO_ENVIRONMENT_EXPERIMENTAL)
#define RETRO_VIDEO_VIEW_EYE_LEFT 1
#define RETRO_VIDEO_VIEW_EYE_RIGHT 2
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
#endif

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

namespace VKLibretro
{
	struct Frame;
}

namespace PsxrFrameCalls
{
	/// A frame about to go to the frontend: its views when they changed, Immersive's poses for a
	/// tracked frame, its depth when the GS kept one. The thread that presents it.
	void Present(retro_environment_t env, const VKLibretro::Frame& frame);
	/// armsx2_has_3d: whether the game draws 3D (GSPsxr3D), sent with SET_VARIABLE when it changes.
	/// Present does it for each frame; a frontend that shows frames another way calls it per frame.
	void NoteHas3d(retro_environment_t env);
	/// Foveated Rendering's answer into the GS (GSFoveationVK.h). False: the frontend can't foveate.
	bool AskFoveation(retro_environment_t env);
	/// A game unloaded: the next frame says its views again.
	void Reset();
} // namespace PsxrFrameCalls
