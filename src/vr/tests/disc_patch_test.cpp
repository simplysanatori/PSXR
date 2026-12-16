// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: disc_patch.h with small made-up images and patches of each format (encoded here):
// apply, apply again, remove; cancel at each stage; truncated and damaged patches; another
// version of the image; a damaged or stale restore file; compressed images refused. Whatever the
// result, an image that isn't patched must be byte for byte what it was.

#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "vr/mods/disc_patch.h"

namespace {

int g_failed = 0;
int g_checks = 0;
std::string g_name;

#define CHECK(cond)                                                                                  \
    do {                                                                                             \
        g_checks++;                                                                                  \
        if (!(cond)) {                                                                               \
            std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, g_name.c_str(), #cond); \
            g_failed++;                                                                              \
        }                                                                                            \
    } while (0)

using namespace PSXR::VR::Mods::DiscPatch;
using Bytes = std::vector<uint8_t>;
using S = Result::Status;
namespace fs = std::filesystem;

fs::path g_dir;

void WriteFile(const fs::path& p, const Bytes& b) {
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

Bytes ReadFile(const fs::path& p) {
    std::ifstream i(p, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(i)), std::istreambuf_iterator<char>());
}

uint32_t Crc(const Bytes& b, size_t off = 0, size_t n = SIZE_MAX) {
    n = std::min(n, b.size() - off);
    return static_cast<uint32_t>(crc32(0, b.data() + off, static_cast<uInt>(n)));
}

void Put16(Bytes& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v));
    b.push_back(static_cast<uint8_t>(v >> 8));
}
void Put32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; i++) {
        b.push_back(static_cast<uint8_t>(v >> (8 * i)));
    }
}
void Put64(Bytes& b, uint64_t v) {
    Put32(b, static_cast<uint32_t>(v));
    Put32(b, static_cast<uint32_t>(v >> 32));
}
void Append(Bytes& b, const Bytes& more) { b.insert(b.end(), more.begin(), more.end()); }
void Append(Bytes& b, const char* s) { b.insert(b.end(), s, s + std::strlen(s)); }

Bytes Random(size_t n, uint32_t seed) {
    Bytes b(n);
    for (auto& x : b) {
        seed = seed * 1103515245u + 12345u;
        x = static_cast<uint8_t>(seed >> 16);
    }
    return b;
}

struct Run {
    Result result;
    std::vector<int> progress;
};

Run DoApply(const Image& image, const fs::path& patch, Format f, const fs::path& restore, int cancel_at = -1) {
    Run r;
    std::atomic_bool cancel{false};
    const Progress p = [&](int pc) {
        r.progress.push_back(pc);
        if (cancel_at >= 0 && pc >= cancel_at) {
            cancel = true;
        }
    };
    r.result = Apply(image, patch.string(), f, restore.string(), p, &cancel);
    return r;
}

Run DoRemove(const Image& image, const fs::path& restore, int cancel_at = -1) {
    Run r;
    std::atomic_bool cancel{false};
    const Progress p = [&](int pc) {
        r.progress.push_back(pc);
        if (cancel_at >= 0 && pc >= cancel_at) {
            cancel = true;
        }
    };
    r.result = Remove(image, restore.string(), p, &cancel);
    return r;
}

bool Monotone(const std::vector<int>& v) {
    for (size_t i = 1; i < v.size(); i++) {
        if (v[i] < v[i - 1]) {
            return false;
        }
    }
    return !v.empty() && v.front() == 0;
}

/// An Apply cut off part-way: the first half of the image as patched, the rest as it was (and the
/// grown part, if any, written).
Bytes Half(const Bytes& source, const Bytes& expect) {
    Bytes h = expect;
    const size_t common = std::min(source.size(), expect.size());
    for (size_t i = common / 2; i < common; i++) {
        h[i] = source[i];
    }
    if (expect.size() < source.size()) { // a shrink truncates last: not cut yet
        h.insert(h.end(), source.begin() + static_cast<std::ptrdiff_t>(expect.size()), source.end());
    }
    return h;
}

/// A byte no change can reach (4 KiB on each side the same before and after), or SIZE_MAX.
size_t Untouched(const Bytes& source, const Bytes& expect) {
    const size_t common = std::min(source.size(), expect.size());
    size_t same = 0;
    for (size_t i = 0; i < common; i++) {
        same = source[i] == expect[i] ? same + 1 : 0;
        if (same > 8192) {
            return i - 4096;
        }
    }
    return SIZE_MAX;
}

/// A patch case: `source` patched with `patch` is `expect`.
struct Case {
    std::string name;
    Format format;
    Bytes source, patch, expect;
    bool strict_truncation = true; ///< every shorter patch fails (the format can tell)
};

