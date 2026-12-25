// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

#include "PSXRImmersive.h"

#include "VR/CameraDriver.h"

#include "GS/Renderers/Common/GSPsxrEyes.h"

#include "DebugTools/Breakpoints.h"
#include "VMManager.h"

#include "common/Console.h"

#include "fmt/format.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <cstdlib>
#include <cstring>
#include <string>
#include <limits.h>
#include <stdint.h>

// The experimental VR calls as in PSXR's src/vr/libretro/psxr_libretro_vr.h (copied verbatim: layouts must
// match the frontend's); 3rdparty/libretro/libretro.h predates them.
#ifndef RETRO_ENVIRONMENT_GET_VR_FRAME_STATE
#define RETRO_ENVIRONMENT_GET_VR_FRAME_STATE (97 | RETRO_ENVIRONMENT_EXPERIMENTAL)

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
#ifndef RETRO_ENVIRONMENT_PSXR_SET_VIEW_POSES
// PSXR Wave 2 (notes/WAVE2-CONTRACT.md, "Poses of the shown frame"): data const struct retro_vr_frame_state *, sent
// once per presented tracked frame before it is shown.
#define RETRO_ENVIRONMENT_PSXR_SET_VIEW_POSES (0x505A | RETRO_ENVIRONMENT_PRIVATE)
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

namespace PSXRImmersive
{
	namespace
	{
		// pcsx2-qt calls in from the CPU thread (vsync) and the GS thread (ShownFrame); the libretro
		// core from its one thread. The state below is the mutex's.
		std::recursive_mutex s_mutex;
		bool s_enabled = false;
		bool s_tracked = false;
		bool s_ok_sent = false;
		bool s_ok_reported = false;
		bool s_3d_reported = false;
		bool s_window_reported = false;
		float s_half_ipd = 0.032f; // metres, from the frontend's eyes
		constexpr float kHudMetres = 1.5f; // where the game's HUD stands up to 100 % World Scale
		// PSXR next-scale: World Scale, percent: the frontend's eased value each frame, else armsx2_world_scale.
		float s_world_option = 100.0f;
		float s_world = 100.0f;
		float s_world_logged = 0.0f; // the log: each 5 % of a change, and where it holds
		bool s_world_still = false;
		// PSXR n-immersive: Camera Pullback (armsx2_camera_pullback), metres back along the game camera's own axis at
		// the game's World Scale, eased as Azahar VR's (immersive.cpp: 0.06 s towards 0, 0.14 s away from it).
		float s_pullback_option = 0.0f;
		float s_pullback = 0.0f;
		std::chrono::steady_clock::time_point s_pullback_at = {};
		bool s_pullback_runs = false; // eased since Immersive took the camera; at once the first time
		unsigned s_frame_state_retry = 0; // retro_runs until GET_VR_FRAME_STATE is asked again after a refusal
		bool s_frame_state_said = false;

		// The frame states handed out, by HeadSnapshot::serial, for the frame that shows each (ShownFrame).
		constexpr u32 kHanded = 64;
		struct Handed
		{
			u32 serial = 0;
			retro_vr_frame_state fs = {};
		};
		Handed s_handed[kHanded];
		u32 s_serial = 0;
		bool s_poses_refused = false; // the frontend said no to SET_VIEW_POSES: not sent again
		u32 s_poses_sent = 0, s_poses_missed = 0;

		// Camera takes between the vsync's take and the one the presented frame shows (the step test in
		// bin/resources/vr-profiles/SLUS-21207.md). PSXR_IMMERSIVE_TAKES_BACK overrides it (development).
		u32 TakesBack()
		{
			static const u32 back = [] {
				const char* env = std::getenv("PSXR_IMMERSIVE_TAKES_BACK");
				return env && *env ? static_cast<u32>(std::strtoul(env, nullptr, 10)) : 2u;
			}();
			return back;
		}

