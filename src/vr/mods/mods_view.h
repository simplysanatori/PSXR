// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: the VR menu's Mods tab as values, ported from Azahar VR (origin/steam-frame 5b2071420)
// src/frame_xr/menu/mods_tab.h, cheats_tab.h and mods_segments.h: the same fields where the
// feature is the same. Left out (not in PSXR): Install from Zip, CTGP-7, Angel's Aim, a pack's
// Customize page, Enabled Textures, Optimize for Frame, the crash guard's Turned Off, GameBanana's
// scan and download counts, Resume.
//
// The tab: a segmented button (Cheats | Mods | Textures), the chosen segment under it. Cheats: the
// game's cheats, each with a switch that applies at once. Mods: the catalogue's fixes installed for
// the game (a switch and Remove each), and Install Mods, the catalogue's list for the game. Textures:
// Custom Textures, the game's packs (a checkbox, Delete), Preload, and Download Packs.
//
// The whole of it travels by value in the menu's MenuState (vr/menu/vr_menu.h), so a change of the
// model (a download's percent) draws the menu again. The service (mods_service.h) fills `model`;
// the menu (mods_menu.h) changes `view` and asks the service for the rest.

#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace PSXR::VR::Mods {

// ---- Cheats (Azahar cheats_tab.h) ----

/// As Azahar's CheatSource: the catalogue's own (Developer: the Verified chip when it is verified),
/// libretro-database's, the player's.
enum class CheatSource : uint8_t { User, Developer, Libretro };

struct CheatItem {
    std::string name;
    CheatSource source = CheatSource::User;
    bool enabled = false;
    bool verified = false; ///< a catalogue cheat tested by the maintainer: the Verified chip
    /// "" unless the cheat names another version ("for v1.0, this game is v1.1"); the chip shows
    /// its version. PlayStation cheats name none yet: kept for the port's rows.
    std::string version_note;
    std::string category; ///< RC3: the cht file's heading above it ("" none)
    bool operator==(const CheatItem&) const = default;
};

enum class DownloadState : uint8_t { Idle, Downloading, Done, Failed };

struct CheatsModel {
    std::vector<CheatItem> cheats; ///< file order
    DownloadState download = DownloadState::Idle;
    int spin = 0; ///< the progress indicators' step while Downloading (15 a second)
    /// After a download: StatusText ("12 cheats added"). Failed: only why ("No Internet Connection").
    std::string status;
    bool can_download = true; ///< the console has a cheat source (Azahar's has_alt_cheats)
    bool operator==(const CheatsModel&) const = default;
};

struct CheatRow {
    enum class Kind : uint8_t { Cheat, Note, Header, GroupHeader } kind = Kind::Cheat;
    int index = -1; ///< Cheat: index in CheatsModel::cheats; GroupHeader: index in CheatCategories
    int count = 0;  ///< GroupHeader: total cheats in this category
    int on = 0;     ///< GroupHeader: enabled cheats in this category
    bool open = false; ///< GroupHeader: whether expanded
    bool indented = false; ///< Cheat: in a category
    std::string label; ///< GroupHeader: category name
    bool operator==(const CheatRow&) const = default;
};

// ---- Mods (Azahar mods_segments.h) ----

enum class ModsPage : uint8_t { Loaded, Install };
enum class TexturesPage : uint8_t { Packs, Download };

struct ModRow {
    std::string id;
    std::string name;
    std::string author;
    std::string url;
    std::string detail;
    bool recommended = false;
    bool managed = true;
    bool active = true;
    bool verified = false;
    std::string notes; ///< the row's tooltip (PSXR: Azahar draws its notes on Install Mods only)
    bool operator==(const ModRow&) const = default;
};

enum class OfferState : uint8_t { Install, Installing, Installed, Unavailable };

struct ModOffer {
    std::string id;
    std::string name;
    std::string author;
    std::string url;
    bool recommended = false;
    OfferState state = OfferState::Install;
    std::string note;
    bool error = false;
    std::string updated; ///< "Updated Sep 2026"
    std::string notes;   ///< the entry's notes: the row's tooltip
    std::string mod_version;
    bool verified = false;
    bool operator==(const ModOffer&) const = default;
};

enum class CatalogState : uint8_t { Idle, Loading, Ready, Failed };

enum class ModsDialogKind : uint8_t {
    None,
    BigDownload, ///< "Download <other>?" (the size), `mod` = the body: Cancel, Download
    DeletePack,  ///< "Delete <mod>?", `other` the body: Cancel, Delete
    Mismatch,    ///< "This May Not Work", `mod` the body, `other` the confirming button
};

struct ModsDialog {
    ModsDialogKind kind = ModsDialogKind::None;
    std::string mod;
    std::string other;
    bool operator==(const ModsDialog&) const = default;
};

struct ModsListModel {
    std::vector<ModRow> loaded;
    std::vector<ModOffer> available;
    CatalogState catalog = CatalogState::Idle;
    bool busy = false;
    bool needs_restart = false; ///< the snackbar: a patch applies at boot only
    std::string notice;
    int spin = 0;
    bool operator==(const ModsListModel&) const = default;
};

