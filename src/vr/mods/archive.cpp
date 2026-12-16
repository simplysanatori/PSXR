// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/archive.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#if PSXR_HAVE_LIBARCHIVE
#include <archive.h>
#include <archive_entry.h>
#endif

namespace PSXR::VR::Mods::Archive {

namespace fs = std::filesystem;

Kind Detect(const std::string& path) {
    unsigned char h[8] = {};
    std::ifstream in(path, std::ios::binary);
    in.read(reinterpret_cast<char*>(h), sizeof(h));
    if (in.gcount() < 4) {
        return Kind::Unknown;
    }
    if (h[0] == 'P' && h[1] == 'K' && (h[2] == 3 || h[2] == 5 || h[2] == 7)) {
        return Kind::Zip;
    }
    if (h[0] == '7' && h[1] == 'z' && h[2] == 0xBC && h[3] == 0xAF) {
        return Kind::SevenZip;
    }
    if (h[0] == 'R' && h[1] == 'a' && h[2] == 'r' && h[3] == '!') {
        return Kind::Rar;
    }
    return Kind::Unknown;
}

bool Available() {
#if PSXR_HAVE_LIBARCHIVE
    return true;
#else
    return false;
#endif
}

const char* KindName(Kind kind) {
    switch (kind) {
    case Kind::Zip:
        return "zip";
    case Kind::SevenZip:
        return "7z";
    case Kind::Rar:
        return "rar";
    default:
        return "?";
    }
}

#if PSXR_HAVE_LIBARCHIVE
namespace {

/// A safe relative path of the entry's, or "" (Azahar's archive.cpp SafeEntryPath rules).
std::string SafePath(const char* raw, bool* bad) {
    if (!raw || !*raw) {
        return {};
    }
    std::string p = raw;
    for (char& c : p) {
        if (c == '\\') {
            c = '/';
        }
    }
    if (p.front() == '/' || (p.size() > 1 && p[1] == ':')) {
        *bad = true;
        return {};
    }
    std::string out;
    std::size_t at = 0;
    while (at <= p.size()) {
        std::size_t end = p.find('/', at);
        if (end == std::string::npos) {
            end = p.size();
        }
        const std::string part = p.substr(at, end - at);
        at = end + 1;
        if (part.empty() || part == ".") {
            continue;
        }
        if (part == "..") {
            *bad = true;
            return {};
        }
        for (const unsigned char c : part) {
            if (c < 0x20) {
                *bad = true;
                return {};
            }
        }
        out += out.empty() ? part : "/" + part;
    }
    return out;
}

} // namespace

std::string Extract(const std::string& path, const std::string& out_dir, uint64_t max_total,
                    const std::atomic_bool* cancel, std::atomic_int* percent) {
    if (Detect(path) == Kind::Unknown) {
        return "The download is not a zip, 7z or rar archive";
    }
    std::error_code ec;
    const auto archive_size = fs::file_size(path, ec);
    fs::create_directories(out_dir, ec);
    if (ec) {
        return "Cannot make a work folder";
    }
    archive* a = archive_read_new();
    archive_read_support_format_zip(a);
    archive_read_support_format_7zip(a);
    archive_read_support_format_rar(a);
    archive_read_support_format_rar5(a);
    archive_read_support_filter_all(a);
    if (archive_read_open_filename(a, path.c_str(), 1 << 16) != ARCHIVE_OK) {
        archive_read_free(a);
        return "The download is not a zip, 7z or rar archive";
    }
    std::string error;
    uint64_t total = 0;
    std::vector<char> buf(1 << 16);
    archive_entry* entry = nullptr;
    for (;;) {
        if (cancel && cancel->load()) {
            error = "Cancelled";
            break;
        }
        const int r = archive_read_next_header(a, &entry);
        if (r == ARCHIVE_EOF) {
            break;
        }
        if (r < ARCHIVE_WARN) {
            const char* why = archive_error_string(a);
            error = std::string("The archive is damaged") + (why ? std::string(": ") + why : "");
            break;
        }
        const auto type = archive_entry_filetype(entry);
        bool bad = false;
        const std::string rel = SafePath(archive_entry_pathname(entry), &bad);
        if (bad) {
            error = "The archive has a file outside its folder";
            break;
        }
        if (rel.empty() || (type != AE_IFREG && type != AE_IFDIR)) {
            continue; // links, devices
        }
        const fs::path dst = fs::path(out_dir) / rel;
        if (type == AE_IFDIR) {
            fs::create_directories(dst, ec);
            continue;
        }
        fs::create_directories(dst.parent_path(), ec);
        std::FILE* out = std::fopen(dst.c_str(), "wb");
        if (!out) {
            error = "Not enough free space to unpack";
            break;
        }
        for (;;) {
            const la_ssize_t n = archive_read_data(a, buf.data(), buf.size());
            if (n == 0) {
                break;
            }
            if (n < 0) {
                const char* why = archive_error_string(a);
                error = std::string("The archive is damaged") + (why ? std::string(": ") + why : "");
                break;
            }
            total += static_cast<uint64_t>(n);
            if (max_total > 0 && total > max_total) {
                error = "The archive is too large";
                break;
            }
            if (std::fwrite(buf.data(), 1, static_cast<size_t>(n), out) != static_cast<size_t>(n)) {
                error = "Not enough free space to unpack";
                break;
            }
            if (cancel && cancel->load()) {
                error = "Cancelled";
                break;
            }
            if (percent && archive_size > 0) {
                const la_int64_t at = archive_filter_bytes(a, -1);
                *percent = static_cast<int>(std::min<uint64_t>(
                    100, static_cast<uint64_t>(at) * 100 / static_cast<uint64_t>(archive_size)));
            }
        }
        std::fclose(out);
        if (!error.empty()) {
            break;
        }
    }
    archive_read_free(a);
    if (percent && error.empty()) {
        *percent = 100;
    }
    return error;
}

#else
// No libarchive for this build (Android: build-native.sh's deps have none yet): a pack or a mod
// that comes as an archive says so, a plain file still installs.
std::string Extract(const std::string&, const std::string&, uint64_t, const std::atomic_bool*,
                    std::atomic_int*) {
    return "Not Supported";
}
#endif

} // namespace PSXR::VR::Mods::Archive
