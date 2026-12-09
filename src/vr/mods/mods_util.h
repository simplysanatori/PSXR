// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: what the downloads, the catalogue and the patches share. Azahar VR has these in its
// common/ (atomic_file, GlobMatch) and uses CryptoPP for SHA-256; PSXR has neither on Android, so
// they are here, small.

#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace PSXR::VR::Mods {

/// SHA-256, lower-case hex.
class Sha256 {
public:
    Sha256();
    void Update(const void* data, std::size_t size);
    std::string HexDigest();

private:
    void Block(const uint8_t* p);
    uint32_t h[8];
    uint8_t buf[64];
    std::size_t used = 0;
    uint64_t total = 0;
};

std::string TextSha256(std::string_view text);
/// Of a file; "" when it cannot be read, or `cancel` was set (then `*cancelled`).
std::string FileSha256(const std::string& path, const std::atomic_bool* cancel = nullptr,
                       bool* cancelled = nullptr);

/// '*' any text, '?' one character, case-insensitive (Azahar's Mods::GlobMatch).
bool GlobMatch(std::string_view pattern, std::string_view text);

std::string Lower(std::string s);
std::string Upper(std::string s);
std::string Trim(std::string_view s);

/// The whole file, or nullopt; at most `max_bytes`.
std::optional<std::string> ReadFile(const std::string& path, std::size_t max_bytes = 64u << 20);
/// Written next to `path`, then renamed over it (Azahar's Common::WriteFileAtomic).
bool WriteFileAtomic(const std::string& path, std::string_view data);

/// "Section/Key"-free names: no folder part, no control characters, not "." or "..".
bool SafeName(std::string_view name);

/// "YYYY-MM-DD" from "YYYY-MM-DD", "YYYY-MM" or an ISO 8601 time; nullopt otherwise.
std::optional<std::string> ParseIsoDate(std::string_view text);

} // namespace PSXR::VR::Mods
