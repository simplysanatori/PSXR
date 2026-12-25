// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

// PSXR: ported from PenguinScreen2 (PenguinVRLab/PenguinScreen2, pcsx2/VR/CameraDriver.cpp). Kept as he wrote
// it: the scalar write ops (absolute, delta, anchored, wrap, clamps), the matrix ops, the camera base (pointer
// chain or pattern scan, validate word), guards and when-guards, silence words and code hooks through the
// GuestPatch ledger, the restore of every anchored value when the driver disarms. Left out: padLook, directLook
// (ExecHook), world projection, display fit, split screen, and the recenter reference (PSXR's frontend recentres
// its own reference space, so the pose arrives already relative to it). PSXR additions are marked "PSXR:".

#include "VR/CameraDriver.h"
#include "VR/GuestPatch.h"
#include "VR/GuestRam.h"
#include "VR/VRProfileDB.h"

#include "Memory.h"
#include "VMManager.h"

#include "common/Console.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <vector>

namespace VR::CameraDriver
{
	namespace
	{
		constexpr float PI_F = 3.14159265358979323846f;

		struct EulerAngles
		{
			float yaw = 0.0f;
			float pitch = 0.0f;
			float roll = 0.0f;
		};

		EulerAngles QuaternionToEulerYXZ(float x, float y, float z, float w)
		{
			const float n2 = x * x + y * y + z * z + w * w;
			if (!std::isfinite(n2) || n2 < 1e-12f)
				return EulerAngles{};
			const float inv = 1.0f / std::sqrt(n2);
			x *= inv;
			y *= inv;
			z *= inv;
			w *= inv;

			EulerAngles e;

			const float sinp = 2.0f * (w * x - y * z);
			if (std::abs(sinp) >= 1.0f)
				e.pitch = std::copysign(PI_F * 0.5f, sinp);
			else
				e.pitch = std::asin(sinp);

			e.yaw = std::atan2(2.0f * (w * y + x * z), 1.0f - 2.0f * (x * x + y * y));

			e.roll = std::atan2(2.0f * (w * z + x * y), 1.0f - 2.0f * (x * x + z * z));

			return e;
		}

		float SelectSource(ProfileDB::CameraSource src, const EulerAngles& e, const HeadSnapshot& pose)
		{
			switch (src)
			{
				case ProfileDB::CameraSource::HeadYaw:   return e.yaw;
				case ProfileDB::CameraSource::HeadPitch: return e.pitch;
				case ProfileDB::CameraSource::HeadRoll:  return e.roll;
				case ProfileDB::CameraSource::HeadX:     return pose.position[0];
				case ProfileDB::CameraSource::HeadY:     return pose.position[1];
				case ProfileDB::CameraSource::HeadZ:     return pose.position[2];
				case ProfileDB::CameraSource::Constant:  return 0.0f;
				default:                                 return 0.0f;
			}
		}

		void EncodeAndWrite(u32 address, float value, ProfileDB::CameraEncoding enc)
		{
			EEMemoryInterface ee;
			GuestRam::EncodeAndWrite(ee, address, value, enc);
		}

		std::optional<float> DecodeGuestValue(u32 address, ProfileDB::CameraEncoding enc)
		{
			EEMemoryInterface ee;
			return GuestRam::DecodeGuestValue(ee, address, enc);
		}

		float Wrap360(float v)
		{
			v = std::fmod(v, 360.0f);
			return (v < 0.0f) ? v + 360.0f : v;
		}

		constexpr u32 kMipsNop = 0x00000000u;
		constexpr u32 MipsLui(u32 rt, u32 imm16) { return 0x3C000000u | ((rt & 31u) << 16) | (imm16 & 0xFFFFu); }
		constexpr u32 MipsLwc1(u32 ft, u32 off16, u32 base) { return 0xC4000000u | ((base & 31u) << 21) | ((ft & 31u) << 16) | (off16 & 0xFFFFu); }
		constexpr u32 MipsAddS(u32 fd, u32 fs, u32 ft) { return 0x46000000u | ((ft & 31u) << 16) | ((fs & 31u) << 11) | ((fd & 31u) << 6); }
		constexpr u32 MipsJ(u32 target) { return 0x08000000u | ((target >> 2) & 0x03FFFFFFu); }
		constexpr u32 MipsJal(u32 target) { return 0x0C000000u | ((target >> 2) & 0x03FFFFFFu); }

		struct AssembledHook
		{
			u32 cave[5];
			u32 trampoline;
		};

		AssembledHook AssembleHook(const ProfileDB::CameraCodeHook& h)
		{
			const u32 hi = (h.scratch_address + 0x8000u) >> 16;
			const u32 lo = h.scratch_address & 0xFFFFu;
			AssembledHook a;
			a.cave[0] = MipsLui(h.addr_gpr, hi);
			a.cave[1] = MipsLwc1(h.scratch_fpr, lo, h.addr_gpr);
			a.cave[2] = MipsAddS(h.target_fpr, h.target_fpr, h.scratch_fpr);
			a.cave[3] = MipsJ(h.tail_jump_address);
			a.cave[4] = kMipsNop;
			a.trampoline = MipsJal(h.cave_address);
			return a;
		}

		struct Mat3
		{
			float m[9];
		};

		Mat3 Mat3Mul(const Mat3& a, const Mat3& b)
		{
			Mat3 o{};
			for (int i = 0; i < 3; i++)
				for (int j = 0; j < 3; j++)
				{
					float s = 0.0f;
					for (int k = 0; k < 3; k++)
						s += a.m[i * 3 + k] * b.m[k * 3 + j];
					o.m[i * 3 + j] = s;
				}
			return o;
		}

