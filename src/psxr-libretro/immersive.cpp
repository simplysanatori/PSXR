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
#include "core/settings.h"

#include "common/log.h"

#include "test_host/psxr_libretro_vr.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

Log_SetChannel(PSXRImmersive);

namespace PSXRImmersive {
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
  bool views_sent = false;
  float fov_tan[4] = {}; // left, right, up, down the frame was drawn for (log)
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

void SetOk(retro_environment_t env, bool ok)
{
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
  GTE::SetImmersiveView(GTE::ImmersiveView{}); // now, not at the next swap: the game's own picture at once
  if (s.views_sent && env)
  {
    // No views: the host goes back to its flat screen (until a stereo mode sends its own views).
    retro_video_views views = {};
    env(RETRO_ENVIRONMENT_SET_VIDEO_VIEWS, &views);
    s.views_sent = false;
  }
}

} // namespace

void AppendVariables(std::vector<retro_variable>& vars)
{
  vars.push_back({"psxr_ps1_immersive", "Immersive; disabled|enabled"});
  vars.push_back({"psxr_ps1_immersive_fov", "Immersive Field of View; headset|game"});
  vars.push_back({"psxr_ps1_immersive_scale", "Immersive World Scale (%); 100|25|50|200|400"});
  vars.push_back({"psxr_ps1_cull_fix", "Fix Broken Culling; disabled|enabled"});
  // Read back by the host (the core sets it with RETRO_ENVIRONMENT_SET_VARIABLE); not a setting.
  vars.push_back({"psxr_ps1_immersive_ok", "Immersive Available (read only); false|true"});
}

void ApplyOptions(retro_environment_t env)
{
  const bool was_enabled = s.enabled;
  s.enabled = Is(GetVariable(env, "psxr_ps1_immersive"), "enabled");
  s.fov_headset = !Is(GetVariable(env, "psxr_ps1_immersive_fov"), "game");
  s.cull_fix = Is(GetVariable(env, "psxr_ps1_cull_fix"), "enabled");
  const char* scale = GetVariable(env, "psxr_ps1_immersive_scale");
  s.scale = std::clamp((scale ? static_cast<float>(std::atof(scale)) : 100.0f) / 100.0f, 0.05f, 10.0f);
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
  // screen pixel) is taken to be 1 m away; psxr_ps1_immersive_scale corrects it per game.
  const u16 h = static_cast<u16>(GTE::ReadRegister(58));
  const double units_per_metre = (h ? h : 256) * static_cast<double>(s.scale);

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
    view.trans[i] = static_cast<s64>(std::llround(A[i] * S[i] * t[i] * units_per_metre * 4096.0));
  }

  if (s.fov_headset && g_gpu)
  {
    // The headset's field of view (both eyes averaged: one mono picture for now), over the game's picture size.
    const s32 scale = (g_settings.gpu_renderer == GPURenderer::Software) ? 1 :
                                                                          std::max<s32>(g_settings.gpu_resolution_scale, 1);
    const float w = static_cast<float>(g_gpu->GetDisplayTextureViewWidth() / scale);
    const float hpx = static_cast<float>(g_gpu->GetDisplayTextureViewHeight() / scale);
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
    }
  }
  view.cull_fix = s.cull_fix;

  if (!s.active)
  {
    INFO_LOG("Immersive camera on: {:.0f} units per metre (H {}), camera shape x {:.3f} y {:.3f}, field of view {}",
             units_per_metre, h, s.shape[0], s.shape[1], view.fov ? "headset" : "game");
    GTE::SetImmersiveView(view); // first frame: at once
  }
  else
  {
    GTE::SetPendingImmersiveView(view);
  }
  s.active = true;
}

void AfterFrame(retro_environment_t env, unsigned width, unsigned height)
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
        SetOk(env, true);
    }
    else
    {
      s.good_windows = 0;
      if (++s.bad_windows >= kWindowsToLose)
        SetOk(env, false);
    }
    s.window_frames = 0;
    s.window_vertices = 0;
  }

  if (!s.active || !width || !height)
    return;

  // Tracked: drawn for the head pose the host gave. One picture for both eyes for now (the ps1-3d lane's
  // per-eye drawing takes over the rectangles when the two merge; this keeps only the TRACKED flag).
  retro_video_view v[2] = {};
  for (int e = 0; e < 2; e++)
  {
    v[e].x = 0;
    v[e].y = 0;
    v[e].width = width;
    v[e].height = height;
    v[e].screen = 0;
    v[e].eye = e == 0 ? RETRO_VIDEO_VIEW_EYE_LEFT : RETRO_VIDEO_VIEW_EYE_RIGHT;
    v[e].aspect_ratio = static_cast<float>(width) / static_cast<float>(height);
  }
  retro_video_views views = {};
  views.views = v;
  views.num_views = 2;
  views.flags = RETRO_VIDEO_VIEWS_FLAG_TRACKED;
  views.reference_space = RETRO_VR_REFERENCE_SPACE_LOCAL;
  env(RETRO_ENVIRONMENT_SET_VIDEO_VIEWS, &views);
  s.views_sent = true;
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
  const float scale = s.scale;
  s = State{};
  s.enabled = enabled;
  s.fov_headset = fov;
  s.cull_fix = cull;
  s.scale = scale;
  GTE::TakeRTPSCount();
}

} // namespace PSXRImmersive
