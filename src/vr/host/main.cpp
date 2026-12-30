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
//             pace=1 (real time at the core's fps) pace_fps=HZ (pace at HZ: 50 for PAL timing) shots=N (PNG every N frames)
//             cheat=FRAME:CODE|reset|off:INDEX  poke=FRAME:ADDR:VALUE32  peek=FRAME:ADDR[:VALUE]  opt_at=FRAME:key=value
//               (host_run.h RunSpec: cheats, system RAM, live option changes)
//             ctl=FRAME:pause|resume|reset|save:PATH|load:PATH|unload|sleep:MS|ff:on|off (repeatable, in order): CoreControl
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
// shell: with --xr every --run plays in turn in one XR session, and Play on the Games tab starts a game after the
// one running (or after the runs):
//   --config FILE: the VR settings kept in FILE (an INI) between runs; give it before --vr-set and --games
//   --games DIR (repeatable): a folder the Games tab lists, with all below it (GameList/RecursivePaths)
//   --core ps1|ps2|psp=PATH: the core a console's games start with
//   --play-frames N: frames= of a game the menu starts (default: until it is closed)
//   --play-png PREFIX: its last picture as PREFIX-<n>.png
//   --idle S: after the last game, wait S seconds for the menu to start another (default 0)
//   --no-audio: no sound (PSXR audio: an --xr run plays the cores' sound through vr/audio)
//   --again-after-stop N: when the runtime stops the session, start again, at most N times (the APK's restart)
// Screenshots go to <save dir>/screenshots.

#include "host_run.h"

#include "vr/achievements/achievements.h"
#include "vr/covers/cover_feed.h"
#include "vr/online/key_files.h"
#include "vr/online/online_http.h"
#include "vr/online/romm_session.h"
#include "vr/mods/chd_disc.h"
#include "vr/mods/mods_service.h" // PSXR mods
#include "vr/audio/audio_output.h" // PSXR audio
#include "vr/framegen/dll_files.h" // PSXR frame gen
#include "vr/post/shader_files.h"
#include "vr/session.h"
#include "vr/settings_store.h"
#include "vr/settings_keys.h"
#include "vr/shell/game_scan.h"
#include "vr/shell/vr_shell.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

#ifdef __ANDROID__
void PsxrAndroidContext(void** vm, void** activity); // PSXR android: android_main.cpp
#endif

