// Copyright 2026 AzaharFrame contributors
// SPDX-FileCopyrightText: 2026 PSXR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// PSXR: Azahar VR's FrameLatch (src/video_core/vr_immersive.h, AzaharFrame immersive), unchanged in what it
// decides: when the emulation thread may give the renderer a new head pose.
//
// Every draw of one game frame has to use the same pose. A game that runs at 30 frames a second draws one frame
// across two VBlanks: a pose taken at every VBlank would draw parts of one picture from different head poses. So a
// new pose is taken only when the game hands over a finished picture (its display start address changes: the
// buffer swap, the end of a frame), or after kMaxVBlanks VBlanks without one (a game that does not swap, a loading
// screen), so a paused swap never leaves the pose stale for long. Emulation thread only.

#pragma once

namespace PSXR {

class FrameLatch
{
public:
  static constexpr int kMaxVBlanks = 4;

  /// The game swapped its display buffer: a frame ended. True: apply the pose now.
  bool OnSwap() noexcept
  {
    vblanks_ = 0;
    return true;
  }
  /// A VBlank. True: no swap for kMaxVBlanks VBlanks, apply the pose now.
  bool OnVBlank() noexcept
  {
    if (++vblanks_ < kMaxVBlanks)
      return false;
    vblanks_ = 0;
    return true;
  }

private:
  int vblanks_ = 0;
};

} // namespace PSXR
