// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: texture packs, ported from Azahar VR release/v1.6.0-rc3 (c00087c07)
// src/core/custom_tex/download.{h,cpp} (the Downloader), packs.{h,cpp} (the library and the pack in
// use) and update.cpp (Newer). What is kept as it is: the catalog's rules, the allowed hosts, Google
// Drive's confirm page, quota and folder listing, a release asset found through GitHub's API, the
// .part file resumed with a Range, the free space check, the checksum, the unpacked folder found
// from the textures in it, the marker written last, the managed library, the pack in use as a link
// at the emulator's folder (a real folder found there moved into the library first), Delete, and
// Update Available (Newer).
//
// What changes, and why:
// - A game is a disc serial (the catalogue's "serials"), not a 3DS title ID.
// - The emulator decides where a pack goes and what a pack looks like (PackStyle): PCSX2 and
//   DuckStation read <textures>/<SERIAL>/replacements, PPSSPP <memstick>/PSP/TEXTURES/<GAMEID> with
//   a textures.ini. Azahar's tex1_*.png rule is the 3DS's.
// - The library is next to the emulator's folder (<textures>/.psxr-packs/<folder>/): on Android
//   PPSSPP's folder is in shared storage, where there are no symlinks; there the pack in use is
//   moved into place instead (a rename on the same file system) and moved back when switched.
// - github_repo_path (the PSP packs kept in a GitHub repository): the repository's zip from
//   codeload.github.com, the pack folder inside it. Azahar has no such source.
// - No GameBanana, MEGA, multi-part, alternates, layers or Optimize (no pack in the catalogue uses
//   them, and Optimize is the 3DS's texture converter).
// - Updates replace the pack at once (the game reads the folder only when it starts) instead of
//   waiting beside it for the next start (Azahar's Windows file locks).
// - HTTPS through Http::Get (http.h), unpacking through libzip and libarchive (archive.h), JSON with
//   rapidjson. A pack in a format the build can't open fails at once with "Unsupported Archive".

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace PSXR::VR::Mods::Tex {

struct Source {
    enum class Type { GithubRelease, Https, Gdrive, GdriveFolder, GithubRepoPath, Link };
    Type type = Type::Link;
    std::string repo;
    std::string tag = "latest";
    std::string asset_pattern;
    std::string url;
    std::string file_id;
    std::string folder_id;
    std::string file_pattern;
    std::string ref;  ///< GithubRepoPath
    std::string path; ///< GithubRepoPath: the folder in the repository ("" its top)
    std::vector<std::string> hosts;
};

struct Entry {
    std::string id;
    std::string console;  ///< "ps1", "ps2", "psp"
    std::string emulator; ///< "pcsx2", "duckstation", "ppsspp"
    std::string name;
    std::string title;
    std::vector<std::string> serials;
    std::string author;
    std::string author_url;
    std::string homepage;
    std::string licence;
    std::string notes;
    std::string updated;
    std::string live_updated;
    Source source;
    uint64_t size = 0;
    std::string sha256;
    std::string format; ///< "zip", "7z", "rar", "auto"
    std::string folder;
    bool verified = false;
    bool recommended = false;
    bool ServesSerial(std::string_view serial) const;
};

struct Catalog {
    int schema = 1;
    std::vector<Entry> packs;
    const Entry* Find(std::string_view id) const;
};

std::optional<Catalog> ParseCatalog(std::string_view json, std::string* error = nullptr,
                                    std::vector<std::string>* warnings = nullptr);

constexpr std::size_t kMaxCatalogBytes = 8u * 1024 * 1024;

// ---- Pure parts (tested without a network) ----
bool HostAllowed(const std::string& host_with_scheme, const std::vector<std::string>& extra = {});
bool SplitUrl(const std::string& url, std::string& host_with_scheme, std::string& path);
bool DriveIdOk(std::string_view id);
std::string DriveUrl(std::string_view file_id);
struct DrivePage {
    enum class Kind { Unknown, Confirm, Quota, NoAccess, NotFound };
    Kind kind = Kind::Unknown;
    std::string url;
    std::string error;
};
DrivePage ParseDrivePage(std::string_view html);
struct DriveItem {
    std::string id;
    std::string name;
    bool is_folder = false;
    std::string modified;
};
std::vector<DriveItem> ParseDriveFolder(std::string_view html);
using DriveLister = std::function<std::optional<std::vector<DriveItem>>(const std::string&)>;
std::optional<DriveItem> PickDriveFile(const DriveLister& list, const std::string& folder_id,
                                       const std::string& pattern, std::string* error,
                                       int max_depth = 3, int max_listings = 40);

/// What a pack of an emulator looks like.
enum class PackStyle {
    Replacements, ///< PCSX2, DuckStation: the folder holding replacements/
    TexturesIni,  ///< PPSSPP: the folder holding textures.ini
};
PackStyle StyleOf(std::string_view emulator);
/// The pack's folder in an unpacked archive ('/' paths of its files), under `under` ("" any).
/// Replacements: the parent of the shallowest replacements/ (case-insensitive), else the lowest
/// common parent of the image files (then installed as its replacements/). TexturesIni: the folder
/// of the shallowest textures.ini, else the lowest common parent of the images. nullopt: no images.
struct PackFolder {
    std::string dir;
    bool wrap_in_replacements = false;
};
std::optional<PackFolder> FindPackFolder(const std::vector<std::string>& files, PackStyle style,
                                         const std::string& under = {});

uint64_t RequiredSpace(uint64_t archive_size, uint64_t already = 0);
std::string FreeSpaceError(uint64_t required, uint64_t available);
std::optional<uint64_t> FreeSpace(const std::string& dir);
/// Azahar's: "78 MB", "1.8 GB".
std::string SizeText(uint64_t bytes);
std::string SanitizeFolderName(std::string_view name);
std::string UpdatedText(const std::string& iso_date);

// ---- The marker: a pack folder this app installed (written last) ----
struct Marker {
    std::string id;
    std::string source;
    std::string updated;
    std::string catalog_updated;
    std::string sha256;
    std::string file_id;
    uint64_t size = 0;
};
constexpr const char* kMarker = ".psxr-pack.json";
std::optional<Marker> ReadMarker(const std::string& folder);
bool WriteMarker(const std::string& folder, const Marker& marker);
/// Azahar's update.cpp Newer: the catalog has a version newer than the installed one.
bool Newer(const Marker& installed, const Entry& entry);

// ---- Where a game's packs go ----
struct Place {
    std::string textures_root; ///< the emulator's folder of games' texture folders
    std::string folder;        ///< the game's folder in it ("SLUS-20554", "ULUS10336")
    std::string downloads;     ///< .part files
    std::string Load() const;    ///< textures_root/folder: what the emulator reads
    std::string Library() const; ///< textures_root/.psxr-packs/folder
};

// ---- Packs (packs.cpp) ----
struct Pack {
    std::string id;   ///< its folder's canonical path
    std::string name; ///< the catalog's name (marker id), else the folder's
    std::string catalog_id;
    std::string path;
    bool managed = false; ///< in the library (deletable)
    bool active = false;
    /// PSXR next-optimize: an Optimize for Frame copy (kOptimizedMarker, which its converter writes
    /// last); the pack it was made from is its pair (src/vr/mods/optimize_packs.h)
    bool optimized = false;
};
/// PSXR next-optimize: the marker of Azahar's converter (CustomTex::Convert::kMarker): a complete
/// Optimize for Frame copy. A library folder "<pack>-astc4x4" without it, beside its pack, is a copy
/// still being made (or stopped): ListPacks leaves it out.
constexpr const char* kOptimizedMarker = ".azaharframe-ktx.json";
constexpr const char* kOptimizedSuffix = "-astc4x4";
/// A pack's parts as the player chose them (CustomTex::Parts::kStateFile): an update keeps them.
constexpr const char* kPartsFile = ".azaharframe-parts.json";
std::vector<Pack> ListPacks(const Place& place, const Catalog& catalog);
struct Result {
    bool ok = false;
    std::string error;
    std::string moved = {}; ///< where a real folder found at the load place went (Azahar's backed_up)
};
Result Activate(const Place& place, const Pack& pack);
Result Deactivate(const Place& place);
/// A pack of the library: switched off first when in use, then removed.
Result DeletePack(const Place& place, const Pack& pack);

/// PSXR next-files: Install from Zip, a pack archive the player has: into the library under the
/// archive's name (not switched on). Conflict: a pack of that name is there (ask, then `replace`).
struct LocalInstall {
    enum class Result { Ok, Conflict, Error };
    Result result = Result::Error;
    std::string name;   ///< the library folder's name
    std::string folder; ///< Ok: where it went
    std::string error;  ///< Error: why (Archive::Extract's words, "No textures found")
};
LocalInstall InstallLocalPack(const std::string& archive, const Place& place, PackStyle style,
                              bool replace);

// ---- The Downloader ----
constexpr const char* kPreparing = "Preparing";

struct State {
    enum class Phase { Idle, Resolving, Downloading, Verifying, Extracting, Done, Failed, Cancelled };
    Phase phase = Phase::Idle;
    std::string pack_id;
    std::string text;
    uint64_t bytes_done = 0;
    uint64_t bytes_total = 0;
    int unpack_percent = -1;
    std::string error;
    std::string installed; ///< Done: the pack's folder
    bool Busy() const {
        return phase == Phase::Resolving || phase == Phase::Downloading ||
               phase == Phase::Verifying || phase == Phase::Extracting;
    }
};

struct PackInfo {
    std::string id;
    std::string name;
    std::string author;
    std::string notes;
    uint64_t size = 0;
    std::string size_text;
    bool installed = false;
    bool update = false;
    bool partial = false;
    uint64_t partial_bytes = 0;
    std::string updated;
    bool verified = false;
    bool recommended = false;
    bool unavailable = false; ///< no source PSXR can download ("link")
    bool unsupported = false; ///< an archive format this build can't open (Archive::OpensFormat)
    std::string folder;       ///< installed: the library folder
};
/// Azahar's ListedBefore: verified, then recommended, then by name.
bool ListedBefore(const PackInfo& a, const PackInfo& b);

class Downloader {
public:
    Downloader() = default;
    ~Downloader();
    Downloader(const Downloader&) = delete;
    Downloader& operator=(const Downloader&) = delete;

    void SetCatalog(Catalog catalog);
    Catalog GetCatalog() const;
    std::vector<PackInfo> ListFor(const std::string& serial, const Place& place) const;
    /// false when busy, unknown or not for this game.
    bool Start(const std::string& pack_id, const std::string& serial, const Place& place);
    State GetState() const;
    void Cancel();
    /// The worker is done with a finished state: back to Idle (the menu saw it).
    void Acknowledge();

private:
    void Run(Entry entry, Place place, std::string update_folder);
    std::string FetchSource(const Entry& entry, const Source& source, const std::string& part);
    void SetState(State::Phase phase, const std::string& text);
    void Fail(const std::string& error);

    mutable std::mutex mutex_;
    Catalog catalog_;
    State state_;
    std::thread worker_;
    std::atomic_bool cancel_{false};
    std::atomic<uint64_t> done_{0};
    std::atomic<uint64_t> total_{0};
    std::atomic_bool receiving_{false};
    std::atomic_int unpack_percent_{-1};
    std::string live_updated_;
};

} // namespace PSXR::VR::Mods::Tex