		// PSXR_IMMERSIVE_POSE=yaw,pitch[,x,y,z] (degrees, metres): a fixed head for desktop runs without a frontend
		// pose. Development only.
		bool DevPose(VR::CameraDriver::HeadSnapshot* head)
		{
			const char* env = std::getenv("PSXR_IMMERSIVE_POSE");
			if (!env || !*env)
				return false;
			float v[5] = {};
			int n = 0;
			const char* p = env;
			while (n < 5 && *p)
			{
				char* end = nullptr;
				v[n++] = std::strtof(p, &end);
				if (end == p)
					break;
				p = (*end == ',') ? end + 1 : end;
			}
			const float yaw = v[0] * 3.14159265f / 180.0f, pitch = v[1] * 3.14159265f / 180.0f;
			const float cy = std::cos(yaw * 0.5f), sy = std::sin(yaw * 0.5f);
			const float cp = std::cos(pitch * 0.5f), sp = std::sin(pitch * 0.5f);
			// yaw about +Y, then pitch about +X (x, y, z, w)
			const float q[4] = {cy * sp, sy * cp, -sy * sp, cy * cp};
			std::memcpy(head->orientation, q, sizeof(q));
			head->position[0] = v[2];
			head->position[1] = v[3];
			head->position[2] = v[4];
			head->valid = true;
			return true;
		}
	}

	// PSXR_EE_MEMLOG=START-END[:r|w|rw],... (hex EE addresses): log every EE access to the range with its pc and ra,
	// and go on (the debugger's memchecks, instrumentation on). How a game's camera is found (notes next to each
	// profile). Development only: memchecks slow the recompiler down.
	void InstallDevMemLog();

	namespace
	{
		// How far each eye's picture moves things, for the frames the GS draws from here on (GSPsxrEyes).
		void SetEyeShift()
		{
			float shift = -1.0f;
			VR::CameraDriver::Take t;
			if (s_enabled && VR::CameraDriver::GetStatus().tracking)
			{
				shift = 0.0f;
				if (VR::CameraDriver::LatestTake(&t) && t.units_per_metre > 0.0f && t.fov_tan_h > 0.0f)
				{
					// PSXR next-scale: World Scale: a bigger world is fewer game units a metre (Azahar VR's
					// solve), for the eyes and the HUD's place alike.
					const float units = t.units_per_metre * 100.0f / s_world;
					// Over 100 % the HUD goes back with the world, as Azahar VR's Full modes' screen (the grip's
					// stick forward). Never nearer: the window's sides would cut it.
					const float hud = kHudMetres * std::max(s_world / 100.0f, 1.0f);
					GSPsxrEyes::s_hud_q.store(1.0f / (hud * units), std::memory_order_relaxed);
					shift = s_half_ipd * units / t.fov_tan_h;
				}
			}
			const float was = GSPsxrEyes::s_shift.exchange(shift, std::memory_order_relaxed);
			if ((was > 0.0f) != (shift > 0.0f))
				Console.WriteLnFmt("(VR) Immersive: {} (half eye distance {:.1f} mm, {:.3f} units a metre, lens tan {:.3f})",
					shift > 0.0f ? "each eye from its own place" : "one picture for both eyes", s_half_ipd * 1000.0f,
					t.units_per_metre, t.fov_tan_h);
		}

