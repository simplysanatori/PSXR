// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: Azahar VR's cheat_db.cpp (release/v1.6.0-rc3), for PS1 and PSP.

#include "vr/mods/cheat_db.h"

#include <algorithm>
#include <cstdio>
#include <map>

#include "vr/mods/mods_util.h"

namespace PSXR::VR::Mods::CheatDb {

namespace {

constexpr std::string_view kIndexMagic = "psxr-cheat-index 1";
constexpr std::size_t kMaxLine = 1024;
constexpr std::size_t kMaxValue = 64 * 1024;

bool IsHex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool AllHex(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), IsHex);
}

bool IsCommit(std::string_view s) {
    return s.size() == 40 && std::all_of(s.begin(), s.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

std::string_view TrimView(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

std::string_view NextLine(std::string_view& text) {
    const std::size_t nl = text.find('\n');
    const std::string_view line = text.substr(0, nl);
    text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
    return line;
}

std::string PctEncode(std::string_view s) {
    std::string out;
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' ||
            c == '_' || c == '~') {
            out += ch;
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

bool ValidFileName(std::string_view name) {
    if (name.empty() || name.size() > kMaxFileNameLength || name.front() == '.') {
        return false;
    }
    return std::none_of(name.begin(), name.end(), [](char ch) {
        const auto c = static_cast<unsigned char>(ch);
        return c < 0x20 || c == 0x7F || ch == '/' || ch == '\\';
    });
}

std::string Squash(std::string_view s) {
    std::string out;
    for (const char ch : s) {
        if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z')) {
            out += ch;
        } else if (ch >= 'A' && ch <= 'Z') {
            out += static_cast<char>(ch - 'A' + 'a');
        } else if (static_cast<unsigned char>(ch) >= 0x80) {
            out += ch;
        }
    }
    return out;
}

/// PSXR: a name without its bracketed parts ("Final Fantasy III (PlayStation Store) [US]
/// [NPUH-10125]" -> "Final Fantasy III"): what a title or a file name is matched against.
std::string BareName(std::string_view s) {
    std::string out;
    int depth = 0;
    for (const char c : s) {
        if (c == '(' || c == '[') {
            depth++;
        } else if ((c == ')' || c == ']') && depth > 0) {
            depth--;
        } else if (depth == 0) {
            out += c;
        }
    }
    return Squash(out);
}

std::vector<std::string_view> Words(std::string_view code) {
    std::vector<std::string_view> words;
    std::size_t i = 0;
    const auto sep = [](char c) {
        return c == '+' || c == ' ' || c == '\t' || c == ',' || c == '\r' || c == '\n';
    };
    while (i < code.size()) {
        while (i < code.size() && sep(code[i])) {
            ++i;
        }
        const std::size_t start = i;
        while (i < code.size() && !sep(code[i])) {
            ++i;
        }
        if (i > start) {
            words.push_back(code.substr(start, i - start));
        }
    }
    return words;
}

std::string Value(std::string_view v) {
    v = TrimView(v);
    std::string out;
    if (!v.empty() && v.front() == '"') {
        for (std::size_t i = 1; i < v.size() && out.size() < kMaxValue; ++i) {
            if (v[i] == '"') {
                break;
            }
            if (v[i] == '\\' && i + 1 < v.size()) {
                ++i;
            }
            out += v[i];
        }
    } else {
        out.assign(v.substr(0, kMaxValue));
    }
    for (char& c : out) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) {
            c = ' ';
        }
    }
    return out;
}

} // namespace

const char* SystemDir(System system) {
    return system == System::Ps1 ? "Sony - PlayStation" : "Sony - PlayStation Portable";
}

const char* SystemTag(System system) {
    return system == System::Ps1 ? "ps1" : "psp";
}

