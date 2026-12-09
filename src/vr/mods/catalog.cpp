// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/catalog.h"

#include <algorithm>
#include <set>

#include <rapidjson/document.h>

#include "vr/mods/mods_util.h"

namespace PSXR::VR::Mods::Catalog {

namespace {

std::string Str(const rapidjson::Value& o, const char* key) {
    const auto it = o.FindMember(key);
    return it != o.MemberEnd() && it->value.IsString() ? std::string(it->value.GetString()) : std::string{};
}

bool Bool(const rapidjson::Value& o, const char* key) {
    const auto it = o.FindMember(key);
    return it != o.MemberEnd() && it->value.IsBool() && it->value.GetBool();
}

bool IdOk(std::string_view id) {
    return !id.empty() && id.size() <= 96 && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    });
}

bool SerialOk(std::string_view s) {
    return !s.empty() && s.size() <= 16 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || c == '-';
    });
}

bool HexOk(std::string_view s, std::size_t n) {
    return s.size() == n && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    });
}

std::vector<std::string> Strings(const rapidjson::Value& o, const char* key) {
    std::vector<std::string> out;
    const auto it = o.FindMember(key);
    if (it == o.MemberEnd()) {
        return out;
    }
    if (it->value.IsString()) {
        out.emplace_back(it->value.GetString());
    } else if (it->value.IsArray()) {
        for (const auto& v : it->value.GetArray()) {
            if (v.IsString()) {
                out.emplace_back(v.GetString());
            }
        }
    }
    return out;
}

} // namespace

bool Mod::ServesSerial(std::string_view serial) const {
    return std::find(serials.begin(), serials.end(), serial) != serials.end();
}

bool Mod::FitsCrc(std::string_view crc) const {
    if (crcs.empty() || crc.empty()) {
        return true;
    }
    const std::string want = Upper(std::string(crc));
    return std::find(crcs.begin(), crcs.end(), want) != crcs.end();
}

const Mod* Mods::Find(std::string_view id) const {
    for (const Mod& m : mods) {
        if (m.id == id) {
            return &m;
        }
    }
    return nullptr;
}

std::string Url(std::string_view ref, std::string_view file) {
    return "https://raw.githubusercontent.com/" + std::string(kRepo) + "/" + std::string(ref) + "/" +
           std::string(file);
}

