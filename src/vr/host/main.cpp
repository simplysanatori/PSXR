// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR vr-core: copied from worktrees/duckstation src/psxr-libretro/test_host (8ede0a870); becomes psxr-vrhost.
// PSXR: split from src/vr/host/libretro_test_host.cpp

// Headless libretro test host for PSXR. One process, one VkInstance and one VkDevice, several cores in turn, each on
// its own thread. The frontend (shared device, negotiation, teardown order, the core's thread, CoreControl) is
// src/vr/libretro (libretro_frontend.h); this is the command line and the checks (host_run.h).
//
//   psxr_test_host [global options] --run key=value... [--run key=value...]
//     global: --sys DIR --save DIR --validate --probe --keep-loaded --no-restore-signals --api 1.2|1.3|1.4
//     run:    core=PATH game=PATH frames=N png=PATH opt=KEY=VALUE (repeatable)
//             press=FRAME:LEN:btn+btn (repeatable)  mash=FROM:TO:PERIOD:btn+btn (repeatable)
//             vr=off|stereo|hmd  vrtest=PREFIX (pose/stereo experiment at the end, PNGs PREFIX-*.png)
//             state_at=N state=PATH (save a state at frame N) | load_state=PATH (load before frame 0)
//             seconds=S (run for S s of wall time; frames= still caps it) idle_us=N (sleep after a duped frame)
//             pace=1 (real time at the core's fps) shots=N (PNG every N frames)
//             ctl=FRAME:pause|resume|reset|save:PATH|load:PATH|unload|sleep:MS (repeatable, in order): CoreControl
//               from the main thread once the core ran FRAME frames (sleep: the main thread waits). After save and
//               load the first new picture goes to <png>-ctl-after-save/-after-load.png (and -before-load.png),
//               and "ctl check" lines compare them and the frames across a pause.
//   psxr_test_host <core.so> <game> <system dir> <save dir> <frames> <out.png> [--no-serialize]   (old form)
//
// Exit code 0 when every run loaded, presented frames and dumped a non-black frame.
//
// psxr-vrhost (PSXR vr-core): --xr makes the instance and the shared device through the OpenXR runtime
// (src/vr/session.h, XR_KHR_vulkan_enable2) and hands each presented frame to the headset's screen
// (vr/core_frame.h); one --run only. --vr-set KEY=VALUE sets a VR setting (vr/settings_keys.h).
// vr-menu: with --xr the controllers drive the game's pad and the VR menu (vr/shell/vr_shell.h). Test:
// PSXR_TEST_MENU_SWEEP=N opens the menu at XR frame N and writes each page as menu-<page>.png to
// PSXR_TEST_MENU_SWEEP_DIR, else MOCK_XR_DUMP_DIR, else the save dir.

#include "host_run.h"

#include "vr/session.h"
#include "vr/settings_store.h"
#include "vr/shell/vr_shell.h"

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

using PSXR::Host::RunSpec;
using PSXR::Libretro::Log;

PSXR::Libretro::FrontendOptions s_opt;
bool s_xr_wanted = false; // --xr: the OpenXR runtime makes the instance and device; frames go to the headset

// --xr: the VR module's runtime and settings.
std::unique_ptr<PSXR::VR::Runtime> s_xr;
PSXR::VR::MemorySettingsStore s_vr_settings;
std::unique_ptr<PSXR::VR::VrShell> s_shell;

//////////////////////////////////////////////////////////////////////////
// Command line
//////////////////////////////////////////////////////////////////////////

unsigned ButtonMask(const std::string& list)
{
  static const std::map<std::string, unsigned> ids = {
    {"b", RETRO_DEVICE_ID_JOYPAD_B},         {"y", RETRO_DEVICE_ID_JOYPAD_Y},
    {"select", RETRO_DEVICE_ID_JOYPAD_SELECT}, {"start", RETRO_DEVICE_ID_JOYPAD_START},
    {"up", RETRO_DEVICE_ID_JOYPAD_UP},       {"down", RETRO_DEVICE_ID_JOYPAD_DOWN},
    {"left", RETRO_DEVICE_ID_JOYPAD_LEFT},   {"right", RETRO_DEVICE_ID_JOYPAD_RIGHT},
    {"a", RETRO_DEVICE_ID_JOYPAD_A},         {"x", RETRO_DEVICE_ID_JOYPAD_X},
    {"l", RETRO_DEVICE_ID_JOYPAD_L},         {"r", RETRO_DEVICE_ID_JOYPAD_R},
  };
  unsigned mask = 0;
  size_t pos = 0;
  while (pos <= list.size())
  {
    const size_t end = list.find('+', pos);
    const std::string name = list.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    auto it = ids.find(name);
    if (it != ids.end())
      mask |= 1u << it->second;
    else
      Log("unknown button '%s'", name.c_str());
    if (end == std::string::npos)
      break;
    pos = end + 1;
  }
  return mask;
}

