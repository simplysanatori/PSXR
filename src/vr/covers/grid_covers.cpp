// SPDX-FileCopyrightText: 2026 Boto VR contributors, PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/covers/grid_covers.h"

#include <algorithm>
#include <utility>

#include "vr/covers/cover_png.h"
#include "vr/log.h"

namespace PSXR::VR::Covers {

namespace {

using namespace OnlineLibrary;

constexpr std::chrono::minutes kDownTime{15};
constexpr uint64_t kMaxPictureBytes = 8u << 20;
constexpr std::size_t kMaxTries = 3; ///< pictures this reader can't read (interlaced)

/// "1234 - Title, The (USA) (Disc 1)" -> "Title, The": the library compares the rest.
std::string TitleFor(const std::string& stem) {
    std::string title = stem.substr(0, stem.find_first_of("(["));
    if (const auto dash = title.find(" - "); dash != std::string::npos && dash > 2 && dash <= 5 &&
                                             std::all_of(title.begin(), title.begin() + static_cast<long>(dash),
                                                         [](char c) { return c >= '0' && c <= '9'; })) {
        title.erase(0, dash + 3);
    }
    while (!title.empty() && title.back() == ' ') {
        title.pop_back();
    }
    return title;
}

} // namespace

std::vector<SteamGridDB::Grid> RankGrids(const std::vector<SteamGridDB::Grid>& grids) {
    std::vector<SteamGridDB::Grid> out;
    for (const auto& grid : grids) {
        if (grid.mime == "image/png" && SteamGridDB::StyleRank(grid.style) >= 0) {
            out.push_back(grid);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return SteamGridDB::StyleRank(a.style) < SteamGridDB::StyleRank(b.style);
    });
    return out;
}

GridCovers::GridCovers(HttpFn http_) : http{std::move(http_)} {}

bool GridCovers::TakeRefused() {
    return std::exchange(refused, false);
}

Outcome GridCovers::Download(Library& library, const Game& game, const std::string& key,
                             std::time_t now) {
    if (std::exchange(key_used, key) != key) {
        down_until = {};
    }
    const std::string title = TitleFor(game.stem);
    if (key.empty() || title.empty() || game.key == 0 || library.GridKnownMissing(game, now)) {
        return Outcome::NotThere;
    }
    if (std::chrono::steady_clock::now() < down_until) {
        return Outcome::Failed;
    }
    const auto failed = [&](const Error& error) {
        VR_LOG_INFO("covers: SteamGridDB: failed (%d, HTTP %d)", static_cast<int>(error.code),
                    error.http_status);
        refused = error.code == ErrorCode::Unauthorized || error.code == ErrorCode::InvalidInput;
        // Not for every game of the list.
        down_until = std::chrono::steady_clock::now() + kDownTime;
        return Outcome::Failed;
    };
    auto client = SteamGridDB::Client::Create(key, http);
    if (!client) {
        return failed(client.error());
    }
    const auto found = client.value().FindGame(title);
    if (!found) {
        return failed(found.error());
    }
    if (found.value()) {
        const auto grids = client.value().ListGrids(found.value()->id);
        if (!grids) {
            return failed(grids.error());
        }
        auto ranked = RankGrids(grids.value());
        ranked.resize(std::min(ranked.size(), kMaxTries));
        for (const auto& grid : ranked) {
            const auto picture = client.value().DownloadPicture(grid, kMaxPictureBytes);
            if (!picture) {
                return failed(picture.error());
            }
            if (DecodePng(picture.value())) {
                VR_LOG_INFO("covers: %s: from SteamGridDB", game.stem.c_str());
                return library.StoreGrid(game, picture.value()) ? Outcome::Got : Outcome::Failed;
            }
        }
    }
    library.MarkGridMissing(game, now);
    return Outcome::NotThere;
}

} // namespace PSXR::VR::Covers
