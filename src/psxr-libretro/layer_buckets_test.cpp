// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// LayerBuckets unit tests: synthetic frames as a 2D game draws them. No framework: exit code 0 when all pass.

#include "layer_buckets.h"

#include <cstdio>
#include <functional>
#include <vector>

using namespace LayerBuckets;

namespace {

int s_failures = 0;
int s_checks = 0;

#define CHECK(cond)                                                                                                    \
  do                                                                                                                   \
  {                                                                                                                    \
    s_checks++;                                                                                                        \
    if (!(cond))                                                                                                       \
    {                                                                                                                  \
      s_failures++;                                                                                                    \
      std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                           \
    }                                                                                                                  \
  } while (0)

#define CHECK_EQ(a, b)                                                                                                 \
  do                                                                                                                   \
  {                                                                                                                    \
    s_checks++;                                                                                                        \
    const long long va_ = static_cast<long long>(a), vb_ = static_cast<long long>(b);                                  \
    if (va_ != vb_)                                                                                                    \
    {                                                                                                                  \
      s_failures++;                                                                                                    \
      std::fprintf(stderr, "  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, va_, vb_);          \
    }                                                                                                                  \
  } while (0)

constexpr int W = 320, H = 240;

/// Builds one frame's draws in order; Run() hands them over and returns each draw's group.
struct Frame
{
  std::vector<Draw> draws;

  Draw& Add(Kind kind, uint64_t tex, Rect r, bool semi = false)
  {
    Draw d;
    d.index = static_cast<uint32_t>(draws.size());
    d.kind = kind;
    d.texture_key = tex;
    d.rect = r;
    d.semi_transparent = semi;
    draws.push_back(d);
    return draws.back();
  }

  /// A plane of 16x16 tiles over r.
  void Tiles(uint64_t tex, Rect r)
  {
    for (int y = r.y0; y < r.y1; y += 16)
      for (int x = r.x0; x < r.x1; x += 16)
        Add(Kind::Sprite, tex, {x, y, x + 16, y + 16});
  }

  std::vector<uint8_t> Run(Buckets& b) const
  {
    std::vector<uint8_t> groups;
    b.BeginFrame(W, H);
    for (const Draw& d : draws)
      groups.push_back(b.AddDraw(d));
    b.EndFrame();
    return groups;
  }
};

constexpr uint64_t kSky = 0x100, kHills = 0x200, kTileset = 0x300, kHero = 0x400, kFont = 0x500, kPortrait = 0x600;

/// A side-scroller: clear, sky, hills, ground tiles, a walker, near tiles (same tileset), HUD.
Frame SideScroller(int t)
{
  Frame f;
  f.Add(Kind::Fill, 0, {0, 0, W, H});
  f.Add(Kind::Sprite, kSky, {0, 0, W, H});
  f.Tiles(kHills, {0, 96, W, 176});
  f.Tiles(kTileset, {0, 176, W, H});                       // ground
  const int x = 20 + (t % 200);
  f.Add(Kind::Sprite, kHero, {x, 144, x + 24, 176});       // walker
  f.Add(Kind::Sprite, kHero, {200, 64, 224, 96});          // one on a ledge
  const int bx = -((t * 2) % 16);                         // bushes in front (the tileset again), scrolling
  f.Tiles(kTileset, {bx, 208, bx + 128, H});
  for (int i = 0; i < 6; i++)                              // score digits, top left
    f.Add(Kind::Sprite, kFont, {8 + i * 8, 8, 16 + i * 8, 16});
  return f;
}

void TestSideScroller()
{
  std::printf("side scroller\n");
  Buckets b;
  std::vector<uint8_t> g;
  Frame f;
  for (int t = 0; t < 60; t++)
  {
    f = SideScroller(t);
    g = f.Run(b);
  }
  // Index of a draw by what it is.
  const auto layer_of = [&](size_t i) { return b.GroupLayer(g[i]); };
  CHECK_EQ(layer_of(0), kBackdrop); // the clear
  CHECK_EQ(layer_of(1), kBackdrop); // the sky
  const size_t hills = 2;
  const size_t ground = hills + 20 * 5;
  const size_t walker = ground + 20 * 4;
  const size_t near_tiles = walker + 2;
  const size_t hud = near_tiles + 8 * 2;
  CHECK_EQ(layer_of(hills), kFarPlane);
  CHECK_EQ(layer_of(ground), kMidPlane);
  CHECK_EQ(layer_of(walker), kMidSprites);
  CHECK_EQ(layer_of(walker + 1), kMidSprites);
  CHECK_EQ(layer_of(near_tiles), kNearPlane);
  CHECK(g[near_tiles] != g[ground]); // same tileset, another run: another group
  CHECK_EQ(layer_of(hud), kHud);
  CHECK_EQ(layer_of(hud + 5), kHud);
  CHECK_EQ(b.GetStats().bucket_changes, 0);
  // Every draw of a group gets the same layer, and the walker's group stays put though it moves.
  CHECK_EQ(g[walker], g[walker + 1]);
  // UsedLayers has what's there.
  const uint32_t used = b.UsedLayers();
  CHECK(used & (1u << kBackdrop));
  CHECK(used & (1u << kHud));
  CHECK(!(used & (1u << kFarSprites)));
}

void TestLayerTable()
{
  std::printf("layer table\n");
  for (int id = 0; id < kMaxLayers; id++)
  {
    const LayerInfo l = DescribeLayer(id);
    CHECK_EQ(l.id, id);
    if (id > 0)
      CHECK(l.depth_norm > DescribeLayer(id - 1).depth_norm); // back to front
  }
  CHECK(DescribeLayer(kBackdrop).flags == kFlagBackdrop);
  CHECK(DescribeLayer(kHud).flags == kFlagHud);
  CHECK(DescribeLayer(kMidSprites).flags == kFlagSprite);
  // A sprite layer is its plane plus the lift.
  const float lift = DescribeLayer(kMidSprites).depth_norm - DescribeLayer(kMidPlane).depth_norm;
  CHECK(lift > kSpriteLift - 1e-4f && lift < kSpriteLift + 1e-4f);
  CHECK(DescribeLayer(kBackdrop).depth_norm == 0.0f);
  CHECK(DescribeLayer(kHud).depth_norm == 1.0f);
}

void TestStability()
{
  std::printf("stability over 600 frames\n");
  Buckets b;
  for (int t = 0; t < 600; t++)
    SideScroller(t * 3).Run(b);
  CHECK_EQ(b.GetStats().bucket_changes, 0);
  CHECK_EQ(b.GetStats().frames, 600);
}

void TestHysteresis()
{
  std::printf("hysteresis\n");
  Buckets b;
  // A small piece late in the frame at the top edge, holding still: HUD. Then it starts moving: it would
  // be a sprite, but only after kHysteresisFrames frames of that.
  const auto frame = [&](int x) {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    f.Tiles(kTileset, {0, 160, W, H});
    for (int i = 0; i < 3; i++) // a counter: three digits
      f.Add(Kind::Sprite, kFont, {x + i * 8, 8, x + i * 8 + 8, 16});
    return f.Run(b);
  };
  std::vector<uint8_t> g;
  for (int t = 0; t < 40; t++)
    g = frame(100);
  const uint8_t piece = g.back();
  CHECK_EQ(b.GroupLayer(piece), kHud);
  // Three frames of motion: no change.
  for (int t = 0; t < 3; t++)
    frame(100 + t * 10);
  CHECK_EQ(b.GroupLayer(piece), kHud);
  for (int t = 0; t < 30; t++)
    frame(100);
  CHECK_EQ(b.GroupLayer(piece), kHud);
  CHECK_EQ(b.GetStats().bucket_changes, 0);
  // Moving for good: it changes once, after the hysteresis.
  int t = 0;
  for (; t < kHysteresisFrames + 40 && b.GroupLayer(piece) == kHud; t++)
    frame(20 + t * 5);
  CHECK(b.GroupLayer(piece) != kHud);
  CHECK(t >= kHysteresisFrames);
  CHECK_EQ(b.GetStats().bucket_changes, 1);
}

void TestFadeMakesNoClaim()
{
  std::printf("fades make no claim\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 20; t++)
  {
    Frame f = SideScroller(t);
    f.Add(Kind::Polygon, 0, {0, 0, W, H}, true);         // a fade over everything
    f.Add(Kind::Sprite, kSky, {-10, -10, W + 10, H + 10}, true); // a glow, bigger than the screen
    g = f.Run(b);
  }
  CHECK_EQ(g[g.size() - 1], kNoClaim);
  CHECK_EQ(g[g.size() - 2], kNoClaim);
  CHECK_EQ(b.GetStats().no_claim_draws, 2);
  CHECK_EQ(b.GroupLayer(g[2]), kFarPlane); // the planes stay planes
  // A small semi-transparent piece does claim.
  Frame f = SideScroller(0);
  f.Add(Kind::Sprite, kHero, {40, 40, 72, 72}, true);
  g = f.Run(b);
  CHECK(g.back() != kNoClaim);
}

void TestOffscreen()
{
  std::printf("offscreen draws\n");
  Buckets b;
  Frame f = SideScroller(0);
  f.Add(Kind::Sprite, kHero, {0, 0, 64, 64}).offscreen = true;
  const std::vector<uint8_t> g = f.Run(b);
  CHECK_EQ(g.back(), kNoClaim);
}

/// A visual novel (Tokimeki Memorial): a picture uploaded behind, a portrait, a semi-transparent text box at
/// the bottom, its text typed in a few glyphs a frame.
void TestVisualNovel()
{
  std::printf("visual novel\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 120; t++)
  {
    Frame f;
    f.Add(Kind::Upload, 0, {0, 0, W, H});                      // the room
    f.Add(Kind::Sprite, kPortrait, {96, 24, 224, 176});        // the girl
    f.Add(Kind::Sprite, kPortrait + 1, {140, 60, 172, 76});    // her eyes (another CLUT)
    if (t >= 30)
    {
      f.Add(Kind::Polygon, 0, {16, 168, 304, 232}, true);      // the text box
      const int glyphs = std::min(40, (t - 30) * 2);           // typed out
      for (int i = 0; i < glyphs; i++)
      {
        const int x = 24 + (i % 20) * 12, y = 176 + (i / 20) * 16;
        f.Add(Kind::Sprite, kFont, {x, y, x + 12, y + 14});
      }
    }
    g = f.Run(b);
    if (t == 40)
    {
      // Ten frames in: box and text are HUD already (the box held still for kBoxStill frames, the text is
      // inside it). Before kSettleFrames ran out, so nothing counted as a bucket change.
      CHECK_EQ(b.GroupLayer(g[3]), kHud);
      CHECK_EQ(b.GroupLayer(g[4]), kHud);
    }
  }
  CHECK_EQ(b.GroupLayer(g[0]), kBackdrop);
  CHECK_EQ(b.GroupLayer(g[1]), kFarSprites); // the portrait: a sprite on the backdrop
  CHECK_EQ(b.GroupLayer(g[2]), kFarSprites);
  CHECK_EQ(b.GroupLayer(g[3]), kHud);
  CHECK_EQ(b.GroupLayer(g[4]), kHud);
  CHECK_EQ(b.GetStats().bucket_changes, 0);
}

/// Azahar's By Role mistake: a wide plane that holds still late in the frame is not a HUD.
void TestWideStaticPlaneIsNotHud()
{
  std::printf("wide still plane\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 60; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    f.Tiles(kHills, {0, 0, W, 112});
    f.Add(Kind::Sprite, kHero, {t, 120, t + 16, 136});
    f.Tiles(kTileset, {0, 112, W, H}); // drawn last, still, covering half the screen
    g = f.Run(b);
  }
  CHECK(b.GroupLayer(g.back()) != kHud);
  CHECK_EQ(b.GroupLayer(g.back()), kNearPlane);
}

/// Boto VR: the console gives a depth, and planes go by it (here drawn near to far).
void TestDepthOrdersPlanes()
{
  std::printf("depth orders planes\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 10; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    Draw& nearp = f.Add(Kind::Polygon, kTileset, {0, 120, W, H});
    nearp.has_z = true;
    nearp.z_min = nearp.z_max = 0.2f;
    Draw& farp = f.Add(Kind::Polygon, kHills, {0, 0, W, 160});
    farp.has_z = true;
    farp.z_min = farp.z_max = 0.9f;
    g = f.Run(b);
  }
  CHECK_EQ(b.GroupLayer(g[1]), kNearPlane);
  CHECK_EQ(b.GroupLayer(g[2]), kFarPlane);
}

/// Scroll speed orders planes when every plane has one: slower is farther.
void TestScrollOrdersPlanes()
{
  std::printf("scroll orders planes\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 10; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    Draw& fast = f.Add(Kind::Polygon, kTileset, {0, 120, W, H});
    fast.has_scroll = true;
    fast.scroll_dx = 4;
    Draw& slow = f.Add(Kind::Polygon, kHills, {0, 0, W, 160});
    slow.has_scroll = true;
    slow.scroll_dx = 1;
    g = f.Run(b);
  }
  CHECK_EQ(b.GroupLayer(g[1]), kNearPlane);
  CHECK_EQ(b.GroupLayer(g[2]), kFarPlane);
}

void TestEviction()
{
  std::printf("eviction\n");
  Buckets b;
  // 300 different textures over several frames: ids get reused, never one in use this frame.
  for (int t = 0; t < 30; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    for (int i = 0; i < 20; i++)
      f.Add(Kind::Sprite, 0x10000 + t * 20 + i, {i * 8, 0, i * 8 + 8, 8});
    const std::vector<uint8_t> g = f.Run(b);
    for (size_t i = 1; i < g.size(); i++)
      for (size_t j = i + 1; j < g.size(); j++)
        CHECK(g[i] != g[j]);
    for (uint8_t id : g)
      CHECK(id >= 1 && id <= kMaxGroups);
  }
  CHECK(b.GetStats().evictions > 0);
  // More than kMaxGroups different draws in one frame: the rest make no claim.
  Frame f;
  for (int i = 0; i < kMaxGroups + 10; i++)
    f.Add(Kind::Sprite, 0x900000 + i, {0, 0, 8, 8});
  const std::vector<uint8_t> g = f.Run(b);
  CHECK_EQ(g.back(), kNoClaim);
}

void TestEmptyFrameKeepsLayers()
{
  std::printf("empty frames\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 30; t++)
    g = SideScroller(t).Run(b);
  const uint8_t hud = b.GroupLayer(g.back());
  for (int t = 0; t < 10; t++)
  {
    b.BeginFrame(W, H);
    b.EndFrame();
  }
  CHECK_EQ(b.GroupLayer(g.back()), hud);
  CHECK_EQ(b.GroupLayer(kNoGroup), kBackdrop);
}

/// A reset (state load) between BeginFrame and the draws keeps the screen size.
void TestResetMidFrame()
{
  std::printf("reset in a frame\n");
  Buckets b;
  b.BeginFrame(W, H);
  b.Reset();
  Draw d;
  d.kind = Kind::Sprite;
  d.texture_key = kHero;
  d.rect = {10, 10, 20, 20};
  CHECK(b.AddDraw(d) != kNoClaim);
  b.EndFrame(); // must not divide by zero
  // And a buckets never given a screen at all.
  Buckets c;
  c.AddDraw(d);
  c.EndFrame();
  CHECK_EQ(c.GetStats().frames, 1);
}

/// Tokimeki Memorial's intro: the grass is eight big tiles, each its own texture page, then a girl in the
/// middle (still, drawn late) and a fade drawn in two halves.
void TestTiledBackdropAndCentrePortrait()
{
  std::printf("tiled backdrop, portrait, fade in pieces\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 60; t++)
  {
    Frame f;
    for (int i = 0; i < 8; i++)
    {
      const int x = (i % 4) * 80, y = (i / 4) * 120;
      f.Add(Kind::Sprite, 0x7000 + i, {x, y, x + 80, y + 120});
    }
    f.Add(Kind::Sprite, kPortrait, {120, 60, 200, 230});         // the girl, standing in the middle
    f.Add(Kind::Polygon, 0, {0, 0, W, H / 2}, true);              // a white fade, top half...
    f.Add(Kind::Polygon, 0, {0, H / 2, W, H}, true);              // ...and bottom half
    g = f.Run(b);
  }
  for (int i = 0; i < 8; i++)
    CHECK_EQ(b.GroupLayer(g[static_cast<size_t>(i)]), kBackdrop);
  CHECK(b.GroupLayer(g[8]) != kHud);
  CHECK_EQ(b.GroupLayer(g[8]), kFarSprites);
  CHECK_EQ(g[9], kNoClaim); // the fade's group was an overlay last frame
  CHECK_EQ(g[10], kNoClaim);
}

/// A plane cut in big tiles after the clear: one plane, one tier.
void TestPlaneInBigTiles()
{
  std::printf("plane in big tiles\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 30; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    for (int i = 0; i < 4; i++)
      f.Add(Kind::Sprite, 0x8000 + i, {i * 80, 80, i * 80 + 80, 200}); // hills, four pages
    f.Tiles(kTileset, {0, 200, W, H});                                 // ground
    g = f.Run(b);
  }
  for (int i = 1; i <= 4; i++)
    CHECK_EQ(b.GroupLayer(g[static_cast<size_t>(i)]), kFarPlane);
  CHECK_EQ(b.GroupLayer(g[5]), kNearPlane);
}

/// Valkyrie Profile: a character walking near the bottom edge, rocks in front, then the dialogue (box, text),
/// her portrait in the corner and a light ring over it all.
void TestDialogueScene()
{
  std::printf("dialogue scene\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 60; t++)
  {
    Frame f;
    f.Add(Kind::Upload, 0, {0, 0, W, H});                      // the painted background
    f.Add(Kind::Sprite, kHero, {40 + t, 200, 64 + t, 236});    // Platina, walking along the bottom
    f.Add(Kind::Sprite, kTileset, {0, 150, 120, 240});         // rocks in front
    f.Add(Kind::Polygon, 0, {16, 16, 150, 60}, true);          // the dialogue box
    for (int i = 0; i < 10; i++)
      f.Add(Kind::Sprite, kFont, {24 + i * 10, 24, 34 + i * 10, 36});
    f.Add(Kind::Sprite, kPortrait, {220, 140, W, H});          // her face, bottom right
    f.Add(Kind::Sprite, kSky, {100, 40, 200, 140}, true);      // a light ring over everything
    g = f.Run(b);
  }
  CHECK(b.GroupLayer(g[1]) != kHud);
  CHECK(b.GroupLayer(g[2]) != kHud);  // the rocks in front
  CHECK_EQ(b.GroupLayer(g[3]), kHud); // the box
  CHECK_EQ(b.GroupLayer(g[4]), kHud); // its text
  CHECK(b.GroupLayer(g[14]) != kHud); // the portrait in the corner: a big piece, outside the box
  CHECK(b.GroupLayer(g[15]) != kHud);
}

/// A HUD-like piece (small, still, at the bottom edge: a character standing still) with the middle of the scene
/// drawn after it is the scene.
void TestStillPieceBeforeSceneIsNotHud()
{
  std::printf("still piece before the scene\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 60; t++)
  {
    Frame f;
    f.Add(Kind::Upload, 0, {0, 0, W, H});
    f.Add(Kind::Sprite, kHero, {40, 200, 64, 236});            // standing still
    f.Add(Kind::Sprite, kTileset, {100, 40, 220, 200});        // a tree in the middle, in front
    g = f.Run(b);
  }
  CHECK(b.GroupLayer(g[1]) != kHud);
}

/// Valkyrie Profile's painted scenes: 16x16 tiles with their palettes mixed (one group per palette, the draws
/// interleaved), a character, then an opaque textured window with its text at the top.
void TestPaletteTilesAndTexturedWindow()
{
  std::printf("palette tiles, textured window\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 60; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    for (int y = 64; y < H; y += 16)
      for (int x = 0; x < W; x += 16)
        f.Add(Kind::Sprite, 0x9000 + static_cast<uint64_t>((x / 16 + y / 16) % 5), {x, y, x + 16, y + 16});
    f.Add(Kind::Sprite, kHero, {100 + t, 150, 124 + t, 198});   // walking
    f.Add(Kind::Sprite, 0xA000, {16, 8, 160, 48});              // the window frame, opaque, textured
    for (int i = 0; i < 12; i++)
      f.Add(Kind::Sprite, kFont, {24 + i * 10, 16, 34 + i * 10, 28});
    g = f.Run(b);
  }
  const size_t tiles = 1, n_tiles = static_cast<size_t>((H - 64) / 16 * (W / 16));
  for (size_t i = tiles; i < tiles + 5; i++)
    CHECK(b.GroupLayer(g[i]) == b.GroupLayer(g[tiles])); // one plane
  CHECK_EQ(b.GroupLayer(g[tiles]), kMidPlane);
  CHECK_EQ(b.GroupLayer(g[tiles + n_tiles]), kMidSprites); // on that plane
  CHECK_EQ(b.GroupLayer(g[tiles + n_tiles + 1]), kHud);     // the window
  CHECK_EQ(b.GroupLayer(g[tiles + n_tiles + 2]), kHud);     // its text
}

/// Valkyrie Profile, recorded (vp-6000.state, frame 550): Lenneth, one 24x41 draw, standing still at the left
/// edge near the bottom with her shadow (two small semi-transparent draws) under her, after the scene.
void TestStandingCharacterAtEdge()
{
  std::printf("standing character at the edge\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 120; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, 319, 224});
    for (int y = 0; y < 224; y += 16)
      for (int x = 0; x < 320; x += 32)
        f.Add(Kind::Polygon, 0xB000 + static_cast<uint64_t>((x / 32 + y / 16) % 6), {x, y, x + 32, y + 16});
    f.Add(Kind::Sprite, 0xC000, {25, 182, 37, 196}, true);      // shadow, two halves
    f.Add(Kind::Sprite, 0xC000, {37, 182, 49, 196}, true);
    f.Add(Kind::Sprite, 0xC100, {25, 150, 49, 191});             // Lenneth
    g = f.Run(b);
  }
  CHECK(b.GroupLayer(g[g.size() - 1]) != kHud);
  CHECK(b.GroupLayer(g[g.size() - 2]) != kHud);
}

/// Tokimeki Memorial, recorded (toki-nav/portrait.state, frame 100): the room in big pieces, the class (Yoshio
/// and classmates) as eight big tiles drawn in the semi-transparent mode, Yoshio's face on top, then the green
/// text box (untextured), its frame pieces around it and the text with its shadow (two groups, glyphs mixed).
void TestTokimekiClassroom()
{
  std::printf("Tokimeki classroom\n");
  Buckets b;
  std::vector<uint8_t> g;
  const int w = 320, h = 224;
  for (int t = 0; t < 60; t++)
  {
    Frame f;
    for (int y = 160; y < 224; y += 32)                            // the checkered border at the bottom
      for (int x = 0; x < 320; x += 32)
        f.Add(Kind::Sprite, 0xD000, {x, y, x + 32, y + 32});
    f.Add(Kind::Sprite, 0xD100, {191, 0, 319, 159});               // the room
    f.Add(Kind::Sprite, 0xD200, {0, 0, 191, 159});
    for (int i = 0; i < 8; i++)                                    // the class, semi-transparent mode
    {
      const int x = (i % 4) * 128, y = (i / 4) * 119;
      f.Add(Kind::Sprite, 0xD300 + static_cast<uint64_t>(i), {x, y, x + 128, y + 120}, true);
    }
    f.Add(Kind::Sprite, 0xD400, {103, 0, 215, 31}, true);         // Yoshio's hair
    for (int i = 0; i < 4; i++)
      f.Add(Kind::Sprite, 0xD500, {103 + i * 36, 31, 139 + i * 36, 159}, true); // Yoshio
    f.Add(Kind::Polygon, 0, {26, 165, 293, 218});                   // the box, untextured
    for (int i = 0; i < 4; i++)                                    // its frame
      f.Add(Kind::Sprite, 0xD600, {23 + i * 72, 217, 95 + i * 72, 224}, true);
    f.Add(Kind::Sprite, 0xD700, {15, 158, 31, 222}, true);
    for (int i = 0; i < 19; i++)                                   // text and its shadow, mixed
    {
      const int x = 32 + (i % 20) * 12, y = 170 + (i / 20) * 16;
      f.Add(Kind::Sprite, 0xD800, {x + 1, y + 1, x + 13, y + 15});
      f.Add(Kind::Sprite, 0xD900, {x, y, x + 12, y + 14});
    }
    g = f.Run(b);
  }
  (void)w;
  (void)h;
  CHECK_EQ(b.GroupLayer(g[0]), kBackdrop);
  for (size_t i = 22; i < 30; i++)
    CHECK(b.GroupLayer(g[i]) != kHud);                             // the class isn't HUD
  CHECK(b.GroupLayer(g[31]) != kHud);                              // Yoshio isn't
  const size_t box = 35;
  CHECK_EQ(b.GroupLayer(g[box]), kHud);
  CHECK_EQ(b.GroupLayer(g[box + 1]), kHud);                        // its frame
  CHECK_EQ(b.GroupLayer(g[box + 6]), kHud);                        // text
  CHECK_EQ(b.GroupLayer(g[box + 7]), kHud);                        // shadow
}

void TestDeterministic()
{
  std::printf("same input, same table\n");
  Buckets a, b;
  for (int t = 0; t < 200; t++)
  {
    SideScroller(t * 7).Run(a);
    SideScroller(t * 7).Run(b);
  }
  bool same = true;
  for (int i = 0; i < 256; i++)
    same &= a.GroupTable()[i] == b.GroupTable()[i];
  CHECK(same);
}

} // namespace

int main()
{
  TestLayerTable();
  TestSideScroller();
  TestStability();
  TestHysteresis();
  TestFadeMakesNoClaim();
  TestOffscreen();
  TestVisualNovel();
  TestWideStaticPlaneIsNotHud();
  TestDepthOrdersPlanes();
  TestScrollOrdersPlanes();
  TestEviction();
  TestEmptyFrameKeepsLayers();
  TestResetMidFrame();
  TestTiledBackdropAndCentrePortrait();
  TestPlaneInBigTiles();
  TestDialogueScene();
  TestStillPieceBeforeSceneIsNotHud();
  TestPaletteTilesAndTexturedWindow();
  TestStandingCharacterAtEdge();
  TestTokimekiClassroom();
  TestDeterministic();
  std::printf("%d checks, %d failed\n", s_checks, s_failures);
  return s_failures == 0 ? 0 : 1;
}
