// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR next-rows: Dynamic Resolution, Azahar VR's controller (vr_shared frame_xr/dynamic_resolution.h
// and .cpp, unchanged) fed with PSXR's numbers. Its rule is Azahar's: the ceiling is the console's
// Internal Resolution plus Immersive's two steps, the floor 1x (the owner, 2026-12-17: it was the
// setting, so it only acted while Immersive ran); a step down after kDownAfter seconds with the game's GPU time near the
// display period, back up when the next factor's predicted time fits.
//
// What feeds it: each game frame's GPU time (NoteGameGpu: Vulkan timestamps around the libretro
// cores' work, libretro/vulkan_device.cpp; PCSX2's own GPU timing on native PS2), and once a
// second the XR thread's frames (NoteSecond, session.cpp LogSummary). What it gives: Drop(), the
// steps under the ceiling (dynamic_resolution_link.h), which the stereo screen applies through the
// core's option (PS1, PSP) or PCSX2's upscale (PS2).

#pragma once

#include <cstdint>
#include <string>

namespace PSXR::VR::DynamicRes {

/// The XR session starts (`user_dir`: where the remembered levels live, with its last '/') or
/// stops: Azahar's Install and Uninstall.
void Start(const std::string& user_dir);
void Stop();

/// The running game's per-game key (empty: none): Azahar's title ID for the remembered levels.
void SetGame(const std::string& key);

/// The stereo screen, each frame: VR/dynamic_resolution, the console's Internal Resolution
/// setting, the ceiling (the setting plus Immersive's steps) and the factor the core was told; the
/// steps Immersive adds now and the console's highest setting (Optimize's plan).
void NoteFactor(bool on, int setting, int ceiling, int drawn, int steps, int most);

/// Whether the game's GPU work is timed now: Dynamic Resolution or Show Stats on (PSXR next-scale:
/// Azahar's vk_gpu_busy.cpp runs its timer while vr_show_stats is on too), or Optimize measuring.
/// Any thread.
bool Timing();
/// PSXR next-scale: Show Stats (VR/show_stats), from the shell.
void NoteStatsShown(bool on);

/// The game ran a frame (a retro_run, a PS2 vsync); `new_picture`: it drew a new picture. Any
/// thread.
void NoteGameFrame(bool new_picture);
/// The game's pictures so far (the GPU timer's frame tags).
uint64_t GameFrames();

/// A game picture's GPU time, ms (any thread).
void NoteGameGpu(double ms);
/// PSXR next-scale: an XR pass image's GPU time, ms (the controller pass, vis/controller_pass.cpp;
/// the Diorama's draw).
void NotePassGpu(double ms);
/// The GPU time, ms, of one of PSXR's own passes over a game picture (Z-Buffer 3D, Super
/// Resolution, the Shader, Frame Generation): Optimize counts it with the game's.
void NotePicturePassGpu(double ms);
/// PSXR next-scale: Azahar's GPU stat (frame_xr/app.cpp, "GPU busy"): last second's timed GPU
/// work a refresh, the game's and the XR pass's, over the display period, 0..100; -1 when nothing
/// was timed (the Stats rows then read sysfs).
float GpuBusyPct();

/// The XR thread, once a second: its display frames and period, and whether a game's screen is
/// live; `late`: screen images the GPU or the runtime kept waiting (Optimize's late releases).
void NoteSecond(double seconds, uint32_t display_frames, double period_ms, bool live, uint32_t late);

/// Optimize applied (the shell, XR thread): the running game's remembered levels go, and `factor`
/// above 0 is its level (no setting has it as its ceiling): the controller starts there once the
/// new Internal Resolution is in.
void SetGameLevel(int factor);
/// Any thread: the newest text a shared file asked to show (Optimize's progress), once.
bool TakeToast(std::string* text, bool* stays);

} // namespace PSXR::VR::DynamicRes
