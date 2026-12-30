// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// PSXR: which BIOS file a PS1 game starts with, from the frontend's system folder and the player's own BIOS folder
// (PCSX2's, where the PS2 ones are too). No DuckStation types: tested on its own (psxr-libretro/bios_choice_test.cpp).

#pragma once

#include <cstddef>
#include <cstring>

namespace PSXRBios {

inline constexpr size_t PS1_SIZE = 0x80000;

/// Every Sony PS1 BIOS has it at this offset. PS2 ones too, so it only counts at a PS1 BIOS's size.
inline constexpr char STAMP[] = "Sony Computer Entertainment Inc.";
inline constexpr size_t STAMP_OFFSET = 0x108;

/// The BIOS's region against the game's: `Any` is a PS1 BIOS the table gives no region (OpenBIOS), or a PS2 one of
/// another region that starts the game too (Ps2Fits).
enum class Region
{
  Other,
  Any,
  Same
};

struct File
{
  bool known = false; ///< its hash is in the table
  bool ps2 = false;   ///< a PS2 console's: 4 MB, not a PS1 BIOS's 512 KB
  bool stamp = false; ///< STAMP is where it belongs
  Region region = Region::Other;
  int priority = 0; ///< the table's, lower is better
  int folder = 0;   ///< 0 the system folder, 1 the player's BIOS folder
};

inline bool HasStamp(const void* data, size_t size)
{
  return size >= STAMP_OFFSET + sizeof(STAMP) - 1 &&
         std::memcmp(static_cast<const char*>(data) + STAMP_OFFSET, STAMP, sizeof(STAMP) - 1) == 0;
}

/// A PS2 BIOS's region letter, from its version ("0160AC20020207": A is America, E Europe, J Japan); 0 without one.
inline char Ps2Letter(const void* data, size_t size)
{
  static constexpr char SHAPE[] = "0000AC00000000"; // 0 a digit, A a letter, C one of C, D and Z
  static constexpr size_t LENGTH = sizeof(SHAPE) - 1;
  const char* const p = static_cast<const char*>(data);
  for (size_t at = 0; at + LENGTH <= size; at++)
  {
    size_t n = 0;
    for (; n < LENGTH; n++)
    {
      const char c = p[at + n];
      if (SHAPE[n] == '0' ? (c < '0' || c > '9') :
          SHAPE[n] == 'A' ? (c < 'A' || c > 'Z') :
                            (c != 'C' && c != 'D' && c != 'Z'))
      {
        break;
      }
    }
    if (n == LENGTH)
      return p[at + 4];
  }
  return 0;
}

/// Whether a PS2 BIOS (its letter) starts a PS1 game (its region's letter). Tried: an American one starts every
/// region's games; a Japanese and a European one start their own region's and stay on a black screen with the others.
inline Region Ps2Fits(char bios, char game)
{
  if (bios == game)
    return Region::Same;
  return (bios == 'A') ? Region::Any : Region::Other;
}

/// A file of the right size that is neither known nor stamped is something else (a Saturn BIOS, a PS2's rom1).
inline bool Usable(const File& f)
{
  if (f.ps2)
    return f.region != Region::Other;
  return f.known || f.stamp;
}

/// `a` before `b`: a PS1's own (one of another region runs the game too), a known one, the game's region, the system
/// folder, then the table's order.
inline bool Better(const File& a, const File& b)
{
  if (a.ps2 != b.ps2)
    return !a.ps2;
  if (a.ps2 && a.region != b.region)
    return a.region == Region::Same;
  if (a.known != b.known)
    return a.known;
  const bool a_fits = a.region != Region::Other, b_fits = b.region != Region::Other;
  if (a_fits != b_fits)
    return a_fits;
  if (a.folder != b.folder)
    return a.folder < b.folder;
  return a.priority < b.priority;
}

} // namespace PSXRBios
