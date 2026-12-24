// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/archive.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#if PSXR_HAVE_LIBZIP
#include <zip.h>
#endif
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

bool Opens(Kind kind) {
    switch (kind) {
    case Kind::Zip:
#if PSXR_HAVE_LIBZIP || PSXR_HAVE_LIBARCHIVE
        return true;
#else
        return false;
#endif
    case Kind::SevenZip:
    case Kind::Rar:
#if PSXR_HAVE_LIBARCHIVE
        // Test switch: PSXR_MODS_NO_LIBARCHIVE=1 opens zips only, as Android does
        return std::getenv("PSXR_MODS_NO_LIBARCHIVE") == nullptr;
#else
        return false;
#endif
    case Kind::Unknown:
        break;
    }
    return false;
}

bool OpensFormat(const std::string& format) {
    if (format == "zip") {
        return Opens(Kind::Zip);
    }
    if (format == "7z") {
        return Opens(Kind::SevenZip);
    }
    if (format == "rar") {
        return Opens(Kind::Rar);
    }
    return true; // "auto": known once the file is there
}

bool Available() {
    return Opens(Kind::Zip);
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

namespace {

/// A safe relative path of the entry's, or "" (Azahar's archive.cpp SafeEntryPath rules).
[[maybe_unused]] std::string SafePath(const char* raw, bool* bad) {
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

/// Whether `bytes` more fit on the folder's drive, with something left for the system.
[[maybe_unused]] bool HasRoom(const std::string& dir, uint64_t bytes) {
    constexpr uint64_t kLeft = 64ull << 20;
    std::error_code ec;
    const fs::space_info space = fs::space(dir, ec);
    return ec || (space.available >= kLeft && bytes <= space.available - kLeft);
}

#if PSXR_HAVE_LIBZIP
/// libzip: every platform's zips.
std::string ExtractZip(const std::string& path, const std::string& out_dir, uint64_t max_total,
                       const std::atomic_bool* cancel, std::atomic_int* percent, uint64_t max_files) {
    int err = 0;
    zip_t* z = zip_open(path.c_str(), ZIP_RDONLY, &err);
    if (!z) {
        zip_error_t ze;
        zip_error_init_with_code(&ze, err);
        const std::string why = zip_error_strerror(&ze);
        zip_error_fini(&ze);
        return "The archive is damaged: " + why;
    }
    std::error_code ec;
    fs::create_directories(out_dir, ec);
    if (ec) {
        zip_close(z);
        return "Cannot make a work folder";
    }
    const zip_int64_t count = zip_get_num_entries(z, 0);
    uint64_t packed_total = 0, said = 0;
    bool too_large = max_files > 0 && static_cast<uint64_t>(std::max<zip_int64_t>(count, 0)) > max_files;
    for (zip_int64_t i = 0; i < count && !too_large; i++) {
        zip_stat_t st;
        if (zip_stat_index(z, static_cast<zip_uint64_t>(i), 0, &st) != 0) {
            continue;
        }
        if (st.valid & ZIP_STAT_COMP_SIZE) {
            packed_total += st.comp_size;
        }
        if (max_files > 0 && (st.valid & ZIP_STAT_SIZE)) {
            too_large = max_total > 0 && st.size > max_total - said; // (said is never over it)
            said += too_large ? 0 : st.size;
        }
    }
    std::string error;
    if (too_large) {
        error = "The archive is too large";
    } else if (max_files > 0) {
        if (!HasRoom(out_dir, said)) {
            error = "Not enough free space to unpack";
        }
        max_total = std::max<uint64_t>(said, 1); // 0 would be no limit
    }
    uint64_t total = 0, packed_done = 0;
    std::vector<char> buf(1 << 16);
    for (zip_int64_t i = 0; i < count && error.empty(); i++) {
        if (cancel && cancel->load()) {
            error = "Cancelled";
            break;
        }
        const auto index = static_cast<zip_uint64_t>(i);
        zip_stat_t st;
        if (zip_stat_index(z, index, 0, &st) != 0 || !(st.valid & ZIP_STAT_NAME)) {
            error = std::string("The archive is damaged: ") + zip_strerror(z);
            break;
        }
        bool bad = false;
        const std::string rel = SafePath(st.name, &bad);
        if (bad) {
            error = "The archive has a file outside its folder";
            break;
        }
        const bool dir = st.name[std::strlen(st.name) - 1] == '/';
        zip_uint8_t opsys = 0;
        zip_uint32_t attr = 0;
        if (zip_file_get_external_attributes(z, index, 0, &opsys, &attr) == 0 && opsys == ZIP_OPSYS_UNIX) {
            const uint32_t type = (attr >> 16) & 0170000u;
            if (type != 0 && type != 0100000u && type != 0040000u) {
                continue; // links, devices
            }
        }
        if (rel.empty()) {
            continue;
        }
        const fs::path dst = fs::path(out_dir) / rel;
        if (dir) {
            fs::create_directories(dst, ec);
            continue;
        }
        if ((st.valid & ZIP_STAT_ENCRYPTION_METHOD) && st.encryption_method != ZIP_EM_NONE) {
            error = "Encrypted zip files are not supported"; // Azahar's
            break;
        }
        zip_file_t* in = zip_fopen_index(z, index, 0);
        if (!in) {
            error = std::string("The archive is damaged: ") + zip_strerror(z);
            break;
        }
        fs::create_directories(dst.parent_path(), ec);
        std::FILE* out = std::fopen(dst.string().c_str(), "wb");
        if (!out) {
            zip_fclose(in);
            error = "Not enough free space to unpack";
            break;
        }
        uint64_t got = 0;
        for (;;) {
            const zip_int64_t n = zip_fread(in, buf.data(), buf.size());
            if (n == 0) {
                break;
            }
            if (n < 0) {
                error = std::string("The archive is damaged: ") + zip_file_strerror(in);
                break;
            }
            got += static_cast<uint64_t>(n);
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
            if (percent && packed_total > 0 && (st.valid & ZIP_STAT_SIZE) && st.size > 0) {
                const uint64_t at = packed_done + st.comp_size * std::min<uint64_t>(got, st.size) / st.size;
                *percent = static_cast<int>(std::min<uint64_t>(100, at * 100 / packed_total));
            }
        }
        if (std::fclose(out) != 0 && error.empty()) { // a full disk can show only here
            error = "Not enough free space to unpack";
        }
        zip_fclose(in);
        packed_done += (st.valid & ZIP_STAT_COMP_SIZE) ? st.comp_size : 0;
    }
    zip_discard(z);
    if (percent && error.empty()) {
        *percent = 100;
    }
    return error;
}
#endif

#if PSXR_HAVE_LIBARCHIVE
/// libarchive: 7z and rar (and zips where the build has no libzip).
std::string ExtractLibarchive(const std::string& path, const std::string& out_dir, uint64_t max_total,
                              const std::atomic_bool* cancel, std::atomic_int* percent, uint64_t max_files) {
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
    uint64_t total = 0, entries = 0;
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
        if (max_files > 0) {
            const uint64_t size = archive_entry_size_is_set(entry)
                                      ? static_cast<uint64_t>(std::max<la_int64_t>(archive_entry_size(entry), 0))
                                      : 0;
            if (++entries > max_files || (max_total > 0 && size > max_total - total)) { // (total is never over it)
                error = "The archive is too large";
                break;
            }
            if (!HasRoom(out_dir, size)) {
                error = "Not enough free space to unpack";
                break;
            }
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
        std::FILE* out = std::fopen(dst.string().c_str(), "wb");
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
        if (std::fclose(out) != 0 && error.empty()) { // as in ExtractZip
            error = "Not enough free space to unpack";
        }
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
#endif

} // namespace

std::string Extract(const std::string& path, const std::string& out_dir, uint64_t max_total,
                    const std::atomic_bool* cancel, std::atomic_int* percent, uint64_t max_files) {
    const Kind kind = Detect(path);
    if (kind == Kind::Unknown) {
        return "The download is not a zip, 7z or rar archive";
    }
    if (!Opens(kind)) {
        return kUnsupported;
    }
#if PSXR_HAVE_LIBZIP
    if (kind == Kind::Zip) {
        return ExtractZip(path, out_dir, max_total, cancel, percent, max_files);
    }
#endif
#if PSXR_HAVE_LIBARCHIVE
    return ExtractLibarchive(path, out_dir, max_total, cancel, percent, max_files);
#else
    (void)out_dir, (void)max_total, (void)cancel, (void)percent, (void)max_files;
    return kUnsupported;
#endif
}

} // namespace PSXR::VR::Mods::Archive
