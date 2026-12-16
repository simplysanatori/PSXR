// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-visuals: Show Controllers' converter and reader (src/vr_shared core/
// frame_controller_models and frame_xr/vis/model_file, Azahar VR's) on a controller made up here:
// a SteamVR-style render model folder per hand (its .json, a body and a trigger as .obj, a
// colour image) written to a temporary folder. No file of Valve's, Oculus' or HTC's is read.
// Then the app's side (vr/vis/controller_files.h): lodepng reading a real PNG written here, and
// the first use's conversion from a made-up SteamVR folder (PSXR_STEAMVR) into a data folder.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <array>

#include <lodepng.h>

#include "core/frame_controller_models.h"
#include "frame_xr/vis/model_file.h"
#include "vr/vis/controller_files.h"

namespace fs = std::filesystem;

namespace {

int failures = 0;

void SetEnv(const char* name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    if (value.empty()) {
        unsetenv(name);
    } else {
        setenv(name, value.c_str(), 1);
    }
#endif
}

void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    failures += ok ? 0 : 1;
}

// A box from `lo` to `hi`, its faces with normals and texture places, as an .obj.
void WriteBox(const fs::path& path, float lo, float hi, float z0, float z1) {
    std::ofstream f(path);
    const float x[2] = {lo, hi}, y[2] = {lo, hi}, z[2] = {z0, z1};
    for (int i = 0; i < 8; i++) {
        f << "v " << x[i & 1] << " " << y[(i >> 1) & 1] << " " << z[(i >> 2) & 1] << "\n";
    }
    f << "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n";
    f << "vn -1 0 0\nvn 1 0 0\nvn 0 -1 0\nvn 0 1 0\nvn 0 0 -1\nvn 0 0 1\n";
    // Each face: four corners (1-based), its normal.
    const int faces[6][5] = {{1, 3, 7, 5, 1}, {2, 6, 8, 4, 2}, {1, 5, 6, 2, 3},
                             {3, 4, 8, 7, 4}, {1, 2, 4, 3, 5}, {5, 7, 8, 6, 6}};
    for (const auto& q : faces) {
        f << "f";
        for (int k = 0; k < 4; k++) {
            f << " " << q[k] << "/" << (k + 1) << "/" << q[4];
        }
        f << "\n";
    }
}

void WriteHand(const fs::path& root, const std::string& hand) {
    const std::string name = "frame_controller_" + hand;
    const fs::path dir = root / name;
    fs::create_directories(dir);
    WriteBox(dir / "body.obj", -0.02f, 0.02f, -0.06f, 0.06f);
    WriteBox(dir / "trigger.obj", -0.005f, 0.005f, -0.07f, -0.06f);
    std::ofstream(dir / (name + "_color.png")) << "made up: the test's loader draws it";
    std::ofstream(dir / (name + ".json")) << R"({
  "thumbnail": "none",
  "components": {
    "openxr_aim": {"component_local": {"origin": [0.0, 0.01, 0.0], "rotate_xyz": [0.0, 0.0, 0.0]}},
    "body": {"filename": "body.obj"},
    "trigger": {
      "filename": "trigger.obj",
      "motion": {"type": "translate", "component_path": "/input/trigger",
                 "axis": [0.0, 0.0, 1.0], "value_mapping": [0.0, 0.01]}
    },
    "hidden": {"filename": "missing.obj", "visibility": {"default": false}}
  }
})";
}

} // namespace

