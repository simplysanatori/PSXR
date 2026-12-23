// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// PSXR Immersive for PS1 (ps1-immersive lane). See immersive.h.
//
// The camera move itself is scurest's freecam idea (duckstation-3D-Screenshot, GPL-3.0: Freecam::ApplyToVertex,
// a second camera applied in GTE RTPS after the game's rotation and translation, before the divide), driven here by
// the headset pose instead of sliders. The pose is handed over at the game's buffer swap (Azahar VR's FrameLatch,
// src/core/psxr_frame_latch.h). Azahar's seqlock mailbox is not needed here: libretro gives the pose to the core on
// the emulation thread (GET_VR_FRAME_STATE inside retro_run); the host owns the hand-off from its XR thread.

#include "immersive.h"

#include "core/gpu.h"
#include "core/gte.h"
#include "core/psxr_hud_spacing.h"
#include "core/psxr_stereo.h"
#include "core/settings.h"

#include "common/log.h"

#include "psxr_libretro_world_scale.h" // PSXR next-scale
#include "test_host/psxr_libretro_vr.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

Log_SetChannel(PSXRImmersive);

namespace PSXRImmersive {
static void ApplyPose(const retro_vr_frame_state& fs); // the head pose to the GTE view (below)
namespace {

// psxr_ps1_immersive_ok: a game is 3D when it projects at least this many vertices a frame through the GTE, on
// average over a window. Measured (lane report): Crash Bandicoot's map 2783 a frame, Tekken 3's fight ~1850;
// Valkyrie Profile and Symphony of the Night 0 in every window measured. The BIOS boot logo goes through the GTE
// too (868 a frame for one window with the PSP BIOS; a Sony BIOS shows it for longer), so nothing counts during
// the boot grace (ended early by loading a state).
constexpr u32 kWindowFrames = 60;
constexpr u32 kMin3DVerticesPerFrame = 50;
constexpr u32 kWindowsToGain = 2;   // 2 s of 3D before a game counts as 3D
constexpr u32 kWindowsToLose = 5;   // 5 s of no 3D before a 3D game counts as 2D again (menus, FMVs)
constexpr u32 kBootGraceFrames = 900; // 15 s: the BIOS logo, any BIOS

struct State
{
  // Options
  bool enabled = false;
  bool fov_headset = true;
  bool cull_fix = false;
  float scale = 1.0f; // units per metre multiplier (psxr_ps1_immersive_scale / 100)
  // PSXR next-scale: World Scale, percent (Azahar VR's: bigger is a bigger world, fewer units a metre): the
  // frontend's eased value each frame (PSXR_GET_WORLD_SCALE), else psxr_ps1_world_scale.
  float world_option = 100.0f;
  float world = 100.0f;
  float world_logged = 0.0f; // the log: each 5 % of a change, and where it holds
  bool world_still = false;
  // Camera Pullback, metres (Azahar VR's, immersive.cpp pullback_units): the option's, and where it has eased to.
  float pullback_option = 0.0f;
  float pullback = 0.0f;
  float pullback_logged = 0.0f;
  retro_environment_t env = nullptr; // for the pose at the game's swap (OnGameSwap)

  // Origin of the head pose (captured on enable and on recentre): position and yaw.
  bool have_origin = false;
  float origin_pos[3] = {};
  float origin_yaw = 0.0f;

  // 3D detection
  bool ok = false;
  bool ok_reported = false;
  bool ok_sent = false;
  u32 window_frames = 0;
  u64 window_vertices = 0;
  u32 bad_windows = 0;
  u32 good_windows = 0;
  u32 grace = kBootGraceFrames;