/// Apply, again, remove; cancel at each stage; every truncation; the image's bytes each time.
void RoundTrip(const Case& c) {
    g_name = c.name;
    const fs::path dir = g_dir / c.name;
    fs::create_directories(dir);
    const fs::path game = dir / "game.bin", patch = dir / "patch", restore = dir / "game.restore";
    const Image image{game.string(), {}};
    WriteFile(game, c.source);
    WriteFile(patch, c.patch);
    CHECK(Detect(patch.string()) == c.format);

    Run r = DoApply(image, patch, c.format, restore);
    CHECK(r.result.status == S::Ok);
    CHECK(ReadFile(game) == c.expect);
    CHECK(fs::exists(restore));
    CHECK(Monotone(r.progress) && r.progress.back() == 100);
    if (r.result.status != S::Ok) {
        return; // the rest needs the patched image
    }

    r = DoApply(image, patch, c.format, restore);
    CHECK(r.result.status == S::AlreadyApplied);
    CHECK(ReadFile(game) == c.expect);

    // Remove cancelled at each stage: still patched, the restore file kept.
    for (int at : {0, 10, 45, 50}) {
        r = DoRemove(image, restore, at);
        CHECK(r.result.status == S::Cancelled);
        CHECK(ReadFile(game) == c.expect);
        CHECK(fs::exists(restore));
    }
    r = DoRemove(image, restore);
    CHECK(r.result.status == S::Ok);
    CHECK(ReadFile(game) == c.source);
    CHECK(!fs::exists(restore));
    CHECK(Monotone(r.progress) && r.progress.back() == 100);

    // An Apply cut off part-way, then Remove; then cut off again, and Apply finishes it.
    const Bytes half = Half(c.source, c.expect);
    CHECK(DoApply(image, patch, c.format, restore).result.status == S::Ok);
    WriteFile(game, half);
    CHECK(DoRemove(image, restore).result.status == S::Ok);
    CHECK(ReadFile(game) == c.source);
    CHECK(!fs::exists(restore));
    CHECK(DoApply(image, patch, c.format, restore).result.status == S::Ok);
    WriteFile(game, half);
    r = DoApply(image, patch, c.format, restore);
    CHECK(r.result.status == S::Ok);
    CHECK(Monotone(r.progress) && r.progress.back() == 100);
    CHECK(ReadFile(game) == c.expect);
    CHECK(DoRemove(image, restore).result.status == S::Ok);
    CHECK(ReadFile(game) == c.source);

    // Apply cancelled at each stage: as it was, no restore file. 65 is after writing, before the check.
    for (int at : {0, 5, 31, 59, 60, 65}) {
        r = DoApply(image, patch, c.format, restore, at);
        CHECK(r.result.status == S::Cancelled);
        CHECK(ReadFile(game) == c.source);
        CHECK(!fs::exists(restore));
    }

    // Every shorter patch: never a half-patched image.
    for (size_t n = 0; n < c.patch.size(); n++) {
        WriteFile(patch, Bytes(c.patch.begin(), c.patch.begin() + static_cast<std::ptrdiff_t>(n)));
        r = DoApply(image, patch, c.format, restore);
        if (r.result.status == S::Ok) {
            CHECK(!c.strict_truncation);
            CHECK(DoRemove(image, restore).result.status == S::Ok);
        } else {
            CHECK(!fs::exists(restore));
        }
        CHECK(ReadFile(game) == c.source);
    }
    WriteFile(patch, c.patch);

    // Damaged restore file: Remove refuses, the image stays patched.
    CHECK(DoApply(image, patch, c.format, restore).result.status == S::Ok);
    Bytes rb = ReadFile(restore);
    CHECK(!rb.empty());
    if (rb.empty()) {
        return;
    }
    rb[rb.size() / 2] ^= 0x40;
    WriteFile(restore, rb);
    CHECK(DoRemove(image, restore).result.status == S::Failed);
    CHECK(ReadFile(game) == c.expect);
    rb[rb.size() / 2] ^= 0x40;
    WriteFile(restore, rb);

    // The image changed after patching, where no change reaches: Remove and Apply refuse, nothing
    // written.
    // (BPS and VCDIFF can move everything: then every byte is one the restore file has, and Remove
    // rightly gives the original back.)
    if (const size_t at = Untouched(c.source, c.expect); at != SIZE_MAX) {
        Bytes changed = c.expect;
        changed[at] ^= 0x01;
        WriteFile(game, changed);
        CHECK(DoRemove(image, restore).result.status == S::OtherVersion);
        r = DoApply(image, patch, c.format, restore);
        if (r.result.status != S::OtherVersion) {
            std::printf("[%s] untouched byte %zu: Apply gave %d (%s)\n", c.name.c_str(), at,
                        static_cast<int>(r.result.status), r.result.error.c_str());
        }
        CHECK(r.result.status == S::OtherVersion);
        CHECK(ReadFile(game) == changed);
    }

    // A restore file left over while the image is the original: Apply goes on.
    WriteFile(game, c.source);
    r = DoApply(image, patch, c.format, restore);
    CHECK(r.result.status == S::Ok);
    CHECK(ReadFile(game) == c.expect);
    CHECK(DoRemove(image, restore).result.status == S::Ok);
    CHECK(ReadFile(game) == c.source);
}

/// `patch` on `source` gives `want` and leaves the image as it was unless Ok.
void Expect(const std::string& name, const Bytes& source, const Bytes& patch, Format f, S want) {
    g_name = name;
    const fs::path dir = g_dir / name;
    fs::create_directories(dir);
    const fs::path game = dir / "game.bin", p = dir / "patch", restore = dir / "game.restore";
    WriteFile(game, source);
    WriteFile(p, patch);
    const Run r = DoApply(Image{game.string(), {}}, p, f, restore);
    if (r.result.status != want) {
        std::printf("[%s] got status %d (%s), want %d\n", name.c_str(), static_cast<int>(r.result.status),
                    r.result.error.c_str(), static_cast<int>(want));
    }
    CHECK(r.result.status == want);
    if (want != S::Ok) {
        CHECK(ReadFile(game) == source);
        CHECK(!fs::exists(restore));
    }
}

//////////////////////////////////////////////////////////////////////////
// IPS
//////////////////////////////////////////////////////////////////////////

struct IpsRec {
    uint32_t offset;
    Bytes data;      ///< empty: RLE
    uint16_t count;  ///< RLE
    uint8_t value;   ///< RLE
};

