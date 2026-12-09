// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0+

// PSXR depth: the shown frame's GS depth for the VR host's Z-Buffer 3D (libretro core option
// psxr_depth, RETRO_ENVIRONMENT_PSXR_SET_DEPTH_IMAGE; PSXR notes/WAVE2-CONTRACT.md "Depth").
//
// Which depth: a game draws its 3D into one target with one depth buffer, then shows it, often
// after it has already cleared the depth buffer: Dragon Quest VIII clears Z, copies the frame to
// its display buffer, then draws the next frame; Budokai Tenkaichi 3 clears Z between its 3D and
// its HUD and shows a double-buffered frame a frame later. So the depth is kept at its clear
// (GSRendererHW::PsxrDepthNoteDraw): a copy of the depth buffer, tagged with the target that took
// the most depth-writing draws since the clear before, with the 2D drawn on that target without a
// depth test (the HUD, the text box) as rectangles, before the clear and after it until the
// target's next 3D. The last three frames' copies are kept; the present takes the youngest one
// tagged with the shown target or with a target copied into it whole (a display buffer). A copy
// older than kMaxAge vsyncs is dropped: FMVs and 2D screens get no depth, and the host shows them
// flat at the screen.
//
// Where: the host wants the depth of the picture it is handed, at the same pixels (the libretro
// canvas). The picture gets there in two steps, and the depth follows both:
//   1. Merge: each read circuit's framebuffer rect of the displayed target (src_gs_read, a part of
//      its texture) is drawn into its display rect of the merge target (dst, in pixels of a merge
//      target fs wide and high). The kept depth is read at the same GS pixels.
//   2. Present: the src rect of the current texture (the merge target, maybe deinterlaced, FXAA'd
//      or resized: the same picture) is drawn into draw_rect of the canvas.
// Each circuit is one quad of depth plus a quad per HUD rectangle, at 1.0 (the near plane: the
// host keeps it at the screen and moves it only by HUD Depth). The rest of the canvas is 0: far.
//
// What: the depth texture holds Z / 2^32 (tfx.glsl); a Z24 or Z16 buffer only reaches 2^-8 or
// 2^-16 of that. The canvas holds Z / 2^bits: 0..1, 1 the format's nearest, as ZTST GEQUAL/GREATER
// games (nearly all) draw it. GS Z is interpolated in screen space, so a game's Z is affine in 1/w:
// the host's q = 1/w reading (vr_depth_shift.h) with RETRO_PSXR_DEPTH_REVERSED.
//
// Nothing here costs anything while psxr_depth is off: the renderer checks Enabled() first.

#pragma once

#include "GS/GSVector.h"

#include <algorithm>
#include <atomic>
#include <vector>

class GSTexture;

namespace GSPsxrDepth
{
	/// psxr_depth = enabled (the libretro core's option thread writes, the GS thread reads).
	inline std::atomic<bool> s_enabled{false};
	inline bool Enabled() { return s_enabled.load(std::memory_order_relaxed); }

	/// A kept copy older than this many vsyncs is not shown (FMVs, 2D screens).
	static constexpr u32 kMaxAge = 6;
	/// HUD rectangles kept per target and frame.
	static constexpr size_t kMaxHudRects = 128;
	/// A draw over this part of its target is a clear, a fade or a full-screen effect: not HUD.
	static constexpr float kFullScreen = 0.6f;

	/// Z / 2^32 in the depth texture to Z / 2^bits for a ZBUF of `psm_bits` (32, 24, 16).
	inline float ScaleForBits(int psm_bits)
	{
		return psm_bits >= 32 ? 1.0f : psm_bits >= 24 ? 256.0f : 65536.0f;
	}

	/// What GetOutput found for a circuit: the kept depth of the target it shows.
	struct Source
	{
		GSTexture* depth = nullptr;    ///< the kept copy (R32F), null: none
		GSVector2 rt_px_to_depth_uv;   ///< a GS pixel of the target to the copy's UV
		GSVector2 rt_px_to_rt_uv;      ///< a GS pixel of the target to its texture's UV
		float scale = 1.0f;            ///< ScaleForBits of the depth buffer's format
		const std::vector<GSVector4i>* hud = nullptr; ///< HUD rectangles, GS pixels of the target
	};

	/// One circuit of the merge, as the depth needs it.
	struct Circuit
	{
		GSTexture* depth = nullptr;
		GSVector4 rt_uv;     ///< the circuit's read rect of the displayed target's texture
		GSVector2 rt_uv_to_depth_uv;
		GSVector4 dst_norm;  ///< its rect in the merge target, as a part of it (0..1)
		float scale = 1.0f;
		std::vector<GSVector4> hud; ///< HUD rectangles in the target texture's UV
	};