  // What the GTE has
  bool active = false;  // camera on (enabled, ok, headset pose)
  bool gte_ok = false;  // the GTE vertex count says 3D (before the has_3d check)
  float fov_tan[4] = {}; // left, right, up, down the frame was drawn for (log)
  u32 serial = 0;        // last view handed to the GTE
  // The poses and field of view each recent view was drawn for, by serial (the shown picture is a few views
  // behind at most: the GTE takes a new one at the game's buffer swap).
  // A game that doesn't swap takes a new view every 4 VBlanks (FrameLatch) while one is made every frame, so
  // the shown one can be 8 behind: 32 leaves room.
  static constexpr u32 kDrawn = 32;
  struct Drawn
  {
    u32 serial = 0;
    retro_vr_frame_state fs = {};
    float ipd = 0.0f;
    float parallax_px = 0.0f; // native pixels at w = 1 (log)
  } drawn[kDrawn];
  bool have_shape = false;
  float shape[2] = {1.0f, 1.0f}; // the game's camera space: x and y units over z units (GTE::TakeCameraShape)
  u32 frames = 0;
};
State s;

const char* GetVariable(retro_environment_t env, const char* key)
{
  retro_variable var = {key, nullptr};
  if (env && env(RETRO_ENVIRONMENT_GET_VARIABLE, &var))
    return var.value;
  return nullptr;
}

/// "Label; first|...": `first` (the default), then lo to hi in steps without it. retro_variable keeps the pointer.
const char* Range(std::string* out, const char* label, int lo, int hi, int step, int first)
{
  *out = std::string(label) + "; " + std::to_string(first);
  for (int v = lo; v <= hi; v += step)
    if (v != first)
      *out += "|" + std::to_string(v);
  return out->c_str();
}

/// Camera Pullback eases as Azahar VR's does (frame_xr/immersive.cpp pb_tau): 0.14 s out, 0.06 s back towards 0. A
/// frame at a time, so a paused game keeps its picture.
void EasePullback()
{
  const float was = s.pullback;
  if (std::abs(s.pullback_option - s.pullback) < 1e-3f)
    s.pullback = s.pullback_option;
  else
  {
    const float tau = std::abs(s.pullback_option) < std::abs(s.pullback) ? 0.06f : 0.14f;
    s.pullback += (s.pullback_option - s.pullback) * (1.0f - std::exp(-(1.0f / 60.0f) / tau));
  }
  if (s.pullback == s.pullback_option && s.pullback != s.pullback_logged && was == s.pullback)
  {
    INFO_LOG("Immersive Camera Pullback {:.0f} cm", s.pullback * 100.0f);
    s.pullback_logged = s.pullback;
  }
}

bool Is(const char* value, const char* what)
{
  return value && std::strcmp(value, what) == 0;
}

// Quaternion (x, y, z, w) to a row-major rotation matrix.
void QuatToMatrix(const float q[4], double m[3][3])
{
  const double x = q[0], y = q[1], z = q[2], w = q[3];
  m[0][0] = 1 - 2 * (y * y + z * z);
  m[0][1] = 2 * (x * y - z * w);
  m[0][2] = 2 * (x * z + y * w);
  m[1][0] = 2 * (x * y + z * w);
  m[1][1] = 1 - 2 * (x * x + z * z);
  m[1][2] = 2 * (y * z - x * w);
  m[2][0] = 2 * (x * z - y * w);
  m[2][1] = 2 * (y * z + x * w);
  m[2][2] = 1 - 2 * (x * x + y * y);
}

// Yaw of a rotation (about +Y, OpenXR: right-handed, +Y up, -Z forward).
float YawOf(const double m[3][3])
{
  // Forward (-Z) rotated: (-m02, -m12, -m22); yaw = atan2(-fwd.x, -fwd.z).
  return static_cast<float>(std::atan2(m[0][2], m[2][2]));
}

// At the game's buffer swap (or the VBlank fallback), just before the GTE takes the pending view: ask the host for
// the newest pose and make that the pending view, so the frame the game draws next (the one that will be shown)
// uses a pose as fresh as it can be. Called from inside the emulated frame (retro_run, emulation thread).
void OnGameSwap()
{
  static const bool at_swap = [] {
    const char* v = std::getenv("PSXR_IMMERSIVE_POSE_AT_SWAP");
    return !(v && v[0] == '0');
  }();
  if (!at_swap || !s.active || !s.env)
    return;
  retro_vr_frame_state fs = {};
  if (s.env(RETRO_ENVIRONMENT_GET_VR_FRAME_STATE, &fs))
    ApplyPose(fs);
}

void SetOk(retro_environment_t env, bool ok)
{
  // With PGXP on the hardware renderer, Geometry 3D's has_3d (psxr_ps1_has_3d: 15 PGXP polygons with depth a
  // frame) has to agree: a game that only sends flat 2D pieces through the GTE isn't 3D for either. Without PGXP
  // there is no has_3d to ask (it stays false), so the GTE count alone decides.
  if (ok && g_settings.gpu_pgxp_enable && g_settings.gpu_renderer != GPURenderer::Software &&
      !PSXRStereo::GetStatus().has_3d)
  {
    ok = false;
  }
  s.ok = ok;
  if (s.ok_sent && s.ok_reported == ok)
    return;
  retro_variable var = {"psxr_ps1_immersive_ok", ok ? "true" : "false"};
  // RETRO_ENVIRONMENT_SET_VARIABLE (70): the host reads the option back. A host without it just doesn't know.
  env(RETRO_ENVIRONMENT_SET_VARIABLE, &var);
  s.ok_sent = true;
  s.ok_reported = ok;
  INFO_LOG("psxr_ps1_immersive_ok = {}", ok ? "true" : "false");
}

void Deactivate(retro_environment_t env)
{
  if (s.active)
    INFO_LOG("Immersive camera off");
  s.active = false;
  // Now, not at the next swap: the game's own picture at once, and the next presented frame isn't tracked
  // (libretro_core.cpp sends the views).
  GTE::SetImmersiveView(GTE::ImmersiveView{});
}

} // namespace

void AppendVariables(std::vector<retro_variable>& vars)
{
  vars.push_back({"psxr_ps1_immersive", "Immersive; disabled|enabled"});
  vars.push_back({"psxr_ps1_immersive_fov", "Immersive Field of View; headset|game"});
  vars.push_back({"psxr_ps1_immersive_scale", "Immersive World Scale (%); 100|25|50|200|400"});
  // PSXR next-scale: the VR menu's World Scale (Azahar VR's stops); the frontend eases it (PSXR_GET_WORLD_SCALE).
  vars.push_back({"psxr_ps1_world_scale", "Immersive World Scale, VR menu (%); "
                                          "100|10|11|12|14|16|18|20|22|25|28|32|36|40|45|50|56|63|71|80|90|112|125|"
                                          "140|160|180|200|224|250|280|315|355|400"});
  // Azahar VR's Camera Pullback and HUD Spacing, their ranges and steps (the frontend takes the nearest listed).
  static std::string pullback, spacing_x, spacing_y;
  vars.push_back({"psxr_ps1_camera_pullback", Range(&pullback, "Immersive Camera Pullback (cm)", -100, 300, 5, 0)});
  vars.push_back({"psxr_ps1_hud_spacing_x", Range(&spacing_x, "Immersive HUD Spacing, across (%)", 0, 150, 1, 100)});
  vars.push_back(
    {"psxr_ps1_hud_spacing_y", Range(&spacing_y, "Immersive HUD Spacing, up and down (%)", 0, 150, 1, 100)});
  vars.push_back({"psxr_ps1_cull_fix", "Fix Broken Culling; disabled|enabled"});
  // Read back by the host (the core sets it with RETRO_ENVIRONMENT_SET_VARIABLE); not a setting.
  vars.push_back({"psxr_ps1_immersive_ok", "Immersive Available (read only); false|true"});
}

void ApplyOptions(retro_environment_t env)
{
  GTE::SetImmersiveSwapHook(&OnGameSwap);
  const bool was_enabled = s.enabled;
  s.enabled = Is(GetVariable(env, "psxr_ps1_immersive"), "enabled");
  s.fov_headset = !Is(GetVariable(env, "psxr_ps1_immersive_fov"), "game");
  s.cull_fix = Is(GetVariable(env, "psxr_ps1_cull_fix"), "enabled");
  const char* scale = GetVariable(env, "psxr_ps1_immersive_scale");
  s.scale = std::clamp((scale ? static_cast<float>(std::atof(scale)) : 100.0f) / 100.0f, 0.05f, 10.0f);
  const char* world = GetVariable(env, "psxr_ps1_world_scale");
  const float pct = world ? static_cast<float>(std::atof(world)) : 100.0f;
  s.world_option = std::isfinite(pct) && pct > 0.0f ? std::clamp(pct, 10.0f, 400.0f) : 100.0f;
  const char* pullback = GetVariable(env, "psxr_ps1_camera_pullback");
  s.pullback_option = 0.01f * static_cast<float>(std::clamp(pullback ? std::atoi(pullback) : 0, -100, 300));
  static constexpr const char* spacing_keys[2] = {"psxr_ps1_hud_spacing_x", "psxr_ps1_hud_spacing_y"};
  for (int i = 0; i < 2; i++)
  {
    const char* spacing = GetVariable(env, spacing_keys[i]);
    PSXRStereo::GetConfig().hud_spacing[i] =
      std::clamp(spacing ? std::atoi(spacing) : 100, PSXRHudSpacing::kMinSpacing, PSXRHudSpacing::kMaxSpacing);
  }
  if (s.enabled && !was_enabled)
    s.have_origin = false; // recentre on enable
  if (!s.enabled)
    Deactivate(env);
}

void BeforeFrame(retro_environment_t env)
{
  s.frames++;
  GTE::OnImmersiveVBlank();
  if (!s.enabled || !s.ok)
  {
    if (s.active)
      Deactivate(env);
    return;
  }

  retro_vr_frame_state fs = {};
  if (!env(RETRO_ENVIRONMENT_GET_VR_FRAME_STATE, &fs))
  {
    // No headset: nothing to follow.
    if (s.active)
      Deactivate(env);
    return;
  }
  s.env = env;
  // PSXR next-scale: World Scale for this frame (the frontend's eased value, else the option's).
  float world = 0.0f;
  const float was = s.world;
  s.world = env(RETRO_ENVIRONMENT_PSXR_GET_WORLD_SCALE, &world) && std::isfinite(world) && world > 0.0f ?
              std::clamp(world, 10.0f, 400.0f) :
              s.world_option;
  const bool still = std::abs(s.world - was) < 1e-3f;
  if (s.world_logged <= 0.0f || std::abs(s.world / s.world_logged - 1.0f) >= 0.05f ||
      (still && !s.world_still && s.world != s.world_logged))
  {
    INFO_LOG("Immersive World Scale {:.1f}%", s.world);
    s.world_logged = s.world;
  }
  s.world_still = still;
  EasePullback();
  ApplyPose(fs);
}

static void ApplyPose(const retro_vr_frame_state& fs)
{
  // The head: between the eyes, eye 0's orientation (both eyes share it).
  float pos[3];
  for (int i = 0; i < 3; i++)
    pos[i] = 0.5f * (fs.eyes[0].position[i] + fs.eyes[1].position[i]);
  double r[3][3];
  QuatToMatrix(fs.eyes[0].orientation, r);

  if (!s.have_origin || (fs.flags & RETRO_VR_FRAME_RECENTERED))
  {
    std::memcpy(s.origin_pos, pos, sizeof(pos));
    s.origin_yaw = YawOf(r);
    s.have_origin = true;
    INFO_LOG("Immersive origin: {:.3f} {:.3f} {:.3f} m, yaw {:.1f} deg", pos[0], pos[1], pos[2],
             s.origin_yaw * 57.29578f);
  }

  // Relative to the origin: undo the origin's yaw (rotation about +Y by -yaw0).
  const double cy = std::cos(-s.origin_yaw), sy = std::sin(-s.origin_yaw);
  const double ry[3][3] = {{cy, 0, sy}, {0, 1, 0}, {-sy, 0, cy}};
  double rel[3][3];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++)
      rel[i][j] = ry[i][0] * r[0][j] + ry[i][1] * r[1][j] + ry[i][2] * r[2][j];
  const double d[3] = {pos[0] - s.origin_pos[0], pos[1] - s.origin_pos[1], pos[2] - s.origin_pos[2]};
  const double t[3] = {ry[0][0] * d[0] + ry[0][1] * d[1] + ry[0][2] * d[2],
                       ry[1][0] * d[0] + ry[1][1] * d[1] + ry[1][2] * d[2],
                       ry[2][0] * d[0] + ry[2][1] * d[1] + ry[2][2] * d[2]};

