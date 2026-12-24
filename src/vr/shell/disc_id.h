// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// PSXR shell: which game a file is, from the disc itself. PS1 and PS2 discs name their boot file in
// SYSTEM.CNF (BOOT on PS1, BOOT2 on PS2: "cdrom0:\SLUS_209.46;1"); PSP discs have PSP_GAME/PARAM.SFO
// with DISC_ID ("ULUS10041"), and a PBP carries its PARAM.SFO in its header. Both become the serial
// as Redump writes it: SLUS-20946, ULUS-10041. Read from ISO9660 in .iso (2048-byte sectors), raw
// .bin / .img (2352-byte sectors, Mode 1 or Mode 2), the first data file of a .cue, the first disc of
// an .m3u, .cso (CISO, deflate blocks) and .pbp. A .chd is compressed: no serial, but its metadata
// says CD or DVD. No XR, Vulkan or emulator code here.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace PSXR::VR::Games {

enum class DiscSystem : uint8_t { Unknown, PS1, PS2, PSP };

const char* DiscSystemName(DiscSystem system); ///< "PS1", "PS2", "PSP", ""

struct DiscId {
    std::string serial;  ///< "SLUS-20946"; empty: none found
    DiscSystem system = DiscSystem::Unknown;
    /// Where the serial came from ("SYSTEM.CNF BOOT2"), or why there is none (for the log).
    std::string how;
    /// .chd only: the disc is a CD (true) or a DVD (false); unknown otherwise.
    bool chd_known = false;
    bool chd_cd = false;
};

/// Reads the serial and the console from a game file (see above). Never throws; a file it can't
/// read gives an empty serial and the reason in `how`.
DiscId ReadDiscId(const std::string& path);

/// 2048-byte user data of a disc's sector, whatever the file stores per sector: for a reader of
/// another format (the mods' CHD reader, vr/mods/chd_disc.h) to use the ISO9660 walk below.
class DiscSectors {
public:
    virtual ~DiscSectors() = default;
    virtual bool Read(uint32_t lba, uint8_t* out) = 0;
};
/// The serial and the console of such a volume (PARAM.SFO, SYSTEM.CNF, UMD_DATA.BIN).
DiscId ReadDiscIdFrom(DiscSectors& disc);
/// PSXR achievements: the sectors of an .iso, .bin, .img or .cso (a .chd's: vr/mods/chd_disc.h);
/// null: none there, `why` says so.
std::unique_ptr<DiscSectors> OpenDiscSectors(const std::string& path, std::string* why);
/// PSXR achievements: where a file of such a volume is ("PSP_GAME/PARAM.SFO", any case).
bool FindDiscFile(DiscSectors& disc, const std::string& path, uint32_t* lba, uint32_t* size);
/// The disc file a game file leads to, as ReadDiscId follows it: a .cue's first FILE, an .m3u's
/// first disc (nested up to twice); the path itself for anything else; "" when a playlist names
/// none.
std::string DiscFileOf(const std::string& path);

/// "cdrom0:\SLUS_209.46;1", "cdrom:SCUS_949.00;1", "SLES_123.45" -> "SLUS-20946"... Empty when
/// it doesn't look like a serial.
std::string SerialFromBootPath(const std::string& boot);
/// "ULUS10041" -> "ULUS-10041" (four letters, then the number). Empty when not a serial.
std::string SerialFromDiscId(const std::string& disc_id);

/// SYSTEM.CNF's text: the serial and PS1 (BOOT) or PS2 (BOOT2).
bool ParseSystemCnf(const std::string& text, std::string* serial, DiscSystem* system);

/// A PARAM.SFO's value for a key (string or integer as text); false when it has none.
bool ParamSfoValue(const std::vector<uint8_t>& sfo, const std::string& key, std::string* value);

/// The file the game key falls back to: its name without folder and extension.
std::string FileStem(const std::string& path);

} // namespace PSXR::VR::Games