Bytes MakeIps(const std::vector<IpsRec>& recs, int truncate = -1) {
    Bytes b;
    Append(b, "PATCH");
    for (const IpsRec& r : recs) {
        b.push_back(static_cast<uint8_t>(r.offset >> 16));
        b.push_back(static_cast<uint8_t>(r.offset >> 8));
        b.push_back(static_cast<uint8_t>(r.offset));
        if (r.data.empty()) {
            b.insert(b.end(), {0, 0, static_cast<uint8_t>(r.count >> 8), static_cast<uint8_t>(r.count), r.value});
        } else {
            b.push_back(static_cast<uint8_t>(r.data.size() >> 8));
            b.push_back(static_cast<uint8_t>(r.data.size()));
            Append(b, r.data);
        }
    }
    Append(b, "EOF");
    if (truncate >= 0) {
        b.push_back(static_cast<uint8_t>(truncate >> 16));
        b.push_back(static_cast<uint8_t>(truncate >> 8));
        b.push_back(static_cast<uint8_t>(truncate));
    }
    return b;
}

Bytes ApplyIpsByHand(Bytes t, const std::vector<IpsRec>& recs, int truncate = -1) {
    for (const IpsRec& r : recs) {
        const size_t n = r.data.empty() ? r.count : r.data.size();
        if (t.size() < r.offset + n) {
            t.resize(r.offset + n, 0);
        }
        for (size_t i = 0; i < n; i++) {
            t[r.offset + i] = r.data.empty() ? r.value : r.data[i];
        }
    }
    if (truncate >= 0) {
        t.resize(static_cast<size_t>(truncate));
    }
    return t;
}

void TestIps() {
    const Bytes src = Random(20000, 1);
    const std::vector<IpsRec> recs = {
        {16, Random(40, 2), 0, 0}, {5000, {}, 300, 0xAB}, {8190, Random(10, 3), 0, 0}, {19990, Random(30, 4), 0, 0}};
    RoundTrip({"ips_grow", Format::Ips, src, MakeIps(recs), ApplyIpsByHand(src, recs)});
    const std::vector<IpsRec> small = {{100, Random(5, 5), 0, 0}};
    Case shrink{"ips_truncate", Format::Ips, src, MakeIps(small, 12000), ApplyIpsByHand(src, small, 12000)};
    shrink.strict_truncation = false; // cut at "EOF", the truncation is gone and it's still an IPS
    RoundTrip(shrink);
    // Bytes the image already has: nothing to do.
    Expect("ips_same", src, MakeIps({{10, Bytes(src.begin() + 10, src.begin() + 20), 0, 0}}), Format::Ips,
           S::AlreadyApplied);
    // Junk after EOF, a record running past the end, no EOF.
    Bytes junk = MakeIps(small);
    Append(junk, "XXXXX");
    Expect("ips_junk", src, junk, Format::Ips, S::Damaged);
    Bytes cut = MakeIps({{100, Random(50, 6), 0, 0}});
    cut.resize(cut.size() - 10);
    Expect("ips_record_cut", src, cut, Format::Ips, S::Damaged);
    // The catalogue says another format.
    Expect("ips_as_bps", src, MakeIps(small), Format::Bps, S::Damaged);
}

//////////////////////////////////////////////////////////////////////////
// BPS
//////////////////////////////////////////////////////////////////////////

void BpsNum(Bytes& b, uint64_t v) {
    for (;;) {
        const uint8_t x = v & 0x7F;
        v >>= 7;
        if (v == 0) {
            b.push_back(0x80 | x);
            return;
        }
        b.push_back(x);
        v--;
    }
}

struct BpsOp {
    int kind; ///< 0 SourceRead, 1 TargetRead, 2 SourceCopy, 3 TargetCopy
    uint64_t len;
    Bytes data;      ///< TargetRead
    uint64_t from;   ///< the copies: absolute offset
};

/// The patch, and the target worked out from the ops.
Bytes MakeBps(const Bytes& src, const std::vector<BpsOp>& ops, Bytes* target) {
    Bytes t;
    for (const BpsOp& o : ops) {
        for (uint64_t i = 0; i < o.len; i++) {
            switch (o.kind) {
            case 0:
                t.push_back(src[t.size()]);
                break;
            case 1:
                t.push_back(o.data[i]);
                break;
            case 2:
                t.push_back(src[o.from + i]);
                break;
            default:
                t.push_back(t[o.from + i]);
                break;
            }
        }
    }
    Bytes b;
    Append(b, "BPS1");
    BpsNum(b, src.size());
    BpsNum(b, t.size());
    BpsNum(b, 5);
    Append(b, "meta!");
    int64_t srel = 0, trel = 0;
    for (const BpsOp& o : ops) {
        BpsNum(b, ((o.len - 1) << 2) | static_cast<uint64_t>(o.kind));
        if (o.kind == 1) {
            Append(b, o.data);
        } else if (o.kind >= 2) {
            int64_t& rel = o.kind == 2 ? srel : trel;
            const int64_t d = static_cast<int64_t>(o.from) - rel;
            BpsNum(b, (static_cast<uint64_t>(d < 0 ? -d : d) << 1) | (d < 0 ? 1 : 0));
            rel = static_cast<int64_t>(o.from + o.len);
        }
    }
    Put32(b, Crc(src));
    Put32(b, Crc(t));
    Put32(b, Crc(b));
    *target = t;
    return b;
}