  // OpenXR (+Y up, -Z forward) to the PS1 camera (+Y down, +Z forward): S = diag(1, -1, -1).
  static constexpr double S[3] = {1, -1, -1};
  // Units per metre: a guess. The game's projection plane (H units in front of its camera, where one unit is one
  // screen pixel) is taken to be 1 m away; psxr_ps1_immersive_scale corrects it per game. PSXR next-scale: World
  // Scale over it (100 / percent: a bigger world is fewer units a metre), for the head and the eyes alike.
  const u16 h = static_cast<u16>(GTE::ReadRegister(58));
  const double units_per_metre = (h ? h : 256) * static_cast<double>(s.scale) * 100.0 / static_cast<double>(s.world);

  GTE::ImmersiveView view;
  view.camera = true;
  // Head in game camera space: rotation Rps = S rel S, position tps. A vertex v goes to Rps^T (v - tps).
  // The game's camera space is stretched by A = diag(shape x, shape y, 1) (pre-scaled for the display's pixel
  // shape), so the head moves in the square space: M = A Rps^T A^-1, translation A tps.
  const double A[3] = {s.shape[0], s.shape[1], 1.0};
  for (int i = 0; i < 3; i++)
  {
    for (int j = 0; j < 3; j++)
    {
      const double rps_ji = S[j] * S[i] * rel[j][i]; // (Rps^T)[i][j]
      view.rot[i * 3 + j] = static_cast<s32>(std::lround(A[i] * rps_ji / A[j] * 65536.0));
    }
    // Camera Pullback: that far back along the game camera's own axis (the origin's +Z), on top of the head's move.
    const double back = (i == 2) ? static_cast<double>(s.pullback) : 0.0;
    view.trans[i] = static_cast<s64>(std::llround(A[i] * S[i] * (t[i] + back) * units_per_metre * 4096.0));
  }

