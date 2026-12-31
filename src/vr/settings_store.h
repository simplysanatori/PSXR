// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR VR: the one settings store the VR menu and the Qt pages share (PLAN.md, "Menus: VR and
// Qt"). Values by key, with change callbacks: a change from either side reaches the other at once
// (the callback posts a job to its own thread; nobody polls). The next lane puts one settings
// table on top (Boto VR's MenuSettings idea: key, label, choices, tooltip, default) that makes
// both the VR rows and the Qt pages; this store holds the values and knows nothing of rows.
//
// Keys are "<Section>/<name>", the sections PLAN.md names ("VR", "PS1", "PSP"; PS2 keeps PCSX2's
// own sections). The VR module's own keys are in vr/settings_keys.h. Persisting (PCSX2's
// LayeredSettingsInterface, per-game INI) is a backend behind this interface, not part of it.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <mutex>
#include <string>
#include <variant>
#include <vector>

namespace PSXR::VR {

using SettingValue = std::variant<bool, int64_t, double, std::string>;

class SettingsStore {
public:
    using ChangeCallback = std::function<void(const std::string& key, const SettingValue& value)>;

    virtual ~SettingsStore() = default;

    /// The value, or nothing if the key was never set and has no default.
    virtual bool Get(const std::string& key, SettingValue* out) const = 0;
    /// Sets a value; callbacks for the key run on the caller's thread after the store changed,
    /// outside its lock, only when the value differs.
    virtual void Set(const std::string& key, const SettingValue& value) = 0;
    /// The value used while a key has none of its own (the settings table's defaults).
    virtual void SetDefault(const std::string& key, const SettingValue& value) = 0;
    /// The key's own value goes (a game's value back to the global one); callbacks get the
    /// default, if the key has one, else the value it had (read the store for what applies now).
    virtual void Erase(const std::string& key) = 0;

    /// `key` empty: every key. Returns an id for Unsubscribe.
    virtual int Subscribe(const std::string& key, ChangeCallback callback) = 0;
    virtual void Unsubscribe(int id) = 0;

    // Typed reads: the default when missing or of another type (an int read as a double works).
    bool GetBool(const std::string& key, bool fallback) const;
    int64_t GetInt(const std::string& key, int64_t fallback) const;
    double GetDouble(const std::string& key, double fallback) const;
    std::string GetString(const std::string& key, const std::string& fallback) const;
};

/// The store in memory (the host's, and the tests'). Thread-safe.
class MemorySettingsStore final : public SettingsStore {
public:
    bool Get(const std::string& key, SettingValue* out) const override;
    void Set(const std::string& key, const SettingValue& value) override;
    void SetDefault(const std::string& key, const SettingValue& value) override;
    void Erase(const std::string& key) override;
    int Subscribe(const std::string& key, ChangeCallback callback) override;
    void Unsubscribe(int id) override;

    /// "key=value" from the command line: true/false, an integer, a number, else a string.
    bool SetFromText(const std::string& assignment);
    /// Every value of its own (not the defaults), for a backend that saves them.
    std::map<std::string, SettingValue> Values() const;

private:
    struct Subscriber {
        int id;
        std::string key;
        ChangeCallback callback;
    };
    mutable std::mutex mutex;
    std::map<std::string, SettingValue> values;
    std::map<std::string, SettingValue> defaults;
    std::vector<Subscriber> subscribers;
    int next_id = 1;
};

/// PSXR android: the store kept in an INI file between runs ("[VR]" then "audio_volume=80"; a key's
/// section is its text before the first '/'; strings in quotes, '\\', '\n', '"' and a name's '='
/// escaped). Read by Open, written whole (to a new file, then renamed) after every change. With
/// no file it is the memory store. Thread-safe.
class IniFileSettingsStore final : public SettingsStore {
public:
    IniFileSettingsStore();
    ~IniFileSettingsStore() override;
    /// Reads `path` (a missing file is an empty store) and saves there from now on. False: the
    /// file is there and could not be read (the store keeps what it had and still saves there).
    bool Open(const std::string& path);
    const std::string& Path() const { return path; }

    bool Get(const std::string& key, SettingValue* out) const override { return memory.Get(key, out); }
    void Set(const std::string& key, const SettingValue& value) override { memory.Set(key, value); }
    void SetDefault(const std::string& key, const SettingValue& value) override { memory.SetDefault(key, value); }
    void Erase(const std::string& key) override { memory.Erase(key); }
    int Subscribe(const std::string& key, ChangeCallback callback) override {
        return memory.Subscribe(key, std::move(callback));
    }
    void Unsubscribe(int id) override { memory.Unsubscribe(id); }
    bool SetFromText(const std::string& assignment) { return memory.SetFromText(assignment); }
    std::map<std::string, SettingValue> Values() const { return memory.Values(); }

    /// The file's text for these values, and back (tests).
    static std::string Format(const std::map<std::string, SettingValue>& values);
    static std::map<std::string, SettingValue> Parse(const std::string& text);

private:
    bool Save() const;

    MemorySettingsStore memory;
    std::string path;
    int save_id = 0;
    mutable std::mutex save_mutex;
};

/// The value as text (logs, the INI backend later).
std::string ToText(const SettingValue& value);
/// A number as 0.1.0 wrote it where the system uses a decimal comma ("1,5"), else nothing. GetDouble
/// reads it too, so those settings survive the update.
std::optional<double> CommaNumber(const std::string& text);

/// The key of a game's own value: "Game/<game>/<key>" ("Game/SLUS-20946/VR/aspect_ratio").
/// `game` is the disc's serial, or the file's name where the disc has none (vr/shell/disc_id.h).
/// The one place this format is made: the menu's settings table and the session read it.
std::string PerGameKey(const std::string& key, const std::string& game);
/// What a setting is for a game: its own value, else the global one, else `fallback`. No game
/// (empty): the global one. The one place this order is made.
double DoubleFor(const SettingsStore& settings, const std::string& game, const std::string& key,
                 double fallback);
int64_t IntFor(const SettingsStore& settings, const std::string& game, const std::string& key,
               int64_t fallback);
bool BoolFor(const SettingsStore& settings, const std::string& game, const std::string& key,
             bool fallback);
std::string StringFor(const SettingsStore& settings, const std::string& game,
                      const std::string& key, const std::string& fallback);
/// Immersive Mode is each game's own choice, never a value for every game (owner, 2026-12-17: a
/// game never given it starts on the screen). No game: off.
bool ImmersiveModeOn(const SettingsStore& settings, const std::string& game);
/// The game's own Game Type (Keys::kGameType; Auto without one).
int GameTypeOf(const SettingsStore& settings, const std::string& game);

} // namespace PSXR::VR
