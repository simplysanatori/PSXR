// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

#include "PSXRImmersive.h"

#include "VR/CameraDriver.h"

#include "DebugTools/Breakpoints.h"
#include "VMManager.h"

#include "common/Console.h"

#include "fmt/format.h"

#include <cmath>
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

namespace PSXRImmersive
{
	namespace
	{
		bool s_enabled = false;
		bool s_tracked = false;
		bool s_ok_sent = false;
		bool s_ok_reported = false;
		unsigned s_frame_state_retry = 0; // retro_runs until GET_VR_FRAME_STATE is asked again after a refusal
		bool s_frame_state_said = false;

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
		retro_variable var = {"armsx2_immersive", nullptr};
		const bool on = env(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && !std::strcmp(var.value, "enabled");
		if (on != s_enabled)
			Console.WriteLnFmt("(VR) Immersive {}", on ? "on" : "off");
		s_enabled = on;
		VR::CameraDriver::SetEnabled(on);
	}

	void BeforeFrame(retro_environment_t env)
	{
		InstallDevMemLog();
		VR::CameraDriver::HeadSnapshot head;
		if (!s_enabled)
		{
			VR::CameraDriver::SetHead(head);
			return;
		}
		if (!DevPose(&head) && (s_frame_state_retry == 0 || --s_frame_state_retry == 0))
		{
			retro_vr_frame_state fs = {};
			if (env(RETRO_ENVIRONMENT_GET_VR_FRAME_STATE, &fs))
			{
				// The head: between the eyes, turned as the eyes are (both carry the head's orientation).
				for (int i = 0; i < 3; i++)
					head.position[i] = 0.5f * (fs.eyes[0].position[i] + fs.eyes[1].position[i]);
				std::memcpy(head.orientation, fs.eyes[0].orientation, sizeof(head.orientation));
				head.valid = true;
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
		VR::CameraDriver::SetHead(head);
	}

	bool Tracked()
	{
		s_tracked = s_enabled && VR::CameraDriver::GetStatus().tracking;
		return s_tracked;
	}

	void AfterFrame(retro_environment_t env)
	{
		const VR::CameraDriver::Status st = VR::CameraDriver::GetStatus();
		// A game with a profile this port can drive; nothing running: false.
		const bool ok = st.drivable;
		if (s_ok_sent && s_ok_reported == ok)
			return;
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
		VR::CameraDriver::OnStateLoaded();
	}

	void Reset()
	{
		s_tracked = false;
		s_ok_sent = false;
		s_frame_state_retry = 0;
		s_frame_state_said = false;
	}
}
