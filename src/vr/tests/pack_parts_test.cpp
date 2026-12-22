// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// A texture pack's parts (vr/mods/pack_parts.h) and the list the cores read (PsxrTextureParts.h): the names,
// an untouched pack loads as before, parts off, their order, an update's changes.

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "pcsx2/GS/Renderers/HW/PsxrTextureParts.h"
#include "vr/mods/pack_parts.h"

namespace fs = std::filesystem;
namespace PP = PSXR::VR::Mods::PackParts;
namespace P = CustomTex::Parts;

namespace {

const std::string kShared = "b7d9d3f1a2c4e6f8-0011223344556677-00005a14.png";

struct TempPack {
    fs::path dir;
    explicit TempPack(const char* name)
        : dir(fs::temp_directory_path() / ("psxr-parts-" + std::to_string(getpid()) + "-" + name)) {
        fs::remove_all(dir);
    }
    ~TempPack() {
        fs::remove_all(dir);
    }
    void Add(const std::string& path) {
        fs::create_directories((dir / path).parent_path());
        std::ofstream(dir / path) << "x";
    }
    /// The pack's files as a core lists them: by path, then through its list.
    std::vector<std::string> Loaded() const {
        std::vector<std::string> files;
        for (const auto& e : fs::recursive_directory_iterator(dir)) {
            if (e.is_regular_file() && PP::IsTexture(e.path().filename().string())) {
                files.push_back(e.path().string());
            }
        }
        std::sort(files.begin(), files.end(), PsxrTextureParts::InWindowsOrder);
        const std::string root = dir.string();
        PsxrTextureParts::List::Read(root).Apply(root, files,
                                                 [](const std::string& f) { return std::string_view(f); });
        for (std::string& f : files) {
            f = fs::path(f).lexically_relative(dir).generic_string();
        }
        return files;
    }
};

} // namespace

TEST_CASE("texture names of PCSX2 and DuckStation", "[parts]") {
    CHECK(PP::IsTexture(kShared));
    CHECK(PP::IsTexture("B7D9D3F1A2C4E6F8-00005a14.DDS"));
    CHECK(PP::IsTexture("vram-write-0123456789abcdef0123456789abcdef.png"));
    CHECK_FALSE(PP::IsTexture("vram-write-0123.png"));
    CHECK_FALSE(PP::IsTexture("b7d9d3f1a2c4e6f8-0011223344556677-00005a14-mip1.png"));
    CHECK_FALSE(PP::IsTexture("read-me.png"));
    CHECK_FALSE(PP::IsTexture("preview.png"));
    CHECK(PP::NameHash("b7d9d3f1a2c4e6f8-00005a14.png") == PP::NameHash("B7D9D3F1A2C4E6F8-00005A14.ktx"));
    CHECK(PP::NameHash("b7d9d3f1a2c4e6f8-00005a14.png") != PP::NameHash("b7d9d3f1a2c4e6f8-00005a13.png"));
    CHECK(PP::NameHash("read-me.png") == 0);
}

TEST_CASE("an untouched pack has no list and shows the order it loads in", "[parts]") {
    TempPack t("untouched");
    // Main last is Azahar's rule; PCSX2 reads folders by name
    for (const char* f : {"UI", "Main", "Characters"}) {
        t.Add("replacements/" + std::string(f) + "/" + kShared);
    }
    const auto before = t.Loaded();
    const PP::Pack r = PP::Read(t.dir.string(), {}, false, false);
    REQUIRE(r.layout.groups.size() == 3);
    CHECK(r.layout.groups[0].name == "Characters");
    CHECK(r.layout.groups[1].name == "Main");
    CHECK(r.layout.groups[2].name == "UI");
    CHECK(P::AnyConflicts(r.layout));
    PP::SyncList(t.dir.string(), r.layout, r.state);
    CHECK_FALSE(fs::exists(t.dir / PsxrTextureParts::kFile));
    CHECK(t.Loaded() == before);
    CHECK(before.front() == "replacements/Characters/" + kShared);
}

TEST_CASE("parts off and moved", "[parts]") {
    TempPack t("choices");
    t.Add("replacements/A/" + kShared);
    t.Add("replacements/B/One/" + kShared);
    t.Add("replacements/B/Two/1111222233334444-00005a14.png");
    t.Add("replacements/C/" + kShared);
    t.Add("replacements/" + kShared);
    const std::string dir = t.dir.string();
    PP::Pack r = PP::Read(dir, {}, false, false);
    REQUIRE(r.layout.PartCount() == 4);
    // Every part on, chosen: the parts' files as before, the loose one last
    P::SetPart(r.state, r.layout, "A", false);
    REQUIRE(PP::Write(dir, r.layout, r.state));
    CHECK(t.Loaded() == std::vector<std::string>{
                            "replacements/B/One/" + kShared, "replacements/B/Two/1111222233334444-00005a14.png",
                            "replacements/C/" + kShared, "replacements/" + kShared});
    // C over B, and one part of B's off
    P::Move(r.state, r.layout, "C", -1);
    P::SetPart(r.state, r.layout, "B/One", false);
    REQUIRE(PP::Write(dir, r.layout, r.state));
    CHECK(t.Loaded() == std::vector<std::string>{"replacements/C/" + kShared,
                                                 "replacements/B/Two/1111222233334444-00005a14.png",
                                                 "replacements/" + kShared});
    // Read again as a start does: the same choices, the list left alone
    const PP::Pack again = PP::Read(dir, {}, false, false);
    CHECK(again.state == r.state);
    CHECK(P::PartsOnText(again.layout, again.state) == "2 of 4 Parts");
    // A folder an update added is on, after the ones chosen
    t.Add("replacements/D/5555666677778888-00005a14.png");
    const PP::Pack updated = PP::Read(dir, {}, false, false);
    PP::SyncList(dir, updated.layout, updated.state);
    const auto files = t.Loaded();
    CHECK(files.size() == 4);
    CHECK(files[2] == "replacements/D/5555666677778888-00005a14.png");
}

TEST_CASE("a damaged list is no list", "[parts]") {
    TempPack t("damaged");
    t.Add("replacements/A/" + kShared);
    std::ofstream(t.dir / PsxrTextureParts::kFile) << "-replacements/A\n";
    CHECK(PsxrTextureParts::List::Read(t.dir.string()).Empty());
    CHECK(t.Loaded().size() == 1);
}