  // The game's picture size in native (VRAM) pixels, the unit of the GTE's screen coordinates.
  float w = 0.0f, hpx = 0.0f;
  if (g_gpu)
  {
    const s32 scale = (g_settings.gpu_renderer == GPURenderer::Software) ? 1 :
                                                                          std::max<s32>(g_settings.gpu_resolution_scale, 1);
    w = static_cast<float>(g_gpu->GetDisplayTextureViewWidth() / scale);
    hpx = static_cast<float>(g_gpu->GetDisplayTextureViewHeight() / scale);
  }
  // A HUD drawn through the GTE stays by the head's camera and takes HUD Spacing (gte.h). Nearer than the near limit
  // would put it is Geometry 3D's rule for such a piece (gpu_hw.cpp, flat_near), here in the game's camera space: the
  // convergence depth is measured in the pulled back picture.
  const PSXRStereo::Status& status = PSXRStereo::GetStatus();
  view.back = std::llround(static_cast<double>(s.pullback) * units_per_metre * 4096.0);
  for (int i = 0; i < 2; i++)
    view.hud_scale[i] = static_cast<s32>(std::lround(
      PSXRHudSpacing::ScaleForFrame(PSXRStereo::GetConfig().hud_spacing[i], status.hud_menu_weight) * 65536.0f));
  if ((view.back != 0 || view.hud_scale[0] != 65536 || view.hud_scale[1] != 65536) && status.convergence_w > 0.0f)
  {
    const double conv = static_cast<double>(status.convergence_w) * 32768.0 - static_cast<double>(view.back) / 4096.0;
    view.hud_z = static_cast<s32>(std::clamp(conv / (1.0 + PSXRStereo::kNearLimit), 0.0, 32767.0));
    view.hud_half[0] = 0.5f * w;
    view.hud_half[1] = 0.5f * hpx;
  }

