// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR: PSXR's own frame_xr/frame_xr.h for the shared files that show a toast
// (src/vr_shared/frame_xr/optimize_run.cpp). src/vr/dynamic_res.cpp keeps the text for the shell,
// which shows it (DynamicRes::TakeToast).

#pragma once

#include <cstdint>
#include <string>

#include "vr/menu/toast_fit.h"

namespace FrameXr {

/// The running game's id for the remembered levels (0: none).
uint64_t GameTitleId();
/// Any thread: the shell shows it at its next frame.
void ShowToastText(const std::string& text, ToastTime time);

} // namespace FrameXr