		Mat3 Mat3Transpose(const Mat3& a)
		{
			Mat3 o{};
			for (int i = 0; i < 3; i++)
				for (int j = 0; j < 3; j++)
					o.m[i * 3 + j] = a.m[j * 3 + i];
			return o;
		}

		Mat3 Mat3FromEulerYXZ(float yaw, float pitch, float roll)
		{
			const float cy = std::cos(yaw), sy = std::sin(yaw);
			const float cx = std::cos(pitch), sx = std::sin(pitch);
			const float cz = std::cos(roll), sz = std::sin(roll);
			const Mat3 Ry{{cy, 0, sy, 0, 1, 0, -sy, 0, cy}};
			const Mat3 Rx{{1, 0, 0, 0, cx, -sx, 0, sx, cx}};
			const Mat3 Rz{{cz, -sz, 0, sz, cz, 0, 0, 0, 1}};
			return Mat3Mul(Mat3Mul(Ry, Rx), Rz);
		}

		std::optional<Mat3> ReadGuestMat3(u32 addr4x4)
		{
			Mat3 g{};
			for (int r = 0; r < 3; r++)
				for (int c = 0; c < 3; c++)
				{
					const float v = std::bit_cast<float>(static_cast<u32>(memRead32(addr4x4 + (r * 4 + c) * 4)));
					if (!std::isfinite(v))
						return std::nullopt;
					g.m[r * 3 + c] = v;
				}
			return g;
		}

		void WriteGuestMat3(u32 addr4x4, const Mat3& g)
		{
			for (int r = 0; r < 3; r++)
				for (int c = 0; c < 3; c++)
					memWrite32(addr4x4 + (r * 4 + c) * 4, std::bit_cast<u32>(g.m[r * 3 + c]));
		}

		struct MatrixHeadBaseline
		{
			float yaw = 0.0f, pitch = 0.0f, roll = 0.0f;
			bool has = false;
			int held[3] = {};
			float last_view[3] = {};
			bool view_has[3] = {};
			void Reset() { *this = MatrixHeadBaseline{}; }
			void OnGap() { Reset(); }
		};

		bool MatrixOpAngles(const ProfileDB::CameraMatrixOp& op, MatrixHeadBaseline& prev,
			float head_yaw_rad, float head_pitch_rad, float head_roll_rad, float out[3])
		{
			constexpr float to_rad = PI_F / 180.0f;
			constexpr float turn = 2.0f * PI_F;
			const float raw[3] = {head_yaw_rad, head_pitch_rad, head_roll_rad};
			const float lo_deg[3] = {op.yaw_min_deg, op.pitch_min_deg, op.roll_min_deg};
			const float hi_deg[3] = {op.yaw_max_deg, op.pitch_max_deg, op.roll_max_deg};
			const bool near_zenith = std::abs(head_pitch_rad) > 80.0f * to_rad;
			float c[3];
			for (int a = 0; a < 3; a++)
			{
				if (std::isinf(lo_deg[a]) && std::isinf(hi_deg[a]))
				{
					c[a] = raw[a];
					continue;
				}
				if (near_zenith && a != 1 && prev.view_has[a])
				{
					c[a] = prev.last_view[a];
					continue;
				}
				const float lo = lo_deg[a] * to_rad, hi = hi_deg[a] * to_rad;
				if (raw[a] >= lo && raw[a] <= hi)
					prev.held[a] = 0;
				else if (prev.held[a] == 0)
				{
					if (std::isinf(lo_deg[a]))
						prev.held[a] = 1;
					else if (std::isinf(hi_deg[a]))
						prev.held[a] = -1;
					else
					{
						const float ref = prev.view_has[a] ? prev.last_view[a] : raw[a];
						const float d_hi = std::abs(std::remainder(ref - hi, turn));
						const float d_lo = std::abs(std::remainder(ref - lo, turn));
						prev.held[a] = (d_hi <= d_lo) ? 1 : -1;
					}
				}
				c[a] = (prev.held[a] > 0) ? hi : (prev.held[a] < 0) ? lo : raw[a];
				prev.last_view[a] = c[a];
				prev.view_has[a] = true;
			}
			const float y = c[0], p = c[1], r = c[2];
			if (op.anchored)
			{
				out[0] = y * op.axis_sign_yaw;
				out[1] = p * op.axis_sign_pitch;
				out[2] = r * op.axis_sign_roll;
				return true;
			}
			if (!prev.has)
			{
				prev.yaw = y;
				prev.pitch = p;
				prev.roll = r;
				prev.has = true;
				return false;
			}
			out[0] = std::remainder(y - prev.yaw, turn) * op.axis_sign_yaw;
			out[1] = std::remainder(p - prev.pitch, turn) * op.axis_sign_pitch;
			out[2] = std::remainder(r - prev.roll, turn) * op.axis_sign_roll;
			prev.yaw = y;
			prev.pitch = p;
			prev.roll = r;
			return true;
		}

		struct DeltaStep
		{
			float value = 0.0f;
			float applied = 0.0f;
		};

		DeltaStep ComposeDelta(float game, float d, bool wrap360, float clamp_min, float clamp_max)
		{
			const float start = game;
			DeltaStep s;
			s.value = start + d;
			if (wrap360)
				s.value = Wrap360(s.value);
			s.value = std::clamp(s.value, clamp_min, clamp_max);
			s.applied = wrap360 ? std::remainder(s.value - start, 360.0f) : s.value - start;
			return s;
		}

