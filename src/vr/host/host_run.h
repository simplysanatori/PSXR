// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0
// PSXR vr-core: copied from worktrees/duckstation src/psxr-libretro/test_host (8ede0a870); becomes psxr-vrhost.
// PSXR: split from src/vr/host/libretro_test_host.cpp

// psxr-vrhost's test side of a run: scripted pads, state_at, shots, the final picture and its PNG, VRTest, and the
// ctl= steps that drive CoreControl from the main thread.

#pragma once

#include "libretro_frontend.h"
#include "vr/shell/vr_shell.h"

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
  // PSXR ps2-immersive: immtest=PREFIX (Immersive off/on with head poses at the end, PNGs PREFIX-*.png),
  // hud=X:Y:W:H (a rectangle of the left eye that must not change), immtest_frames=N, immtest_option=KEY.
  std::string immtest, immtest_option;
  unsigned immtest_hud[4] = {};
  unsigned immtest_frames = 45;
  // PSXR ps2-immersive: pose=FRAME:YAW:PITCH (degrees; the head the host hands out from FRAME on; needs vr=hmd).
  struct PoseStep
  {
    unsigned frame = 0;
    Libretro::Pose pose;
  };
  std::vector<PoseStep> poses;
};

/// One --run (or a game the menu started): the core on its thread, ctl= from this one. True when it passed.
/// The XR session stays for the next game.
/// `shell`: the controllers' pad is added to press=, and the menu works this core (null without --xr). Quick and
/// slot states go to `states_dir`.
bool RunCore(const RunSpec& spec, VR::Runtime* xr, VR::VrShell* shell, const std::string& states_dir);
/// After the last game: the XR session ends (xrRequestExitSession, then its end within 5 s).
void EndSession(VR::Runtime* xr);

} // namespace PSXR::Host