int main() {
    const fs::path root = fs::temp_directory_path() /
                          ("psxr-controller-models-" + std::to_string(std::rand()) + "-" +
                           std::to_string(static_cast<long>(std::time(nullptr))));
    WriteHand(root / "rendermodels", "left");
    WriteHand(root / "rendermodels", "right");

    // The image loader the app passes; here a 64 x 64 checker for the colour image only.
    int loads = 0;
    const FrameControllerModels::ImageLoader load = [&loads](const std::string& path,
                                                             FrameControllerModels::Image* out) {
        if (path.find("_color.png") == std::string::npos) {
            return false;
        }
        loads++;
        out->width = out->height = 64;
        out->rgb.resize(64 * 64 * 3);
        for (int i = 0; i < 64 * 64; i++) {
            const unsigned char v = ((i % 64) / 8 + (i / 64) / 8) % 2 ? 230 : 40;
            out->rgb[i * 3] = out->rgb[i * 3 + 1] = out->rgb[i * 3 + 2] = v;
        }
        return true;
    };

    FrameControllerModels::Model model;
    std::string error;
    const bool converted = FrameControllerModels::Convert("left", (root / "rendermodels").string(), 0,
                                                          load, &model, &error);
    Check(converted, ("converts a made-up left controller " + error).c_str());
    Check(model.components == 2, "two components (the hidden one left out)");
    Check(model.triangles == 24, "12 triangles a box");
    Check(model.tex_w == 64 && model.tex_h == 64, "the colour image at its own size (texture 0)");
    Check(loads >= 1, "the colour image asked of the loader");

    // Run: both hands into a folder, as an install or the first VR start makes them.
    const fs::path out = root / "frame-models";
    const int code = FrameControllerModels::Run({out.string(), (root / "rendermodels").string()}, load);
    Check(code == 0, "Run writes both hands");
    FrameXr::Vis::ModelFile left;
    const bool read = FrameXr::Vis::LoadModelFile((out / "frame_controller_left.model").string(), left, error);
    Check(read, ("the reader takes the converter's file " + error).c_str());
    Check(left.components.size() == 2 && left.indices.size() == 72, "its two parts, 72 indices");
    bool trigger = false;
    for (const auto& c : left.components) {
        trigger |= c.name == "trigger" && c.path == "/input/trigger";
    }
    Check(trigger, "the trigger keeps its input path");
    // The aim space: the grip origin (0, 0.01, 0) is the model's origin.
    float min_y = 1e9f, max_y = -1e9f;
    for (std::size_t i = 0; i + 2 < left.vertices.size(); i += FrameXr::Vis::kModelVertexFloats) {
        min_y = std::min(min_y, left.vertices[i + 1]);
        max_y = std::max(max_y, left.vertices[i + 1]);
    }
    Check(std::fabs(min_y + 0.03f) < 1e-4f && std::fabs(max_y - 0.01f) < 1e-4f, "moved into the aim space");

    // No textures (kNoTextures): one white texel, as the controls drawings' cache holds.
    FrameControllerModels::Model bare;
    Check(FrameControllerModels::Convert("right", (root / "rendermodels").string(),
                                         FrameControllerModels::kNoTextures, load, &bare, &error) &&
              bare.tex_w == 1 && bare.tex_h == 1,
          "without textures: one texel");

    // A damaged description and a missing folder: refused with a reason.
    std::ofstream(root / "rendermodels" / "frame_controller_left" / "frame_controller_left.json") << "{ \"components\": [";
    Check(!FrameControllerModels::Convert("left", (root / "rendermodels").string(), 0, load, &model, &error) &&
              !error.empty(),
          "a damaged .json refused");
    Check(!FrameControllerModels::Convert("left", (root / "nowhere").string(), 0, load, &model, &error),
          "no SteamVR folder refused");

    // The app's loader: lodepng on a real PNG (RGBA written, RGB read, rows from the top).
    {
        const fs::path png = root / "check.png";
        std::vector<unsigned char> rgba(4 * 3 * 2);
        for (int i = 0; i < 6; i++) {
            rgba[i * 4] = static_cast<unsigned char>(i * 40);
            rgba[i * 4 + 1] = static_cast<unsigned char>(255 - i * 40);
            rgba[i * 4 + 2] = 7;
            rgba[i * 4 + 3] = 128;
        }
        Check(lodepng::encode(png.string(), rgba, 3, 2) == 0, "a 3 x 2 PNG written");
        FrameControllerModels::Image img;
        const bool ok = PSXR::VR::Vis::LoadPngRgb(png.string(), &img);
        Check(ok && img.width == 3 && img.height == 2 && img.rgb.size() == 18 && img.rgb[3] == 40 &&
                  img.rgb[4] == 215 && img.rgb[5] == 7 && img.rgb[15] == 200,
              "lodepng reads it as tight RGB rows from the top");
        Check(!PSXR::VR::Vis::LoadPngRgb((root / "nothing.png").string(), &img), "no file: false");
    }

    // First use: a made-up SteamVR install (PSXR_STEAMVR) with both hands, real PNGs this time.
    {
        std::error_code ec;
        const fs::path steamvr = root / "steamvr";
        const fs::path rm = steamvr / "drivers" / "frame_controller" / "resources" / "rendermodels";
        WriteHand(rm, "left");
        WriteHand(rm, "right");
        std::vector<unsigned char> grey(16 * 16 * 4, 90);
        for (const char* hand : {"left", "right"}) {
            const std::string name = std::string{"frame_controller_"} + hand;
            lodepng::encode((rm / name / (name + "_color.png")).string(), grey, 16, 16);
        }
        SetEnv("PSXR_STEAMVR", steamvr.string());
        const auto sources = PSXR::VR::Vis::FrameControllerSources();
        Check(!sources.empty() && sources.front() == rm.string(), "PSXR_STEAMVR's models found first");
        const std::string data = (root / "data" / "frame-models").string();
        std::string why;
        Check(PSXR::VR::Vis::EnsureControllerModels(data, &why), ("converted on first use " + why).c_str());
        std::array<FrameXr::Vis::ModelFile, 2> files;
        Check(PSXR::VR::Vis::ReadControllerModels(data, files, why) && files[0].tex_width == 1024 &&
                  files[0].colour.size() == 1024u * 1024u * 4u && files[1].components.size() == 2,
              ("both hands read back (the textures at the converter's 1024) " + why).c_str());
        const auto stamp = fs::last_write_time(fs::path(data) / "frame_controller_left.model", ec);
        Check(PSXR::VR::Vis::EnsureControllerModels(data, &why) &&
                  fs::last_write_time(fs::path(data) / "frame_controller_left.model", ec) == stamp,
              "already there: not made again");
        // No SteamVR with the models: false with the reason, nothing written.
        SetEnv("PSXR_STEAMVR", (root / "nowhere").string());
        const std::string empty = (root / "data2").string();
        Check(PSXR::VR::Vis::FrameControllerSources().empty() &&
                  !PSXR::VR::Vis::EnsureControllerModels(empty, &why) && !why.empty() &&
                  !fs::exists(fs::path(empty) / "frame_controller_left.model"),
              "no SteamVR with the models: refused with the reason, nothing written");
        SetEnv("PSXR_STEAMVR", "");
    }

    std::error_code ec2;
    fs::remove_all(root, ec2);
    std::printf("%s\n", failures == 0 ? "controller models: all passed" : "controller models: FAILED");
    return failures == 0 ? 0 : 1;
}