void TestBps() {
    g_name = "bps";
    const Bytes src = Random(30000, 7);
    Bytes target;
    // Every action; a TargetCopy that repeats what it writes; a copy backwards; the target grows.
    const std::vector<BpsOp> grow = {{0, 1000, {}, 0},     {1, 20, Random(20, 8), 0}, {2, 500, {}, 20000},
                                     {2, 300, {}, 100},    {3, 64, {}, 1010},         {3, 4000, {}, 1519},
                                     {0, 2000, {}, 0},     {1, 30000, Random(30000, 9), 0}};
    const Bytes p1 = MakeBps(src, grow, &target);
    CHECK(target.size() > src.size());
    RoundTrip({"bps_grow", Format::Bps, src, p1, target});
    const std::vector<BpsOp> shrink = {{2, 7000, {}, 23000}, {1, 3, Random(3, 10), 0}, {3, 5000, {}, 0}};
    const Bytes p2 = MakeBps(src, shrink, &target);
    CHECK(target.size() < src.size());
    RoundTrip({"bps_shrink", Format::Bps, src, p2, target});

    Bytes other = src;
    other[123] ^= 1;
    Expect("bps_other_version", other, p1, Format::Bps, S::OtherVersion);
    Expect("bps_other_size", Bytes(src.begin(), src.end() - 1), p1, Format::Bps, S::OtherVersion);
    for (size_t at : {size_t(0), size_t(4), size_t(12), p1.size() / 2, p1.size() - 13, p1.size() - 1}) {
        Bytes bad = p1;
        bad[at] ^= 0x10;
        Expect("bps_flip_" + std::to_string(at), src, bad, Format::Bps, S::Damaged);
    }
    // A copy past the source's end, with the patch's own checksum right.
    Bytes past;
    {
        Bytes b;
        Append(b, "BPS1");
        BpsNum(b, src.size());
        BpsNum(b, 100);
        BpsNum(b, 0);
        BpsNum(b, ((100 - 1) << 2) | 2);
        BpsNum(b, static_cast<uint64_t>(29950) << 1);
        Put32(b, Crc(src));
        Put32(b, 0);
        Put32(b, Crc(b));
        past = b;
    }
    Expect("bps_copy_past_end", src, past, Format::Bps, S::Damaged);
}

//////////////////////////////////////////////////////////////////////////
// PPF
//////////////////////////////////////////////////////////////////////////

struct PpfRec {
    uint64_t offset;
    Bytes data;
};

Bytes ApplyByHand(Bytes t, const std::vector<PpfRec>& recs) {
    for (const PpfRec& r : recs) {
        std::copy(r.data.begin(), r.data.end(), t.begin() + static_cast<std::ptrdiff_t>(r.offset));
    }
    return t;
}

Bytes PpfHeader(int version) {
    Bytes b;
    Append(b, version == 1 ? "PPF10" : version == 2 ? "PPF20" : "PPF30");
    b.push_back(static_cast<uint8_t>(version - 1));
    Bytes desc(50, ' ');
    std::memcpy(desc.data(), "PSXR test patch", 15);
    Append(b, desc);
    return b;
}

void Diz(Bytes& b, bool wide) {
    Append(b, "@BEGIN_FILE_ID.DIZ");
    Append(b, "made-up patch\r\n");
    Append(b, "@END_FILE_ID.DIZ");
    if (wide) {
        Put32(b, 15);
    } else {
        Put16(b, 15);
    }
}

Bytes MakePpf1(const std::vector<PpfRec>& recs) {
    Bytes b = PpfHeader(1);
    for (const PpfRec& r : recs) {
        Put32(b, static_cast<uint32_t>(r.offset));
        b.push_back(static_cast<uint8_t>(r.data.size()));
        Append(b, r.data);
    }
    return b;
}

Bytes MakePpf2(const Bytes& src, const std::vector<PpfRec>& recs, bool diz) {
    Bytes b = PpfHeader(2);
    Put32(b, static_cast<uint32_t>(src.size()));
    b.insert(b.end(), src.begin() + 0x9320, src.begin() + 0x9320 + 1024);
    for (const PpfRec& r : recs) {
        Put32(b, static_cast<uint32_t>(r.offset));
        b.push_back(static_cast<uint8_t>(r.data.size()));
        Append(b, r.data);
    }
    if (diz) {
        Diz(b, true);
    }
    return b;
}

Bytes MakePpf3(const Bytes& src, const std::vector<PpfRec>& recs, bool block, bool undo, bool diz) {
    Bytes b = PpfHeader(3);
    b.insert(b.end(), {0, static_cast<uint8_t>(block), static_cast<uint8_t>(undo), 0});
    if (block) {
        b.insert(b.end(), src.begin() + 0x9320, src.begin() + 0x9320 + 1024);
    }
    for (const PpfRec& r : recs) {
        Put64(b, r.offset);
        b.push_back(static_cast<uint8_t>(r.data.size()));
        Append(b, r.data);
        if (undo) {
            b.insert(b.end(), src.begin() + static_cast<std::ptrdiff_t>(r.offset),
                     src.begin() + static_cast<std::ptrdiff_t>(r.offset + r.data.size()));
        }
    }
    if (diz) {
        Diz(b, false);
    }
    return b;
}

void TestPpf() {
    const Bytes src = Random(48 * 1024, 11);
    const std::vector<PpfRec> recs = {{0, Random(255, 12)}, {4095, Random(2, 13)}, {0x9400, Random(100, 14)},
                                      {48 * 1024 - 7, Random(7, 15)}};
    const Bytes want = ApplyByHand(src, recs);
    // No checksum in PPF: a cut between records is still a patch.
    Case c1{"ppf1", Format::Ppf, src, MakePpf1(recs), want, false};
    RoundTrip(c1);
    RoundTrip({"ppf2_diz", Format::Ppf, src, MakePpf2(src, recs, true), want, false});
    RoundTrip({"ppf3", Format::Ppf, src, MakePpf3(src, recs, true, true, true), want, false});
    RoundTrip({"ppf3_noblock", Format::Ppf, src, MakePpf3(src, recs, false, false, false), want, false});

    // Another version: PPF2's size, PPF3's block, PPF3's undo bytes; a record past the end.
    Bytes bigger = src;
    bigger.push_back(0);
    Expect("ppf2_other_size", bigger, MakePpf2(src, recs, false), Format::Ppf, S::OtherVersion);
    Bytes block_differs = src;
    block_differs[0x9320 + 500] ^= 1;
    Expect("ppf3_other_block", block_differs, MakePpf3(src, recs, true, true, false), Format::Ppf, S::OtherVersion);
    Bytes undo_differs = src;
    undo_differs[0x9400 + 50] ^= 1;
    Expect("ppf3_other_undo", undo_differs, MakePpf3(src, recs, false, true, false), Format::Ppf, S::OtherVersion);
    Expect("ppf1_past_end", src, MakePpf1({{48 * 1024 - 2, Random(4, 16)}}), Format::Ppf, S::OtherVersion);
    Bytes v4 = MakePpf1(recs);
    v4[3] = '4';
    Expect("ppf4", src, v4, Format::Ppf, S::Unsupported);
    Bytes enc = MakePpf1(recs);
    enc[5] = 2;
    Expect("ppf1_bad_encoding", src, enc, Format::Ppf, S::Damaged);
    Bytes short3 = PpfHeader(3);
    short3.insert(short3.end(), {0, 1}); // two of the four bytes after the description
    Expect("ppf3_header_only", src, short3, Format::Ppf, S::Damaged);
}

