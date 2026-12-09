// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/pcsx2/ini_settings_store.h"

#include <algorithm>
#include <cstdlib>
#include <sstream>

#include "common/SettingsInterface.h"

namespace PSXR::VR::Pcsx2 {

namespace {
std::vector<std::string> Lines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty()) {
            out.push_back(line);
        }
    }
    return out;
}
} // namespace

IniSettingsStore::IniSettingsStore(IniBackend& backend_) : backend(backend_) {}

bool IniSettingsStore::SplitKey(const std::string& key, std::string* game, std::string* section,
                                std::string* name) {
    std::string rest = key;
    game->clear();
    if (rest.rfind("Game/", 0) == 0) {
        const auto slash = rest.find('/', 5);
        if (slash == std::string::npos || slash == 5) {
            return false;
        }
        *game = rest.substr(5, slash - 5);
        rest = rest.substr(slash + 1);
    }
    const auto slash = rest.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 == rest.size()) {
        return false;
    }
    *section = rest.substr(0, slash);
    *name = rest.substr(slash + 1);
    return true;
}

SettingValue IniSettingsStore::FromText(const std::string& text) {
    if (text == "true" || text == "false") {
        return text == "true";
    }
    char* end = nullptr;
    const long long i = std::strtoll(text.c_str(), &end, 10);
    if (!text.empty() && end && *end == '\0') {
        return static_cast<int64_t>(i);
    }
    const double d = std::strtod(text.c_str(), &end);
    if (!text.empty() && end && *end == '\0') {
        return d;
    }
    return text;
}

bool IniSettingsStore::IsList(const std::string& section, const std::string& name) {
    return section == "GameList" && (name == "Paths" || name == "RecursivePaths");
}

std::map<std::string, SettingValue> IniSettingsStore::ReadSection(const std::string& game,
                                                                  const std::string& section) const {
    std::map<std::string, SettingValue> out;
    const std::string prefix = (game.empty() ? std::string() : "Game/" + game + "/") + section + "/";
    backend.Read(game, [&](const SettingsInterface& ini) {
        std::map<std::string, std::string> lists;
        for (const auto& [name, text] : ini.GetKeyValueList(section.c_str())) {
            if (IsList(section, name)) {
                std::string& list = lists[name];
                list += (list.empty() ? "" : "\n") + text;
            } else {
                out[prefix + name] = FromText(text);
            }
        }
        for (auto& [name, list] : lists) {
            out[prefix + name] = std::move(list);
        }
    });
    return out;
}

void IniSettingsStore::Load(const std::string& game, const std::string& section) const {
    if (!loaded.insert({game, section}).second) {
        return;
    }
    for (auto& [key, value] : ReadSection(game, section)) {
        values.emplace(key, std::move(value)); // a value set before the load stays
    }
}

bool IniSettingsStore::Get(const std::string& key, SettingValue* out) const {
    std::string game, section, name;
    std::scoped_lock lock{mutex};
    if (SplitKey(key, &game, &section, &name)) {
        Load(game, section);
    }
    if (const auto it = values.find(key); it != values.end()) {
        *out = it->second;
        return true;
    }
    if (const auto it = defaults.find(key); it != defaults.end()) {
        *out = it->second;
        return true;
    }
    return false;
}

std::vector<SettingsStore::ChangeCallback> IniSettingsStore::CallbacksFor(const std::string& key) const {
    std::vector<ChangeCallback> callbacks;
    for (const Subscriber& s : subscribers) {
        if (s.key.empty() || s.key == key) {
            callbacks.push_back(s.callback);
        }
    }
    return callbacks;
}

