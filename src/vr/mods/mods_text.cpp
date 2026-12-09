// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: the Mods tab's text, copied from Azahar VR (origin/steam-frame 5b2071420)
// src/frame_xr/menu/cheats_tab.cpp, mods_segments.cpp and core/cheats/online.cpp (StatusText).

#include "vr/mods/mods_view.h"

#include <algorithm>
#include <cstdio>
#include <set>
#include <string_view>
#include <unordered_map>

namespace PSXR::VR::Mods {

std::string VersionChip(const std::string& note) {
    const std::size_t at = note.rfind("for ", 0) == 0 ? 4 : 0;
    const std::size_t end = note.find_first_of(", ", at);
    std::string v = note.substr(at, end == std::string::npos ? std::string::npos : end - at);
    if (v.size() > 8) {
        v = v.substr(0, 8);
    }
    return v;
}

bool CheatForOtherVersion(const CheatItem& cheat) {
    return !VersionChip(cheat.version_note).empty();
}

std::string OtherVersionHeader(int count, int on) {
    std::string s = "For Another Version (" + std::to_string(count);
    if (on > 0) {
        s += " · " + std::to_string(on) + " On";
    }
    return s + ")";
}

// RC3 (release/v1.6.0-rc3 c00087c07, cheats_tab.cpp): the cht file's headings as categories.
std::string CategoryHeader(const std::string& category, int count, int on) {
    std::string s = category + " (" + std::to_string(count);
    if (on > 0) {
        s += " \u00b7 " + std::to_string(on) + " On";
    }
    return s + ")";
}

std::vector<std::string> CheatCategories(const CheatsModel& m) {
    std::vector<std::string> cats;
    std::set<std::string> seen;
    for (const CheatItem& ch : m.cheats) {
        if (!CheatForOtherVersion(ch) && !ch.category.empty() && seen.insert(ch.category).second) {
            cats.push_back(ch.category);
        }
    }
    return cats;
}

std::vector<CheatRow> CheatRows(const CheatsModel& m, bool other_open,
                                const std::set<std::string>& toggled_groups) {
    std::vector<CheatRow> rows;
    std::vector<int> other;
    const std::vector<std::string> cats = CheatCategories(m);
    std::unordered_map<std::string_view, std::size_t> cat_index;
    cat_index.reserve(cats.size());
    for (std::size_t g = 0; g < cats.size(); ++g) {
        cat_index.emplace(cats[g], g);
    }
    std::vector<std::vector<int>> cat_items(cats.size());
    std::vector<int> cat_on(cats.size(), 0);

    for (int i = 0; i < static_cast<int>(m.cheats.size()); i++) {
        const CheatItem& ch = m.cheats[static_cast<std::size_t>(i)];
        if (CheatForOtherVersion(ch)) {
            other.push_back(i);
        } else if (ch.category.empty()) {
            CheatRow r;
            r.kind = CheatRow::Kind::Cheat;
            r.index = i;
            rows.push_back(r);
        } else {
            const auto it = cat_index.find(ch.category);
            if (it != cat_index.end()) {
                const std::size_t g = it->second;
                cat_items[g].push_back(i);
                cat_on[g] += ch.enabled ? 1 : 0;
            }
        }
    }
    // Small lists (<= 3 groups) start expanded; large multi-folder lists (like DQ IX) start
    // collapsed so players see the clean folder list right away.
    const bool default_open = cats.size() <= 3;
    for (std::size_t g = 0; g < cats.size(); ++g) {
        const bool toggled = toggled_groups.count(cats[g]) > 0;
        const bool is_open = toggled ? !default_open : default_open;
        CheatRow hdr;
        hdr.kind = CheatRow::Kind::GroupHeader;
        hdr.index = static_cast<int>(g);
        hdr.count = static_cast<int>(cat_items[g].size());
        hdr.on = cat_on[g];
        hdr.open = is_open;
        hdr.label = cats[g];
        rows.push_back(std::move(hdr));
        if (is_open) {
            for (const int i : cat_items[g]) {
                CheatRow r;
                r.kind = CheatRow::Kind::Cheat;
                r.index = i;
                r.indented = true;
                rows.push_back(r);
            }
        }
    }
    if (other.empty()) {
        return rows;
    }
    if (rows.empty()) {
        CheatRow r;
        r.kind = CheatRow::Kind::Note;
        rows.push_back(r);
    }
    CheatRow h;
    h.kind = CheatRow::Kind::Header;
    rows.push_back(h);
    if (other_open) {
        for (const int i : other) {
            CheatRow r;
            r.kind = CheatRow::Kind::Cheat;
            r.index = i;
            rows.push_back(r);
        }
    }
    return rows;
}

std::vector<CheatRow> CheatRows(const CheatsModel& m, bool other_open) {
    static const std::set<std::string> kEmpty;
    return CheatRows(m, other_open, kEmpty);
}

std::string CheatMismatchBody(const std::string& note) {
    if (note.empty()) {
        return {};
    }
    const std::string theirs = VersionChip(note);
    const std::size_t space = note.find_last_of(' ');
    const std::string yours = space == std::string::npos ? std::string{} : note.substr(space + 1);
    const auto spell = [](const std::string& v) -> std::string {
        if (v.size() > 1 && (v[0] == 'v' || v[0] == 'V') && v[1] >= '0' && v[1] <= '9') {
            return "version " + v.substr(1);
        }
        if (v.size() > 3 && (v.rfind("Rev", 0) == 0 || v.rfind("rev", 0) == 0)) {
            return "revision " + v.substr(3);
        }
        return v;
    };
    if (note.rfind("for ", 0) != 0 || theirs.empty() || yours.empty() || yours == theirs ||
        spell(theirs) == theirs || spell(yours) == yours) {
        return "This cheat was made for another version of the game. It may not work.";
    }
    return "This cheat was made for " + spell(theirs) + ", and your game is " + spell(yours) +
           ". It may not work.";
}

std::string FailureReason(const std::string& error) {
    std::string why = error;
    for (const char* prefix : {"Download failed: ", "Download Failed: "}) {
        if (why.rfind(prefix, 0) == 0) {
            why = why.substr(std::char_traits<char>::length(prefix));
        }
    }
    if (!why.empty() && why[0] >= 'a' && why[0] <= 'z') {
        why[0] = static_cast<char>(why[0] - 'a' + 'A');
    }
    return why;
}

std::string LinkText(const std::string& url) {
    static constexpr std::string_view kPrefix = "https://";
    if (url.rfind(kPrefix, 0) != 0 || url.size() > 300) {
        return {};
    }
    std::string_view rest = std::string_view(url).substr(kPrefix.size());
    const std::size_t slash = rest.find('/');
    const std::string_view host = rest.substr(0, slash);
    if (host.empty() || host.front() == '.' || host.back() == '.' ||
        host.find('.') == std::string_view::npos) {
        return {};
    }
    for (const char ch : host) {
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '.')) {
            return {};
        }
    }
    for (const char ch : rest) {
        if (ch <= ' ' || ch >= 0x7f ||
            std::string_view("\"<>\\^`{|}").find(ch) != std::string_view::npos) {
            return {};
        }
    }
    while (!rest.empty() && rest.back() == '/') {
        rest.remove_suffix(1);
    }
    return std::string(rest);
}

