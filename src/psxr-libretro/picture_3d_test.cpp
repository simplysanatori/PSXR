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
  CHECK(run(crash, 950, 30));   // half a second of the game
  CHECK(run(crash, 0, 40 * 60)); // a video, a menu
  for (int i = 0; i < 6; i++)
  {
    CHECK(run(crash, 900, 60 * 60));
    CHECK(run(crash, 0, 30 * 60));
  }
  CHECK(run(crash, 0, 60 * 60 * 60)); // an hour in a 2D menu: still a 3D game
  Rule scene;                         // a 2D game's 3D scene
  CHECK(run(scene, 900, 60 * 60));
  CHECK(run(scene, 0, 50 * 60));
  CHECK(!run(scene, 0, 11 * 60));
  Rule tunnel; // Castlevania's prologue: minutes of 2D, then 30 seconds before a 3D tunnel, then 2D
  CHECK(!run(tunnel, 0, 200 * 60));
  CHECK(!run(tunnel, 950, 30 * 60));
  CHECK(!run(tunnel, 0, 20 * 60 * 60));
  CHECK(!run(tunnel, 950, 60 * 60));
  Rule rpg; // battles in 3D between 2D fields
  CHECK(!run(rpg, 100, 60 * 60));
  CHECK(run(rpg, 900, 20 * 60));
  CHECK(run(rpg, 100, 50 * 60));
  Rule racer; // a sky and a dashboard in 2D
  CHECK(!run(racer, 600, 29));
  CHECK(run(racer, 600, 1));
  CHECK(run(racer, 400, 5 * 60 * 60)); // neither: stays
  Rule castle; // 3D pieces behind and between the tiles
  CHECK(!run(castle, 500, 20 * 60 * 60));
  for (int i = 0; i < 200; i++) // a spinning logo now and then
  {
    CHECK(!run(castle, 700, 20));
    CHECK(!run(castle, 100, 90));
  }
}

int main()
{
  TestShare();
  TestRule();
  std::printf("picture_3d: %d failed\n", s_failures);
  return s_failures == 0 ? 0 : 1;
}