		std::vector<float> s_delta_prev;
		std::vector<bool> s_delta_has;

		struct AnchorState
		{
			float base = 0.0f;
			float last_written = 0.0f;
			float head_ref = 0.0f;
			float clamp_min = -std::numeric_limits<float>::infinity();
			float clamp_max = std::numeric_limits<float>::infinity();
			bool wrap360 = false;
			u32 addr = 0;
			ProfileDB::CameraEncoding encoding = ProfileDB::CameraEncoding::F32;
			bool anchored = false;
			bool has = false;
		};
		std::vector<AnchorState> s_anchor;

		void RestoreAnchoredScalar(AnchorState& a)
		{
			if (!a.has || !a.anchored)
			{
				a.has = false;
				return;
			}
			a.has = false;
			const std::optional<float> guest = DecodeGuestValue(a.addr, a.encoding);
			if (guest.has_value() && guest.value() == a.last_written)
			{
				float orig = a.base + a.head_ref;
				if (a.wrap360)
					orig = Wrap360(orig);
				orig = std::clamp(orig, a.clamp_min, a.clamp_max);
				EncodeAndWrite(a.addr, orig, a.encoding);
			}
		}

		std::vector<MatrixHeadBaseline> s_mat_prev;

		struct MatAnchor
		{
			float base[9] = {};
			float written[9] = {};
			u32 addr = 0;
			bool has = false;
		};
		std::vector<MatAnchor> s_mat_anchor;

		const void* s_bound_camera = nullptr; // the CameraProfile the per-op state was sized for

		void ResetDeltaState(bool keep_anchors = false)
		{
			std::fill(s_delta_has.begin(), s_delta_has.end(), false);
			for (MatrixHeadBaseline& b : s_mat_prev)
				b.Reset();
			if (keep_anchors)
				return;
			for (MatAnchor& m : s_mat_anchor)
				m.has = false;
			for (AnchorState& a : s_anchor)
				a.has = false;
		}

		void EvaluateAndWrite(const ProfileDB::CameraWriteOp& op, size_t op_index, u32 address,
			const EulerAngles& e, const HeadSnapshot& pose)
		{
			const float src = SelectSource(op.source, e, pose);
			float v;
			if (op.compose == ProfileDB::CameraCompose::Anchored)
			{
				if (op_index >= s_anchor.size())
					return;
				AnchorState& a = s_anchor[op_index];
				if (a.has && a.addr != address)
					RestoreAnchoredScalar(a);
				const std::optional<float> game = DecodeGuestValue(address, op.encoding);
				if (!game.has_value())
					return;
				const float head_term = src * op.axis_sign * op.scale;
				if (!a.has)
				{
					a.head_ref = op.anchor_head ? head_term : 0.0f;
					a.base = game.value() - a.head_ref;
					a.has = true;
				}
				else
				{
					float own = game.value() - a.last_written;
					if (op.wrap == ProfileDB::CameraWrap::Deg360)
						own = std::remainder(own, 360.0f);
					a.base += own;
				}
				v = a.base + head_term;
				if (op.wrap == ProfileDB::CameraWrap::Deg360)
				{
					v = Wrap360(v);
					a.base = std::remainder(a.base, 360.0f);
				}
				v = std::clamp(v, op.clamp_min, op.clamp_max);
				EncodeAndWrite(address, v, op.encoding);
				a.last_written = DecodeGuestValue(address, op.encoding).value_or(v);
				a.addr = address;
				a.encoding = op.encoding;
				a.clamp_min = op.clamp_min;
				a.clamp_max = op.clamp_max;
				a.wrap360 = (op.wrap == ProfileDB::CameraWrap::Deg360);
				a.anchored = true;
				return;
			}
			if (op.compose == ProfileDB::CameraCompose::Delta)
			{
				if (!s_delta_has[op_index])
				{
					s_delta_prev[op_index] = src;
					s_delta_has[op_index] = true;
					return;
				}
				float d = src - s_delta_prev[op_index];
				s_delta_prev[op_index] = src;
				if (op.source == ProfileDB::CameraSource::HeadYaw ||
					op.source == ProfileDB::CameraSource::HeadPitch ||
					op.source == ProfileDB::CameraSource::HeadRoll)
				{
					d = std::remainder(d, 2.0f * PI_F);
				}
				const std::optional<float> game = DecodeGuestValue(address, op.encoding);
				if (!game.has_value())
					return;
				const DeltaStep step = ComposeDelta(game.value(), d * op.axis_sign * op.scale,
					op.wrap == ProfileDB::CameraWrap::Deg360, op.clamp_min, op.clamp_max);
				EncodeAndWrite(address, step.value, op.encoding);
				return;
			}
			else
			{
				v = src * op.axis_sign * op.scale + op.bias;
			}
			if (op.wrap == ProfileDB::CameraWrap::Deg360)
				v = Wrap360(v);
			v = std::clamp(v, op.clamp_min, op.clamp_max);
			EncodeAndWrite(address, v, op.encoding);
		}

