// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR next-optimize: Optimize for Frame's PSXR side (vr/mods/optimize_packs.h) and the PCSX2 form
// of Azahar's converter (vr_shared patch 0050): what PCSX2 reads of each PNG type comes out of the
// copy the same, the KTX is the form GSTextureKTX.h takes, a pair is one row, the pack page's row,
// and the library leaves a copy being made out.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <zlib.h>

#include "astcenc.h"
#include "core/custom_tex/convert.h"
#include "core/custom_tex/optimize.h"
#include "vr/mods/optimize_packs.h"
#include "vr/mods/textures.h"

namespace fs = std::filesystem;
namespace Opt = PSXR::VR::Mods::Optimize;
namespace Tex = PSXR::VR::Mods::Tex;
namespace Conv = CustomTex::Convert;
using Menu = FrameXr::Menu::OptimizeState;

namespace {

fs::path Scratch(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / ("psxr-optimize-test-" + name);
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void Put32Be(std::vector<uint8_t>& out, uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) {
        out.push_back(static_cast<uint8_t>(v >> s));
    }
}

void Chunk(std::vector<uint8_t>& png, const char* type, const std::vector<uint8_t>& data) {
    Put32Be(png, static_cast<uint32_t>(data.size()));
    std::vector<uint8_t> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    png.insert(png.end(), body.begin(), body.end());
    Put32Be(png, static_cast<uint32_t>(crc32(0, body.data(), static_cast<uInt>(body.size()))));
}

/// A PNG of `w` x `h` with colour type `type` (0 grey, 2 RGB, 3 palette, 6 RGBA) and `depth` bits,
/// its samples from `sample(x, y, channel)`; a palette PNG gets a 4-colour palette.
template <typename Sample>
void WritePng(const fs::path& path, uint32_t w, uint32_t h, int type, int depth, Sample sample) {
    const int channels = type == 2 ? 3 : type == 6 ? 4 : 1;
    std::vector<uint8_t> raw;
    for (uint32_t y = 0; y < h; y++) {
        raw.push_back(0); // filter: none
        for (uint32_t x = 0; x < w; x++) {
            for (int c = 0; c < channels; c++) {
                const unsigned v = sample(x, y, c);
                if (depth == 16) {
                    raw.push_back(static_cast<uint8_t>(v));
                }
                raw.push_back(static_cast<uint8_t>(v));
            }
        }
    }
    uLongf size = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> z(size);
    compress(z.data(), &size, raw.data(), static_cast<uLong>(raw.size()));
    z.resize(size);
    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<uint8_t> ihdr;
    Put32Be(ihdr, w);
    Put32Be(ihdr, h);
    ihdr.insert(ihdr.end(), {static_cast<uint8_t>(depth), static_cast<uint8_t>(type), 0, 0, 0});
    Chunk(png, "IHDR", ihdr);
    if (type == 3) {
        Chunk(png, "PLTE", {255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255});
    }
    Chunk(png, "IDAT", z);
    Chunk(png, "IEND", {});
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(png.data()),
                                                static_cast<std::streamsize>(png.size()));
}

std::vector<uint8_t> ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

uint32_t Le32(const std::vector<uint8_t>& d, size_t at) {
    return d[at] | (d[at + 1] << 8) | (d[at + 2] << 16) | (static_cast<uint32_t>(d[at + 3]) << 24);
}

struct Ktx {
    uint32_t internal_format = 0, width = 0, height = 0, levels = 0;
    std::string key_value;
    std::vector<uint8_t> level0;
};

Ktx ParseKtx(const std::vector<uint8_t>& d) {
    Ktx k;
    static const uint8_t kId[12] = {0xAB, 'K', 'T', 'X', ' ', '1', '1', 0xBB, '\r', '\n', 0x1A, '\n'};
    REQUIRE(d.size() > 64);
    REQUIRE(std::memcmp(d.data(), kId, 12) == 0);
    k.internal_format = Le32(d, 28);
    k.width = Le32(d, 36);
    k.height = Le32(d, 40);
    k.levels = Le32(d, 56);
    const uint32_t kv = Le32(d, 60);
    k.key_value.assign(reinterpret_cast<const char*>(d.data()) + 64, kv);
    const uint32_t size0 = Le32(d, 64 + kv);
    k.level0.assign(d.begin() + 68 + kv, d.begin() + 68 + kv + size0);
    return k;
}

