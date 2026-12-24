// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core_game.h"

#include "vr/platform.h"
#include "vr/diorama/diorama_settings.h"
#include "vr/log.h"
#include "vr/mods/mods_service.h"
#include "vr/session.h"

#include <cstdlib>
#include <cstring>

namespace PSXR::Host {

using Libretro::LibretroCore;
using Libretro::Log;

const char* ConsoleOfCore(const std::string& core_path)
{
  const std::string file = core_path.substr(core_path.find_last_of(VR::Platform::kSlashes) + 1);
  return file.find("ppsspp") != std::string::npos ? "PSP" :
         file.find("ps1") != std::string::npos || file.find("duckstation") != std::string::npos ? "PS1" :
                                                                                                "PS2";
}

CoreGame::CoreGame(CoreGameOptions options_, Libretro::RunHooks hooks) : options(std::move(options_))
{
  VR::Runtime* xr = options.xr;
  VR::VrShell* shell = options.shell;
  VR::SettingsStore* settings = options.settings ? options.settings : (xr ? xr->Settings() : nullptr);
  // The game's key for per-game settings, states and screenshots: its serial, else its file's name.
  game = VR::GameFor(options.run.game, options.states_dir);
  console = ConsoleOfCore(options.run.core);

  // PSXR vr-stereo: Geometry 3D from the settings into the core's start options, its later changes and the shell's
  // stereo event to the core.
  Libretro::RunOptions run = options.run;
  if (settings)
  {
    // A headset shows each eye its own picture: the cores may send two (PPSSPP draws its stereo only then). Flat 3D
    // shows the two side by side.
    if (run.vr_status == 0)
      run.vr_status = RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_STEREO;
    stereo = std::make_unique<VR::StereoScreen>(*settings, game.key, console);
    stereo->AddStartOptions(&run.options);
    if (xr)
    {
      stereo->SetZBufferSink([xr](const VR::ZBufferSettings& z) { xr->SetZBuffer(z); });
      stereo->SetMaxShift([xr] { return xr->MaxShift(); });
      stereo->AttachDynamicResolution(); // PSXR next-rows
    }
    // PSXR diorama: psxr_layers from the settings and the core's `<prefix>_has_3d` (read again every
    // 60 frames: a core may declare its options again once it knows the game).
    diorama = std::make_unique<VR::Diorama::DioramaOptions>(*settings, game.key);
  }

  // One writer of the pad: the caller's (press=, a desktop pad) and the controllers (through the shell) together.
  Libretro::RunHooks wired = hooks;
  wired.before_frame = [before = hooks.before_frame, pad_fn = options.pad, shell](LibretroCore& core, unsigned frame) {
    if (before)
      before(core, frame);
    VR::Mods::LibretroBeforeFrame(core); // PSXR mods: the cheats and settings switched on (mods_service.h)
    if (!pad_fn && !shell)
      return;
    Libretro::PadState pad{};
    if (pad_fn)
      pad = pad_fn(frame);
    if (shell)
    {
      const VR::ShellPad from = shell->Pad();
      pad.buttons |= static_cast<uint16_t>(from.joypad);
      for (int s = 0; s < 2; s++)
        for (int a = 0; a < 2; a++)
          if (from.analog[s][a] != 0)
            pad.analog[s][a] = from.analog[s][a];
    }
    core.SetPad(0, pad);
    // PSXR next-controls: PSXR_PAD_LOG=1: each change of the buttons the core reads (input_state),
    // for scripted mock runs.
    static const bool pad_log = std::getenv("PSXR_PAD_LOG") != nullptr;
    static uint32_t logged = 0;
    if (pad_log && pad.buttons != logged)
    {
      logged = pad.buttons;
      VR_LOG_INFO("core: the game's pad %04x", static_cast<unsigned>(pad.buttons));
    }
  };
  // PSXR host3d: the 3D (vr/stereo/stereo_screen.h), polled after each frame for the core's read-backs.
  wired.after_frame = [after = hooks.after_frame, s = stereo.get(), d = diorama.get()](LibretroCore& core) {
    if (s)
      s->Poll();
    if (after)
      after(core);
    if (d && core.Frames() % 60 == 1)
      d->Poll();
  };
  core = std::make_unique<LibretroCore>(run, wired);
  LibretroCore* c = core.get();
  if (diorama)
    diorama->Attach([c](const std::string& k, const std::string& v) { return c->SetOption(k, v); },
                    [c] {
                      std::vector<VR::Diorama::CoreOptionInfo> out;
                      for (const Libretro::CoreOption& o : c->Options())
                        out.push_back({o.key, c->OptionValue(o.key)});
                      return out;
                    });
  if (stereo)
  {
    VR::StereoScreen::CoreAccess access;
    access.set = [c](const std::string& k, const std::string& v) { return c->SetOption(k, v); };
    access.values = [c](const std::string& k) {
      for (const Libretro::CoreOption& o : c->Options())
        if (o.key == k)
          return o.values;
      return std::vector<std::string>{};
    };
    access.read_back = [c](const std::string& k) { return c->ReadBack(k); };
    const unsigned base_status = run.vr_status;
    access.set_hmd = [c, base_status](bool hmd) {
      const unsigned want = hmd ? (base_status | RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_STEREO |
                                   RETRO_VIDEO_VIEWS_STATUS_HMD) :
                                  base_status;
      if (c->ViewsStatus() != want)
        c->SetViewsStatus(want);
    };
    stereo->Attach(std::move(access));
    if (shell)
    {
      shell->SetStereoToggle([s = stereo.get(), toggled = options.toggled] {
        const VR::StereoScreen::Result r = s->Toggle();
        if (toggled)
          toggled(r);
        else
          Log("stereo event: %s", VR::ToString(r));
      });
      shell->SetThreeDCaps([s = stereo.get()] { return s->Caps(); });
    }
  }
}

CoreGame::~CoreGame()
{
  if (!joined && core)
    Join();
  Detach();
}

void CoreGame::Start()
{
  if (options.xr)
    options.xr->SetGame(game.key);
  if (options.shell)
    options.shell->SetCore(core.get(), game);
  attached = true;
  VR::Mods::SetGame({console, game.key, game.title, options.run.game, {}}); // PSXR mods: before the core opens it
  core->Start();
}

bool CoreGame::Join()
{
  if (!joined)
  {
    result = core->Join();
    joined = true;
  }
  if (!result && attached)
    VR::Mods::GameFailed(); // not a clean run (crash_watch.h)
  Detach();
  return result;
}

void CoreGame::Detach()
{
  VR::VrShell* shell = options.shell;
  VR::Runtime* xr = options.xr;
  if (attached && shell)
    shell->SetCore(nullptr, {});
  if (attached)
    VR::Mods::SetGame({}); // PSXR mods
  if (shell)
  {
    shell->SetStereoToggle({});
    shell->SetThreeDCaps({});
  }
  if (stereo)
  {
    stereo->Attach(VR::StereoScreen::CoreAccess{});
    stereo->SetZBufferSink({});
  }
  if (xr)
    xr->SetZBuffer({});
  if (diorama)
    diorama->Attach({}, {});
  if (attached && xr)
    xr->SetGame({});
  attached = false;
  options.shell = nullptr; // once
  options.xr = nullptr;
}

} // namespace PSXR::Host
