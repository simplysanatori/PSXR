// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/mods_bus.h"

namespace PSXR::VR::Mods {

const char* CommandName(Command c) {
    switch (c) {
    case Command::ToggleCheat: return "ToggleCheat";
    case Command::DownloadCheats: return "DownloadCheats";
    case Command::LoadModCatalog: return "LoadModCatalog";
    case Command::InstallMod: return "InstallMod";
    case Command::CancelModInstall: return "CancelModInstall";
    case Command::SetModActive: return "SetModActive";
    case Command::RemoveMod: return "RemoveMod";
    case Command::ModsDialog: return "ModsDialog";
    case Command::TexturesShown: return "TexturesShown";
    case Command::LoadPackDownloads: return "LoadPackDownloads";
    case Command::DownloadPack: return "DownloadPack";
    case Command::CancelPackDownload: return "CancelPackDownload";
    case Command::DeletePack: return "DeletePack";
    case Command::SelectTexturePack: return "SelectTexturePack";
    case Command::TexturesDialog: return "TexturesDialog";
    case Command::CustomTextures: return "CustomTextures";
    case Command::OpenUrl: return "OpenUrl";
    case Command::AddCheat: return "AddCheat";
    case Command::InstallFromZip: return "InstallFromZip";
    case Command::ZipBrowse: return "ZipBrowse";
    case Command::ZipPick: return "ZipPick";
    case Command::ZipChoose: return "ZipChoose";
    case Command::ZipDialog: return "ZipDialog";
    case Command::ZipClose: return "ZipClose";
    case Command::AskPreload: return "AskPreload";
    case Command::Preload: return "Preload";
    }
    return "?";
}

void Bus::Publish(const Menu::ModsTabModel& m, const TabCaps& c) {
    std::scoped_lock lock{mutex};
    if (m == model && c == caps) {
        return;
    }
    model = m;
    caps = c;
    serial++;
}

void Bus::Read(Menu::ModsTabModel* m, TabCaps* c) const {
    std::scoped_lock lock{mutex};
    if (m) {
        *m = model;
    }
    if (c) {
        *c = caps;
    }
}

uint64_t Bus::Serial() const {
    std::scoped_lock lock{mutex};
    return serial;
}

void Bus::Send(Request request) {
    void (*wake)(void*) = nullptr;
    void* arg = nullptr;
    {
        std::scoped_lock lock{mutex};
        requests.push_back(std::move(request));
        wake = waker;
        arg = waker_arg;
    }
    if (wake) {
        wake(arg);
    }
}

std::deque<Request> Bus::Take() {
    std::scoped_lock lock{mutex};
    return std::exchange(requests, {});
}

void Bus::Toast(std::string text, bool long_time) {
    std::scoped_lock lock{mutex};
    toasts.push_back({std::move(text), long_time});
}

void Bus::PickShader(ShaderPick pick) {
    std::scoped_lock lock{mutex};
    shader_picks.push_back(std::move(pick));
}

std::vector<Bus::ShaderPick> Bus::TakeShaderPicks() {
    std::scoped_lock lock{mutex};
    return std::exchange(shader_picks, {});
}

std::vector<Bus::ToastText> Bus::TakeToasts() {
    std::scoped_lock lock{mutex};
    return std::exchange(toasts, {});
}

void Bus::SetWaker(void (*wake)(void*), void* arg) {
    std::scoped_lock lock{mutex};
    waker = wake;
    waker_arg = arg;
}

Bus& TheBus() {
    static Bus bus;
    return bus;
}

} // namespace PSXR::VR::Mods