std::vector<std::string> Split(const std::string& s, char sep)
{
  std::vector<std::string> out;
  size_t pos = 0;
  while (true)
  {
    const size_t end = s.find(sep, pos);
    out.push_back(s.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
    if (end == std::string::npos)
      break;
    pos = end + 1;
  }
  return out;
}

bool ParseRunArg(RunSpec& spec, const std::string& arg)
{
  const size_t eq = arg.find('=');
  if (eq == std::string::npos)
    return false;
  const std::string key = arg.substr(0, eq);
  const std::string value = arg.substr(eq + 1);
  if (key == "core")
    spec.run.core = value;
  else if (key == "game")
    spec.run.game = value;
  else if (key == "frames")
    spec.run.frames = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
  else if (key == "png")
    spec.png = value;
  else if (key == "vrtest")
    spec.vrtest = value;
  else if (key == "state")
    spec.state = value;
  else if (key == "state_at")
    spec.state_at = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
  else if (key == "load_state")
    spec.run.load_state = value;
  else if (key == "pace")
    spec.run.pace = value == "1";
  else if (key == "seconds")
  {
    spec.run.seconds = std::strtod(value.c_str(), nullptr);
    if (spec.run.seconds > 0.0 && spec.run.frames == 300)
      spec.run.frames = UINT_MAX;
  }
  else if (key == "idle_us")
    spec.run.idle_us = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
  else if (key == "shots")
    spec.shots = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
  else if (key == "opt")
  {
    const size_t eq2 = value.find('=');
    if (eq2 == std::string::npos)
      return false;
    spec.run.options[value.substr(0, eq2)] = value.substr(eq2 + 1);
  }
  else if (key == "press") // FRAME:LEN:buttons
  {
    const auto f = Split(value, ':');
    if (f.size() != 3)
      return false;
    const unsigned from = static_cast<unsigned>(std::stoul(f[0]));
    const unsigned len = static_cast<unsigned>(std::stoul(f[1]));
    spec.presses.push_back({from, from + len - 1, len, len, ButtonMask(f[2])});
  }
  else if (key == "mash") // FROM:TO:PERIOD:buttons, held 4 frames each time
  {
    const auto f = Split(value, ':');
    if (f.size() != 4)
      return false;
    spec.presses.push_back({static_cast<unsigned>(std::stoul(f[0])), static_cast<unsigned>(std::stoul(f[1])),
                            static_cast<unsigned>(std::stoul(f[2])), 4, ButtonMask(f[3])});
  }
  else if (key == "vr")
  {
    const unsigned stereo = RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_STEREO;
    spec.run.vr_status = value == "hmd" ? (stereo | RETRO_VIDEO_VIEWS_STATUS_HMD) : value == "stereo" ? stereo : 0;
  }
  else if (key == "ctl") // FRAME:COMMAND[:ARG]; ARG is the rest (a path may hold ':')
  {
    const size_t c1 = value.find(':');
    if (c1 == std::string::npos)
      return false;
    const size_t c2 = value.find(':', c1 + 1);
    PSXR::Host::CtlStep step;
    step.frame = static_cast<unsigned>(std::strtoul(value.substr(0, c1).c_str(), nullptr, 10));
    step.command = value.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
    if (c2 != std::string::npos)
      step.arg = value.substr(c2 + 1);
    spec.ctl.push_back(step);
  }
  else
    return false;
  return true;
}

} // namespace

