// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-controls: the Load State card's pictures of the autosaves (Azahar's
// FramePushAutosaves makes them with QImage). The game's PNG beside each autosave is read and made
// 200 x 120 on a thread of its own, never on the XR thread: a PS2 picture at 4x is 2560 x 1792.

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "frame_xr/menu/tab_menu.h"

namespace PSXR::VR {

class AutosaveThumbs {
public:
    using Picture = std::shared_ptr<const FrameXr::Menu::AutosavePicture>;
    AutosaveThumbs();
    ~AutosaveThumbs();
    AutosaveThumbs(const AutosaveThumbs&) = delete;
    AutosaveThumbs& operator=(const AutosaveThumbs&) = delete;

    /// The picture of `png` as the file is now, or null: then it is read, and a later call has it
    /// (TakeNew says when).
    Picture Get(const std::string& png);
    /// `png` (being written) holds `views` pictures side by side: its card picture is the left
    /// one's, and the file becomes that card picture once read (so it stays one picture).
    void Views(const std::string& png, int views);
    /// A picture was made since the last call.
    bool TakeNew() {
        return fresh.exchange(false);
    }

private:
    void Run();

    struct Made {
        int64_t time = 0; ///< the file's time it was made from
        Picture picture;  ///< null: the file isn't a PNG this reader takes
    };
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::pair<std::string, int64_t>> queue;
    std::map<std::string, Made> made;
    std::map<std::string, int> views_of; ///< Views()' files not read yet
    bool quit = false;
    std::atomic<bool> fresh{false};
    std::thread worker; ///< last: it ends before the rest goes
};

} // namespace PSXR::VR
