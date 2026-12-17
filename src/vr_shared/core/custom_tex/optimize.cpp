// Copyright Azahar for Frame contributors
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

// AzaharFrame ui3: see optimize.h.

#include "core/custom_tex/optimize.h"
#include "common/atomic_file.h"
#include "common/folder_link.h" // AzaharVR: junctions on Windows

#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#include <vector>
#include <json.hpp>
#include "core/custom_tex/parts.h"

namespace CustomTex::Optimize {

namespace fs = std::filesystem;

namespace {

std::string Trimmed(std::string path) {
    while (path.size() > 1 && path.back() == '/') {
        path.pop_back();
    }
    return path;
}

std::string ReadFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

fs::path AskedFile(const std::string& load_dir) {
    return fs::path(load_dir) / "texture-packs" / "optimize-asked.txt";
}

} // namespace

std::string OptimizedPath(const std::string& pack) {
    std::string base = Trimmed(pack);
    constexpr std::string_view kOriginal = "-original";
    if (base.size() > kOriginal.size() &&
        base.compare(base.size() - kOriginal.size(), kOriginal.size(), kOriginal) == 0) {
        base.resize(base.size() - kOriginal.size());
    }
    return base + "-astc4x4";
}

bool IsOptimized(const std::string& pack) {
    std::error_code ec;
    return fs::is_regular_file(fs::path(pack) / kMarker, ec);
}

std::optional<std::string> SourceOf(const std::string& optimized) {
    if (!IsOptimized(optimized)) {
        return std::nullopt;
    }
    try {
        const auto j = nlohmann::json::parse(ReadFile(fs::path(optimized) / kMarker));
        const auto it = j.find("source");
        if (it == j.end() || !it->is_string() || it->get<std::string>().empty()) {
            return std::nullopt;
        }
        const fs::path source = (fs::path(Trimmed(optimized)) / it->get<std::string>()).lexically_normal();
        return Trimmed(source.string());
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool IsStale(const std::string& optimized) {
    const auto j = nlohmann::json::parse(ReadFile(fs::path(optimized) / kMarker), nullptr, false);
    if (!j.is_object()) {
        return false;
    }
    const auto it = j.find("stale");
    return it != j.end() && it->is_boolean() && it->get<bool>();
}

bool MarkStale(const std::string& optimized, bool stale) {
    const fs::path marker = fs::path(optimized) / kMarker;
    auto j = nlohmann::json::parse(ReadFile(marker), nullptr, false);
    if (!j.is_object()) {
        return false;
    }
    if (stale) {
        j["stale"] = true;
    } else {
        j.erase("stale");
    }
    return Common::WriteFileAtomic(marker.string(), j.dump(2));
}

Pair PairOf(const std::string& pack, bool is_png) {
    Pair p;
    if (IsOptimized(pack)) {
        p.optimized = Trimmed(pack);
        p.png = SourceOf(pack).value_or("");
        std::error_code ec;
        if (!p.png.empty() && !fs::is_directory(p.png, ec)) {
            p.png.clear(); // the original was moved or deleted
        }
        return p;
    }
    if (is_png) {
        p.png = Trimmed(pack);
        const std::string copy = OptimizedPath(pack);
        if (IsOptimized(copy)) {
            p.optimized = copy;
        }
    }
    return p;
}

std::string FailureText(int exit_code) {
    switch (exit_code) {
    case kExitNoSpace:
        return "Not Enough Space";
    case 2:
        return "Pack Not Readable";
    default:
        return "Conversion Failed";
    }
}

bool CarryParts(const std::string& from, const std::string& to) {
    std::error_code ec;
    const fs::path src = fs::path(from) / Parts::kStateFile;
    const fs::path dst = fs::path(to) / Parts::kStateFile;
    if (!fs::is_directory(to, ec)) {
        return false;
    }
    if (!fs::is_regular_file(src, ec)) {
        fs::remove(dst, ec);
        return !ec;
    }
    const fs::path tmp = dst.string() + ".part";
    fs::copy_file(src, tmp, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        return false;
    }
    fs::rename(tmp, dst, ec);
    return !ec;
}

namespace {

/// `inner` is `outer` or inside it (both canonical).
bool Within(const fs::path& inner, const fs::path& outer) {
    auto i = inner.begin(), o = outer.begin();
    for (; o != outer.end(); ++i, ++o) {
        if (i == inner.end() || *i != *o) {
            return false;
        }
    }
    return true;
}

} // namespace

bool FromCatalog(const std::string& pack) {
    try {
        const auto j = nlohmann::json::parse(ReadFile(fs::path(pack) / ".azaharframe-download.json"));
        const std::string id = j.value("id", "");
        return !id.empty() && id.rfind("zip:", 0) != 0;
    } catch (const std::exception&) {
        return false;
    }
}

std::vector<std::string> ManagedRoots(const std::string& load_dir) {
    return {(fs::path(load_dir) / "textures").string(), (fs::path(load_dir) / "texture-packs").string(),
            (Common::FS::PackRoot(load_dir) / "texture-packs").string()};
}

RemoveCheck CheckRemoveOriginal(const std::string& optimized, const std::vector<std::string>& roots,
                                const std::string& active) {
    RemoveCheck r;
    std::error_code ec;
    if (!IsOptimized(optimized)) {
        r.error = "Not Optimized";
        return r;
    }
    std::string source;
    try {
        const auto j = nlohmann::json::parse(ReadFile(fs::path(optimized) / kMarker));
        const auto it = j.find("source");
        if (it != j.end() && it->is_string()) {
            source = it->get<std::string>();
        }
    } catch (const std::exception&) {
    }
    if (source.empty()) {
        r.error = "Original Not Found";
        return r;
    }
    const fs::path copy = fs::canonical(optimized, ec);
    if (ec) {
        r.error = "Original Not Found";
        return r;
    }
    // The marker's source is relative to the copy's real folder (absolute ones as they are).
    const fs::path named = fs::path(source).is_absolute() ? fs::path(source).lexically_normal()
                                                          : (copy / source).lexically_normal();
    const fs::file_status st = fs::symlink_status(named, ec);
    if (ec || !fs::exists(st)) {
        r.error = "Original Not Found";
        return r;
    }
    if (Common::FS::IsLink(st)) { // AzaharVR: a junction too
        r.error = "Original Is a Link"; // never followed out of the texture folders
        return r;
    }
    if (!fs::is_directory(st)) {
        r.error = "Original Not Found";
        return r;
    }
    const fs::path real = fs::canonical(named, ec);
    if (ec) {
        r.error = "Original Not Found";
        return r;
    }
    bool inside = false;
    for (const std::string& root : roots) {
        const fs::path c = fs::canonical(root, ec);
        if (!ec && real != c && Within(real, c)) {
            inside = true;
        }
    }
    if (!inside) {
        r.error = "Original Outside the Texture Folders";
        return r;
    }
    if (Within(real, copy) || Within(copy, real) || IsOptimized(real.string())) {
        r.error = "Not the Original";
        return r;
    }
    if (!active.empty()) {
        const fs::path a = fs::canonical(active, ec);
        if (!ec && (Within(a, real) || Within(real, a))) {
            r.error = "Original Is in Use";
            return r;
        }
    }
    r.original = real.string();
    return r;
}

bool RemoveOriginal(const std::string& optimized, const std::vector<std::string>& roots,
                    const std::string& active, std::string* error) {
    const RemoveCheck c = CheckRemoveOriginal(optimized, roots, active);
    if (!c.Ok()) {
        if (error) {
            *error = c.error;
        }
        return false;
    }
    std::error_code ec;
    fs::remove_all(c.original, ec); // links inside are removed, never followed
    if (ec) {
        if (error) {
            *error = "Original Not Removed";
        }
        return false;
    }
    return true;
}

bool AskedBefore(const std::string& load_dir, const std::string& pack_id) {
    std::istringstream in(ReadFile(AskedFile(load_dir)));
    for (std::string line; std::getline(in, line);) {
        if (line == pack_id) {
            return true;
        }
    }
    return false;
}

void MarkAsked(const std::string& load_dir, const std::string& pack_id) {
    if (pack_id.empty() || pack_id.find('\n') != std::string::npos || AskedBefore(load_dir, pack_id)) {
        return;
    }
    std::error_code ec;
    fs::create_directories(AskedFile(load_dir).parent_path(), ec);
#ifdef _WIN32 // AzaharVR: LF as written (text mode writes CR LF, which the reader keeps)
    std::ofstream out(AskedFile(load_dir), std::ios::app | std::ios::binary);
#else
    std::ofstream out(AskedFile(load_dir), std::ios::app);
#endif
    out << pack_id << '\n';
}

} // namespace CustomTex::Optimize