//////////////////////////////////////////////////////////////////////////
// VCDIFF
//////////////////////////////////////////////////////////////////////////

void VNum(Bytes& b, uint64_t v) {
    uint8_t tmp[10];
    int n = 0;
    do {
        tmp[n++] = v & 0x7F;
        v >>= 7;
    } while (v);
    for (int i = n - 1; i >= 0; i--) {
        b.push_back(static_cast<uint8_t>(tmp[i] | (i ? 0x80 : 0)));
    }
}

struct VOp {
    enum Kind { Add, RunOp, Copy, AddCopy } kind; ///< AddCopy: code 163 (ADD 1, COPY 4 mode 0)
    Bytes data;     ///< Add, RunOp (1 byte), AddCopy (1 byte)
    uint64_t size;  ///< RunOp, Copy
    uint64_t addr;  ///< Copy, AddCopy
    int mode;       ///< Copy: 0 self, 1 here, 2-5 near, 6-8 same
};

struct VWindow {
    int segment; ///< 0 none, 1 source, 2 target
    uint64_t seg_pos, seg_len;
    bool adler;
    std::vector<VOp> ops;
};

/// The VCDIFF patch and the target, worked out from the windows.
Bytes MakeVcdiff(const Bytes& src, const std::vector<VWindow>& windows, Bytes* target, bool app_header) {
    Bytes file = {0xD6, 0xC3, 0xC4, 0x00, static_cast<uint8_t>(app_header ? 0x04 : 0x00)};
    if (app_header) {
        VNum(file, 9);
        Append(file, "a.bin/b.b");
    }
    Bytes& t = *target;
    t.clear();
    for (const VWindow& w : windows) {
        Bytes seg;
        if (w.segment == 1) {
            seg.assign(src.begin() + static_cast<std::ptrdiff_t>(w.seg_pos),
                       src.begin() + static_cast<std::ptrdiff_t>(w.seg_pos + w.seg_len));
        } else if (w.segment == 2) {
            seg.assign(t.begin() + static_cast<std::ptrdiff_t>(w.seg_pos),
                       t.begin() + static_cast<std::ptrdiff_t>(w.seg_pos + w.seg_len));
        }
        Bytes out, data, inst, addr;
        uint64_t near[4] = {}, same[768] = {};
        int next = 0;
        auto copy = [&](uint64_t a, uint64_t n, int mode) {
            const uint64_t here = seg.size() + out.size();
            switch (mode) {
            case 0:
                VNum(addr, a);
                break;
            case 1:
                VNum(addr, here - a);
                break;
            case 2:
            case 3:
            case 4:
            case 5:
                if (a < near[mode - 2]) {
                    std::printf("bad near address in the test\n");
                    std::abort();
                }
                VNum(addr, a - near[mode - 2]);
                break;
            default:
                if (same[(mode - 6) * 256 + a % 256] != a) {
                    std::printf("bad same address in the test\n");
                    std::abort();
                }
                addr.push_back(static_cast<uint8_t>(a % 256));
                break;
            }
            near[next] = a;
            next = (next + 1) % 4;
            same[a % 768] = a;
            for (uint64_t k = 0; k < n; k++) {
                const uint64_t q = a + k;
                out.push_back(q < seg.size() ? seg[q] : out[q - seg.size()]);
            }
        };
        for (const VOp& o : w.ops) {
            switch (o.kind) {
            case VOp::Add:
                inst.push_back(1);
                VNum(inst, o.data.size());
                Append(data, o.data);
                Append(out, o.data);
                break;
            case VOp::RunOp:
                inst.push_back(0);
                VNum(inst, o.size);
                data.push_back(o.data[0]);
                out.insert(out.end(), o.size, o.data[0]);
                break;
            case VOp::Copy:
                inst.push_back(static_cast<uint8_t>(19 + 16 * o.mode));
                VNum(inst, o.size);
                copy(o.addr, o.size, o.mode);
                break;
            case VOp::AddCopy:
                inst.push_back(163);
                data.push_back(o.data[0]);
                out.push_back(o.data[0]);
                copy(o.addr, 4, 0);
                break;
            }
        }
        Bytes body;
        VNum(body, out.size());
        body.push_back(0);
        VNum(body, data.size());
        VNum(body, inst.size());
        VNum(body, addr.size());
        if (w.adler) {
            const uint32_t a = static_cast<uint32_t>(adler32(1, out.data(), static_cast<uInt>(out.size())));
            body.insert(body.end(), {static_cast<uint8_t>(a >> 24), static_cast<uint8_t>(a >> 16),
                                     static_cast<uint8_t>(a >> 8), static_cast<uint8_t>(a)});
        }
        Append(body, data);
        Append(body, inst);
        Append(body, addr);
        file.push_back(static_cast<uint8_t>(w.segment | (w.adler ? 4 : 0)));
        if (w.segment) {
            VNum(file, w.seg_len);
            VNum(file, w.seg_pos);
        }
        VNum(file, body.size());
        Append(file, body);
        Append(t, out);
    }
    return file;
}

