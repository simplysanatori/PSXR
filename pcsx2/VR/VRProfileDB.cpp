// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

// PSXR: ported from PenguinScreen2 (PenguinVRLab/PenguinScreen2, pcsx2/VR/VRProfileDB.cpp): the camera block's
// parser (writes, matrixWrites, base, guards, silence, codeHooks, requiresWorldProjection) as he wrote it, with
// the stereo/screen/fov/projection/controls/hands parsers, variant lists, the launch-time validation dialog and
// the user-folder seeding left out. File loading and lookup are PSXR's own, smaller: shipped folder
// <resources>/vr-profiles, then <data>/vr-profiles (a user file overrides the shipped one for its serial), then
// $PSXR_VR_PROFILES_DIR for development. PSXR additions are marked "PSXR:".

#include "VR/VRProfileDB.h"

#include "Config.h"

#include "common/Console.h"
#include "common/FileSystem.h"
#include "common/Path.h"
#include "common/StringUtil.h"
#include "common/YAML.h"

#include "fmt/format.h"

#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>

namespace
{
	std::mutex s_mutex;
	bool s_loaded = false;
	std::map<std::string, VR::ProfileDB::Profile> s_profiles; // lower-case serial -> profile

	std::string_view nodeVal(const ryml::ConstNodeRef& node)
	{
		return node.has_val() ? std::string_view(node.val().data(), node.val().size()) : std::string_view();
	}