namespace {

using PSXR::Host::RunSpec;
using PSXR::Libretro::Log;

PSXR::Libretro::FrontendOptions s_opt;
bool s_xr_wanted = false; // --xr: the OpenXR runtime makes the instance and device; frames go to the headset
bool s_audio_wanted = true; // PSXR audio: --no-audio keeps an --xr run silent
bool s_session_stopped = false;  // the last run ended because the XR session did
unsigned s_again_after_stop = 0; // --again-after-stop N
std::unique_ptr<PSXR::VR::Audio::Output> s_audio;

// --xr: the VR module's runtime and settings.
std::unique_ptr<PSXR::VR::Runtime> s_xr;
PSXR::VR::IniFileSettingsStore s_vr_settings; // memory only, unless --config names its file
std::unique_ptr<PSXR::VR::VrShell> s_shell;

// Games the menu started (Play), for the main thread.
std::map<std::string, std::string> s_cores; // "PS1" -> core path
unsigned s_play_frames = UINT_MAX;
std::string s_play_png;
double s_idle_seconds = 0.0;
std::mutex s_play_mutex;
std::condition_variable s_play_cv;
std::deque<std::pair<std::string, std::string>> s_play; // path, console

std::string Upper(std::string s)
{
  for (char& c : s)
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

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
  else if (key == "pose") // PSXR ps2-immersive: FRAME:YAW:PITCH
  {
    const auto f = Split(value, ':');
    if (f.size() != 3)
      return false;
    PSXR::Host::RunSpec::PoseStep step;
    step.frame = static_cast<unsigned>(std::strtoul(f[0].c_str(), nullptr, 10));
    step.pose.yaw_deg = std::strtof(f[1].c_str(), nullptr);
    step.pose.pitch_deg = std::strtof(f[2].c_str(), nullptr);
    spec.poses.push_back(step);
    std::sort(spec.poses.begin(), spec.poses.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
  }
  else if (key == "state")
    spec.state = value;
  else if (key == "state_at")
    spec.state_at = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
  else if (key == "load_state")
    spec.run.load_state = value;
  else if (key == "pace")
    spec.run.pace = value == "1";
  else if (key == "pace_fps") // PSXR frame gen, tests: pace=1 at this rate (50: PAL timing)
    spec.run.pace_fps = std::strtod(value.c_str(), nullptr);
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
  else if (key == "cheat") // FRAME:CODE | FRAME:reset | FRAME:off:INDEX
  {
    const size_t colon = value.find(':');
    if (colon == std::string::npos)
      return false;
    spec.cheats.emplace(static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10)), value.substr(colon + 1));
  }
  else if (key == "peek" || key == "poke") // FRAME:ADDR[:VALUE], hex
  {
    const auto f = Split(value, ':');
    if (f.size() < 2 || f.size() > 3 || (key == "poke" && f.size() != 3))
      return false;
    PSXR::Host::RunSpec::RamStep step;
    step.frame = static_cast<unsigned>(std::strtoul(f[0].c_str(), nullptr, 10));
    step.address = static_cast<unsigned>(std::strtoul(f[1].c_str(), nullptr, 16));
    if (f.size() == 3)
    {
      std::string digits = f[2];
      if (digits.rfind("0x", 0) == 0 || digits.rfind("0X", 0) == 0)
        digits = digits.substr(2);
      step.value = static_cast<unsigned>(std::strtoul(digits.c_str(), nullptr, 16));
      step.digits = static_cast<int>(digits.size());
    }
    (key == "peek" ? spec.peeks : spec.pokes).push_back(step);
  }
  else if (key == "opt_at") // FRAME:key=value
  {
    const size_t colon = value.find(':');
    const size_t eq2 = value.find('=');
    if (colon == std::string::npos || eq2 == std::string::npos || eq2 < colon)
      return false;
    spec.options_at.emplace(static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10)),
                            std::make_pair(value.substr(colon + 1, eq2 - colon - 1), value.substr(eq2 + 1)));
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