		void ApplyMatrixOp(const ProfileDB::CameraMatrixOp& op, size_t op_index, u32 address,
			u32 transpose_address, const EulerAngles& e)
		{
			if (op.anchored)
			{
				const std::optional<Mat3> guest = ReadGuestMat3(address);
				if (!guest.has_value())
					return;

				MatAnchor& an = s_mat_anchor[op_index];
				Mat3 base = guest.value();
				if (an.has)
				{
					bool is_ours = true;
					for (int i = 0; i < 9 && is_ours; i++)
						is_ours = std::fabs(guest.value().m[i] - an.written[i]) < 1e-5f;
					if (is_ours)
						std::memcpy(base.m, an.base, sizeof(base.m));
				}

				float off[3];
				MatrixOpAngles(op, s_mat_prev[op_index], e.yaw, e.pitch, e.roll, off);
				const Mat3 r_off = Mat3FromEulerYXZ(off[0], off[1], off[2]);
				const Mat3 r_new = (op.order == ProfileDB::MatrixComposeOrder::Pre)
									   ? Mat3Mul(r_off, base)
									   : Mat3Mul(base, r_off);
				WriteGuestMat3(address, r_new);
				if (op.also_transpose)
					WriteGuestMat3(transpose_address, Mat3Transpose(r_new));
				std::memcpy(s_mat_anchor[op_index].base, base.m, sizeof(base.m));
				std::memcpy(s_mat_anchor[op_index].written, r_new.m, sizeof(r_new.m));
				s_mat_anchor[op_index].addr = address;
				s_mat_anchor[op_index].has = true;
				return;
			}

			float d[3];
			if (!MatrixOpAngles(op, s_mat_prev[op_index], e.yaw, e.pitch, e.roll, d))
				return;
			const float dyaw = d[0], dpitch = d[1], droll = d[2];

			const std::optional<Mat3> game = ReadGuestMat3(address);
			if (!game.has_value())
				return;

			const Mat3 r_delta = Mat3FromEulerYXZ(dyaw, dpitch, droll);
			const Mat3 r_new = (op.order == ProfileDB::MatrixComposeOrder::Pre)
								   ? Mat3Mul(r_delta, game.value())
								   : Mat3Mul(game.value(), r_delta);
			WriteGuestMat3(address, r_new);
			if (op.also_transpose)
				WriteGuestMat3(transpose_address, Mat3Transpose(r_new));
		}

		void RestoreMatrix(MatAnchor& an)
		{
			if (!an.has)
				return;
			const std::optional<Mat3> guest = ReadGuestMat3(an.addr);
			if (guest.has_value())
			{
				bool is_ours = true;
				for (int c = 0; c < 9 && is_ours; c++)
					is_ours = std::fabs(guest.value().m[c] - an.written[c]) < 1e-5f;
				if (is_ours)
				{
					Mat3 base{};
					std::memcpy(base.m, an.base, sizeof(base.m));
					WriteGuestMat3(an.addr, base);
				}
			}
			an.has = false;
		}

		// PSXR: camera.headBasis. Rows of the transposed head rotation (see CameraHeadBasisOp); identity when off.
		std::vector<u32> s_basis_written; // addresses the driver wrote a turned basis to
		struct PullbackWritten
		{
			u32 address = 0;
			u32 kept = 0;
			bool operator==(const PullbackWritten&) const = default;
		};
		std::vector<PullbackWritten> s_pullback_written; // the same for Camera Pullback
		// PSXR: camera.lens scaleAddress. What the picture was made wider and taller by with the last head written: the
		// take that head belongs to was drawn with it.
		u32 s_lens_scale_written = 0;
		float s_lens_scale[2] = {1.0f, 1.0f};
		u32 s_counter_last = 0;           // the cave's run counter at the last vsync
		u64 s_counter_moved_vsync = 0;    // when it last changed
		constexpr u64 kCounterQuietVsyncs = 8; // a 20 fps game updates its camera every 3 vsyncs

		void WriteBasis(u32 address, const Mat3& m)
		{
			for (int r = 0; r < 3; r++)
			{
				for (int c = 0; c < 3; c++)
					memWrite32(address + r * 16 + c * 4, std::bit_cast<u32>(m.m[r * 3 + c]));
				memWrite32(address + r * 16 + 12, 0);
			}
		}

		void RestoreBasis()
		{
			const Mat3 identity{{1, 0, 0, 0, 1, 0, 0, 0, 1}};
			for (u32 a : s_basis_written)
				WriteBasis(a, identity);
			s_basis_written.clear();
			for (const PullbackWritten& p : s_pullback_written)
			{
				memWrite32(p.address, 0);
				for (u32 i = 0; p.kept && i < ProfileDB::CameraHeadBasisOp::kPullbackKeptBytes; i += 4)
					memWrite32(p.kept + i, 0);
			}
			s_pullback_written.clear();
			if (s_lens_scale_written)
			{
				memWrite32(s_lens_scale_written, 0);
				memWrite32(s_lens_scale_written + 4, 0);
			}
			s_lens_scale_written = 0;
			s_lens_scale[0] = s_lens_scale[1] = 1.0f;
		}

		// Half the picture at most this wide or tall, as a tan (58 degrees): more than a headset shows, and a wider one
		// only takes pixels from what is seen.
		constexpr float kWidestTan = 1.6f;

		float ReadGuestFloat(u32 address);

		// The game's own lens. False: the profile has none, or its values make no sense now.
		bool GameLens(const ProfileDB::CameraProfile& cam, float* tan_h, float* tan_v)
		{
			if (!cam.lens.has_value())
				return false;
			const ProfileDB::CameraLens& lens = cam.lens.value();
			const float fov = lens.fov_address ? ReadGuestFloat(lens.fov_address) : lens.fov_deg;
			const float aspect = lens.aspect_address ? ReadGuestFloat(lens.aspect_address) : lens.aspect;
			if (!(fov > 1.0f && fov < 179.0f && aspect > 0.1f && aspect < 10.0f))
				return false;
			*tan_v = std::tan(fov * 0.5f * 3.14159265f / 180.0f);
			*tan_h = *tan_v / aspect;
			return true;
		}

