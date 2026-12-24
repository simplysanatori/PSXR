// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR qt-cores: psxr-vrhost's game wiring (host_run.cpp RunCore), moved here so pcsx2-qt's second
// core slot (pcsx2-qt/PSXR/PsxrCoreHost) runs a PS1 or PSP game the same way: the game's key from
// its disc, its 3D (StereoScreen: start options, Z-Buffer 3D, the core's read-backs, the
// headset's Immersive), its Diorama, the shell's pad and menu, the runtime's per-game values.

#pragma once

#include "libretro_frontend.h"
#include "vr/shell/vr_shell.h"
#include "vr/stereo/stereo_screen.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace PSXR::VR::Diorama {
class DioramaOptions;
}

namespace PSXR::Host {

/// "PS1", "PS2" or "PSP" from a core's file name (its name says it only once loaded).
const char* ConsoleOfCore(const std::string& core_path);

struct CoreGameOptions
{
  Libretro::RunOptions run;
  VR::Runtime* xr = nullptr;    ///< the headset; null: no headset (pcsx2-qt's Flat, a test run)
  VR::VrShell* shell = nullptr; ///< the controllers' pad and the VR menu (null: none)
  /// The 3D and the Diorama read it. Null: the runtime's (none without a headset).
  VR::SettingsStore* settings = nullptr;
  std::string states_dir; ///< quick and slot states (the shell's), and the game's key (GameFor)
  /// The pad besides the controllers (press=, a desktop pad), ORed with the shell's; the core's
  /// thread, before each frame. Empty: the shell's only.
  std::function<Libretro::PadState(unsigned frame)> pad;
  /// The shell's stereo event (View then L3): what Toggle came to. Empty: a log line.
  std::function<void(VR::StereoScreen::Result)> toggled;
};

/// One game on a LibretroCore. The caller's hooks run first (before_frame, after_frame), then the
/// wiring's; `finished` and `stopped` are the caller's.
class CoreGame
{
public:
  CoreGame(CoreGameOptions options, Libretro::RunHooks hooks = {});
  ~CoreGame();
  CoreGame(const CoreGame&) = delete;
  CoreGame& operator=(const CoreGame&) = delete;

  Libretro::LibretroCore& Core() { return *core; }
  const VR::ShellGame& Game() const { return game; }
  const char* Console() const { return console; }
  /// The game's 3D (null without settings).
  VR::StereoScreen* Stereo() { return stereo.get(); }

  /// The core's thread starts; the shell and the runtime work this game from now on.
  void Start();
  /// Waits for the core's thread, then lets go of the shell, the runtime and the 3D. The run's
  /// result (LibretroCore::Join).
  bool Join();

private:
  void Detach();

  /// PSXR achievements: the console's memory as the core shows it, taken again after each frame.
  struct Memory
  {
    uint32_t ram_most = 0; ///< where the scratchpad starts in RetroAchievements' map
    std::atomic<const uint8_t*> ram{nullptr}, scratch{nullptr};
    std::atomic<uint32_t> ram_size{0}, scratch_size{0};
    void Take(Libretro::LibretroCore& core);
    uint32_t Read(uint32_t address, uint8_t* out, uint32_t bytes) const;
  } memory;

  CoreGameOptions options;
  VR::ShellGame game;
  const char* console = "PS2";
  std::unique_ptr<VR::StereoScreen> stereo;
  std::unique_ptr<VR::Diorama::DioramaOptions> diorama;
  std::unique_ptr<Libretro::LibretroCore> core;
  bool attached = false;
  bool joined = false;
  bool result = false;
};

} // namespace PSXR::Host
