// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/settings_store.h"

#include <algorithm>
#include <cstdlib>
#include <cstdio>

namespace PSXR::VR {

bool SettingsStore::GetBool(const std::string& key, bool fallback) const {
    SettingValue v;
    if (!Get(key, &v)) {
        return fallback;
    }
    if (const bool* b = std::get_if<bool>(&v)) {
        return *b;
    }
    if (const int64_t* i = std::get_if<int64_t>(&v)) {
        return *i != 0;
    }
    return fallback;
}

int64_t SettingsStore::GetInt(const std::string& key, int64_t fallback) const {
    SettingValue v;
    if (!Get(key, &v)) {
        return fallback;
    }
    if (const int64_t* i = std::get_if<int64_t>(&v)) {
        return *i;
    }
    if (const bool* b = std::get_if<bool>(&v)) {
        return *b ? 1 : 0;
    }
    return fallback;
}

double SettingsStore::GetDouble(const std::string& key, double fallback) const {
    SettingValue v;
    if (!Get(key, &v)) {
        return fallback;
    }
    if (const double* d = std::get_if<double>(&v)) {
        return *d;
    }
    if (const int64_t* i = std::get_if<int64_t>(&v)) {
        return static_cast<double>(*i);
    }
    return fallback;
}

std::string SettingsStore::GetString(const std::string& key, const std::string& fallback) const {
    SettingValue v;
    if (!Get(key, &v)) {
        return fallback;
    }
    if (const std::string* s = std::get_if<std::string>(&v)) {
        return *s;
    }
    return fallback;
}

bool MemorySettingsStore::Get(const std::string& key, SettingValue* out) const {
    std::scoped_lock lock{mutex};
    auto it = values.find(key);
    if (it == values.end()) {
        it = defaults.find(key);
        if (it == defaults.end()) {
            return false;
        }
    }
    *out = it->second;
    return true;
}

void MemorySettingsStore::Set(const std::string& key, const SettingValue& value) {
    std::vector<ChangeCallback> callbacks;
    {
        std::scoped_lock lock{mutex};
        auto it = values.find(key);
        const auto def = defaults.find(key);
        const SettingValue* before =
            it != values.end() ? &it->second : (def != defaults.end() ? &def->second : nullptr);
        if (before && *before == value) {
            values[key] = value;
            return;
        }
        values[key] = value;
        for (const Subscriber& s : subscribers) {
            if (s.key.empty() || s.key == key) {
                callbacks.push_back(s.callback);
            }
        }
    }
    for (const ChangeCallback& cb : callbacks) {
        cb(key, value);
    }
}

void MemorySettingsStore::SetDefault(const std::string& key, const SettingValue& value) {
    std::scoped_lock lock{mutex};
    defaults[key] = value;
}

void MemorySettingsStore::Erase(const std::string& key) {
    std::vector<ChangeCallback> callbacks;
    SettingValue now;
    {
        std::scoped_lock lock{mutex};
        const auto it = values.find(key);
        if (it == values.end()) {
            return;
        }
        // PSXR vr-stereo: a key with no default (a game's own value) still tells its subscribers,
        // with the value it had, so they read what applies now (the global value).
        const auto def = defaults.find(key);
        now = def != defaults.end() ? def->second : it->second;
        values.erase(it);
        for (const Subscriber& s : subscribers) {
            if (s.key.empty() || s.key == key) {
                callbacks.push_back(s.callback);
            }
        }
    }
    for (const ChangeCallback& cb : callbacks) {
        cb(key, now);
    }
}

int MemorySettingsStore::Subscribe(const std::string& key, ChangeCallback callback) {
    std::scoped_lock lock{mutex};
    const int id = next_id++;
    subscribers.push_back({id, key, std::move(callback)});
    return id;
}

void MemorySettingsStore::Unsubscribe(int id) {
    std::scoped_lock lock{mutex};
    subscribers.erase(std::remove_if(subscribers.begin(), subscribers.end(),
                                     [id](const Subscriber& s) { return s.id == id; }),
                      subscribers.end());
}

bool MemorySettingsStore::SetFromText(const std::string& assignment) {
    const auto eq = assignment.find('=');
    if (eq == std::string::npos || eq == 0) {
        return false;
    }
    const std::string key = assignment.substr(0, eq);
    const std::string text = assignment.substr(eq + 1);
    if (text == "true" || text == "false") {
        Set(key, text == "true");
        return true;
    }
    char* end = nullptr;
    const long long i = std::strtoll(text.c_str(), &end, 10);
    if (!text.empty() && end && *end == '\0') {
        Set(key, static_cast<int64_t>(i));
        return true;
    }
    const double d = std::strtod(text.c_str(), &end);
    if (!text.empty() && end && *end == '\0') {
        Set(key, d);
        return true;
    }
    Set(key, text);
    return true;
}

std::string ToText(const SettingValue& value) {
    if (const bool* b = std::get_if<bool>(&value)) {
        return *b ? "true" : "false";
    }
    if (const int64_t* i = std::get_if<int64_t>(&value)) {
        return std::to_string(*i);
    }
    if (const double* d = std::get_if<double>(&value)) {
        char text[64];
        std::snprintf(text, sizeof(text), "%g", *d);
        return text;
    }
    return std::get<std::string>(value);
}

std::string PerGameKey(const std::string& key, const std::string& game) {
    return "Game/" + game + "/" + key;
}

} // namespace PSXR::VR