/// The level's texels as astcenc decodes them (RGBA8).
std::vector<uint8_t> Decode(const Ktx& k) {
    astcenc_config config{};
    REQUIRE(astcenc_config_init(ASTCENC_PRF_LDR, 4, 4, 1, ASTCENC_PRE_FASTEST,
                                ASTCENC_FLG_DECOMPRESS_ONLY, &config) == ASTCENC_SUCCESS);
    astcenc_context* ctx = nullptr;
    REQUIRE(astcenc_context_alloc(&config, 1, &ctx, nullptr) == ASTCENC_SUCCESS);
    std::vector<uint8_t> out(static_cast<size_t>(k.width) * k.height * 4);
    void* slices[1] = {out.data()};
    astcenc_image image{k.width, k.height, 1, ASTCENC_TYPE_U8, slices};
    const astcenc_swizzle swz{ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A};
    CHECK(astcenc_decompress_image(ctx, k.level0.data(), k.level0.size(), &image, &swz, 0) ==
          ASTCENC_SUCCESS);
    astcenc_context_free(ctx);
    return out;
}

int Diff(int a, int b) {
    return a > b ? a - b : b - a;
}

} // namespace

TEST_CASE("PCSX2's form: each PNG type comes out of the copy as PCSX2 reads it", "[optimize]") {
    const fs::path pack = Scratch("form") / "SLUS-00000 Pack";
    const fs::path rep = pack / "replacements";
    fs::create_directories(rep);
    // 64 x 32: the top half red, the bottom half blue, so a flip shows
    const auto rgb = [](uint32_t, uint32_t y, int c) -> unsigned {
        return y < 16 ? (c == 0 ? 220 : 10) : (c == 2 ? 220 : 10);
    };
    WritePng(rep / "aaaa-rgb.png", 64, 32, 2, 8, rgb);
    WritePng(rep / "bbbb-rgba.png", 64, 32, 6, 8, [&](uint32_t x, uint32_t y, int c) -> unsigned {
        return c == 3 ? (x < 32 ? 0x40 : 0x80) : rgb(x, y, c);
    });
    WritePng(rep / "cccc-grey.png", 16, 16, 0, 8, [](uint32_t x, uint32_t, int) -> unsigned { return x * 16; });
    WritePng(rep / "dddd-palette.png", 16, 16, 3, 8, [](uint32_t x, uint32_t, int) -> unsigned { return x % 4; });
    WritePng(rep / "eeee-rgba16.png", 16, 16, 6, 16, [](uint32_t, uint32_t, int) -> unsigned { return 200; });
    WritePng(rep / "ffff-big.png", 1024, 512, 6, 8, rgb);
    std::ofstream(rep / "gggg.dds") << "already compressed";

    Conv::Request request = Opt::Pcsx2Request(pack.string());
    request.jobs = 2;
    const Conv::Result result = Conv::Converter(request).Run();
    REQUIRE(result.code == Conv::kOk);
    const fs::path copy = fs::path(pack.string() + "-astc4x4");
    CHECK(result.output == copy.string());
    CHECK(fs::is_regular_file(copy / Tex::kOptimizedMarker));
    CHECK(result.kept_as_png.size() == 3); // grey, palette, 16-bit

    SECTION("an RGB PNG: alpha 0x80, as PCSX2's PNGLoader makes it; rows top first") {
        const Ktx k = ParseKtx(ReadAll(copy / "replacements/aaaa-rgb.ktx"));
        CHECK(k.internal_format == 0x93B0);
        CHECK(k.width == 64);
        CHECK(k.height == 32);
        const std::vector<uint8_t> px = Decode(k);
        CHECK(Diff(px[0], 220) <= 4);                            // top left: red
        CHECK(Diff(px[(31 * 64) * 4 + 2], 220) <= 4);            // bottom left: blue
        CHECK(Diff(px[3], 0x80) <= 2);
        CHECK(Diff(px[(31 * 64 + 63) * 4 + 3], 0x80) <= 2);
        CHECK_FALSE(fs::exists(copy / "replacements/aaaa-rgb.png"));
    }
    SECTION("an RGBA PNG: its alpha as stored") {
        const std::vector<uint8_t> px = Decode(ParseKtx(ReadAll(copy / "replacements/bbbb-rgba.ktx")));
        CHECK(Diff(px[3], 0x40) <= 2);
        CHECK(Diff(px[63 * 4 + 3], 0x80) <= 2);
    }
    SECTION("grey, palette and 16-bit PNGs are kept as PNG, byte for byte (PCSX2 reads them as before)") {
        for (const char* name : {"cccc-grey.png", "dddd-palette.png", "eeee-rgba16.png"}) {
            CHECK(fs::exists(copy / "replacements" / name));
            CHECK(ReadAll(copy / "replacements" / name) == ReadAll(rep / name));
            CHECK_FALSE(fs::exists(copy / "replacements" / (std::string(name).substr(0, 9) + ".ktx")));
        }
    }
    SECTION("GSTextureKTX.h's form: KTXorientation S=r,T=d, at most 7 levels") {
        const Ktx k = ParseKtx(ReadAll(copy / "replacements/ffff-big.ktx"));
        CHECK(k.levels == 7); // 1024x512 down to 16x8
        const std::string want("\x17\0\0\0KTXorientation\0S=r,T=d\0\0", 28);
        CHECK(k.key_value == want);
    }
    SECTION("other files are linked as they are; the original is unchanged") {
        CHECK(ReadAll(copy / "replacements/gggg.dds") == ReadAll(rep / "gggg.dds"));
        CHECK(fs::exists(rep / "aaaa-rgb.png"));
        CHECK_FALSE(fs::exists(rep / "aaaa-rgb.ktx"));
    }
    SECTION("Azahar's own form is unchanged: flipped, the full chain, no key, RGB alpha 255") {
        Conv::Request azahar;
        azahar.pack = pack.string();
        azahar.output = pack.string() + "-azahar";
        azahar.jobs = 1;
        REQUIRE(Conv::Converter(azahar).Run().code == Conv::kOk);
        const Ktx k = ParseKtx(ReadAll(fs::path(azahar.output) / "replacements/ffff-big.ktx"));
        CHECK(k.levels == 11);
        CHECK(k.key_value.empty());
        const std::vector<uint8_t> px = Decode(ParseKtx(ReadAll(fs::path(azahar.output) / "replacements/aaaa-rgb.ktx")));
        CHECK(Diff(px[2], 220) <= 4); // flipped: blue at the top
        CHECK(Diff(px[3], 255) <= 2);
        CHECK(fs::exists(fs::path(azahar.output) / "replacements/cccc-grey.ktx"));
    }
}