std::string LinkHost(const std::string& url) {
    const std::string text = LinkText(url);
    return text.substr(0, text.find('/'));
}

std::size_t BylineSplit(float lead_w, const std::vector<float>& part_w, float sep_w, float width) {
    float at = lead_w;
    std::size_t n = 0;
    for (const float w : part_w) {
        const float add = (at > 0.0f ? sep_w : 0.0f) + w;
        if (at + add > width) {
            if (lead_w <= 0.0f && n == 0) {
                n = 1;
            }
            break;
        }
        at += add;
        n++;
    }
    return n;
}

std::string CountWithCommas(uint64_t n) {
    std::string s = std::to_string(n);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) {
        s.insert(static_cast<std::size_t>(i), ",");
    }
    return s;
}

std::string UpdateNoteText(const std::string& pack) {
    return "Update Available: " + pack; // name_chip.h kUpdateChip
}

std::string DeletePackBody(bool shared) {
    // Azahar's DeletePackBody for a pack from Download Packs (PSXR has no zips or own packs here).
    return shared ? "Another game uses it too. You can download it again."
                  : "You can download it again.";
}

std::string ModVersionText(const std::string& version) {
    if (!version.empty() && version.front() >= '0' && version.front() <= '9') {
        return "v" + version;
    }
    return version;
}

