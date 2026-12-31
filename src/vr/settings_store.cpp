// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/settings_store.h"
#include "vr/settings_keys.h"

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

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
    if (const std::string* text = std::get_if<std::string>(&v)) {
        return CommaNumber(*text).value_or(fallback);
    }
    return fallback;
}

std::optional<double> CommaNumber(const std::string& text) {
    const size_t comma = text.find(',');
    if (comma == std::string::npos || text.find_first_not_of("0123456789,+-e") != std::string::npos) {
        return std::nullopt;
    }
    std::string dotted = text;
    dotted[comma] = '.';
    char* end = nullptr;
    const double d = std::strtod(dotted.c_str(), &end);
    if (end != dotted.c_str() + dotted.size()) {
        return std::nullopt;
    }
    return d;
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

std::map<std::string, SettingValue> MemorySettingsStore::Values() const {
    std::scoped_lock lock{mutex};
    return values;
}

namespace {

std::string Escape(const std::string& text, bool name) {
    std::string out;
    for (const char c : text) {
        if (c == '\\' || c == '"' || (name && c == '=')) {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out += c;
        }
    }
    return out;
}

/// Unescapes from `pos` up to an unescaped `stop` (or the end); `pos` ends after it.
std::string Unescape(const std::string& text, size_t& pos, char stop) {
    std::string out;
    while (pos < text.size() && text[pos] != stop) {
        if (text[pos] == '\\' && pos + 1 < text.size()) {
            pos++;
            out += text[pos] == 'n' ? '\n' : text[pos];
        } else {
            out += text[pos];
        }
        pos++;
    }
    if (pos < text.size()) {
        pos++; // the stop
    }
    return out;
}

} // namespace

std::string IniFileSettingsStore::Format(const std::map<std::string, SettingValue>& values) {
    std::map<std::string, std::vector<std::pair<std::string, const SettingValue*>>> sections;
    for (const auto& [key, value] : values) {
        const size_t slash = key.find('/');
        sections[slash == std::string::npos ? "" : key.substr(0, slash)].emplace_back(
            slash == std::string::npos ? key : key.substr(slash + 1), &value);
    }
    std::string out;
    for (const auto& [section, entries] : sections) {
        out += "[" + section + "]\n";
        for (const auto& [name, value] : entries) {
            out += Escape(name, true) + "=";
            if (const std::string* str = std::get_if<std::string>(value)) {
                out += "\"" + Escape(*str, false) + "\"";
            } else if (const double* d = std::get_if<double>(value)) {
                char text[64];
                std::snprintf(text, sizeof(text), "%.17g", *d);
                std::string t = text;
                if (t.find_first_of(".eEn") == std::string::npos) {
                    t += ".0"; // stays a double when read back
                }
                out += t;
            } else {
                out += ToText(*value);
            }
            out += "\n";
        }
        out += "\n";
    }
    return out;
}

std::map<std::string, SettingValue> IniFileSettingsStore::Parse(const std::string& text) {
    std::map<std::string, SettingValue> values;
    std::istringstream in{text};
    std::string line, section;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line[0] == ';' || line[0] == '#') {
            continue;
        }
        if (line[0] == '[') {
            const size_t end = line.rfind(']');
            section = end == std::string::npos ? line.substr(1) : line.substr(1, end - 1);
            continue;
        }
        size_t pos = 0;
        const std::string name = Unescape(line, pos, '=');
        if (pos == 0 || pos > line.size() || line[pos - 1] != '=') {
            continue; // no '='
        }
        const std::string key = section.empty() ? name : section + "/" + name;
        const std::string raw = line.substr(pos);
        if (!raw.empty() && raw[0] == '"') {
            size_t p = 1;
            values[key] = Unescape(raw, p, '"');
        } else if (raw == "true" || raw == "false") {
            values[key] = raw == "true";
        } else {
            char* end = nullptr;
            const long long i = std::strtoll(raw.c_str(), &end, 10);
            if (!raw.empty() && end && *end == '\0') {
                values[key] = static_cast<int64_t>(i);
                continue;
            }
            const double d = std::strtod(raw.c_str(), &end);
            if (!raw.empty() && end && *end == '\0') {
                values[key] = d;
            } else {
                values[key] = raw;
            }
        }
    }
    return values;
}

IniFileSettingsStore::IniFileSettingsStore() {
    save_id = memory.Subscribe("", [this](const std::string&, const SettingValue&) { Save(); });
}

IniFileSettingsStore::~IniFileSettingsStore() {
    memory.Unsubscribe(save_id);
}

bool IniFileSettingsStore::Open(const std::string& file) {
    {
        std::scoped_lock lock{save_mutex};
        path.clear(); // no saves while the file's own values come in
    }
    bool ok = true;
    std::ifstream in{file, std::ios::binary};
    if (in) {
        std::stringstream text;
        text << in.rdbuf();
        ok = !in.bad();
        for (const auto& [key, value] : Parse(text.str())) {
            memory.Set(key, value);
        }
    }
    {
        std::scoped_lock lock{save_mutex};
        path = file;
    }
    Save(); // what the command line set before Open goes in too
    return ok;
}

bool IniFileSettingsStore::Save() const {
    std::scoped_lock lock{save_mutex};
    if (path.empty()) {
        return true;
    }
    std::error_code ec;
    const std::filesystem::path target{path};
    if (target.has_parent_path()) {
        std::filesystem::create_directories(target.parent_path(), ec);
    }
    const std::string temp = path + ".new";
    {
        std::ofstream out{temp, std::ios::binary | std::ios::trunc};
        if (!out) {
            return false;
        }
        out << "; PSXR settings (written by PSXR; edit while it is closed)\n" << Format(memory.Values());
        if (!out) {
            return false;
        }
    }
    std::filesystem::rename(temp, target, ec);
    return !ec;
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

double DoubleFor(const SettingsStore& settings, const std::string& game, const std::string& key,
                 double fallback) {
    const double global = settings.GetDouble(key, fallback);
    return game.empty() ? global : settings.GetDouble(PerGameKey(key, game), global);
}

int64_t IntFor(const SettingsStore& settings, const std::string& game, const std::string& key,
               int64_t fallback) {
    const int64_t global = settings.GetInt(key, fallback);
    return game.empty() ? global : settings.GetInt(PerGameKey(key, game), global);
}

bool BoolFor(const SettingsStore& settings, const std::string& game, const std::string& key,
             bool fallback) {
    const bool global = settings.GetBool(key, fallback);
    return game.empty() ? global : settings.GetBool(PerGameKey(key, game), global);
}

std::string StringFor(const SettingsStore& settings, const std::string& game,
                      const std::string& key, const std::string& fallback) {
    const std::string global = settings.GetString(key, fallback);
    return game.empty() ? global : settings.GetString(PerGameKey(key, game), global);
}

bool ImmersiveModeOn(const SettingsStore& settings, const std::string& game) {
    return !game.empty() && settings.GetBool(PerGameKey("VR/immersive_mode", game), false);
}

int GameTypeOf(const SettingsStore& settings, const std::string& game) {
    if (game.empty()) {
        return Keys::kGameTypeAuto;
    }
    const int64_t v = settings.GetInt(PerGameKey(Keys::kGameType, game), Keys::kGameTypeAuto);
    return v == Keys::kGameType2D || v == Keys::kGameType3D ? static_cast<int>(v) : Keys::kGameTypeAuto;
}

} // namespace PSXR::VR
