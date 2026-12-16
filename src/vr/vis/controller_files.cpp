// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/vis/controller_files.h"

#include <cstdlib>
#include <filesystem>
#include <system_error>

#include <lodepng.h>

namespace PSXR::VR::Vis {

namespace fs = std::filesystem;

namespace {

constexpr const char* kHands[2] = {"frame_controller_left.model", "frame_controller_right.model"};
constexpr const char* kSubdir = "drivers/frame_controller/resources/rendermodels";

std::string Joined(const std::string& dir, const char* name) {
    return (fs::path(dir) / name).string();
}

} // namespace

bool LoadPngRgb(const std::string& path, FrameControllerModels::Image* out) {
    std::vector<unsigned char> rgb;
    unsigned w = 0, h = 0;
    if (lodepng::decode(rgb, w, h, path, LCT_RGB, 8) != 0 || w == 0 || h == 0) {
        return false;
    }
    out->width = static_cast<int>(w);
    out->height = static_cast<int>(h);
    out->rgb.assign(rgb.begin(), rgb.end());
    return true;
}

std::vector<std::string> FrameControllerSources() {
    std::vector<std::string> out;
    std::error_code ec;
    const auto add = [&](const std::string& dir) {
        if (fs::is_directory(fs::path(dir) / "frame_controller_left", ec) &&
            fs::is_directory(fs::path(dir) / "frame_controller_right", ec)) {
            for (const std::string& o : out) {
                if (o == dir) {
                    return;
                }
            }
            out.push_back(dir);
        }
    };
    if (const char* env = std::getenv("PSXR_STEAMVR"); env && *env) {
        add((fs::path(env) / kSubdir).string()); // that one only (tests, a missing SteamVR)
        return out;
    }
    add(FrameControllerModels::kRenderModels);
    for (const std::string& r : FrameControllerModels::SteamVrRoots()) {
        add((fs::path(r) / kSubdir).string());
    }
    return out;
}

bool EnsureControllerModels(const std::string& dir, std::string* error) {
    std::error_code ec;
    if (fs::is_regular_file(Joined(dir, kHands[0]), ec) &&
        fs::is_regular_file(Joined(dir, kHands[1]), ec)) {
        return true;
    }
    const std::vector<std::string> sources = FrameControllerSources();
    if (sources.empty()) {
        *error = "no SteamVR with the Steam Frame controllers' models";
        return false;
    }
    fs::create_directories(dir, ec);
    const int code = FrameControllerModels::Run({dir, sources.front()}, LoadPngRgb);
    if (code != 0) {
        *error = "could not be made from " + sources.front() + " (" + std::to_string(code) + ")";
        return false;
    }
    return true;
}

bool ReadControllerModels(const std::string& dir, std::array<FrameXr::Vis::ModelFile, 2>& files,
                          std::string& error) {
    for (int h = 0; h < 2; h++) {
        std::string why;
        if (!FrameXr::Vis::LoadModelFile(Joined(dir, kHands[h]), files[static_cast<size_t>(h)], why)) {
            error = Joined(dir, kHands[h]) + ": " + why;
            return false;
        }
    }
    return true;
}

} // namespace PSXR::VR::Vis
