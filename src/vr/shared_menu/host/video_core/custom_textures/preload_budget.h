// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-memory: what the shared memory watch (src/vr_shared/frame_xr/mem_watch.h) reads at
// Azahar VR's path: PSXR's port of Azahar's preload budget (src/vr/mods/preload_budget.h, the same
// cgroup parsing and GB texts), under Azahar's namespace.

#pragma once

#include "vr/mods/preload_budget.h"

namespace VideoCore {
namespace PreloadBudget = ::PSXR::VR::Mods::PreloadBudget;
} // namespace VideoCore