IndexParse ParseIndex(std::string_view text) {
    IndexParse out;
    if (text.size() > kMaxIndexBytes) {
        out.error = "Reply too large";
        return out;
    }
    int stage = 0;
    while (!text.empty()) {
        std::string_view line = NextLine(text);
        if (line.size() > kMaxLine) {
            out.error = "Not a cheat index";
            return out;
        }
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (line.empty() || line.front() == '#') {
            continue;
        }
        if (stage == 0) {
            if (line != kIndexMagic) {
                out.error = "Not a cheat index";
                return out;
            }
            stage = 1;
            continue;
        }
        if (stage == 1) {
            constexpr std::string_view prefix = "libretro ";
            if (line.substr(0, prefix.size()) != prefix || !IsCommit(line.substr(prefix.size()))) {
                out.error = "Not a cheat index";
                return out;
            }
            out.index.libretro_commit = std::string(line.substr(prefix.size()));
            stage = 2;
            continue;
        }
        // <console> TAB <serial> TAB <size> TAB <sha256> TAB <name>
        std::string_view f[5];
        std::string_view rest = line;
        bool ok = true;
        for (int i = 0; i < 4; ++i) {
            const std::size_t tab = rest.find('\t');
            if (tab == std::string_view::npos) {
                ok = false;
                break;
            }
            f[i] = rest.substr(0, tab);
            rest.remove_prefix(tab + 1);
        }
        f[4] = rest;
        const bool system_ok = f[0] == "ps1" || f[0] == "psp";
        const bool serial_ok =
            !f[1].empty() && f[1].size() <= 16 && std::all_of(f[1].begin(), f[1].end(), [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || c == '-';
            });
        const bool size_ok = !f[2].empty() && f[2].size() <= 8 &&
                             std::all_of(f[2].begin(), f[2].end(), [](char c) { return c >= '0' && c <= '9'; });
        if (!ok || !system_ok || !serial_ok || !size_ok || f[3].size() != 64 || !AllHex(f[3]) ||
            !ValidFileName(f[4])) {
            ++out.skipped;
            continue;
        }
        if (out.index.entries.size() >= kMaxIndexEntries) {
            out.error = "Not a cheat index";
            out.index.entries.clear();
            return out;
        }
        IndexEntry e;
        e.system = f[0] == "ps1" ? System::Ps1 : System::Psp;
        e.serial = std::string(f[1]);
        e.size = std::stoull(std::string(f[2]));
        e.sha256 = Lower(std::string(f[3]));
        e.name = std::string(f[4]);
        out.index.entries.push_back(std::move(e));
    }
    if (stage < 2) {
        out.error = "Not a cheat index";
    }
    return out;
}

namespace {
/// The one file among these (several serials sharing one cht count once), or null.
const IndexEntry* OneFile(const std::vector<const IndexEntry*>& entries) {
    const IndexEntry* hit = nullptr;
    for (const IndexEntry* e : entries) {
        if (hit && e->sha256 != hit->sha256) {
            return nullptr;
        }
        hit = hit ? hit : e;
    }
    return hit;
}
/// A game's region tag and how the cheat files write that region.
const std::vector<std::pair<const char*, std::vector<const char*>>> kRegionTags = {
    {"(usa", {"(usa", "[us]"}},
    {"(europe", {"(europe", "[eu]"}},
    {"(japan", {"(japan", "[jp]"}},
};
} // namespace