TEST_CASE("The library: a copy being made is left out; a complete one is a pair, one row", "[optimize]") {
    const fs::path root = Scratch("library");
    Tex::Place place;
    place.textures_root = (root / "textures").string();
    place.folder = "SLUS-21207";
    const fs::path lib = place.Library();
    fs::create_directories(lib / "HD/replacements");
    WritePng(lib / "HD/replacements/aaaa.png", 8, 8, 6, 8, [](uint32_t, uint32_t, int) -> unsigned { return 9; });
    fs::create_directories(lib / "Other/replacements");
    std::ofstream(lib / "Other/replacements/bbbb.dds") << "x";
    fs::create_directories(lib / "HD-astc4x4/replacements"); // being made: no marker yet
    std::ofstream(lib / "HD-astc4x4/replacements/aaaa.ktx") << "x";

    std::vector<Tex::Pack> packs = Tex::ListPacks(place, {});
    REQUIRE(packs.size() == 2);
    CHECK(packs[0].name == "HD");
    CHECK(packs[1].name == "Other");
    CHECK(Opt::HasPng(packs[0].path));
    CHECK_FALSE(Opt::HasPng(packs[1].path));
    CHECK(Opt::InLibrary(place, packs[0]));
    CHECK(Opt::OfferedFor("PS2"));
    CHECK_FALSE(Opt::OfferedFor("PS1"));
    CHECK_FALSE(Opt::OfferedFor("PSP"));

    // Complete: the marker names its source
    std::ofstream(lib / "HD-astc4x4" / Tex::kOptimizedMarker) << R"({"source": "../HD"})";
    packs = Tex::ListPacks(place, {});
    REQUIRE(packs.size() == 3);
    CHECK(packs[1].optimized);
    SECTION("neither on: one row for the pair, showing the copy") {
        const auto rows = Opt::PackRows(packs);
        REQUIRE(rows.size() == 2);
        CHECK(rows[0].shown == 1);
        CHECK(rows[0].other == std::optional<std::size_t>(0));
        CHECK_FALSE(rows[0].on);
        CHECK(rows[1].shown == 2);
    }
    SECTION("the original on: its row shows it, on") {
        REQUIRE(Tex::Activate(place, packs[0]).ok);
        packs = Tex::ListPacks(place, {});
        const auto rows = Opt::PackRows(packs);
        REQUIRE(rows.size() == 2);
        CHECK(rows[0].shown == 0);
        CHECK(rows[0].on);
    }
    SECTION("the copy on: its row shows it, on; the page's row says Optimized and Remove Original") {
        REQUIRE(Tex::Activate(place, packs[1]).ok);
        packs = Tex::ListPacks(place, {});
        const auto rows = Opt::PackRows(packs);
        CHECK(rows[0].shown == 1);
        CHECK(rows[0].on);
        Opt::RowInput in;
        in.page = &packs[1];
        in.packs = packs;
        in.active_link = place.Load();
        in.size_of = [](const std::string& p) { return p.ends_with("astc4x4") ? "1 MB" : "4 MB"; };
        const auto row = Opt::OptimizeRow(in);
        CHECK(row.state == Menu::Optimized);
        CHECK(row.size_text == "1 MB");
        CHECK(row.original_size == "4 MB");
        CHECK(row.can_remove);
        CHECK_FALSE(row.original_removed);
    }
}

