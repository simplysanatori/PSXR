// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0+
// PSXR: moved from pcsx2-libretro/Main.cpp (retro_run's present, AskFoveation) to be shared.

#include "VR/PsxrFrameCalls.h"
#include "VR/PSXRImmersive.h"

#include "GS/GS.h"
#include "GS/Renderers/Common/GSPsxrDepth.h"
#include "GS/Renderers/Vulkan/GSFoveationVK.h"
#include "GS/Renderers/Vulkan/VKLibretro.h"

#include <chrono>
#include <cstring>
#include <mutex>

namespace PsxrFrameCalls
{
	namespace
	{
		std::mutex s_mutex;
		bool s_views_stereo = false;  // views were sent (stereo, or Immersive's tracked mono)
		bool s_views_tracked = false; // PSXR Immersive: the last views carried RETRO_VIDEO_VIEWS_FLAG_TRACKED
		u32 s_views_eye[2][4] = {};
		bool s_depth_refused = false;

		// PSXR has_3d (armsx2_has_3d, read back by the host: SET_VARIABLE), with PS1's hysteresis
		// (DuckStation psxr-wave2): a frame is 3D with kFrameDraws perspective draws or more
		// (GSPsxr3D); "true" after kOnFrames such frames, "false" once the boot grace is over with
		// none yet, and again only after kOffAfter without one (a long menu or video stays 3D).
		using Clock = std::chrono::steady_clock;
		constexpr u32 kFrameDraws = 8;
		constexpr u32 kOnFrames = 30;
		constexpr auto kGrace = std::chrono::seconds(15);
		constexpr auto kOffAfter = std::chrono::minutes(5);
		Clock::time_point s_start{};
		Clock::time_point s_last_3d{};
		u32 s_3d_frames = 0;
		int s_has_3d_sent = -1; // -1 none yet, 0 false, 1 true

		void NoteHas3dLocked(retro_environment_t env);
	} // namespace

	void NoteHas3d(retro_environment_t env)
	{
		std::lock_guard lock(s_mutex);
		NoteHas3dLocked(env);
	}

	namespace
	{
		void NoteHas3dLocked(retro_environment_t env)
		{
			const Clock::time_point now = Clock::now();
			if (s_start == Clock::time_point{})
				s_start = now;
			const u32 draws = GSPsxr3D::s_draws.exchange(0, std::memory_order_relaxed);
			if (draws >= kFrameDraws)
			{
				s_last_3d = now;
				if (s_3d_frames < kOnFrames)
					s_3d_frames++;
			}
			int want = s_has_3d_sent;
			if (s_3d_frames >= kOnFrames && s_has_3d_sent != 1 && s_last_3d == now)
				want = 1;
			else if (s_has_3d_sent == -1 && s_3d_frames < kOnFrames && now - s_start >= kGrace)
				want = 0; // the boot is over and nothing 3D was drawn
			else if (s_has_3d_sent == 1 && now - s_last_3d >= kOffAfter)
			{
				want = 0;
				s_3d_frames = 0;
			}
			if (want == s_has_3d_sent)
				return;
			s_has_3d_sent = want;
			retro_variable var = {"armsx2_has_3d", want ? "true" : "false"};
			env(RETRO_ENVIRONMENT_SET_VARIABLE, &var);
		}
	} // namespace