void TestVcdiff() {
    const Bytes src = Random(40000, 21);
    // Window 1, from the source: every address mode, a repeat (COPY into what it writes), a run,
    // a double code. Window 2 from the target so far, window 3 with no segment.
    VWindow w1{1, 5000, 20000, true, {}};
    w1.ops = {{VOp::Copy, {}, 3000, 0, 0},         // source 5000..8000 (self)
              {VOp::Add, Random(50, 22), 0, 0, 0},
              {VOp::RunOp, {0x5A}, 700, 0, 0},
              {VOp::Copy, {}, 2000, 23050, 1},     // here: from the run on, past where it writes (a repeat)
              {VOp::Copy, {}, 500, 3500, 2},       // near[0] (0) + 3500
              {VOp::Copy, {}, 100, 23050, 6},      // same: 23050 % 768 = 10, slot 0 byte 10
              {VOp::AddCopy, {0x11}, 0, 12345, 0},
              {VOp::Copy, {}, 7000, 13000, 0},
              {VOp::Copy, {}, 50, 13000, 8}};      // same: 13000 % 768 = 712, slot 2 byte 200
    VWindow w2{2, 100, 4000, true, {{VOp::Copy, {}, 4000, 0, 0}, {VOp::Copy, {}, 3000, 2000, 1}}};
    VWindow w3{0, 0, 0, false, {{VOp::Add, Random(3000, 23), 0, 0, 0}, {VOp::Copy, {}, 1500, 1000, 0}}};
    Bytes target;
    const Bytes p1 = MakeVcdiff(src, {w1, w2, w3}, &target, true);
    // Cut at a window's end, the rest is still VCDIFF: not strict.
    RoundTrip({"vcdiff", Format::Xdelta, src, p1, target, false});
    Bytes single_target;
    const Bytes single = MakeVcdiff(src, {w1}, &single_target, false);
    RoundTrip({"vcdiff_one_window", Format::Xdelta, src, single, single_target});

    Bytes other = src;
    other[6000] ^= 1;
    Expect("vcdiff_other_version", other, single, Format::Xdelta, S::OtherVersion);
    Expect("vcdiff_short_source", Bytes(src.begin(), src.begin() + 20000), single, Format::Xdelta, S::OtherVersion);
    Bytes secondary = single;
    // The Delta_Indicator: the window's body starts after its indicator and two numbers and its length.
    {
        size_t at = 5;
        at++; // window indicator
        uint64_t v;
        for (int k = 0; k < 3; k++) { // segment length, position, delta length
            do {
                v = secondary[at++];
            } while (v & 0x80);
        }
        do {
            v = secondary[at++];
        } while (v & 0x80); // target window length
        secondary[at] = 0x01;
    }
    Expect("vcdiff_secondary", src, secondary, Format::Xdelta, S::Unsupported);
    Bytes table = single;
    table[4] = 0x02;
    Expect("vcdiff_code_table", src, table, Format::Xdelta, S::Unsupported);
    Bytes version = single;
    version[3] = 1;
    Expect("vcdiff_version", src, version, Format::Xdelta, S::Unsupported);
    Bytes flip = single;
    const Bytes added = Random(50, 22);
    const auto in_data = std::search(flip.begin(), flip.end(), added.begin(), added.end());
    CHECK(in_data != flip.end());
    if (in_data != flip.end()) {
        in_data[10] ^= 0x01; // an ADD's byte: Adler-32 doesn't match
    }
    Expect("vcdiff_flip", src, flip, Format::Xdelta, S::OtherVersion);
    Expect("vcdiff_header_only", src, Bytes(single.begin(), single.begin() + 5), Format::Xdelta, S::Damaged);
}

//////////////////////////////////////////////////////////////////////////
// TKPB v2
//////////////////////////////////////////////////////////////////////////

constexpr size_t kSector = 2352;

uint8_t Bcd(unsigned v) { return static_cast<uint8_t>(((v / 10) << 4) | (v % 10)); }

Bytes MakeTrack(unsigned sectors, uint32_t seed) {
    Bytes t(sectors * kSector);
    const Bytes data = Random(sectors * 2048, seed);
    for (unsigned i = 0; i < sectors; i++) {
        uint8_t* s = &t[i * kSector];
        std::memset(s + 1, 0xFF, 10);
        const unsigned a = i + 150;
        s[12] = Bcd(a / 75 / 60);
        s[13] = Bcd(a / 75 % 60);
        s[14] = Bcd(a % 75);
        s[15] = 2;
        s[18] = s[22] = 0x08;
        std::memcpy(s + 24, &data[i * 2048], 2048);
        FixForm1Sector(s);
    }
    return t;
}

struct TSector {
    uint32_t lba, source;
    uint16_t flags;
    uint8_t sub[4];
    std::vector<std::pair<uint16_t, Bytes>> runs;
};

struct TkpbOpts {
    uint16_t version = 2;
    uint16_t header_flags = 0;
    int32_t data_size_delta = 0;
};