std::optional<Mods> Parse(std::string_view json, std::string* error, std::vector<std::string>* warnings) {
    const auto warn = [&](const std::string& id, const std::string& why) {
        if (warnings) {
            warnings->push_back((id.empty() ? "?" : id) + ": " + why);
        }
    };
    if (json.size() > kMaxBytes) {
        if (error) {
            *error = "Reply too large";
        }
        return std::nullopt;
    }
    rapidjson::Document j;
    j.Parse(json.data(), json.size());
    if (j.HasParseError() || !j.IsObject() || !j.HasMember("mods") || !j["mods"].IsArray()) {
        if (error) {
            *error = "Not a mods catalog";
        }
        return std::nullopt;
    }
    Mods out;
    if (j.HasMember("schema") && j["schema"].IsInt()) {
        out.schema = j["schema"].GetInt();
    }
    std::set<std::string> seen;
    for (const auto& e : j["mods"].GetArray()) {
        if (!e.IsObject()) {
            continue;
        }
        Mod m;
        m.id = Str(e, "id");
        if (!IdOk(m.id) || !seen.insert(m.id).second) {
            warn(m.id, "bad or repeated id");
            continue;
        }
        m.console = Str(e, "console");
        if (m.console != "ps1" && m.console != "ps2" && m.console != "psp") {
            continue; // the PS3's
        }
        const std::string kind = Str(e, "kind");
        if (kind == "pnach" && m.console == "ps2") {
            m.kind = Kind::Pnach;
        } else if (kind == "gameshark" && m.console == "ps1") {
            m.kind = Kind::Gameshark;
        } else if (kind == "cwcheat" && m.console == "psp") {
            m.kind = Kind::Cwcheat;
        } else if (kind == "settings") {
            m.kind = Kind::Settings;
        } else if (kind == "disc_patch") {
            m.kind = Kind::DiscPatch;
        } else {
            warn(m.id, "kind " + kind + " is not one PSXR applies");
            continue;
        }
        m.name = Str(e, "name");
        if (m.name.empty()) {
            warn(m.id, "no name");
            continue;
        }
        m.category = Str(e, "category");
        m.title = Str(e, "title");
        for (const std::string& s : Strings(e, "serials")) {
            if (SerialOk(s)) {
                m.serials.push_back(s);
            }
        }
        if (m.serials.empty()) {
            warn(m.id, "no serial");
            continue;
        }
        for (const std::string& c : Strings(e, "crc")) {
            if (HexOk(c, 8)) {
                m.crcs.push_back(Upper(c));
            }
        }
        m.author = Str(e, "author");
        m.author_url = Str(e, "author_url");
        if (!m.author_url.empty() && m.author_url.rfind("https://", 0) != 0) {
            m.author_url.clear();
        }
        m.licence = Str(e, "licence");
        m.homepage = Str(e, "homepage");
        if (!m.homepage.empty() && m.homepage.rfind("https://", 0) != 0) {
            m.homepage.clear();
        }
        m.updated = Str(e, "updated");
        m.notes = Str(e, "notes");
        m.verified = Bool(e, "verified");
        m.recommended = Bool(e, "recommended");
        m.aspect = Str(e, "aspect");
        for (const std::string& l : Strings(e, "lines")) {
            if (l.size() <= 512) {
                m.lines.push_back(l);
            }
        }
        if (const auto it = e.FindMember("settings"); it != e.MemberEnd() && it->value.IsArray()) {
            for (const auto& s : it->value.GetArray()) {
                if (!s.IsObject()) {
                    continue;
                }
                Setting st{Str(s, "emulator"), Str(s, "section"), Str(s, "key"), Str(s, "value")};
                const auto clean = [](const std::string& v) {
                    return v.size() <= 128 && v.find_first_of("\n\r;=[]") == std::string::npos;
                };
                if (!st.section.empty() && !st.key.empty() && clean(st.section) && clean(st.key) &&
                    clean(st.value) && st.section.find('/') == std::string::npos) {
                    m.settings.push_back(std::move(st));
                } else if (!st.section.empty() && clean(st.key) && clean(st.value)) {
                    m.settings.push_back(std::move(st)); // "EmuCore/GS": PCSX2's nested sections
                }
            }
        }
        if ((m.kind == Kind::Pnach || m.kind == Kind::Gameshark || m.kind == Kind::Cwcheat) &&
            m.lines.empty()) {
            warn(m.id, "no lines");
            continue;
        }
        if (m.kind == Kind::Pnach && m.crcs.empty()) {
            warn(m.id, "pnach without crc");
            continue;
        }
        if (m.kind == Kind::Settings && m.settings.empty()) {
            warn(m.id, "no settings");
            continue;
        }
        if (m.kind == Kind::DiscPatch) {
            m.format = Str(e, "format");
            if (const auto it = e.FindMember("source"); it != e.MemberEnd() && it->value.IsObject()) {
                const auto& s = it->value;
                if (Str(s, "type") == "https") {
                    m.url = Str(s, "url");
                    if (m.url.rfind("https://", 0) != 0) {
                        m.url.clear();
                    }
                }
                m.sha256 = Lower(Str(s, "sha256"));
                if (s.HasMember("size") && s["size"].IsUint64()) {
                    m.size = s["size"].GetUint64();
                }
            }
            if (m.sha256.empty()) {
                m.sha256 = Lower(Str(e, "sha256"));
            }
            if (m.size == 0 && e.HasMember("size") && e["size"].IsUint64()) {
                m.size = e["size"].GetUint64();
            }
            if (!m.sha256.empty() && !HexOk(m.sha256, 64)) {
                m.sha256.clear();
                m.url.clear(); // a download PSXR could not check is not offered
            }
        }
        out.mods.push_back(std::move(m));
    }
    return out;
}

} // namespace PSXR::VR::Mods::Catalog