TEST_CASE("Delete: an unfinished copy goes with its pack; a finished one stays", "[optimize]") {
    const fs::path root = Scratch("delete");
    Tex::Place place;
    place.textures_root = (root / "textures").string();
    place.folder = "SLUS-21207";
    const fs::path lib = place.Library();
    for (const char* name : {"HD", "Other"}) {
        fs::create_directories(lib / name / "replacements");
        std::ofstream(lib / name / Tex::kMarker) << R"({"id": "x", "source": "https"})";
    }
    fs::create_directories(lib / "HD-astc4x4/replacements"); // stopped: no marker
    std::ofstream(lib / "HD-astc4x4/replacements/a.ktx") << "x";
    fs::create_directories(lib / "Other-astc4x4/replacements"); // finished
    std::ofstream(lib / "Other-astc4x4" / Tex::kOptimizedMarker) << R"({"source": "../Other"})";
    std::ofstream(lib / "Other-astc4x4" / Tex::kMarker) << R"({"id": "x", "source": "https"})";
    std::vector<Tex::Pack> packs = Tex::ListPacks(place, {});
    REQUIRE(packs.size() == 3); // HD, Other, Other-astc4x4 (HD-astc4x4 hidden)
    REQUIRE(fs::path(packs[0].path).filename() == "HD");
    REQUIRE(Tex::DeletePack(place, packs[0]).ok); // HD
    CHECK_FALSE(fs::exists(lib / "HD"));
    CHECK_FALSE(fs::exists(lib / "HD-astc4x4")); // it would show as a finished pack otherwise
    packs = Tex::ListPacks(place, {});
    REQUIRE(packs.size() == 2);
    const auto other = std::find_if(packs.begin(), packs.end(), [](const Tex::Pack& p) { return !p.optimized; });
    REQUIRE(other != packs.end());
    REQUIRE(Tex::DeletePack(place, *other).ok);
    CHECK(fs::exists(lib / "Other-astc4x4")); // a pair's Delete takes both (the service: PairedWith)
}

