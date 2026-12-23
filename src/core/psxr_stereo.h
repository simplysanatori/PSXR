// SPDX-FileCopyrightText: 2023-2026 Citra Emulator Project / Azahar Emulator Project
// SPDX-FileCopyrightText: 2026 AzaharVR contributors
// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
//
// The shift maths come from Azahar VR (GPLv3 or any later version): video_core/vr_depth_shift.h
// (kMaxShiftPerEye, kNearLimit, ShiftOfW, ConvergenceEase), video_core/vr_hud_spacing.h (HUD Depth,
// 3D Convergence), and the vertex EyeShift in video_core/shader/generator/glsl_shader_gen.cpp, which
// gpu_hw_shadergen.cpp's PSXR_EYE_SHIFT is a port of.

// PSXR PS1 Geometry 3D ("True 3D" in Azahar's code) in DuckStation's hardware renderer.
//
// How it is drawn (gpu_hw.cpp):
// - DuckStation draws into one VRAM-sized render target, and the shown picture is read out of it (the display area
//   moves every frame with double buffering; render-to-texture effects read other parts of it). So the right eye
//   gets a VRAM of its own: colour, depth, depth copy, read copy and display extract textures, the same sizes and
//   formats as the left eye's. The left eye is the existing VRAM.
// - Every write to VRAM is done to both: batches (FlushRender), fills, CPU uploads, VRAM copies, depth clears.
//   This is done by swapping the right eye's textures into the members and running the same GPU calls again, so
//   pipelines, ROV/feedback-loop state and bookkeeping are shared. Readbacks to the CPU (ReadVRAM, the SW
//   renderer, save states) only ever see the left eye.
// - Each eye's draw of a 3D batch moves its vertices across by their depth (PGXP's w, the GTE's SZ / 32768, which
//   is linear in eye distance, Azahar's W-buffer case): x += eye * shift * clamp(1 - conv / w, -1.5, 1) * w, in
//   clip space. 3D batches are exactly the PGXP depth-tested ones (m_batch.use_depth_buffer): polygons with a
//   valid PGXP w for every vertex. Sprites, rectangles, lines, fills and polygons without PGXP depth stay where
//   they are (the HUD is on the screen), or move as a whole piece by HUD Depth.
// - A HUD the game draws through the GTE (Crash's map title: screen-facing quads, one w at every vertex) would
//   come out of the screen past the near limit. A flat PGXP piece nearer than that is kept at the screen as 2D.
// - The convergence depth (the subject at the screen) is Azahar's balanced probe (vk_depth_shift.cpp PROBE_FRAG,
//   W-buffer case), done on the CPU: the nearest w at 5x5 points over 20-80% of the drawing area, from the 3D
//   polygons covering them; 1 / mix(mean 1/w, largest 1/w, 0.25); eased over frames (ConvergenceEase).
// - Eyes are drawn alternately first, so a batch flush costs one render target change, not two.
// - While a game has no 3D (has_3d false: fewer than kHas3DDraws PGXP polygons a frame), the right eye is not
//   drawn at all and the left eye's picture is shown in both halves: a 2D game looks and costs as in mono. When
//   it turns 3D, the right VRAM is copied from the left at the frame's end and both are drawn from then on.
// - With Immersive (src/psxr-libretro/immersive.cpp: the head pose moves the game's camera in the GTE, once per
//   vertex) each eye is that camera moved sideways by half the headset's IPD: 3D vertices move by
//   GTE::ImmersiveView::eye_parallax / w (constant in clip space, so exact; 0 at infinity, no screen plane). The
//   3D Depth percentage, the convergence probe and offset, 3D Field of View and the flat-near HUD rule don't apply
//   then; 2D stays where the game put it (or moves by HUD Depth), as in Immersive without Geometry 3D.
//
// Window Parallax (psxr_ps1_window_parallax): the head's sideways move from in front of the screen, in half eye
// distances, is added to each eye's side: x += (eye + head) * shift * ..., 3D batches only, one value a game picture
// (Azahar VR's g_holo_frame, vk_rasterizer.cpp SyncLeftEyeShift). Not with Immersive.
//
// Dominant Eye (psxr_ps1_dominant_eye, Azahar VR's): that eye keeps its place and the other gets both shifts, for
// the 3D, HUD Depth and the Convergence move alike (EyeFactor). Not with Immersive.
//
// Not done here: interlaced (480i) and 24-bit display in stereo (both halves then
// show the left eye), downsampling, texture replacements (only the left eye gets them).

#pragma once

#include "common/types.h"

#include <algorithm>

