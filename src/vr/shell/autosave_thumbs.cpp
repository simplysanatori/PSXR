// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shell/autosave_thumbs.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

#include "vr/covers/cover_png.h"
#include "vr/log.h"
#include "vr/shell/autosave.h"
#include "vr/ui/png_write.h"

namespace PSXR::VR {

AutosaveThumbs::AutosaveThumbs() : worker([this] { Run(); }) {}

AutosaveThumbs::~AutosaveThumbs() {
    {
        std::scoped_lock lock{mutex};
        quit = true;
    }
    cv.notify_all();
    worker.join();
}

namespace {

/// The file as it is now (its time to the tick and its size: 0 when there is none), and whether
/// it has stood still for half a second (PCSX2 writes its picture after it answers).
int64_t Stamp(const std::string& png, bool* settled) {
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(png, ec);
    const auto size = ec ? 0 : std::filesystem::file_size(png, ec);
    if (settled) {
        *settled = !ec && std::filesystem::file_time_type::clock::now() - written >
                              std::chrono::milliseconds(500);
    }
    return ec ? 0 : static_cast<int64_t>(written.time_since_epoch().count()) ^
                        (static_cast<int64_t>(size) << 20);
}

} // namespace

void AutosaveThumbs::Views(const std::string& png, int views) {
    std::scoped_lock lock{mutex};
    views_of[png] = views;
}

AutosaveThumbs::Picture AutosaveThumbs::Get(const std::string& png) {
    bool settled = false;
    const int64_t time = Stamp(png, &settled);
    std::scoped_lock lock{mutex};
    const auto it = made.find(png);
    if (it != made.end() && it->second.time == time) {
        return it->second.picture;
    }
    const bool queued = std::any_of(queue.begin(), queue.end(), [&](const auto& q) {
        return q.first == png && q.second == time;
    });
    if (!queued && time != 0 && settled) {
        queue.emplace_back(png, time);
        cv.notify_all();
    }
    return it != made.end() ? it->second.picture : nullptr; // the older picture until then
}

void AutosaveThumbs::Run() {
    for (;;) {
        std::pair<std::string, int64_t> job;
        {
            std::unique_lock lock{mutex};
            // Twice a second it looks at Views()' files itself: one may land after its game
            // stopped (the quit's), and still becomes one picture.
            while (!quit && queue.empty()) {
                cv.wait_for(lock, std::chrono::milliseconds(500));
                for (const auto& entry : views_of) {
                    const std::string& png = entry.first;
                    bool settled = false;
                    const int64_t time = Stamp(png, &settled);
                    const auto it = made.find(png);
                    if (settled && time != 0 && (it == made.end() || it->second.time != time)) {
                        queue.emplace_back(png, time);
                        break;
                    }
                }
            }
            if (quit) {
                return;
            }
            job = std::move(queue.front());
            queue.pop_front();
        }
        int views = 1;
        {
            std::scoped_lock lock{mutex};
            if (const auto v = views_of.find(job.first); v != views_of.end()) {
                views = v->second;
            }
        }
        std::ifstream file(job.first, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        Picture picture;
        if (const auto icon = Covers::DecodePng(bytes)) {
            auto pic = std::make_shared<FrameXr::Menu::AutosavePicture>();
            // (A card-sized file is one already: an older one, read before the new one came.)
            if (views > 1 && icon->w >= views &&
                !(icon->w == Autosave::kThumbW && icon->h == Autosave::kThumbH)) {
                // The left eye's picture, as wide as the whole is shown (the eyes side by side
                // fill the game's shape), written back over the file: the card picture from now on.
                const int w = icon->w / views;
                std::vector<uint8_t> eye(static_cast<std::size_t>(w) * icon->h * 4);
                for (int y = 0; y < icon->h; y++) {
                    std::copy_n(icon->rgba.data() + static_cast<std::size_t>(y) * icon->w * 4,
                                static_cast<std::size_t>(w) * 4,
                                eye.data() + static_cast<std::size_t>(y) * w * 4);
                }
                pic->rgba = Autosave::Fit(eye, w, icon->h, Autosave::kThumbW, Autosave::kThumbH,
                                          static_cast<float>(icon->w) / icon->h);
                if (!pic->rgba.empty() &&
                    Png::Write(job.first, pic->rgba, Autosave::kThumbW, Autosave::kThumbH)) {
                    job.second = Stamp(job.first, nullptr);
                }
                std::scoped_lock lock{mutex};
                views_of.erase(job.first);
            } else {
                pic->rgba = Autosave::Fit(icon->rgba, icon->w, icon->h, Autosave::kThumbW,
                                          Autosave::kThumbH);
            }
            if (!pic->rgba.empty()) {
                pic->w = Autosave::kThumbW;
                pic->h = Autosave::kThumbH;
                picture = std::move(pic);
            }
        }
        if (!picture) {
            VR_LOG_WARNING("autosave: no picture from %s (%zu bytes)", job.first.c_str(),
                           bytes.size());
        } else {
            VR_LOG_INFO("autosave: the card's picture of %s", job.first.c_str());
        }
        {
            std::scoped_lock lock{mutex};
            made[job.first] = {job.second, std::move(picture)};
        }
        fresh = true;
    }
}

} // namespace PSXR::VR