int main(int argc, char* argv[])
{
  std::vector<RunSpec> runs;

  if (argc >= 7 && argv[1][0] != '-')
  {
    // Old form: one core, PSXR_TEST_OPTIONS="key=value,key=value".
    RunSpec spec;
    spec.run.core = argv[1];
    spec.run.game = argv[2];
    s_opt.system_dir = argv[3];
    s_opt.save_dir = argv[4];
    spec.run.frames = static_cast<unsigned>(std::strtoul(argv[5], nullptr, 10));
    spec.png = argv[6];
    if (const char* opts = std::getenv("PSXR_TEST_OPTIONS"))
    {
      for (const std::string& kv : Split(opts, ','))
      {
        const size_t eq = kv.find('=');
        if (eq != std::string::npos)
          spec.run.options[kv.substr(0, eq)] = kv.substr(eq + 1);
      }
    }
    runs.push_back(spec);
  }
  else
  {
    for (int i = 1; i < argc; i++)
    {
      const std::string a = argv[i];
      if (a == "--sys" && i + 1 < argc)
        s_opt.system_dir = argv[++i];
      else if (a == "--save" && i + 1 < argc)
        s_opt.save_dir = argv[++i];
      else if (a == "--validate")
        s_opt.validate = true;
      else if (a == "--probe")
        s_opt.probe = true;
      else if (a == "--keep-loaded")
        s_opt.keep_loaded = true;
      else if (a == "--api" && i + 1 < argc)
      {
        const std::string v = argv[++i];
        s_opt.max_api = v == "1.2" ? VK_API_VERSION_1_2 : v == "1.3" ? VK_API_VERSION_1_3 : VK_API_VERSION_1_4;
      }
      else if (a == "--no-restore-signals")
        s_opt.restore_signals = false;
      else if (a == "--xr")
        s_xr_wanted = true;
      else if (a == "--vr-set" && i + 1 < argc)
      {
        if (!s_vr_settings.SetFromText(argv[++i]))
        {
          std::fprintf(stderr, "bad --vr-set: %s\n", argv[i]);
          return 2;
        }
      }
      else if (a == "--run")
        runs.emplace_back();
      else if (!runs.empty() && ParseRunArg(runs.back(), a))
        continue;
      else
      {
        std::fprintf(stderr, "bad argument: %s\n", a.c_str());
        return 2;
      }
    }
  }
  if (runs.empty() || s_opt.system_dir.empty() || s_opt.save_dir.empty())
  {
    std::fprintf(stderr, "usage: %s [--sys DIR --save DIR --validate --probe --keep-loaded --no-restore-signals] "
                         "--run core=... game=... frames=N png=... [opt=k=v] [press=F:L:btns] [mash=A:B:P:btns] "
                         "[vr=off|stereo|hmd] [vrtest=PREFIX] [ctl=F:pause|resume|reset|save:P|load:P|unload|sleep:MS] ...\n"
                         "       --xr [--vr-set KEY=VALUE]: one --run, shown in the headset (OpenXR)\n",
                 argv[0]);
    return 2;
  }

  if (s_xr_wanted)
  {
    if (runs.size() != 1 || s_opt.probe)
    {
      std::fprintf(stderr, "--xr takes one --run and no --probe\n");
      return 2;
    }
    PSXR::VR::RuntimeOptions xo;
    xo.app_name = "psxr-vrhost";
    xo.settings = &s_vr_settings;
    PSXR::VR::ShellOptions so;
    so.settings = &s_vr_settings;
    if (const char* at = std::getenv("PSXR_TEST_MENU_SWEEP"))
    {
      so.sweep_at = std::strtoull(at, nullptr, 10);
      const char* dir = std::getenv("PSXR_TEST_MENU_SWEEP_DIR");
      if (!dir || !*dir)
        dir = std::getenv("MOCK_XR_DUMP_DIR");
      so.sweep_dir = dir && *dir ? dir : s_opt.save_dir;
    }
    s_shell = std::make_unique<PSXR::VR::VrShell>(so);
    xo.hooks = s_shell.get();
    s_xr = std::make_unique<PSXR::VR::Runtime>(xo);
    if (!s_xr->CreateInstance())
      return 1;
  }
  if (!PSXR::Libretro::StartVulkan(s_opt, s_xr.get()))
    return 1;

  unsigned passed = 0;
  std::vector<std::string> results;
  for (const RunSpec& spec : runs)
  {
    const bool ok = PSXR::Host::RunCore(spec, s_xr.get(), s_shell.get(), s_opt.save_dir + "/states");
    passed += ok ? 1 : 0;
    results.push_back(std::string(ok ? "PASS " : "FAIL ") + spec.run.core);
  }

  // The session, then the device and the instance, then the XR instance (libretro_frontend.h).
  PSXR::Libretro::StopVulkan(s_xr);
  s_shell.reset(); // after the session's last frame

  for (const std::string& r : results)
    Log("%s", r.c_str());
  for (auto& [tag, n] : PSXR::Libretro::ValidationErrors())
    Log("validation errors from %s: %u", tag.c_str(), n);
  for (auto& [tag, n] : PSXR::Libretro::ValidationWarnings())
    Log("validation warnings from %s: %u", tag.c_str(), n);
  Log("%u/%zu runs passed", passed, runs.size());
  return passed == runs.size() ? 0 : 1;
}