namespace PSXRStereo {

enum class Mode : u8
{
  Disabled,
  Geometry,
  ZBuffer,
};

enum class DominantEye : u8
{
  Both,
  Left,
  Right,
};

/// What the libretro frontend asked for (core options). Read by the GPU at the start of each frame.
struct Config
{
  Mode mode = Mode::Disabled;
  u32 separation_pct = 100;  // psxr_ps1_stereo_separation, 0..200, percent of the default
  s32 convergence = 0;       // psxr_ps1_stereo_convergence, -100..100: the eye pictures' sideways move
  s32 hud_depth = 0;         // psxr_ps1_hud_depth, -50..50: 2D pieces moved as a whole (-50 out, +50 deeper)
  u32 fov_pct = 100;         // psxr_ps1_3d_fov, 100..160: 3D drawn smaller by this much (3D Field of View)
  DominantEye dominant = DominantEye::Both; // psxr_ps1_dominant_eye: the eye that sees the picture unshifted
  float head = 0.0f;         // PSXR_GET_HEAD_OFFSET, -1..1, with psxr_ps1_window_parallax on (else 0)
  bool depth = false;        // psxr_depth or zbuffer: keep the shown frame's depth for the host
  bool layers = false;       // psxr_layers: split a 2D game's frame into Diorama layers (PSXR layers below)
};

Config& GetConfig();

/// Azahar's 3D Depth at 100%: 2.2% of the picture's width per eye. PSXR's default (separation 100) is Azahar's
/// default (50%); separation 200 is Azahar's 100%.
inline constexpr float kMaxShiftPerEye = 0.022f;
inline constexpr float kDefaultShiftPerEye = kMaxShiftPerEye * 0.5f;
/// How far out of the screen a near point may come, in shifts (comfort).
inline constexpr float kNearLimit = 1.5f;
/// W at or below this: a point at the near plane, kept at the screen.
inline constexpr float kWBufferLayerEps = 1.0e-5f;

/// HUD Depth: the most a 2D piece moves at +/-50, a share of half the picture's width per eye.
inline constexpr s32 kMaxHudDepth = 50;
inline constexpr float kMaxHudDepthNdc = 0.03f;
/// 3D Convergence: the most each eye's picture moves sideways at +/-100, a share of its width.
inline constexpr s32 kMaxConvergence = 100;
inline constexpr float kMaxConvergencePerEye = 0.015f;

/// has_3d: a frame with at least this many PGXP-depth polygons is a 3D frame (PPSSPP's 15-draw threshold).
/// The game turns 3D after kHas3DGainFrames 3D frames with no 2-second gap between them (sustained 3D, not a logo
/// or one effect), and stays 3D until kHas3DOffFrames frames in a row (5 minutes at 60) have none: menus, FMVs and
/// loading screens of a 3D game don't take the 3D modes away. Nothing counts during the boot grace (BIOS logo).
/// A short 3D stretch (under kHas3DShortStretch 3D frames, 5 minutes) is a 2D game's 3D scene: it ends after
/// kHas3DShortOffFrames (10 s) with none (the owner's Frame test, 2026-12-17: Castlevania SOTN's prologue made it 3D
/// for the rest of the session, so its Diorama never came back).
inline constexpr u32 kHas3DDraws = 15;
inline constexpr u32 kHas3DGainFrames = 30;
inline constexpr u32 kHas3DGapFrames = 120;
inline constexpr u32 kHas3DOffFrames = 5 * 60 * 60;
inline constexpr u32 kHas3DShortStretch = 5 * 60 * 60;
inline constexpr u32 kHas3DShortOffFrames = 10 * 60;
inline constexpr u32 kHas3DBootGrace = 900;

/// The shift per eye as a share of the picture's width.
constexpr float ShiftPerEye(u32 separation_pct)
{
  return kDefaultShiftPerEye * static_cast<float>(std::min<u32>(separation_pct, 200u)) / 100.0f;
}

/// A W-buffered point's shift in units of the full shift: 1 far, 0 at the convergence depth `u_c`, negative
/// nearer (held at -kNearLimit). The shader does the same per vertex.
constexpr float ShiftOfW(float u, float u_c)
{
  if (!(u_c > 0.0f) || !(u > kWBufferLayerEps))
    return 1.0f;
  return std::clamp(1.0f - u_c / u, -kNearLimit, 1.0f);
}

/// The eye's part of a shift (Azahar VR's LayerDepth::EyeShift): -1 / +1, Left 0 / +2, Right -2 / 0.
constexpr float EyeFactor(bool right_eye, DominantEye dominant)
{
  if (dominant == DominantEye::Left)
    return right_eye ? 2.0f : 0.0f;
  if (dominant == DominantEye::Right)
    return right_eye ? 0.0f : -2.0f;
  return right_eye ? 1.0f : -1.0f;
}

/// HUD Depth's shift per eye in NDC of the picture (right eye positive).
constexpr float HudDepthNdc(s32 hud_depth)
{
  const s32 d = std::clamp(hud_depth, -kMaxHudDepth, kMaxHudDepth);
  return (static_cast<float>(d) / static_cast<float>(kMaxHudDepth)) * kMaxHudDepthNdc;
}

/// 3D Convergence: the right eye picture's move to the right, a share of its width (the left eye's is the same
/// to the left).
constexpr float ConvergenceShare(s32 c)
{
  return (static_cast<float>(std::clamp(c, -kMaxConvergence, kMaxConvergence)) /
          static_cast<float>(kMaxConvergence)) *
         kMaxConvergencePerEye;
}

/// The convergence over frames: eased, so a cut moves the 3D over a few frames; after kEmptyFrames with nothing
/// in the middle it lets go (0: all far) instead of keeping the last scene's.
struct ConvergenceEase
{
  static constexpr int kEmptyFrames = 30;
  static constexpr float kEase = 0.15f;
  float value = 0.0f;
  int empty = 0;