	/// A quad of the canvas: where (pixels), what (depth UV; unused for a HUD quad).
	struct Quad
	{
		GSTexture* depth = nullptr;
		GSVector4 canvas;
		GSVector4 uv;
		float scale = 1.0f; ///< 0 with bias 1: a HUD quad
		float bias = 0.0f;
	};

	/// The canvas rect of the part `rt_rect` (target texture UV) of circuit `c`, on a canvas showing
	/// the current texture's `src_uv` at `draw_rect`; `clipped` gets the part of `rt_rect` that
	/// shows. False when nothing shows. The current texture is the merge target scaled to its size
	/// (deinterlacing and the post passes keep the picture where it is).
	inline bool MapRect(const Circuit& c, const GSVector4& rt_rect, const GSVector4& src_uv, const GSVector4& draw_rect,
		GSVector4* canvas, GSVector4* clipped)
	{
		const GSVector4& r = c.rt_uv;
		const GSVector4& d = c.dst_norm;
		if (!(r.z > r.x && r.w > r.y) || !(d.z > d.x && d.w > d.y) || !(src_uv.z > src_uv.x && src_uv.w > src_uv.y))
			return false;
		// target UV -> merge (current) UV
		const float mx = (d.z - d.x) / (r.z - r.x);
		const float my = (d.w - d.y) / (r.w - r.y);
		float x0 = d.x + (std::max(rt_rect.x, r.x) - r.x) * mx;
		float y0 = d.y + (std::max(rt_rect.y, r.y) - r.y) * my;
		float x1 = d.x + (std::min(rt_rect.z, r.z) - r.x) * mx;
		float y1 = d.y + (std::min(rt_rect.w, r.w) - r.y) * my;
		// what the present reads
		x0 = std::max(x0, src_uv.x);
		y0 = std::max(y0, src_uv.y);
		x1 = std::min(x1, src_uv.z);
		y1 = std::min(y1, src_uv.w);
		if (!(x1 > x0 && y1 > y0))
			return false;
		const float cx = (draw_rect.z - draw_rect.x) / (src_uv.z - src_uv.x);
		const float cy = (draw_rect.w - draw_rect.y) / (src_uv.w - src_uv.y);
		*canvas = GSVector4(draw_rect.x + (x0 - src_uv.x) * cx, draw_rect.y + (y0 - src_uv.y) * cy,
			draw_rect.x + (x1 - src_uv.x) * cx, draw_rect.y + (y1 - src_uv.y) * cy);
		*clipped = GSVector4(r.x + (x0 - d.x) / mx, r.y + (y0 - d.y) / my, r.x + (x1 - d.x) / mx, r.y + (y1 - d.y) / my);
		return true;
	}

	/// The canvas quads of the merged circuits (drawn in order: the HUD over the depth).
	inline std::vector<Quad> Quads(const std::vector<Circuit>& circuits, const GSVector4& src_uv, const GSVector4& draw_rect)
	{
		std::vector<Quad> out;
		for (const Circuit& c : circuits)
		{
			Quad q;
			GSVector4 part;
			if (!c.depth || !MapRect(c, c.rt_uv, src_uv, draw_rect, &q.canvas, &part))
				continue;
			q.depth = c.depth;
			q.uv = part * GSVector4(c.rt_uv_to_depth_uv.x, c.rt_uv_to_depth_uv.y, c.rt_uv_to_depth_uv.x, c.rt_uv_to_depth_uv.y);
			q.scale = c.scale;
			out.push_back(q);
		}
		for (const Circuit& c : circuits)
		{
			if (!c.depth)
				continue;
			for (const GSVector4& h : c.hud)
			{
				Quad q;
				GSVector4 part;
				if (!MapRect(c, h, src_uv, draw_rect, &q.canvas, &part))
					continue;
				q.depth = c.depth;
				q.uv = part * GSVector4(c.rt_uv_to_depth_uv.x, c.rt_uv_to_depth_uv.y, c.rt_uv_to_depth_uv.x, c.rt_uv_to_depth_uv.y);
				q.scale = 0.0f;
				q.bias = 1.0f;
				out.push_back(q);
			}
		}
		return out;
	}
} // namespace GSPsxrDepth

// PSXR has_3d: whether the game draws 3D at all (armsx2_has_3d, pcsx2/VR/PsxrFrameCalls). Counted for
// every draw whether or not psxr_depth is on: a triangle or line draw with a depth test that keeps
// the nearer (ZTST GEQUAL/GREATER) and a Z that varies across it. Sprites, Z-less 2D and constant-Z
// draws (2D screens, video) never count. The GS thread adds, the frame's present takes them.
namespace GSPsxr3D
{
	inline std::atomic<u32> s_draws{0};
}