Bytes MakeTkpb(const Bytes& track, std::vector<TSector> secs, Bytes* patched, TkpbOpts o = {}) {
    Bytes p = track;
    Bytes stable, runs, blob;
    for (const TSector& s : secs) {
        uint8_t* d = &p[s.lba * kSector];
        std::memcpy(d + 24, &track[s.source * kSector + 24], 2048);
        for (const auto& [off, bytes] : s.runs) {
            Put16(runs, off);
            Put16(runs, static_cast<uint16_t>(bytes.size()));
            Put32(runs, static_cast<uint32_t>(blob.size()));
            Append(blob, bytes);
            if (off + bytes.size() <= 2048) {
                std::memcpy(d + 24 + off, bytes.data(), bytes.size());
            }
        }
        if (s.flags & 2) {
            std::memcpy(d + 16, s.sub, 4);
            std::memcpy(d + 20, s.sub, 4);
        }
        FixForm1Sector(d);
    }
    uint32_t first = 0;
    for (const TSector& s : secs) {
        Put32(stable, s.lba);
        Put32(stable, s.source);
        Put32(stable, Crc(track, s.lba * kSector + 24, 2048));
        Put32(stable, Crc(track, s.source * kSector + 24, 2048));
        Put32(stable, Crc(p, s.lba * kSector + 24, 2048));
        Put32(stable, first);
        Put16(stable, static_cast<uint16_t>(s.runs.size()));
        Put16(stable, s.flags);
        stable.insert(stable.end(), s.sub, s.sub + 4);
        first += static_cast<uint32_t>(s.runs.size());
    }
    Bytes b;
    Append(b, "TKPB");
    Put16(b, o.version);
    Put16(b, o.header_flags);
    Put64(b, track.size());
    Put32(b, Crc(track));
    Put32(b, Crc(p));
    for (int i = 0; i < 32; i++) {
        b.push_back(static_cast<uint8_t>(i));
    }
    Put32(b, static_cast<uint32_t>(secs.size()));
    Put32(b, first);
    Put32(b, static_cast<uint32_t>(static_cast<int32_t>(blob.size()) + o.data_size_delta));
    Append(b, stable);
    Append(b, runs);
    Append(b, blob);
    Put32(b, Crc(b));
    *patched = p;
    return b;
}

/// A TKPB bundle's sector entry `i`, field at `off`, set to `v`, and its trailer made right again.
Bytes Poke(Bytes b, size_t i, size_t off, uint32_t v, int width = 4) {
    const size_t at = 68 + 32 * i + off;
    for (int k = 0; k < width; k++) {
        b[at + k] = static_cast<uint8_t>(v >> (8 * k));
    }
    b.resize(b.size() - 4);
    Put32(b, Crc(b));
    return b;
}

void TestTkpb() {
    const Bytes track = MakeTrack(40, 31);
    const std::vector<TSector> secs = {
        {3, 3, 0, {}, {{0, Random(10, 32)}, {100, Random(50, 33)}}},
        {7, 20, 1, {}, {{2000, Random(48, 34)}}},          // a copy of sector 20, then a run
        {9, 9, 2, {0, 0, 0x89, 0}, {{0, Random(2048, 35)}}}, // the whole sector, the last-sector subheader
        {39, 39, 0, {}, {{2047, {0x42}}}}};
    Bytes patched;
    const Bytes bundle = MakeTkpb(track, secs, &patched);
    CHECK(patched != track);
    RoundTrip({"tkpb", Format::Tkpb, track, bundle, patched});

    // Through a .cue: the data track is changed, the audio track isn't.
    {
        g_name = "tkpb_cue";
        const fs::path dir = g_dir / "tkpb_cue";
        fs::create_directories(dir);
        const Bytes audio = Random(kSector * 10, 36);
        WriteFile(dir / "g (Track 1).bin", audio);
        WriteFile(dir / "g (Track 2).bin", track);
        Bytes cue;
        Append(cue, "FILE \"g (Track 1).bin\" BINARY\r\n  TRACK 01 AUDIO\r\n    INDEX 01 00:00:00\r\n"
                    "FILE \"g (Track 2).bin\" BINARY\r\n  TRACK 02 MODE2/2352\r\n    INDEX 01 00:00:00\r\n");
        WriteFile(dir / "g.cue", cue);
        WriteFile(dir / "p.tkp", bundle);
        const Image image{(dir / "g.cue").string(), {}};
        CHECK(DoApply(image, dir / "p.tkp", Format::Unknown, dir / "r").result.status == S::Ok);
        CHECK(ReadFile(dir / "g (Track 2).bin") == patched);
        CHECK(ReadFile(dir / "g (Track 1).bin") == audio);
        CHECK(DoRemove(image, dir / "r").result.status == S::Ok);
        CHECK(ReadFile(dir / "g (Track 2).bin") == track);
    }

    Bytes other = track;
    other[30 * kSector + 100] ^= 1;
    Expect("tkpb_other_version", other, bundle, Format::Tkpb, S::OtherVersion);
    Expect("tkpb_other_size", Bytes(track.begin(), track.end() - kSector), bundle, Format::Tkpb, S::OtherVersion);
    for (size_t at : {size_t(0), size_t(5), size_t(30), size_t(70), size_t(68 + 32 * 4 + 3), bundle.size() / 2,
                      bundle.size() - 1}) {
        Bytes bad = bundle;
        bad[at] ^= 0x04;
        Expect("tkpb_flip_" + std::to_string(at), track, bad, Format::Tkpb, S::Damaged);
    }
    // Tables that don't hold up, with the trailer right.
    Expect("tkpb_lba_past_end", track, Poke(bundle, 3, 0, 40), Format::Tkpb, S::Damaged);
    Expect("tkpb_lba_unsorted", track, Poke(bundle, 1, 0, 2), Format::Tkpb, S::Damaged);
    Expect("tkpb_not_copy_other_source", track, Poke(bundle, 0, 4, 5), Format::Tkpb, S::Damaged);
    Expect("tkpb_source_is_patched", track, Poke(Poke(bundle, 1, 4, 9), 1, 12, Crc(track, 9 * kSector + 24, 2048)),
           Format::Tkpb, S::Damaged);
    Expect("tkpb_runs_past_table", track, Poke(bundle, 3, 20, 99), Format::Tkpb, S::Damaged);
    Expect("tkpb_unknown_flag", track, Poke(bundle, 0, 26, 4, 2), Format::Tkpb, S::Damaged);
    Expect("tkpb_original_crc", track, Poke(bundle, 0, 8, 0x12345678), Format::Tkpb, S::Damaged);
    Expect("tkpb_patched_crc", track, Poke(bundle, 2, 16, 0x12345678), Format::Tkpb, S::Damaged);
    {
        Bytes p2;
        std::vector<TSector> wide = secs;
        wide[0].runs.push_back({2040, Random(9, 37)}); // past the 2048 bytes
        Expect("tkpb_run_past_sector", track, MakeTkpb(track, wide, &p2), Format::Tkpb, S::Damaged);
        TkpbOpts o;
        o.version = 3;
        Expect("tkpb_v3", track, MakeTkpb(track, secs, &p2, o), Format::Tkpb, S::Unsupported);
        o = {};
        o.header_flags = 1;
        Expect("tkpb_header_flags", track, MakeTkpb(track, secs, &p2, o), Format::Tkpb, S::Damaged);
        o = {};
        o.data_size_delta = 1;
        Expect("tkpb_data_size", track, MakeTkpb(track, secs, &p2, o), Format::Tkpb, S::Damaged);
    }
}