TEST_CASE("Delete takes a pack put there by hand, and nothing outside the library", "[optimize]") {
    const fs::path root = Scratch("byhand");
    Tex::Place place;
    place.textures_root = (root / "textures").string();
    place.folder = "SLUS-21207";
    const fs::path lib = place.Library();
    fs::create_directories(lib / "Mine/replacements"); // no marker
    std::ofstream(lib / "Mine/replacements/a.png") << "x";
    fs::create_directories(root / "elsewhere/replacements");
    std::ofstream(root / "elsewhere/replacements/a.png") << "x";
    fs::create_directory_symlink(root / "elsewhere", lib / "Linked");
    std::vector<Tex::Pack> packs = Tex::ListPacks(place, {});
    REQUIRE(packs.size() == 2);
    for (const Tex::Pack& p : packs) {
        CHECK(Tex::DeletePack(place, p).ok == (fs::path(p.path).filename() == "Mine"));
    }
    CHECK_FALSE(fs::exists(lib / "Mine"));
    CHECK(fs::exists(root / "elsewhere/replacements/a.png"));
    // the player's own folder at the game's place: not ours to delete
    fs::create_directories(fs::path(place.Load()) / "replacements");
    std::ofstream(fs::path(place.Load()) / "replacements/b.png") << "x";
    for (const Tex::Pack& p : Tex::ListPacks(place, {})) {
        CHECK_FALSE(Tex::DeletePack(place, p).ok);
    }
    CHECK(fs::exists(fs::path(place.Load()) / "replacements/b.png"));
}

TEST_CASE("The catalogue: a copy is not the download; with its original gone the pack is offered again", "[optimize]") {
    const fs::path root = Scratch("catalogue");
    Tex::Place place;
    place.textures_root = (root / "textures").string();
    place.folder = "SLUS-21207";
    place.downloads = (root / "downloads").string();
    const fs::path lib = place.Library();
    fs::create_directories(lib / "HD/replacements");
    std::ofstream(lib / "HD" / Tex::kMarker) << R"({"id": "ps2-hd", "source": "https"})";
    fs::create_directories(lib / "HD-astc4x4/replacements"); // the copy: the marker linked with the DDS
    std::ofstream(lib / "HD-astc4x4" / Tex::kMarker) << R"({"id": "ps2-hd", "source": "https"})";
    std::ofstream(lib / "HD-astc4x4" / Tex::kOptimizedMarker) << R"({"source": "../HD"})";
    Tex::Catalog catalog;
    Tex::Entry e;
    e.id = "ps2-hd";
    e.console = "ps2";
    e.name = "HD";
    e.serials = {"SLUS-21207"};
    e.source.type = Tex::Source::Type::Https;
    e.source.url = "https://127.0.0.1/hd.zip";
    e.format = "zip";
    catalog.packs.push_back(e);
    Tex::Downloader downloader;
    downloader.SetCatalog(catalog);
    auto list = downloader.ListFor("SLUS-21207", place);
    REQUIRE(list.size() == 1);
    CHECK(list[0].installed);
    CHECK(fs::path(list[0].folder).filename() == "HD"); // the original, not the copy
    fs::remove_all(lib / "HD"); // Remove Original
    list = downloader.ListFor("SLUS-21207", place);
    REQUIRE(list.size() == 1);
    CHECK_FALSE(list[0].installed); // "you'd need to download it again": its Download is there
}

