// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/cheat_codes.h"

#include <algorithm>
#include <cctype>
#include <string_view>

namespace PSXR::VR::Mods::Codes {

namespace {

constexpr std::size_t kMaxText = 64 * 1024; ///< Azahar's CheatDb kMaxValue
constexpr std::size_t kMaxCodes = 4096;     ///< cheat_db.cpp NormalizeCode's
constexpr std::size_t kMaxName = 60;        ///< Add Cheat's name field

std::string_view Trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

bool AllHex(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) {
        return std::isxdigit(static_cast<unsigned char>(c)) != 0;
    });
}

std::string Upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

/// Azahar's Words: spaces, tabs, commas and '+' separate.
std::vector<std::string_view> Words(std::string_view line) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    const auto sep = [](char c) { return c == ' ' || c == '\t' || c == ',' || c == '+' || c == '\r'; };
    while (i < line.size()) {
        while (i < line.size() && sep(line[i])) {
            ++i;
        }
        const std::size_t start = i;
        while (i < line.size() && !sep(line[i])) {
            ++i;
        }
        if (i > start) {
            out.push_back(line.substr(start, i - start));
        }
    }
    return out;
}

std::string_view StripHexPrefix(std::string_view w) {
    if (w.size() > 2 && w[0] == '0' && (w[1] == 'x' || w[1] == 'X')) {
        w.remove_prefix(2);
    }
    return w;
}

std::string PadHex(std::string_view hex, std::size_t width) {
    std::string out = Upper(hex);
    if (out.size() < width) {
        out.insert(0, width - out.size(), '0');
    }
    return out;
}

/// PCSX2's pnach line "patch=PLACE,CPU,ADDR,TYPE,DATA", kept tidy; "" when it is not one.
std::string PnachLine(std::string_view line) {
    const std::size_t eq = line.find('=');
    if (eq == std::string_view::npos || Lower(Trim(line.substr(0, eq))) != "patch") {
        return {};
    }
    std::vector<std::string> f;
    std::string_view rest = line.substr(eq + 1);
    while (true) {
        const std::size_t comma = rest.find(',');
        f.emplace_back(Trim(rest.substr(0, comma)));
        if (comma == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(comma + 1);
    }
    if (f.size() != 5) {
        return {};
    }
    const std::string place = f[0], cpu = Upper(f[1]), type = Lower(f[3]);
    const std::string_view addr = StripHexPrefix(f[2]), data = StripHexPrefix(f[4]);
    if (place.size() != 1 || place[0] < '0' || place[0] > '3' || (cpu != "EE" && cpu != "IOP") ||
        !AllHex(addr) || addr.size() > 8 || !AllHex(data)) {
        return {};
    }
    static constexpr std::string_view kTypes[] = {"byte",     "short",   "word",   "double",
                                                  "extended", "beshort", "beword", "bedouble"};
    if (std::find(std::begin(kTypes), std::end(kTypes), type) == std::end(kTypes)) {
        return {};
    }
    const std::size_t width = type == "double" || type == "bedouble" ? 16 : 8;
    if (data.size() > width) {
        return {};
    }
    return "patch=" + place + "," + cpu + "," + PadHex(addr, 8) + "," + type + "," +
           PadHex(data, width);
}

enum class Form { Ps1, Psp, Ps2 };

Form FormOf(const std::string& console) {
    return console == "PS1" ? Form::Ps1 : console == "PSP" ? Form::Psp : Form::Ps2;
}

/// One typed line's codes, kept as the console has them; false when a word is not one.
bool LineCodes(std::string_view line, Form form, std::vector<std::string>& out) {
    if (form == Form::Ps2 && Lower(line.substr(0, std::min<std::size_t>(5, line.size()))) == "patch") {
        const std::string p = PnachLine(line);
        if (p.empty()) {
            return false;
        }
        out.push_back(p);
        return true;
    }
    std::vector<std::string_view> halves;
    for (std::string_view w : Words(line)) {
        if (form == Form::Psp && (w == "_L" || w == "_l")) {
            continue; // CWCheat's line mark
        }
        if (form != Form::Ps1) {
            w = StripHexPrefix(w);
        }
        if (!AllHex(w)) {
            return false;
        }
        const bool want_address = halves.size() % 2 == 0;
        const std::size_t value_size = form == Form::Ps1 ? 4 : 8;
        if (want_address && w.size() == 8) {
            halves.push_back(w);
        } else if (!want_address && w.size() == value_size) {
            halves.push_back(w);
        } else if (want_address && w.size() == 8 + value_size) { // a pair as one word
            halves.push_back(w.substr(0, 8));
            halves.push_back(w.substr(8));
        } else {
            return false;
        }
    }
    if (halves.empty() || halves.size() % 2 != 0) {
        return false;
    }
    for (std::size_t i = 0; i < halves.size(); i += 2) {
        const std::string a = Upper(halves[i]), v = Upper(halves[i + 1]);
        switch (form) {
        case Form::Ps1:
            out.push_back(a + " " + v);
            break;
        case Form::Psp:
            out.push_back("_L 0x" + a + " 0x" + v);
            break;
        case Form::Ps2:
            out.push_back("patch=1,EE," + a + ",extended," + v);
            break;
        }
    }
    return true;
}

bool StartsWith(std::string_view s, std::string_view prefix) {
    return s.substr(0, prefix.size()) == prefix;
}

} // namespace

