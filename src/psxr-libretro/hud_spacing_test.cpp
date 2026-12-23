// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// Unit tests for core/psxr_hud_spacing.h (HUD Spacing in Immersive). Exit code 0: all passed.

#include "core/psxr_hud_spacing.h"

#include <cstdio>
#include <vector>

using namespace PSXRHudSpacing;
using What = Pieces::What;

static int s_failed = 0;
#define CHECK(x) \
  do \
  { \
    if (!(x)) \
    { \
      std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); \
      s_failed++; \
    } \
  } while (0)

namespace {

constexpr float W = 320.0f, H = 240.0f;

struct Draw
{
  bool is_3d;
  Rect r;
  u64 key;
  bool upright = true;
};

Draw T() { return {true, {}, 0}; }
Draw P(float l, float t, float r, float b, u64 key = 1) { return {false, {l, t, r, b}, key}; }

Draw Slant(float l, float t, float r, float b, u64 key = 8) { return {false, {l, t, r, b}, key, false}; }

/// One game frame: what each 2D piece was taken for as it was drawn.
std::vector<What> Frame(Pieces& p, const std::vector<Draw>& draws)
{
  std::vector<What> out;
  for (const Draw& d : draws)
  {
    if (d.is_3d)
      p.Add3D();
    else
      out.push_back(p.Add(d.r, d.key, d.upright, W, H));
  }
  p.EndFrame(W, H);
  return out;
}

/// The same frame twice: the second time each piece is known.
std::vector<What> Settled(const std::vector<Draw>& draws)
{
  Pieces p;
  Frame(p, draws);
  return Frame(p, draws);
}

bool All(const std::vector<What>& w, What what)
{
  for (const What x : w)
    if (x != what)
      return false;
  return !w.empty();
}

} // namespace