void IniSettingsStore::Persist(const std::string& key, const SettingValue* value) {
    std::string game, section, name;
    if (!SplitKey(key, &game, &section, &name)) {
        return; // no section: kept in memory only
    }
    std::optional<SettingValue> copy;
    if (value) {
        copy = *value;
    }
    backend.Write(game, [section, name, copy](SettingsInterface& ini) {
        const char* s = section.c_str();
        const char* k = name.c_str();
        if (!copy) {
            ini.DeleteValue(s, k);
        } else if (IsList(section, name)) {
            const std::string* text = std::get_if<std::string>(&*copy);
            ini.SetStringList(s, k, text ? Lines(*text) : std::vector<std::string>{});
        } else if (const bool* b = std::get_if<bool>(&*copy)) {
            ini.SetBoolValue(s, k, *b);
        } else if (const int64_t* i = std::get_if<int64_t>(&*copy)) {
            // PCSX2's INI has no 64-bit integers; the store's are small (choices, steps).
            ini.SetStringValue(s, k, std::to_string(*i).c_str());
        } else {
            ini.SetStringValue(s, k, ToText(*copy).c_str());
        }
    });
}

void IniSettingsStore::Set(const std::string& key, const SettingValue& value) {
    std::vector<ChangeCallback> callbacks;
    {
        std::string game, section, name;
        std::scoped_lock lock{mutex};
        if (SplitKey(key, &game, &section, &name)) {
            Load(game, section);
        }
        auto it = values.find(key);
        const auto def = defaults.find(key);
        const SettingValue* before =
            it != values.end() ? &it->second : (def != defaults.end() ? &def->second : nullptr);
        const bool same = before && *before == value;
        const bool had_own = it != values.end();
        values[key] = value;
        if (same && had_own) {
            return;
        }
        // Written under the lock, so the INI gets the changes in the order the store got them.
        Persist(key, &value);
        if (same) {
            return; // the default made a value of its own: nothing shows a change
        }
        callbacks = CallbacksFor(key);
    }
    for (const ChangeCallback& cb : callbacks) {
        cb(key, value);
    }
}

void IniSettingsStore::SetDefault(const std::string& key, const SettingValue& value) {
    std::scoped_lock lock{mutex};
    defaults[key] = value;
}

void IniSettingsStore::Erase(const std::string& key) {
    std::vector<ChangeCallback> callbacks;
    SettingValue now;
    {
        std::string game, section, name;
        std::scoped_lock lock{mutex};
        if (SplitKey(key, &game, &section, &name)) {
            Load(game, section);
        }
        const auto it = values.find(key);
        if (it == values.end()) {
            return;
        }
        // As MemorySettingsStore: a key with no default (a game's own value) tells its
        // subscribers the value it had, so they read what applies now.
        const auto def = defaults.find(key);
        now = def != defaults.end() ? def->second : it->second;
        values.erase(it);
        Persist(key, nullptr);
        callbacks = CallbacksFor(key);
    }
    for (const ChangeCallback& cb : callbacks) {
        cb(key, now);
    }
}

void IniSettingsStore::Reload(const std::string& game, const std::string& section) {
    std::vector<std::pair<std::string, SettingValue>> changed;
    std::vector<Subscriber> subs;
    {
        std::scoped_lock lock{mutex};
        std::map<std::string, SettingValue> fresh = ReadSection(game, section);
        loaded.insert({game, section});
        const std::string prefix = (game.empty() ? std::string() : "Game/" + game + "/") + section + "/";
        for (auto it = values.begin(); it != values.end();) {
            if (it->first.rfind(prefix, 0) == 0 && !fresh.contains(it->first)) {
                const auto def = defaults.find(it->first);
                changed.emplace_back(it->first, def != defaults.end() ? def->second : it->second);
                it = values.erase(it);
            } else {
                ++it;
            }
        }
        for (auto& [key, value] : fresh) {
            const auto it = values.find(key);
            if (it == values.end() || !(it->second == value)) {
                changed.emplace_back(key, value);
                values[key] = std::move(value);
            }
        }
        subs = subscribers;
    }
    for (const auto& [key, value] : changed) {
        for (const Subscriber& s : subs) {
            if (s.key.empty() || s.key == key) {
                s.callback(key, value);
            }
        }
    }
}

int IniSettingsStore::Subscribe(const std::string& key, ChangeCallback callback) {
    std::scoped_lock lock{mutex};
    const int id = next_id++;
    subscribers.push_back({id, key, std::move(callback)});
    return id;
}

void IniSettingsStore::Unsubscribe(int id) {
    std::scoped_lock lock{mutex};
    std::erase_if(subscribers, [id](const Subscriber& s) { return s.id == id; });
}

} // namespace PSXR::VR::Pcsx2