	std::optional<float> parseWholeFloat(std::string_view text, const std::string_view key)
	{
		const auto is_ws = [](const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
		while (!text.empty() && is_ws(text.front()))
			text.remove_prefix(1);
		while (!text.empty() && is_ws(text.back()))
			text.remove_suffix(1);
		std::string_view rest;
		const std::optional<float> v = StringUtil::FromChars<float>(text, &rest);
		if (!v.has_value())
			return std::nullopt;
		if (!rest.empty())
		{
			Console.WarningFmt("(VR) ProfileDB: refused {} = '{}' (not a number)", key, text);
			return std::nullopt;
		}
		if (!std::isfinite(v.value()))
		{
			Console.WarningFmt("(VR) ProfileDB: refused {} = '{}' (not finite)", key, text);
			return std::nullopt;
		}
		return v;
	}

	void readOptionalFloat(const std::string_view serial, const ryml::ConstNodeRef& node,
		const char* key, const char* what, float& dst)
	{
		if (!node.has_child(ryml::to_csubstr(key)))
			return;
		const std::optional<float> v = parseWholeFloat(nodeVal(node[ryml::to_csubstr(key)]), key);
		if (v.has_value())
			dst = v.value();
		else
			Console.WarningFmt("(VR) ProfileDB: Serial '{}' has an invalid {}; keeping the default.", serial, what);
	}

	std::optional<u32> parseHexU32(const std::string_view str)
	{
		std::string_view hex = str;
		if (hex.size() > 2 && hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X'))
			hex = hex.substr(2);
		std::string_view rest;
		const std::optional<u32> v = StringUtil::FromChars<u32>(hex, 16, &rest);
		if (!v.has_value() || !rest.empty())
			return std::nullopt;
		return v;
	}

	std::optional<u32> parseAddress(const std::string_view str)
	{
		return parseHexU32(str);
	}

	constexpr u32 EE_MAIN_RAM_BYTES = 0x02000000u;
	bool inMainRam(u32 addr, u32 width = 1)
	{
		return static_cast<u64>(addr) + width <= EE_MAIN_RAM_BYTES;
	}

	std::optional<s64> parseSignedOffset(std::string_view str)
	{
		bool neg = false;
		if (!str.empty() && (str[0] == '-' || str[0] == '+'))
		{
			neg = (str[0] == '-');
			str.remove_prefix(1);
		}
		const std::optional<u32> mag = parseHexU32(str);
		if (!mag.has_value())
			return std::nullopt;
		const s64 v = static_cast<s64>(mag.value());
		return neg ? -v : v;
	}

	bool parseAobPattern(std::string_view str, std::vector<u8>& pattern, std::vector<u8>& mask)
	{
		pattern.clear();
		mask.clear();
		size_t i = 0;
		while (i < str.size())
		{
			while (i < str.size() && (str[i] == ' ' || str[i] == '\t'))
				i++;
			if (i >= str.size())
				break;
			size_t j = i;
			while (j < str.size() && str[j] != ' ' && str[j] != '\t')
				j++;
			const std::string_view tok = str.substr(i, j - i);
			i = j;
			if (tok == "??")
			{
				pattern.push_back(0);
				mask.push_back(0);
				continue;
			}
			if (tok.size() != 2)
				return false;
			const std::optional<u32> b = StringUtil::FromChars<u32>(tok, 16);
			if (!b.has_value() || b.value() > 0xFF)
				return false;
			pattern.push_back(static_cast<u8>(b.value()));
			mask.push_back(1);
		}
		return !pattern.empty();
	}

	bool parseGuardList(const std::string_view serial, const ryml::ConstNodeRef& seq,
		const char* what, std::vector<VR::ProfileDB::CameraGuard>& out)
	{
		const size_t before = out.size();
		size_t entries = 0;
		for (const ryml::ConstNodeRef& g : seq.children())
		{
			entries++;
			if (!g.is_map())
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a {} that is not a map; skipping it.", serial, what);
				continue;
			}
			const bool chain_form = g.has_child("pointer");
			if (chain_form && g.has_child("address"))
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a {} with BOTH address and pointer; skipping it.", serial, what);
				continue;
			}
			const std::optional<u32> addr = g.has_child("address") ? parseAddress(nodeVal(g["address"])) : std::nullopt;
			const std::optional<u32> root = chain_form ? parseAddress(nodeVal(g["pointer"])) : std::nullopt;
			const bool has_eq = g.has_child("equals");
			const bool has_ne = g.has_child("notEquals");
			if (has_eq && has_ne)
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a {} with BOTH equals and notEquals; skipping it.", serial, what);
				continue;
			}
			const std::string_view eq_raw = has_eq ? nodeVal(g["equals"]) : (has_ne ? nodeVal(g["notEquals"]) : std::string_view{});
			const std::optional<u32> eq = (has_eq || has_ne) ? parseHexU32(eq_raw) : std::nullopt;
			if ((!addr.has_value() && !root.has_value()) || !eq.has_value())
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a {} with a missing/invalid address/pointer or equals/notEquals; skipping it.", serial, what);
				continue;
			}
			VR::ProfileDB::CameraGuard guard;
			guard.not_equals = has_ne;
			if (g.has_child("width"))
			{
				const std::optional<u32> wdt = StringUtil::FromChars<u32>(nodeVal(g["width"]));
				if (wdt.has_value() && (wdt.value() == 1 || wdt.value() == 2 || wdt.value() == 4))
					guard.width = static_cast<u8>(wdt.value());
			}
			if (chain_form)
			{
				if (!inMainRam(root.value(), 4))
				{
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a {} pointer {:#x} outside main RAM; skipping it.", serial, what, root.value());
					continue;
				}
				constexpr size_t kMaxGuardHops = 4;
				bool ok = true;
				if (g.has_child("derefOffsets"))
				{
					if (!g["derefOffsets"].is_seq())
						ok = false;
					else
					{
						for (const ryml::ConstNodeRef& hn : g["derefOffsets"].children())
						{
							const std::optional<s64> hop = parseSignedOffset(nodeVal(hn));
							if (guard.deref_offsets.size() >= kMaxGuardHops || !hop.has_value() ||
								hop.value() < static_cast<s64>(std::numeric_limits<s32>::min()) ||
								hop.value() > static_cast<s64>(std::numeric_limits<s32>::max()) || (hop.value() & 3) != 0)
							{
								ok = false;
								break;
							}
							guard.deref_offsets.push_back(static_cast<s32>(hop.value()));
						}
					}
				}
				if (ok && g.has_child("offset"))
				{
					const std::optional<s64> off = parseSignedOffset(nodeVal(g["offset"]));
					if (!off.has_value() || off.value() < static_cast<s64>(std::numeric_limits<s32>::min()) ||
						off.value() > static_cast<s64>(std::numeric_limits<s32>::max()))
						ok = false;
					else
						guard.offset = static_cast<s32>(off.value());
				}
				if (!ok)
				{
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a {} with an invalid derefOffsets/offset (max 4 word-aligned hops); skipping it.", serial, what);
					continue;
				}
				guard.is_chain = true;
				guard.pointer_addr = root.value();
			}
			else
			{
				if (!inMainRam(addr.value(), guard.width))
				{
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a {} address {:#x}+{} outside/crossing main RAM; skipping it.", serial, what, addr.value(), guard.width);
					continue;
				}
				guard.ee_address = addr.value();
			}
			guard.equals = eq.value();
			out.push_back(guard);
		}
		return (out.size() - before) == entries;
	}

	std::string readGateList(const std::string_view serial, const ryml::ConstNodeRef& node, const char* key,
		const char* what, std::vector<VR::ProfileDB::CameraGuard>& out)
	{
		const ryml::csubstr k = ryml::to_csubstr(key);
		if (!node.has_child(k))
			return {};
		const ryml::ConstNodeRef list = node[k];
		if (!list.is_seq())
			return fmt::format("`{}` is not a list of guards", key);
		const size_t before = out.size();
		if (!parseGuardList(serial, list, what, out))
			return fmt::format("{} of its {} `{}` guards could not be read (a gate missing a term would act in scenes "
							   "it is not for, menus included)",
				list.num_children() - (out.size() - before), list.num_children(), key);
		return {};
	}

