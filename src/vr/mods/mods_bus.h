// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR mods: between the VR menu's Mods tab (Azahar VR's, shared: src/vr_shared/frame_xr/menu/
// mods_tab.h) and the mods service (mods_service.h, its own thread). Azahar's pair is
// FrameXr::SetInGameMenuCheats / SetInGameMenuModsList / SetInGameMenuTextures (the Qt side's
// model) and MenuCommand (the menu's requests); this is the same for PSXR: the service publishes
// the newest ModsTabModel, the menu sends what was pressed. Both ways only copy under a lock.

#pragma once

#include <cstdint>
#include <atomic>
#include <deque>
#include <vector>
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
    // PSXR next-files: Azahar's Add Cheat and Install from Zip (its file browser, model.zip)
    AddCheat,       ///< text: the name, '\n', the code as typed
    InstallFromZip, ///< value: ZipTarget | kZipPerGame; text: Shaders: the custom shader now
    ZipBrowse,      ///< text: a folder
    ZipPick,        ///< text: a file
    ZipChoose,      ///< value: zip.choices' index
    ZipDialog,      ///< value: 1 confirm
    ZipClose,
    // PSXR next-files: Azahar's Preload, its memguard question first
    AskPreload, ///< "Preload Textures?" with this moment's numbers (preload_budget.h)
    Preload,    ///< value: 1 on (the question's Turn On), 0 off
    // PSXR next-optimize: Azahar's Optimize for Frame (a pack's page: its MenuCommands)
    OpenTextureParts,   ///< text: the pack's id (the page; the nudge's Optimize too)
    OptimizePack,       ///< text: the page's pack (the service asks first)
    OptimizeStop,       ///< text: the page's pack
    UseOriginalPack,    ///< text: the page's pack
    RemoveOriginalPack, ///< text: the page's pack (the service asks first)
    // Azahar's texparts: the page's rows
    TexturePart,      ///< value: the row clicked (a checkbox or a radio button)
    MoveTexturePart,  ///< value: the row; text: "up" or "down"
    TexturePartsAll,  ///< value: 1 All On, 0 All Off
    // Azahar's texlayers: Enabled Textures' rows
    TextureLayer,     ///< value: the row (its checkbox)
    MoveTextureLayer, ///< value: the row; text: "up" or "down"
    TurnBackOn,       ///< the "Turned Off" notice: value: 1 on again, 0 it is dismissed (Flat's OK)
};

/// InstallFromZip's value: the shader picked for the game (Azahar's MenuRequest per_game).
constexpr int kZipPerGame = 0x100;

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
    /// PSXR next-files: the service's toasts (Azahar's ShowToastText from frame_mods.cpp), for the
    /// shell to show whether the menu is open or not.
    void Toast(std::string text, bool long_time = true);
    struct ToastText {
        std::string text;
        bool long_time = true;
    };
    std::vector<ToastText> TakeToasts();
    /// Azahar's crash guard notice in VR (its open_menu hook): the shell opens the menu, which
    /// shows the Mods tab for it.
    void AskOpenMenu();
    bool TakeOpenMenu();
    /// PSXR next-files: Install from Zip's Custom Shader (Azahar's shader_selected_cb): the file
    /// picked, for the shell to keep as the shader (on its thread, with the game it knows).
    struct ShaderPick {
        std::string path;
        bool per_game = false;
    };
    void PickShader(ShaderPick pick);
    std::vector<ShaderPick> TakeShaderPicks();
    /// PSXR next-optimize: the menu draws a frame (Azahar's menu_open_source, for the converter's
    /// jobs: Convert::JobsFor); MenuOpen: one came in the last second.
    void MenuShown();
    bool MenuOpen() const;

private:
    mutable std::mutex mutex;
    Menu::ModsTabModel model;
    TabCaps caps;
    uint64_t serial = 0;
    std::deque<Request> requests;
    std::vector<ToastText> toasts;
    std::atomic<bool> open_menu{false};
    std::vector<ShaderPick> shader_picks;
    void (*waker)(void*) = nullptr;
    void* waker_arg = nullptr;
    std::atomic<int64_t> menu_shown_ms{-1};
};

/// The one bus of the process (one game, one menu).
Bus& TheBus();

} // namespace PSXR::VR::Mods