  // The field of view the picture is drawn with: the game's own (H over the picture, in the square camera space)
  // unless the headset's is used below.
  float drawn_tan[4] = {};
  if (w > 0.0f && hpx > 0.0f)
  {
    const double hh = h ? h : 256;
    drawn_tan[0] = drawn_tan[1] = static_cast<float>((0.5 * w) / (hh * s.shape[0]));
    drawn_tan[2] = drawn_tan[3] = static_cast<float>((0.5 * hpx) / (hh * s.shape[1]));
  }

  if (s.fov_headset && g_gpu)
  {
    // The headset's field of view (both eyes averaged: both eyes are drawn with one projection), over the game's
    // picture size.
    float tan[4];
    for (int i = 0; i < 4; i++)
      tan[i] = 0.5f * (fs.eyes[0].fov_tan[i] + fs.eyes[1].fov_tan[i]);
    const float half_x = 0.5f * (tan[0] + tan[1]), half_y = 0.5f * (tan[2] + tan[3]);
    if (w > 0.0f && hpx > 0.0f && half_x > 0.05f && half_y > 0.05f)
    {
      // Pixels per unit of x/z in the square space; the GTE gets camera-space x and y, so divide by the shape.
      const float hx = (0.5f * w) / half_x, hy = (0.5f * hpx) / half_y;
      const float cx = 0.5f * (tan[1] - tan[0]), cy_ = 0.5f * (tan[3] - tan[2]); // +x right, +y down
      view.fov = true;
      view.fov_hf[0] = hx / s.shape[0];
      view.fov_hf[1] = hy / s.shape[1];
      view.fov_h[0] = static_cast<u16>(std::clamp(std::lround(view.fov_hf[0]), 1l, 65535l));
      view.fov_h[1] = static_cast<u16>(std::clamp(std::lround(view.fov_hf[1]), 1l, 65535l));
      view.fov_offset_f[0] = -cx * hx;
      view.fov_offset_f[1] = -cy_ * hy;
      view.fov_offset[0] = static_cast<s32>(std::lround(view.fov_offset_f[0] * 65536.0f));
      view.fov_offset[1] = static_cast<s32>(std::lround(view.fov_offset_f[1] * 65536.0f));
      std::memcpy(s.fov_tan, tan, sizeof(tan));
      std::memcpy(drawn_tan, tan, sizeof(tan));
    }
  }
  view.cull_fix = s.cull_fix;