		void EasePullback()
		{
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - s_pullback_at).count(), 0.0f, 0.1f);
			const float was = s_pullback;
			s_pullback_at = now;
			const float tau = std::abs(s_pullback_option) < std::abs(s_pullback) ? 0.06f : 0.14f;
			if (!s_pullback_runs || std::abs(s_pullback_option - s_pullback) < 1e-3f)
				s_pullback = s_pullback_option;
			else
				s_pullback += (s_pullback_option - s_pullback) * (1.0f - std::exp(-dt / tau));
			s_pullback_runs = true;
			if (s_pullback == s_pullback_option && s_pullback != was)
				Console.WriteLnFmt("(VR) Immersive: Camera Pullback {:.2f} m{}", s_pullback,
					VR::CameraDriver::GetStatus().has_pullback ? "" : " (this game's profile has none)");
		}
	} // namespace

	void InstallDevMemLog()
	{
		static bool s_done = false;
		const char* env = std::getenv("PSXR_EE_MEMLOG");
		if (s_done || !env || !*env || !VMManager::HasValidVM() || VMManager::GetState() != VMState::Running)
			return;
		s_done = true;
		std::string list(env);
		size_t pos = 0;
		while (pos < list.size())
		{
			size_t end = list.find(',', pos);
			if (end == std::string::npos)
				end = list.size();
			const std::string item = list.substr(pos, end - pos);
			pos = end + 1;
			char* p = nullptr;
			const u32 start = static_cast<u32>(std::strtoul(item.c_str(), &p, 16));
			if (!p || *p != '-')
				continue;
			const u32 stop = static_cast<u32>(std::strtoul(p + 1, &p, 16));
			MemCheckCondition cond = MEMCHECK_WRITE;
			if (p && *p == ':')
				cond = !std::strcmp(p + 1, "r") ? MEMCHECK_READ : !std::strcmp(p + 1, "rw") ? MEMCHECK_READWRITE : MEMCHECK_WRITE;
			CBreakPoints::AddMemCheck(BREAKPOINT_EE, start, stop, cond, MEMCHECK_BOTH);
			CBreakPoints::ChangeMemCheckInstrumentation(BREAKPOINT_EE, start, stop, true,
				fmt::format("memlog {:08X}-{:08X} pc={{pc}} ra={{ra}}", start, stop), true);
			Console.WriteLnFmt("(VR) dev memlog on {:08X}-{:08X}", start, stop);
		}
	}

	void ApplyOptions(retro_environment_t env)
	{
		std::lock_guard lock(s_mutex);
		retro_variable var = {"armsx2_immersive", nullptr};
		const bool on = env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && !std::strcmp(var.value, "enabled");
		if (on != s_enabled)
			Console.WriteLnFmt("(VR) Immersive {}", on ? "on" : "off");
		s_enabled = on;
		// PSXR next-scale: World Scale where the frontend doesn't ease it (PSXR_GET_WORLD_SCALE).
		retro_variable world = {"armsx2_world_scale", nullptr};
		const float pct = env(RETRO_ENVIRONMENT_GET_VARIABLE, &world) && world.value ? std::strtof(world.value, nullptr) : 100.0f;
		s_world_option = std::isfinite(pct) ? std::clamp(pct, 10.0f, 400.0f) : 100.0f;
		// PSXR n-immersive: Camera Pullback, centimetres, and HUD Spacing, percent (the GS thread's).
		const auto number = [env](const char* key, int fallback, int least, int most) {
			retro_variable v = {key, nullptr};
			return env(RETRO_ENVIRONMENT_GET_VARIABLE, &v) && v.value && *v.value ? std::clamp(std::atoi(v.value), least, most) :
			                                                                        fallback;
		};
		s_pullback_option = static_cast<float>(number("armsx2_camera_pullback", 0, -100, 300)) * 0.01f;
		const int spacing_x = number("armsx2_hud_spacing_x", 100, 0, 150), spacing_y = number("armsx2_hud_spacing_y", 100, 0, 150);
		const int was_x = GSPsxrEyes::s_hud_spacing_x.exchange(spacing_x, std::memory_order_relaxed);
		const int was_y = GSPsxrEyes::s_hud_spacing_y.exchange(spacing_y, std::memory_order_relaxed);
		if (was_x != spacing_x || was_y != spacing_y)
			Console.WriteLnFmt("(VR) Immersive: HUD Spacing {}% across, {}% up and down", spacing_x, spacing_y);
		VR::CameraDriver::SetEnabled(on);
	}

	void BeforeFrame(retro_environment_t env)
	{
		std::lock_guard lock(s_mutex);
		InstallDevMemLog();
		VR::CameraDriver::HeadSnapshot head;
		// PSXR next-scale: World Scale for this frame: the frontend's eased value, else the option's.
		float world = 0.0f;
		const float was_world = s_world;
		s_world = s_enabled && env(RETRO_ENVIRONMENT_PSXR_GET_WORLD_SCALE, &world) && std::isfinite(world) && world > 0.0f ?
		              std::clamp(world, 10.0f, 400.0f) :
		              s_world_option;
		const bool still = std::abs(s_world - was_world) < 1e-3f;
		if (s_world_logged <= 0.0f || std::abs(s_world / s_world_logged - 1.0f) >= 0.05f ||
			(still && !s_world_still && s_world != s_world_logged))
		{
			Console.WriteLnFmt("(VR) Immersive: World Scale {:.1f}%", s_world);
			s_world_logged = s_world;
		}
		s_world_still = still;
		SetEyeShift();
		if (!s_enabled)
		{
			VR::CameraDriver::SetHead(head);
			s_pullback_runs = false;
			return;
		}
		if (!DevPose(&head) && (s_frame_state_retry == 0 || --s_frame_state_retry == 0))
		{
			retro_vr_frame_state fs = {};
			if (env(RETRO_ENVIRONMENT_GET_VR_FRAME_STATE, &fs))
			{
				if (++s_serial == 0)
					++s_serial;
				s_handed[s_serial % kHanded] = {s_serial, fs};
				head.serial = s_serial;
				// The head: between the eyes, turned as the eyes are (both carry the head's orientation).
				for (int i = 0; i < 3; i++)
					head.position[i] = 0.5f * (fs.eyes[0].position[i] + fs.eyes[1].position[i]);
				std::memcpy(head.orientation, fs.eyes[0].orientation, sizeof(head.orientation));
				head.valid = true;
				float d2 = 0.0f;
				for (int i = 0; i < 3; i++)
					d2 += (fs.eyes[1].position[i] - fs.eyes[0].position[i]) * (fs.eyes[1].position[i] - fs.eyes[0].position[i]);
				// 3D Depth brings them closer, down to none: still a picture for each eye, the same one.
				if (const float half = 0.5f * std::sqrt(d2); half < 0.05f)
					s_half_ipd = std::max(half, 1e-5f);
			}
			else
			{
				// No headset now (or a frontend without the call): no pose, so the camera stays the game's. Asked
				// again about once a second.
				s_frame_state_retry = 60;
				if (!s_frame_state_said)
					Console.WriteLn("(VR) Immersive: the frontend gives no VR frame state; the camera stays the game's.");
				s_frame_state_said = true;
			}
		}
		// PSXR next-scale: World Scale for the head's movement too. A profile's head_x/y/z ops take metres at
		// their own scale (none of the shipped ones has one yet): a bigger world is fewer game units a metre,
		// as for the eyes.
		if (head.valid)
			for (float& p : head.position)
				p *= 100.0f / s_world;
		EasePullback();
		head.pullback = s_pullback * 100.0f / s_world;
		if (float lens[2]; env(RETRO_ENVIRONMENT_PSXR_GET_LENS_SCALE, lens))
			std::memcpy(head.lens_scale, lens, sizeof(lens));
		VR::CameraDriver::SetHead(head);
	}

	bool Tracked()
	{
		std::lock_guard lock(s_mutex);
		s_tracked = s_enabled && VR::CameraDriver::GetStatus().tracking;
		return s_tracked;
	}

	void ShownFrame(retro_environment_t env, unsigned take, bool stereo)
	{
		std::lock_guard lock(s_mutex);
		if (s_poses_refused || !s_enabled)
			return;
		VR::CameraDriver::Take t;
		const Handed* h = nullptr;
		if (VR::CameraDriver::TakeBefore(take, TakesBack(), &t))
		{
			const Handed& c = s_handed[t.serial % kHanded];
			if (t.serial && c.serial == t.serial)
				h = &c;
		}
		static const bool log = std::getenv("PSXR_IMMERSIVE_LOG") != nullptr;
		if (log)
			Console.WriteLnFmt("(VR) shown: head now {}, vsync take {}, shows take {} (head {}), lens tan {:.4f} x {:.4f}",
				s_serial, take, h ? t.id : 0, h ? t.serial : 0, h ? t.fov_tan_h : 0.0f, h ? t.fov_tan_v : 0.0f);
		if (!h)
		{
			// Not kept any more (or none yet): the frontend uses the latest frame state it handed out.
			s_poses_missed++;
			return;
		}
		retro_vr_frame_state fs = h->fs;
		fs.flags = 0; // what it was drawn for, not news (RECENTERED was for the frame that asked)
		// Each eye's picture is drawn from its own place. One picture for both eyes: for the head (eye 0's orientation,
		// BeforeFrame) from between the eyes.
		const bool own_eyes = stereo && t.units_per_metre > 0.0f;
		for (int i = 0; i < 3 && !own_eyes; i++)
			fs.eyes[0].position[i] = fs.eyes[1].position[i] = 0.5f * (h->fs.eyes[0].position[i] + h->fs.eyes[1].position[i]);
		std::memcpy(fs.eyes[1].orientation, fs.eyes[0].orientation, sizeof(fs.eyes[1].orientation));
		if (t.fov_tan_v > 0.0f)
		{
			// The game's own lens: both eyes see the one picture at it.
			for (int e = 0; e < 2; e++)
			{
				fs.eyes[e].fov_tan[0] = fs.eyes[e].fov_tan[1] = t.fov_tan_h;
				fs.eyes[e].fov_tan[2] = fs.eyes[e].fov_tan[3] = t.fov_tan_v;
			}
		}
		if (!env(RETRO_ENVIRONMENT_PSXR_SET_VIEW_POSES, &fs))
		{
			s_poses_refused = true;
			Console.WriteLn("(VR) Immersive: the frontend takes no SET_VIEW_POSES; it shows frames with its latest pose.");
			return;
		}
		if (s_poses_sent++ == 0)
			Console.WriteLnFmt("(VR) Immersive: first shown frame's poses sent (head {}, lens tan {:.3f} x {:.3f})", t.serial,
				t.fov_tan_h, t.fov_tan_v);
	}

	void AfterFrame(retro_environment_t env)
	{
		std::lock_guard lock(s_mutex);
		const VR::CameraDriver::Status st = VR::CameraDriver::GetStatus();
		// A game with a profile this port can drive; nothing running: false.
		const bool ok = st.drivable;
		const bool three_d = ok && st.has_scale;
		const bool window = ok && st.has_window;
		if (s_ok_sent && s_ok_reported == ok && s_3d_reported == three_d && s_window_reported == window)
			return;
		// Whether Immersive can draw each eye its own picture here: the frontend then turns Stereo 3D on with it.
		retro_variable var_3d = {"armsx2_immersive_3d", three_d ? "true" : "false"};
		env(RETRO_ENVIRONMENT_SET_VARIABLE, &var_3d);
		s_3d_reported = three_d;
		// Whether the picture's size can change (Screen Size, Horizontal and Vertical Scale).
		retro_variable var_window = {"armsx2_immersive_window", window ? "true" : "false"};
		env(RETRO_ENVIRONMENT_SET_VARIABLE, &var_window);
		s_window_reported = window;
		retro_variable var = {"armsx2_immersive_ok", ok ? "true" : "false"};
		// RETRO_ENVIRONMENT_SET_VARIABLE (70): the frontend reads the option back. A frontend without it just doesn't know.
		env(RETRO_ENVIRONMENT_SET_VARIABLE, &var);
		s_ok_sent = true;
		s_ok_reported = ok;
		Console.WriteLnFmt("(VR) armsx2_immersive_ok = {} (serial '{}', profile {})", ok ? "true" : "false", st.serial,
			st.has_profile ? "found" : "none");
	}

	void OnStateLoaded()
	{
		std::lock_guard lock(s_mutex);
		if (s_enabled)
			Console.WriteLn("(VR) Immersive: a state was loaded; the camera driver forgets the old guest and plants its hooks again");
		VR::CameraDriver::OnStateLoaded();
	}

	void Reset()
	{
		std::lock_guard lock(s_mutex);
		s_tracked = false;
		GSPsxrEyes::s_shift.store(-1.0f, std::memory_order_relaxed);
		s_poses_refused = false;
		s_poses_sent = s_poses_missed = 0;
		s_ok_sent = false;
		s_pullback_runs = false;
		s_frame_state_retry = 0;
		s_frame_state_said = false;
	}
}
