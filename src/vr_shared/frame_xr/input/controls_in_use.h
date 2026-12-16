// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#pragma once

#include <atomic>
#include <cstdint>
#include "common/frame_product.h"
#include "frame_xr/input/controller_names.h"

// AzaharVR: which controllers the texts that name controls (tooltips, messages) are for. Light
// enough for the pure menu library: no settings, no bindings.
namespace FrameXr::Input {

/// The runtime has reported a controller profile (the XR thread sets it).
inline std::atomic<bool> g_profile_seen{false};
/// The scheme in use is not the Steam Frame's (the XR thread sets it with g_active_scheme).
inline std::atomic<bool> g_pc_scheme_active{Common::FrameProduct::kQuest};

/// Whether texts that name controls name the Quest, XR Elite and Index controllers' (grips L and
/// R, Move Screens, the Menu role's chords) rather than the Steam Frame's. The Frame's build:
/// never; the Quest build: always; a PC build: by the Controllers setting (`controller_type`),
/// and for Automatic by the controllers in use, the PC ones until the runtime has said which.
inline bool PcControlsInUse(uint32_t controller_type) {
    if (!Common::FrameProduct::kHasControllerSchemes) {
        return false;
    }
    if (Common::FrameProduct::kQuest) {
        return true;
    }
    switch (static_cast<ControllerType>(controller_type)) {
    case ControllerType::SteamFrame:
        return false;
    case ControllerType::MetaQuest:
    case ControllerType::ValveIndex:
    case ControllerType::ViveFocus3:
        return true;
    default:
        return !g_profile_seen.load(std::memory_order_relaxed) ||
               g_pc_scheme_active.load(std::memory_order_relaxed);
    }
}

} // namespace FrameXr::Input
