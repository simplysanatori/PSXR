// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// psxr-disc-patch: disc_patch.h from the command line, for checking patches on desktop copies.
//
//   psxr-disc-patch apply GAME PATCH RESTORE [--format NAME] [--cancel-at PERCENT]
//   psxr-disc-patch remove GAME RESTORE [--cancel-at PERCENT]
//   psxr-disc-patch detect PATCH
//   psxr-disc-patch sectors BIN [COUNT]   EDC/ECC worked out again for the first COUNT Mode 2
//                                         Form 1 sectors, compared with the image's own
//
// GAME is a .cue, .bin or .iso. --cancel-at sets the cancel flag once progress reaches PERCENT.
// Exit 0 on Ok, 1 on any other result, 2 on bad arguments.

#include "vr/mods/disc_patch.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace PSXR::VR::Mods::DiscPatch;

namespace {

const char* StatusName(Result::Status s) {
    switch (s) {
    case Result::Status::Ok:
        return "Ok";
    case Result::Status::Unsupported:
        return "Unsupported";
    case Result::Status::OtherVersion:
        return "OtherVersion";
    case Result::Status::Damaged:
        return "Damaged";
    case Result::Status::Failed:
        return "Failed";
    case Result::Status::Cancelled:
        return "Cancelled";
    case Result::Status::AlreadyApplied:
        return "AlreadyApplied";
    }
    return "?";
}

const char* FormatName(Format f) {
    switch (f) {
    case Format::Tkpb:
        return "tkp";
    case Format::Ips:
        return "ips";
    case Format::Bps:
        return "bps";
    case Format::Ppf:
        return "ppf";
    case Format::Xdelta:
        return "xdelta";
    default:
        return "unknown";
    }
}

int Usage() {
    std::fprintf(stderr, "usage: psxr-disc-patch apply GAME PATCH RESTORE [--format NAME] [--cancel-at PERCENT]\n"
                         "       psxr-disc-patch remove GAME RESTORE [--cancel-at PERCENT]\n"
                         "       psxr-disc-patch detect PATCH\n"
                         "       psxr-disc-patch sectors BIN [COUNT]\n");
    return 2;
}

int Report(const Result& r) {
    std::printf("\nresult: %s%s%s\n", StatusName(r.status), r.error.empty() ? "" : " - ", r.error.c_str());
    return r.status == Result::Status::Ok ? 0 : 1;
}

int Sectors(const std::string& path, long count) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "can't open %s\n", path.c_str());
        return 1;
    }
    static const uint8_t sync[12] = {0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};
    std::vector<uint8_t> s(2352), fixed(2352);
    long form1 = 0, same = 0, other = 0, lba = 0;
    while ((count <= 0 || form1 < count) && in.read(reinterpret_cast<char*>(s.data()), 2352)) {
        if (std::memcmp(s.data(), sync, 12) == 0 && s[15] == 2 && (s[18] & 0x20) == 0) {
            fixed = s;
            std::memset(fixed.data() + 2072, 0, 2352 - 2072);
            FixForm1Sector(fixed.data());
            form1++;
            if (fixed == s) {
                same++;
            } else if (other++ < 5) {
                std::printf("sector %ld: EDC/ECC differ\n", lba);
            }
        }
        lba++;
    }
    std::printf("%ld sectors read, %ld Mode 2 Form 1, %ld with the same EDC/ECC, %ld different\n", lba, form1, same,
                other);
    return other == 0 && form1 > 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        return Usage();
    }
    const std::string cmd = argv[1];
    std::vector<std::string> pos;
    Format format = Format::Unknown;
    int cancel_at = -1;
    for (int i = 2; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--format" && i + 1 < argc) {
            format = FromName(argv[++i]);
        } else if (a == "--cancel-at" && i + 1 < argc) {
            cancel_at = std::atoi(argv[++i]);
        } else {
            pos.push_back(a);
        }
    }
    std::atomic_bool cancel{false};
    int last = -1;
    const Progress progress = [&](int percent) {
        if (percent / 10 != last / 10 || percent == 100) {
            std::printf("%d%% ", percent);
            std::fflush(stdout);
        }
        last = percent;
        if (cancel_at >= 0 && percent >= cancel_at && !cancel) {
            std::printf("[cancel] ");
            cancel = true;
        }
    };
    if (cmd == "detect" && pos.size() == 1) {
        std::printf("%s\n", FormatName(Detect(pos[0])));
        return 0;
    }
    if (cmd == "sectors" && (pos.size() == 1 || pos.size() == 2)) {
        return Sectors(pos[0], pos.size() == 2 ? std::atol(pos[1].c_str()) : 0);
    }
    if (cmd == "apply" && pos.size() == 3) {
        return Report(Apply(Image{pos[0], {}}, pos[1], format, pos[2], progress, &cancel));
    }
    if (cmd == "remove" && pos.size() == 2) {
        return Report(Remove(Image{pos[0], {}}, pos[1], progress, &cancel));
    }
    return Usage();
}
