// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: a patch applied to the player's own disc image, in place, with a way back. The Mods
// tab's disc_patch entries (translations, restorations) use it; the mods service downloads the
// patch file and calls Apply on its worker thread, and Remove when the player removes the mod.
//
// The rules every format follows:
// - The image is the one the game list shows (no second game appears): a BIN/CUE's data track is
//   changed where it is. Before a byte is written, every check the format has passes (the
//   original's CRC32 or the patch's own source check); a different version of the game fails with
//   nothing written ("This Patch Is for Another Version of the Game").
// - What is overwritten is kept first in `restore` (the original bytes of the changed sectors or
//   ranges, and enough to check them), so Remove puts the image back exactly. A patch that grows
//   the image keeps the old size there too. A patch whose restore file would pass 1 GiB is refused
//   (Unsupported). An Apply cut off part-way (the app killed) is put back by Remove or the next Apply.
// - Compressed images (.chd, .cso, .pbp, .7z) are not patched: Unsupported ("Needs the BIN/CUE").
// - After writing, the result is checked where the format can (TKPB: the whole track's CRC32).
// - Long work reports progress (0-100) and stops at `cancel`, leaving the image as it was.
//
// Formats: TKPB v2 (gothamor's Tokimeki Memorial bundle, documented in his repo's
// docs/native-app.md "Bundle format v2"; PSXR's reader is its own, EDC/ECC from ECMA-130), IPS,
// BPS, PPF (1-3) and VCDIFF (xdelta3, without secondary compression).

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace PSXR::VR::Mods::DiscPatch {

enum class Format { Unknown, Tkpb, Ips, Bps, Ppf, Xdelta };

/// From the patch file's first bytes ("TKPB", "PATCH", "BPS1", "PPF", 0xD6C3C4).
Format Detect(const std::string& patch_path);
/// The catalogue's name ("tkp", "ips", "bps", "ppf", "xdelta") to a Format.
Format FromName(const std::string& name);

struct Image {
    std::string game;              ///< what the game list has: a .cue, .bin, .iso
    std::vector<std::string> files; ///< the file(s) the patch changes, in order (a .cue: its data
                                    ///< track first); empty: found from `game`
};

struct Result {
    enum class Status {
        Ok,
        Unsupported,  ///< a compressed image, or a format not built yet
        OtherVersion, ///< the image is not the one the patch is for: nothing written
        Damaged,      ///< the patch file is not readable as its format
        Failed,       ///< an I/O error; the image is as it was (restored from `restore`)
        Cancelled,    ///< the image is as it was
        AlreadyApplied,
    };
    Status status = Status::Failed;
    std::string error; ///< for the row's note, in the menu's words
};

using Progress = std::function<void(int percent)>;

/// Patches `image` in place with `patch`; the original bytes go to `restore` (a file the service
/// keeps per game and mod). Blocking: the mods service's worker thread.
Result Apply(const Image& image, const std::string& patch, Format format, const std::string& restore,
             const Progress& progress, const std::atomic_bool* cancel);

/// Puts back what `restore` holds (written by Apply), then deletes it.
Result Remove(const Image& image, const std::string& restore, const Progress& progress,
              const std::atomic_bool* cancel);

/// Whether the image is a kind Apply can change (a BIN/CUE or an ISO, not compressed).
bool Patchable(const std::string& game_path);

/// For the tests: a raw 2352-byte Mode 2 Form 1 sector's EDC and ECC, from its subheader and data.
void FixForm1Sector(uint8_t* sector);
/// For the tests: the largest restore file Apply writes (0: the normal 1 GiB, what Remove reads).
void SetRestoreLimitForTests(uint64_t bytes);

} // namespace PSXR::VR::Mods::DiscPatch