		void WriteLensScale(const ProfileDB::CameraProfile& cam, const float want[2])
		{
			s_lens_scale[0] = s_lens_scale[1] = 1.0f;
			if (!cam.lens.has_value() || !cam.lens->scale_address)
				return;
			float tans[2];
			if (GameLens(cam, &tans[0], &tans[1]))
				for (int i = 0; i < 2; i++)
					if (std::isfinite(want[i]) && want[i] > 0.0f)
						s_lens_scale[i] = std::clamp(want[i], 0.1f, std::max(1.0f, kWidestTan / tans[i]));
			const bool own = s_lens_scale[0] == 1.0f && s_lens_scale[1] == 1.0f;
			s_lens_scale_written = cam.lens->scale_address;
			for (u32 i = 0; i < 2; i++)
				memWrite32(s_lens_scale_written + i * 4, own ? 0 : std::bit_cast<u32>(1.0f / s_lens_scale[i]));
		}

		void WritePullback(const ProfileDB::CameraHeadBasisOp& op, float units)
		{
			if (!op.pullback_address)
				return;
			memWrite32(op.pullback_address, std::bit_cast<u32>(std::isfinite(units) ? units : 0.0f));
			const PullbackWritten w{op.pullback_address, op.pullback_kept_address};
			if (std::find(s_pullback_written.begin(), s_pullback_written.end(), w) == s_pullback_written.end())
				s_pullback_written.push_back(w);
		}

		void ApplyHeadBasis(const ProfileDB::CameraHeadBasisOp& op, const EulerAngles& e)
		{
			const Mat3 q = Mat3FromEulerYXZ(e.yaw * op.axis_sign_yaw, e.pitch * op.axis_sign_pitch, e.roll * op.axis_sign_roll);
			WriteBasis(op.address, Mat3Transpose(q));
			if (std::find(s_basis_written.begin(), s_basis_written.end(), op.address) == s_basis_written.end())
				s_basis_written.push_back(op.address);
		}

		struct ResolvedBase
		{
			u32 crc = 0;
			u32 base = 0;
			bool valid = false;
			u64 next_retry_vsync = 0;
		};
		ResolvedBase s_base;
		u64 s_vsync_counter = 0;

		std::optional<u32> ScanForBase(const ProfileDB::CameraBase& spec)
		{
			if (!eeMem)
				return std::nullopt;

			const u32 ram_size = Ps2MemSize::MainRam;
			const u32 lo = std::min(spec.scan_start, ram_size);
			const u32 hi = std::min(spec.scan_end, ram_size);
			const size_t n = spec.pattern.size();
			if (n == 0 || lo + n >= hi)
				return std::nullopt;

			const u8* const ram = reinterpret_cast<const u8*>(eeMem->Main);
			const u8* const pat = spec.pattern.data();
			const u8* const msk = spec.mask.data();

			std::optional<u32> last_good;
			for (u32 at = lo; at + n <= hi; at++)
			{
				if (msk[0] && ram[at] != pat[0])
					continue;

				bool match = true;
				for (size_t i = 1; i < n; i++)
				{
					if (msk[i] && ram[at + i] != pat[i])
					{
						match = false;
						break;
					}
				}
				if (!match)
					continue;

				if (spec.has_validate)
				{
					const s64 vaddr = static_cast<s64>(at) + spec.validate_offset;
					if (vaddr < 0 || vaddr + 4 > static_cast<s64>(ram_size))
						continue;
					u32 dword;
					std::memcpy(&dword, ram + vaddr, 4);
					if (dword != spec.validate_equals)
						continue;
				}

				last_good = at;
			}

			if (!last_good.has_value())
				return std::nullopt;

			const s64 base = static_cast<s64>(last_good.value()) + spec.base_offset;
			if (base < 0 || base >= static_cast<s64>(ram_size))
				return std::nullopt;
			return static_cast<u32>(base);
		}

		std::optional<u32> WalkChain(u32 root, const std::vector<s32>& hops)
		{
			EEMemoryInterface ee;
			return GuestRam::WalkChain(ee, root, hops);
		}