	std::optional<VR::ProfileDB::CameraEncoding> parseCameraEncoding(const std::string_view s)
	{
		using VR::ProfileDB::CameraEncoding;
		if (StringUtil::compareNoCase(s, "f32"))
			return CameraEncoding::F32;
		if (StringUtil::compareNoCase(s, "s16.12"))
			return CameraEncoding::S16_12;
		if (StringUtil::compareNoCase(s, "s32angle"))
			return CameraEncoding::S32Angle;
		return std::nullopt;
	}

	std::optional<VR::ProfileDB::CameraSource> parseCameraSource(const std::string_view s)
	{
		using VR::ProfileDB::CameraSource;
		if (StringUtil::compareNoCase(s, "constant"))
			return CameraSource::Constant;
		if (StringUtil::compareNoCase(s, "head_yaw"))
			return CameraSource::HeadYaw;
		if (StringUtil::compareNoCase(s, "head_pitch"))
			return CameraSource::HeadPitch;
		if (StringUtil::compareNoCase(s, "head_roll"))
			return CameraSource::HeadRoll;
		if (StringUtil::compareNoCase(s, "head_x"))
			return CameraSource::HeadX;
		if (StringUtil::compareNoCase(s, "head_y"))
			return CameraSource::HeadY;
		if (StringUtil::compareNoCase(s, "head_z"))
			return CameraSource::HeadZ;
		return std::nullopt;
	}

	std::optional<VR::ProfileDB::CameraCompose> parseCameraCompose(const std::string_view s)
	{
		using VR::ProfileDB::CameraCompose;
		if (StringUtil::compareNoCase(s, "absolute"))
			return CameraCompose::Absolute;
		if (StringUtil::compareNoCase(s, "delta") || StringUtil::compareNoCase(s, "deltaRotation"))
			return CameraCompose::Delta;
		if (StringUtil::compareNoCase(s, "anchored"))
			return CameraCompose::Anchored;
		return std::nullopt;
	}

	std::optional<VR::ProfileDB::CameraWrap> parseCameraWrap(const std::string_view s)
	{
		using VR::ProfileDB::CameraWrap;
		if (StringUtil::compareNoCase(s, "none"))
			return CameraWrap::None;
		if (StringUtil::compareNoCase(s, "deg360"))
			return CameraWrap::Deg360;
		return std::nullopt;
	}

	void parseWrites(const std::string_view serial, const ryml::ConstNodeRef& cnode, VR::ProfileDB::CameraProfile& cam)
	{
		using namespace VR::ProfileDB;
		for (const ryml::ConstNodeRef& w : cnode["writes"].children())
		{
			if (!w.is_map())
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.writes has a non-map op; skipping it.", serial);
				continue;
			}

			const std::optional<u32> addr = w.has_child("address") ? parseAddress(nodeVal(w["address"])) : std::nullopt;
			const std::optional<CameraEncoding> enc = w.has_child("encoding") ? parseCameraEncoding(nodeVal(w["encoding"])) : std::nullopt;
			const std::optional<CameraSource> src = w.has_child("source") ? parseCameraSource(nodeVal(w["source"])) : std::nullopt;
			if (!addr.has_value() || !enc.has_value() || !src.has_value())
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a camera write op with a missing/invalid address, encoding, or source; skipping it.", serial);
				continue;
			}

