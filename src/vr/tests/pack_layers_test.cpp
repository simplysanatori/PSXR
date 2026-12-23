// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Enabled Textures (vr/mods/pack_layers.h): several packs of a game on, their order, what the cores read
// (PsxrTextureParts.h Packs), a game with one pack from before, and PPSSPP's packs (textures.ini).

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
#include "vr/mods/pack_layers.h"
#include "vr/mods/pack_parts.h"

namespace fs = std::filesystem;
namespace PL = PSXR::VR::Mods::PackLayers;
namespace PP = PSXR::VR::Mods::PackParts;
namespace Tex = PSXR::VR::Mods::Tex;
namespace P = CustomTex::Parts;

namespace {

const std::string kBoth = "b7d9d3f1a2c4e6f8-0011223344556677-00005a14.png";
const std::string kA = "aaaaaaaaaaaaaaaa-00005a14.png";
const std::string kB = "bbbbbbbbbbbbbbbb-00005a14.png";

struct Game {
    fs::path root;
    Tex::Place place;
    Game(const char* name, const char* folder)
        : root(fs::temp_directory_path() / ("psxr-layers-" + std::to_string(getpid()) + "-" + name)) {
        fs::remove_all(root);
        fs::create_directories(root);
        root = fs::canonical(root);
        place.textures_root = root.string();
        place.folder = folder;
        PL::Forget();
    }
    ~Game() { fs::remove_all(root); }
    std::string Id(const std::string& pack) const { return (fs::path(place.Library()) / pack).generic_string(); }
    void Add(const std::string& path, const std::string& text = "x") const {
        const fs::path p = fs::path(place.Library()) / path;
        fs::create_directories(p.parent_path());
        std::ofstream(p) << text;
    }
    void Turn(const std::string& pack, bool on) const {
        PL::L::Game g = PL::Load(place);
        g.SetOn(Id(pack), on);
        REQUIRE(PL::Save(place, g).ok);
    }
    /// The packs on, top first, by their folders' names.
    std::vector<std::string> On() const {
        std::vector<std::string> out;
        for (const std::string& p : PL::L::Packs(PL::Load(place).list)) {
            out.push_back(fs::path(p).filename().string());
        }
        return out;
    }
    std::string Link() const { return fs::canonical(place.Load()).filename().string(); }
    /// What PCSX2 and DuckStation read, "<pack>/<path>", the first file for a texture first.
    std::vector<std::string> Loaded() const {
        const auto packs = PsxrTextureParts::Packs::Read(place.Load());
        std::vector<std::string> files = packs.Files<std::string>(
            [](const std::string& dir) {
                std::vector<std::string> f;
                for (const auto& e : fs::recursive_directory_iterator(dir + "/replacements")) {
                    if (e.is_regular_file()) {
                        f.push_back(e.path().generic_string());
                    }
                }
                return f;
            },
            [](const std::string& f) { return std::string_view(f); });
        for (std::string& f : files) {
            f = fs::path(f).lexically_relative(place.Library()).generic_string();
        }
        return files;
    }
    bool CoreList() const { return fs::exists(fs::path(place.Library()) / PsxrTextureParts::kPacksFile); }
};

using Strings = std::vector<std::string>;

} // namespace

TEST_CASE("one pack on from before stays on, another goes on top of it", "[layers]") {
    Game g("before", "SLUS-20554");
    g.Add("Red/replacements/" + kBoth);
    g.Add("Red/replacements/" + kA);
    g.Add("Blue/replacements/" + kBoth);
    g.Add("Blue/replacements/" + kB);
    Tex::Pack red;
    red.path = g.Id("Red");
    REQUIRE(Tex::Activate(g.place, red).ok); // as PSXR did it with one pack a game
    CHECK(g.On() == Strings{"Red"});
    CHECK(PsxrTextureParts::Packs::Read(g.place.Load()).Empty());

    g.Turn("Blue", true);
    CHECK(g.On() == Strings{"Blue", "Red"});
    CHECK(g.Link() == "Blue");
    CHECK(g.Loaded() == Strings{"Blue/replacements/" + kBoth, "Blue/replacements/" + kB,
                                "Red/replacements/" + kA, "Red/replacements/" + kBoth});
    const auto rows = PL::Load(g.place).Rows();
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].detail == "2 Textures · Replaces 1 Texture From Red");
    CHECK(rows[1].detail == "2 Textures");

    // Red up: it wins the texture both have, and the link follows
    PL::L::Game l = PL::Load(g.place);
    REQUIRE(l.Move(1, -1));
    REQUIRE(PL::Save(g.place, l).ok);
    CHECK(g.On() == Strings{"Red", "Blue"});
    CHECK(g.Link() == "Red");
    CHECK(g.Loaded().front() == "Red/replacements/" + kA);
    PL::Forget(); // a restart
    CHECK(g.On() == Strings{"Red", "Blue"});
    const auto packs = PL::ListPacks(g.place, {});
    CHECK(std::count_if(packs.begin(), packs.end(), [](const Tex::Pack& p) { return p.active; }) == 2);

    // The crash guard's: one off, the other stays; then no list for the core
    REQUIRE(PL::TurnOff(g.place, g.Id("Red")).ok);
    CHECK(g.On() == Strings{"Blue"});
    CHECK(g.Link() == "Blue");
    CHECK_FALSE(g.CoreList());
    g.Turn("Blue", false);
    CHECK(g.On().empty());
    CHECK_FALSE(fs::exists(fs::symlink_status(g.place.Load())));
}

