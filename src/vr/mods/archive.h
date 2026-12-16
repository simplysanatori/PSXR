// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: a downloaded archive unpacked into a folder, as Azahar VR's Mods::ExtractFileToDir
// (core/mods/archive.cpp). Azahar runs bsdtar (libarchive's own front end) or its built-in zip
// reader; PSXR links libarchive itself (zip, 7z, rar 4 and 5), on Android too.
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
/// Whether this build opens archives (libarchive; Android's build has none yet).
bool Available();

/// Unpacks `archive` into `out_dir` (made; its files replaced). "" on success, else why not, in
/// Azahar's words ("The download is not a zip, 7z or rar archive", "Not enough free space to
/// unpack", "Cancelled"). `percent` (may be null): 0-100 through the archive.
std::string Extract(const std::string& archive, const std::string& out_dir, uint64_t max_total,
                    const std::atomic_bool* cancel, std::atomic_int* percent);

} // namespace PSXR::VR::Mods::Archive
