// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: Azahar VR's texture pack download and library (release/v1.6.0-rc3 c00087c07,
// src/core/custom_tex/download.cpp, packs.cpp, update.cpp), adapted as textures.h says.

#include "vr/mods/textures.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include "common/folder_link.h"
#include "vr/log.h"
#include "vr/mods/archive.h"
#include "vr/mods/http.h"
#include "vr/mods/mods_util.h"

namespace PSXR::VR::Mods::Tex {

namespace fs = std::filesystem;

namespace {

bool IdOk(std::string_view id) {
    if (id.empty() || id.size() > 64 || id.front() == '.') {
        return false;
    }
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
    });
}

bool NameCharsOk(std::string_view s, std::string_view extra) {
    return !s.empty() && s.size() <= 100 && std::all_of(s.begin(), s.end(), [&](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || extra.find(c) != std::string_view::npos;
    });
}

bool RepoOk(std::string_view repo) {
    const auto slash = repo.find('/');
    return slash != std::string_view::npos && slash > 0 &&
           repo.find('/', slash + 1) == std::string_view::npos &&
           NameCharsOk(repo.substr(0, slash), "-_.") && NameCharsOk(repo.substr(slash + 1), "-_.");
}

bool HostNameOk(std::string_view h) {
    return NameCharsOk(h, "-.") && h.find('.') != std::string_view::npos && h.front() != '.' &&
           h.front() != '-' && std::none_of(h.begin(), h.end(), [](char c) { return std::isupper(c); });
}

