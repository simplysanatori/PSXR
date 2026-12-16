// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR vr-core: copied from worktrees/duckstation src/psxr-libretro/test_host (8ede0a870); becomes psxr-vrhost.
// PSXR: split from src/vr/host/libretro_test_host.cpp

// psxr-vrhost's test side of a run: scripted pads, state_at, shots, the final picture and its PNG, VRTest, and the
// ctl= steps that drive CoreControl from the main thread.

#pragma once

#include "libretro_frontend.h"
#include "vr/shell/vr_shell.h"

#include <map>
#include <string>
#include <vector>

namespace PSXR::Host {

struct Press
{
  unsigned from, to, period, len;
  unsigned mask;
};

/// ctl=FRAME:CMD[:ARG]: once the core ran FRAME frames, CMD (pause, resume, reset, save:PATH, load:PATH, unload, or
/// sleep:MS for the main thread).
struct CtlStep
{
  unsigned frame = 0;
  std::string command;
  std::string arg;
};

struct RunSpec
{
  RunSpec() { run.frames = 300; }
  Libretro::RunOptions run; // core, game, frames, opt=, vr=, pace, seconds, idle_us, load_state
  std::string png, vrtest, state;
  unsigned state_at = 0;
  unsigned shots = 0; // PNG every N frames: <png without .png>-<frame>.png
  std::vector<Press> presses;
  std::vector<CtlStep> ctl;
  // PSXR ps2-immersive: pose=FRAME:YAW:PITCH (degrees; the head the host hands out from FRAME on; needs vr=hmd).
  struct PoseStep
  {
    unsigned frame = 0;
    Libretro::Pose pose;
  };
  std::vector<PoseStep> poses;
  // Cheats and RAM (the frame numbers are the core's own, as state_at's). Before that frame's retro_run:
  //   cheat=FRAME:CODE (retro_cheat_set, enabled, at the next index), cheat=FRAME:reset (retro_cheat_reset),
  //   cheat=FRAME:off:INDEX (retro_cheat_set(INDEX, false, its code)), poke=FRAME:ADDR:VALUE32 (hex, little-endian),
  //   opt_at=FRAME:key=value (a live option change).
  // After that frame's retro_run: peek=FRAME:ADDR[:VALUE] (hex; 16 bits compared when VALUE has at most 4 digits,
  //   else 32; without VALUE only logged). ADDR is an offset into RETRO_MEMORY_SYSTEM_RAM; past its end, masked to it.
  std::multimap<unsigned, std::string> cheats;
  struct RamStep
  {
    unsigned frame = 0, address = 0, value = 0;
    int digits = 0; ///< VALUE's hex digits; 0: none (peek logs only)
  };
  std::vector<RamStep> pokes, peeks;
  std::multimap<unsigned, std::pair<std::string, std::string>> options_at;
};

/// One --run (or a game the menu started): the core on its thread, ctl= from this one. True when it passed.
/// The XR session stays for the next game.
/// `shell`: the controllers' pad is added to press=, and the menu works this core (null without --xr). Quick and
/// slot states go to `states_dir`.
bool RunCore(const RunSpec& spec, VR::Runtime* xr, VR::VrShell* shell, const std::string& states_dir);
/// After the last game: the XR session ends (xrRequestExitSession, then its end within 5 s).
void EndSession(VR::Runtime* xr);

} // namespace PSXR::Host
