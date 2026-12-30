// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// psxr_bios_choice.h unit tests: a BIOS folder with PS1, PS2 and other consoles' files. Exit code 0 when all pass.

#include "core/psxr_bios_choice.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace PSXRBios;

static int s_failures = 0;

#define CHECK(cond)                                                                                                    \
  do                                                                                                                   \
  {                                                                                                                    \
    if (!(cond))                                                                                                       \
    {                                                                                                                  \
      s_failures++;                                                                                                    \
      std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                           \
    }                                                                                                                  \
  } while (0)

static constexpr int SYSTEM = 0, PLAYER = 1;

static File Ps1(Region region, int priority = 5, int folder = SYSTEM)
{
  return {true, false, true, region, priority, folder};
}

static File Ps2(Region region, bool known = true, int folder = SYSTEM)
{
  return {known, true, true, region, 100, folder};
}

/// As BIOS::FindBIOSImage walks the files: the index of the one it takes, -1 none. Both ways round, since a folder
/// lists its files in any order.
static int Choose(const std::vector<File>& files)
{
  const auto walk = [&files](bool backwards) {
    int best = -1;
    for (size_t n = 0; n < files.size(); n++)
    {
      const int i = static_cast<int>(backwards ? files.size() - 1 - n : n);
      if (Usable(files[i]) && (best < 0 || Better(files[i], files[best])))
        best = i;
    }
    return best;
  };
  const int forward = walk(false);
  CHECK(forward == walk(true));
  return forward;
}

int main()
{
  const File modded{false, false, true, Region::Other, 0, SYSTEM};  // a PS1 BIOS the table doesn't know
  const File saturn{false, false, false, Region::Other, 0, SYSTEM}; // 512 KB too, as a PS2's rom1

  // The tester's folder: a PS1 and a PS2 BIOS together in the player's BIOS folder.
  CHECK(Choose({Ps2(Region::Same, true, PLAYER), Ps1(Region::Same, 5, PLAYER)}) == 1);
  // A PS2 one never goes before a PS1 one, and only stands in when the regions are the same.
  CHECK(Choose({Ps2(Region::Same), Ps1(Region::Same, 50, PLAYER)}) == 1);
  CHECK(Choose({Ps2(Region::Same), Ps1(Region::Other, 20, PLAYER)}) == 1);
  CHECK(Choose({Ps2(Region::Same), modded}) == 1);
  CHECK(Choose({Ps2(Region::Same)}) == 0);
  CHECK(Choose({Ps2(Region::Other)}) == -1);
  CHECK(Choose({Ps2(Region::Other, false)}) == -1);
  CHECK(Choose({Ps2(Region::Same, false)}) == 0); // not in the table, its version says enough
  CHECK(Choose({Ps2(Region::Any, true), Ps2(Region::Same, false, PLAYER)}) == 1);

  CHECK(Ps2Fits('A', 'A') == Region::Same && Ps2Fits('E', 'E') == Region::Same && Ps2Fits('J', 'J') == Region::Same);
  CHECK(Ps2Fits('A', 'J') == Region::Any && Ps2Fits('A', 'E') == Region::Any);
  CHECK(Ps2Fits('J', 'E') == Region::Other);
  CHECK(Ps2Fits('J', 'A') == Region::Other && Ps2Fits('E', 'A') == Region::Other && Ps2Fits('E', 'J') == Region::Other);
  CHECK(Ps2Fits(0, 'A') == Region::Other);
  const std::string version = std::string("...0160A20020207 0160QX20020207 0160EC20011004\0", 48);
  CHECK(Ps2Letter(version.data(), version.size()) == 'E');
  CHECK(Ps2Letter(version.data(), 40) == 0);

  // The game's region, wherever it is; then the system folder; then the table's order.
  CHECK(Choose({Ps1(Region::Other), Ps1(Region::Same, 50, PLAYER)}) == 1);
  CHECK(Choose({Ps1(Region::Same, 5, PLAYER), Ps1(Region::Same, 10, SYSTEM)}) == 1);
  CHECK(Choose({Ps1(Region::Same, 50), Ps1(Region::Same, 5)}) == 1);
  // A PS1 BIOS of another region is still one.
  CHECK(Choose({Ps1(Region::Other), saturn}) == 0);

  // Files that only have the size.
  CHECK(Choose({saturn}) == -1);
  CHECK(Choose({saturn, modded}) == 1);
  CHECK(Choose({modded, Ps1(Region::Other, 5, PLAYER)}) == 1);
  CHECK(Choose({}) == -1);

  std::string image(PS1_SIZE, '\0');
  CHECK(!HasStamp(image.data(), image.size()));
  std::memcpy(&image[STAMP_OFFSET], STAMP, sizeof(STAMP) - 1);
  CHECK(HasStamp(image.data(), image.size()));
  CHECK(!HasStamp(image.data(), STAMP_OFFSET));

  std::printf("%s\n", s_failures ? "FAILED" : "psxr_bios_choice_test: all passed");
  return s_failures ? 1 : 0;
}