  // Geometry 3D on top (psxr_stereo.h): each eye is this camera moved sideways by half the IPD. In the game's
  // camera space that is d = (IPD / 2) * units_per_metre * shape x units along x (the head's x is the camera's x,
  // stretched like the translation above), and a vertex at camera depth z then lands Px * d / z screen pixels
  // across, where Px is the projection distance in pixels for camera x (the headset's fov_hf[0] or the game's
  // H). PGXP's w is z / 32768 and VRAM NDC is native pixels / 512, so the shift is eye_parallax / w with
  // eye_parallax = Px * d / (32768 * 512); 0 at infinity (no screen plane, the eyes look parallel). With the
  // headset's field of view Px * shape x is the headset's pixels per unit of tangent, so the separation in the
  // picture is the headset's own, at the world scale psxr_ps1_immersive_scale sets. The 3D Depth percentage
  // (psxr_ps1_stereo_separation) is not used: the eyes are where the headset says.
  float ipd = 0.0f;
  for (int i = 0; i < 3; i++)
    ipd += (fs.eyes[1].position[i] - fs.eyes[0].position[i]) * (fs.eyes[1].position[i] - fs.eyes[0].position[i]);
  ipd = std::sqrt(ipd);
  const double px = view.fov ? static_cast<double>(view.fov_hf[0]) : static_cast<double>(h ? h : 256);
  const double parallax_px = 0.5 * ipd * units_per_metre * s.shape[0] * px / 32768.0;
  view.eye_parallax = static_cast<float>(parallax_px / 512.0);

  // What this view is drawn for, kept until its picture is shown (SET_VIEW_POSES).
  if (++s.serial == 0)
    ++s.serial;
  view.serial = s.serial;
  State::Drawn& drawn = s.drawn[view.serial % State::kDrawn];
  drawn.serial = view.serial;
  drawn.fs = fs;
  drawn.fs.flags = fs.flags & ~(RETRO_VR_FRAME_RECENTERED | RETRO_VR_FRAME_TARGET_RESIZED); // others: the host's own
  for (int e = 0; e < 2; e++)
  {
    std::memcpy(drawn.fs.eyes[e].orientation, fs.eyes[0].orientation, sizeof(fs.eyes[0].orientation)); // as drawn
    std::memcpy(drawn.fs.eyes[e].fov_tan, drawn_tan, sizeof(drawn_tan));
  }
  drawn.ipd = ipd;
  drawn.parallax_px = static_cast<float>(parallax_px);

  if (!s.active)
  {
    INFO_LOG("Immersive camera on: {:.0f} units per metre (H {}), camera shape x {:.3f} y {:.3f}, field of view {}, "
             "IPD {:.1f} mm, eye shift {:.3f} px at w 1",
             units_per_metre, h, s.shape[0], s.shape[1], view.fov ? "headset" : "game", ipd * 1000.0f, parallax_px);
    GTE::SetImmersiveView(view); // first frame: at once
  }
  else
  {
    GTE::SetPendingImmersiveView(view);
  }
  s.active = true;
}