std::vector<std::string> OfferParts(const ModOffer& offer) {
    if (!offer.note.empty()) {
        return {ModVersionText(offer.mod_version), offer.note};
    }
    return {ModVersionText(offer.mod_version), offer.updated};
}

std::vector<std::string> PackOfferParts(const PackOffer& offer) {
    if (offer.state == PackOfferState::Failed || offer.state == PackOfferState::Downloading ||
        offer.state == PackOfferState::Unavailable) {
        return {offer.note};
    }
    return {offer.size_text, offer.updated};
}

std::string ProgressSizeText(uint64_t done, uint64_t total) {
    const std::string d = SizeText(done);
    if (total == 0) {
        return d;
    }
    const std::string t = SizeText(std::max(total, done));
    if (done == 0) {
        return "0 of " + t;
    }
    const auto unit = [](const std::string& s) { return s.substr(s.rfind(' ') + 1); };
    if (unit(d) == unit(t)) {
        return d.substr(0, d.rfind(' ')) + " of " + t;
    }
    return d + " of " + t;
}

std::string OfferButtonLabel(const ModOffer&) {
    return "Install";
}

std::string PackButtonLabel(const PackOffer& offer) {
    if (offer.state == PackOfferState::Failed) {
        return "Try Again";
    }
    return offer.state == PackOfferState::Update ? "Update" : "Download";
}

std::string BylineText(const std::string& author, const std::vector<std::string>& parts,
                       std::size_t first) {
    std::vector<std::string> one, two;
    for (const std::string& p : parts) {
        if (!p.empty()) {
            (one.size() < first ? one : two).push_back(p);
        }
    }
    std::string line =
        author.empty() ? JoinDetail(one) : JoinDetail({"Created by " + author, JoinDetail(one)});
    if (!two.empty()) {
        line += "\n" + JoinDetail(two);
    }
    return line;
}

std::string JoinDetail(const std::vector<std::string>& parts) {
    std::string out;
    for (const std::string& p : parts) {
        if (p.empty()) {
            continue;
        }
        if (!out.empty()) {
            out += " · ";
        }
        out += p;
    }
    return out;
}

std::string SizeText(uint64_t bytes) {
    static constexpr const char* kUnits[] = {"B", "KB", "MB", "GB", "TB"};
    double v = static_cast<double>(bytes);
    int unit = 0;
    while (v >= 1024.0 && unit < 4) {
        v /= 1024.0;
        unit++;
    }
    char buf[32];
    if (unit == 0) {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    } else if (v < 10.0) {
        std::snprintf(buf, sizeof(buf), "%.1f %s", v, kUnits[unit]);
    } else {
        std::snprintf(buf, sizeof(buf), "%.0f %s", v, kUnits[unit]);
    }
    return buf;
}

std::string UpdatedText(const std::string& date) {
    static constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                              "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    if (date.size() < 7 || date[4] != '-') {
        return {};
    }
    for (const std::size_t i : {0u, 1u, 2u, 3u, 5u, 6u}) {
        if (date[i] < '0' || date[i] > '9') {
            return {};
        }
    }
    const int month = (date[5] - '0') * 10 + (date[6] - '0');
    if (month < 1 || month > 12) {
        return {};
    }
    return "Updated " + std::string(kMonths[month - 1]) + " " + date.substr(0, 4);
}

std::string StatusText(const DownloadResult& r) {
    if (!r.error.empty()) {
        return "Download failed: " + r.error;
    }
    if (r.stale) {
        return "Nothing added: the game changed";
    }
    if (!r.found_any) {
        return "No cheats for this game";
    }
    std::string text = r.added == 0   ? "No new cheats"
                       : r.added == 1 ? "1 cheat added"
                                      : std::to_string(r.added) + " cheats added";
    if (!r.warning.empty()) {
        text += " (" + r.warning + ")";
    }
    return text;
}

} // namespace PSXR::VR::Mods
