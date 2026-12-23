// SPDX-FileCopyrightText: 2026 AzaharVR contributors, PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR covers: Azahar VR's core/frame_covers (AzaharVR c00087c07) for the PlayStation games:
// libretro-thumbnails' Sony_-_PlayStation, Sony_-_PlayStation_2 and Sony_-_PlayStation_Portable.
// Changes from Azahar's: the namespace, the three systems, HTTPS through vr/mods/http (curl, or
// HttpsURLConnection on Android), std::filesystem for FileUtil, the log.

// The covers of the VR menu's Games tab. Nothing is bundled, and nothing is asked for before the
// player presses Download (in "Download Thumbnails?") or turns Download Game Covers on (off by
// default). Covers on disk show whatever the setting says.
//
// The one source: the libretro-thumbnails repositories on GitHub, whose files are named exactly as
// No-Intro names the game. A game is looked up by its file's name only, so a ROM hack (named
// otherwise) never gets its base game's cover. Another source would be another SourceFor and
// another folder beside kLibretro's.
//
// The covers folder, one file per game (Game::Id: the per-game key and the file's name):
//   libretro-thumbnails/<system>/<id>-<art>.png   downloaded
//   libretro-thumbnails/missing.txt               the names not found there, and when
//   steamgriddb/<system>/<id>-box.png             PSXR online: box art libretro has not (grid_covers.h)
//   steamgriddb/missing.txt                       the games not found there, and when
//   own/<system>/<id>.png                         the player's own images
//   choices.txt                                   what the player chose for a game
//   known.txt                                     the games the list had, by id (NewGames)

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "common/game_system.h"

namespace PSXR::VR::Covers {

/// A reply as Azahar's RawReply.
struct RawReply {
    int status = 0;
    std::string body;
    std::string error;
};

constexpr std::size_t kMaxBytes = 2 * 1024 * 1024; ///< a bigger reply is no cover
constexpr std::size_t kMaxOwnBytes = 8 * 1024 * 1024; ///< nor is a bigger image of the player's
constexpr std::time_t kRetryMissing = 30 * 24 * 3600; ///< a cover not found is asked for again
constexpr std::time_t kRetryGrid = 7 * 24 * 3600;       ///< and so at SteamGridDB (Boto's)
constexpr std::size_t kMaxIndexBytes = 24 * 1024 * 1024; ///< a system's name list (about 3 MB)
constexpr std::time_t kIndexAge = 14 * 24 * 3600;       ///< the name list is asked for again

/// The pictures the source has of a game. Box is the cover shown unless the player chose another.
enum class Art { Box, Title, Snap };

/// What the player chose for a game.
enum class Choice { Automatic, None, Own, Title, Snap };
constexpr Choice ChoiceFor(Art art) {
    return art == Art::Title ? Choice::Title : art == Art::Snap ? Choice::Snap : Choice::Automatic;
}

struct Game {
    Common::GameSystem system = Common::GameSystem::N3DS;
    std::uint64_t key = 0; ///< the title id or the per-game key; 0: it can have no cover
    std::string stem;      ///< the file's name without extension, tags kept
    /// "<system>/<id>". The key alone does not tell a hack from its base game (it covers the
    /// file's start), so the name is part of it.
    std::string Id() const;
    bool operator==(const Game&) const = default;
};

/// Where a picture of a game would be.
struct Source {
    std::string host; ///< "https://..."
    std::string path; ///< percent-encoded
    bool operator==(const Source&) const = default;
};

/// The name as libretro-thumbnails spells it: &*/:`<>?\|" become _.
std::string ThumbnailName(std::string_view name);
/// A picture of a game of `system` whose file is named `file_stem` (without extension, tags kept);
/// none for a name that is no No-Intro name (no "(USA)" tag at its end), which is then never sent.
std::optional<Source> SourceFor(Common::GameSystem system, std::string_view file_stem,
                                Art art = Art::Box);

enum class Image { None, Png, Jpeg };
/// A name as the name list's lookup compares it: lower case letters and digits of the title, the
/// tags in () and [], a leading "1234 - " release number and the article "The" left out.
std::string TitleKey(std::string_view name);
/// Whether a file of `system` named `file_stem` could have a cover (by its exact name or the list).
bool Askable(Common::GameSystem system, std::string_view file_stem);
/// The source's best name for `file_stem` among `names` (libretro spellings, without ".png"): the
/// same title, the file's own region tag first, else USA, World, Europe, Japan; no demo, beta,
/// prototype or kiosk copy unless the file is one. None when no title matches.
std::optional<std::string> BestMatch(const std::vector<std::string>& names,
                                     std::string_view file_stem);
/// The Named_Boxarts names (without ".png") in a GitHub git tree listing.
std::vector<std::string> NamesInTree(std::string_view json);
/// The picture of the source's `name` (a libretro spelling, as BestMatch gives it).
std::optional<Source> SourceForName(Common::GameSystem system, std::string_view name, Art art);

/// What the bytes are, by their signature.
Image ImageOf(std::string_view bytes);

/// One HTTPS GET of `host` `path`, the reply capped at `max_bytes`.
using Get = std::function<RawReply(const std::string& host, const std::string& path,
                                                   std::size_t max_bytes)>;
RawReply HttpsGet(const std::string& host, const std::string& path, std::size_t max_bytes,
                  const std::atomic_bool* cancel = nullptr);

struct Fetched {
    enum class Result { Got, NotThere, Failed } result = Result::Failed;
    std::string bytes; ///< Got: a PNG or JPEG of at most kMaxBytes
    std::string why;   ///< Failed: for the log
    bool stop = false; ///< Failed: no reply or a limit, so ask for no more covers this run
};
/// Asks for the cover (an https source only) and checks the reply.
Fetched Fetch(const Get& get, const Source& source);

/// Whether a network is there at all (the interfaces only: nothing is sent).
bool NetworkUp();

/// The covers folder. Any thread; nothing here asks the network.
class Library {
public:
    explicit Library(std::string dir);