TEST_CASE("the parts of two packs interleave, and follow their packs", "[layers]") {
    Game g("parts", "SLUS-20554");
    g.Add("Red/replacements/Faces/" + kBoth);
    g.Add("Red/replacements/UI/" + kA);
    g.Add("Blue/replacements/" + kBoth);
    g.Turn("Blue", true);
    g.Turn("Red", true); // two parts: two rows
    PL::L::Game l = PL::Load(g.place);
    REQUIRE(l.list.entries.size() == 3);
    CHECK(l.Rows()[0].name == "Faces");
    REQUIRE(l.Move(2, -1)); // Blue between Red's two
    REQUIRE(l.Move(0, 1));  // and over Faces
    REQUIRE(PL::Save(g.place, l).ok);
    CHECK(g.Link() == "Blue");
    CHECK(g.Loaded() == Strings{"Blue/replacements/" + kBoth, "Red/replacements/Faces/" + kBoth,
                                "Red/replacements/UI/" + kA});
    // A part off in the list is off in the pack, and in the core's lists
    l = PL::Load(g.place);
    REQUIRE(l.Toggle(1));
    REQUIRE(PL::Save(g.place, l).ok);
    CHECK(P::ReadState(g.Id("Red")).off.count("Faces") == 1);
    CHECK(fs::exists(fs::path(g.Id("Red")) / PsxrTextureParts::kFile));
    CHECK(g.Loaded() == Strings{"Blue/replacements/" + kBoth, "Red/replacements/UI/" + kA});
    // The link moved by something else: that pack alone, and the core doesn't use the list
    fs::remove(g.place.Load());
    fs::create_directories(g.root / "Elsewhere/replacements");
    std::ofstream(g.root / "Elsewhere/replacements" / kA) << "x";
    fs::create_directory_symlink(g.root / "Elsewhere", g.place.Load());
    CHECK(g.On() == Strings{"Elsewhere"});
    CHECK(PsxrTextureParts::Packs::Read(g.place.Load()).Empty());
}

TEST_CASE("the player's own folder joins the library and stays on", "[layers]") {
    Game g("real", "SLUS-20554");
    g.Add("Red/replacements/" + kA);
    fs::create_directories(fs::path(g.place.Load()) / "replacements");
    std::ofstream(fs::path(g.place.Load()) / "replacements" / kBoth) << "x";
    CHECK(g.On() == Strings{"SLUS-20554"});
    g.Turn("Red", true);
    CHECK(g.On() == Strings{"Red", "Original"});
    CHECK(g.Loaded() == Strings{"Red/replacements/" + kA, "Original/replacements/" + kBoth});
}

TEST_CASE("PPSSPP: the parts are the folders of the files textures.ini names", "[layers]") {
    Game g("psp", "ULUS10336");
    g.Add("Red/textures.ini", "[options]\nhash = quick\n[games]\nULUS10336 = us.ini\nULES00000 = eu.ini\n[hashes]\n"
                              "; 09000000000000000000000f = Faces/a.png\n"
                              "090000000000000100000001 = Faces/A.png # Cecil\n"
                              "090000000000000200000002 = \"faces\\B #2.png\"\n"
                              "090000000000000200000002_1 = Faces/b #2.png\n"
                              "090000000000000300000003 = UI/gone.png\n"
                              "090000000000000400000004 =\n"
                              "090000000000000500000005 = ../UI/c.png\n"
                              "[filtering]\n090000000000000600000006 = nearest\n");
    g.Add("Red/us.ini", "[hashes]\n090000000000000300000003 = UI/c.png\n");
    g.Add("Red/eu.ini", "[hashes]\n090000000000000700000007 = UI/c.png\n");
    for (const char* f : {"Red/Faces/a.png", "Red/Faces/b #2.png", "Red/UI/c.png", "Red/UI/unused.png"}) {
        g.Add(f);
    }
    // Files named after their textures, without a line in textures.ini
    g.Add("Blue/textures.ini", "[options]\nhash = quick\n[hashes]\n");
    g.Add("Blue/090000000000000300000003.png");
    g.Add("Blue/090000000000000300000003_1.png");
    const std::string red = g.Id("Red");
    const auto files = PP::Files(red);
    REQUIRE(files.size() == 3);
    CHECK(files[0].path == "Faces/psp-090000000000000100000001.png");
    CHECK(files[1].path == "Faces/psp-090000000000000200000002.png");
    CHECK(files[2].path == "UI/psp-090000000000000300000003.png");
    PP::Pack r = PP::Read(red, {}, false, false);
    REQUIRE(r.layout.PartCount() == 2);
    CHECK_FALSE(fs::exists(fs::path(red) / PsxrTextureParts::kFile));
    P::SetPart(r.state, r.layout, "UI", false);
    REQUIRE(PP::Write(red, r.layout, r.state));
    auto list = PsxrTextureParts::List::Read(red);
    list.IgnoreCase();
    CHECK(list.Rank("faces/A.png").has_value());
    CHECK_FALSE(list.Rank("ui/C.png").has_value());

    P::SetPart(r.state, r.layout, "UI", true);
    REQUIRE(PP::Write(red, r.layout, r.state));
    g.Turn("Blue", true);
    g.Turn("Red", true);
    const auto packs = PsxrTextureParts::Packs::Read(g.place.Load());
    REQUIRE(packs.All().size() == 2);
    CHECK(packs.All()[0].dir == red);
    CHECK(*packs.All()[0].parts.Rank("UI/c.png") < *packs.All()[1].parts.Rank("c.png"));
    CHECK(PL::Load(g.place).Rows()[1].detail == "Red · Replaces 1 Texture From Blue");
}