void AfterFrame(retro_environment_t env)
{
  // The game's camera shape this frame, for the next pose (smoothed: objects with their own scale move it a bit).
  float shape_x, shape_y;
  if (GTE::TakeCameraShape(&shape_x, &shape_y))
  {
    shape_x = std::clamp(shape_x, 0.25f, 4.0f);
    shape_y = std::clamp(shape_y, 0.25f, 4.0f);
    if (!s.have_shape)
    {
      s.shape[0] = shape_x;
      s.shape[1] = shape_y;
      s.have_shape = true;
    }
    else
    {
      s.shape[0] += 0.1f * (shape_x - s.shape[0]);
      s.shape[1] += 0.1f * (shape_y - s.shape[1]);
    }
  }

  // 3D or 2D: vertices the GTE projected this frame.
  s.window_vertices += GTE::TakeRTPSCount();
  if (s.grace > 0)
  {
    s.grace--;
    s.window_vertices = 0;
    s.window_frames = 0;
    if (!s.ok_sent)
      SetOk(env, false);
  }
  else if (++s.window_frames >= kWindowFrames)
  {
    const u64 per_frame = s.window_vertices / s.window_frames;
    static const bool log_counts = std::getenv("PSXR_IMMERSIVE_LOG") != nullptr;
    if (log_counts)
      INFO_LOG("GTE vertices per frame: {} (frame {})", per_frame, s.frames);
    if (per_frame >= kMin3DVerticesPerFrame)
    {
      s.bad_windows = 0;
      if (++s.good_windows >= kWindowsToGain)
        s.gte_ok = true;
    }
    else
    {
      s.good_windows = 0;
      if (++s.bad_windows >= kWindowsToLose)
        s.gte_ok = false;
    }
    s.window_frames = 0;
    s.window_vertices = 0;
  }
  if (s.grace == 0)
    SetOk(env, s.gte_ok); // every frame: has_3d can change between windows (sent only on a change)

}

bool ShownPoses(retro_vr_frame_state* out, bool stereo)
{
  const u32 serial = GTE::GetShownImmersiveSerial();
  if (serial == 0)
    return false;
  const State::Drawn& d = s.drawn[serial % State::kDrawn];
  if (d.serial != serial)
  {
    static u32 s_missed = 0;
    if ((s_missed++ % 300) == 0)
      WARNING_LOG("Shown view {} is older than the last {} poses: frame not reported as tracked", serial, State::kDrawn);
    return false;
  }
  *out = d.fs;
  if (!stereo)
  {
    // One picture for both eyes, drawn from between them.
    for (int i = 0; i < 3; i++)
    {
      const float mid = 0.5f * (d.fs.eyes[0].position[i] + d.fs.eyes[1].position[i]);
      out->eyes[0].position[i] = out->eyes[1].position[i] = mid;
    }
  }
  static u32 s_logged = 0;
  if (s_logged != serial && (serial % 120) == 1)
  {
    s_logged = serial;
    INFO_LOG("Shown view {}: {}, IPD {:.1f} mm, eye shift {:.3f} px at w 1, fov tan {:.3f} {:.3f} {:.3f} {:.3f}", serial,
             stereo ? "stereo" : "mono", d.ipd * 1000.0f, d.parallax_px, d.fs.eyes[0].fov_tan[0],
             d.fs.eyes[0].fov_tan[1], d.fs.eyes[0].fov_tan[2], d.fs.eyes[0].fov_tan[3]);
  }
  return true;
}

void OnStateLoaded()
{
  // A state is past the BIOS: count from here. What the game draws next decides.
  s.grace = 0;
  s.window_frames = 0;
  s.window_vertices = 0;
  GTE::TakeRTPSCount();
  s.have_shape = false;
  float x, y;
  GTE::TakeCameraShape(&x, &y);
}

void Reset(retro_environment_t env)
{
  Deactivate(env);
  const bool enabled = s.enabled, fov = s.fov_headset, cull = s.cull_fix;
  const float scale = s.scale, pullback = s.pullback_option;
  const u32 serial = s.serial;
  s = State{};
  s.enabled = enabled;
  s.fov_headset = fov;
  s.cull_fix = cull;
  s.scale = scale;
  s.pullback_option = s.pullback = pullback;
  s.serial = serial; // serials stay unique: a picture of an old view is never mistaken for a new one
  GTE::TakeRTPSCount();
}

} // namespace PSXRImmersive
