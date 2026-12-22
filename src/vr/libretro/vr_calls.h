// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR desktop: the VR calls a core makes, answered by the host, for a dlopen'd libretro core
// (libretro_core.cpp) and for pcsx2-qt's native PS2 (pcsx2-qt/PSXR) alike: libretro's
// GET_VIDEO_VIEWS_STATUS, SET_VIDEO_VIEWS, GET_VR_FRAME_STATE and GET_VR_HEAD_POSE (95-98), and
// PSXR's SET_VARIABLE read-backs, PSXR_SET_VIEW_POSES, PSXR_SET_DEPTH_IMAGE, PSXR_GET_FOVEATION and
// PSXR_GET_WORLD_SCALE (psxr_libretro_vr.h); then the headset's frame from what the core said for it (BuildVrFrame).

#pragma once

#include "libretro_frontend.h"

#include <map>
#include <optional>
#include <mutex>
#include <string>
#include <vector>

namespace PSXR::Libretro {

/// What the VR calls left for the next frame and for the logs.
struct VrSide
{
  unsigned vr_status = 0; ///< GET_VIDEO_VIEWS_STATUS
  Pose pose;              ///< the fixed head without a headset
  unsigned vr_status_calls = 0, vr_frame_state_calls = 0, vr_head_pose_calls = 0, views_calls = 0;
  std::vector<retro_video_view> views;
  unsigned views_flags = 0;
  // host3d: the eyes handed out last (GET_VR_FRAME_STATE), shown with a tracked frame.
  VR::CoreFrame::EyeView handed[2];
  bool handed_valid = false;
  // PSXR_SET_VIEW_POSES: the eyes of the frame presented next (that frame only).
  VR::CoreFrame::EyeView posed[2];
  bool posed_valid = false;
  // host3d: PSXR_SET_DEPTH_IMAGE, for the next presented frame only.
  retro_vulkan_image depth_image = {};
  retro_psxr_depth_image depth = {};
  bool have_depth = false;
  unsigned depth_calls = 0;
  /// Values the core set for its own options with SET_VARIABLE (has_3d, immersive_ok), under the
  /// mutex the caller hands VrEnvironment.
  std::map<std::string, std::string> readback;
  unsigned foveation_calls = 0; ///< PSXR foveation: PSXR_GET_FOVEATION
  float world_scale_logged = 0.0f;
  bool world_scale_near = false; ///< PSXR next-scale: PSXR_GET_WORLD_SCALE's log
  std::optional<float> head_offset_logged; ///< PSXR_GET_HEAD_OFFSET's log
  /// RETRO_ENVIRONMENT_SHUTDOWN: the core asked to stop (a boot that failed after load); the host
  /// ends the run and goes back to the game list.
  bool shutdown_asked = false;
  /// The core's last message to the player (SET_MESSAGE, SET_MESSAGE_EXT): the reason shown when it
  /// stops or fails to load.
  std::string last_message;
};

/// The VR calls: true when `cmd` is one of them (`*result` the answer to the core), false for any
/// other call. `frame`: the core's frame count, for the logs.
bool VrEnvironment(VrSide& v, unsigned cmd, void* data, unsigned frame, VR::Runtime* xr, std::mutex* readback_mutex,
                   bool* result);

/// The headset's frame for a picture the core just presented (the top-left width x height of the
/// image already in `out->color`): its eyes (the views), whether it is tracked and for which eyes,
/// and its depth. Uses up the frame-only parts (view poses, depth).
void BuildVrFrame(VrSide& v, unsigned width, unsigned height, float aspect, VR::Runtime* xr, VR::CoreFrame* out);

} // namespace PSXR::Libretro
