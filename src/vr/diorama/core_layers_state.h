// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR diorama: what the running core says of a 2D game's layers (DioramaOptions writes it, the
// menu locks the Diorama's rows by it). Header only: the menu library links no VR module.

#pragma once

#include <atomic>

namespace PSXR::VR::Diorama {

enum class CoreLayersState : int {
    None = 0, ///< no core, or a core without psxr_layers / `<prefix>_has_3d`
    Has3D,    ///< `<prefix>_has_3d` true: Geometry 3D / Z-Buffer 3D are the game's
    Is2D,     ///< `<prefix>_has_3d` false and psxr_layers there: the Diorama is offered
};

/// The running core's state (any thread).
inline std::atomic<int>& CoreState() {
    static std::atomic<int> state{static_cast<int>(CoreLayersState::None)};
    return state;
}
inline CoreLayersState CurrentCoreState() {
    return static_cast<CoreLayersState>(CoreState().load(std::memory_order_relaxed));
}

} // namespace PSXR::VR::Diorama