		std::optional<u32> GetBase(const ProfileDB::CameraProfile& cam, u32 crc)
		{
			if (!cam.base.has_value())
				return std::nullopt;

			if (cam.base->is_pointer)
			{
				const ProfileDB::CameraBase& spec = cam.base.value();
				const std::optional<u32> obj = WalkChain(spec.pointer_addr, spec.deref_offsets);
				if (!obj.has_value())
				{
					s_base.valid = false;
					return std::nullopt;
				}
				u32 deref = obj.value();
				if (spec.has_validate)
				{
					const s64 vaddr = static_cast<s64>(deref) + spec.validate_offset;
					if (vaddr < 0 || vaddr + 4 > static_cast<s64>(Ps2MemSize::MainRam) ||
						memRead32(static_cast<u32>(vaddr)) != spec.validate_equals)
					{
						s_base.valid = false;
						return std::nullopt;
					}
				}
				const s64 resolved = static_cast<s64>(deref) + spec.base_offset;
				if (resolved < 0 || resolved >= static_cast<s64>(Ps2MemSize::MainRam))
				{
					s_base.valid = false;
					return std::nullopt;
				}
				const u32 base = static_cast<u32>(resolved);
				if (!s_base.valid || s_base.crc != crc || s_base.base != base)
				{
					s_base = ResolvedBase{crc, base, true, 0};
					Console.WriteLn("(VR) CameraDriver: camera struct base resolved at 0x%08X (pointer deref, %zu extra hop(s)).",
						base, spec.deref_offsets.size());
				}
				return base;
			}

			if (s_base.valid && s_base.crc == crc)
			{
				if (cam.base->has_validate)
				{
					const s64 vaddr = static_cast<s64>(s_base.base) - cam.base->base_offset + cam.base->validate_offset;
					if (vaddr < 0 || memRead32(static_cast<u32>(vaddr)) != cam.base->validate_equals)
					{
						s_base.valid = false;
						s_base.next_retry_vsync = 0;
					}
				}
				if (s_base.valid)
					return s_base.base;
			}

			if (s_vsync_counter < s_base.next_retry_vsync)
				return std::nullopt;

			const std::optional<u32> found = ScanForBase(cam.base.value());
			if (found.has_value())
			{
				const bool was_valid = (s_base.valid && s_base.crc == crc && s_base.base == found.value());
				s_base = ResolvedBase{crc, found.value(), true, 0};
				if (!was_valid)
					Console.WriteLn("(VR) CameraDriver: camera struct base resolved at 0x%08X.", found.value());
				return s_base.base;
			}

			s_base = ResolvedBase{crc, 0, false, s_vsync_counter + 60};
			return std::nullopt;
		}

		bool GuardListPass(const std::vector<ProfileDB::CameraGuard>& guards)
		{
			EEMemoryInterface ee;
			return GuestRam::GuardListPass(ee, guards);
		}

		GuestPatch::Ledger s_patches;
		bool s_patches_log_set = false;

		void EnsurePatchLog()
		{
			if (s_patches_log_set)
				return;
			s_patches_log_set = true;
			s_patches.SetLog([](GuestPatch::LogLevel level, const std::string& line) {
				switch (level)
				{
					case GuestPatch::LogLevel::Routine:
						DevCon.WriteLn(line);
						break;
					case GuestPatch::LogLevel::Notice:
						Console.WriteLn(line);
						break;
					case GuestPatch::LogLevel::Warning:
						Console.Warning(line);
						break;
				}
			});
		}

		std::vector<GuestPatch::Hook> s_hook_list;
		std::vector<const ProfileDB::CameraCodeHook*> s_hook_src;

		void BuildHookList(const ProfileDB::CameraProfile& cam)
		{
			s_hook_list.clear();
			s_hook_src.clear();
			for (const ProfileDB::CameraCodeHook& h : cam.code_hooks)
			{
				if (!h.enabled)
					continue;
				const AssembledHook a = AssembleHook(h);
				GuestPatch::Hook g;
				g.site = h.hook_address;
				g.original = MipsJal(h.tail_jump_address);
				g.trampoline = a.trampoline;
				g.cave = h.cave_address;
				for (size_t w = 0; w < g.body.size(); w++)
					g.body[w] = a.cave[w];
				g.scratch = h.scratch_address;
				s_hook_list.push_back(g);
				s_hook_src.push_back(&h);
			}
		}

		void WriteCodeHookScratch(const EulerAngles& e, const HeadSnapshot& pose)
		{
			EEMemoryInterface ee;
			for (size_t i = 0; i < s_hook_list.size(); i++)
			{
				const ProfileDB::CameraCodeHook& h = *s_hook_src[i];
				const float v = SelectSource(h.source, e, pose) * h.axis_sign * h.scale;
				if (!std::isfinite(v))
					continue;
				s_patches.WriteScratch(ee, i, std::bit_cast<u32>(v));
			}
		}

		bool s_armed_logged = false;

		// PSXR: the switch and the pose come from the libretro core's thread.
		std::atomic<bool> s_enabled{false};
		std::mutex s_head_mutex;
		HeadSnapshot s_head;

		// PSXR: the poses the game's camera took, for the frame that shows each (TakeBefore).
		constexpr u32 kTakes = 64;
		std::mutex s_takes_mutex;
		Take s_takes[kTakes];
		u32 s_take_count = 0;           // ids handed out (under s_takes_mutex)
		std::atomic<u32> s_frame_tag{0}; // the latest take's id
		std::atomic<u32> s_gs_tag{0};
		u32 s_written_serial = 0;       // the head written at the last vsync (0: none, the driver was off)

		float ReadGuestFloat(u32 address)
		{
			return std::bit_cast<float>(static_cast<u32>(memRead32(address)));
		}

		// `drawn`: the lens scale written with that head.
		void NoteTake(u32 serial, const ProfileDB::CameraProfile& cam, const float drawn[2])
		{
			Take t;
			t.serial = serial;
			if (GameLens(cam, &t.fov_tan_h, &t.fov_tan_v))
			{
				t.fov_tan_h *= drawn[0];
				t.fov_tan_v *= drawn[1];
				t.units_per_metre = cam.lens->units_per_metre;
			}
			std::lock_guard lock(s_takes_mutex);
			if (++s_take_count == 0)
				++s_take_count;
			t.id = s_take_count;
			s_takes[t.id % kTakes] = t;
			s_frame_tag.store(t.id, std::memory_order_release);
		}
		std::mutex s_status_mutex;
		Status s_status;
		std::atomic<bool> s_state_loaded{false};

