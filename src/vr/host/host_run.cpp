// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR vr-core: copied from worktrees/duckstation src/psxr-libretro/test_host (8ede0a870); becomes psxr-vrhost.
// PSXR: split from src/vr/host/libretro_test_host.cpp

#include "host_run.h"

#include "vr/session.h"
#include "vr/stereo/stereo_screen.h"

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

namespace PSXR::Host {

using Libretro::LibretroCore;
using Libretro::Log;
using Libretro::Pose;

namespace {

//////////////////////////////////////////////////////////////////////////
// PNG, pictures
//////////////////////////////////////////////////////////////////////////

void PutBE32(std::vector<uint8_t>& out, uint32_t v)
{
  out.push_back(static_cast<uint8_t>(v >> 24));
  out.push_back(static_cast<uint8_t>(v >> 16));
  out.push_back(static_cast<uint8_t>(v >> 8));
  out.push_back(static_cast<uint8_t>(v));
}

void PutChunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data)
{
  PutBE32(out, static_cast<uint32_t>(data.size()));
  const size_t start = out.size();
  out.insert(out.end(), type, type + 4);
  out.insert(out.end(), data.begin(), data.end());
  PutBE32(out, static_cast<uint32_t>(crc32(0, out.data() + start, static_cast<uInt>(out.size() - start))));
}

bool WritePNG(const std::string& path, const std::vector<uint8_t>& rgba, unsigned w, unsigned h)
{
  std::vector<uint8_t> raw;
  raw.reserve((w * 3 + 1) * h);
  for (unsigned y = 0; y < h; y++)
  {
    raw.push_back(0);
    for (unsigned x = 0; x < w; x++)
    {
      const uint8_t* px = &rgba[(y * w + x) * 4];
      raw.insert(raw.end(), px, px + 3);
    }
  }

  uLongf zsize = compressBound(static_cast<uLong>(raw.size()));
  std::vector<uint8_t> z(zsize);
  if (compress2(z.data(), &zsize, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK)
    return false;
  z.resize(zsize);

  std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  std::vector<uint8_t> ihdr;
  PutBE32(ihdr, w);
  PutBE32(ihdr, h);
  ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
  PutChunk(png, "IHDR", ihdr);
  PutChunk(png, "IDAT", z);
  PutChunk(png, "IEND", {});

  FILE* fp = std::fopen(path.c_str(), "wb");
  if (!fp)
    return false;
  const bool ok = std::fwrite(png.data(), 1, png.size(), fp) == png.size();
  std::fclose(fp);
  return ok;
}

struct Picture
{
  std::vector<uint8_t> rgba;
  unsigned w = 0, h = 0;
  double lit_percent = 0.0;
  double mean = 0.0;
};

bool Grab(Libretro::LibretroCore& core, Picture* pic, const std::string& png)
{
  if (!core.ReadLastImage(&pic->rgba, &pic->w, &pic->h))
  {
    Log("no frame to read back");
    return false;
  }
  size_t lit = 0;
  double sum = 0.0;
  for (size_t i = 0; i < pic->rgba.size(); i += 4)
  {
    const unsigned v = pic->rgba[i] + pic->rgba[i + 1] + pic->rgba[i + 2];
    sum += v;
    lit += (v > 24) ? 1 : 0;
  }
  const size_t pixels = static_cast<size_t>(pic->w) * pic->h;
  pic->lit_percent = 100.0 * lit / pixels;
  pic->mean = sum / (3.0 * pixels);
  Log("frame %ux%u: %.1f%% non-black, mean %.1f", pic->w, pic->h, pic->lit_percent, pic->mean);
  if (!png.empty())
    Log(WritePNG(png, pic->rgba, pic->w, pic->h) ? "wrote %s" : "failed to write %s", png.c_str());
  return true;
}

// Mean absolute difference (0-255) and % of pixels off by more than 8, between two rects.
struct Diff
{
  double mad = 0.0;
  double changed_percent = 0.0;
};
Diff Compare(const Picture& a, unsigned ax, unsigned ay, const Picture& b, unsigned bx, unsigned by, unsigned w,
             unsigned h)
{
  Diff d;
  size_t changed = 0;
  double sum = 0.0;
  for (unsigned y = 0; y < h; y++)
  {
    for (unsigned x = 0; x < w; x++)
    {
      const uint8_t* pa = &a.rgba[((ay + y) * a.w + ax + x) * 4];
      const uint8_t* pb = &b.rgba[((by + y) * b.w + bx + x) * 4];
      int m = 0;
      for (int c = 0; c < 3; c++)
      {
        const int dd = std::abs(int(pa[c]) - int(pb[c]));
        sum += dd;
        m = std::max(m, dd);
      }
      changed += (m > 8) ? 1 : 0;
    }
  }
  const double n = static_cast<double>(w) * h;
  d.mad = sum / (3.0 * n);
  d.changed_percent = 100.0 * changed / n;
  return d;
}



//////////////////////////////////////////////////////////////////////////
// ImmTest (PSXR ps2-immersive lane)
//////////////////////////////////////////////////////////////////////////

// The horizontal (or vertical) shift of b against a that matches best, over a band of the left eye's rectangle:
// mean abs diff (0-255) of the overlap at each shift from -max to +max pixels.
struct Shift
{
  int px = 0;
  double err = 0.0;
};
Shift BestShift(const Picture& a, const Picture& b, unsigned x0, unsigned y0, unsigned w, unsigned h, bool vertical,
                int max)
{
  Shift best{0, 1e30};
  for (int d = -max; d <= max; d++)
  {
    double sum = 0.0;
    size_t n = 0;
    for (unsigned y = y0; y < y0 + h; y += 2)
    {
      for (unsigned x = x0; x < x0 + w; x += 2)
      {
        const int bx = static_cast<int>(x) + (vertical ? 0 : d), by = static_cast<int>(y) + (vertical ? d : 0);
        if (bx < static_cast<int>(x0) || by < static_cast<int>(y0) || bx >= static_cast<int>(x0 + w) ||
            by >= static_cast<int>(y0 + h))
          continue;
        const uint8_t* pa = &a.rgba[(static_cast<size_t>(y) * a.w + x) * 4];
        const uint8_t* pb = &b.rgba[(static_cast<size_t>(by) * b.w + bx) * 4];
        sum += std::abs(int(pa[0]) - int(pb[0])) + std::abs(int(pa[1]) - int(pb[1])) + std::abs(int(pa[2]) - int(pb[2]));
        n++;
      }
    }
    if (n < 1000)
      continue;
    const double e = sum / (3.0 * n);
    if (e < best.err)
      best = {d, e};
  }
  return best;
}

// PS2 Immersive: same game frame (state reloaded), Immersive off, then on with head poses. The 3D view must turn
// with the head, the HUD rectangle (hud=X:Y:W:H, in the left eye's pixels) must not, and pose 0 must be the game's
// own picture.
bool ImmTest(Libretro::LibretroCore& core, const RunSpec& spec)
{
  const std::string& prefix = spec.immtest;
  std::vector<uint8_t> state;
  if (!core.Serialize(&state))
  {
    Log("immtest: serialize failed");
    return false;
  }
  const std::string key = spec.immtest_option.empty() ? "armsx2_immersive" : spec.immtest_option;
  const unsigned hmd = RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_STEREO | RETRO_VIDEO_VIEWS_STATUS_HMD;
  struct Variant
  {
    const char* name;
    bool on;
    Pose pose;
  };
  const Variant variants[] = {
    {"off", false, {}},
    {"pose0", true, {}},
    {"yaw20", true, {20.0f, 0.0f, 0.064f}},
    {"yaw20pitch10", true, {20.0f, 10.0f, 0.064f}},
    {"pitch10", true, {0.0f, 10.0f, 0.064f}},
    {"pose0-again", true, {}},
  };
  std::map<std::string, Picture> pics;
  for (const Variant& v : variants)
  {
    core.SetViewsStatus(hmd);
    core.SetPose(v.pose);
    core.SetOption(key, v.on ? "enabled" : "disabled");
    if (!core.Unserialize(state))
      Log("immtest: unserialize failed before %s", v.name);
    core.RunFrames(spec.immtest_frames);
    Picture& pic = pics[v.name];
    if (!Grab(core, &pic, prefix + "-" + v.name + ".png"))
      return false;
    const std::vector<retro_video_view>& views = core.Views();
    Log("immtest %s: %zu views, flags %u (tracked %s), %s = %s", v.name, views.size(), core.ViewsFlags(),
        (views.size() == 2 && (core.ViewsFlags() & RETRO_VIDEO_VIEWS_FLAG_TRACKED)) ? "yes" : "no",
        (key + "_ok").c_str(), core.ReadBack(key + "_ok").empty() ? "(never set)" : core.ReadBack(key + "_ok").c_str());
  }

  // The left eye's rectangle (the whole frame when the core sends no views or one mono view twice).
  const Picture& ref = pics["pose0"];
  unsigned ex = 0, ey = 0, ew = ref.w, eh = ref.h;
  for (const retro_video_view& v : core.Views())
  {
    if (v.eye == RETRO_VIDEO_VIEW_EYE_LEFT && v.width && v.height && v.x + v.width <= ref.w && v.y + v.height <= ref.h)
    {
      ex = v.x;
      ey = v.y;
      ew = v.width;
      eh = v.height;
    }
  }
  Log("immtest: left eye %u,%u %ux%u of %ux%u", ex, ey, ew, eh, ref.w, ref.h);
  const unsigned* hud = spec.immtest_hud;
  auto compare = [&](const char* a, const char* b) {
    const Picture& pa = pics[a];
    const Picture& pb = pics[b];
    if (pa.w != pb.w || pa.h != pb.h)
    {
      Log("immtest %s vs %s: sizes differ (%ux%u, %ux%u)", a, b, pa.w, pa.h, pb.w, pb.h);
      return;
    }
    const Diff whole = Compare(pa, ex, ey, pb, ex, ey, ew, eh);
    // The 3D view: the middle band (rows 35-65%) for left-right, the middle column band for up-down.
    const Shift hs = BestShift(pa, pb, ex, ey + eh * 35 / 100, ew, eh * 30 / 100, false, static_cast<int>(ew / 3));
    const Shift vs = BestShift(pa, pb, ex + ew * 25 / 100, ey, ew * 50 / 100, eh, true, static_cast<int>(eh / 3));
    std::string hud_text;
    if (hud[2] && hud[3] && hud[0] + hud[2] <= ew && hud[1] + hud[3] <= eh)
    {
      const Diff hd = Compare(pa, ex + hud[0], ey + hud[1], pb, ex + hud[0], ey + hud[1], hud[2], hud[3]);
      char buf[160];
      std::snprintf(buf, sizeof(buf), "; HUD %u,%u %ux%u: mean abs diff %.2f, %.1f%% off by >8", hud[0], hud[1],
                    hud[2], hud[3], hd.mad, hd.changed_percent);
      hud_text = buf;
    }
    Log("immtest %s vs %s: left eye mean abs diff %.2f, %.1f%% off by >8; best shift x %+d px (err %.1f), y %+d px "
        "(err %.1f)%s",
        a, b, whole.mad, whole.changed_percent, hs.px, hs.err, vs.px, vs.err, hud_text.c_str());
  };
  compare("pose0", "pose0-again"); // noise floor
  compare("off", "pose0");         // pose 0 is the game's own picture
  compare("pose0", "yaw20");
  compare("pose0", "yaw20pitch10");
  compare("pose0", "pitch10");
  core.SetOption(key, "disabled");
  core.SetPose({});
  const Libretro::VRCalls calls = core.Calls();
  Log("immtest calls: status %u, set_views %u, frame_state %u, head_pose %u", calls.status, calls.set_views,
      calls.frame_state, calls.head_pose);
  return true;
}

//////////////////////////////////////////////////////////////////////////
// VRTest
//////////////////////////////////////////////////////////////////////////

// The S2 experiment: same game frame (state reloaded), different view settings.
bool VRTest(Libretro::LibretroCore& core, const std::string& prefix)
{
  std::vector<uint8_t> state;
  if (!core.Serialize(&state))
  {
    Log("vrtest: serialize failed");
    return false;
  }

  struct Variant
  {
    const char* name;
    unsigned status;
    Pose pose;
  };
  const unsigned stereo = RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_STEREO;
  const unsigned hmd = stereo | RETRO_VIDEO_VIEWS_STATUS_HMD;
  const unsigned base = core.ViewsStatus();
  const Variant variants[] = {
    {"flat", 0, {}},                       // frontend shows no views: core falls back to its flat frame
    {"base", base, {}},                    // the run's own mode, head forward, 64 mm IPD
    {"ipd0", base, {0.0f, 0.0f, 0.0f}},    // both eyes at one point: halves should match
    {"yaw25", base, {25.0f, 0.0f, 0.064f}}, // head turned 25 degrees left
    {"pitch15", base, {0.0f, 15.0f, 0.064f}},
  };
  (void)stereo;
  (void)hmd;

  std::map<std::string, Picture> pics;
  for (const Variant& v : variants)
  {
    core.SetViewsStatus(v.status);
    core.SetPose(v.pose);
    if (!core.Unserialize(state))
      Log("vrtest: unserialize failed before %s", v.name);
    core.RunFrames(8);
    // With a headset, PPSSPP only applies the head pose (to its canvas) on frames it marks TRACKED, and in a 30 fps
    // game that flag flips every other frame: grab the first tracked one.
    for (int extra = 0; extra < 4 && (v.status & RETRO_VIDEO_VIEWS_STATUS_HMD) &&
                        !(core.ViewsFlags() & RETRO_VIDEO_VIEWS_FLAG_TRACKED);
         extra++)
      core.RunFrames(1);
    Picture& pic = pics[v.name];
    if (!Grab(core, &pic, prefix + "-" + v.name + ".png"))
      return false;

    const std::vector<retro_video_view>& views = core.Views();
    if (views.size() == 2 && views[0].eye != views[1].eye)
    {
      const retro_video_view& l = views[0].eye == RETRO_VIDEO_VIEW_EYE_LEFT ? views[0] : views[1];
      const retro_video_view& r = views[0].eye == RETRO_VIDEO_VIEW_EYE_LEFT ? views[1] : views[0];
      const unsigned w = std::min(l.width, pic.w / 2), h = std::min(l.height, pic.h);
      const Diff d = Compare(pic, l.x, l.y, pic, r.x, r.y, w, h);
      Log("vrtest %s: views L %u,%u R %u,%u %ux%u flags %u; left vs right: mean abs diff %.2f, %.1f%% pixels differ",
          v.name, l.x, l.y, r.x, r.y, l.width, l.height, core.ViewsFlags(), d.mad, d.changed_percent);
    }
    else
    {
      Log("vrtest %s: %zu views (no eye pair), frame %ux%u", v.name, views.size(), pic.w, pic.h);
    }
  }

  // Head pose: same eye of the same game frame, before and after turning the head.
  auto compare_left = [&](const char* a, const char* b) {
    const Picture& pa = pics[a];
    const Picture& pb = pics[b];
    if (pa.w != pb.w || pa.h != pb.h)
    {
      Log("vrtest %s vs %s: sizes differ", a, b);
      return;
    }
    const Diff d = Compare(pa, 0, 0, pb, 0, 0, pa.w / 2, pa.h);
    Log("vrtest left eye %s vs %s: mean abs diff %.2f, %.1f%% pixels differ", a, b, d.mad, d.changed_percent);
  };
  compare_left("base", "yaw25");
  compare_left("base", "pitch15");
  {
    // Reproducibility: the same variant twice must match, or the diffs above are noise.
    core.SetViewsStatus(base);
    core.SetPose({});
    core.Unserialize(state);
    core.RunFrames(8);
    for (int extra = 0; extra < 4 && (base & RETRO_VIDEO_VIEWS_STATUS_HMD) &&
                        !(core.ViewsFlags() & RETRO_VIDEO_VIEWS_FLAG_TRACKED);
         extra++)
      core.RunFrames(1);
    Picture again;
    Grab(core, &again, prefix + "-base-again.png");
    if (again.w == pics["base"].w && again.h == pics["base"].h)
    {
      const Diff d = Compare(pics["base"], 0, 0, again, 0, 0, again.w, again.h);
      Log("vrtest base vs base-again (noise floor): mean abs diff %.2f, %.1f%% pixels differ", d.mad,
          d.changed_percent);
    }
  }
  const Libretro::VRCalls calls = core.Calls();
  Log("vrtest calls: status %u, set_views %u, frame_state %u, head_pose %u", calls.status, calls.set_views,
      calls.frame_state, calls.head_pose);
  return true;
}

//////////////////////////////////////////////////////////////////////////
// Scripted pads, ctl=
//////////////////////////////////////////////////////////////////////////

unsigned PressedMask(const RunSpec& spec, unsigned frame)
{
  unsigned mask = 0;
  for (const Press& p : spec.presses)
  {
    if (frame < p.from || frame > p.to)
      continue;
    if (((frame - p.from) % p.period) < p.len)
      mask |= p.mask;
  }
  return mask;
}

// ctl= checks, on the core's thread (Done and the hooks). The picture after a load must match the one after the
// save, and differ from the one just before the load (else a load that did nothing passes). Each is the 30th new
// picture after its command: PPSSPP and ARMSX2 show a black one right after a load.
constexpr unsigned kPicturesAfter = 30;

struct CtlCheck
{
  std::string prefix; // <png without .png>-ctl; empty: no PNGs

  std::string Path(const char* what) const { return prefix.empty() ? std::string() : prefix + what; }
  bool want_save = false, want_load = false;
  unsigned presented_mark = 0;
  Picture after_save, before_load, after_load;
  bool have_save = false, have_before = false;
  unsigned pause_frame = 0;
  std::chrono::steady_clock::time_point pause_time;

  void Grabbed(LibretroCore& core)
  {
    if (!want_save && !want_load)
      return;
    if (core.FramesPresented() < presented_mark)
      return;
    if (want_save)
    {
      want_save = false;
      have_save = Grab(core, &after_save, Path("-after-save.png"));
      return;
    }
    want_load = false;
    if (!Grab(core, &after_load, Path("-after-load.png")) || !have_save || !have_before)
      return;
    if (after_load.w != after_save.w || after_load.h != after_save.h || before_load.w != after_save.w ||
        before_load.h != after_save.h)
    {
      Log("ctl check: picture sizes differ (after save %ux%u, before load %ux%u, after load %ux%u)", after_save.w,
          after_save.h, before_load.w, before_load.h, after_load.w, after_load.h);
      return;
    }
    const Diff loaded = Compare(after_load, 0, 0, after_save, 0, 0, after_save.w, after_save.h);
    const Diff before = Compare(before_load, 0, 0, after_save, 0, 0, after_save.w, after_save.h);
    Log("ctl check: after load vs after save: mean abs diff %.2f, %.1f%% pixels differ; before load vs after save: "
        "mean abs diff %.2f, %.1f%% pixels differ: %s",
        loaded.mad, loaded.changed_percent, before.mad, before.changed_percent,
        loaded.mad < 1.0 && loaded.mad < before.mad ? "PASS" : "FAIL");
  }

  void Done(LibretroCore& core, const VR::CoreCommandResult& r)
  {
    if (r.command == VR::CoreCommand::Unload)
      Log("ctl: unload done: %s, %s", r.ok ? "ok" : "FAILED", r.detail.c_str());
    if (!r.ok)
    {
      Log("ctl check: command %d FAILED: %s", static_cast<int>(r.command), r.detail.c_str());
      return;
    }
    switch (r.command)
    {
      case VR::CoreCommand::SaveState:
        want_save = true;
        presented_mark = core.FramesPresented() + kPicturesAfter;
        break;
      case VR::CoreCommand::LoadState:
        // The image is still the one from before the load until the next retro_run.
        have_before = Grab(core, &before_load, Path("-before-load.png"));
        want_load = true;
        presented_mark = core.FramesPresented() + kPicturesAfter;
        break;
      case VR::CoreCommand::Pause:
        pause_frame = static_cast<unsigned>(core.Frames());
        pause_time = std::chrono::steady_clock::now();
        break;
      case VR::CoreCommand::Resume:
        Log("ctl check: paused for %.2fs, frames %u at pause, %u at resume: %s",
            std::chrono::duration<double>(std::chrono::steady_clock::now() - pause_time).count(), pause_frame,
            static_cast<unsigned>(core.Frames()), core.Frames() == pause_frame ? "PASS" : "FAIL");
        break;
      default:
        break;
    }
  }
};

// The main thread: each step once the core ran its frame, as a menu would ask from its own thread.
void DriveControl(LibretroCore& core, const RunSpec& spec, CtlCheck& check)
{
  static const std::map<std::string, VR::CoreCommand> commands = {
    {"pause", VR::CoreCommand::Pause}, {"resume", VR::CoreCommand::Resume},   {"reset", VR::CoreCommand::Reset},
    {"save", VR::CoreCommand::SaveState}, {"load", VR::CoreCommand::LoadState}, {"unload", VR::CoreCommand::Unload},
  };
  for (const CtlStep& step : spec.ctl)
  {
    while (core.Frames() < step.frame && !core.ThreadEnded())
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (core.ThreadEnded())
      return;
    if (step.command == "sleep")
    {
      std::this_thread::sleep_for(std::chrono::milliseconds(std::strtoul(step.arg.c_str(), nullptr, 10)));
      continue;
    }
    auto it = commands.find(step.command);
    if (it == commands.end())
    {
      Log("ctl: unknown command '%s'", step.command.c_str());
      continue;
    }
    core.Request(it->second, step.arg,
                 [&core, &check](const VR::CoreCommandResult& r) { check.Done(core, r); });
  }
}

} // namespace

void EndSession(VR::Runtime* xr)
{
  if (!xr)
    return;
  // The session ends cleanly (xrEndSession), so the runtime (and the mock's dumps) have the last picture.
  xr->RequestExit();
  Log("XR session %s", xr->WaitEnded(5000) ? "ended" : "did not end within 5 s");
}

bool RunCore(const RunSpec& spec, VR::Runtime* xr, VR::VrShell* shell, const std::string& states_dir)
{
  CtlCheck check;
  if (spec.png.size() > 4)
    check.prefix = spec.png.substr(0, spec.png.size() - 4) + "-ctl";

  Libretro::RunHooks hooks;
  // One writer of the pad: press= and the controllers (through the shell) together.
  hooks.before_frame = [&](LibretroCore& core, unsigned frame) {
    // PSXR ps2-immersive: pose=FRAME:YAW:PITCH, the head from that frame on (the latest one started).
    for (auto it = spec.poses.rbegin(); it != spec.poses.rend(); ++it)
    {
      if (frame >= it->frame)
      {
        if (frame == it->frame)
          Log("frame %u: head pose yaw %.1f pitch %.1f", frame, it->pose.yaw_deg, it->pose.pitch_deg);
        core.SetPose(it->pose);
        break;
      }
    }
    if (spec.presses.empty() && !shell)
      return;
    Libretro::PadState pad{};
    if (!spec.presses.empty())
      pad.buttons = static_cast<uint16_t>(PressedMask(spec, frame));
    if (shell)
    {
      const VR::ShellPad from = shell->Pad();
      pad.buttons |= static_cast<uint16_t>(from.joypad);
      std::memcpy(pad.analog, from.analog, sizeof(pad.analog));
    }
    core.SetPad(0, pad);
  };
  hooks.after_frame = [&](LibretroCore& core) {
    const unsigned frame = static_cast<unsigned>(core.Frames());
    if (!spec.state.empty() && frame == spec.state_at)
      core.SaveState(spec.state);
    if (spec.shots && frame % spec.shots == 0 && !spec.png.empty())
    {
      Picture shot;
      Grab(core, &shot, spec.png.substr(0, spec.png.size() - 4) + "-" + std::to_string(frame) + ".png");
    }
    check.Grabbed(core);
  };
  // The XR session stays between games: main ends it after the last one (EndSession).
  hooks.finished = [&](LibretroCore& core) {
    bool image_ok = false;
    Picture pic;
    if (Grab(core, &pic, spec.png))
      image_ok = pic.lit_percent > 1.0;
    if (!spec.vrtest.empty())
      image_ok &= VRTest(core, spec.vrtest);
    if (!spec.immtest.empty()) // PSXR ps2-immersive
      image_ok &= ImmTest(core, spec);
    return image_ok;
  };

  // The game's key for per-game settings, states and screenshots: its serial, else its file's name.
  const VR::ShellGame game = VR::GameFor(spec.run.game, states_dir);
  // PSXR vr-stereo: Geometry 3D from the settings into the core's start options, its later changes and the shell's
  // stereo event to the core.
  Libretro::RunOptions run = spec.run;
  std::unique_ptr<VR::StereoScreen> stereo;
  if (xr && xr->Settings())
  {
    stereo = std::make_unique<VR::StereoScreen>(*xr->Settings(), game.key);
    stereo->AddStartOptions(&run.options);
  }
  LibretroCore core(run, hooks);
  if (stereo)
  {
    stereo->Attach([&core](const std::string& k, const std::string& v) { return core.SetOption(k, v); });
    if (shell)
      shell->SetStereoToggle([s = stereo.get()] { Log("stereo event: %s", VR::ToString(s->Toggle())); });
  }
  if (xr)
    xr->SetGame(game.key);
  if (shell)
    shell->SetCore(&core, game);
  core.Start();
  DriveControl(core, spec, check);
  const bool ok = core.Join();
  if (shell)
    shell->SetCore(nullptr, {});
  if (shell)
    shell->SetStereoToggle({});
  if (stereo)
    stereo->Attach({});
  if (xr)
    xr->SetGame({});
  return ok;
}

} // namespace PSXR::Host
