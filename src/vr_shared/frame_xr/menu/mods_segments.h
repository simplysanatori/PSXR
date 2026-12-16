// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// AzaharFrame texui: what the Mods tab's Mods and Textures segments show (mods_tab.h); the values
// only. TabMenu::DrawModsList and TabMenu::DrawTextures (mods_segments.cpp) draw them.
//
// Mods: one flat list of what is loaded for the game (core/mods/library.h ListLoaded): the
// verified mods (AzaharFrame fixd: the catalog's "verified") carry the Verified chip after the name
// (name_chip.h) and come first, then the recommended ones (AzaharFrame fixes7: listed first, no
// badge of their own); a managed mod has a switch (on:
// in the mods folder, off: kept in the library) and every row a Remove. Install Mods opens the
// list of mods for this title (ListAvailable). A conflict asks before anything is replaced.
//
// Textures: Custom Textures, the game's packs (core/custom_tex/packs.h), each with a checkbox,
// Preload. AzaharFrame texparts: a pack of two or more parts has Customize, a page of its parts
// (TexturePartsModel). AzaharFrame texlayers: with two or more packs on, Enabled Textures: every
// entry of the packs on (core/custom_tex/layers.h) in one order, Move Up / Move Down.
//
// Both: a change applies from the next start, so a snackbar says "Restart the Game to Apply"
// with a Restart action. The Qt side (citra_qt/frame_mods.cpp) fills these; nothing here depends
// on core.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility> // AzaharFrame memguard
#include <vector>

