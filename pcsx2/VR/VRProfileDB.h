// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

// PSXR: ported from PenguinScreen2 (PenguinVRLab/PenguinScreen2, pcsx2/VR/VRProfileDB.h), cut down to the
// camera block of a profile (head pose into the game's EE memory) and the lookup by serial and CRC. The
// screen, stereo, fov, projection, controls and hands blocks are not part of PSXR's port: their keys are
// read past. PSXR's own additions are marked "PSXR:".

#pragma once

#include "common/Pcsx2Types.h"

#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace VR::ProfileDB
{
	enum class CameraEncoding
	{
		F32,
		S16_12,
		S32Angle,
	};

	enum class CameraSource
	{
		Constant,
		HeadYaw,
		HeadPitch,
		HeadRoll,
		HeadX,
		HeadY,
		HeadZ,
	};

	enum class CameraCompose
	{
		Absolute,
		Delta,
		Anchored,
	};

	enum class CameraWrap
	{
		None,
		Deg360,
	};

	struct CameraGuard
	{
		u32 ee_address = 0;
		u32 equals = 0;
		u8 width = 4;
		bool not_equals = false;
		bool is_chain = false;
		u32 pointer_addr = 0;
		std::vector<s32> deref_offsets;
		s32 offset = 0;

		bool operator==(const CameraGuard&) const = default;
	};

	struct CameraWriteOp
	{
		u32 ee_address = 0;
		bool relative = false;
		CameraEncoding encoding = CameraEncoding::F32;
		CameraSource source = CameraSource::Constant;
		CameraCompose compose = CameraCompose::Absolute;
		CameraWrap wrap = CameraWrap::None;
		float scale = 1.0f;
		float bias = 0.0f;
		float clamp_min = -std::numeric_limits<float>::infinity();
		float clamp_max = std::numeric_limits<float>::infinity();
		float axis_sign = 1.0f;
		bool anchor_head = true;
		std::vector<CameraGuard> when;
	};

	enum class MatrixComposeOrder
	{
		Pre,
		Post,
	};

	struct CameraMatrixOp
	{
		u32 ee_address = 0;
		bool relative = false;
		bool anchored = false;
		MatrixComposeOrder order = MatrixComposeOrder::Pre;
		bool also_transpose = false;
		u32 transpose_address = 0;
		float axis_sign_yaw = 1.0f;
		float axis_sign_pitch = 1.0f;
		float axis_sign_roll = 1.0f;
		float yaw_min_deg = -std::numeric_limits<float>::infinity();
		float yaw_max_deg = std::numeric_limits<float>::infinity();
		float pitch_min_deg = -std::numeric_limits<float>::infinity();
		float pitch_max_deg = std::numeric_limits<float>::infinity();
		float roll_min_deg = -std::numeric_limits<float>::infinity();
		float roll_max_deg = std::numeric_limits<float>::infinity();
		std::vector<CameraGuard> when;
	};

	// PSXR: the head's rotation as a 3x3 basis for a code cave in the game (see `silence`) to multiply into the
	// game's camera. Written at `address` every armed vsync as three rows of four floats (x, y, z, 0), row j =
	// the j-th head axis (right, up, back) in the reference space's coordinates, i.e. the transpose of the head's
	// rotation matrix. Identity whenever the driver is not armed, so a cave still reached sees no turn. The
	// cave owns how the game's axes map onto these (`axisSign*` flips an axis before the write).
	//
	// `counter`: a word the cave adds one to each time it runs. Then the driver calls a frame tracked only while
	// it keeps moving (the game is drawing its 3D camera), not on screens where the camera code does not run.
	struct CameraHeadBasisOp
	{
		u32 address = 0;
		u32 counter_address = 0; ///< 0: none (tracked whenever armed)
		/// `pullback`: a float the driver writes with the basis: how far back along the game's own axis the camera sits
		/// (game units, so the profile needs camera.lens unitsPerMetre). `pullbackKept`: 64 bytes the cave keeps moves
		/// in, cleared on a disarm. 0: the profile has no Camera Pullback.
		u32 pullback_address = 0;
		u32 pullback_kept_address = 0;
		static constexpr u32 kPullbackKeptBytes = 64;
		float axis_sign_yaw = 1.0f;
		float axis_sign_pitch = 1.0f;
		float axis_sign_roll = 1.0f;
		std::vector<CameraGuard> when;
	};

	// PSXR: the lens the game draws its 3D with, so the frontend shows a tracked frame at that field of view
	// (sent with RETRO_ENVIRONMENT_PSXR_SET_VIEW_POSES). `fovAddress`: a float, the full vertical field of view
	// in degrees (or `fov`, a fixed one). `aspectAddress`: a float, the projection's height over its width (or
	// `aspect`, a fixed one; 0.75 for a plain 4:3 game, 0.5625 for 16:9 drawn into the 4:3 picture). Read when the
	// camera takes the head (the headBasis counter moves). The picture is taken to fill the frame.
	struct CameraLens
	{
		u32 fov_address = 0; ///< 0: `fov_deg`
		float fov_deg = 0.0f;
		u32 aspect_address = 0; ///< 0: `aspect`
		float aspect = 0.75f;
		/// `unitsPerMetre`: the game's world units in a metre (a person's height in the game against 1.7 m), so each eye
		/// is drawn from its real place. 0: not measured, both eyes get the same picture.
		float units_per_metre = 0.0f;
		/// `scaleAddress`: two floats a cave multiplies the projection's scales with (across, up and down): one over how
		/// much wider and taller than its own the game draws its picture (0: its own). 0: the profile has no such cave.
		u32 scale_address = 0;
	};

	struct CameraBase
	{
		std::vector<u8> pattern;
		std::vector<u8> mask;
		u32 scan_start = 0x00100000;
		u32 scan_end = 0x02000000;
		bool is_pointer = false;
		u32 pointer_addr = 0;
		std::vector<s32> deref_offsets;
		s64 base_offset = 0;
		bool has_validate = false;
		s64 validate_offset = 0;
		u32 validate_equals = 0;
	};

	struct CameraSilence
	{
		u32 ee_address = 0;
		u32 value_on = 0;
		u32 value_off = 0;
	};

	struct CameraCodeHook
	{
		bool enabled = false;
		u32 hook_address = 0;
		u32 cave_address = 0;
		u32 scratch_address = 0;
		u32 tail_jump_address = 0;
		CameraSource source = CameraSource::HeadYaw;
		float scale = 1.0f;
		float axis_sign = 1.0f;
		u8 target_fpr = 13;
		u8 scratch_fpr = 1;
		u8 addr_gpr = 1;
	};

	struct CameraProfile
	{
		std::vector<CameraWriteOp> writes;
		std::vector<CameraMatrixOp> matrix_writes;
		std::vector<CameraHeadBasisOp> head_basis; // PSXR
		std::optional<CameraLens> lens;            // PSXR
		std::optional<CameraBase> base;
		std::vector<CameraGuard> guards;
		std::vector<CameraSilence> silence;
		std::vector<CameraCodeHook> code_hooks;
		bool requires_world_projection = false;
		// PSXR: blocks of PenguinScreen2's camera that this port does not drive (padLook, directLook).
		std::vector<std::string> not_ported;

		/// PSXR: the head moves this game's camera through this port (the core's immersive_ok read-back). Constant
		/// writes alone (Richard Burns Rally's hidden cameras) are not a head-driven camera.
		bool Drivable() const
		{
			if (requires_world_projection)
				return false;
			if (!matrix_writes.empty() || !head_basis.empty())
				return true;
			for (const CameraCodeHook& h : code_hooks)
			{
				if (h.enabled && h.source != CameraSource::Constant)
					return true;
			}
			for (const CameraWriteOp& w : writes)
			{
				if (w.source != CameraSource::Constant)
					return true;
			}
			return false;
		}
	};

	struct Profile
	{
		std::string serial;
		std::string name;
		std::vector<u32> crcs;
		std::optional<CameraProfile> camera;
		std::string source_path;
	};

	/// Loads every profile file once (shipped folder, then the user folder, which overrides per serial).
	void EnsureLoaded();

	/// Forget the loaded profiles (the next EnsureLoaded reads the folders again).
	void Reset();

	/// The profile for this disc, or null. A profile with `crcs` only matches those CRCs.
	const Profile* Lookup(std::string_view serial, u32 crc);
}