struct TexturePackItem {
    std::string id;
    std::string name;
    std::string detail;
    bool active = false;
    bool can_delete = false;
    bool verified = false;
    bool recommended = false;
    bool update = false; ///< the Update Available chip
    bool operator==(const TexturePackItem&) const = default;
};

enum class PackOfferState : uint8_t { Download, Downloading, Installed, Failed, Update, Unavailable };

struct PackOffer {
    std::string id;
    std::string name;
    std::string author;
    std::string url;
    std::string size_text;
    PackOfferState state = PackOfferState::Download;
    int percent = -1;
    std::string note;
    std::string updated;
    bool recommended = false;
    std::string notes;
    bool verified = false;
    bool operator==(const PackOffer&) const = default;
};

struct TexturesModel {
    std::vector<TexturePackItem> packs;
    bool custom_textures = false;
    bool preload = false;
    bool has_preload = false; ///< the console's loader can preload (PS2): the Preload row shows
    bool busy = false;
    bool needs_restart = false;
    std::vector<PackOffer> downloads;
    bool downloading = false;
    int spin = 0;
    std::string update_name; ///< "Update Available: <Pack>" snackbar, "" none
    bool operator==(const TexturesModel&) const = default;
};

/// The model the service publishes.
struct ModsModel {
    bool has_game = false; ///< no game: "Start a Game" instead of the segments
    std::string console;   ///< "PS1", "PS2", "PSP"
    CheatsModel cheats;
    ModsListModel mods;
    TexturesModel textures;
    ModsDialog dialog; ///< the service's question (Delete, a big download)
    uint64_t serial = 0; ///< raised at each change
    bool operator==(const ModsModel&) const = default;
};

enum class ModsSegment : uint8_t { Cheats, Mods, Textures };

/// What the menu shows of it: the page, the scroll, a question being asked.
struct ModsViewState {
    ModsSegment segment = ModsSegment::Cheats;
    ModsPage mods_page = ModsPage::Loaded;
    TexturesPage textures_page = TexturesPage::Packs;
    float scroll = 0.0f; ///< the three segments share it (0 on a segment change)
    float max_scroll = 0.0f; ///< the list's, as last laid out (the stick's and drag's limit)
    float scroll_step = 48.0f;
    bool cheats_other_open = false;
    std::set<std::string> cheats_toggled_groups; ///< RC3: categories opened or closed by hand
    /// "This May Not Work" before a cheat for another version turns on: its index and name.
    int confirm_cheat = -1;
    std::string confirm_key;
    bool operator==(const ModsViewState&) const = default;
};

struct ModsView {
    ModsModel model;
    ModsViewState view;
    bool operator==(const ModsView&) const = default;
};

// ---- Text (Azahar's, verbatim where it is the same) ----

std::string VersionChip(const std::string& version_note);
bool CheatForOtherVersion(const CheatItem& cheat);
std::string OtherVersionHeader(int count, int on);
constexpr const char* kAllOtherVersionNote = "All Cheats Are for Another Version";
std::vector<CheatRow> CheatRows(const CheatsModel& m, bool other_open);
std::vector<CheatRow> CheatRows(const CheatsModel& m, bool other_open,
                                const std::set<std::string>& toggled_groups);
std::string CategoryHeader(const std::string& category, int count, int on);
std::vector<std::string> CheatCategories(const CheatsModel& m);
std::string CheatMismatchBody(const std::string& version_note);
std::string FailureReason(const std::string& error);

std::string LinkText(const std::string& url);
std::string LinkHost(const std::string& url);
constexpr const char* kMayNotWorkTitle = "This May Not Work";
std::size_t BylineSplit(float lead_w, const std::vector<float>& part_w, float sep_w, float width);
std::string BylineText(const std::string& author, const std::vector<std::string>& parts,
                       std::size_t first);
std::string JoinDetail(const std::vector<std::string>& parts);
std::string ProgressSizeText(uint64_t done, uint64_t total);
std::string OfferButtonLabel(const ModOffer& offer);
std::string PackButtonLabel(const PackOffer& offer);
std::string DeletePackBody(bool shared);
std::string CountWithCommas(uint64_t n);
std::string ModVersionText(const std::string& version);
std::vector<std::string> OfferParts(const ModOffer& offer);
std::vector<std::string> PackOfferParts(const PackOffer& offer);
std::string SizeText(uint64_t bytes);
std::string UpdateNoteText(const std::string& pack);
/// "Updated Sep 2026" from the catalogue's "2026-09" or "2026-09-14"; "" when it is neither.
std::string UpdatedText(const std::string& date);

/// One-line status after Download (Azahar core/cheats/online.cpp StatusText): "12 cheats added",
/// "No cheats for this game", "Download failed: ...".
struct DownloadResult {
    int added = 0;
    bool found_any = false;
    std::string error;
    std::string warning;
    bool stale = false;
};
std::string StatusText(const DownloadResult& result);

} // namespace PSXR::VR::Mods
