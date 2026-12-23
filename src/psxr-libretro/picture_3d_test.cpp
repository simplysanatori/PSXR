// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// picture_3d.h unit tests. No framework: exit code 0 when all pass.

#include "picture_3d.h"

#include <cstdio>

using namespace Picture3D;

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

static void Quad(Share& s, int x0, int y0, int x1, int y1)
{
  s.Add3D(x0, y0, x1, y0, x0, y1);
  s.Add3D(x0, y1, x1, y0, x1, y1);
}

static bool Near(int v, int want)
{
  return v >= want - 25 && v <= want + 25;
}

static void TestShare()
{
  Share s;
  s.Begin(320, 240);
  CHECK(s.Permille() == 0);
  Quad(s, 0, 0, 320, 240);
  CHECK(Near(s.Permille(), 1000));
  s.Add2D(0, 0, 320, 120);
  CHECK(Near(s.Permille(), 500));
  s.Begin(320, 240);
  Quad(s, 160, 0, 320, 240);
  Quad(s, 160, 0, 320, 240); // drawn over itself: no more of the picture
  CHECK(Near(s.Permille(), 500));
  s.Begin(368, 224);
  for (int y = 0; y < 224; y += 4) // a surface in many small triangles
    for (int x = 0; x < 184; x += 4)
      Quad(s, x, y, x + 4, y + 4);
  CHECK(Near(s.Permille(), 500));
  s.Begin(320, 240);
  Quad(s, -4000, -4000, -10, -10); // off the screen
  Quad(s, 330, 0, 900, 240);
  CHECK(s.Permille() == 0);
  CHECK(s.Draws() == 4);
  s.Begin(320, 240);
  Quad(s, 320, 240, 0, 0); // wound the other way
  CHECK(Near(s.Permille(), 1000));
}

static void TestRule()
{
  const auto run = [](Rule& r, int permille, int frames, bool played = true) {
    bool is_3d = r.Is3D();
    for (int i = 0; i < frames; i++)
      is_3d = r.Add(permille, played);
    return is_3d;
  };
  Rule crash;
  CHECK(!run(crash, 0, 90 * 60, false)); // logos, a video
  CHECK(!run(crash, 950, 8 * 60 - 1));
  CHECK(run(crash, 950, 1));
  CHECK(run(crash, 0, 4 * 60 * 60)); // a menu
  CHECK(!crash.Known());
  CHECK(run(crash, 900, 51 * 60));
  CHECK(!crash.Known()); // 59 seconds of it
  CHECK(run(crash, 900, 60) && crash.Known());
  CHECK(run(crash, 0, 60 * 60 * 60)); // an hour in a 2D menu: still a 3D game
  Rule cuts; // a black frame between two shots of the camera
  for (int i = 0; i < 6; i++)
  {
    run(cuts, 900, 2 * 60);
    run(cuts, 0, 10);
  }
  CHECK(cuts.Is3D());
  Rule scene; // a 2D game's 3D scene
  CHECK(run(scene, 900, 20 * 60));
  CHECK(run(scene, 0, 20 * 60 * 60 - 1));
  CHECK(!run(scene, 0, 1));
  Rule race; // Gran Turismo: a race, its pause, its replay and the menu after it, each a few seconds
  for (int i = 0; i < 5; i++)
  {
    CHECK(!run(race, 790, 4 * 60));
    run(race, 350, 5 * 60);
  }
  for (int i = 0; i < 5; i++)
  {
    run(race, 790, 4 * 60);
    run(race, 350, 5 * 60);
  }
  CHECK(race.Is3D());
  Rule rpg; // Final Fantasy VII: battles in 3D between 2D fields, however long the first field
  CHECK(!run(rpg, 100, 20 * 60 * 60));
  CHECK(!run(rpg, 720, 7 * 60));
  CHECK(run(rpg, 720, 60));
  CHECK(run(rpg, 100, 15 * 60 * 60));
  for (int i = 0; i < 3; i++) // 8 to begin with, 20 a battle
  {
    CHECK(run(rpg, 720, 20 * 60));
    CHECK(run(rpg, 30, 3 * 60 * 60));
  }
  CHECK(rpg.Known());
  CHECK(run(rpg, 30, 60 * 60 * 60));
  Rule tunnel; // Castlevania's prologue: 30 seconds before a 3D tunnel, the share as it was
  CHECK(!run(tunnel, 0, 5 * 60 * 60));
  for (const int s : {339, 439, 548, 613, 607, 579, 412, 525, 610, 622, 622, 579, 595, 611, 528,
                      582, 700, 613, 599, 575, 733, 618, 394, 543, 671})
    CHECK(!run(tunnel, s, 60));
  Rule castle; // 3D pieces behind and between the tiles
  CHECK(!run(castle, 580, 20 * 60 * 60));
  for (int i = 0; i < 200; i++) // a spinning logo now and then
  {
    CHECK(!run(castle, 700, 4 * 60));
    CHECK(!run(castle, 100, 20 * 60));
  }
  CHECK(!castle.Known());
}

int main()
{
  TestShare();
  TestRule();
  std::printf("picture_3d: %d failed\n", s_failures);
  return s_failures == 0 ? 0 : 1;
}
