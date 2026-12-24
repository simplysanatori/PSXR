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
#include <map>
#include <string>
#include <vector>
#include <zlib.h>

#include "astcenc.h"
#include "core/custom_tex/convert.h"
#include "core/custom_tex/optimize.h"
#include "vr/mods/optimize_packs.h"
#include "vr/mods/pack_parts.h"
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
/// `gamma`: a gAMA chunk (0: none).
template <typename Sample>
void WritePng(const fs::path& path, uint32_t w, uint32_t h, int type, int depth, Sample sample, uint32_t gamma = 0) {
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
    if (gamma != 0) {
        std::vector<uint8_t> gama;
        Put32Be(gama, gamma);
        Chunk(png, "gAMA", gama);
    }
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

TEST_CASE("Every folder of a pack is converted, on each console", "[optimize]") {
    struct Pack {
        const char* what;
        std::string textures; ///< the folder the core looks in
        Conv::Request (*request)(const std::string&);
    };
    for (const Pack& pack : {Pack{"PS1", "", Opt::Ps1Request}, Pack{"PS2", "replacements", Opt::Pcsx2Request},
                             Pack{"PSP", "", Opt::PspRequest}}) {
        const fs::path png = Scratch(std::string("folders-") + pack.what) / "HD";
        // Side by side, below each other, a name with a space, one with no texture of its own
        std::vector<fs::path> textures;
        int n = 0;
        for (const char* folder : {"", "menus", "menus/fonts", "menus/fonts/big/deep", "Level 1", "Level 2/walls", "zz"}) {
            for (int i = 0; i < 2; i++) {
                const std::string hash = std::string(30, 'a') + static_cast<char>('0' + n / 10) + static_cast<char>('0' + n % 10);
                const fs::path file = fs::path(pack.textures) / folder / ("vram-write-" + hash + ".png");
                fs::create_directories((png / file).parent_path());
                WritePng(png / file, 32, 24, 6, 8, [n](uint32_t, uint32_t, int c) -> unsigned {
                    return c == 3 ? 255 : c == 0 ? 231 : 10 + n * 7; // (231: no 15-bit colour)
                });
                textures.push_back(file);
                n++;
            }
        }
        const fs::path readme = fs::path(pack.textures) / "menus/readme.txt";
        std::ofstream(png / readme) << "mine";
        std::map<fs::path, std::vector<uint8_t>> before;
        for (const auto& e : fs::recursive_directory_iterator(png)) {
            if (e.is_regular_file()) {
                before[e.path()] = ReadAll(e.path());
            }
        }

        Conv::Request request = pack.request(png.string());
        request.jobs = 2;
        std::string error;
        const auto estimate = Conv::EstimatePack(request, &error);
        REQUIRE(estimate);
        CHECK(estimate->textures == textures.size());
        const Conv::Result result = Conv::Converter(request).Run();
        REQUIRE(result.code == Conv::kOk);
        CHECK(result.kept_as_png.empty());
        const fs::path copy = png.string() + "-astc4x4";
        for (std::size_t i = 0; i < textures.size(); i++) {
            const fs::path ktx = fs::path(copy / textures[i]).replace_extension(".ktx");
            REQUIRE(fs::is_regular_file(ktx));
            CHECK_FALSE(fs::exists(copy / textures[i]));
            const std::vector<uint8_t> px = Decode(ParseKtx(ReadAll(ktx))); // its own picture, not another's
            CHECK(Diff(px[1], 10 + static_cast<int>(i) * 7) <= 3);
        }
        CHECK(ReadAll(copy / readme) == std::vector<uint8_t>{'m', 'i', 'n', 'e'});
        // The original: every file as it was, none more
        std::size_t files = 0;
        for (const auto& e : fs::recursive_directory_iterator(png)) {
            if (e.is_regular_file()) {
                files++;
                CHECK(ReadAll(e.path()) == before[e.path()]);
            }
        }
        CHECK(files == before.size());
    }
}

TEST_CASE("DuckStation's form: one level, and the PNG where ASTC would change what the PS1 makes of it", "[optimize]") {
    const fs::path pack = Scratch("ps1") / "SLUS-00000 Pack";
    fs::create_directories(pack);
    const auto rgb = [](uint32_t x, uint32_t y, int c) -> unsigned { return c == 0 ? 231 : c == 1 ? y * 3 : x * 2; };
    WritePng(pack / "a-rgb.png", 64, 48, 2, 8, rgb);
    // Hard holes, as a font's: they stay holes, all zero
    WritePng(pack / "b-holes.png", 64, 64, 6, 8, [&](uint32_t x, uint32_t y, int c) -> unsigned {
        return (x / 8 + y / 8) % 2 ? 0 : c == 3 ? 255 : rgb(x, y, c);
    });
    // The game's own pixels: 15-bit colours, which can be four palette indices each
    WritePng(pack / "c-dump.png", 64, 32, 6, 8, [](uint32_t x, uint32_t y, int c) -> unsigned {
        const unsigned c5 = (x * 7 + y * 13 + static_cast<unsigned>(c) * 5) % 32;
        return c == 3 ? 255 : (c5 * 527 + 23) >> 6;
    });
    WritePng(pack / "d-palette.png", 256, 1, 6, 8, rgb); // a palette's row
    WritePng(pack / "e-small.png", 16, 64, 6, 8, rgb);
    // Alpha just over the PS1's half, in noise: the copy falls under it here and there
    WritePng(pack / "f-dust.png", 64, 64, 6, 8, [&](uint32_t x, uint32_t y, int c) -> unsigned {
        const unsigned noise = ((x * 73856093u) ^ (y * 19349663u)) * 2654435761u >> 7;
        return c == 3 ? (noise % 2 ? 129 : 255) : (noise >> (c * 5 + 1)) % 256;
    });
    WritePng(pack / "g-grey.png", 32, 32, 0, 8, [](uint32_t x, uint32_t, int) -> unsigned { return 100 + x; });

    Conv::Request request = Opt::RequestFor("PS1", pack.string());
    request.jobs = 2;
    const Conv::Result result = Conv::Converter(request).Run();
    REQUIRE(result.code == Conv::kOk);
    const fs::path copy = pack.string() + "-astc4x4";
    for (const char* name : {"c-dump.png", "d-palette.png", "e-small.png", "f-dust.png"}) {
        REQUIRE(fs::exists(copy / name));
        CHECK(ReadAll(copy / name) == ReadAll(pack / name));
    }
    CHECK(result.kept_as_png.size() == 4);
    const Ktx k = ParseKtx(ReadAll(copy / "a-rgb.ktx"));
    CHECK(k.levels == 1);
    CHECK(k.key_value == std::string("\x17\0\0\0KTXorientation\0S=r,T=d\0\0", 28));
    const std::vector<uint8_t> px = Decode(k);
    CHECK(px[3] == 255); // an RGB PNG is opaque, as DuckStation reads it
    CHECK(Diff(px[1], 0) <= 4);
    CHECK(Diff(px[47 * 64 * 4 + 1], 141) <= 4); // top row first
    CHECK(fs::exists(copy / "g-grey.ktx"));
    const std::vector<uint8_t> holes = Decode(ParseKtx(ReadAll(copy / "b-holes.ktx")));
    int wrong = 0;
    for (uint32_t y = 0; y < 64; y++) {
        for (uint32_t x = 0; x < 64; x++) {
            const uint8_t* t = &holes[(y * 64 + x) * 4];
            const bool hole = (t[0] | t[1] | t[2] | t[3]) == 0;
            wrong += hole != ((x / 8 + y / 8) % 2 != 0);
        }
    }
    CHECK(wrong == 0);
}

TEST_CASE("PPSSPP's form: one level, textures.ini as it is, and the PNGs libpng reads another way kept", "[optimize]") {
    const fs::path library = Scratch("psp") / ".psxr-packs/ULUS10336";
    const auto rgb = [](uint32_t x, uint32_t y, int c) -> unsigned { return c == 3 ? 255 : c == 0 ? 231 : c == 1 ? y * 3 : x * 2; };
    const auto make = [&](const std::string& name, const std::string& more) {
        const fs::path pack = library / name;
        fs::create_directories(pack / "Menus/Deep");
        fs::create_directories(pack / "Faces");
        WritePng(pack / "Menus/Deep/A.png", 64, 48, 2, 8, rgb);
        WritePng(pack / "Menus/Deep/A_1.png", 32, 24, 2, 8, rgb);
        WritePng(pack / "Faces/fade.png", 66, 30, 6, 8, [&](uint32_t x, uint32_t y, int c) -> unsigned {
            return c == 3 ? x * 3 : rgb(x, y, c);
        }, 45455);
        WritePng(pack / "Faces/grey.png", 32, 32, 0, 8, [](uint32_t x, uint32_t, int) -> unsigned { return 100 + x; });
        WritePng(pack / "Faces/palette.png", 32, 32, 3, 8, [](uint32_t x, uint32_t, int) -> unsigned { return x % 4; });
        WritePng(pack / "Faces/deep.png", 32, 32, 6, 16, rgb);
        WritePng(pack / "Faces/linear.png", 32, 32, 6, 8, rgb, 100000);
        WritePng(pack / "090000000000000900000009.png", 4, 2, 6, 8, rgb);
        std::ofstream(pack / "Faces/z.zim") << "ZIMG";
        std::ofstream(pack / "Faces/d.dds") << "DDS ";
        std::ofstream(pack / "textures.ini") << "[options]\nhash = quick\n[games]\nULUS10336 = us.ini\n[hashes]\n"
                                                "090000000000000100000001 = menus\\deep\\a.PNG\n"
                                                "090000000000000100000001_1 = Menus/Deep/A_1.png\n"
                                                "090000000000000200000002 = Faces/fade.png\n"
                                                "090000000000000300000003 = Faces/z.zim\n"
                                                "090000000000000400000004 = Faces/d.dds\n"
                                                "[hashranges]\n09000000,512,512 = 480,272\n";
        std::ofstream(pack / "us.ini") << "[options]\nhash = quick\n[hashes]\n"
                                          "090000000000000500000005 = Faces/grey.png\n" << more;
        return pack;
    };
    const auto files = [](const fs::path& pack) {
        std::map<std::string, std::vector<uint8_t>> out;
        for (const auto& e : fs::recursive_directory_iterator(pack)) {
            if (e.is_regular_file()) {
                out[e.path().lexically_relative(pack).generic_string()] = ReadAll(e.path());
            }
        }
        return out;
    };
    for (const char* indexed : {"", "[indexed]\n090000000000000500000005 = false\n", "[indexed]\n090000000000000500000005 = gpu\n"}) {
        const bool keeps = std::string(indexed).find("gpu") != std::string::npos;
        const fs::path pack = make("HD", indexed);
        CHECK(PSXR::VR::Mods::PackParts::HasIndexed(pack.string()) == keeps);
        const auto before = files(pack);
        Conv::Request request = Opt::RequestFor("PSP", pack.string());
        request.jobs = 2;
        const Conv::Result result = Conv::Converter(request).Run();
        REQUIRE(result.code == Conv::kOk);
        CHECK(files(pack) == before);
        const fs::path copy = pack.string() + "-astc4x4";
        const auto after = files(copy);
        std::vector<std::string> kept = {"Faces/deep.png", "Faces/linear.png"};
        if (keeps) {
            kept.insert(kept.end(), {"Faces/grey.png", "Faces/palette.png"});
        }
        CHECK(result.kept_as_png.size() == kept.size());
        for (const auto& [name, bytes] : before) {
            const bool as_it_is = !name.ends_with(".png") || std::find(kept.begin(), kept.end(), name) != kept.end();
            const std::string ktx = name.substr(0, name.size() - 4) + ".ktx";
            if (as_it_is) {
                REQUIRE(after.count(name) == 1);
                CHECK(after.at(name) == bytes);
            } else {
                CHECK(after.count(name) == 0);
                REQUIRE(after.count(ktx) == 1);
                const Ktx k = ParseKtx(after.at(ktx));
                CHECK(k.levels == 1);
                CHECK(k.key_value == std::string("\x17\0\0\0KTXorientation\0S=r,T=d\0\0", 28));
            }
        }
        const Ktx fade = ParseKtx(after.at("Faces/fade.ktx"));
        CHECK(fade.width == 66);
        CHECK(fade.height == 30);
        const std::vector<uint8_t> px = Decode(fade);
        CHECK(Diff(px[65 * 4 + 3], 195) <= 4);
        CHECK(Diff(px[29 * 66 * 4 + 1], 87) <= 4); // top row first
        CHECK(Decode(ParseKtx(after.at("Menus/Deep/A.ktx")))[3] == 255);
        // The Customize page and Enabled Textures see the same textures in the same folders
        const auto names = [](const fs::path& p) {
            std::vector<std::string> out;
            for (const auto& f : PSXR::VR::Mods::PackParts::Files(p.string())) {
                out.push_back(f.path);
            }
            std::sort(out.begin(), out.end());
            return out;
        };
        CHECK(names(copy) == names(pack));
        CHECK(names(copy).size() == 6);
        // Its pictures are the original's
        const auto page = PSXR::VR::Mods::PackParts::Read(copy.string(), pack.string(), true, false);
        CHECK(page.layout.PartCount() == 2);
        CHECK(page.previews.size() == 2);
        fs::remove_all(pack);
        fs::remove_all(copy);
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
    CHECK(Opt::OfferedFor("PS1"));
    CHECK(Opt::OfferedFor("PSP"));
    CHECK_FALSE(Opt::OfferedFor(""));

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