/// Something else changes the image between the write and the check: the check fails, the
/// original bytes go back, no restore file.
void TestCheckAfterWrite() {
    g_name = "check_after_write";
    const fs::path dir = g_dir / "check_after_write";
    fs::create_directories(dir);
    const Bytes src = Random(20000, 41);
    const fs::path game = dir / "game.bin", p = dir / "p.ips", restore = dir / "r";
    WriteFile(game, src);
    WriteFile(p, MakeIps({{16, Random(40, 42), 0, 0}}));
    std::atomic_bool cancel{false};
    bool poked = false;
    const Progress progress = [&](int pc) {
        if (pc >= 61 && !poked) { // written, not checked yet
            poked = true;
            std::fstream f(game, std::ios::in | std::ios::out | std::ios::binary);
            f.seekp(20);
            f.put(0x55);
        }
    };
    const Result r = Apply(Image{game.string(), {}}, p.string(), Format::Ips, restore.string(), progress, &cancel);
    CHECK(poked);
    CHECK(r.status == S::Failed);
    CHECK(ReadFile(game) == src);
    CHECK(!fs::exists(restore));
}

/// A patch whose restore file would be past the limit: refused before any write.
void TestRestoreLimit() {
    g_name = "restore_limit";
    const fs::path dir = g_dir / "restore_limit";
    fs::create_directories(dir);
    const Bytes src = Random(20000, 51);
    const fs::path game = dir / "game.bin", p = dir / "p.ips", restore = dir / "r";
    WriteFile(game, src);
    WriteFile(p, MakeIps({{16, Random(40, 52), 0, 0}, {9000, Random(40, 53), 0, 0}}));
    SetRestoreLimitForTests(6000); // two 4 KiB blocks don't fit
    Run r = DoApply(Image{game.string(), {}}, p, Format::Ips, restore);
    CHECK(r.result.status == S::Unsupported);
    CHECK(ReadFile(game) == src);
    CHECK(!fs::exists(restore));
    SetRestoreLimitForTests(10000);
    r = DoApply(Image{game.string(), {}}, p, Format::Ips, restore);
    CHECK(r.result.status == S::Ok);
    SetRestoreLimitForTests(0);
}

void TestRefused() {
    g_name = "refused";
    const fs::path dir = g_dir / "refused";
    fs::create_directories(dir);
    WriteFile(dir / "p.ips", MakeIps({{0, {1}, 0, 0}}));
    for (const char* ext : {"chd", "cso", "pbp", "7z", "CHD"}) {
        const fs::path game = dir / (std::string("game.") + ext);
        WriteFile(game, Bytes(100, 0));
        const Run r = DoApply(Image{game.string(), {}}, dir / "p.ips", Format::Ips, dir / "r");
        CHECK(r.result.status == S::Unsupported);
        CHECK(ReadFile(game) == Bytes(100, 0));
        CHECK(!Patchable(game.string()));
    }
    CHECK(Patchable("x/Game.CUE") && Patchable("a.bin") && Patchable("a.iso") && !Patchable("a.bin.7z"));
    CHECK(DoApply(Image{(dir / "missing.bin").string(), {}}, dir / "p.ips", Format::Ips, dir / "r").result.status ==
          S::Failed);
    CHECK(DoRemove(Image{(dir / "missing.bin").string(), {}}, dir / "nothing").result.status == S::Failed);
    CHECK(FromName("tkp") == Format::Tkpb && FromName("xdelta") == Format::Xdelta && FromName("zip") == Format::Unknown);
}

} // namespace

int main() {
    char tmpl[] = "/tmp/disc_patch_test.XXXXXX";
    const char* d = mkdtemp(tmpl);
    if (!d) {
        std::printf("disc_patch_test: no temporary folder\n");
        return 1;
    }
    g_dir = d;
    TestIps();
    TestBps();
    TestPpf();
    TestVcdiff();
    TestTkpb();
    TestCheckAfterWrite();
    TestRestoreLimit();
    TestRefused();
    fs::remove_all(g_dir);
    if (g_failed) {
        std::printf("disc_patch_test: %d of %d checks failed\n", g_failed, g_checks);
        return 1;
    }
    std::printf("disc_patch_test: all %d checks passed\n", g_checks);
    return 0;
}
