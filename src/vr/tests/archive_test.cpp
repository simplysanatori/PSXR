// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: Archive::Extract on zips through libzip (the path every build takes, Android's too):
// a pack's folders come out whole, a path outside the folder fails the archive, a link is skipped,
// the size cap and Cancel stop it, the percent reaches 100. Zips are written here with libzip.

#include "vr/mods/archive.h"

#include <zip.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;
using namespace PSXR::VR::Mods;

namespace {

int failures = 0;

void Check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) {
        failures++;
    }
}

struct Item {
    std::string name;
    std::string data;
    bool link = false;
};

bool MakeZip(const std::string& path, const std::vector<Item>& items) {
    int err = 0;
    zip_t* z = zip_open(path.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
    if (!z) {
        return false;
    }
    for (const Item& it : items) {
        zip_source_t* src = zip_source_buffer(z, it.data.data(), it.data.size(), 0);
        const zip_int64_t i = zip_file_add(z, it.name.c_str(), src, ZIP_FL_ENC_UTF_8);
        if (i < 0) {
            zip_source_free(src);
            zip_discard(z);
            return false;
        }
        if (it.link) {
            zip_file_set_external_attributes(z, static_cast<zip_uint64_t>(i), 0, ZIP_OPSYS_UNIX,
                                             (0120777u) << 16);
        }
    }
    return zip_close(z) == 0;
}

std::string Read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / ("psxr_archive_test_" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);

    Check(Archive::Available() && Archive::Opens(Archive::Kind::Zip), "this build opens zips");
    Check(Archive::OpensFormat("zip") && Archive::OpensFormat("auto"), "zip and auto formats are opened");
    Check(Archive::OpensFormat("7z") == Archive::Opens(Archive::Kind::SevenZip),
          "the 7z format follows the build's libarchive");

    // A pack as PCSX2 reads it: <folder>/replacements/<files>, and one more folder level
    const std::string big(300000, 'x');
    const std::string pack = (dir / "pack.zip").string();
    Check(MakeZip(pack, {{"Test Pack/replacements/a.png", "AAAA"},
                         {"Test Pack/replacements/sub/b.png", big},
                         {"Test Pack/readme.txt", "hi"}}),
          "a zip is written");
    Check(Archive::Detect(pack) == Archive::Kind::Zip, "Detect says zip");
    std::atomic_int percent{-1};
    const fs::path out = dir / "out";
    std::string error = Archive::Extract(pack, out.string(), 0, nullptr, &percent);
    Check(error.empty(), "the pack unpacks (" + error + ")");
    Check(Read(out / "Test Pack/replacements/a.png") == "AAAA", "a.png is whole");
    Check(Read(out / "Test Pack/replacements/sub/b.png") == big, "sub/b.png is whole");
    Check(percent.load() == 100, "the percent ends at 100 (" + std::to_string(percent.load()) + ")");

    // A path out of the folder fails the whole archive
    const std::string evil = (dir / "evil.zip").string();
    MakeZip(evil, {{"ok.txt", "1"}, {"../evil.txt", "2"}});
    error = Archive::Extract(evil, (dir / "out-evil").string(), 0, nullptr, nullptr);
    Check(error == "The archive has a file outside its folder", "../ fails it (" + error + ")");
    Check(!fs::exists(dir / "evil.txt"), "nothing is written outside");

    // A link is skipped, the rest comes out
    const std::string linked = (dir / "link.zip").string();
    MakeZip(linked, {{"pack/a.png", "A"}, {"pack/link", "/etc/passwd", true}});
    error = Archive::Extract(linked, (dir / "out-link").string(), 0, nullptr, nullptr);
    Check(error.empty() && fs::exists(dir / "out-link/pack/a.png") &&
              !fs::exists(fs::symlink_status(dir / "out-link/pack/link")),
          "a link is skipped (" + error + ")");

    // The size cap
    error = Archive::Extract(pack, (dir / "out-cap").string(), 1000, nullptr, nullptr);
    Check(error == "The archive is too large", "the size cap stops it (" + error + ")");

    // A downloaded game's (max_files): what it says is looked at before anything is written
    const auto say = [&](const char* name, std::size_t files, uint32_t size) {
        std::vector<Item> items;
        for (std::size_t i = 0; i < files; i++) {
            items.push_back({"f" + std::to_string(i), "data"});
        }
        const std::string path = (dir / name).string();
        MakeZip(path, items);
        std::string bytes = Read(path);
        for (std::size_t at = 0; size != 0 && (at = bytes.find("PK\x01\x02", at)) != std::string::npos; at += 4) {
            for (int b = 0; b < 4; b++) {
                bytes[at + 24 + b] = static_cast<char>(size >> (8 * b)); // the directory's unpacked size
            }
        }
        std::ofstream(path, std::ios::binary) << bytes;
        return path;
    };
    const auto empty = [&](const char* name) { return !fs::exists(dir / name) || fs::is_empty(dir / name); };
    error = Archive::Extract(say("fine.zip", 3, 0), (dir / "out-fine").string(), 1000, nullptr, nullptr, 3);
    Check(error.empty() && Read(dir / "out-fine/f2") == "data", "a game's archive unpacks (" + error + ")");
    error = Archive::Extract(say("many.zip", 4, 0), (dir / "out-many").string(), 1000, nullptr, nullptr, 3);
    Check(error == "The archive is too large" && empty("out-many"), "too many files (" + error + ")");
    error = Archive::Extract(say("huge.zip", 2, 600), (dir / "out-huge").string(), 1000, nullptr, nullptr, 3);
    Check(error == "The archive is too large" && empty("out-huge"), "too large, all files together (" + error + ")");
    error = Archive::Extract(say("drive.zip", 400, 0xFFFFFFF0u), (dir / "out-drive").string(), UINT64_MAX, nullptr,
                             nullptr, 500);
    Check(error == "Not enough free space to unpack" && empty("out-drive"), "1.6 TB on this drive (" + error + ")");
    error = Archive::Extract(say("lies.zip", 1, 2), (dir / "out-lies").string(), 1000, nullptr, nullptr, 3);
    Check(!error.empty(), "holds more than it says (" + error + ")");

    // Cancel
    std::atomic_bool cancel{true};
    error = Archive::Extract(pack, (dir / "out-cancel").string(), 0, &cancel, nullptr);
    Check(error == "Cancelled", "Cancel stops it (" + error + ")");

    // Not an archive
    {
        std::ofstream f(dir / "plain.bin", std::ios::binary);
        f << "not an archive at all";
    }
    error = Archive::Extract((dir / "plain.bin").string(), (dir / "out-plain").string(), 0, nullptr, nullptr);
    Check(error == "The download is not a zip, 7z or rar archive", "a plain file is refused (" + error + ")");

    // A 7z header: opened only where libarchive is (else Azahar's "Unsupported Archive")
    {
        std::ofstream f(dir / "fake.7z", std::ios::binary);
        const unsigned char h[] = {'7', 'z', 0xBC, 0xAF, 0x27, 0x1C, 0, 4};
        f.write(reinterpret_cast<const char*>(h), sizeof(h));
    }
    error = Archive::Extract((dir / "fake.7z").string(), (dir / "out-7z").string(), 0, nullptr, nullptr);
    if (!Archive::Opens(Archive::Kind::SevenZip)) {
        Check(error == Archive::kUnsupported, "7z without libarchive: " + error);
    } else {
        Check(!error.empty(), "a broken 7z fails through libarchive (" + error + ")");
    }

    fs::remove_all(dir);
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