			CameraWriteOp op;
			op.ee_address = addr.value();
			op.encoding = enc.value();
			op.source = src.value();
			if (w.has_child("relative"))
				op.relative = StringUtil::compareNoCase(nodeVal(w["relative"]), "true");
			if (w.has_child("compose"))
			{
				const std::optional<CameraCompose> comp = parseCameraCompose(nodeVal(w["compose"]));
				if (comp.has_value())
					op.compose = comp.value();
				else
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a camera write op with an invalid compose; keeping absolute.", serial);
			}
			if (w.has_child("wrap"))
			{
				const std::optional<CameraWrap> wr = parseCameraWrap(nodeVal(w["wrap"]));
				if (wr.has_value())
					op.wrap = wr.value();
				else
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a camera write op with an invalid wrap; keeping none.", serial);
			}
			if ((op.compose == CameraCompose::Delta || op.compose == CameraCompose::Anchored) &&
				op.source == CameraSource::Constant)
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a delta/anchored camera write op with a constant source (the head term is always zero); skipping it.", serial);
				continue;
			}
			readOptionalFloat(serial, w, "scale", "camera op scale", op.scale);
			readOptionalFloat(serial, w, "bias", "camera op bias", op.bias);
			readOptionalFloat(serial, w, "clampMin", "camera op clampMin", op.clamp_min);
			readOptionalFloat(serial, w, "clampMax", "camera op clampMax", op.clamp_max);
			readOptionalFloat(serial, w, "axisSign", "camera op axisSign", op.axis_sign);
			if (w.has_child("whileProjected"))
			{
				// PSXR: world projection is not ported; an op that only acts while projected never acts.
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera write op uses whileProjected (world projection is not in PSXR); skipping it.", serial);
				continue;
			}
			if (w.has_child("anchorHead"))
				op.anchor_head = !StringUtil::compareNoCase(nodeVal(w["anchorHead"]), "false");
			// PSXR: `angles: head|fitted` picks raw or display-fitted head angles in PenguinScreen2; PSXR has no
			// display fit (the headset's own projection is the screen), so both are the raw head angles.
			if (!op.relative && !inMainRam(op.ee_address))
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera write address {:#x} is outside main RAM; skipping it.", serial, op.ee_address);
				continue;
			}
			if (const std::string why = readGateList(serial, w, "when", "camera write when-guard", op.when); !why.empty())
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera write at {:#x} DROPPED: {}.", serial, op.ee_address, why);
				continue;
			}
			cam.writes.push_back(op);
		}
	}

	void parseMatrixWrites(const std::string_view serial, const ryml::ConstNodeRef& cnode, VR::ProfileDB::CameraProfile& cam)
	{
		using namespace VR::ProfileDB;
		for (const ryml::ConstNodeRef& m : cnode["matrixWrites"].children())
		{
			if (!m.is_map())
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.matrixWrites has a non-map op; skipping it.", serial);
				continue;
			}
			const std::optional<u32> addr = m.has_child("address") ? parseAddress(nodeVal(m["address"])) : std::nullopt;
			if (!addr.has_value())
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a camera matrix op with a missing/invalid address; skipping it.", serial);
				continue;
			}
			CameraMatrixOp op;
			op.ee_address = addr.value();
			if (m.has_child("relative"))
				op.relative = StringUtil::compareNoCase(nodeVal(m["relative"]), "true");
			if (m.has_child("order"))
			{
				const std::string_view o = nodeVal(m["order"]);
				if (StringUtil::compareNoCase(o, "pre"))
					op.order = MatrixComposeOrder::Pre;
				else if (StringUtil::compareNoCase(o, "post"))
					op.order = MatrixComposeOrder::Post;
				else
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera matrix op has an invalid order; keeping pre.", serial);
			}
			if (m.has_child("compose"))
			{
				const std::string_view c = nodeVal(m["compose"]);
				if (StringUtil::compareNoCase(c, "anchored"))
					op.anchored = true;
				else if (StringUtil::compareNoCase(c, "delta"))
					op.anchored = false;
				else
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera matrix op has an invalid compose (delta|anchored); keeping delta.", serial);
			}
			if (m.has_child("transposeAddress"))
			{
				const std::optional<u32> taddr = parseAddress(nodeVal(m["transposeAddress"]));
				if (taddr.has_value())
				{
					op.transpose_address = taddr.value();
					op.also_transpose = true;
				}
				else
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera matrix op has an invalid transposeAddress; ignoring it.", serial);
			}
			for (auto [key, sign] : {std::pair<const char*, float*>{"axisSignYaw", &op.axis_sign_yaw},
					 {"axisSignPitch", &op.axis_sign_pitch}, {"axisSignRoll", &op.axis_sign_roll}})
			{
				if (!m.has_child(ryml::to_csubstr(key)))
					continue;
				const std::optional<float> v = parseWholeFloat(nodeVal(m[ryml::to_csubstr(key)]), key);
				if (v.has_value())
					*sign = v.value();
				else
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' has an invalid camera matrix {}; keeping the default.", serial, key);
			}
			struct ClampPair
			{
				const char* lo_key;
				const char* hi_key;
				float* lo;
				float* hi;
			};
			const ClampPair pairs[] = {
				{"yawMin", "yawMax", &op.yaw_min_deg, &op.yaw_max_deg},
				{"pitchMin", "pitchMax", &op.pitch_min_deg, &op.pitch_max_deg},
				{"rollMin", "rollMax", &op.roll_min_deg, &op.roll_max_deg},
			};
			for (const ClampPair& cp : pairs)
			{
				if (!m.has_child(ryml::to_csubstr(cp.lo_key)) && !m.has_child(ryml::to_csubstr(cp.hi_key)))
					continue;
				float lo = *cp.lo, hi = *cp.hi;
				readOptionalFloat(serial, m, cp.lo_key, "camera matrix clamp", lo);
				readOptionalFloat(serial, m, cp.hi_key, "camera matrix clamp", hi);
				const bool lo_given = m.has_child(ryml::to_csubstr(cp.lo_key)), hi_given = m.has_child(ryml::to_csubstr(cp.hi_key));
				const bool wraps = (cp.lo == &op.yaw_min_deg) || (cp.lo == &op.roll_min_deg);
				std::string why;
				if (wraps && lo_given != hi_given)
					why = "is one-sided on a wrapped axis: yaw and roll need both limits";
				else if ((lo_given && !std::isfinite(lo)) || (hi_given && !std::isfinite(hi)))
					why = "is not finite";
				else if ((lo_given && std::fabs(lo) > 180.0f) || (hi_given && std::fabs(hi) > 180.0f))
					why = "is outside -180..180 degrees";
				else if (lo > hi)
					why = "has a minimum greater than its maximum";
				else if (lo > 0.0f || hi < 0.0f)
					why = "does not contain 0, the recentered pose";
				if (!why.empty())
				{
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera matrix clamp {}/{} ({:g}, {:g}) {}; that axis is left unclamped.",
						serial, cp.lo_key, cp.hi_key, lo, hi, why);
					continue;
				}
				*cp.lo = lo;
				*cp.hi = hi;
			}
			if (!op.relative && !inMainRam(op.ee_address))
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera matrix address {:#x} is outside main RAM; skipping it.", serial, op.ee_address);
				continue;
			}
			if (!op.relative && op.also_transpose && !inMainRam(op.transpose_address))
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera matrix transpose address {:#x} is outside main RAM; skipping it.", serial, op.transpose_address);
				continue;
			}
			if (const std::string why = readGateList(serial, m, "when", "camera matrix when-guard", op.when); !why.empty())
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera matrix write at {:#x} DROPPED: {}.", serial, op.ee_address, why);
				continue;
			}
			cam.matrix_writes.push_back(op);
		}
	}

	// PSXR: camera.headBasis (see CameraHeadBasisOp).
	void parseHeadBasis(const std::string_view serial, const ryml::ConstNodeRef& cnode, VR::ProfileDB::CameraProfile& cam)
	{
		using namespace VR::ProfileDB;
		for (const ryml::ConstNodeRef& n : cnode["headBasis"].children())
		{
			if (!n.is_map())
				continue;
			const std::optional<u32> addr = n.has_child("address") ? parseAddress(nodeVal(n["address"])) : std::nullopt;
			if (!addr.has_value() || !inMainRam(addr.value(), 48) || (addr.value() & 15) != 0)
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.headBasis needs a 16-byte aligned address in main RAM; skipping it.", serial);
				continue;
			}
			CameraHeadBasisOp op;
			op.address = addr.value();
			if (n.has_child("counter"))
			{
				const std::optional<u32> c = parseAddress(nodeVal(n["counter"]));
				if (c.has_value() && inMainRam(c.value(), 4) && (c.value() & 3) == 0)
					op.counter_address = c.value();
				else
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.headBasis counter is not a word in main RAM; ignoring it.", serial);
			}
			const auto extra = [&](const char* key, u32 bytes, u32& dst) {
				if (!n.has_child(ryml::to_csubstr(key)))
					return;
				const std::optional<u32> a = parseAddress(nodeVal(n[ryml::to_csubstr(key)]));
				if (a.has_value() && inMainRam(a.value(), bytes) && (a.value() & 3) == 0)
					dst = a.value();
				else
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.headBasis {} is not in main RAM; ignoring it.", serial, key);
			};
			extra("pullback", 4, op.pullback_address);
			extra("pullbackKept", CameraHeadBasisOp::kPullbackKeptBytes, op.pullback_kept_address);
			readOptionalFloat(serial, n, "axisSignYaw", "camera.headBasis axisSignYaw", op.axis_sign_yaw);
			readOptionalFloat(serial, n, "axisSignPitch", "camera.headBasis axisSignPitch", op.axis_sign_pitch);
			readOptionalFloat(serial, n, "axisSignRoll", "camera.headBasis axisSignRoll", op.axis_sign_roll);
			if (const std::string why = readGateList(serial, n, "when", "camera.headBasis when-guard", op.when); !why.empty())
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.headBasis DROPPED: {}.", serial, why);
				continue;
			}
			cam.head_basis.push_back(op);
		}
	}

	// PSXR: camera.lens (see CameraLens).
	void parseLens(const std::string_view serial, const ryml::ConstNodeRef& n, VR::ProfileDB::CameraProfile& cam)
	{
		using namespace VR::ProfileDB;
		CameraLens lens;
		const auto address = [&](const char* key, u32& dst) {
			if (!n.has_child(ryml::to_csubstr(key)))
				return;
			const std::optional<u32> a = parseAddress(nodeVal(n[ryml::to_csubstr(key)]));
			if (a.has_value() && inMainRam(a.value(), 4) && (a.value() & 3) == 0)
				dst = a.value();
			else
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.lens {} is not a word in main RAM; ignoring it.", serial, key);
		};
		address("fovAddress", lens.fov_address);
		address("aspectAddress", lens.aspect_address);
		address("scaleAddress", lens.scale_address);
		readOptionalFloat(serial, n, "fov", "camera.lens fov", lens.fov_deg);
		readOptionalFloat(serial, n, "aspect", "camera.lens aspect", lens.aspect);
		readOptionalFloat(serial, n, "unitsPerMetre", "camera.lens unitsPerMetre", lens.units_per_metre);
		if (!(lens.units_per_metre >= 0.0f && lens.units_per_metre < 100000.0f))
			lens.units_per_metre = 0.0f;
		if (!lens.fov_address && !(lens.fov_deg > 1.0f && lens.fov_deg < 179.0f))
		{
			Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.lens has no fovAddress or fov; ignoring it.", serial);
			return;
		}
		cam.lens = lens;
	}

	bool parseBase(const std::string_view serial, const ryml::ConstNodeRef& bnode, VR::ProfileDB::CameraBase& base)
	{
		bool base_ok = false;
		if (bnode.has_child("indexed"))
		{
			// PSXR: the indexed base is not ported (no shipped profile uses it).
			Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.base indexed mode is not in PSXR; ignoring the base.", serial);
			return false;
		}
		else if (bnode.has_child("pointer"))
		{
			const std::optional<u32> ptr = parseAddress(nodeVal(bnode["pointer"]));
			if (ptr.has_value() && !inMainRam(ptr.value(), 4))
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.base pointer {:#x} is outside main RAM; ignoring the base.",
					serial, ptr.value());
			}
			else if (ptr.has_value())
			{
				base.is_pointer = true;
				base.pointer_addr = ptr.value();
				base_ok = true;
				if (bnode.has_child("derefOffsets"))
				{
					constexpr size_t kMaxDerefHops = 4;
					if (!bnode["derefOffsets"].is_seq())
						base_ok = false;
					else
					{
						for (const ryml::ConstNodeRef& hn : bnode["derefOffsets"].children())
						{
							const std::optional<s64> hop = parseSignedOffset(nodeVal(hn));
							if (base.deref_offsets.size() >= kMaxDerefHops || !hop.has_value() ||
								hop.value() < static_cast<s64>(std::numeric_limits<s32>::min()) ||
								hop.value() > static_cast<s64>(std::numeric_limits<s32>::max()) || (hop.value() & 3) != 0)
							{
								base_ok = false;
								break;
							}
							base.deref_offsets.push_back(static_cast<s32>(hop.value()));
						}
					}
				}
			}
		}
		else
		{
			base_ok = bnode.has_child("pattern") &&
					  parseAobPattern(nodeVal(bnode["pattern"]), base.pattern, base.mask);
		}
		if (base_ok && !base.is_pointer && bnode.has_child("range") && bnode["range"].is_seq() && bnode["range"].num_children() == 2)
		{
			const std::optional<u32> lo = parseHexU32(nodeVal(bnode["range"][0]));
			const std::optional<u32> hi = parseHexU32(nodeVal(bnode["range"][1]));
			if (lo.has_value() && hi.has_value() && lo.value() < hi.value())
			{
				base.scan_start = lo.value();
				base.scan_end = hi.value();
			}
			else
				base_ok = false;
		}
		if (base_ok && bnode.has_child("offset"))
		{
			const std::optional<s64> off = parseSignedOffset(nodeVal(bnode["offset"]));
			if (off.has_value())
				base.base_offset = off.value();
			else
				base_ok = false;
		}
		if (base_ok && bnode.has_child("validate") && bnode["validate"].is_map())
		{
			const ryml::ConstNodeRef vnode = bnode["validate"];
			const std::optional<s64> voff =
				vnode.has_child("offset") ? parseSignedOffset(nodeVal(vnode["offset"])) : std::nullopt;
			const std::optional<u32> veq = vnode.has_child("equals") ? parseHexU32(nodeVal(vnode["equals"])) : std::nullopt;
			if (voff.has_value() && veq.has_value())
			{
				base.has_validate = true;
				base.validate_offset = voff.value();
				base.validate_equals = veq.value();
			}
			else
				base_ok = false;
		}
		if (base_ok && base.is_pointer && !base.deref_offsets.empty() && !base.has_validate)
		{
			Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.base uses derefOffsets without a `validate` block; "
							   "a pointer chain needs a guard word on the final object. Ignoring the whole base.", serial);
			base_ok = false;
		}
		return base_ok;
	}

	std::optional<VR::ProfileDB::CameraProfile> parseCamera(const std::string_view serial, const ryml::ConstNodeRef& cnode)
	{
		using namespace VR::ProfileDB;
		CameraProfile cam;

		if (cnode.has_child("writes") && cnode["writes"].is_seq())
			parseWrites(serial, cnode, cam);
		if (cnode.has_child("matrixWrites") && cnode["matrixWrites"].is_seq())
			parseMatrixWrites(serial, cnode, cam);
		if (cnode.has_child("headBasis") && cnode["headBasis"].is_seq())
			parseHeadBasis(serial, cnode, cam);
		if (cnode.has_child("lens") && cnode["lens"].is_map())
			parseLens(serial, cnode["lens"], cam);

		if (cnode.has_child("base") && cnode["base"].is_map())
		{
			CameraBase base;
			if (parseBase(serial, cnode["base"], base))
				cam.base = std::move(base);
			else
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera.base is malformed; ignoring it (relative ops will not fire).", serial);
		}

		if (const std::string why = readGateList(serial, cnode, "guards", "camera guard", cam.guards); !why.empty())
		{
			Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera block DROPPED: {}.", serial, why);
			return std::nullopt;
		}

		if (cnode.has_child("silence") && cnode["silence"].is_seq())
		{
			for (const ryml::ConstNodeRef& sn : cnode["silence"].children())
			{
				if (!sn.is_map())
					continue;
				const std::optional<u32> addr = sn.has_child("address") ? parseAddress(nodeVal(sn["address"])) : std::nullopt;
				const std::optional<u32> von = sn.has_child("on") ? parseHexU32(nodeVal(sn["on"])) : std::nullopt;
				const std::optional<u32> voff = sn.has_child("off") ? parseHexU32(nodeVal(sn["off"])) : std::nullopt;
				if (!addr.has_value() || !von.has_value() || !voff.has_value())
				{
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a camera silence op with a missing/invalid address/on/off; skipping it.", serial);
					continue;
				}
				if (!inMainRam(addr.value(), 4))
				{
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a camera silence address {:#x} outside main RAM; skipping it.", serial, addr.value());
					continue;
				}
				cam.silence.push_back(CameraSilence{addr.value(), von.value(), voff.value()});
			}
		}

		if (cnode.has_child("codeHooks") && cnode["codeHooks"].is_seq())
		{
			const auto readReg = [&](const ryml::ConstNodeRef& n, const char* key, u8& dst) {
				if (!n.has_child(ryml::to_csubstr(key)))
					return;
				const std::optional<u32> r = StringUtil::FromChars<u32>(nodeVal(n[ryml::to_csubstr(key)]));
				if (r.has_value() && r.value() <= 31)
					dst = static_cast<u8>(r.value());
				else
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' codeHook has an out-of-range {} (need 0..31); keeping the default.", serial, key);
			};
			for (const ryml::ConstNodeRef& h : cnode["codeHooks"].children())
			{
				if (!h.is_map())
					continue;
				const std::optional<u32> hook = h.has_child("hookAddress") ? parseAddress(nodeVal(h["hookAddress"])) : std::nullopt;
				const std::optional<u32> cave = h.has_child("caveAddress") ? parseAddress(nodeVal(h["caveAddress"])) : std::nullopt;
				const std::optional<u32> scr = h.has_child("scratchAddress") ? parseAddress(nodeVal(h["scratchAddress"])) : std::nullopt;
				const std::optional<u32> tail = h.has_child("tailJump") ? parseAddress(nodeVal(h["tailJump"])) : std::nullopt;
				if (!hook.has_value() || !cave.has_value() || !scr.has_value() || !tail.has_value())
				{
					Console.WarningFmt("(VR) ProfileDB: Serial '{}' codeHook needs hookAddress/caveAddress/scratchAddress/tailJump; skipping it.", serial);
					continue;
				}
				CameraCodeHook ch;
				ch.hook_address = hook.value();
				ch.cave_address = cave.value();
				ch.scratch_address = scr.value();
				ch.tail_jump_address = tail.value();
				if (h.has_child("enabled"))
					ch.enabled = StringUtil::compareNoCase(nodeVal(h["enabled"]), "true");
				if (h.has_child("source"))
				{
					const std::optional<CameraSource> s = parseCameraSource(nodeVal(h["source"]));
					if (s.has_value())
						ch.source = s.value();
				}
				readOptionalFloat(serial, h, "scale", "codeHook scale", ch.scale);
				readOptionalFloat(serial, h, "axisSign", "codeHook axisSign", ch.axis_sign);
				readReg(h, "targetFpr", ch.target_fpr);
				readReg(h, "scratchFpr", ch.scratch_fpr);
				readReg(h, "addrGpr", ch.addr_gpr);
				cam.code_hooks.push_back(ch);
			}
		}

		// PSXR: padLook (head yaw sent as the right stick) and directLook (exec hooks on the EE) are not ported.
		for (const char* key : {"padLook", "directLook"})
		{
			if (cnode.has_child(ryml::to_csubstr(key)))
				cam.not_ported.emplace_back(key);
		}

		if (cnode.has_child("requiresWorldProjection"))
		{
			const std::string_view v = nodeVal(cnode["requiresWorldProjection"]);
			if (StringUtil::compareNoCase(v, "true"))
				cam.requires_world_projection = true;
			else if (!StringUtil::compareNoCase(v, "false"))
			{
				Console.WarningFmt("(VR) ProfileDB: Serial '{}' camera block DROPPED: requiresWorldProjection must be true or "
								   "false, not '{}'.", serial, v);
				return std::nullopt;
			}
		}

		if (cam.writes.empty() && cam.matrix_writes.empty() && cam.head_basis.empty() &&
			cam.code_hooks.empty() &&
			cam.not_ported.empty())
		{
			Console.WarningFmt("(VR) ProfileDB: Serial '{}' has a camera block with no usable ops; ignoring it.", serial);
			return std::nullopt;
		}

		return cam;
	}

	// PSXR: one file, one serial (PenguinScreen2's variant lists are not ported).
	void loadFile(const std::string& path, const char* tier)
	{
		std::optional<std::string> text = FileSystem::ReadFileToString(path.c_str());
		if (!text.has_value())
			return;
		Error error;
		std::optional<ryml::Tree> tree = ParseYAMLFromString(ryml::to_csubstr(text.value()), ryml::to_csubstr(path), &error);
		if (!tree.has_value())
		{
			Console.WarningFmt("(VR) ProfileDB: {} is not valid YAML: {}", path, error.GetDescription());
			return;
		}
		const ryml::ConstNodeRef root = tree->crootref();
		if (!root.is_map())
			return;
		for (const ryml::ConstNodeRef& node : root.children())
		{
			if (!node.has_key())
				continue;
			const std::string serial(node.key().data(), node.key().size());
			if (!node.is_map())
			{
				Console.WarningFmt("(VR) ProfileDB: {} '{}' is not a single profile (variant lists are not in PSXR); skipping it.", path, serial);
				continue;
			}
			VR::ProfileDB::Profile p;
			p.serial = StringUtil::toUpper(serial);
			p.source_path = path;
			if (node.has_child("name"))
				p.name = std::string(nodeVal(node["name"]));
			if (node.has_child("crcs") && node["crcs"].is_seq())
			{
				for (const ryml::ConstNodeRef& c : node["crcs"].children())
				{
					if (const std::optional<u32> crc = parseHexU32(nodeVal(c)); crc.has_value())
						p.crcs.push_back(crc.value());
				}
			}
			if (node.has_child("camera") && node["camera"].is_map())
				p.camera = parseCamera(p.serial, node["camera"]);
			std::string key = StringUtil::toLower(serial);
			if (s_profiles.count(key))
				Console.WriteLnFmt("(VR) ProfileDB: {} profile {} overrides the earlier one ({})", tier, p.serial, path);
			s_profiles[std::move(key)] = std::move(p);
		}
	}

	void loadFolder(const std::string& dir, const char* tier)
	{
		if (dir.empty() || !FileSystem::DirectoryExists(dir.c_str()))
			return;
		FileSystem::FindResultsArray files;
		FileSystem::FindFiles(dir.c_str(), "*.yaml", FILESYSTEM_FIND_FILES, &files);
		std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.FileName < b.FileName; });
		for (const FILESYSTEM_FIND_DATA& fd : files)
			loadFile(fd.FileName, tier);
	}
} // namespace

