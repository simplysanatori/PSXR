// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR mods: between the VR menu's Mods tab (Azahar VR's, shared: src/vr_shared/frame_xr/menu/
// mods_tab.h) and the mods service (mods_service.h, its own thread). Azahar's pair is
// FrameXr::SetInGameMenuCheats / SetInGameMenuModsList / SetInGameMenuTextures (the Qt side's
// model) and MenuCommand (the menu's requests); this is the same for PSXR: the service publishes
// the newest ModsTabModel, the menu sends what was pressed. Both ways only copy under a lock.

#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>
#include <string>

#include "frame_xr/menu/mods_tab.h"

namespace PSXR::VR::Mods {

namespace Menu = FrameXr::Menu;

/// Azahar's MenuCommand values the Mods tab sends (frame_xr.h), those PSXR has.
enum class Command : uint8_t {
    ToggleCheat,        ///< value: the cheat's index
    DownloadCheats,
    LoadModCatalog,     ///< Install Mods opened, or Retry
    InstallMod,         ///< text: id; value: kAnyway* bits
    CancelModInstall,
    SetModActive,       ///< text: id; value: 1 on
    RemoveMod,          ///< text: id
    ModsDialog,         ///< value: 1 confirm
    TexturesShown,
    LoadPackDownloads,
    DownloadPack,       ///< text: id
    CancelPackDownload,
    DeletePack,         ///< text: id (the service asks first)
    SelectTexturePack,  ///< text: id; value: 1 on
    TexturesDialog,     ///< value: 1 confirm
    CustomTextures,     ///< value: 1 on (Azahar's is a setting the menu writes; PSXR's is the core's)
    OpenUrl,            ///< text: a link the model showed
};

const char* CommandName(Command c);

struct Request {
    Command command = Command::LoadModCatalog;
    std::string text;
    int value = 0;
};

/// What the running game's Mods tab has (the shared menu's CoreCaps bits): the service says.
struct TabCaps {
    bool game = false;        ///< a game runs that the service knows (the tab shows)
    bool cheats_download = false; ///< Download Cheats (PS1 and PSP: libretro-database's)
    bool mods = false;        ///< the Mods segment
    bool textures = false;    ///< the Textures segment
    bool reload = false;      ///< Restart starts the game again from its file (a disc patch waits)
    bool operator==(const TabCaps&) const = default;
};

class Bus {
public:
    /// The service: the model the menu shows from now on.
    void Publish(const Menu::ModsTabModel& model, const TabCaps& caps);
    /// The menu: the newest model and caps.
    void Read(Menu::ModsTabModel* model, TabCaps* caps) const;
    uint64_t Serial() const;

    /// The menu: a request (any thread).
    void Send(Request request);
    /// The service: what was pressed since the last call.
    std::deque<Request> Take();
    /// The service waits on it for requests.
    void SetWaker(void (*wake)(void*), void* arg);

private:
    mutable std::mutex mutex;
    Menu::ModsTabModel model;
    TabCaps caps;
    uint64_t serial = 0;
    std::deque<Request> requests;
    void (*waker)(void*) = nullptr;
    void* waker_arg = nullptr;
};

/// The one bus of the process (one game, one menu).
Bus& TheBus();

} // namespace PSXR::VR::Mods
