// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: a downloaded archive unpacked into a folder, as Azahar VR's Mods::ExtractFileToDir
// (core/mods/archive.cpp). Azahar runs bsdtar (libarchive's own front end), or its built-in zip
// reader where there is none. PSXR opens zips with the tree's libzip (3rdparty/libzip) on every
// build, and 7z and rar with libarchive where the build has it (the desktop and the Frame;
// Android's has none, so a 7z or rar pack there is an "Unsupported Archive", Azahar's words for an
// archive it can't open).
//
// Hostile input: an entry with an absolute path, a ".." part or a drive letter fails the whole
// archive; links and devices are skipped; the total unpacked size is capped.

#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace PSXR::VR::Mods::Archive {

enum class Kind { Unknown, Zip, SevenZip, Rar };

/// From the file's first bytes.
Kind Detect(const std::string& path);
const char* KindName(Kind kind); ///< "zip", "7z", "rar"
/// Whether this build opens archives of this kind (zip: libzip or libarchive; 7z, rar: libarchive).
bool Opens(Kind kind);
/// A catalogue's "format" ("zip", "7z", "rar"; "auto" or "" unknown until the file is there):
/// false only for a kind this build can't open.
bool OpensFormat(const std::string& format);
/// Whether this build opens any archive (zips at least).
bool Available();
/// Azahar's words for an archive this build can't open (frame_mods.cpp's Install Mods note).
constexpr const char* kUnsupported = "Unsupported Archive";

/// Unpacks `archive` into `out_dir` (made; its files replaced). "" on success, else why not, in
/// Azahar's words ("The download is not a zip, 7z or rar archive", "Not enough free space to
/// unpack", "Cancelled"). `percent` (may be null): 0-100 through the archive.
/// `max_files` over 0, for a new `out_dir` (a downloaded game, vr/online/game_set.h): more entries
/// than that fail it, and so do the sizes the archive gives, over `max_total` or the drive's free
/// space, before they are written (a zip's all at once, a 7z's file by file); a zip that holds more
/// than it said fails there.
std::string Extract(const std::string& archive, const std::string& out_dir, uint64_t max_total,
                    const std::atomic_bool* cancel, std::atomic_int* percent, uint64_t max_files = 0);

} // namespace PSXR::VR::Mods::Archive