Match FindMatch(const Index& index, System system, std::string_view serial, std::string_view title,
                std::string_view stem) {
    if (!serial.empty()) {
        const IndexEntry* first = nullptr;
        for (const auto& e : index.entries) {
            if (e.system == system && e.serial == serial) {
                if (e.name.find("(GameShark)") != std::string::npos ||
                    e.name.find("(CWCheat)") != std::string::npos) {
                    return {&e, false};
                }
                if (!first) {
                    first = &e;
                }
            }
        }
        if (first) {
            return {first, false};
        }
    }
    for (const std::string_view name : {title, stem}) {
        const std::string want = BareName(name);
        if (want.empty()) {
            continue;
        }
        std::vector<const IndexEntry*> named;
        for (const auto& e : index.entries) {
            if (e.system == system && BareName(e.name) == want) {
                named.push_back(&e);
            }
        }
        if (const IndexEntry* hit = OneFile(named)) {
            return {hit, true};
        }
        // PSXR: several files by that name: the one for the game's region ("(USA)" for "(USA..."
        // or "[US]") and, for a PlayStation Store copy ("(PSN)"), the store's.
        const std::string tags = Lower(std::string(name));
        std::vector<const IndexEntry*> narrowed;
        for (const IndexEntry* e : named) {
            const std::string n = Lower(e->name);
            bool fits = true;
            for (const auto& [game_tag, file_tags] : kRegionTags) {
                if (tags.find(game_tag) != std::string::npos) {
                    fits = fits && std::any_of(file_tags.begin(), file_tags.end(), [&n](const char* t) {
                               return n.find(t) != std::string::npos;
                           });
                }
            }
            if (tags.find("(psn)") != std::string::npos) {
                fits = fits && n.find("playstation store") != std::string::npos;
            }
            if (fits) {
                narrowed.push_back(e);
            }
        }
        if (narrowed.size() < named.size()) {
            if (const IndexEntry* hit = OneFile(narrowed)) {
                return {hit, true};
            }
        }
    }
    return {};
}

std::string IndexUrl(std::string_view fixes_commit) {
    return "https://raw.githubusercontent.com/simplysanatori/ps-game-fixes/" + std::string(fixes_commit) +
           "/cheats/libretro-index.tsv";
}

std::string ChtUrl(std::string_view commit, System system, std::string_view file_name) {
    return "https://raw.githubusercontent.com/libretro/libretro-database/" + std::string(commit) + "/cht/" +
           PctEncode(SystemDir(system)) + "/" + PctEncode(file_name) + ".cht";
}

std::string NormalizeCode(std::string_view raw, System system) {
    if (raw.size() > kMaxValue) {
        return {};
    }
    const auto words = Words(raw);
    if (words.empty() || words.size() > 4096) {
        return {};
    }
    std::string out;
    if (system == System::Ps1) {
        // GameShark: an 8-digit address and a 4-digit value a line
        if (words.size() % 2 != 0) {
            return {};
        }
        for (std::size_t i = 0; i < words.size(); i += 2) {
            if (words[i].size() != 8 || !AllHex(words[i]) || words[i + 1].size() != 4 ||
                !AllHex(words[i + 1])) {
                return {};
            }
            out += (out.empty() ? "" : "\n") + Upper(std::string(words[i])) + " " +
                   Upper(std::string(words[i + 1]));
        }
        return out;
    }
    // CWCheat: "_L 0xXXXXXXXX 0xYYYYYYYY" a line
    if (words.size() % 3 != 0) {
        return {};
    }
    for (std::size_t i = 0; i < words.size(); i += 3) {
        const auto hex = [](std::string_view w) {
            return w.size() == 10 && (w.substr(0, 2) == "0x" || w.substr(0, 2) == "0X") && AllHex(w.substr(2));
        };
        if (words[i] != "_L" || !hex(words[i + 1]) || !hex(words[i + 2])) {
            return {};
        }
        out += (out.empty() ? "" : "\n") + std::string("_L 0x") + Upper(std::string(words[i + 1].substr(2))) +
               " 0x" + Upper(std::string(words[i + 2].substr(2)));
    }
    return out;
}