int main()
{
  // Scales: Azahar VR's.
  CHECK(ScaleForSpacing(100) == 1.0f);
  CHECK(ScaleForSpacing(0) == kZeroScale);
  CHECK(ScaleForSpacing(150) == 1.5f);
  CHECK(ScaleForSpacing(400) == 1.5f && ScaleForSpacing(-3) == kZeroScale);
  CHECK(ScaleForFrame(50, 0.0f) == 0.5f && ScaleForFrame(50, 1.0f) == 1.0f && ScaleForFrame(50, 0.5f) == 0.75f);
  CHECK(ScaleForFrame(100, 0.3f) == 1.0f);

  // A gauge over the 3D moves; a sky before it and a sprite between don't.
  {
    const auto w = Settled({P(0, 0, 256, 240), P(256, 0, 320, 240), T(), P(100, 100, 120, 120, 2), T(), P(10, 10, 60, 20, 3)});
    CHECK(w[0] == What::World && w[1] == What::World && w[2] == What::World && w[3] == What::Moves);
  }
  // The first frame isn't known: nothing before the 3D's end is taken for the HUD later on.
  {
    Pieces p;
    Frame(p, {T(), T(), P(10, 10, 20, 20)});
    const auto w = Frame(p, {P(0, 0, 50, 50, 9), T(), P(60, 60, 70, 70, 9), T(), P(10, 10, 20, 20)});
    CHECK(w[0] == What::World && w[1] == What::World && w[2] == What::Moves);
  }
  // One 3D draw fewer than in the last frame: the HUD is still the HUD, and one more doesn't make a new sprite one.
  {
    Pieces p;
    const std::vector<Draw> a = {T(), T(), T(), P(10, 10, 60, 20, 3)}, b = {T(), T(), P(10, 10, 60, 20, 3)};
    Frame(p, a);
    CHECK(All(Frame(p, b), What::Moves));
    CHECK(All(Frame(p, a), What::Moves));
  }
  // A counter's digit changes its texture's place, not its palette, and a gauge its length: the same pieces.
  {
    Pieces p;
    Frame(p, {T(), P(10, 10, 60, 20, 3)});
    CHECK(All(Frame(p, {T(), P(10, 10, 20, 20, 3)}), What::Moves));
  }
  // A text box: corners, sides and letters on it, none at an edge: all move.
  {
    std::vector<Draw> box = {T()};
    for (int x = 40; x < 280; x += 16)
      for (int y = 160; y < 224; y += 16)
        box.push_back(P(x, y, x + 16, y + 16));
    for (int x = 56; x < 264; x += 8)
      box.push_back(P(x, 170, x + 8, 178, 5));
    CHECK(All(Settled(box), What::Moves));
  }
  // The same with a corner on one edge: all move, none is left there.
  {
    std::vector<Draw> box = {T()};
    for (int x = 0; x < 160; x += 16)
      for (int y = 176; y < 240; y += 16)
        box.push_back(P(x, y, x + 16, y + 16));
    CHECK(All(Settled(box), What::Moves));
  }
  // As wide as the picture: the box and its letters stay, a gauge away from it moves.
  {
    std::vector<Draw> box = {T()};
    for (int x = 0; x < 320; x += 32)
      box.push_back(P(x, 180, x + 32, 240));
    box.push_back(P(20, 200, 28, 208, 5));
    box.push_back(P(20, 20, 100, 28, 6));
    const auto w = Settled(box);
    CHECK(w[0] == What::Whole && w[9] == What::Whole && w[10] == What::Whole && w[11] == What::Moves);
  }
  // Borders above and below, and a fade of two strips: they stay, the gauge under the fade still moves.
  {
    const auto w = Settled({T(), P(20, 20, 100, 28, 6), P(0, 0, 320, 16), P(0, 224, 320, 240), P(0, 0, 256, 240, 7), P(256, 0, 320, 240, 7)});
    CHECK(w[0] == What::Moves);
    for (int i = 1; i < 5; i++)
      CHECK(w[i] == What::Whole);
  }
  // A fade that starts: whole at once.
  {
    Pieces p;
    Frame(p, {T(), P(20, 20, 100, 28, 6)});
    const auto w = Frame(p, {T(), P(20, 20, 100, 28, 6), P(0, 0, 320, 240, 7)});
    CHECK(w[0] == What::Moves && w[1] == What::Whole);
  }
  // A picture of tiles over the 3D stays.
  {
    std::vector<Draw> tiles = {T()};
    for (int x = 0; x < 320; x += 16)
      for (int y = 0; y < 240; y += 16)
        tiles.push_back(P(x, y, x + 16, y + 16));
    CHECK(All(Settled(tiles), What::Whole));
  }
  // Tekken 3: the HUD in one go before the fighters, whose joints look 2D. A letter that comes in is the HUD's at once.
  {
    std::vector<Draw> d = {P(0, 0, 320, 120, 7), T(), T()};
    for (int x = 30; x < 130; x += 10)
      d.push_back(P(x, 10, x + 10, 26, 3));
    const size_t hud = d.size();
    for (int i = 0; i < 6; i++)
    {
      d.push_back(T());
      d.push_back(Slant(100, 100 + i, 110, 120));
    }
    Pieces p;
    Frame(p, d);
    d.insert(d.begin() + hud, P(200, 10, 210, 26, 4));
    const auto w = Frame(p, d);
    CHECK(w[0] == What::World);
    for (int i = 1; i <= 11; i++)
      CHECK(w[i] == What::Moves);
    for (size_t i = 12; i < w.size(); i++)
      CHECK(w[i] == What::World);
  }
  // Without such joints an arrow over the 3D is the HUD's.
  CHECK(All(Settled({T(), T(), Slant(20, 200, 30, 210)}), What::Moves));
  // Counts for the log, and Reset.
  {
    Pieces p;
    Frame(p, {P(0, 0, 320, 240), T(), T(), P(10, 10, 20, 20)});
    CHECK(p.Last3D() == 2 && p.Count().moves == 1 && p.Count().world == 1);
    p.Reset();
    CHECK(p.Last3D() == 0 && p.Count().moves == 0);
  }

  std::printf("hud_spacing_test: %s\n", s_failed ? "FAILED" : "all passed");
  return s_failed ? 1 : 0;
}