void VR::ProfileDB::EnsureLoaded()
{
	std::lock_guard lock(s_mutex);
	if (s_loaded)
		return;
	s_loaded = true;
	s_profiles.clear();
	loadFolder(Path::Combine(EmuFolders::Resources, "vr-profiles"), "shipped");
	loadFolder(Path::Combine(EmuFolders::DataRoot, "vr-profiles"), "user");
	if (const char* dev = std::getenv("PSXR_VR_PROFILES_DIR"))
		loadFolder(dev, "dev");
	Console.WriteLnFmt("(VR) ProfileDB: {} profile(s) loaded", s_profiles.size());
}

void VR::ProfileDB::Reset()
{
	std::lock_guard lock(s_mutex);
	s_loaded = false;
	s_profiles.clear();
}

const VR::ProfileDB::Profile* VR::ProfileDB::Lookup(const std::string_view serial, u32 crc)
{
	EnsureLoaded();
	std::lock_guard lock(s_mutex);
	const auto it = s_profiles.find(StringUtil::toLower(serial));
	if (it == s_profiles.end())
		return nullptr;
	const Profile& p = it->second;
	if (!p.crcs.empty() && std::find(p.crcs.begin(), p.crcs.end(), crc) == p.crcs.end())
		return nullptr;
	return &p;
}