	void Present(retro_environment_t env, const VKLibretro::Frame& frame)
	{
		std::lock_guard lock(s_mutex);
		NoteHas3dLocked(env);
		// PSXR: each eye's part of the frame, sent when it changes (none: a flat frame again).
		// PSXR Immersive: a frame the head's pose went into is TRACKED; without stereo both eyes get the
		// whole (mono) frame, so a tracked frame always has its two views.
		const bool tracked = PSXRImmersive::Tracked();
		u32 eye[2][4];
		std::memcpy(eye, frame.eye, sizeof(eye));
		if (!frame.stereo && tracked)
		{
			for (unsigned i = 0; i < 2; i++)
			{
				eye[i][0] = 0;
				eye[i][1] = 0;
				eye[i][2] = frame.width;
				eye[i][3] = frame.height;
			}
		}
		const bool has_views = frame.stereo || tracked;
		if (has_views != s_views_stereo || tracked != s_views_tracked ||
			(has_views && std::memcmp(eye, s_views_eye, sizeof(s_views_eye)) != 0))
		{
			s_views_stereo = has_views;
			s_views_tracked = tracked;
			std::memcpy(s_views_eye, eye, sizeof(s_views_eye));
			static retro_video_view views[2];
			for (unsigned i = 0; i < 2; i++)
			{
				views[i] = {eye[i][0], eye[i][1], eye[i][2], eye[i][3], 0,
					i == 0 ? static_cast<unsigned>(RETRO_VIDEO_VIEW_EYE_LEFT) : static_cast<unsigned>(RETRO_VIDEO_VIEW_EYE_RIGHT),
					eye[i][3] ? static_cast<float>(eye[i][2]) / static_cast<float>(eye[i][3]) : 0.0f};
			}
			static retro_video_views info;
			info = {};
			info.views = has_views ? views : nullptr;
			info.num_views = has_views ? 2 : 0;
			info.flags = tracked ? RETRO_VIDEO_VIEWS_FLAG_TRACKED : 0;
			info.reference_space = RETRO_VR_REFERENCE_SPACE_LOCAL;
			env(RETRO_ENVIRONMENT_SET_VIDEO_VIEWS, &info);
		}
		if (tracked)
			PSXRImmersive::ShownFrame(env, frame.take, frame.stereo); // PSXR Immersive: the poses it was drawn for
		// ---- PSXR depth (ps2-depth lane) ----
		// With the frame: the host takes it for this frame only. A frame
		// without kept depth (FMVs, 2D screens) sends none and is shown flat.
		if (frame.depth_view && !s_depth_refused)
		{
			static retro_vulkan_image depth_image;
			depth_image = {};
			depth_image.image_view = frame.depth_view;
			depth_image.image_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			depth_image.create_info = {
				VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0,
				frame.depth_image, VK_IMAGE_VIEW_TYPE_2D, frame.depth_format,
				{VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
					VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
				{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
			retro_psxr_depth_image depth = {};
			depth.version = 1;
			depth.image = &depth_image;
			depth.flags = RETRO_PSXR_DEPTH_REVERSED;
			if (!env(RETRO_ENVIRONMENT_PSXR_SET_DEPTH_IMAGE, &depth))
				s_depth_refused = true;
		}
		// ---- end PSXR depth ----
	}

	bool AskFoveation(retro_environment_t cb)
	{
		retro_psxr_foveation f = {};
		f.version = 1;
		if (!cb || !cb(RETRO_ENVIRONMENT_PSXR_GET_FOVEATION, &f) || f.version < 1)
			return false;
		GSFoveation::Frame frame;
		frame.level = f.level;
		frame.inner = f.inner_radius;
		frame.middle = f.middle_radius;
		frame.middle_rate = static_cast<u8>(f.middle_rate);
		frame.outer_rate = static_cast<u8>(f.outer_rate);
		// The core's eyes may be swapped (Swap Eyes): the host's left eye sees the packed target's right half then.
		for (int e = 0; e < 2; e++)
		{
			const int from = GSConfig.StereoSwapEyes ? 1 - e : e;
			frame.u[e] = f.eye[from].u;
			frame.v[e] = f.eye[from].v;
		}
		frame.gaze = (f.flags & RETRO_PSXR_FOVEATION_GAZE) != 0;
		frame.serial = f.serial;
		GSFoveation::SetFrame(frame);
		return true;
	}
	void Reset()
	{
		std::lock_guard lock(s_mutex);
		s_views_stereo = false;
		s_views_tracked = false;
		std::memset(s_views_eye, 0, sizeof(s_views_eye));
		s_start = s_last_3d = Clock::time_point{};
		s_3d_frames = 0;
		s_has_3d_sent = -1;
	}
} // namespace PsxrFrameCalls