  float Add(float u, bool found)
  {
    if (!found || !(u > 0.0f))
    {
      if (++empty >= kEmptyFrames)
        value = 0.0f;
      return value;
    }
    empty = 0;
    value = value > 0.0f ? value * (1.0f - kEase) + u * kEase : u;
    return value;
  }
};

/// One draw as the GPU saw it, for the 2D layer split (Diorama) to bucket later. Filled for every polygon,
/// rectangle and line in GPU_HW::LoadVertices.
struct DrawTag
{
  u32 index;        // draw number in this frame
  u8 primitive;     // GPUPrimitive: 1 polygon, 2 line, 3 rectangle
  bool textured;
  bool semi_transparent;
  bool has_depth;   // PGXP depth (a 3D draw)
  u16 texpage;      // GPUDrawModeReg bits
  u16 clut;         // GPUTexturePaletteReg bits
};

/// Frame stats for the frontend.
struct Status
{
  bool has_3d = false;
  u32 boot_grace = 0;          // frames left in which nothing counts for has_3d (set at boot, 0 after a state load)
  bool stereo_drawn = false;   // the right eye was drawn this frame
  bool right_shown = false;    // the last PSXRRenderEyes showed a right eye of its own (else the left in both)
  u32 draws_3d = 0;            // last frame's PGXP polygons
  u32 draws = 0;               // last frame's draws
  float convergence_w = 0.0f;  // eased convergence depth
};

Status& GetStatus();

// PSXR layers (Diorama, WAVE2-CONTRACT.md "Layers"): a 2D game's frame in up to eight layers, back to front.
//
// How it is drawn (gpu_hw.cpp, "PSXR layers"):
// - Every draw goes through LayerBuckets (src/psxr-libretro/layer_buckets.h) as the GPU takes it: sprite or
//   polygon, texture page and CLUT as the texture key, semi-transparency, its rectangle in the drawing area and
//   its place in the frame's draw order (the ordering table isn't visible to the GPU). It gets a group, which
//   goes in the alpha byte of its vertex colour (the shaders never read it).
// - An id image the size of VRAM (R8) holds each pixel's group: after each batch the same vertices are drawn
//   again into it with a variant of the batch shader that keeps its discards (transparent texels, interlacing,
//   the mask test through the same depth test) and writes the group. Fills and CPU uploads take a group of their
//   own; VRAM copies carry the ids along. So the ids follow whatever VRAM holds, double buffering and all.
// - At the shown frame, one pass per layer takes the shown picture where the pixel's group (looked up at the
//   same place in VRAM as the picture) is in that layer, alpha 0 elsewhere: every pixel is in exactly one layer
//   and semi-transparent pixels are opaque in theirs. The layers are copied into one array texture.
// - Only while psxr_layers is on and the game has no 3D: otherwise nothing of this runs.
//
// Not done: MSAA, 24-bit display (all backdrop), the software renderer, texture replacements' own draws.
struct LayerStack
{
  u32 count = 0;          // array layers filled, back to front
  u8 id[8] = {};          // layer id of each (stable, LayerBuckets::Layer)
  float depth[8] = {};    // 0 back .. 1 front
  u32 flags[8] = {};      // RETRO_PSXR_LAYER_* bits
  // Stats since the layers were turned on.
  u32 frames = 0, bucket_changes = 0, settle_changes = 0, groups_live = 0, draws = 0, no_claim = 0;
};

} // namespace PSXRStereo
