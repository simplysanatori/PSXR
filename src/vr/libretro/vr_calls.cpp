// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR desktop: the VR calls a core makes (libretro's 95-98 and PSXR's private ones), moved out of
// libretro_core.cpp unchanged so pcsx2-qt's native PS2 answers them with the same code.

#include "vr_calls.h"

#include "vr/foveation/foveation_state.h" // PSXR foveation
#include "vr/stereo/window_parallax.h"
#include "vr/stereo/lens_scale.h"
#include "vr/stereo/world_scale.h"         // PSXR next-scale
#include "vr/mods/mods_bus.h"        // PSXR next-memory: the preload stop's toast
#include "vr/mods/preload_budget.h"  // PSXR next-memory

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace PSXR::Libretro {

void FillFakeFrameState(const VrSide& v, retro_vr_frame_state* fs);

// host3d: the headset's eyes as the XR thread located them last (Runtime::LatestViews), else the fixed test pose;
// kept as what the next tracked frame was drawn for.
void FillFrameState(VrSide& v, VR::Runtime* xr, retro_vr_frame_state* fs)
{
  PSXR::VR::CoreFrame::EyeView eyes[2];
  bool recentred = false;
  if (xr && xr->LatestViews(eyes, &recentred))
  {
    std::memset(fs, 0, sizeof(*fs));
    for (int e = 0; e < 2; e++)
    {
      std::memcpy(fs->eyes[e].position, eyes[e].position, sizeof(eyes[e].position));
      std::memcpy(fs->eyes[e].orientation, eyes[e].orientation, sizeof(eyes[e].orientation));
      std::memcpy(fs->eyes[e].fov_tan, eyes[e].fov_tan, sizeof(eyes[e].fov_tan));
    }
    if (recentred)
      fs->flags |= RETRO_VR_FRAME_RECENTERED;
  }
  else
  {
    FillFakeFrameState(v, fs);
  }
  for (int e = 0; e < 2; e++)
  {
    std::memcpy(v.handed[e].position, fs->eyes[e].position, sizeof(v.handed[e].position));
    std::memcpy(v.handed[e].orientation, fs->eyes[e].orientation, sizeof(v.handed[e].orientation));
    std::memcpy(v.handed[e].fov_tan, fs->eyes[e].fov_tan, sizeof(v.handed[e].fov_tan));
  }
  v.handed_valid = true;
}

void FillFakeFrameState(const VrSide& v, retro_vr_frame_state* fs)
{
  const Pose& p = v.pose;
  const float yaw = p.yaw_deg * 3.14159265f / 180.0f;
  const float pitch = p.pitch_deg * 3.14159265f / 180.0f;
  // q = yaw (about +Y) * pitch (about +X), stored x, y, z, w.
  const float cy = std::cos(yaw * 0.5f), sy = std::sin(yaw * 0.5f);
  const float cp = std::cos(pitch * 0.5f), sp = std::sin(pitch * 0.5f);
  const float q[4] = {cy * sp, sy * cp, -sy * sp, cy * cp};
  // Right vector of the head = yaw rotation applied to +X.
  const float rx = std::cos(yaw), rz = -std::sin(yaw);
  std::memset(fs, 0, sizeof(*fs));
  for (int eye = 0; eye < 2; eye++)
  {
    retro_vr_eye_state& e = fs->eyes[eye];
    const float side = (eye == 0 ? -0.5f : 0.5f) * p.ipd;
    e.position[0] = rx * side;
    e.position[1] = 1.6f;
    e.position[2] = rz * side;
    std::memcpy(e.orientation, q, sizeof(q));
    for (float& t : e.fov_tan)
      t = 1.0f;
  }
}

bool VrEnvironment(VrSide& v, unsigned cmd, void* data, unsigned frame, VR::Runtime* xr, std::mutex* readback_mutex,
                   bool* result)
{
  switch (cmd)
  {
    case RETRO_ENVIRONMENT_SHUTDOWN:
      Log("frame %u: the core asks to shut down%s%s", frame, v.last_message.empty() ? "" : ": ",
          v.last_message.c_str());
      v.shutdown_asked = true;
      *result = true;
      return true;

    case RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION:
      if (data)
        *static_cast<unsigned*>(data) = 1; // SET_MESSAGE_EXT
      *result = true;
      return true;

    case RETRO_ENVIRONMENT_SET_MESSAGE:
    case RETRO_ENVIRONMENT_SET_MESSAGE_EXT:
    {
      const char* msg = !data ? nullptr :
                        cmd == RETRO_ENVIRONMENT_SET_MESSAGE ? static_cast<const retro_message*>(data)->msg :
                                                               static_cast<const retro_message_ext*>(data)->msg;
      if (msg && *msg)
      {
        v.last_message = msg;
        Log("frame %u: the core says: %s", frame, msg);
      }
      *result = true;
      return true;
    }

    case RETRO_ENVIRONMENT_SET_VARIABLE:
    {
      // A core sets one of its own options (PS1/PSP: <prefix>_has_3d, <prefix>_immersive_ok). NULL: supported?
      const auto* var = static_cast<const retro_variable*>(data);
      if (!var)
      {
        *result = true;
        return true;
      }
      if (!var->key || !var->value)
      {
        *result = false;
        return true;
      }
      // Only the read-backs the host reads (<prefix>_has_3d, _known_3d, _immersive_ok, _immersive_3d, _immersive_window, _pad_mode); a core setting
      // its other options this way (PPSSPP's ppsspp_change_mac_address01..12) is answered quietly.
      const std::string key = var->key;
      const auto ends = [&key](const char* tail) {
        const size_t n = std::strlen(tail);
        return key.size() >= n && key.compare(key.size() - n, n, tail) == 0;
      };
      if (!ends("_has_3d") && !ends("_known_3d") && !ends("_immersive_ok") && !ends("_immersive_3d") &&
          !ends("_immersive_window") && !ends("_pad_mode"))
      {
        *result = true;
        return true;
      }
      std::lock_guard lock(*readback_mutex);
      auto& old = v.readback[var->key];
      if (old != var->value)
        Log("frame %u: the core sets %s = %s", frame, var->key, var->value);
      old = var->value;
      *result = true;
      return true;
    }

    case RETRO_ENVIRONMENT_PSXR_PRELOAD_CHECK:
    {
      // PSXR next-memory: Azahar's preload stop for a core's own preload (the PS1 core): the room the
      // system and the scope still have (preload_budget.h ShouldStop, the Preload question's reserve)
      namespace PB = PSXR::VR::Mods::PreloadBudget;
      auto* c = static_cast<retro_psxr_preload_check*>(data);
      *result = true;
      if (!c)
        return true;
      if (c->stopped)
      {
        Log("frame %u: the core's texture preload stopped at %u of %u textures (%llu MiB): told the player \"%s\"",
            frame, c->loaded, c->total, static_cast<unsigned long long>(c->bytes >> 20), PB::kStoppedToast);
        PSXR::VR::Mods::TheBus().Toast(PB::kStoppedToast, true);
        return true;
      }
      const PB::Room room = PB::ReadRoom();
      c->stop = PB::ShouldStop(room, PB::ReserveFromEnv());
      if (c->stop)
        Log("frame %u: memory low during the core's texture preload (%u of %u, %llu MiB; cgroup %llu of %llu MiB used, "
            "MemAvailable %lld MiB): stop",
            frame, c->loaded, c->total, static_cast<unsigned long long>(c->bytes >> 20),
            static_cast<unsigned long long>(room.cgroup_used >> 20),
            static_cast<unsigned long long>(room.cgroup_limit >> 20), static_cast<long long>(room.available >> 20));
      return true;
    }

    case RETRO_ENVIRONMENT_PSXR_GET_FOVEATION:
    {
      // PSXR foveation: false only where the shared device has no shading rate attachment (the core sets nothing up).
      auto* out = static_cast<retro_psxr_foveation*>(data);
      if (!PSXR::VR::Foveation::DeviceCanFoveate())
      {
        *result = false;
        return true;
      }
      if (!out || out->version < 1)
      {
        *result = true;
        return true;
      }
      PSXR::VR::Foveation::Answer a = PSXR::VR::Foveation::Latest();
      if (a.serial == 0) // no headset frame yet (or no headset): the test switch, fixed in the middle
      {
        a.params = PSXR::VR::Foveation::EffectiveParams(0, true, 40, 70, 2, 4);
        // A test: PSXR_FOVEATION_CENTRE=U,V puts both eyes' centre there (a gaze without a headset).
        if (const char* c = std::getenv("PSXR_FOVEATION_CENTRE"); c && std::sscanf(c, "%f,%f", &a.u[0], &a.v[0]) == 2)
        {
          a.u[1] = a.u[0];
          a.v[1] = a.v[0];
          a.gaze = true;
        }
      }
      const PSXR::VR::Foveation::Params& p = a.params;
      out->version = 1;
      out->level = static_cast<unsigned>(std::max(p.level, 0));
      out->inner_radius = static_cast<float>(p.inner_pct) * 0.01f;
      out->middle_radius = std::max(out->inner_radius, static_cast<float>(p.middle_pct) * 0.01f);
      out->middle_rate = PSXR::VR::Foveation::RateByte(p.middle_rate);
      out->outer_rate = PSXR::VR::Foveation::RateByte(p.outer_rate);
      for (int e = 0; e < 2; e++)
      {
        out->eye[e].u = a.u[e];
        out->eye[e].v = a.v[e];
      }
      out->flags = a.gaze ? RETRO_PSXR_FOVEATION_GAZE : 0u;
      out->serial = a.serial;
      if (v.foveation_calls++ == 0)
        Log("frame %u: PSXR_GET_FOVEATION: level %u, rings %.2f/%.2f, rates %u/%u", frame, out->level,
            out->inner_radius, out->middle_radius, out->middle_rate, out->outer_rate);
      *result = true;
      return true;
    }

    case RETRO_ENVIRONMENT_PSXR_GET_WORLD_SCALE:
    {
      // PSXR next-scale: World Scale as the XR thread eased it this frame (vr/stereo/world_scale.h).
      auto* out = static_cast<float*>(data);
      const float now = PSXR::VR::WorldScale::Now();
      *result = out && now > 0.0f;
      if (*result)
      {
        *out = now;
        // The first value, each 5 % of a change on the way, and where it settles (within 0.005 of
        // the target, which prints as the target): the ease in the log.
        const bool near = std::abs(now - PSXR::VR::WorldScale::Target()) < 0.005f;
        const bool settled = near && !v.world_scale_near;
        v.world_scale_near = near;
        if (v.world_scale_logged <= 0.0f || settled || std::abs(now / v.world_scale_logged - 1.0f) >= 0.05f)
        {
          Log("frame %u: PSXR_GET_WORLD_SCALE: %.2f%%%s", frame, now, settled ? " (settled)" : "");
          v.world_scale_logged = now;
        }
      }
      return true;
    }

    case RETRO_ENVIRONMENT_PSXR_GET_LENS_SCALE:
    {
      auto* out = static_cast<float*>(data);
      *result = out && PSXR::VR::LensScale::Now(out);
      return true;
    }

    case RETRO_ENVIRONMENT_PSXR_GET_HEAD_OFFSET:
    {
      auto* out = static_cast<float*>(data);
      *result = out != nullptr;
      if (out)
      {
        *out = PSXR::VR::WindowParallax::Now();
        // The first one, and each quarter of an eye's shift the head moved.
        if (!v.head_offset_logged || std::abs(*out - *v.head_offset_logged) >= 0.25f)
        {
          Log("frame %u: PSXR_GET_HEAD_OFFSET: %.2f", frame, *out);
          v.head_offset_logged = *out;
        }
      }
      return true;
    }

    case RETRO_ENVIRONMENT_PSXR_SET_VIEW_POSES:
    {
      // The eyes the next presented tracked frame was drawn for (PSP); without it, the last GET_VR_FRAME_STATE's.
      const auto* fs = static_cast<const retro_vr_frame_state*>(data);
      if (!fs)
      {
        *result = true;
        return true;
      }
      for (int e = 0; e < 2; e++)
      {
        std::memcpy(v.posed[e].position, fs->eyes[e].position, sizeof(v.posed[e].position));
        std::memcpy(v.posed[e].orientation, fs->eyes[e].orientation, sizeof(v.posed[e].orientation));
        std::memcpy(v.posed[e].fov_tan, fs->eyes[e].fov_tan, sizeof(v.posed[e].fov_tan));
      }
      v.posed_valid = true;
      *result = true;
      return true;
    }

    case RETRO_ENVIRONMENT_PSXR_SET_DEPTH_IMAGE:
    {
      // Kept for the frame the core presents next (VideoRefresh), then dropped. Always taken: a false would stop
      // the core sending it for the whole session.
      const auto* d = static_cast<const retro_psxr_depth_image*>(data);
      if (!d)
      {
        *result = true;
        return true;
      }
      if (d->version < 1 || !d->image)
      {
        v.have_depth = false;
        *result = true;
      return true;
      }
      v.depth = *d;
      v.depth_image = *d->image;
      v.depth.image = &v.depth_image;
      v.have_depth = true;
      if (v.depth_calls++ == 0)
        Log("frame %u: first depth image, format %d layout %d, flags %u, near %g far %g", frame,
            static_cast<int>(v.depth_image.create_info.format),
            static_cast<int>(v.depth_image.image_layout), d->flags, d->near_z, d->far_z);
      *result = true;
      return true;
    }

    // Calls 95-98.
    case RETRO_ENVIRONMENT_GET_VIDEO_VIEWS_STATUS:
      v.vr_status_calls++;
      *static_cast<unsigned*>(data) = v.vr_status;
      *result = true;
      return true;

    case RETRO_ENVIRONMENT_SET_VIDEO_VIEWS:
    {
      v.views_calls++;
      const auto* in = static_cast<const retro_video_views*>(data);
      std::vector<retro_video_view> views(in->views, in->views + in->num_views);
      const bool changed = views.size() != v.views.size() || in->flags != v.views_flags ||
                           !std::equal(views.begin(), views.end(), v.views.begin(), [](auto& a, auto& b) {
                             return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height &&
                                    a.eye == b.eye && a.screen == b.screen;
                           });
      if (changed)
      {
        std::string desc;
        for (const auto& vw : views)
        {
          char buf[96];
          std::snprintf(buf, sizeof(buf), " [screen %u eye %u %u,%u %ux%u]", vw.screen, vw.eye, vw.x, vw.y, vw.width,
                        vw.height);
          desc += buf;
        }
        Log("frame %u: SET_VIDEO_VIEWS %u views, flags %u%s", frame, in->num_views, in->flags, desc.c_str());
      }
      v.views = std::move(views);
      v.views_flags = in->flags;
      auto* out = const_cast<retro_video_views*>(in);
      if (v.vr_status & RETRO_VIDEO_VIEWS_STATUS_HMD)
      {
        // PSXR display: the runtime's recommended eye (SteamVR's Render Resolution), within the
        // GPU's image limit (eye_size.h); 1440 before a session.
        const VR::EyeSize eye = xr ? xr->RecommendedEye() : VR::EyeFor(0, 0, 0, 0);
        out->recommended_view_width = eye.width;
        out->recommended_view_height = eye.height;
      }
      else
      {
        out->recommended_view_width = out->recommended_view_height = 0;
      }
      *result = true;
      return true;
    }

    case RETRO_ENVIRONMENT_GET_VR_FRAME_STATE:
      v.vr_frame_state_calls++;
      if (!(v.vr_status & RETRO_VIDEO_VIEWS_STATUS_HMD))
      {
        *result = false;
        return true;
      }
      FillFrameState(v, xr, static_cast<retro_vr_frame_state*>(data));
      *result = true;
      return true;


    case RETRO_ENVIRONMENT_GET_VR_HEAD_POSE:
      // libretro.h defines no payload type for 98; log that a core asked and answer nothing.
      v.vr_head_pose_calls++;
      *result = false;
      return true;

    default:
      return false;
  }
}

void BuildVrFrame(VrSide& v, unsigned width, unsigned height, float aspect, VR::Runtime* xr, VR::CoreFrame* out)
{
  VR::CoreFrame& f = *out;
  f.eye_rect[0] = {0, 0, width, height};
  const retro_video_view* eyes[2] = {};
  for (const retro_video_view& view : v.views)
  {
    // RETRO_VIDEO_VIEW_EYE_LEFT 1, _RIGHT 2 (0: no eye, a flat view).
    const unsigned e = view.eye - RETRO_VIDEO_VIEW_EYE_LEFT;
    if (view.screen == 0 && (view.eye == RETRO_VIDEO_VIEW_EYE_LEFT || view.eye == RETRO_VIDEO_VIEW_EYE_RIGHT) && !eyes[e])
      eyes[e] = &view;
  }
  if (eyes[0] && eyes[1])
  {
    for (int e = 0; e < 2; e++)
      f.eye_rect[e] = {static_cast<int32_t>(eyes[e]->x), static_cast<int32_t>(eyes[e]->y), eyes[e]->width,
                       eyes[e]->height};
    f.stereo = true;
    f.tracked = (v.views_flags & RETRO_VIDEO_VIEWS_FLAG_TRACKED) != 0;
    // The core's aspect is the whole frame's (PPSSPP's two halves side by side: 32:9); the screen shows one eye.
    if (width && height && eyes[0]->width && eyes[0]->height)
      f.aspect = aspect * (static_cast<float>(eyes[0]->width) / width) * (static_cast<float>(height) / eyes[0]->height);
    // The image holds both eyes: its extent covers both rectangles.
    for (int e = 0; e < 2; e++)
    {
      f.color.width = std::max<uint32_t>(f.color.width, f.eye_rect[e].x + f.eye_rect[e].width);
      f.color.height = std::max<uint32_t>(f.color.height, f.eye_rect[e].y + f.eye_rect[e].height);
    }
  }
  // host3d test fixture: PSXR_TEST_TRACKED=1 takes every frame as drawn for the eyes the XR thread located last
  // (a fake tracked core frame: the projection layer path without an Immersive core).
  static const bool test_tracked = std::getenv("PSXR_TEST_TRACKED") != nullptr;
  if (test_tracked && xr)
  {
    PSXR::VR::CoreFrame::EyeView eyes[2];
    if (xr->LatestViews(eyes, nullptr))
    {
      f.tracked = true;
      v.posed[0] = eyes[0];
      v.posed[1] = eyes[1];
      v.posed_valid = true;
    }
  }
  // host3d: a tracked frame (drawn for the eyes handed out) of one view is shown to both eyes.
  if (!f.stereo && (v.views_flags & RETRO_VIDEO_VIEWS_FLAG_TRACKED) && !v.views.empty())
  {
    const retro_video_view& view = v.views[0];
    f.eye_rect[0] = {static_cast<int32_t>(view.x), static_cast<int32_t>(view.y), view.width, view.height};
    f.tracked = true;
  }
  if (f.tracked && (v.posed_valid || v.handed_valid))
  {
    const PSXR::VR::CoreFrame::EyeView* src = v.posed_valid ? v.posed : v.handed;
    f.view[0] = src[0];
    f.view[1] = src[1];
    f.view_valid = true;
  }
  v.posed_valid = false;
  // host3d: the depth the core handed over for this frame (PSXR_SET_DEPTH_IMAGE), this frame only.
  if (v.have_depth)
  {
    const retro_vulkan_image& d = v.depth_image;
    f.depth.image = d.create_info.image;
    f.depth.view = d.image_view;
    f.depth.format = d.create_info.format;
    f.depth.layout = d.image_layout;
    f.depth.layer = d.create_info.subresourceRange.baseArrayLayer;
    f.depth.width = f.color.width;
    f.depth.height = f.color.height;
    f.depth_near = v.depth.near_z;
    f.depth_far = v.depth.far_z;
    f.depth_reversed = (v.depth.flags & RETRO_PSXR_DEPTH_REVERSED) != 0;
    f.depth_linear = (v.depth.flags & RETRO_PSXR_DEPTH_LINEAR) != 0;
    v.have_depth = false;
  }
}

} // namespace PSXR::Libretro