TEST_CASE("Sizes: the nudge counts PNG bytes; Remove Original frees what the copy does not share", "[optimize]") {
    const fs::path root = Scratch("sizes");
    const fs::path pack = root / "HD", copy = root / "HD-astc4x4";
    fs::create_directories(pack / "replacements/Font");
    WritePng(pack / "replacements/a.png", 64, 64, 6, 8, [](uint32_t x, uint32_t y, int c) {
        return static_cast<uint16_t>((x * 7 + y * 13 + c * 29) & 0xff);
    });
    std::ofstream(pack / "replacements/Font/b.dds", std::ios::binary) << std::string(100000, 'd');
    std::ofstream(pack / "replacements/a.png.part") << "half";
    const uint64_t png = fs::file_size(pack / "replacements/a.png");
    CHECK(Opt::PngBytes(pack.string()) == png); // the DDS and the .part left out
    CHECK(Opt::FolderBytes(pack.string()) == png + 100000 + 4);
    fs::remove(pack / "replacements/a.png.part");

    Conv::Request request = Opt::Pcsx2Request(pack.string());
    request.jobs = 1;
    REQUIRE(Conv::Converter(request).Run().code == Conv::kOk);
    REQUIRE(fs::exists(copy / "replacements/Font/b.dds"));
    REQUIRE(fs::hard_link_count(copy / "replacements/Font/b.dds") == 2); // linked, not copied
    // the PNG goes; the DDS stays with the copy
    CHECK(Opt::FreedBytes(pack.string(), copy.string()) == png);
    // a copy that is gone shares nothing
    CHECK(Opt::FreedBytes(pack.string(), (root / "none").string()) == png + 100000);
}

TEST_CASE("The pack page's row: PNG, Checking, Converting, Stopped, Failed, in use", "[optimize]") {
    const fs::path root = Scratch("row");
    Tex::Place place;
    place.textures_root = (root / "textures").string();
    place.folder = "SLUS-21207";
    const fs::path lib = place.Library();
    fs::create_directories(lib / "HD/replacements");
    WritePng(lib / "HD/replacements/aaaa.png", 8, 8, 6, 8, [](uint32_t, uint32_t, int) -> unsigned { return 9; });
    std::vector<Tex::Pack> packs = Tex::ListPacks(place, {});
    REQUIRE(packs.size() == 1);
    REQUIRE(Tex::Activate(place, packs[0]).ok);
    packs = Tex::ListPacks(place, {});
    Opt::RowInput in;
    in.page = &packs[0];
    in.page_png = true;
    in.packs = packs;
    in.active_link = place.Load();
    in.size_of = [](const std::string&) { return std::string("4 MB"); };
    const std::string png = Opt::Canon(packs[0].path);
    CHECK(Opt::OptimizeRow(in).state == Menu::Png);
    CHECK(Opt::OptimizeRow(in).size_text == "4 MB");
    in.checking = png;
    CHECK(Opt::OptimizeRow(in).state == Menu::Checking);
    in.checking.clear();
    in.converting = png;
    in.progress.permille = 420;
    CHECK(Opt::OptimizeRow(in).state == Menu::Converting);
    CHECK(Opt::OptimizeRow(in).permille == 420);
    in.converting.clear();
    in.states[png] = {Menu::Stopped};
    CHECK(Opt::OptimizeRow(in).state == Menu::Stopped);
    in.states[png] = {Menu::Failed, {}, 0, 0, -1, {}, CustomTex::Optimize::FailureText(Conv::kNoSpace)};
    CHECK(Opt::OptimizeRow(in).error == "Not Enough Space");
    CHECK(CustomTex::Optimize::FailureText(Conv::kUsage) == "Pack Not Readable");

    SECTION("the copy done but the original still in use: the original's row, Remove Original refused") {
        Conv::Request request = Opt::Pcsx2Request(packs[0].path);
        request.jobs = 1;
        REQUIRE(Conv::Converter(request).Run().code == Conv::kOk);
        in.states.clear();
        packs = Tex::ListPacks(place, {});
        in.packs = packs;
        in.page = &packs[0];
        CHECK(Opt::OptimizeRow(in).state == Menu::Png);
        const auto check = CustomTex::Optimize::CheckRemoveOriginal(packs[1].path, {lib.string()}, place.Load());
        CHECK(check.error == "Original Is in Use");
    }
    SECTION("a DDS pack has no row") {
        fs::create_directories(lib / "Dds/replacements");
        std::ofstream(lib / "Dds/replacements/a.dds") << "x";
        Tex::Pack dds;
        dds.path = (lib / "Dds").string();
        dds.id = Opt::Canon(dds.path);
        in.page = &dds;
        in.page_png = Opt::HasPng(dds.path);
        CHECK(Opt::OptimizeRow(in).state == Menu::None);
    }
}