namespace FrameXr::Menu {

/// The Mods segment's two pages.
enum class ModsPage : uint8_t { Loaded, Install };
/// The Textures segment's pages (AzaharFrame texparts: Parts, a pack's Customize page).
enum class TexturesPage : uint8_t { Packs, Download, Parts };

/// One row of the loaded list (Mods::ModInfo).
struct ModRow {
    std::string id;     ///< the library's id (the commands' `text`)
    std::string name;
    std::string author; ///< "Created by <author>" ("" for your own files)
    std::string url;    ///< the author's repository, https://github.com/<owner>/<repo> ("" = no link)
    std::string detail; ///< after the author: "v1.5.9"; your own files: "214 Files"
    bool recommended = false; ///< AzaharFrame fixes7: the catalog's "recommended" (listed first)
    bool managed = false;  ///< installed by the menu: has a switch (unmanaged: Remove only)
    bool active = true;    ///< in the mods folder (managed and off: in the library only)
    bool verified = false; ///< AzaharFrame fixd: the catalog's "verified": the Verified chip after the name
    bool operator==(const ModRow&) const = default;
};

/// What an available mod's row ends with.
enum class OfferState : uint8_t {
    Install,     ///< the Install button
    Installing,  ///< a progress ring and the phase ("Downloading")
    Installed,   ///< in the mods folder
    Unavailable, ///< Install disabled, `note` says why ("Unsupported Archive")
};

/// One row of Install Mods (Mods::AvailableMod).
struct ModOffer {
    std::string id;
    std::string name;
    std::string author;
    std::string url; ///< as ModRow::url
    bool recommended = false; ///< AzaharFrame fixes7: listed first (ModRow::recommended)
    OfferState state = OfferState::Install;
    std::string note;   ///< after the author: why it cannot install, the phase, or what failed
    bool error = false; ///< `note` is a failure (the error colour)
    std::string updated; ///< AzaharFrame modcat: "Updated Sep 2026" ("" unknown), as PackOffer
    std::string version;     ///< AzaharFrame modcat: the version chip ("1.0", "Card 1.1"), "" none
    std::string version_tip; ///< its tooltip
    bool version_match = false; ///< made for the game's own build: a filled chip, "Matches Your Game"
    std::string notes;       ///< AzaharFrame modcat2: the entry's short description (the row's tooltip)
    // AzaharFrame compat: made for another region, release or version of the game (core/mods/compat.h):
    // the "Not for Your Version" chip, a region chip, the reason (both chips' and the row's tooltip)
    // and Install asks "This May Not Work" with `mismatch_body` first.
    bool mismatch = false;
    std::string region_chip;     ///< "USA Only", "USA and Japan", "" none
    std::string mismatch_reason; ///< "Made for the USA version. Yours is the European version. ..."
    std::string mismatch_body;   ///< "This mod was made for the USA version of the game, ..."
    std::string downloads; ///< AzaharFrame compat: "10K+ Downloads" (DownloadsText), "" unknown
    /// AzaharFrame compat: GameBanana has not scanned its file yet (AvailableMod::unscanned, known
    /// after an install was refused for it): Install asks first
    bool unscanned = false;
    /// AzaharFrame ui3: the mod's own version ("v172", "v1.5.9"; the catalog's "version", a GitHub
    /// release tag or GameBanana's), after "Created by <author>"; "" unknown
    std::string mod_version;
    /// AzaharFrame fixes7: a cancelled download's parts are kept: Install says Resume, and the line
    /// "12 of 300 MB Downloaded" (ResumeText); "" none
    std::string resume;
    /// AzaharFrame ctgp7: the catalog's "requires": "ctgp7": Install asks "Requires CTGP-7" first
    /// while CTGP-7 is not installed
    bool requires_ctgp7 = false;
    bool verified = false; ///< AzaharFrame fixd: the Verified chip after the name (ModRow::verified)
    bool operator==(const ModOffer&) const = default;
};

enum class CatalogState : uint8_t { Idle, Loading, Ready, Failed }; // AzaharFrame jsoncrash: Failed

/// AzaharFrame jsoncrash: whether the Install Mods page should ask for its list again. The request
/// goes to the Qt side through a queue, and the Qt side drops one that reaches it while the menu is
/// not (yet) open there or the game is between states; the page then showed "Loading Mods" for good
/// (the catalog still Idle) until the owner backed out and opened it again. While the page is up and
/// nothing has answered, it asks again every `retry_ms` (`last_ask_ms` < 0: not asked yet).
inline bool ShouldAskCatalog(CatalogState state, bool install_page_shown, long long now_ms,
                             long long last_ask_ms, long long retry_ms = 1500) {
    if (!install_page_shown || state != CatalogState::Idle) {
        return false;
    }
    return last_ask_ms < 0 || now_ms - last_ask_ms >= retry_ms;
}

/// The same for telling the Qt side that the Textures segment shows.
inline bool ShouldTellTextures(bool told, long long now_ms, long long last_ms,
                               long long retry_ms = 1500) {
    return !told && (last_ms < 0 || now_ms - last_ms >= retry_ms);
}

/// The question over the panel, when there is one.
enum class ModsDialogKind : uint8_t {
    None,
    Replace, ///< "Install <mod>?", "Replaces <other>": Cancel, Replace
    Remove,  ///< your own files: "Remove <mod>?", "Its Files Are Deleted": Cancel, Remove
    Blocked, ///< a conflict with your own files: "Remove <other> First": OK
    OpenLink, ///< "Open GitHub?" (or "Open <host>?", `mod` = the host), "This opens <other> in
              ///< Steam's browser.": Cancel, Open
    BigDownload, ///< "Download <other>?" (the size), `mod` = the pack: Cancel, Download
    DeletePack,  ///< "Delete <mod>?", `other` = DeletePackBody ("" "You can download it again."): Cancel, Delete
    Mismatch,    ///< AzaharFrame compat: "This May Not Work", `mod` = the body, `other` = the
                 ///< confirming button ("Install Anyway", "Download Anyway", "Turn On Anyway"): Cancel
    Unscanned,   ///< AzaharFrame compat: "GameBanana Hasn't Scanned This File Yet", kUnscannedBody:
                 ///< Cancel, Download Anyway
    Preload,     ///< AzaharFrame memguard: "Preload Textures?", `mod` = the supporting text, `rows`
                 ///< the numbers, `status` and `other` the status row
                 ///< (video_core/custom_textures/preload_budget.h MakeConfirmText): Cancel, Turn On
    Optimize,    ///< AzaharFrame ui3: "Optimize Texture Pack?", kOptimizeBody, the rows Textures
                 ///< (`mod`, "2,308") and Size (`other`, "About 4.7 GB"): Cancel, Optimize
    RemoveOriginal, ///< AzaharFrame ui3: kRemoveOriginalTitle, `mod` = RemoveOriginalBody: Cancel, Remove
    Notice, ///< AzaharFrame savestate: `mod` the title, `other` the body, `confirm` (and `cancel`)
    RequiresCtgp7, ///< AzaharFrame ctgp7: kRequiresCtgp7Title, kRequiresCtgp7Body: Cancel, Open CTGP-7
};

struct ModsDialog {
    ModsDialogKind kind = ModsDialogKind::None;
    std::string mod;   ///< the mod being installed or removed
    std::string other; ///< the mod it replaces
    /// AzaharFrame memguard (Preload): label and value rows under the body, between dividers,
    /// then a status row (0 none, 1 fits: check, 2 too large: warning) with `other` as its text;
    /// `title` the headline
    std::vector<std::pair<std::string, std::string>> rows;
    int status = 0;
    std::string title;
    std::string confirm, cancel; ///< AzaharFrame savestate: Notice's buttons (cancel "" none)
    std::string extra; ///< AzaharFrame memwarn: Notice's third button, before them ("" none)
    /// AzaharFrame ctgp7: a checkbox under the supporting text with this label ("" none), off when
    /// the dialog opens (MenuView::dialog_check; Id::DialogCheck)
    std::string check;
    /// DeletePack: where the packs are, when that is outside Azahar's own folders; each on a line of
    /// its own over the body, shortened in the middle. Cancel is then the emphasized button.
    std::vector<std::string> places;
    bool replaces = false; ///< Optimize: a stale optimized copy is replaced (kOptimizeReplaces)
    bool operator==(const ModsDialog&) const = default;
};

struct ModsListModel {
    std::vector<ModRow> loaded;      ///< ListLoaded's order: active, inactive, your own
    std::vector<ModOffer> available; ///< for the title, in the catalog's order
    CatalogState catalog = CatalogState::Idle;
    bool busy = false; ///< an install or remove runs: the other actions wait
    ModsDialog dialog;
    bool needs_restart = false; ///< the snackbar
    std::string notice; ///< AzaharFrame catalog3: the snackbar's text instead of "Restart the Game to Apply"
    int spin = 0;               ///< the progress ring's step (15 a second) while anything runs
    /// AzaharFrame compat: mods and packs turned off before this start because the game closed
    /// unexpectedly after they were installed (core/mods/crash_guard.h): the snackbar
    /// "Turned Off <names>: ..." with Turn Back On, on the Mods and Textures segments.
    std::vector<std::string> turned_off;
    /// Raised when `turned_off` is new: the menu shows the Mods tab's Mods segment once.
    int turned_off_serial = 0;
    bool operator==(const ModsListModel&) const = default;
};

/// AzaharFrame ctgp7b: how TabMenu::DrawOfferList draws a list of catalog mods.
struct OfferListOptions {
    bool install_allowed = true; ///< Install can be pressed (a mod for CTGP-7: once CTGP-7 is there)
    /// an installed mod has its switch and Remove (the loaded list's row), not "Installed"
    bool manage = false;
    /// the rows are part of a page that scrolls as a whole (the CTGP-7 segment): they start at
    /// `page_top` (scrolled already), the list rect is only what shows, and no scroll of their own
    bool in_page = false;
    float page_top = 0.0f;
};

/// AzaharFrame ctgp7b: the loaded list's index of the mod `id` (-1 none).
int LoadedIndex(const ModsListModel& m, const std::string& id);

/// One installed pack for the running game (CustomTex::Pack).
struct TexturePackItem {
    std::string id;     ///< CustomTex::Pack::id (the command's `text`)
    std::string name;   ///< "4K", "1080p", "4K (PNG)" or the pack.json name
    std::string detail; ///< one line: "Henriko Magnifico · 6.0.0 · ASTC/KTX · 2.1 GB" ("" = none)
    bool active = false;     ///< on (AzaharFrame texlayers: any number of them)
    bool can_delete = false; ///< it has Delete (CustomTex::Deletion::Check)
    bool customize = false;  ///< AzaharFrame texparts: two or more parts: the Customize button
    bool verified = false;   ///< AzaharFrame fixd: from a verified catalog entry: the Verified chip
    bool recommended = false; ///< from a recommended catalog entry: the Recommended chip
    bool update = false;      ///< a newer version is on Download Packs: the Update Available chip
    bool operator==(const TexturePackItem&) const = default;
};

/// AzaharFrame texparts: a row of a pack's Customize page (core/custom_tex/parts.h; the Qt side
/// makes them from its Layout).
enum class PartRowKind : uint8_t {
    Check,       ///< a part: checkbox, preview, name, counts
    Folder,      ///< a folder of parts: a checkbox for all of them (mixed when some are on)
    ChoiceTitle, ///< a group of variants: its name over its rows
    ChoiceOff,   ///< the group's "Off"
    Choice,      ///< one variant: radio button, preview, name, counts
};

struct TexturePartRow {
    PartRowKind kind = PartRowKind::Check;
    std::string name;
    std::string detail; ///< "1,434 Textures · 4.5 GB · Conflicts with Effects"
    /// The preview: `preview_px` square RGBA, corners rounded (null: a placeholder).
    std::shared_ptr<const std::vector<uint8_t>> preview;
    int preview_px = 0;
    int value = 0;       ///< Check, Folder: 0 off, 1 some, 2 on; Choice, ChoiceOff: 2 chosen
    bool child = false;  ///< in a folder: indented
    bool arrows = false; ///< its order decides a conflict: Move Up, Move Down
    bool up = false, down = false; ///< they can move
    bool operator==(const TexturePartRow&) const = default;
};

/// AzaharFrame ui3: Optimize for Frame, the pack-level row at the top of a pack's page
/// (core/custom_tex/optimize.h; the Qt side runs the converter). The pair is the PNG pack and its
/// optimized copy; the row shows the one chosen (active, or waiting for the next start).
enum class OptimizeState : uint8_t {
    None,       ///< no row (not a PNG pack, nor an optimized one)
    Png,        ///< "PNG · 4.7 GB", Optimize for Frame
    Checking,   ///< the estimate runs (a ring where the button was)
    Converting, ///< the progress, Stop
    Stopped,    ///< "Stopped. Optimize Again to Carry On.", Optimize for Frame
    Failed,     ///< the reason in the error colour, Optimize for Frame
    Optimized,  ///< "Optimized for Frame · ASTC · 2.1 GB", Use Original
};

struct PackOptimize {
    OptimizeState state = OptimizeState::None;
    std::string size_text; ///< the shown pack's size ("4.7 GB"), "" unknown
    int done = 0, total = 0; ///< Converting: textures
    int permille = -1;       ///< Converting: 0 to 1000, -1 not yet known
    std::string phase;       ///< Converting before the first texture ("Preparing the Encoder")
    std::string error;       ///< Failed: why ("Not Enough Space")
    int spin = 0;            ///< Checking: the ring's step (menu_panel.cpp)
    // Optimized (AzaharFrame ui3): the original PNG pack
    std::string original_size; ///< its size ("4.7 GB"), "" unknown
    bool original_removed = false; ///< it is gone: no Use Original
    bool can_remove = false;       ///< Remove Original (not what the game reads now)
    /// AzaharFrame fixes7: Converting: the optimized copy's bytes written of its estimated size
    /// (the Optimize dialog's "About 6.1 GB"); the percent follows them. 0 not known
    uint64_t done_bytes = 0, total_bytes = 0;
    /// The optimized copy is of the version before an update (CustomTex::Optimize::IsStale)
    bool stale = false;
    bool operator==(const PackOptimize&) const = default;
};

/// AzaharFrame ui3: the row's text and button, for the state (unit-tested).
struct OptimizeRowText {
    std::string title;   ///< "PNG · 4.7 GB", "Optimized for Frame · ASTC · 2.1 GB"
    std::string line;    ///< under it ("" none)
    bool line_error = false;
    int button = 0;      ///< 0 none, 1 Optimize for Frame (tonal), 2 Stop (text), 3 Use Original (text)
    bool remove = false; ///< Remove Original (text), left of Use Original
    bool ring = false;   ///< a progress ring in the button's place (Checking)
    bool bar = false;    ///< a linear progress bar under the title (Converting)
};
OptimizeRowText OptimizeText(const PackOptimize& o);

struct TexturePartsModel {
    std::string pack_id; ///< the pack the page is for ("" none)
    std::string title;   ///< the pack's name
    std::string author;  ///< "" none
    std::string rest;    ///< after the author: "6.0.0 · 2,034 Textures On · 5.0 GB"
    bool loading = false;
    bool all_buttons = false; ///< it has checkboxes: All On, All Off
    bool note = false;        ///< parts conflict: the order note
    std::vector<TexturePartRow> rows;
    PackOptimize optimize; ///< AzaharFrame ui3: Optimize for Frame
    bool operator==(const TexturePartsModel&) const = default;
};

/// What a downloadable pack's row ends with.
enum class PackOfferState : uint8_t {
    Download,    ///< the Download button
    Downloading, ///< a progress ring, the percent and Cancel (AzaharFrame fixes7: a spinning ring and
                 ///< "Preparing" until the file's bytes start; then "1.2 of 3.4 GB")
    Installed,   ///< in the pack list
    Failed,      ///< `note` is the error, the button is Try Again
    Update,      ///< installed, and the catalog has a newer version: the Update button
};

/// One pack of Download Packs (CustomTex::Download::PackInfo).
struct PackOffer {
    std::string id;
    std::string name;
    std::string author;
    std::string url;       ///< the author's page (https; ModRow::url)
    std::string size_text; ///< "2.1 GB", "" unknown
    PackOfferState state = PackOfferState::Download;
    int percent = -1;      ///< Downloading: 0 to 100, -1 unknown
    std::string note;      ///< Downloading: the phase ("Preparing", "Unpacking") or "1.2 of 3.4 GB"; Failed: why
    std::string updated;   ///< AzaharFrame zipinstall: "Updated Sep 2026" ("" unknown)
    bool recommended = false; ///< AzaharFrame fixes7: the catalog's "recommended": listed first
    std::string notes;     ///< AzaharFrame modcat2: the entry's short description (the row's tooltip)
    bool mismatch = false;       ///< AzaharFrame compat: as ModOffer (Download asks first)
    std::string region_chip;
    std::string mismatch_reason;
    std::string mismatch_body;
    std::string downloads; ///< AzaharFrame compat: "10K+ Downloads" (DownloadsText), "" unknown
    bool unscanned = false; ///< AzaharFrame compat: as ModOffer (PackInfo::unscanned)
    /// AzaharFrame fixes7: a kept partial download: Download says Resume, and the line
    /// "1.2 of 3.4 GB Downloaded" (ResumeText); "" none
    std::string resume;
    bool verified = false; ///< AzaharFrame fixd: the catalog's "verified": the Verified chip after the name
    bool operator==(const PackOffer&) const = default;
};

/// AzaharFrame texlayers: a row of Enabled Textures (CustomTex::Layers::Row).
struct TextureLayerRow {
    std::string name;   ///< the part ("Gen 1"), or the pack's name for a whole pack
    std::string detail; ///< "Modern Pokemon Sprites · Replaces 120 Textures From 5X Redrawn UI HD"
    int value = -1;     ///< its checkbox: 0 off, 1 some, 2 on; -1 none (a whole pack, variants)
    bool up = false, down = false; ///< Move Up, Move Down can
    bool operator==(const TextureLayerRow&) const = default;
};

struct TexturesModel {
    std::vector<TexturePackItem> packs; ///< in the order shown; `active`: on (none: no pack)
    /// AzaharFrame texlayers: Enabled Textures, top first, when two or more packs are on
    std::vector<TextureLayerRow> layers;
    bool custom_textures = false;       ///< Settings::values.custom_textures
    bool preload = false;               ///< Settings::values.preload_textures
    bool busy = false;                  ///< a switch of packs runs
    bool needs_restart = false;         ///< the snackbar
    std::vector<PackOffer> downloads;   ///< Download Packs, for the title
    bool downloading = false;           ///< a download runs: the other Download buttons wait
    ModsDialog dialog;                  ///< BigDownload, DeletePack
    int spin = 0;                       ///< the progress ring's step while a download runs
    TexturePartsModel parts;            ///< AzaharFrame texparts: the Customize page
    /// AzaharFrame ui3: "Optimize <Pack> for Frame?" with Optimize (the pack's page), once a pack:
    /// a PNG pack over 1 GB turned on or downloaded. "" none.
    std::string nudge_pack; ///< its id
    std::string nudge_name;
    /// "Update Available: <Pack>" with Update (opens Download Packs), once a run and pack. "" none.
    std::string update_name;
    bool shown = false; ///< the Qt side knows that the Textures segment shows (TexturesShown)
    bool operator==(const TexturesModel&) const = default;
};

/// AzaharFrame zipinstall: Install from Zip, on the Textures page and on Install Mods. The page shows
/// over the segment it was opened from (`target`): in VR a file browser (quick chips for Downloads,
/// Documents and Home, the folder's subfolders and .zip / .7z files), in Flat only the progress (Qt's
/// file dialog picks the file); then the progress, a choice of game when the archive has several, and
/// the questions. The Qt side (citra_qt/frame_mods.cpp) fills it.
/// AzaharFrame ui2: Cheats: a cheat file (.txt, or a zip holding one), from the Cheats segment.
/// AzaharFrame kiu140: Hand: a hand model for Pit's arm (Angel's Aim's page).
/// AzaharVR: LosslessDll: the player's Lossless.dll for Frame Generation (Graphics, Import
/// Lossless.dll), copied into the user folder (frame_xr/vis/frame_gen_logic.h ImportLosslessDll).
enum class ZipTarget : uint8_t { Textures, Mods, Cheats, Hand, Shaders, LosslessDll };

struct ZipEntry {
    std::string name;
    bool folder = false;
    std::string detail; ///< an archive's size ("1.2 GB")
    bool operator==(const ZipEntry&) const = default;
};

struct ZipChip {
    std::string label; ///< "Downloads", "Documents", "Home"
    std::string path;
    bool operator==(const ZipChip&) const = default;
};

struct ZipModel {
    bool open = false; ///< the page shows over its segment
    ZipTarget target = ZipTarget::Textures;
    bool browse = false;          ///< VR: the file browser
    std::string folder;           ///< the folder listed (absolute)
    std::string folder_text;      ///< as shown: "~/Downloads/Packs"
    bool can_go_up = false;       ///< the ".." row
    std::vector<ZipChip> chips;   ///< the quick folders that exist
    std::vector<ZipEntry> entries; ///< folders first, then archives, by name
    bool loading = false;         ///< the folder is being read
    bool working = false;         ///< unpacking or installing `file`
    std::string file;             ///< the archive's file name
    std::string phase;            ///< "Unpacking", "Installing"
    std::string error;            ///< why the last one was not installed ("Not a Texture Pack or Mod")
    std::vector<std::string> choices; ///< several games in the archive: their title IDs
    ModsDialog dialog;            ///< Replace / Blocked, over the page
    int spin = 0;                 ///< the progress ring's step
    bool operator==(const ZipModel&) const = default;
};

/// "github.com/owner/repo" for a link the menu may open: https://github.com/<owner>/<repo> only
/// (letters, digits, '-', '_', '.'); "" for anything else.
std::string GithubLinkText(const std::string& url);

/// "host/path" for a link the menu may open: an https address with a plain host and path; "" for
/// anything else. The Qt side opens only links it put in the model itself.
std::string LinkText(const std::string& url);
/// The host of such a link ("github.com"), "" when LinkText refuses it.
std::string LinkHost(const std::string& url);

/// AzaharFrame compat: the menu's own words for an entry made for another version.
constexpr const char* kNotForYourVersion = "Not for Your Version";
constexpr const char* kMayNotWorkTitle = "This May Not Work";
/// AzaharFrame compat: a GameBanana file whose virus scan has not finished.
constexpr const char* kUnscannedTitle = "GameBanana Hasn't Scanned This File Yet";
constexpr const char* kUnscannedBody =
    "GameBanana hasn't finished checking this file for viruses. Download it anyway?";
/// After a version reason, in one dialog with it.
constexpr const char* kUnscannedAlso = "GameBanana also hasn't finished checking this file for viruses.";
/// What InstallMod / DownloadPack's value says the player allowed (bits).
constexpr int kAnywayOtherVersion = 1;
constexpr int kAnywayUnscanned = 2;
/// "Turned Off No Bloom: The game closed unexpectedly after it was installed." (as
/// Mods::CrashGuard::TurnedOffText, which the Flat message box uses).
std::string TurnedOffText(const std::vector<std::string>& names);

/// AzaharFrame compat: lifetime downloads, roughly: "Under 100 Downloads", "100+ Downloads",
/// "1K+ Downloads", "5K+ Downloads", "10K+ Downloads", "50K+ Downloads".
std::string DownloadsText(uint64_t count);
/// AzaharFrame ui3: how many of a byline's parts ("Created by <author> · a · b · c") stay on its
/// first line, from the widths: `lead_w` "Created by <author>" (0: no author), `part_w` each
/// part's, `sep_w` " · "'s. All fit: part_w.size(). The rest go on to the second line whole, so
/// it breaks at a " · " only; the author always stays on the first, and with no author the first
/// part does (cut to fit).
std::size_t BylineSplit(float lead_w, const std::vector<float>& part_w, float sep_w, float width);
/// The byline as text, "\n" where it goes on to the second line after `first` parts (tests).
std::string BylineText(const std::string& author, const std::vector<std::string>& parts,
                       std::size_t first);

/// "a · b · c" of the parts that are not empty.
std::string JoinDetail(const std::vector<std::string>& parts);

/// AzaharFrame fixes7: progress by size: "1.2 of 3.4 GB", "120 MB of 3.4 GB" (SizeText's units),
/// "120 MB" when the total is not known (0).
std::string ProgressSizeText(uint64_t done, uint64_t total);
/// AzaharFrame fixes7: a kept partial download: "1.2 of 3.4 GB Downloaded" ("1.2 GB Downloaded"
/// with no total); "" when nothing is kept.
std::string ResumeText(uint64_t done, uint64_t total);
/// AzaharFrame fixes7: the button of an Install Mods row in Install / Unavailable ("Install", or
/// "Resume" with a kept partial download) and of a Download Packs row in Download / Failed
/// ("Download", "Resume", "Try Again").
std::string OfferButtonLabel(const ModOffer& offer);
std::string PackButtonLabel(const PackOffer& offer);
/// AzaharFrame fixes7: the button that carries on a kept partial download.
constexpr const char* kResumeLabel = "Resume";

/// AzaharFrame ui3: Optimize for Frame's strings (the Flat ones, shortened).
inline constexpr const char* kOptimizeLine =
    "Converts the pack to a format the GPU reads directly. HD textures show sooner and use less "
    "memory. The original is kept.";
inline constexpr const char* kOptimizeBody =
    "Converts the pack to a format the GPU reads directly, so HD textures show sooner and use "
    "less memory. The original is kept.";
/// Added to it when the optimized copy there is of a previous version.
inline constexpr const char* kOptimizeReplaces =
    "Replaces the optimized copy made from the previous version.";
/// The line in kOptimizeLine's place then.
inline constexpr const char* kOptimizeStale = "Optimized From a Previous Version";
/// "Update Available: Kid Icarus HD" (the snackbar)
std::string UpdateNoteText(const std::string& pack);
inline constexpr const char* kOptimizeStopped = "Stopped. Optimize Again to Carry On.";
/// AzaharFrame ui3: Remove Original's dialog.
inline constexpr const char* kRemoveOriginalTitle = "Remove the Original Pack?";
/// "Frees 4.7 GB. The optimized pack keeps working. To go back to the original, you'd need to
/// download it again." (`catalog`; else "add it again"); no size known: no first sentence.
std::string RemoveOriginalBody(const std::string& size, bool catalog);
/// Where a pack came from: Download Packs, Install from Zip, or the player put it there.
enum class PackOrigin : uint8_t { Download, Zip, Own };
/// Delete's supporting text. AzaharFrame texrow: `both`: the row is an Optimize for Frame pair and
/// both copies go. `shared`: another game has it on. `other_azahar`: it is another Azahar's.
struct DeletePackText {
    PackOrigin origin = PackOrigin::Download;
    bool both = false;
    bool shared = false;
    bool other_azahar = false;
};
std::string DeletePackBody(const DeletePackText& text);
/// `text` with as little as needed cut out of its middle ("~/.local/.../00040000") for `fits`.
std::string ShortenMiddle(const std::string& text,
                          const std::function<bool(const std::string&)>& fits);
/// "Optimize 4K (PNG) for Frame?"
std::string OptimizeNudgeText(const std::string& pack);
/// "2,308"
std::string CountWithCommas(uint64_t n);

/// AzaharFrame ui3: a mod's version as its rows show it: "v172", "v1.5.9", "Beta 2"; a bare number
/// gets the "v" ("172" -> "v172"); "" stays "".
std::string ModVersionText(const std::string& version);
/// AzaharFrame ui3: what follows "Created by <author>" on an Install Mods row: the version, then its
/// note (the phase, a failure; index 1) when it has one, else Matches Your Game, "10K+ Downloads",
/// "Updated Oct 2026" ("" the ones not known).
std::vector<std::string> OfferParts(const ModOffer& offer);
/// A Download Packs row's: the note while it downloads or when it failed, else "10K+ Downloads",
/// "Updated Oct 2026".
std::vector<std::string> PackOfferParts(const PackOffer& offer);

/// "2.1 GB", "640 MB", "12 KB" (AzaharFrame texrow: 1024s, as Steam, the download sizes and the
/// free space lines count them, so a pack's size reads the same everywhere).
std::string SizeText(uint64_t bytes);

} // namespace FrameXr::Menu
