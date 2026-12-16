// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-visuals: Show Controllers' converter and reader (src/vr_shared core/
// frame_controller_models and frame_xr/vis/model_file, Azahar VR's) on a controller made up here:
// a SteamVR-style render model folder per hand (its .json, a body and a trigger as .obj, a
// colour image) written to a temporary folder. No file of Valve's, Oculus' or HTC's is read.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/frame_controller_models.h"
#include "frame_xr/vis/model_file.h"

namespace fs = std::filesystem;

namespace {

int failures = 0;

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

    std::error_code ec;
    fs::remove_all(root, ec);
    std::printf("%s\n", failures == 0 ? "controller models: all passed" : "controller models: FAILED");
    return failures == 0 ? 0 : 1;
}