ChtParse ParseCht(std::string_view text, System system) {
    ChtParse out;
    if (text.size() > kMaxChtBytes) {
        out.truncated = true;
        return out;
    }
    struct Slot {
        std::string desc;
        std::string code;
        bool has_code = false;
    };
    std::map<int, Slot> slots;
    while (!text.empty()) {
        const std::string_view line = TrimView(NextLine(text));
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos || line.substr(0, 5) != "cheat") {
            continue;
        }
        const std::string_view key = TrimView(line.substr(0, eq));
        std::size_t i = 5, n = 0, digits = 0;
        while (i < key.size() && key[i] >= '0' && key[i] <= '9' && digits < 5) {
            n = n * 10 + static_cast<std::size_t>(key[i] - '0');
            ++i;
            ++digits;
        }
        const std::string_view tail = key.substr(i);
        if (digits == 0 || digits >= 5 || (tail != "_desc" && tail != "_code")) {
            continue;
        }
        if (n >= static_cast<std::size_t>(kMaxCheats)) {
            out.truncated = true;
            continue;
        }
        Slot& slot = slots[static_cast<int>(n)];
        const std::string value = Value(line.substr(eq + 1));
        if (tail == "_desc") {
            slot.desc = value.substr(0, kMaxNameLength);
        } else {
            slot.code = value;
            slot.has_code = true;
        }
    }
    // RC3: a heading (an entry with no code) names the cheats under it
    std::string current_category;
    bool prev_was_heading = false;
    const auto is_divider = [](std::string_view s) {
        return !s.empty() && std::all_of(s.begin(), s.end(), [](char ch) {
            return ch == '-' || ch == '=' || ch == '_' || ch == '*' || ch == ' ';
        });
    };
    for (const auto& [n, slot] : slots) {
        if (!slot.has_code || TrimView(slot.code).empty()) {
            const std::string_view heading = TrimView(slot.desc);
            if (!heading.empty() && !is_divider(heading)) {
                if (prev_was_heading && !current_category.empty()) {
                    const std::string joined = current_category + " · " + std::string(heading);
                    current_category = joined.substr(0, kMaxNameLength);
                } else {
                    current_category = std::string(heading);
                }
                prev_was_heading = true;
            }
            continue;
        }
        prev_was_heading = false;
        std::string code = NormalizeCode(slot.code, system);
        if (code.empty()) {
            ++out.skipped;
            continue;
        }
        Cheat c;
        c.name = std::string(TrimView(slot.desc));
        if (c.name.empty()) {
            c.name = "Custom Cheat";
        }
        c.code = std::move(code);
        c.category = current_category;
        out.cheats.push_back(std::move(c));
    }
    return out;
}

Result Download(const HttpGet& get, System system, std::string_view serial, std::string_view title,
                std::string_view stem, std::string_view fixes_commit) {
    Result r;
    const Fetched idx = get(IndexUrl(fixes_commit), kMaxIndexBytes);
    if (!idx.error.empty() || idx.status != 200) {
        r.error = !idx.error.empty() ? idx.error : "Server returned " + std::to_string(idx.status);
        return r;
    }
    const IndexParse parsed = ParseIndex(idx.body);
    if (!parsed.error.empty()) {
        r.error = parsed.error;
        return r;
    }
    const Match m = FindMatch(parsed.index, system, serial, title, stem);
    if (!m.entry) {
        return r; // found = false: "No cheats for this game"
    }
    if (m.entry->size > kMaxChtBytes) {
        r.error = "Reply too large";
        return r;
    }
    const Fetched cht = get(ChtUrl(parsed.index.libretro_commit, system, m.entry->name), kMaxChtBytes);
    if (!cht.error.empty() || cht.status != 200) {
        r.error = !cht.error.empty() ? cht.error : "Server returned " + std::to_string(cht.status);
        return r;
    }
    if (cht.body.size() != m.entry->size || TextSha256(cht.body) != m.entry->sha256) {
        r.error = "The cheat file does not match the index";
        return r;
    }
    ChtParse p = ParseCht(cht.body, system);
    r.cheats = std::move(p.cheats);
    r.skipped = p.skipped;
    r.found = true;
    r.by_name = m.by_name;
    r.file = m.entry->name;
    return r;
}

} // namespace PSXR::VR::Mods::CheatDb
