// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR display: the hand-off between Dynamic Resolution (Azahar VR's dynamic_resolution.h
// Controller, the display lane, in the session) and the cores' Internal Resolution (the picture
// lane). The controller decides how many steps the internal resolution is down from its ceiling
// (the setting plus Immersive's steps), never under the setting (kFloorAtSetting): only the
// Immersive steps come off. The picture lane applies setting + immersive_steps - Drop() and says
// when a factor took effect (the controller measures a step only from then on).
//
// Until the controller runs Drop() is 0 (VR/dynamic_resolution off, or no session).

#pragma once

#include <atomic>
#include <functional>
#include <mutex>

namespace PSXR::VR::DynamicResolution {

namespace Detail {
inline std::atomic<int> g_drop{0};
inline std::atomic<int> g_applied{0};
inline std::mutex g_mutex;
inline std::function<void(int)> g_changed;
} // namespace Detail

/// Steps under the ceiling now (0: none). Any thread.
inline int Drop() {
    return Detail::g_drop.load(std::memory_order_relaxed);
}

/// The picture lane: `changed(drop)` runs (on the XR thread) whenever Drop() changes; empty to
/// stop. Any thread.
inline void SetChanged(std::function<void(int)> changed) {
    std::scoped_lock lock{Detail::g_mutex};
    Detail::g_changed = std::move(changed);
}

/// The picture lane: the factor (setting + immersive_steps - drop) the core now draws at. Any
/// thread.
inline void Applied(int factor) {
    Detail::g_applied.store(factor, std::memory_order_relaxed);
}
inline int AppliedFactor() {
    return Detail::g_applied.load(std::memory_order_relaxed);
}

/// The display lane's controller: a new drop. The XR thread.
inline void SetDrop(int drop) {
    if (Detail::g_drop.exchange(drop, std::memory_order_relaxed) == drop) {
        return;
    }
    std::function<void(int)> changed;
    {
        std::scoped_lock lock{Detail::g_mutex};
        changed = Detail::g_changed;
    }
    if (changed) {
        changed(drop);
    }
}

} // namespace PSXR::VR::DynamicResolution