std::string HtmlUnescape(std::string s) {
    static const std::pair<const char*, const char*> table[] = {
        {"&amp;", "&"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&#x3D;", "="}};
    for (const auto& [from, to] : table) {
        for (std::size_t p = s.find(from); p != std::string::npos; p = s.find(from, p + 1)) {
            s.replace(p, std::strlen(from), to);
        }
    }
    return s;
}

std::string UrlEncode(std::string_view s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

std::string Attr(std::string_view tag, std::string_view name) {
    const std::string needle = std::string(name) + "=";
    for (std::size_t p = tag.find(needle); p != std::string_view::npos; p = tag.find(needle, p + 1)) {
        if (p > 0 && !std::isspace(static_cast<unsigned char>(tag[p - 1]))) {
            continue;
        }
        const std::size_t q = p + needle.size();
        if (q >= tag.size() || (tag[q] != '"' && tag[q] != '\'')) {
            continue;
        }
        const auto end = tag.find(tag[q], q + 1);
        if (end == std::string_view::npos) {
            return {};
        }
        return HtmlUnescape(std::string(tag.substr(q + 1, end - q - 1)));
    }
    return {};
}

bool Contains(std::string_view hay, std::string_view needle) {
    return hay.find(needle) != std::string_view::npos;
}

bool ContainsNoCase(std::string_view hay, std::string_view needle) {
    return Lower(std::string(hay)).find(Lower(std::string(needle))) != std::string::npos;
}

std::vector<std::string> SplitPath(const std::string& p) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= p.size()) {
        const auto slash = p.find('/', start);
        const auto part = p.substr(start, slash == std::string::npos ? slash : slash - start);
        if (!part.empty()) {
            out.push_back(part);
        }
        if (slash == std::string::npos) {
            break;
        }
        start = slash + 1;
    }
    return out;
}

std::string DirOf(const std::string& path) {
    const auto slash = path.rfind('/');
    return slash == std::string::npos ? std::string{} : path.substr(0, slash);
}

std::string BaseOf(const std::string& path) {
    const auto slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool IsImage(const std::string& base) {
    const std::string l = Lower(base);
    const auto dot = l.rfind('.');
    if (dot == std::string::npos) {
        return false;
    }
    const auto ext = l.substr(dot);
    return ext == ".png" || ext == ".dds" || ext == ".ktx2" || ext == ".jpg" || ext == ".webp";
}

std::string Str(const rapidjson::Value& o, const char* key) {
    if (!o.IsObject()) {
        return {};
    }
    const auto it = o.FindMember(key);
    return it != o.MemberEnd() && it->value.IsString() ? std::string(it->value.GetString()) : std::string{};
}

bool Bool(const rapidjson::Value& o, const char* key) {
    const auto it = o.FindMember(key);
    return it != o.MemberEnd() && it->value.IsBool() && it->value.GetBool();
}

std::optional<Source> ParseSource(const rapidjson::Value& s, std::string* why) {
    Source src;
    const std::string type = Str(s, "type");
    if (type == "github_release") {
        src.type = Source::Type::GithubRelease;
        src.repo = Str(s, "repo");
        src.tag = Str(s, "tag").empty() ? "latest" : Str(s, "tag");
        src.asset_pattern = Str(s, "asset_pattern");
        if (!RepoOk(src.repo) || src.asset_pattern.empty() ||
            src.asset_pattern.find('/') != std::string::npos ||
            (src.tag != "latest" && !NameCharsOk(src.tag, "-_.+"))) {
            *why = "bad github_release source";
            return std::nullopt;
        }
    } else if (type == "https") {
        src.type = Source::Type::Https;
        src.url = Str(s, "url");
        std::string host, path;
        if (!SplitUrl(src.url, host, path) || path.find("..") != std::string::npos ||
            !HostNameOk(host.substr(8))) {
            *why = "bad https source";
            return std::nullopt;
        }
    } else if (type == "gdrive") {
        src.type = Source::Type::Gdrive;
        src.file_id = Str(s, "file_id");
        if (!DriveIdOk(src.file_id)) {
            *why = "bad Google Drive file id (use gdrive_folder for a folder)";
            return std::nullopt;
        }
    } else if (type == "gdrive_folder") {
        src.type = Source::Type::GdriveFolder;
        src.folder_id = Str(s, "folder_id");
        src.file_pattern = Str(s, "file_pattern");
        if (!DriveIdOk(src.folder_id) || src.file_pattern.empty() || src.file_pattern.size() > 100 ||
            src.file_pattern.find('/') != std::string::npos) {
            *why = "bad gdrive_folder source (folder_id and a file_pattern are needed)";
            return std::nullopt;
        }
    } else if (type == "github_repo_path") { // PSXR: the PSP packs kept in a repository
        src.type = Source::Type::GithubRepoPath;
        src.repo = Str(s, "repo");
        src.ref = Str(s, "ref").empty() ? "main" : Str(s, "ref");
        src.path = Str(s, "path");
        while (!src.path.empty() && src.path.back() == '/') {
            src.path.pop_back();
        }
        if (!RepoOk(src.repo) || !NameCharsOk(src.ref, "-_./") ||
            src.path.find("..") != std::string::npos || (!src.path.empty() && src.path.front() == '/')) {
            *why = "bad github_repo_path source";
            return std::nullopt;
        }
    } else if (type == "link") {
        src.type = Source::Type::Link; // PSXR: listed, Unavailable (only a browser can get it)
    } else {
        *why = "unknown source type";
        return std::nullopt;
    }
    if (const auto it = s.FindMember("hosts"); it != s.MemberEnd()) {
        if (!it->value.IsArray()) {
            *why = "bad hosts (exact names only, no wildcards)";
            return std::nullopt;
        }
        for (const auto& h : it->value.GetArray()) {
            if (!h.IsString() || !HostNameOk(h.GetString())) {
                *why = "bad hosts (exact names only, no wildcards)";
                return std::nullopt;
            }
            src.hosts.emplace_back(h.GetString());
        }
    }
    return src;
}

const char* SourceName(Source::Type type) {
    switch (type) {
    case Source::Type::GithubRelease:
        return "github";
    case Source::Type::Gdrive:
        return "gdrive";
    case Source::Type::GdriveFolder:
        return "gdrive_folder";
    case Source::Type::GithubRepoPath:
        return "github_repo_path";
    case Source::Type::Link:
        return "link";
    default:
        return "https";
    }
}

constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

bool IsDir(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

bool IsLink(const fs::path& p) {
    std::error_code ec;
    return Common::FS::IsLink(p, ec);
}

std::string Canonical(const fs::path& p) {
    std::error_code ec;
    const fs::path c = fs::weakly_canonical(p, ec);
    return (ec ? p : c).generic_string();
}

std::vector<std::string> ListFiles(const std::string& root) {
    std::vector<std::string> files;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && !it->is_symlink(ec)) {
            files.push_back(it->path().lexically_relative(root).generic_string());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

// update.cpp's dates
std::string Month(const std::string& date) {
    return date.substr(0, 7);
}
bool Later(const std::string& date, const std::string& than) {
    if (date.empty() || than.empty()) {
        return false;
    }
    return date.size() == 10 && than.size() == 10 ? date > than : Month(date) > Month(than);
}
bool MaybeBefore(const std::string& date, const std::string& than) {
    if (date.empty() || than.empty()) {
        return true;
    }
    return date.size() == 10 && than.size() == 10 ? date < than : Month(date) <= Month(than);
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Catalog

bool Entry::ServesSerial(std::string_view serial) const {
    return std::find(serials.begin(), serials.end(), serial) != serials.end();
}

const Entry* Catalog::Find(std::string_view id) const {
    for (const auto& p : packs) {
        if (p.id == id) {
            return &p;
        }
    }
    return nullptr;
}

std::string SanitizeFolderName(std::string_view name) {
    std::string out;
    for (const unsigned char c : name) {
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|') {
            out += '_';
        } else {
            out += static_cast<char>(c);
        }
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.')) {
        out.erase(out.begin());
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) {
        out.pop_back();
    }
    if (out.size() > 80) {
        out.resize(80);
    }
    return out.empty() ? "Pack" : out;
}

std::optional<Catalog> ParseCatalog(std::string_view json, std::string* error,
                                    std::vector<std::string>* warnings) {
    const auto warn = [&](const std::string& id, const std::string& why) {
        if (warnings) {
            warnings->push_back((id.empty() ? "?" : id) + ": " + why);
        }
    };
    rapidjson::Document j;
    j.Parse(json.data(), json.size());
    if (j.HasParseError() || !j.IsObject() || !j.HasMember("packs") || !j["packs"].IsArray()) {
        if (error) {
            *error = "Not a texture catalog";
        }
        return std::nullopt;
    }
    Catalog catalog;
    if (j.HasMember("schema") && j["schema"].IsInt()) {
        catalog.schema = j["schema"].GetInt();
    }
    std::set<std::string> seen;
    for (const auto& p : j["packs"].GetArray()) {
        if (!p.IsObject()) {
            continue;
        }
        Entry e;
        e.id = Str(p, "id");
        if (!IdOk(e.id) || !seen.insert(e.id).second) {
            warn(e.id, "bad or repeated id");
            continue;
        }
        e.name = Str(p, "name");
        if (e.name.empty()) {
            warn(e.id, "no name");
            continue;
        }
        e.console = Str(p, "console");
        e.emulator = Str(p, "emulator");
        if (e.emulator != "pcsx2" && e.emulator != "duckstation" && e.emulator != "ppsspp") {
            warn(e.id, "emulator PSXR does not run");
            continue;
        }
        e.title = Str(p, "title");
        e.author = Str(p, "author");
        e.author_url = Str(p, "author_url");
        if (!e.author_url.empty() && e.author_url.rfind("https://", 0) != 0) {
            warn(e.id, "author_url is not https");
            continue;
        }
        e.homepage = Str(p, "homepage");
        e.licence = Str(p, "licence");
        e.notes = Str(p, "notes");
        if (const std::string updated = Str(p, "updated"); !updated.empty()) {
            if (ParseIsoDate(updated)) {
                e.updated = updated.size() == 7 ? updated : ParseIsoDate(updated).value();
            } else {
                warn(e.id, "bad updated date (ignored)");
            }
        }
        e.verified = Bool(p, "verified");
        e.recommended = Bool(p, "recommended");
        bool serials_ok = p.HasMember("serials") && p["serials"].IsArray() && !p["serials"].Empty();
        if (serials_ok) {
            for (const auto& t : p["serials"].GetArray()) {
                if (!t.IsString() || !NameCharsOk(t.GetString(), "-")) {
                    serials_ok = false;
                    break;
                }
                e.serials.emplace_back(t.GetString());
            }
        }
        if (!serials_ok) {
            warn(e.id, "bad serials");
            continue;
        }
        if (p.HasMember("size") && p["size"].IsUint64()) {
            e.size = p["size"].GetUint64();
        }
        e.sha256 = Lower(Str(p, "sha256"));
        if (!e.sha256.empty() &&
            (e.sha256.size() != 64 || !std::all_of(e.sha256.begin(), e.sha256.end(), [](unsigned char c) {
                 return std::isxdigit(c);
             }))) {
            warn(e.id, "bad sha256");
            continue;
        }
        e.format = Str(p, "format").empty() ? "auto" : Str(p, "format");
        if (e.format != "auto" && e.format != "zip" && e.format != "7z" && e.format != "rar") {
            warn(e.id, "unknown format");
            continue;
        }
        e.folder = SanitizeFolderName(Str(p, "folder").empty() ? e.name : Str(p, "folder"));
        if (!p.HasMember("source") || !p["source"].IsObject()) {
            warn(e.id, "no source");
            continue;
        }
        std::string why;
        auto source = ParseSource(p["source"], &why);
        if (!source) {
            warn(e.id, why);
            continue;
        }
        e.source = std::move(*source);
        catalog.packs.push_back(std::move(e));
    }
    return catalog;
}

// ---------------------------------------------------------------------------------------------
// Pure parts

bool SplitUrl(const std::string& url, std::string& host, std::string& path) {
    constexpr std::string_view scheme = "https://";
    if (url.compare(0, scheme.size(), scheme) != 0) {
        return false;
    }
    const auto slash = url.find('/', scheme.size());
    host = url.substr(0, slash);
    path = slash == std::string::npos ? "/" : url.substr(slash);
    return host.size() > scheme.size() && host.find('@') == std::string::npos &&
           host.find(':', scheme.size()) == std::string::npos;
}

bool HostAllowed(const std::string& host, const std::vector<std::string>& extra) {
    static const char* allowed[] = {"https://github.com",
                                    "https://api.github.com",
                                    "https://raw.githubusercontent.com",
                                    "https://objects.githubusercontent.com",
                                    "https://release-assets.githubusercontent.com",
                                    "https://codeload.github.com",
                                    "https://drive.google.com",
                                    "https://drive.usercontent.google.com"};
    for (const char* a : allowed) {
        if (host == a) {
            return true;
        }
    }
    for (const auto& e : extra) {
        if (host == "https://" + e) {
            return true;
        }
    }
    return false;
}

bool DriveIdOk(std::string_view id) {
    return id.size() >= 10 && id.size() <= 80 && std::all_of(id.begin(), id.end(), [](char c) {
               return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_';
           });
}

std::string DriveUrl(std::string_view file_id) {
    return "https://drive.usercontent.google.com/download?id=" + std::string(file_id) +
           "&export=download&confirm=t";
}

DrivePage ParseDrivePage(std::string_view html) {
    DrivePage page;
    for (auto f = html.find("<form"); f != std::string_view::npos; f = html.find("<form", f + 1)) {
        const auto tag_end = html.find('>', f);
        if (tag_end == std::string_view::npos) {
            break;
        }
        const std::string action = Attr(html.substr(f, tag_end - f), "action");
        const auto form_end = html.find("</form>", tag_end);
        if (action.empty() || !Contains(action, "/download")) {
            continue;
        }
        std::string query;
        const auto body = html.substr(tag_end, form_end == std::string_view::npos ? std::string_view::npos
                                                                                  : form_end - tag_end);
        for (auto i = body.find("<input"); i != std::string_view::npos; i = body.find("<input", i + 1)) {
            const auto ie = body.find('>', i);
            if (ie == std::string_view::npos) {
                break;
            }
            const auto input = body.substr(i, ie - i);
            const std::string name = Attr(input, "name");
            if (name.empty() || (Attr(input, "type") != "hidden" && !Attr(input, "type").empty())) {
                continue;
            }
            query += (query.empty() ? "" : "&") + UrlEncode(name) + "=" + UrlEncode(Attr(input, "value"));
        }
        std::string url = action;
        if (url.front() == '/') {
            url = "https://drive.usercontent.google.com" + url;
        }
        std::string host, path;
        if (!SplitUrl(url, host, path) || !HostAllowed(host) || query.empty() ||
            url.find('?') != std::string::npos) {
            continue;
        }
        page.kind = DrivePage::Kind::Confirm;
        page.url = url + "?" + query;
        return page;
    }
    if (ContainsNoCase(html, "too many users have viewed or downloaded") ||
        ContainsNoCase(html, "download quota") || ContainsNoCase(html, "quota exceeded") ||
        ContainsNoCase(html, "can't view or download this file at this time") ||
        ContainsNoCase(html, "can&#39;t view or download this file at this time")) {
        page.kind = DrivePage::Kind::Quota;
        page.error = "Google Drive: too many downloads of this file today, try again later";
        return page;
    }
    if (ContainsNoCase(html, "you need access") || ContainsNoCase(html, "request access") ||
        ContainsNoCase(html, "accounts.google.com/servicelogin") ||
        ContainsNoCase(html, "sign in to continue")) {
        page.kind = DrivePage::Kind::NoAccess;
        page.error = "Google Drive: the file is not shared publicly";
        return page;
    }
    if (ContainsNoCase(html, "does not exist") || ContainsNoCase(html, "file not found") ||
        ContainsNoCase(html, "was not found")) {
        page.kind = DrivePage::Kind::NotFound;
        page.error = "Google Drive: file not found";
        return page;
    }
    page.error = "Google Drive sent a web page instead of the file";
    return page;
}

std::vector<DriveItem> ParseDriveFolder(std::string_view html) {
    std::vector<DriveItem> out;
    constexpr std::string_view open = "id=\"entry-";
    for (auto p = html.find(open); p != std::string_view::npos;) {
        const auto next = html.find(open, p + open.size());
        const auto chunk = html.substr(p, next == std::string_view::npos ? std::string_view::npos : next - p);
        p = next;
        DriveItem item;
        const auto id_end = chunk.find('"', open.size());
        if (id_end == std::string_view::npos) {
            continue;
        }
        item.id = std::string(chunk.substr(open.size(), id_end - open.size()));
        const auto href = chunk.find("href=\"");
        if (href != std::string_view::npos) {
            const auto end = chunk.find('"', href + 6);
            const auto url = chunk.substr(href + 6, end == std::string_view::npos ? 0 : end - href - 6);
            item.is_folder = Contains(url, "/folders/");
        }
        constexpr std::string_view title = "class=\"flip-entry-title\">";
        const auto t = chunk.find(title);
        if (t == std::string_view::npos) {
            continue;
        }
        const auto t_end = chunk.find("</div>", t);
        item.name = HtmlUnescape(std::string(
            chunk.substr(t + title.size(), t_end == std::string_view::npos ? 0 : t_end - t - title.size())));
        constexpr std::string_view modified = "class=\"flip-entry-last-modified\"><div>";
        if (const auto m = chunk.find(modified); m != std::string_view::npos) {
            const auto m_end = chunk.find("</div>", m + modified.size());
            if (m_end != std::string_view::npos && m_end - m - modified.size() <= 32) {
                item.modified = HtmlUnescape(
                    std::string(chunk.substr(m + modified.size(), m_end - m - modified.size())));
            }
        }
        if (DriveIdOk(item.id) && !item.name.empty()) {
            out.push_back(std::move(item));
        }
    }
    return out;
}

std::optional<DriveItem> PickDriveFile(const DriveLister& list, const std::string& folder_id,
                                       const std::string& pattern, std::string* error, int max_depth,
                                       int max_listings) {
    std::vector<std::pair<std::string, int>> queue{{folder_id, 0}};
    int listings = 0;
    bool root_read = false;
    for (std::size_t i = 0; i < queue.size() && listings < max_listings; ++i) {
        const auto [id, depth] = queue[i];
        ++listings;
        auto items = list(id);
        if (!items) {
            continue;
        }
        root_read = true;
        std::sort(items->begin(), items->end(),
                  [](const DriveItem& a, const DriveItem& b) { return a.name < b.name; });
        for (const auto& item : *items) {
            if (!item.is_folder && GlobMatch(pattern, item.name)) {
                return item;
            }
        }
        if (depth < max_depth) {
            for (const auto& item : *items) {
                if (item.is_folder) {
                    queue.emplace_back(item.id, depth + 1);
                }
            }
        }
    }
    if (error) {
        *error = root_read ? "Google Drive: no file named \"" + pattern + "\" in the folder"
                           : "Google Drive: the folder could not be read (is it shared publicly?)";
    }
    return std::nullopt;
}

PackStyle StyleOf(std::string_view emulator) {
    return emulator == "ppsspp" ? PackStyle::TexturesIni : PackStyle::Replacements;
}

std::optional<PackFolder> FindPackFolder(const std::vector<std::string>& files, PackStyle style,
                                         const std::string& under) {
    std::set<std::string> image_dirs;
    std::optional<std::string> anchor; // the shallowest replacements/ parent, or textures.ini folder
    std::size_t anchor_depth = 0;
    for (const auto& f : files) {
        if (!under.empty() && f.rfind(under + "/", 0) != 0) {
            continue;
        }
        const auto parts = SplitPath(f);
        if (std::any_of(parts.begin(), parts.end(), [](const std::string& p) {
                return p == "__MACOSX" || p.rfind("._", 0) == 0;
            })) {
            continue;
        }
        const std::string base = BaseOf(f);
        if (IsImage(base)) {
            image_dirs.insert(DirOf(f));
        }
        std::optional<std::string> here;
        if (style == PackStyle::TexturesIni && Lower(base) == "textures.ini") {
            here = DirOf(f);
        } else if (style == PackStyle::Replacements) {
            for (std::size_t i = 0; i + 1 < parts.size(); i++) {
                if (Lower(parts[i]) == "replacements") {
                    std::string parent;
                    for (std::size_t k = 0; k < i; k++) {
                        parent += (parent.empty() ? "" : "/") + parts[k];
                    }
                    here = parent;
                    break;
                }
            }
        }
        if (here) {
            const std::size_t depth = SplitPath(*here).size();
            if (!anchor || depth < anchor_depth || (depth == anchor_depth && *here < *anchor)) {
                anchor = *here;
                anchor_depth = depth;
            }
        }
    }
    if (image_dirs.empty()) {
        return std::nullopt;
    }
    if (anchor) {
        return PackFolder{*anchor, false};
    }
    std::vector<std::string> common = SplitPath(*image_dirs.begin());
    for (const auto& d : image_dirs) {
        const auto parts = SplitPath(d);
        std::size_t n = 0;
        while (n < common.size() && n < parts.size() && common[n] == parts[n]) {
            ++n;
        }
        common.resize(n);
    }
    std::string lca;
    for (const auto& c : common) {
        lca += (lca.empty() ? "" : "/") + c;
    }
    return PackFolder{lca, style == PackStyle::Replacements};
}

uint64_t RequiredSpace(uint64_t archive_size, uint64_t already) {
    constexpr uint64_t margin = 256ull * 1024 * 1024;
    const uint64_t left = archive_size > already ? archive_size - already : 0;
    return left + archive_size + margin;
}

std::string SizeText(uint64_t bytes) {
    if (bytes == 0) {
        return {};
    }
    constexpr double mb = 1024.0 * 1024.0;
    char buf[32];
    if (bytes < 1024ull * 1024 * 1024) {
        std::snprintf(buf, sizeof(buf), "%llu MB",
                      static_cast<unsigned long long>(std::max<uint64_t>(1, static_cast<uint64_t>(bytes / mb + 0.5))));
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f GB", static_cast<double>(bytes) / (1024.0 * mb));
    }
    return buf;
}

std::string FreeSpaceError(uint64_t required, uint64_t available) {
    if (required <= available) {
        return {};
    }
    return "Not enough free space: " + SizeText(required) + " needed, " +
           (available == 0 ? std::string("0 MB") : SizeText(available)) + " free";
}

std::optional<uint64_t> FreeSpace(const std::string& dir) {
    std::error_code ec;
    fs::path p = dir;
    while (!p.empty() && !fs::exists(p, ec)) {
        p = p.parent_path();
    }
    if (p.empty()) {
        return std::nullopt;
    }
    const auto info = fs::space(p, ec);
    if (ec) {
        return std::nullopt;
    }
    return static_cast<uint64_t>(info.available);
}

std::string UpdatedText(const std::string& iso_in) {
    const auto d = ParseIsoDate(iso_in);
    if (!d) {
        return {};
    }
    const int m = std::stoi(d->substr(5, 2));
    return std::string("Updated ") + kMonths[m - 1] + " " + d->substr(0, 4);
}

// ---------------------------------------------------------------------------------------------
// Marker

std::optional<Marker> ReadMarker(const std::string& folder) {
    const auto text = ReadFile((fs::path(folder) / kMarker).string(), 64 * 1024);
    if (!text) {
        return std::nullopt;
    }
    rapidjson::Document j;
    j.Parse(text->data(), text->size());
    if (j.HasParseError() || !j.IsObject()) {
        return std::nullopt;
    }
    Marker m;
    m.id = Str(j, "id");
    m.source = Str(j, "source");
    m.updated = Str(j, "updated");
    m.catalog_updated = Str(j, "catalog_updated");
    m.sha256 = Lower(Str(j, "sha256"));
    m.file_id = Str(j, "file_id");
    if (j.HasMember("size") && j["size"].IsUint64()) {
        m.size = j["size"].GetUint64();
    }
    return m;
}

bool WriteMarker(const std::string& folder, const Marker& marker) {
    rapidjson::StringBuffer sb;
    rapidjson::Writer<rapidjson::StringBuffer> w(sb);
    w.StartObject();
    const auto add = [&](const char* key, const std::string& value, bool always = false) {
        if (always || !value.empty()) {
            w.Key(key);
            w.String(value.c_str(), static_cast<rapidjson::SizeType>(value.size()));
        }
    };
    add("id", marker.id, true);
    add("source", marker.source, true);
    add("updated", marker.updated);
    add("catalog_updated", marker.catalog_updated);
    add("sha256", marker.sha256);
    add("file_id", marker.file_id);
    if (marker.size > 0) {
        w.Key("size");
        w.Uint64(marker.size);
    }
    w.EndObject();
    return WriteFileAtomic((fs::path(folder) / kMarker).string(), sb.GetString());
}

bool Newer(const Marker& installed, const Entry& entry) {
    using Type = Source::Type;
    if (installed.id.empty() || installed.id != entry.id) {
        return false;
    }
    const bool catalog_dates = entry.source.type == Type::Gdrive || entry.source.type == Type::Https ||
                               entry.source.type == Type::GithubRepoPath;
    const std::string then =
        !installed.catalog_updated.empty()                                             ? installed.catalog_updated
        : catalog_dates && installed.source == SourceName(entry.source.type) ? installed.updated
                                                                                       : std::string{};
    if (!installed.sha256.empty() && !entry.sha256.empty()) {
        return installed.sha256 != entry.sha256 && !MaybeBefore(entry.updated, then);
    }
    if (!Later(entry.updated, then)) {
        return false;
    }
    const bool sizes = installed.size > 0 && entry.size > 0;
    const bool other_size = sizes && installed.size != entry.size;
    if (catalog_dates) {
        return !sizes || other_size || installed.file_id != entry.source.file_id;
    }
    return entry.source.type != Type::GdriveFolder && other_size;
}

// ---------------------------------------------------------------------------------------------
// Packs (packs.cpp)

std::string Place::Load() const {
    return (fs::path(textures_root) / folder).string();
}

std::string Place::Library() const {
    return (fs::path(textures_root) / ".psxr-packs" / folder).string();
}

namespace {

Pack MakePack(const fs::path& folder, const Catalog& catalog, bool managed) {
    Pack p;
    p.path = folder.generic_string();
    p.id = Canonical(folder);
    p.managed = managed;
    std::error_code oec;
    p.optimized = fs::is_regular_file(folder / kOptimizedMarker, oec); // PSXR next-optimize
    const auto marker = ReadMarker(p.path);
    if (marker) {
        p.catalog_id = marker->id;
        const Entry* e = catalog.Find(marker->id);
        p.name = e ? e->name : folder.filename().string();
    } else {
        p.name = folder.filename().string();
    }
    return p;
}

/// The real folder at the load place moves into the library (Azahar's BackUpRealFolder). The
/// player's own (no marker) gets the name "Original" (or its pack.json's... PSXR packs have none).
Result BackUpRealFolder(const Place& place, const fs::path& load) {
    Result r;
    std::error_code ec;
    if (fs::is_empty(load, ec)) {
        fs::remove(load, ec);
        r.ok = !ec;
        r.error = ec ? "Could not remove the empty folder: " + ec.message() : "";
        return r;
    }
    const fs::path lib = place.Library();
    fs::create_directories(lib, ec);
    if (ec) {
        r.error = "Could not create " + lib.generic_string() + ": " + ec.message();
        return r;
    }
    const auto marker = ReadMarker(load.string());
    const std::string base = marker && !marker->id.empty() ? SanitizeFolderName(marker->id) : "Original";
    fs::path target = lib / base;
    for (int n = 2; fs::exists(fs::symlink_status(target, ec)); ++n) {
        target = lib / (base + " " + std::to_string(n));
    }
    fs::rename(load, target, ec);
    if (ec) {
        r.error = "Could not move the existing folder into the library: " + ec.message();
        return r;
    }
    VR_LOG_INFO("mods: textures: moved %s to %s", load.string().c_str(),
                target.string().c_str());
    r.ok = true;
    r.moved = target.string();
    return r;
}

Result ClearLoadPlace(const Place& place, const fs::path& load) {
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(load, ec);
    if (!fs::exists(st)) {
        return {true, {}};
    }
    if (Common::FS::IsLink(st)) {
        fs::remove(load, ec);
        return ec ? Result{false, "Could not remove the link: " + ec.message()} : Result{true, {}};
    }
    if (fs::is_directory(st)) {
        return BackUpRealFolder(place, load);
    }
    return {false, "The texture place is a file, not a folder: " + load.generic_string()};
}

/// PSXR next-optimize: an Optimize for Frame copy still being made or stopped: "<pack>-astc4x4"
/// beside <pack>, without the marker the converter writes last.
bool OptimizingCopy(const fs::path& folder) {
    const std::string name = folder.filename().string();
    const std::string suffix = kOptimizedSuffix;
    if (name.size() <= suffix.size() || !name.ends_with(suffix)) {
        return false;
    }
    std::error_code ec;
    const fs::path source = folder.parent_path() / name.substr(0, name.size() - suffix.size());
    return !fs::is_regular_file(folder / kOptimizedMarker, ec) &&
           (IsDir(source) || IsDir(source.string() + "-original"));
}

std::optional<Pack> ActivePack(const Place& place, const Catalog& catalog) {
    const fs::path load = place.Load();
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(load, ec);
    if (!fs::exists(st) || !IsDir(load) || fs::is_empty(load, ec)) {
        return std::nullopt;
    }
    if (Common::FS::IsLink(st)) {
        const fs::path target = fs::canonical(load, ec);
        if (ec) {
            return std::nullopt;
        }
        const bool managed = target.parent_path() == fs::weakly_canonical(place.Library(), ec);
        Pack pack = MakePack(target, catalog, managed);
        pack.active = true;
        return pack;
    }
    // A real folder: a pack of ours moved into place (shared storage), or the player's own.
    Pack pack = MakePack(load, catalog, ReadMarker(load.string()).has_value());
    pack.active = true;
    return pack;
}

} // namespace

std::vector<Pack> ListPacks(const Place& place, const Catalog& catalog) {
    std::vector<Pack> packs;
    std::set<std::string> seen;
    std::error_code ec;
    for (fs::directory_iterator it(place.Library(), ec), end; !ec && it != end; it.increment(ec)) {
        if (IsDir(it->path()) && !it->path().filename().string().starts_with('.') &&
            !OptimizingCopy(it->path())) {
            Pack p = MakePack(it->path(), catalog, true);
            if (seen.insert(p.id).second) {
                packs.push_back(std::move(p));
            }
        }
    }
    const std::optional<Pack> active = ActivePack(place, catalog);
    if (active && seen.insert(active->id).second) {
        packs.push_back(*active);
    }
    for (Pack& p : packs) {
        p.active = active && p.id == active->id;
    }
    std::sort(packs.begin(), packs.end(), [](const Pack& a, const Pack& b) {
        const std::string la = Lower(a.name), lb = Lower(b.name);
        return la != lb ? la < lb : a.path < b.path;
    });
    return packs;
}

Result Activate(const Place& place, const Pack& pack) {
    Result r;
    std::error_code ec;
    const fs::path load = place.Load();
    if (pack.path.empty() || !IsDir(pack.path)) {
        r.error = "The texture pack folder is missing: " + pack.path;
        return r;
    }
    const std::string target = Canonical(pack.path);
    if (const auto active = ActivePack(place, {}); active && active->id == target) {
        r.ok = true;
        return r;
    }
    fs::create_directories(load.parent_path(), ec);
    Result clear = ClearLoadPlace(place, load);
    if (!clear.ok) {
        return clear;
    }
    r.moved = clear.moved;
    const fs::path tmp = load.parent_path() / ("." + place.folder + ".tmp");
    fs::remove(tmp, ec);
    ec.clear();
    Common::FS::CreateFolderLink(target, tmp, ec); // Windows: a junction
    if (!ec) {
        fs::rename(tmp, load, ec); // atomic
        if (!ec) {
            r.ok = true;
            return r;
        }
        std::error_code ignore;
        fs::remove(tmp, ignore);
        r.error = "Could not switch the pack: " + ec.message();
        return r;
    }
    // PSXR: no symlinks here (Android's shared storage): the pack itself moves into place.
    VR_LOG_INFO("mods: textures: no link at %s (%s): the pack moves into place", tmp.string().c_str(),
                ec.message().c_str());
    ec.clear();
    fs::rename(target, load, ec);
    if (ec) {
        r.error = "Could not switch the pack: " + ec.message();
        return r;
    }
    r.ok = true;
    return r;
}

Result Deactivate(const Place& place) {
    return ClearLoadPlace(place, place.Load());
}

Result DeletePack(const Place& place, const Pack& pack) {
    Result r;
    std::error_code ec;
    // Azahar's delete.cpp: any pack in the library, also one from a zip or put there by hand
    if (!pack.managed) {
        r.error = "Not in the library";
        return r;
    }
    if (pack.active) {
        if (Result d = Deactivate(place); !d.ok) {
            return d;
        }
    }
    // After Deactivate a pack that was moved into place is back in the library under its id.
    fs::path dir = pack.path;
    if (!IsDir(dir) || IsLink(dir)) {
        for (const Pack& p : ListPacks(place, {})) {
            if (p.managed && p.catalog_id == pack.catalog_id && !p.catalog_id.empty()) {
                dir = p.path;
            }
        }
    }
    if (Canonical(dir).rfind(Canonical(place.Library()) + "/", 0) != 0) {
        r.error = "Not in the library";
        return r;
    }
    // PSXR next-optimize: an Optimize for Frame copy still being made or stopped (no marker) goes
    // with its pack: with the pack gone nothing would hide it any more, and it would look finished
    std::string base = dir.filename().string();
    if (base.size() > 9 && base.ends_with("-original")) {
        base.resize(base.size() - 9); // the converter's OptimizedPath drops it
    }
    const fs::path copy = dir.parent_path() / (base + kOptimizedSuffix);
    const bool unfinished_copy = IsDir(copy) && !IsLink(copy) && OptimizingCopy(copy);
    fs::remove_all(dir, ec);
    r.ok = !ec;
    if (ec) {
        r.error = "Could not delete the pack: " + ec.message();
        return r;
    }
    if (unfinished_copy) {
        std::error_code cec;
        fs::remove_all(copy, cec);
        VR_LOG_INFO("mods: textures: the unfinished optimized copy %s %s", copy.string().c_str(),
                    cec ? ("stays: " + cec.message()).c_str() : "is deleted too");
    }
    return r;
}

// ---------------------------------------------------------------------------------------------
// Downloader

bool ListedBefore(const PackInfo& a, const PackInfo& b) {
    if (a.verified != b.verified) {
        return a.verified;
    }
    if (a.recommended != b.recommended) {
        return a.recommended;
    }
    return a.name < b.name;
}

Downloader::~Downloader() {
    cancel_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
}

void Downloader::SetCatalog(Catalog catalog) {
    std::lock_guard lock{mutex_};
    catalog_ = std::move(catalog);
}

Catalog Downloader::GetCatalog() const {
    std::lock_guard lock{mutex_};
    return catalog_;
}

std::vector<PackInfo> Downloader::ListFor(const std::string& serial, const Place& place) const {
    std::vector<Entry> entries;
    Catalog catalog;
    {
        std::lock_guard lock{mutex_};
        catalog = catalog_;
    }
    for (const auto& e : catalog.packs) {
        if (e.ServesSerial(serial)) {
            entries.push_back(e);
        }
    }
    const std::vector<Pack> packs = ListPacks(place, catalog);
    std::vector<PackInfo> out;
    std::error_code ec;
    for (const Entry& e : entries) {
        PackInfo info;
        info.id = e.id;
        info.name = e.name;
        info.author = e.author;
        info.notes = e.notes;
        info.size = e.size;
        info.size_text = SizeText(e.size);
        info.verified = e.verified;
        info.recommended = e.recommended;
        info.updated = e.updated;
        info.unavailable = e.source.type == Source::Type::Link;
        info.unsupported = !Archive::OpensFormat(e.format);
        const fs::path part = fs::path(place.downloads) / (e.id + ".part");
        if (fs::exists(part, ec)) {
            info.partial_bytes = static_cast<uint64_t>(fs::file_size(part, ec));
            info.partial = !ec && info.partial_bytes > 0;
        }
        for (const Pack& p : packs) {
            // PSXR next-optimize: an Optimize for Frame copy has its pack's marker (linked with the DDS),
            // but it is not the download: once the original is removed the pack can be downloaded again
            // (Azahar's copy has no marker; Remove Original's question says so)
            if (p.catalog_id != e.id || p.optimized) {
                continue;
            }
            info.installed = true;
            info.folder = p.path;
            if (const auto m = ReadMarker(p.path)) {
                if (Newer(*m, e)) {
                    info.update = true;
                } else if (!m->updated.empty()) {
                    info.updated = m->updated;
                }
            }
        }
        out.push_back(std::move(info));
    }
    std::stable_sort(out.begin(), out.end(), ListedBefore);
    return out;
}

State Downloader::GetState() const {
    std::lock_guard lock{mutex_};
    State s = state_;
    if (s.Busy()) {
        s.unpack_percent = s.phase == State::Phase::Extracting ? unpack_percent_.load() : -1;
        s.bytes_done = done_.load();
        s.bytes_total = total_.load();
        if (s.phase == State::Phase::Downloading && !receiving_.load()) {
            s.phase = State::Phase::Resolving;
            s.text = kPreparing;
        }
    }
    return s;
}

void Downloader::SetState(State::Phase phase, const std::string& text) {
    std::lock_guard lock{mutex_};
    state_.phase = phase;
    state_.text = text;
}

void Downloader::Fail(const std::string& error) {
    std::lock_guard lock{mutex_};
    if (cancel_.load() || error == "Cancelled") {
        state_.phase = State::Phase::Cancelled;
        state_.text = "Cancelled";
        state_.error.clear();
    } else {
        state_.phase = State::Phase::Failed;
        state_.text = "Failed";
        state_.error = error;
    }
    VR_LOG_INFO("mods: textures: %s %s%s%s", state_.pack_id.c_str(), state_.text.c_str(),
                state_.error.empty() ? "" : ": ", state_.error.c_str());
}

void Downloader::Cancel() {
    cancel_ = true;
}

void Downloader::Acknowledge() {
    std::lock_guard lock{mutex_};
    if (!state_.Busy()) {
        state_ = State{};
    }
}

bool Downloader::Start(const std::string& pack_id, const std::string& serial, const Place& place) {
    Entry entry;
    std::string update_folder;
    {
        std::lock_guard lock{mutex_};
        if (state_.Busy()) {
            return false;
        }
        const Entry* e = catalog_.Find(pack_id);
        if (!e || !e->ServesSerial(serial) || e->source.type == Source::Type::Link) {
            return false;
        }
        entry = *e;
        state_ = State{};
        state_.phase = State::Phase::Resolving;
        state_.pack_id = pack_id;
        state_.text = kPreparing;
        state_.bytes_total = entry.size;
    }
    for (const Pack& p : ListPacks(place, GetCatalog())) {
        if (p.catalog_id == pack_id && p.managed) {
            update_folder = p.path; // downloaded again or updated: replaces it
        }
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    cancel_ = false;
    receiving_ = false;
    done_ = 0;
    total_ = entry.size;
    worker_ = std::thread([this, entry = std::move(entry), place, update_folder] {
        Run(entry, place, update_folder);
    });
    return true;
}

namespace {

bool IsDriveHost(const std::string& host) {
    return host == "https://drive.google.com" || host == "https://drive.usercontent.google.com";
}

std::optional<std::vector<DriveItem>> ListDriveFolder(const std::string& folder_id,
                                                      const std::atomic_bool* cancel) {
    Http::Request req;
    req.url = "https://drive.google.com/embeddedfolderview?id=" + folder_id;
    req.max_bytes = 2 * 1024 * 1024;
    req.cancel = cancel;
    const auto r = Http::Get(req);
    if (r.status != 200 || !r.error.empty()) {
        return std::nullopt;
    }
    return ParseDriveFolder(r.body);
}

} // namespace

std::string Downloader::FetchSource(const Entry& entry, const Source& source, const std::string& part) {
    std::error_code ec;
    std::vector<std::string> extra = source.hosts;
    std::string url;
    uint64_t expected = entry.size;

    switch (source.type) {
    case Source::Type::GithubRelease: {
        SetState(State::Phase::Resolving, kPreparing);
        Http::Request req;
        req.url = "https://api.github.com/repos/" + source.repo + "/releases/" +
                  (source.tag == "latest" ? std::string("latest") : "tags/" + source.tag);
        req.max_bytes = 4 * 1024 * 1024;
        req.cancel = &cancel_;
        req.accept = "application/vnd.github+json";
        const auto r = Http::Get(req);
        if (cancel_) {
            return "Cancelled";
        }
        if (!r.error.empty() || r.status == 0) {
            return r.error.empty() ? "No reply from GitHub" : r.error;
        }
        if (r.status != 200) {
            return r.status == 404 ? "Release not found" : "Server returned " + std::to_string(r.status);
        }
        rapidjson::Document j;
        j.Parse(r.body.data(), r.body.size());
        if (j.HasParseError() || !j.IsObject() || !j.HasMember("assets") || !j["assets"].IsArray()) {
            return "Release information not readable";
        }
        live_updated_ = ParseIsoDate(Str(j, "published_at")).value_or("");
        for (const auto& a : j["assets"].GetArray()) {
            if (GlobMatch(source.asset_pattern, Str(a, "name"))) {
                url = Str(a, "browser_download_url");
                if (a.HasMember("size") && a["size"].IsUint64()) {
                    expected = a["size"].GetUint64();
                }
                break;
            }
        }
        if (url.empty()) {
            return "The release has no matching file";
        }
        break;
    }
    case Source::Type::Https: {
        url = source.url;
        std::string host, path;
        if (SplitUrl(url, host, path)) {
            extra.push_back(host.substr(8));
        }
        break;
    }
    case Source::Type::Gdrive:
        url = DriveUrl(source.file_id);
        break;
    case Source::Type::GdriveFolder: {
        SetState(State::Phase::Resolving, kPreparing);
        std::string error;
        const DriveLister lister = [this](const std::string& id) { return ListDriveFolder(id, &cancel_); };
        const auto item = PickDriveFile(lister, source.folder_id, source.file_pattern, &error);
        if (cancel_) {
            return "Cancelled";
        }
        if (!item) {
            return error;
        }
        url = DriveUrl(item->id);
        break;
    }
    case Source::Type::GithubRepoPath:
        // PSXR: the repository's files as GitHub zips them (the size is the catalogue's estimate)
        url = "https://codeload.github.com/" + source.repo + "/zip/refs/heads/" + source.ref;
        break;
    case Source::Type::Link:
        return "Only a Browser Can Download It";
    }

    const uint64_t existing = fs::exists(part, ec) ? static_cast<uint64_t>(fs::file_size(part, ec)) : 0;
    const auto check_space = [&](uint64_t total, uint64_t resume) {
        const auto free = FreeSpace(fs::path(part).parent_path().string());
        return free ? FreeSpaceError(RequiredSpace(total, resume), *free) : std::string{};
    };
    if (expected > 0) {
        if (const auto problem = check_space(expected, existing); !problem.empty()) {
            return problem;
        }
    }
    receiving_ = false;
    SetState(State::Phase::Downloading, "Downloading");
    total_ = expected;
    done_ = existing;
    uint64_t resume = existing;
    if (existing > 0) {
        VR_LOG_INFO("mods: textures: %s: %llu bytes kept from the last try: asking for the rest "
                    "(Range: bytes=%llu-)",
                    entry.id.c_str(), static_cast<unsigned long long>(existing),
                    static_cast<unsigned long long>(existing));
    }
    bool retried_range = false;
    int confirms = 0;
    for (int hop = 0; hop < 12; ++hop) {
        std::string host, path;
        if (!SplitUrl(url, host, path) || !HostAllowed(host, extra)) {
            return "Download refused: not an allowed host";
        }
        Http::Request req;
        req.url = url;
        req.file = part;
        req.resume = resume;
        req.cancel = &cancel_;
        req.progress = [this](uint64_t done, uint64_t total) {
            receiving_ = true;
            done_ = done;
            if (total > 0) {
                total_ = total;
            }
        };
        const Http::Reply step = Http::Get(req);
        if (step.cancelled || cancel_) {
            VR_LOG_INFO("mods: textures: %s: cancelled with %llu bytes in %s (kept for the next try)",
                        entry.id.c_str(),
                        static_cast<unsigned long long>(fs::exists(part, ec) ? fs::file_size(part, ec) : 0),
                        part.c_str());
            return "Cancelled";
        }
        if (step.is_file && resume > 0) {
            if (step.status == 206) {
                VR_LOG_INFO("mods: textures: %s: the host sent the rest (206 from byte %llu): the kept "
                            "%llu bytes are used",
                            entry.id.c_str(), static_cast<unsigned long long>(resume),
                            static_cast<unsigned long long>(resume));
            } else {
                VR_LOG_INFO("mods: textures: %s: the host sent the whole file (%d): the kept %llu bytes "
                            "were dropped",
                            entry.id.c_str(), step.status, static_cast<unsigned long long>(resume));
            }
        }
        if (step.is_file) {
            if (!step.error.empty()) {
                return step.error;
            }
            const uint64_t size = static_cast<uint64_t>(fs::file_size(part, ec));
            if (step.total && size != *step.total) {
                return "The download was cut short, start it again to resume";
            }
            return {};
        }
        if (step.status == 429) {
            return "The site is limiting downloads from this network. Try again later.";
        }
        if (step.status >= 300 && step.status < 400 && !step.location.empty()) {
            url = step.location.front() == '/' ? host + step.location : step.location;
            continue;
        }
        if (step.status == 416 && resume > 0 && !retried_range) {
            VR_LOG_INFO("mods: textures: %s: the host refused the range (416): the kept %llu bytes are "
                        "dropped, from the start",
                        entry.id.c_str(), static_cast<unsigned long long>(resume));
            fs::remove(part, ec);
            resume = 0;
            done_ = 0;
            retried_range = true;
            continue;
        }
        if (IsDriveHost(host) && !step.body.empty()) {
            const DrivePage page = ParseDrivePage(step.body);
            if (page.kind == DrivePage::Kind::Confirm && confirms < 2) {
                ++confirms;
                url = page.url;
                continue;
            }
            return page.error.empty() ? "Google Drive did not give the file" : page.error;
        }
        if (step.status == 0) {
            return step.error.empty() ? "No connection" : step.error;
        }
        if (step.status == 404) {
            return "Download not found (404)";
        }
        if (step.status == 200 && !step.body.empty()) {
            return "The link leads to a web page, not a file";
        }
        return "The host refused the download (" + std::to_string(step.status) + ")";
    }
    return "Too many redirects";
}

void Downloader::Run(Entry entry, Place place, std::string update_folder) {
    std::error_code ec;
    live_updated_.clear();
    fs::create_directories(place.downloads, ec);
    if (ec) {
        return Fail("Cannot make the download folder");
    }
    const std::string part = (fs::path(place.downloads) / (entry.id + ".part")).string();
    {
        // A kept partial file of another version is not continued (Azahar's .part.version)
        const std::string key = entry.updated + " " + entry.sha256 + " " + entry.source.file_id + " " +
                                std::to_string(entry.size);
        const std::string key_file = part + ".version";
        if (ReadFile(key_file, 4096).value_or("") != key) {
            if (fs::exists(part, ec)) {
                VR_LOG_INFO("mods: textures: %s: the kept part is of another version: dropped",
                            entry.id.c_str());
            }
            fs::remove(part, ec);
            WriteFileAtomic(key_file, key);
        }
    }
    if (!Archive::OpensFormat(entry.format)) {
        // Azahar's Installable(): an archive this build can't open isn't downloaded at all
        VR_LOG_INFO("mods: textures: %s: a %s archive, which this build can't open", entry.id.c_str(),
                    entry.format.c_str());
        return Fail(Archive::kUnsupported);
    }
    VR_LOG_INFO("mods: textures: %s: downloading (%s)", entry.id.c_str(), SourceName(entry.source.type));
    std::string error = FetchSource(entry, entry.source, part);
    if (!error.empty()) {
        return Fail(error);
    }
    if (!entry.sha256.empty()) {
        SetState(State::Phase::Verifying, "Checking");
        bool cancelled = false;
        const std::string sum = FileSha256(part, &cancel_, &cancelled);
        if (cancelled) {
            return Fail("Cancelled");
        }
        if (sum != entry.sha256) {
            fs::remove(part, ec);
            return Fail("The download does not match the catalog checksum");
        }
    }
    unpack_percent_ = -1;
    SetState(State::Phase::Extracting, "Unpacking");
    const fs::path work = fs::path(place.Library()) / ("." + entry.id + ".x");
    struct Cleanup {
        fs::path p;
        ~Cleanup() {
            std::error_code e;
            fs::remove_all(p, e);
        }
    } cleanup{work};
    fs::remove_all(work, ec);
    error = Archive::Extract(part, (work / "out").string(), 64ull << 30, &cancel_, &unpack_percent_);
    if (!error.empty()) {
        if (error != "Cancelled") {
            fs::remove(part, ec);
        }
        return Fail(error);
    }
    const fs::path out_root = work / "out";
    std::string under;
    if (entry.source.type == Source::Type::GithubRepoPath) {
        // codeload's zip has one top folder, "<repo>-<ref>"
        std::vector<fs::path> tops;
        for (fs::directory_iterator it(out_root, ec), end; !ec && it != end; it.increment(ec)) {
            tops.push_back(it->path());
        }
        if (tops.size() == 1 && IsDir(tops[0])) {
            under = tops[0].filename().string();
            if (!entry.source.path.empty()) {
                under += "/" + entry.source.path;
            }
        }
    }
    const auto found = FindPackFolder(ListFiles(out_root.string()), StyleOf(entry.emulator), under);
    if (!found) {
        fs::remove(part, ec);
        return Fail("No textures found in the download");
    }
    const fs::path lib = place.Library();
    fs::create_directories(lib, ec);
    // The new folder beside, then swapped in (an update, or the same pack downloaded again)
    const fs::path staged = lib / ("." + entry.id + ".new");
    fs::remove_all(staged, ec);
    const fs::path src = found->dir.empty() ? out_root : out_root / found->dir;
    if (found->wrap_in_replacements) {
        fs::create_directories(staged, ec);
        fs::rename(src, staged / "replacements", ec);
    } else {
        fs::rename(src, staged, ec);
    }
    if (ec) {
        return Fail("Cannot move the pack into the library");
    }
    Marker marker;
    marker.id = entry.id;
    marker.source = SourceName(entry.source.type);
    marker.updated = live_updated_.empty() ? entry.updated : live_updated_;
    marker.catalog_updated = entry.updated;
    marker.sha256 = entry.sha256;
    marker.file_id = entry.source.file_id;
    marker.size = entry.size;
    if (!WriteMarker(staged.string(), marker)) {
        return Fail("Cannot move the pack into the library");
    }
    fs::path dst = lib / SanitizeFolderName(entry.folder);
    bool was_active = false;
    const fs::path old = lib / ("." + entry.id + ".old"); // removed once the new one is in its place
    if (!update_folder.empty()) {
        // The old copy: switched off if in use (put back on below), then replaced. A link goes on naming the
        // folder, so the game's packs stay on as they are (Enabled Textures).
        const bool linked = IsLink(place.Load());
        const std::vector<Pack> before = ListPacks(place, GetCatalog());
        const auto is_it = [&entry](const Pack& p) { return p.catalog_id == entry.id; };
        // An optimized copy beside its original stays (it is of the version before, and says so)
        const bool original = std::any_of(before.begin(), before.end(),
                                          [&](const Pack& p) { return is_it(p) && p.managed && !p.optimized; });
        was_active = !linked && std::any_of(before.begin(), before.end(),
                                            [&](const Pack& p) { return is_it(p) && p.active; });
        if (was_active) {
            Deactivate(place);
        }
        fs::remove_all(old, ec);
        for (const Pack& p : was_active ? ListPacks(place, GetCatalog()) : before) {
            if (is_it(p) && p.managed && (linked || !p.active) && !(original && p.optimized)) {
                dst = p.path;
                if (fs::exists(dst / kPartsFile, ec)) {
                    fs::copy_file(dst / kPartsFile, staged / kPartsFile, fs::copy_options::overwrite_existing, ec);
                }
                fs::create_directories(old, ec);
                fs::rename(dst, old / dst.filename(), ec);
                if (ec) {
                    fs::remove_all(dst, ec);
                }
            }
        }
    }
    for (int n = 2; fs::exists(fs::symlink_status(dst, ec)) && n < 100; ++n) {
        dst = lib / (SanitizeFolderName(entry.folder) + " (" + std::to_string(n) + ")");
    }
    fs::rename(staged, dst, ec);
    if (ec) {
        return Fail("Cannot move the pack into the library");
    }
    std::error_code old_ec;
    fs::remove_all(old, old_ec);
    if (was_active) {
        Pack p;
        p.path = dst.string();
        Activate(place, p);
    }
    fs::remove(part, ec);
    fs::remove(part + ".version", ec);
    VR_LOG_INFO("mods: textures: %s installed in %s", entry.id.c_str(), dst.string().c_str());
    std::lock_guard lock{mutex_};
    state_.phase = State::Phase::Done;
    state_.text = "Installed";
    state_.installed = dst.string();
}

// PSXR next-files: Azahar's Install from Zip for a texture pack the player has (Zip::InstallTextures):
// unpacked beside the library, its pack folder found as a download's is, and moved in under the
// archive's name. Not switched on (Azahar's: the pack is listed, the player turns it on).
LocalInstall InstallLocalPack(const std::string& archive, const Place& place, PackStyle style,
                              bool replace) {
    LocalInstall out;
    std::error_code ec;
    const fs::path lib = place.Library();
    fs::create_directories(lib, ec);
    std::string stem = fs::path(archive).stem().string();
    out.name = SanitizeFolderName(stem.empty() ? std::string("Pack") : stem);
    const fs::path dst = lib / out.name;
    if (!replace && fs::exists(fs::symlink_status(dst, ec))) {
        out.result = LocalInstall::Result::Conflict;
        return out;
    }
    const fs::path work = lib / ".local.x";
    struct Cleanup {
        fs::path p;
        ~Cleanup() {
            std::error_code e;
            fs::remove_all(p, e);
        }
    } cleanup{work};
    fs::remove_all(work, ec);
    const std::string error = Archive::Extract(archive, (work / "out").string(), 64ull << 30, nullptr, nullptr);
    if (!error.empty()) {
        out.result = LocalInstall::Result::Error;
        out.error = error;
        return out;
    }
    const fs::path out_root = work / "out";
    const auto found = FindPackFolder(ListFiles(out_root.string()), style, "");
    if (!found) {
        out.result = LocalInstall::Result::Error;
        out.error = "No textures found";
        return out;
    }
    const fs::path staged = lib / ".local.new";
    fs::remove_all(staged, ec);
    const fs::path src = found->dir.empty() ? out_root : out_root / found->dir;
    if (found->wrap_in_replacements) {
        fs::create_directories(staged, ec);
        fs::rename(src, staged / "replacements", ec);
    } else {
        fs::rename(src, staged, ec);
    }
    if (ec) {
        out.result = LocalInstall::Result::Error;
        out.error = "Cannot move the pack into the library";
        return out;
    }
    if (replace) {
        // The old copy: switched off if in use, then replaced (Azahar's replace)
        // (a link goes on naming the folder: the game's packs stay on as they are)
        const bool linked = IsLink(place.Load());
        for (const Pack& p : ListPacks(place, {})) {
            if (!linked && fs::path(p.path).filename() == out.name && p.active) {
                Deactivate(place);
            }
        }
        fs::remove_all(dst, ec);
    }
    fs::rename(staged, dst, ec);
    if (ec) {
        fs::remove_all(staged, ec);
        out.result = LocalInstall::Result::Error;
        out.error = "Cannot move the pack into the library";
        return out;
    }
    VR_LOG_INFO("mods: textures: %s installed in %s", fs::path(archive).filename().string().c_str(),
                dst.string().c_str());
    out.result = LocalInstall::Result::Ok;
    out.folder = dst.string();
    return out;
}

} // namespace PSXR::VR::Mods::Tex
