// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR vr-core: copied from worktrees/duckstation src/psxr-libretro/test_host (8ede0a870); becomes psxr-vrhost.
// PSXR: split from src/vr/host/libretro_test_host.cpp

#include "host_run.h"
#include "core_game.h"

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



// The views the core last sent (SET_VIDEO_VIEWS) and, for an eye pair, how far the eyes' halves of `pic` differ.
void LogViews(LibretroCore& core, const Picture& pic, const char* what)
{
  const std::vector<retro_video_view>& views = core.Views();
  std::string list;
  for (const retro_video_view& v : views)
  {
    char one[96];
    std::snprintf(one, sizeof(one), "%s%s %u,%u %ux%u", list.empty() ? "" : "; ",
                  v.eye == RETRO_VIDEO_VIEW_EYE_LEFT ? "L" : v.eye == RETRO_VIDEO_VIEW_EYE_RIGHT ? "R" : "mono", v.x,
                  v.y, v.width, v.height);
    list += one;
  }
  std::string diff;
  if (views.size() == 2 && views[0].eye != views[1].eye && !pic.rgba.empty())
  {
    const retro_video_view& l = views[0].eye == RETRO_VIDEO_VIEW_EYE_LEFT ? views[0] : views[1];
    const retro_video_view& r = views[0].eye == RETRO_VIDEO_VIEW_EYE_LEFT ? views[1] : views[0];
    const unsigned w = std::min({l.width, r.width, pic.w > l.x ? pic.w - l.x : 0u, pic.w > r.x ? pic.w - r.x : 0u});
    const unsigned h = std::min({l.height, r.height, pic.h > l.y ? pic.h - l.y : 0u, pic.h > r.y ? pic.h - r.y : 0u});
    if (w && h)
    {
      const Diff d = Compare(pic, l.x, l.y, pic, r.x, r.y, w, h);
      char one[96];
      std::snprintf(one, sizeof(one), "; left vs right: mean abs diff %.2f, %.1f%% pixels differ", d.mad,
                    d.changed_percent);
      diff = one;
    }
  }
  const Libretro::VRCalls calls = core.Calls();
  Log("views %s: status %u, %zu view(s) [%s], flags %u, set_views calls %u, picture %ux%u%s", what,
      core.ViewsStatus(), views.size(), list.c_str(), core.ViewsFlags(), calls.set_views, pic.w, pic.h, diff.c_str());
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
      LogViews(core, after_save, "after save");
      return;
    }
    want_load = false;
    const bool loaded_ok = Grab(core, &after_load, Path("-after-load.png"));
    LogViews(core, after_load, "after load");
    if (!loaded_ok || !have_save || !have_before)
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
        LogViews(core, before_load, "before load");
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
    if (step.command == "ff") // PSXR audio tests: ctl=F:ff:on|off, Fast Forward as the menu's shortcut sets it
    {
      core.SetFastForward(step.arg == "on");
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

namespace {

// cheat=, poke=, peek=, opt_at= (RunSpec), on the core's thread.
struct RamSteps
{
  const RunSpec& spec;
  std::vector<std::string> codes; // by index, as last set
  bool ok = true;

  uint8_t* At(LibretroCore& core, unsigned frame, const char* what, unsigned address, unsigned* at)
  {
    size_t size = 0;
    uint8_t* ram = core.SystemRam(&size);
    if (!ram)
    {
      Log("frame %u: %s no system RAM from the core", frame, what);
      ok = false;
      return nullptr;
    }
    // An offset into what the core gives; past it, a console address masked to it (KSEG mirrors).
    *at = address < size ? address : ((size & (size - 1)) == 0 ? address & static_cast<unsigned>(size - 1) : address);
    if (*at + 4 > size)
    {
      Log("frame %u: %s %08x is past the core's %zu bytes", frame, what, address, size);
      ok = false;
      return nullptr;
    }
    return ram;
  }

  void Before(LibretroCore& core, unsigned frame)
  {
    for (auto [it, end] = spec.cheats.equal_range(frame); it != end; ++it)
    {
      const std::string& c = it->second;
      bool done;
      if (c == "reset")
      {
        done = core.ResetCheats();
        codes.clear();
        Log("frame %u: cheats reset%s", frame, done ? "" : ": the core has no retro_cheat_reset");
      }
      else if (c.rfind("off:", 0) == 0)
      {
        const unsigned index = static_cast<unsigned>(std::strtoul(c.c_str() + 4, nullptr, 10));
        const std::string code = index < codes.size() ? codes[index] : std::string();
        done = core.SetCheat(index, false, code);
        Log("frame %u: cheat %u off (%s)%s", frame, index, code.c_str(), done ? "" : ": the core has no retro_cheat_set");
      }
      else
      {
        const unsigned index = static_cast<unsigned>(codes.size());
        codes.push_back(c);
        done = core.SetCheat(index, true, c);
        Log("frame %u: cheat %u = %s%s", frame, index, c.c_str(), done ? "" : ": the core has no retro_cheat_set");
      }
      ok &= done;
    }
    for (const RunSpec::RamStep& p : spec.pokes)
    {
      if (p.frame != frame)
        continue;
      unsigned at = 0;
      if (uint8_t* ram = At(core, frame, "POKE", p.address, &at))
      {
        for (int b = 0; b < 4; b++)
          ram[at + b] = static_cast<uint8_t>(p.value >> (8 * b));
        Log("frame %u: POKE %08x = %08x", frame, p.address, p.value);
      }
    }
    for (auto [it, end] = spec.options_at.equal_range(frame); it != end; ++it)
    {
      const bool known = core.SetOption(it->second.first, it->second.second);
      Log("frame %u: option %s = %s (live)%s", frame, it->second.first.c_str(), it->second.second.c_str(),
          known ? "" : ": not one of the core's keys");
      ok &= known;
    }
  }

  void After(LibretroCore& core, unsigned frame)
  {
    for (const RunSpec::RamStep& p : spec.peeks)
    {
      if (p.frame != frame)
        continue;
      unsigned at = 0;
      uint8_t* ram = At(core, frame, "PEEK", p.address, &at);
      if (!ram)
        continue;
      const unsigned v = ram[at] | (ram[at + 1] << 8) | (ram[at + 2] << 16) | (static_cast<unsigned>(ram[at + 3]) << 24);
      if (p.digits == 0)
      {
        Log("frame %u: PEEK %08x = %08x", frame, p.address, v);
        continue;
      }
      const unsigned mask = p.digits <= 4 ? 0xFFFFu : 0xFFFFFFFFu;
      const bool match = (v & mask) == (p.value & mask);
      Log("frame %u: PEEK %08x = %0*x (want %0*x): %s", frame, p.address, p.digits <= 4 ? 4 : 8, v & mask,
          p.digits <= 4 ? 4 : 8, p.value & mask, match ? "ok" : "FAILED");
      ok &= match;
    }
  }
};

} // namespace

bool RunCore(const RunSpec& spec, VR::Runtime* xr, VR::VrShell* shell, const std::string& states_dir)
{
  CtlCheck check;
  RamSteps ram{spec};
  if (spec.png.size() > 4)
    check.prefix = spec.png.substr(0, spec.png.size() - 4) + "-ctl";

  Libretro::RunHooks hooks;
  hooks.before_frame = [&](LibretroCore& core, unsigned frame) {
    ram.Before(core, frame);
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
  };
  hooks.after_frame = [&](LibretroCore& core) {
    const unsigned frame = static_cast<unsigned>(core.Frames());
    ram.After(core, frame - 1); // the frame that just ran, as before_frame numbered it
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
    if (!ram.ok)
      Log("cheat, poke, peek or opt_at steps FAILED");
    return image_ok && ram.ok;
  };

  // The game's wiring (its key, 3D, Diorama, the shell's pad and menu): core_game.h.
  CoreGameOptions options;
  options.run = spec.run;
  options.xr = xr;
  options.shell = shell;
  options.states_dir = states_dir;
  // press= and the controllers write the pad together.
  if (!spec.presses.empty())
    options.pad = [&spec](unsigned frame) {
      Libretro::PadState pad{};
      pad.buttons = static_cast<uint16_t>(PressedMask(spec, frame));
      return pad;
    };
  CoreGame game(std::move(options), hooks);
  LibretroCore& core = game.Core();
  game.Start();
  DriveControl(core, spec, check);
  const bool ok = game.Join();
  // A game that couldn't start (a missing disc) or whose core asked to stop: back to the Games tab
  // with the core's reason, not a black screen.
  if (core.LoadFailed() || core.ShutdownAsked())
  {
    std::string reason = core.EndMessage();
    if (reason.empty() && core.LoadFailed())
      reason = "The game could not start."; // draft
    Log("%s%s%s", core.LoadFailed() ? "the game could not start" : "the core stopped the game",
        reason.empty() ? "" : ": ", reason.c_str());
    if (shell)
      shell->GameEnded(reason);
  }
  return ok;
}

} // namespace PSXR::Host
