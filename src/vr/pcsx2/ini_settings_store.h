// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR desktop: the settings store (vr/settings_store.h) kept in PCSX2's INI files, for pcsx2-qt,
// where the VR menu and the Qt pages run in one process. A key "VR/screen_distance" is
// [VR] screen_distance in PCSX2.ini (the base layer of its LayeredSettingsInterface); a game's own
// value "Game/<serial>/VR/screen_distance" is the same key in that game's INI (gamesettings/,
// what the game's Properties window edits). "GameList/Paths" and "GameList/RecursivePaths" are
// PCSX2's own string lists, one folder a line in the store.
//
// Values are kept in memory: a read is a map lookup after the first read of a section, a change
// reaches the subscribers at once on the caller's thread, and the INI is written behind it by the
// backend (pcsx2-qt posts it to the Qt thread and writes through the game's open Properties
// window when there is one, so two copies of one INI never overwrite each other).

#pragma once

#include <functional>
#include <map>
#include <optional>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "vr/settings_store.h"

class SettingsInterface;

namespace PSXR::VR::Pcsx2 {

/// Where the INI files are. `game` empty: the global one (PCSX2.ini's base layer).
class IniBackend {
public:
    virtual ~IniBackend() = default;
    /// Runs `read` on the INI now, on the caller's thread, under whatever lock it needs. A game
    /// with no INI yet: `read` is not called.
    virtual void Read(const std::string& game, const std::function<void(const SettingsInterface&)>& read) = 0;
    /// Runs `write` on the INI and saves it. May run later and on another thread, but in the order
    /// asked.
    virtual void Write(const std::string& game, std::function<void(SettingsInterface&)> write) = 0;
};

class IniSettingsStore final : public SettingsStore {
public:
    explicit IniSettingsStore(IniBackend& backend);

    bool Get(const std::string& key, SettingValue* out) const override;
    void Set(const std::string& key, const SettingValue& value) override;
    void SetDefault(const std::string& key, const SettingValue& value) override;
    void Erase(const std::string& key) override;
    int Subscribe(const std::string& key, ChangeCallback callback) override;
    void Unsubscribe(int id) override;

    /// The INI changed under the store (PCSX2's own Game List page added a folder, a game's
    /// Properties window was cleared): the section is read again and what changed is told.
    void Reload(const std::string& game, const std::string& section);

    /// "Game/<game>/<section>/<name>" -> game, section, name; "<section>/<name>" -> "", section,
    /// name. False: no section.
    static bool SplitKey(const std::string& key, std::string* game, std::string* section, std::string* name);
    /// INI text -> a value: true/false, an integer, a number, else the text (SetFromText's rules).
    static SettingValue FromText(const std::string& text);
    /// Keys kept as PCSX2 string lists (GameList/Paths): one item a line in the store.
    static bool IsList(const std::string& section, const std::string& name);

private:
    struct Subscriber {
        int id;
        std::string key;
        ChangeCallback callback;
    };
    using Section = std::pair<std::string, std::string>; // game, section

    /// Reads a section into `values` the first time (under `mutex`).
    void Load(const std::string& game, const std::string& section) const;
    std::map<std::string, SettingValue> ReadSection(const std::string& game, const std::string& section) const;
    void Persist(const std::string& key, const SettingValue* value);
    std::vector<ChangeCallback> CallbacksFor(const std::string& key) const;

    IniBackend& backend;
    mutable std::recursive_mutex mutex;
    mutable std::map<std::string, SettingValue> values;
    mutable std::set<Section> loaded;
    std::map<std::string, SettingValue> defaults;
    std::vector<Subscriber> subscribers;
    int next_id = 1;
};

} // namespace PSXR::VR::Pcsx2
