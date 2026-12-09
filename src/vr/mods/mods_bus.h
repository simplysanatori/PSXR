// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: between the VR menu's Mods tab (the XR thread) and the mods service (its own thread),
// as Azahar's FrameXr::SetInGameMenuCheats / MenuCommand pair: the service publishes the newest
// model, the menu sends what was pressed. Both ways only copy under a lock; nobody waits.

#pragma once

#include <deque>
#include <mutex>
#include <string>

#include "vr/mods/mods_view.h"

namespace PSXR::VR::Mods {

enum class Command : uint8_t {
    DownloadCheats,
    SetCheat,      ///< index, on
    LoadCatalog,   ///< Install Mods or Download Packs opened (one fetch a run)
    InstallMod,    ///< id
    SetMod,        ///< id, on
    RemoveMod,     ///< id
    SetCustomTextures, ///< on
    SetPreload,    ///< on
    SetPack,       ///< id, on
    AskDeletePack, ///< id: the service asks first (ModsModel::dialog)
    DownloadPack,  ///< id (asks first when it is big)
    CancelPack,    ///< id
    DialogConfirm,
    DialogCancel,
};

struct CommandMsg {
    Command command;
    int index = -1;
    bool on = false;
    std::string id;
};

class Bus {
public:
    /// The service: the model the menu shows from now on (its serial raised).
    void Publish(ModsModel model);
    /// The menu: the newest model if it is newer than `serial`.
    bool Newer(uint64_t serial, ModsModel* out) const;

    void Send(CommandMsg msg);
    /// The service: what was pressed since the last call.
    std::deque<CommandMsg> Take();

private:
    mutable std::mutex mutex;
    ModsModel model;
    uint64_t serial = 0;
    std::deque<CommandMsg> commands;
};

/// The one bus of the process (one game, one menu).
Bus& TheBus();

} // namespace PSXR::VR::Mods
