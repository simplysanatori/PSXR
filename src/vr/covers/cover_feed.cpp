// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/covers/cover_feed.h"

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include "frame_xr/menu/cover_art.h"
#include "vr/covers/cover_png.h"
#include "vr/log.h"
#include "vr/settings_store.h"

namespace PSXR::VR::Covers {

namespace {

namespace fs = std::filesystem;
using FrameXr::Menu::GameEntry;
using FrameXr::Menu::GameIcon;
using FrameXr::Menu::GamesList;
using FrameXr::Menu::GamesSnapshot;

bool Covered(Common::GameSystem system) {
    return system == Common::GameSystem::PS1 || system == Common::GameSystem::PS2 ||
           system == Common::GameSystem::PSP;
}

Game GameOf(const GameEntry& e) {
    return Game{e.system, e.key, e.file_name};
}

/// HTTPS, or a folder for the names lists (PSXR_COVERS_NAMES=<dir>: <repository>.json, the
/// tests' stand-in for api.github.com's tree, so a test fetches covers only).
RawReply GetCover(const std::string& host, const std::string& path, std::size_t max_bytes,
                  const std::atomic_bool* cancel) {
    const char* names = std::getenv("PSXR_COVERS_NAMES");
    if (names && *names && host == "https://api.github.com") {
        const std::string prefix = "/repos/libretro-thumbnails/";
        const std::size_t end = path.find('/', prefix.size());
        RawReply out;
        if (path.rfind(prefix, 0) == 0 && end != std::string::npos) {
            const std::string file =
                std::string(names) + "/" + path.substr(prefix.size(), end - prefix.size()) + ".json";
            std::ifstream in(file, std::ios::binary);
            out.body.assign(std::istreambuf_iterator<char>(in), {});
            out.status = in || !out.body.empty() ? 200 : 404;
            VR_LOG_INFO("covers: names from %s (%s)", file.c_str(),
                        out.status == 200 ? "read" : "missing");
        }
        return out;
    }
    RawReply reply = HttpsGet(host, path, max_bytes, cancel);
    if (reply.error == "Reply too large") {
        reply.error = "Download too large"; // Azahar's word for it (Fetch's stop rule)
    }
    return reply;
}

} // namespace

uint64_t KeyOf(Common::GameSystem system, const std::string& file_name) {
    uint64_t hash = 14695981039346656037ull; // FNV-1a
    hash = (hash ^ static_cast<uint64_t>(system)) * 1099511628211ull;
    for (const char c : file_name) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    }
    return hash == 0 ? 1 : hash;
}

CoverFeed::CoverFeed(SettingsStore& store_, std::string dir, Publish publish_)
    : store{store_}, library{std::move(dir)}, publish{std::move(publish_)} {
    subscription = store.Subscribe(kDownloadKey, [this](auto&, auto&) {
        std::scoped_lock lock{mutex};
        wanted = true;
        stopped = false; // turned on again: ask again
        cv.notify_all();
    });
    thread = std::thread([this] { Worker(); });
}

CoverFeed::~CoverFeed() {
    if (subscription) {
        store.Unsubscribe(subscription);
    }
    {
        std::scoped_lock lock{mutex};
        quit = true;
        cv.notify_all();
    }
    cancel = true;
    if (thread.joinable()) {
        thread.join();
    }
}

void CoverFeed::Listed(GamesList list) {
    std::scoped_lock out{publishing};
    {
        std::scoped_lock lock{mutex};
        last = list;
        wanted = true;
        cv.notify_all();
    }
    publish(Dress(list));
}

std::shared_ptr<const GameIcon> CoverFeed::CoverOf(const std::string& file) {
    std::error_code ec;
    const auto time = fs::last_write_time(file, ec);
    const int64_t when = ec ? 0 : static_cast<int64_t>(time.time_since_epoch().count());
    {
        std::scoped_lock lock{mutex};
        if (const auto it = cache.find(file); it != cache.end() && it->second.first == when) {
            return it->second.second;
        }
    }
    std::ifstream in(file, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), {});
    std::shared_ptr<const GameIcon> icon;
    if (const auto image = DecodePng(bytes)) {
        icon = std::make_shared<const GameIcon>(FrameXr::Menu::ComposeCover(*image));
    } else {
        VR_LOG_WARNING("covers: %s is not a PNG this reads (8-bit, not interlaced)", file.c_str());
    }
    std::scoped_lock lock{mutex};
    cache[file] = {when, icon};
    return icon;
}

GamesList CoverFeed::Dress(const GamesList& list) {
    if (!list) {
        return list;
    }
    auto out = std::make_shared<GamesSnapshot>(*list);
    for (GameEntry& e : out->games) {
        if (!Covered(e.system)) {
            continue;
        }
        if (e.key == 0) {
            e.key = KeyOf(e.system, e.file_name);
        }
        if (const std::string file = library.Shown(GameOf(e)); !file.empty()) {
            e.cover = CoverOf(file);
        }
    }
    return out;
}

void CoverFeed::Worker() {
    for (;;) {
        GamesList list;
        {
            std::unique_lock lock{mutex};
            cv.wait(lock, [&] { return quit || wanted; });
            if (quit) {
                return;
            }
            wanted = false;
            list = last;
        }
        if (!list || !store.GetBool(kDownloadKey, false) || !NetworkUp()) {
            continue;
        }
        bool got = false;
        for (const GameEntry& listed : list->games) {
            {
                std::scoped_lock lock{mutex};
                if (quit || stopped || wanted) {
                    break; // a newer list, or no more asking
                }
            }
            if (!Covered(listed.system)) {
                continue;
            }
            GameEntry e = listed;
            if (e.key == 0) {
                e.key = KeyOf(e.system, e.file_name);
            }
            const Game game = GameOf(e);
            const std::time_t now = std::time(nullptr);
            if (!library.Wanted(game, now)) {
                continue;
            }
            const Get get = [this](const std::string& host, const std::string& path,
                                   std::size_t max_bytes) {
                return GetCover(host, path, max_bytes, &cancel);
            };
            const Outcome outcome = Download(get, library, game, Art::Box, now,
                                             [](const std::string& bytes) {
                                                 return DecodePng(bytes).has_value();
                                             });
            VR_LOG_INFO("covers: %s: %s", e.file_name.c_str(),
                        outcome == Outcome::Got        ? "got"
                        : outcome == Outcome::NotThere ? "not there"
                        : outcome == Outcome::Stop     ? "failed, no more this run"
                                                       : "failed");
            if (outcome == Outcome::Got) {
                got = true;
                // each as it comes, on the newest list (Listed may have sent one since)
                std::scoped_lock out{publishing};
                GamesList newest;
                {
                    std::scoped_lock lock{mutex};
                    newest = last;
                }
                publish(Dress(newest));
            } else if (outcome == Outcome::Stop) {
                std::scoped_lock lock{mutex};
                stopped = true;
            }
        }
        (void)got;
    }
}

} // namespace PSXR::VR::Covers