    /// The file the game's tile shows, by the player's choice ("" none): an own image, no cover,
    /// the picture chosen, else the box art.
    std::string Shown(const Game& game) const;
    Choice ChoiceOf(const Game& game) const;
    /// Reset Cover is Choice::Automatic. The files stay; an own image's goes with it.
    void Choose(const Game& game, Choice choice);
    /// Use My Own Image: its copy, and the choice. "" when done, else why not.
    std::string SetOwn(const Game& game, const std::string& bytes);

    bool Has(const Game& game, Art art) const;
    /// Whether a download could bring the game its cover: none shown, none chosen, a name the
    /// source can have, and not missing there lately.
    bool Wanted(const Game& game, std::time_t now) const;
    bool KnownMissing(const Game& game, Art art, std::time_t now) const;
    /// The source's names of `system`'s box art: the copy kept, asked for again after kIndexAge
    /// (one GitHub API request). Empty when it cannot be had.
    std::vector<std::string> Names(const Get& get, Common::GameSystem system, std::time_t now);
    bool Store(const Game& game, Art art, const std::string& bytes);
    void MarkMissing(const Game& game, Art art, std::time_t now);

    /// PSXR online: SteamGridDB is asked too (there is a key), so Wanted counts it.
    void UseGrid(bool on) { use_grid = on; }
    bool GridKnownMissing(const Game& game, std::time_t now) const;
    bool StoreGrid(const Game& game, const std::string& bytes);
    void MarkGridMissing(const Game& game, std::time_t now);
    void ForgetGridMissing(); ///< another key looks at once

    /// The files the list had (NewGames). No scan was noted yet: HasKnown is false.
    bool HasKnown() const;
    bool Known(const Game& game) const;
    void AddKnown(const std::vector<Game>& games);

private:
    std::string FileOf(const Game& game, Art art) const;
    std::string OwnOf(const Game& game) const;
    void SaveChoices() const;
    void SaveMissing() const;
    std::string GridOf(const Game& game) const;
    void SaveGridMissing() const;

    std::string dir;
    mutable std::mutex mutex;
    std::map<std::string, Choice> choices;      ///< by Game::Id
    std::map<std::string, std::time_t> missing; ///< by Source::path, when
    std::map<std::string, std::time_t> grid_missing; ///< by Game::Id, when
    std::atomic_bool use_grid{false};
    std::set<std::string> known; ///< Game::Id
    bool has_known = false;
    std::map<Common::GameSystem, std::vector<std::string>> names; ///< this run's name lists
};

/// What came of one Download.
enum class Outcome { Got, NotThere, Failed, Stop }; ///< Stop: ask for no more
/// Asks the source for one picture of a game and keeps it. `is_image` decodes the reply.
Outcome Download(const Get& get, Library& library, const Game& game, Art art, std::time_t now,
                 const std::function<bool(const std::string& bytes)>& is_image);

/// "Download Thumbnails?" after a scan: once for the files that were not in the list before. A file
/// is known by Game::Id (its per-game key and its name), so a moved file is not new and a renamed
/// one is. The first scan ever only notes what is there, and so does a scan of a list with 3DS games
/// alone: no Games tab, so no covers.
class NewGames {
public:
    struct Listed {
        std::string path;
        Game game;
    };
    struct Now {
        bool automatic = false; ///< Download Game Covers is on: they come by themselves
        bool running = false;   ///< a game runs
        bool online = true;
        std::time_t time = 0;
    };
    /// A scan is done. The new files that could have a cover wait for Take; the rest is known.
    void Scanned(const std::vector<Listed>& games, Library& library, std::time_t now);
    /// The files to ask about now (none: no question), known from here on. While a game runs, or
    /// without a network, they wait.
    std::vector<Listed> Take(Library& library, const Now& now);

private:
    std::vector<Listed> waiting;
};

} // namespace PSXR::VR::Covers
