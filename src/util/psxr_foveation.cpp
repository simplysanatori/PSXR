// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

#include "psxr_foveation.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace PSXRFoveation {
namespace {
// Pictures kept: a game double buffers (two places in VRAM), a few triple buffer.
constexpr u32 MAX_PICTURES = 3;

struct State
{
  bool frontend_can = false;
  bool device_ready = false;
  bool coarse_with_depth_writes = false;
  bool coarse_with_interlock = false;
  Frame frame;
  u32 target_width = 0, target_height = 0;
  std::array<Rect, MAX_PICTURES> pictures = {}; // most recent first
  u32 num_pictures = 0;
  u32 pictures_serial = 0; // changes with the set
  float eye_shift[2] = {};
};
State s_state;
} // namespace

void SetFrontendCan(bool can)
{
  s_state.frontend_can = can;
}

bool FrontendCan()
{
  return s_state.frontend_can;
}

void SetDeviceReady(bool ready, bool coarse_with_depth_writes, bool coarse_with_interlock)
{
  s_state.device_ready = ready;
  s_state.coarse_with_depth_writes = coarse_with_depth_writes;
  s_state.coarse_with_interlock = coarse_with_interlock;
}

bool DeviceReady()
{
  return s_state.frontend_can && s_state.device_ready;
}

bool PipelineMayCoarsen(bool reads_target, bool writes_depth, bool interlock)
{
  if (!DeviceReady() || reads_target)
    return false;
  if (writes_depth && !s_state.coarse_with_depth_writes)
    return false;
  if (interlock && !s_state.coarse_with_interlock)
    return false;
  return true;
}

void SetFrame(const Frame& frame)
{
  s_state.frame = frame;
}

const Frame& GetFrame()
{
  return s_state.frame;
}

bool Active()
{
  return DeviceReady() && s_state.frame.level > 0;
}

void NotePicture(u32 target_width, u32 target_height, const Rect& picture)
{
  if (picture.w <= 0.0f || picture.h <= 0.0f)
    return;
  State& s = s_state;
  if (target_width != s.target_width || target_height != s.target_height)
  {
    s.target_width = target_width;
    s.target_height = target_height;
    s.num_pictures = 0;
    s.pictures_serial++;
  }
  // Already known: moved to the front, and the set (so the rate image) is the same.
  for (u32 i = 0; i < s.num_pictures; i++)
  {
    if (s.pictures[i] == picture)
    {
      std::rotate(s.pictures.begin(), s.pictures.begin() + i, s.pictures.begin() + i + 1);
      return;
    }
  }
  // A new one: in front, the oldest goes.
  s.num_pictures = std::min(s.num_pictures + 1, MAX_PICTURES);
  std::rotate(s.pictures.begin(), s.pictures.begin() + (s.num_pictures - 1), s.pictures.begin() + s.num_pictures);
  s.pictures[0] = picture;
  s.pictures_serial++;
}

void ForgetPictures()
{
  s_state.num_pictures = 0;
  s_state.target_width = s_state.target_height = 0;
  s_state.pictures_serial++;
}

void SetEyeShift(float left_x, float right_x)
{
  s_state.eye_shift[0] = left_x;
  s_state.eye_shift[1] = right_x;
}

u8 RateForDistance(const Frame& f, float d)
{
  if (f.level == 0)
    return 0;
  const float middle = std::max(f.inner, f.middle);
  if (d <= f.inner)
    return 0;
  if (d <= middle)
    return f.middle_rate;
  return f.outer_rate;
}

u64 InputsKey(const Frame& f, int eye, u32 width, u32 height)
{
  // FNV-1a over everything MakeRateImage reads for this eye. The picture set goes in by its serial: it is
  // reordered (not changed) every flip.
  u64 h = 1469598103934665603ull;
  const auto mix = [&h](const void* p, size_t n) {
    const u8* b = static_cast<const u8*>(p);
    for (size_t i = 0; i < n; i++)
      h = (h ^ b[i]) * 1099511628211ull;
  };
  mix(&f.level, sizeof(f.level));
  mix(&f.inner, sizeof(f.inner));
  mix(&f.middle, sizeof(f.middle));
  mix(&f.middle_rate, 1);
  mix(&f.outer_rate, 1);
  mix(&f.u[eye], sizeof(float));
  mix(&f.v[eye], sizeof(float));
  mix(&s_state.pictures_serial, sizeof(u32));
  mix(&s_state.eye_shift[eye], sizeof(float));
  mix(&eye, sizeof(eye));
  mix(&width, sizeof(width));
  mix(&height, sizeof(height));
  return h | 1;
}

void MakeRateImage(const Frame& f, int eye, u32 width, u32 height, u32 texel, std::vector<u8>* out)
{
  const State& s = s_state;
  const u32 w = (width + texel - 1) / texel;
  const u32 h = (height + texel - 1) / texel;
  out->assign(static_cast<size_t>(w) * h, 0);
  if (f.level == 0 || s.num_pictures == 0 || width != s.target_width || height != s.target_height)
    return;

  const float cu = f.u[eye], cv = f.v[eye];
  const float shift = s.eye_shift[eye];
  const float t = static_cast<float>(texel);
  for (u32 y = 0; y < h; y++)
  {
    const float py = (static_cast<float>(y) + 0.5f) * t;
    for (u32 x = 0; x < w; x++)
    {
      const float px = (static_cast<float>(x) + 0.5f) * t;
      float dist = 1e9f;
      for (u32 i = 0; i < s.num_pictures; i++)
      {
        const Rect& r = s.pictures[i];
        const float dx = ((px - r.x - shift) / r.w - cu) * 2.0f;
        const float dy = ((py - r.y) / r.h - cv) * 2.0f;
        dist = std::min(dist, std::sqrt(dx * dx + dy * dy));
      }
      (*out)[static_cast<size_t>(y) * w + x] = RateForDistance(f, dist);
    }
  }
}

} // namespace PSXRFoveation