		void PublishStatus(const std::string& serial, const ProfileDB::Profile* profile, bool armed, unsigned writes,
			bool tracking = false)
		{
			std::lock_guard lock(s_status_mutex);
			s_status.tracking = armed && tracking;
			s_status.serial = serial;
			s_status.has_profile = profile && profile->camera.has_value();
			s_status.drivable = s_status.has_profile && profile->camera->Drivable();
			s_status.has_scale = s_status.drivable && profile->camera->lens.has_value() &&
			                     profile->camera->lens->units_per_metre > 0.0f;
			s_status.has_window = s_status.drivable && profile->camera->lens.has_value() && profile->camera->lens->scale_address != 0;
			s_status.has_pullback = s_status.has_scale &&
			                        std::any_of(profile->camera->head_basis.begin(), profile->camera->head_basis.end(),
										[](const ProfileDB::CameraHeadBasisOp& op) { return op.pullback_address != 0; });
			s_status.armed = armed;
			s_status.writes = writes;
		}

		void RestoreAll()
		{
			for (MatAnchor& an : s_mat_anchor)
				RestoreMatrix(an);
			for (AnchorState& a : s_anchor)
				RestoreAnchoredScalar(a);
			RestoreBasis();
		}

		void SizeOpState(const ProfileDB::CameraProfile& cam)
		{
			if (s_bound_camera == &cam && s_anchor.size() == cam.writes.size() &&
				s_mat_prev.size() == cam.matrix_writes.size())
				return;
			RestoreAll();
			s_bound_camera = &cam;
			s_delta_prev.assign(cam.writes.size(), 0.0f);
			s_delta_has.assign(cam.writes.size(), false);
			s_anchor.assign(cam.writes.size(), AnchorState{});
			s_mat_prev.assign(cam.matrix_writes.size(), MatrixHeadBaseline{});
			s_mat_anchor.assign(cam.matrix_writes.size(), MatAnchor{});
		}
	}

	void SetEnabled(bool on)
	{
		s_enabled.store(on, std::memory_order_release);
	}

	void SetHead(const HeadSnapshot& head)
	{
		std::lock_guard lock(s_head_mutex);
		s_head = head;
	}

	Status GetStatus()
	{
		std::lock_guard lock(s_status_mutex);
		return s_status;
	}

