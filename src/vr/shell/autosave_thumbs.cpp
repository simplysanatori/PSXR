// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/shell/autosave_thumbs.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <utility>

#include "vr/covers/cover_png.h"
#include "vr/log.h"
#include "vr/shell/autosave.h"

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

AutosaveThumbs::Picture AutosaveThumbs::Get(const std::string& png) {
    const int64_t time = Autosave::FileTime(png);
    std::scoped_lock lock{mutex};
    const auto it = made.find(png);
    if (it != made.end() && it->second.time == time) {
        return it->second.picture;
    }
    const bool queued = std::any_of(queue.begin(), queue.end(), [&](const auto& q) {
        return q.first == png && q.second == time;
    });
    if (!queued && time != 0) {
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
            cv.wait(lock, [this] { return quit || !queue.empty(); });
            if (quit) {
                return;
            }
            job = std::move(queue.front());
            queue.pop_front();
        }
        std::ifstream file(job.first, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        Picture picture;
        if (const auto icon = Covers::DecodePng(bytes)) {
            auto pic = std::make_shared<FrameXr::Menu::AutosavePicture>();
            pic->rgba = Autosave::Fit(icon->rgba, icon->w, icon->h, Autosave::kThumbW,
                                      Autosave::kThumbH);
            if (!pic->rgba.empty()) {
                pic->w = Autosave::kThumbW;
                pic->h = Autosave::kThumbH;
                picture = std::move(pic);
            }
        }
        if (!picture) {
            VR_LOG_WARNING("autosave: no picture from %s (%zu bytes)", job.first.c_str(),
                           bytes.size());
        }
        {
            std::scoped_lock lock{mutex};
            made[job.first] = {job.second, std::move(picture)};
        }
        fresh = true;
    }
}

} // namespace PSXR::VR
