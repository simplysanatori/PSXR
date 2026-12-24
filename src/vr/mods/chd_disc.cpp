// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/mods/chd_disc.h"

#include <cstdint>
#include <cstring>
#include <vector>

#include <libchdr/chd.h>

#include "vr/shell/disc_id.h"

namespace PSXR::VR::Mods {

namespace {

constexpr uint32_t kSector = 2048;
constexpr uint32_t kRawSector = 2352;
constexpr uint8_t kSync[12] = {0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00};

std::string Lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

/// A CHD's units as disc sectors: a CD's frames (2352 bytes of sector, then subcode) with the user
/// data after the sync and header (Mode 1: 16 bytes, Mode 2 Form 1: 24), or a DVD's 2048 bytes.
class ChdSectors final : public Games::DiscSectors {
public:
    ~ChdSectors() override {
        if (chd) {
            chd_close(chd);
        }
    }

    bool Open(const std::string& path, std::string* why) {
        if (const chd_error e = chd_open(path.c_str(), CHD_OPEN_READ, nullptr, &chd); e != CHDERR_NONE) {
            chd = nullptr;
            *why = std::string("libchdr: ") + chd_error_string(e);
            return false;
        }
        const chd_header* h = chd_get_header(chd);
        hunk_bytes = h->hunkbytes;
        unit_bytes = h->unitbytes;
        if (unit_bytes == 0 || hunk_bytes == 0 || hunk_bytes % unit_bytes != 0 ||
            (unit_bytes != kSector && unit_bytes < kRawSector)) {
            *why = "the CHD's units are no disc sectors";
            return false;
        }
        hunk.resize(hunk_bytes);
        total_units = static_cast<uint64_t>(h->totalhunks) * (hunk_bytes / unit_bytes);
        // Where LBA 0 is: track 1's first frame, or after its pregap when the pregap's frames are
        // in the file (CHT2's PGTYPE "V...")
        for (const uint32_t first : {0u, 150u}) {
            lba0 = first;
            uint8_t pvd[kSector];
            if (Read(16, pvd) && pvd[0] == 1 && std::memcmp(pvd + 1, "CD001", 5) == 0) {
                return true;
            }
        }
        *why = "no ISO9660 volume in the CHD";
        return false;
    }

    bool Read(uint32_t lba, uint8_t* out) override {
        const uint64_t unit = static_cast<uint64_t>(lba) + lba0;
        if (unit >= total_units) {
            return false;
        }
        const uint32_t per_hunk = hunk_bytes / unit_bytes;
        const uint32_t hunk_no = static_cast<uint32_t>(unit / per_hunk);
        if (hunk_no != cached) {
            if (chd_read(chd, hunk_no, hunk.data()) != CHDERR_NONE) {
                cached = UINT32_MAX;
                return false;
            }
            cached = hunk_no;
        }
        const uint8_t* u = hunk.data() + static_cast<std::size_t>(unit % per_hunk) * unit_bytes;
        uint32_t offset = 0;
        if (unit_bytes >= kRawSector && std::memcmp(u, kSync, sizeof(kSync)) == 0) {
            offset = u[15] == 2 ? 24 : 16;
        }
        std::memcpy(out, u + offset, kSector);
        return true;
    }

private:
    chd_file* chd = nullptr;
    uint32_t hunk_bytes = 0, unit_bytes = 0;
    uint64_t total_units = 0;
    uint32_t lba0 = 0;
    std::vector<uint8_t> hunk;
    uint32_t cached = UINT32_MAX;
};

} // namespace

std::string ChdSerial(const std::string& game_path, std::string* how) {
    std::string why;
    const std::string file = Games::DiscFileOf(game_path);
    const auto dot = file.find_last_of('.');
    if (file.empty() || dot == std::string::npos || Lower(file.substr(dot + 1)) != "chd") {
        why = "not a CHD";
    } else {
        ChdSectors disc;
        if (disc.Open(file, &why)) {
            const Games::DiscId id = Games::ReadDiscIdFrom(disc);
            why = id.how;
            if (how) {
                *how = id.how;
            }
            return id.serial;
        }
    }
    if (how) {
        *how = why;
    }
    return {};
}

std::unique_ptr<Games::DiscSectors> OpenChdSectors(const std::string& path, std::string* why) {
    auto disc = std::make_unique<ChdSectors>();
    if (!disc->Open(path, why)) {
        return nullptr;
    }
    return disc;
}

} // namespace PSXR::VR::Mods