	void Apply()
	{
		s_vsync_counter++;
		// PSXR: the head written at the vsync before; the game's camera code ran since then with that one.
		const u32 prev_written = s_written_serial;
		s_written_serial = 0;

		// PSXR: a state load (from the frontend's thread) drops what the driver remembered, here on the EE thread.
		if (s_state_loaded.exchange(false, std::memory_order_acq_rel))
		{
			ResetDeltaState();
			s_patches.OnStateLoaded();
			s_basis_written.clear(); // PSXR: guest memory is the state's now
			s_lens_scale_written = 0;
			s_pullback_written.clear();
		}

		const bool switched_on = s_enabled.load(std::memory_order_acquire);

		const VMState vm_state = VMManager::GetState();
		const bool vm_live = (vm_state == VMState::Running || vm_state == VMState::Paused);
		if (!vm_live)
		{
			s_armed_logged = false;
			s_patches.Forget();
			s_base.valid = false;
			ResetDeltaState();
			PublishStatus({}, nullptr, false, 0);
			return;
		}

		const std::string serial = VMManager::GetDiscSerial();
		const u32 crc = VMManager::GetDiscCRC();
		EnsurePatchLog();
		EEMemoryInterface patch_mem;
		s_patches.Service(patch_mem, crc, vm_state == VMState::Running, s_vsync_counter);
		const ProfileDB::Profile* profile = serial.empty() ? nullptr : ProfileDB::Lookup(serial, crc);
		if (!profile || !profile->camera.has_value())
		{
			s_armed_logged = false;
			if (vm_state == VMState::Running)
			{
				s_patches.Disarm(patch_mem, s_vsync_counter, nullptr);
				RestoreAll();
			}
			s_base.valid = false;
			ResetDeltaState(vm_state != VMState::Running);
			PublishStatus(serial, profile, false, 0);
			return;
		}
		const ProfileDB::CameraProfile& cam = profile->camera.value();
		SizeOpState(cam);

		HeadSnapshot pose;
		{
			std::lock_guard lock(s_head_mutex);
			pose = s_head;
		}

		const bool armed = switched_on && (vm_state == VMState::Running) && pose.valid && cam.Drivable() &&
						   GuardListPass(cam.guards);

		if (armed != s_armed_logged)
		{
			if (armed)
				Console.WriteLn(Color_StrongGreen,
					"(VR) CameraDriver: ARMED (%s, CRC %08X) — %zu write op(s), %zu matrix op(s), %zu head-basis op(s), %zu patch word(s).",
					serial.c_str(), crc, cam.writes.size(), cam.matrix_writes.size(), cam.head_basis.size(),
					cam.silence.size());
			else
			{
				const char* reason =
					!switched_on                   ? "Immersive off" :
					(vm_state != VMState::Running) ? "VM not Running (paused)" :
					!pose.valid                    ? "no valid head pose" :
					!cam.Drivable()                ? "nothing in this profile's camera block that PSXR drives" :
													 "profile guard failed";
				Console.WriteLn(Color_StrongOrange, "(VR) CameraDriver: DISARMED (%s, CRC %08X) — %s.", serial.c_str(), crc, reason);
			}
			s_armed_logged = armed;
		}

		if (!armed)
		{
			if (s_patches.RepairPending() && GuardListPass(cam.guards))
			{
				BuildHookList(cam);
				const GuestPatch::Ledger::Lists lists{cam.silence, s_hook_list};
				s_patches.Disarm(patch_mem, s_vsync_counter, &lists);
			}
			else
			{
				s_patches.Disarm(patch_mem, s_vsync_counter, nullptr);
			}
			if (vm_state == VMState::Running)
				RestoreAll();
			ResetDeltaState(vm_state != VMState::Running);
			PublishStatus(serial, profile, false, 0);
			return;
		}

		BuildHookList(cam);
		s_patches.Arm(patch_mem, cam.silence, s_hook_list, s_vsync_counter);

		const std::optional<u32> base = GetBase(cam, crc);

		const EulerAngles euler = QuaternionToEulerYXZ(pose.orientation[0], pose.orientation[1], pose.orientation[2],
			pose.orientation[3]);

		unsigned written = 0;
		for (size_t i = 0; i < cam.writes.size(); i++)
		{
			const ProfileDB::CameraWriteOp& op = cam.writes[i];
			u32 address = op.ee_address;
			if (op.relative)
			{
				if (!base.has_value())
				{
					s_delta_has[i] = false;
					RestoreAnchoredScalar(s_anchor[i]);
					continue;
				}
				const s64 absolute = static_cast<s64>(address) + static_cast<s64>(base.value());
				if (absolute < 0 || absolute + 8 > static_cast<s64>(Ps2MemSize::MainRam))
				{
					s_delta_has[i] = false;
					RestoreAnchoredScalar(s_anchor[i]);
					continue;
				}
				address = static_cast<u32>(absolute);
			}
			if (!op.when.empty() && !GuardListPass(op.when))
			{
				s_delta_has[i] = false;
				RestoreAnchoredScalar(s_anchor[i]);
				continue;
			}
			EvaluateAndWrite(op, i, address, euler, pose);
			written++;
		}

		for (size_t i = 0; i < cam.matrix_writes.size(); i++)
		{
			const ProfileDB::CameraMatrixOp& op = cam.matrix_writes[i];
			u32 address = op.ee_address;
			u32 taddress = op.transpose_address;
			if (op.relative)
			{
				if (!base.has_value())
				{
					s_mat_prev[i].OnGap();
					continue;
				}
				address += base.value();
				taddress += base.value();
			}
			if (!op.when.empty() && !GuardListPass(op.when))
			{
				s_mat_prev[i].OnGap();
				RestoreMatrix(s_mat_anchor[i]);
				continue;
			}
			ApplyMatrixOp(op, i, address, taddress, euler);
			written++;
		}

		// PSXR: camera.headBasis.
		for (const ProfileDB::CameraHeadBasisOp& op : cam.head_basis)
		{
			if (!op.when.empty() && !GuardListPass(op.when))
			{
				const Mat3 identity{{1, 0, 0, 0, 1, 0, 0, 0, 1}};
				WriteBasis(op.address, identity);
				WritePullback(op, 0.0f);
				continue;
			}
			ApplyHeadBasis(op, euler);
			WritePullback(op, cam.lens.has_value() ? pose.pullback * cam.lens->units_per_metre : 0.0f);
			written++;
		}

		const float prev_lens_scale[2] = {s_lens_scale[0], s_lens_scale[1]};
		WriteLensScale(cam, pose.lens_scale);
		WriteCodeHookScratch(euler, pose);
		s_written_serial = pose.serial;

		// PSXR: tracked while the cave keeps running (a profile without a counter: whenever armed). Each time it
		// ran, the camera took the head written at the vsync before (a profile without a counter: every vsync).
		bool tracking = true;
		bool took = true;
		for (const ProfileDB::CameraHeadBasisOp& op : cam.head_basis)
		{
			if (!op.counter_address)
				continue;
			took = false;
			const u32 c = memRead32(op.counter_address);
			if (c != s_counter_last)
			{
				s_counter_last = c;
				s_counter_moved_vsync = s_vsync_counter;
				took = true;
			}
			tracking = s_counter_moved_vsync && s_vsync_counter - s_counter_moved_vsync <= kCounterQuietVsyncs;
		}
		if (took && prev_written)
			NoteTake(prev_written, cam, prev_lens_scale);
		PublishStatus(serial, profile, true, written, tracking);
	}

	u32 FrameTag()
	{
		return s_frame_tag.load(std::memory_order_acquire);
	}

	void SetGsTag(u32 tag)
	{
		s_gs_tag.store(tag, std::memory_order_relaxed);
	}

	u32 GsTag()
	{
		return s_gs_tag.load(std::memory_order_relaxed);
	}

	bool LatestTake(Take* out)
	{
		return TakeBefore(FrameTag(), 0, out);
	}

	bool TakeBefore(u32 tag, u32 back, Take* out)
	{
		if (tag == 0 || back >= kTakes / 2)
			return false;
		std::lock_guard lock(s_takes_mutex);
		const u32 id = tag - back;
		if (id == 0 || s_take_count - id >= kTakes / 2)
			return false;
		const Take& t = s_takes[id % kTakes];
		if (t.id != id)
			return false;
		*out = t;
		return true;
	}

	void OnStateLoaded()
	{
		s_state_loaded.store(true, std::memory_order_release);
	}

	void HeadEulerYXZ(const float q[4], float out[3])
	{
		const EulerAngles e = QuaternionToEulerYXZ(q[0], q[1], q[2], q[3]);
		out[0] = e.yaw;
		out[1] = e.pitch;
		out[2] = e.roll;
	}
}