const char* CodeHint(const std::string& console) {
    return FormOf(console) == Form::Ps1 ? "Code (XXXXXXXX YYYY)" : "Code (XXXXXXXX YYYYYYYY)";
}

std::string NormalizeTyped(const std::string& text, const std::string& console, std::string& code) {
    if (text.size() > kMaxText) {
        return "Line 1: Not a Code";
    }
    const Form form = FormOf(console);
    std::vector<std::string> lines;
    int n = 0;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t nl = text.find('\n', start);
        std::string_view line(text.data() + start,
                              (nl == std::string::npos ? text.size() : nl) - start);
        start = nl == std::string::npos ? text.size() + 1 : nl + 1;
        ++n;
        line = Trim(line);
        if (line.empty()) {
            continue;
        }
        if (!LineCodes(line, form, lines) || lines.size() > kMaxCodes) {
            return "Line " + std::to_string(n) + ": Not a Code";
        }
    }
    if (lines.empty()) {
        return "Enter a Code";
    }
    code.clear();
    for (const std::string& l : lines) {
        code += code.empty() ? "" : "\n";
        code += l;
    }
    return {};
}

bool IsChtText(const std::string& text) {
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t nl = text.find('\n', start);
        const std::string_view line =
            Trim(std::string_view(text).substr(start, nl == std::string::npos ? std::string::npos : nl - start));
        start = nl == std::string::npos ? text.size() : nl + 1;
        if (!StartsWith(line, "cheat") || line.find('=') == std::string_view::npos) {
            continue;
        }
        const std::string_view key = Trim(line.substr(0, line.find('=')));
        std::size_t i = 5;
        while (i < key.size() && std::isdigit(static_cast<unsigned char>(key[i]))) {
            ++i;
        }
        if (i > 5 && (key.substr(i) == "_desc" || key.substr(i) == "_code")) {
            return true;
        }
    }
    return false;
}

FileCheats ParseCheatFile(const std::string& text, const std::string& console,
                          const std::string& fallback_name) {
    struct Block {
        std::string name;
        std::string code;
    };
    std::vector<Block> blocks;
    const bool psp = FormOf(console) == Form::Psp;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t nl = text.find('\n', start);
        const std::string_view line =
            Trim(std::string_view(text).substr(start, nl == std::string::npos ? std::string::npos : nl - start));
        start = nl == std::string::npos ? text.size() : nl + 1;
        if (line.empty()) {
            continue;
        }
        std::string_view name;
        bool header = false;
        if (line.size() >= 2 && line.front() == '[' && line.back() == ']') {
            name = Trim(line.substr(1, line.size() - 2));
            header = true;
        } else if (psp && line.size() >= 3 && line[0] == '_' && (line[1] == 'C' || line[1] == 'c') &&
                   std::isdigit(static_cast<unsigned char>(line[2]))) {
            name = Trim(line.substr(3));
            header = true;
        }
        if (header) {
            blocks.push_back({std::string(name.substr(0, kMaxName)), {}});
            continue;
        }
        const std::string lower = Lower(line.substr(0, std::min<std::size_t>(line.size(), 12)));
        if (line[0] == '*' || line[0] == '#' || line[0] == ';' || StartsWith(line, "//") ||
            StartsWith(line, "_S") || StartsWith(line, "_G") || StartsWith(lower, "gametitle=") ||
            StartsWith(lower, "comment=") || StartsWith(lower, "author=") ||
            StartsWith(lower, "description=")) {
            continue;
        }
        if (blocks.empty()) {
            blocks.push_back({fallback_name.substr(0, kMaxName), {}});
        }
        Block& b = blocks.back();
        b.code += b.code.empty() ? "" : "\n";
        b.code += std::string(line);
    }
    FileCheats out;
    for (const Block& b : blocks) {
        if (b.code.empty()) {
            continue; // a heading
        }
        std::string code;
        if (!NormalizeTyped(b.code, console, code).empty()) {
            ++out.skipped;
            continue;
        }
        out.cheats.push_back({b.name.empty() ? fallback_name.substr(0, kMaxName) : b.name, code});
    }
    return out;
}

} // namespace PSXR::VR::Mods::Codes
