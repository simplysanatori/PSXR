// SPDX-FileCopyrightText: 2019-2022 Connor McLaughlin <stenzek@gmail.com>
// SPDX-License-Identifier: (GPL-3.0 OR CC-BY-NC-ND-4.0)

#pragma once
#include "gte_types.h"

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
};
void SetImmersiveView(const ImmersiveView& view); // now (turning Immersive off, tests)
void SetPendingImmersiveView(const ImmersiveView& view); // at the game's next buffer swap (Azahar's FrameLatch)
void OnImmersiveBufferSwap(); // GPU: display start address changed
void OnImmersiveVBlank();     // frontend: once per emulated frame

// RTPS vertices since the last call (RTPT counts three). Tells 3D games from 2D ones.
u32 TakeRTPSCount();

} // namespace GTE
