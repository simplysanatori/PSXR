// SPDX-FileCopyrightText: 2019-2022 Connor McLaughlin <stenzek@gmail.com>
// SPDX-License-Identifier: (GPL-3.0 OR CC-BY-NC-ND-4.0)

#pragma once
#include "gte_types.h"

#include <string_view>

class StateWrapper;

namespace GTE {

void Initialize();
void Reset();
bool DoState(StateWrapper& sw);
void UpdateAspectRatio();

// control registers are offset by +32
u32 ReadRegister(u32 index);
void WriteRegister(u32 index, u32 value);

// use with care, direct register access
u32* GetRegisterPtr(u32 index);

void ExecuteInstruction(u32 inst_bits);

using InstructionImpl = void (*)(Instruction);
InstructionImpl GetInstructionImpl(u32 inst_bits, TickCount* ticks);

// PSXR Immersive: a second camera after the game's own (the head pose moves the game's camera).
// Idea from scurest's duckstation-3D-Screenshot freecam (GPL-3.0): move each vertex in GTE RTPS after the game's
// rotation and translation, before the perspective divide. Not saved in states; set by the frontend every frame.
struct ImmersiveView
{
  bool camera = false; // move vertices: v' = rot * (v - trans)
  s32 rot[9] = {65536, 0, 0, 0, 65536, 0, 0, 0, 65536}; // row-major, 16 fraction bits
  s64 trans[3] = {}; // game camera space, 12 fraction bits (same scale as MAC1-3 before the sf shift)

  bool fov = false;          // project with these instead of the game's H (headset field of view)
  u16 fov_h[2] = {};         // projection distance in screen pixels, x and y
  s32 fov_offset[2] = {};    // asymmetric field of view: screen offset, 16.16
  float fov_hf[2] = {};      // same as fov_h, unrounded (PGXP)
  float fov_offset_f[2] = {}; // same as fov_offset, in pixels (PGXP)

  bool cull_fix = false; // NCLIP never says back-facing (scurest's "Disable Culling")

  // With Geometry 3D (core/psxr_stereo.h): each eye half the IPD from this camera. A 3D vertex at PGXP w moves
  // across by eye_parallax / w in VRAM NDC (the right eye to the left, the left eye to the right): what a camera
  // moved sideways by half the IPD sees, convergence at infinity. 0: both eyes see this camera's picture.
  float eye_parallax = 0.0f;

  // A HUD the game draws through the GTE (Crash Bandicoot's counters): pieces facing the camera, one depth at every
  // vertex, nearer than hud_z. They hang on the game's camera, so Camera Pullback (`back`, in trans[2] too) leaves
  // them where they are from the head, and HUD Spacing scales them about the camera's axis. 0: none.
  s32 hud_z = 0;                     // camera space units
  s64 back = 0;                      // 12 fraction bits, as trans
  s32 hud_scale[2] = {65536, 65536}; // 16 fraction bits
  float hud_half[2] = {};            // half the game's picture, pixels: a piece from edge to edge isn't scaled

  u32 serial = 0; // the frontend's number for this pose (0: none), see GetShownImmersiveSerial
};
void SetImmersiveView(const ImmersiveView& view); // now (turning Immersive off, tests)
void SetPendingImmersiveView(const ImmersiveView& view); // at the game's next buffer swap (Azahar's FrameLatch)
/// PSXR: games whose models are sent to the GTE in a finer unit than the world (see ObjectUnits in gte.cpp).
void SetGame(std::string_view serial);
void OnImmersiveBufferSwap(); // GPU: display start address changed
void OnImmersiveVBlank();     // frontend: once per emulated frame
/// Called when the GTE is about to take the pending view (the game's swap, or the VBlank fallback), so the frontend
/// can make the newest head pose the pending view first.
void SetImmersiveSwapHook(void (*hook)());
const ImmersiveView& GetImmersiveView(); // the camera vertices are being moved with now (GPU: eye parallax)
/// The serial of the view the picture on screen was drawn with: the one in use until the game's last buffer swap
/// (or the VBlank fallback). 0: drawn without the head camera.
u32 GetShownImmersiveSerial();

// The game's camera space is rarely square: PS1 games pre-scale X or Y in their rotation matrix for the display's
// pixel shape (Crash Bandicoot's Y rows are 0.625 of X and Z). Mean RT row lengths x/z and y/z since the last call,
// per projected vertex. False: no RTPS with a real rotation since.
bool TakeCameraShape(float* x_over_z, float* y_over_z);

// RTPS vertices since the last call (RTPT counts three). Tells 3D games from 2D ones.
u32 TakeRTPSCount();

} // namespace GTE