// The whole run, from the command line to the XR instance gone. It may run again in the same process
// (the runtime stopped the session: psxr-vrhost --again-after-stop, the APK's restart), so it starts from
// a clean slate.
int RunHost(int argc, char* argv[])
{
  s_session_stopped = false;
  s_xr_wanted = false;
  s_audio_wanted = true;
  s_cores.clear();
  s_play_frames = UINT_MAX;
  s_play_png.clear();
  s_idle_seconds = 0.0;
  {
    std::scoped_lock lock{s_play_mutex};
    s_play.clear();
  }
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
      else if (a == "--no-audio")
        s_audio_wanted = false;
      else if (a == "--again-after-stop" && i + 1 < argc)
        s_again_after_stop = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
      else if (a == "--config" && i + 1 < argc)
      {
        // PSXR android: the settings kept between runs; later --vr-set and --games go in too.
        if (!s_vr_settings.Open(argv[++i]))
          std::fprintf(stderr, "--config %s: could not be read\n", argv[i]);
      }
      else if (a == "--games" && i + 1 < argc)
      {
        // Once: a kept config may have it already.
        const std::string folder = argv[++i];
        std::string folders = s_vr_settings.GetString(PSXR::VR::Keys::kGameFoldersRecursive, "");
        if (("\n" + folders + "\n").find("\n" + folder + "\n") == std::string::npos)
        {
          folders += (folders.empty() ? "" : "\n") + folder;
          s_vr_settings.Set(PSXR::VR::Keys::kGameFoldersRecursive, folders);
        }
      }
      else if (a == "--core" && i + 1 < argc)
      {
        const std::string v = argv[++i];
        const size_t eq = v.find('=');
        if (eq == std::string::npos)
        {
          std::fprintf(stderr, "bad --core: %s (ps1|ps2|psp=PATH)\n", v.c_str());
          return 2;
        }
        s_cores[Upper(v.substr(0, eq))] = v.substr(eq + 1);
      }
      else if (a == "--play-frames" && i + 1 < argc)
        s_play_frames = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
      else if (a == "--play-png" && i + 1 < argc)
        s_play_png = argv[++i];
      else if (a == "--idle" && i + 1 < argc)
        s_idle_seconds = std::strtod(argv[++i], nullptr);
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
  if ((runs.empty() && !(s_xr_wanted && s_idle_seconds > 0.0)) || s_opt.system_dir.empty() || s_opt.save_dir.empty())
  {
    std::fprintf(stderr, "usage: %s [--sys DIR --save DIR --validate --probe --keep-loaded --no-restore-signals] "
                         "--run core=... game=... frames=N png=... [opt=k=v] [press=F:L:btns] [mash=A:B:P:btns] "
                         "[vr=off|stereo|hmd] [vrtest=PREFIX] [pose=F:YAW:PITCH] [ctl=F:pause|resume|reset|save:P|load:P|unload|sleep:MS] ...\n"
                         "       --xr [--vr-set KEY=VALUE] [--games DIR] [--core ps1|ps2|psp=PATH] [--play-frames N]\n"
                         "            [--play-png PREFIX] [--idle S]: the runs in turn in the headset (OpenXR)\n",
                 argv[0]);
    return 2;
  }

  if (s_xr_wanted)
  {
    if (s_opt.probe)
    {
      std::fprintf(stderr, "--xr takes no --probe\n");
      return 2;
    }
    PSXR::VR::RuntimeOptions xo;
    xo.app_name = "psxr-vrhost";
    xo.settings = &s_vr_settings;
    xo.user_dir = s_opt.save_dir.empty() ? std::string() : s_opt.save_dir + "/"; // PSXR next-rows
    xo.models_dir = s_opt.save_dir + "/frame-models"; // PSXR next-visuals: Show Controllers
    PSXR::VR::ShellOptions so;
    so.settings = &s_vr_settings;
    so.screenshots_dir = s_opt.save_dir + "/screenshots";
    {
      // PSXR shaders: Custom Shader's files, the player's own folder first, then the set that
      // ships next to the host.
      std::error_code ec;
      const std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", ec);
      std::vector<std::filesystem::path> folders{std::filesystem::path(s_opt.save_dir) / "shaders"};
      if (!ec)
        folders.push_back(exe.parent_path() / "shaders");
#ifdef __ANDROID__
      // PSXR android: the starter set comes out of the APK's assets into the app's own files.
      if (const char* files = std::getenv("PSXR_ANDROID_FILES"))
        folders.push_back(std::filesystem::path(files) / "shaders");
#endif
      PSXR::VR::Post::SetShaderFolders(std::move(folders));
    }
    // PSXR frame gen: Import Lossless.dll copies into <user folder>/lsfg, where it looks first.
    PSXR::VR::FrameGen::SetUserFolder(s_opt.save_dir);
    so.play = [](const std::string& path, const std::string& console) {
      std::scoped_lock lock{s_play_mutex};
      s_play.emplace_back(path, console);
      s_play_cv.notify_all();
    };
    s_shell = std::make_unique<PSXR::VR::VrShell>(so);
    xo.hooks = s_shell.get();
#ifdef __ANDROID__
    PsxrAndroidContext(&xo.android_vm, &xo.android_activity); // PSXR android
#endif
    s_xr = std::make_unique<PSXR::VR::Runtime>(xo);
    if (!s_xr->CreateInstance())
      return 1;
  }
  if (!PSXR::Libretro::StartVulkan(s_opt, s_xr.get()))
    return 1;

  // PSXR audio: the headset run plays the cores' sound (SDL3 or AAudio; SDL_AUDIO_DRIVER picks SDL's driver).
  if (s_xr_wanted && s_audio_wanted)
  {
    std::string backend;
    s_audio = PSXR::VR::Audio::Output::Open(&backend);
    if (s_audio)
    {
      s_audio->BindSettings(&s_vr_settings);
      PSXR::Libretro::SetAudioOutput(s_audio.get());
      Log("audio: %s, %u Hz", backend.c_str(), s_audio->GetStats().device_rate);
    }
    else
      Log("audio: no output device, the run is silent");
  }

  // The Games tab's list, scanned off this thread (and again when the folders change).
  std::unique_ptr<PSXR::VR::Games::GameLibrary> library;
  std::unique_ptr<PSXR::VR::Covers::CoverFeed> covers; // PSXR covers: <user folder>/covers/vr/
  if (s_shell)
  {
    // PSXR mods: the Mods tab's service, with the cores' texture folders under the save directory
    // they are given (DuckStation's psxr_ps1/textures, PPSSPP's memory stick PSP/TEXTURES). No PS2
    // sink on this host yet, so no PS2 folder.
    PSXR::VR::Mods::Config mods;
    mods.data_dir = (std::filesystem::path(s_opt.save_dir) / "mods").string();
    mods.textures_ps1 = (std::filesystem::path(s_opt.save_dir) / "psxr_ps1" / "textures").string();
    mods.textures_psp = (std::filesystem::path(s_opt.save_dir) / "PSP" / "TEXTURES").string();
    PSXR::VR::Mods::Configure(mods);
    PSXR::VR::Online::SetDataDir(s_opt.save_dir); // PSXR online: before the covers read the key
    covers = std::make_unique<PSXR::VR::Covers::CoverFeed>(
      s_vr_settings, (std::filesystem::path(s_opt.save_dir) / "covers" / "vr").string() + "/",
      [](FrameXr::Menu::GamesList list) { s_shell->SetGames(std::move(list)); });
    PSXR::VR::Games::SetChdReader(PSXR::VR::Mods::OpenChdSectors);
    library = std::make_unique<PSXR::VR::Games::GameLibrary>(
      s_vr_settings, [&covers](FrameXr::Menu::GamesList list) { covers->Listed(std::move(list)); });
    library->Start();
    // PSXR online: the RomM session with this host's games folders (pcsx2-qt's: PsxrOnline.cpp).
    namespace RomM = PSXR::VR::Online::RomM;
    namespace Keys = PSXR::VR::Keys;
    RomM::Host online;
    online.version = "android";
    online.folders = [] {
      std::vector<RomM::Folder> out;
      for (const auto& [key, below] : {std::pair{Keys::kGameFolders, false}, std::pair{Keys::kGameFoldersRecursive, true}})
        for (std::string& path : PSXR::VR::Games::SplitFolders(s_vr_settings.GetString(key, "")))
          out.push_back({std::move(path), below});
      return out;
    };
    online.add_folder = [](const std::string& path) {
      const std::string now = s_vr_settings.GetString(Keys::kGameFoldersRecursive, "");
      s_vr_settings.Set(Keys::kGameFoldersRecursive, now.empty() ? path : now + "\n" + path);
    };
    online.rescan = [library = library.get()] { library->Rescan(); };
    RomM::Init(std::move(online));
    // PSXR achievements: RetroAchievements for every core here (pcsx2-qt's: PsxrAchievements.cpp)
    namespace Ach = PSXR::VR::Achievements;
#ifndef __ANDROID__
    if (const char* hosts = std::getenv("PSXR_ONLINE_TEST_HOSTS"); hosts && *hosts)
      PSXR::VR::Online::SetTestHosts(hosts); // the test runs' fake server
#endif
    Ach::Init({.version = PSXR_HOST_VERSION, .settings = &s_vr_settings, .unlock_sound = {}, .hardcore_changed = {}});
    Ach::SetNotice([](const Ach::Notice& notice) { s_shell->ShowNotice(notice); });
  }

  // The runs in order; a game the menu started goes next. After the last, --idle waits for one.
  unsigned passed = 0;
  std::vector<std::string> results;
  std::deque<RunSpec> queue(runs.begin(), runs.end());
  unsigned played = 0;
  for (;;)
  {
    std::optional<RunSpec> next;
    {
      std::unique_lock lock{s_play_mutex};
      const auto ready = [&] { return !s_play.empty() || (s_xr && s_xr->Ended()); };
      if (queue.empty() && !ready() && s_xr && s_idle_seconds > 0.0)
      {
        Log("waiting up to %.0f s for a game from the menu", s_idle_seconds);
        // In one-second steps: the session's end (Ended) wakes nobody. PSXR android: the
        // headset's run idles until the player quits.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(s_idle_seconds);
        while (!ready() && std::chrono::steady_clock::now() < deadline)
          s_play_cv.wait_for(lock, std::chrono::seconds(1), ready);
      }
      if (!s_play.empty())
      {
        const auto [path, console] = s_play.front();
        s_play.pop_front();
        const auto core = s_cores.find(console);
        if (core == s_cores.end())
        {
          Log("play %s: no --core for %s", path.c_str(), console.c_str());
          continue;
        }
        RunSpec spec;
        spec.run.core = core->second;
        spec.run.game = path;
        spec.run.frames = s_play_frames;
        spec.run.pace = true;
        if (!s_play_png.empty())
          spec.png = s_play_png + "-" + std::to_string(++played) + ".png";
        Log("the menu starts %s (%s) with %s", path.c_str(), console.c_str(), spec.run.core.c_str());
        next = spec;
      }
    }
    if (!next && !queue.empty())
    {
      next = queue.front();
      queue.pop_front();
    }
    if (s_xr && s_xr->Ended())
      s_session_stopped = true; // the runtime (or the player in the headset) ended it, not the runs
    if (!next || (s_xr && s_xr->Ended()))
      break;
    const bool ok = PSXR::Host::RunCore(*next, s_xr.get(), s_shell.get(), s_opt.save_dir + "/states");
    passed += ok ? 1 : 0;
    results.push_back(std::string(ok ? "PASS " : "FAIL ") + next->run.core + " " + next->run.game);
  }
  PSXR::VR::Achievements::Shutdown();
  PSXR::VR::Online::RomM::Shutdown(); // PSXR online: it asks the library to scan
  library.reset();
  covers.reset();
  PSXR::Libretro::SetAudioOutput(nullptr); // PSXR audio
  s_audio.reset();
  PSXR::Host::EndSession(s_xr.get());

  // The session, then the device and the instance, then the XR instance (libretro_frontend.h).
  PSXR::Libretro::StopVulkan(s_xr);
  s_shell.reset(); // after the session's last frame

  for (const std::string& r : results)
    Log("%s", r.c_str());
  for (auto& [tag, n] : PSXR::Libretro::ValidationErrors())
    Log("validation errors from %s: %u", tag.c_str(), n);
  for (auto& [tag, n] : PSXR::Libretro::ValidationWarnings())
    Log("validation warnings from %s: %u", tag.c_str(), n);
  Log("%u/%zu runs passed", passed, results.size());
  return passed == results.size() && !results.empty() ? 0 : 1;
}

#ifdef __ANDROID__
// PSXR android: the APK's JNI entry (src/vr/android/android_main.cpp) calls these with the
// headset's command line; the program is the same.
int PsxrVrHostMain(int argc, char* argv[])
{
  return RunHost(argc, argv);
}

bool PsxrVrHostSessionStopped()
{
  return s_session_stopped;
}
#else
int main(int argc, char* argv[])
{
  int rc = RunHost(argc, argv);
  // --again-after-stop N: as the APK does when the headset was taken off and put on again (tests).
  for (unsigned again = s_again_after_stop; again > 0 && s_session_stopped; again--)
  {
    Log("the runtime stopped the session: psxr-vrhost starts again (%u more allowed)", again - 1);
    std::this_thread::sleep_for(std::chrono::seconds(1));
    rc = RunHost(argc, argv);
  }
  return rc;
}
#endif
