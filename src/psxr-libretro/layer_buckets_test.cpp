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

  /// With targets: drawn into a buffer at (x, y) of the console's memory, and what earlier frames left there counts.
  std::vector<uint8_t> RunInto(Buckets& b, int x, int y) const
  {
    std::vector<uint8_t> groups;
    b.BeginFrame(W, H);
    for (Draw d : draws)
    {
      d.has_target = true;
      const Rect& r = d.rect;
      d.target = {std::max(r.x0, 0) + x, std::max(r.y0, 0) + y, std::min(r.x1, W) + x, std::min(r.y1, H) + y};
      groups.push_back(b.AddDraw(d));
    }
    const Rect buffer{x, y, x + W, y + H};
    b.EndFrame(&buffer);
    return groups;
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

/// A game that draws its screen once and leaves it: room, box, frame and text stay what they are while only a
/// cursor moves (the scene put back under it), and for as long as nothing at all is drawn.
void TestScreenDrawnOnce()
{
  std::printf("screen drawn once\n");
  Buckets b;
  Frame scene;
  scene.Add(Kind::Fill, 0, {0, 0, W, H});
  scene.Add(Kind::Sprite, kSky, {0, 0, 160, H});
  scene.Add(Kind::Sprite, kSky + 1, {160, 0, W, H});
  scene.Add(Kind::Sprite, kPortrait, {100, 30, 180, 160});
  scene.Add(Kind::Polygon, 0, {16, 170, 304, 232});            // the box
  for (int i = 0; i < 12; i++)
    scene.Add(Kind::Sprite, kFont, {24 + i * 12, 180, 36 + i * 12, 194});
  const std::vector<uint8_t> g = scene.RunInto(b, 0, 0);
  const size_t sky = 1, girl = 3, box = 4, text = 5;
  const auto check = [&] {
    CHECK_EQ(b.GroupLayer(g[sky]), kBackdrop);
    CHECK_EQ(b.GroupLayer(g[girl]), kFarSprites);
    CHECK_EQ(b.GroupLayer(g[box]), kHud);
    CHECK_EQ(b.GroupLayer(g[text]), kHud);
    const uint32_t used = b.VisibleLayers({0, 0, W, H});
    CHECK(used & (1u << kHud));
    CHECK(used & (1u << kFarSprites));
  };
  check();
  // Nothing drawn: settles, and stays.
  const Rect buffer{0, 0, W, H};
  for (int t = 0; t < 400; t++)
  {
    b.BeginFrame(W, H);
    b.EndFrame(&buffer);
    check();
  }
  // A cursor hopping about: the piece of the room it was on, then the cursor.
  for (int t = 0; t < 400; t++)
  {
    Frame f;
    const int old_x = 20 + ((t + 15) / 16 % 4) * 32, x = 20 + (t / 16 % 4) * 32;
    f.Add(Kind::Sprite, kSky, {old_x, 20, old_x + 16, 36});
    f.Add(Kind::Sprite, kHero, {x, 20, x + 16, 36});
    const std::vector<uint8_t> c = f.RunInto(b, 0, 0);
    check();
    CHECK_EQ(b.GroupLayer(c[0]), kBackdrop);
    CHECK(b.GroupLayer(c[1]) != kBackdrop);
    CHECK(b.GetStats().kept_groups >= 3);
  }
  // Hundreds of other textures elsewhere on the screen: what stays keeps its id.
  for (int t = 0; t < 100; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {200, 20, 280, 100});
    for (int i = 0; i < 10; i++)
      f.Add(Kind::Sprite, 0x40000 + t * 10 + i, {200 + i * 8, 20, 208 + i * 8, 40});
    for (uint8_t id : f.RunInto(b, 0, 0))
      for (size_t k = 1; k < g.size(); k++)
        CHECK(id != g[k]);
    check();
  }
  // A new scene over it all: nothing is kept.
  SideScroller(0).RunInto(b, 0, 0);
  CHECK_EQ(b.GetStats().kept_groups, 0);
  CHECK_EQ(b.GetStats().bucket_changes, 0);
}

/// Text typed one glyph at a time over a box that was drawn once, in two buffers in turn.
void TestTypedOnce()
{
  std::printf("text typed once\n");
  Buckets b;
  Frame scene;
  scene.Add(Kind::Upload, 0, {0, 0, W, H});
  scene.Add(Kind::Polygon, 0, {16, 170, 304, 232});
  scene.RunInto(b, 0, 0);
  const std::vector<uint8_t> g = scene.RunInto(b, 0, 256);
  uint8_t text = 0;
  for (int t = 0; t < 40; t++)
  {
    Frame f;
    f.Add(Kind::Sprite, kFont, {24 + t / 2 * 12, 180, 36 + t / 2 * 12, 194});
    text = f.RunInto(b, 0, (t & 1) ? 256 : 0)[0];
    CHECK_EQ(b.GroupLayer(text), kHud);
    CHECK_EQ(b.GroupLayer(g[1]), kHud);
    CHECK_EQ(b.GroupLayer(g[0]), kBackdrop);
  }
  for (int t = 0; t < 300; t++) // long after
  {
    b.BeginFrame(W, H);
    const Rect buffer{0, 0, W, H};
    b.EndFrame(&buffer);
  }
  CHECK_EQ(b.GroupLayer(text), kHud);
  CHECK(b.VisibleLayers({0, 0, W, H}) & (1u << kHud));
  // The box and text painted over by the scene: that layer isn't needed any more.
  Frame over;
  over.Add(Kind::Upload, 0, {0, 0, W, H});
  over.RunInto(b, 0, 0);
  CHECK(!(b.VisibleLayers({0, 0, W, H}) & (1u << kHud)));
  CHECK(b.VisibleLayers({0, 256, W, 256 + H}) & (1u << kHud)); // the other buffer still has it
  // Copied over: it goes along.
  b.Copy({0, 256, W, 256 + H}, 0, 0);
  CHECK(b.VisibleLayers({0, 0, W, H}) & (1u << kHud));
  b.Overwrite({0, 0, W, H});
  CHECK_EQ(b.VisibleLayers({0, 0, W, H}), 1u << kBackdrop);
}

/// A pointer drawn last, over the scene, doesn't make the box and text before it scenery.
void TestPointerAfterHud()
{
  std::printf("pointer after the HUD\n");
  Buckets b;
  std::vector<uint8_t> g;
  for (int t = 0; t < 120; t++)
  {
    Frame f;
    f.Add(Kind::Upload, 0, {0, 0, W, H});
    f.Add(Kind::Polygon, 0, {16, 170, 304, 232});
    for (int i = 0; i < 8; i++)
      f.Add(Kind::Sprite, kFont, {24 + i * 12, 180, 36 + i * 12, 194});
    f.Add(Kind::Sprite, kHero, {100 + t, 80, 124 + t, 104});
    g = f.Run(b);
  }
  CHECK_EQ(b.GroupLayer(g[1]), kHud);
  CHECK_EQ(b.GroupLayer(g[2]), kHud);
  CHECK_EQ(b.GetStats().bucket_changes, 0);
}

/// Castlevania: a 3D sky of many textures behind the tiles, a 3D gear in front of them, the HUD.
void Test3DPiecesIn2D()
{
  std::printf("3D pieces in a 2D game\n");
  Buckets b;
  std::vector<uint8_t> g;
  const auto solid = [](Frame& f, uint64_t tex, Rect r) {
    Draw& d = f.Add(Kind::Polygon, tex, r);
    d.projection = Projection::Perspective;
    d.solid = false;
  };
  for (int t = 0; t < 90; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    for (int i = 0; i < 40; i++)
      solid(f, 0xE000 + i % 5, {(i % 8) * 40 + t % 3, (i / 8) * 24, (i % 8) * 40 + 40, (i / 8) * 24 + 24});
    f.Tiles(kTileset, {0, 176, W, H});
    f.Add(Kind::Sprite, kHero, {100 + t, 144, 124 + t, 176});
    for (int i = 0; i < 20; i++)
      solid(f, 0xF000 + i % 3, {200 + (i % 5) * 8, 60 + (i / 5) * 8, 216 + (i % 5) * 8, 80 + (i / 5) * 8});
    for (int i = 0; i < 6; i++)
      f.Add(Kind::Sprite, kFont, {8 + i * 8, 8, 16 + i * 8, 16});
    g = f.Run(b);
  }
  const size_t gear = 41 + 20 * 4 + 1;
  CHECK_EQ(g[1], g[40]);        // the sky: one group
  CHECK_EQ(g[gear], g[gear + 19]);
  CHECK(g[1] != g[gear]);
  CHECK_EQ(b.GroupLayer(g[1]), kFarPlane);
  CHECK_EQ(b.GroupLayer(g[41]), kNearPlane);        // the ground in front of it
  CHECK_EQ(b.GroupLayer(g[gear]), kNearSprites);    // the gear on that
  CHECK_EQ(b.GroupLayer(g.back()), kHud);
  CHECK_EQ(b.GetStats().bucket_changes, 0);
}

/// A tile set whose palette the game turns every four frames (Castlevania), and the lone medallion of the HUD.
void TestPaletteCycle()
{
  std::printf("palette cycle\n");
  Buckets b;
  int jumps = 0;
  uint8_t layer = 255;
  for (int t = 0; t < 400; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    f.Tiles(kTileset, {0, 40, W, 120});
    const size_t cycled = f.draws.size();
    f.Tiles(kTileset + 0x7100 + ((t < 100 || t > 200) ? t / 4 % 2 : 0), {0, 120, W, 200});
    f.Add(Kind::Sprite, kHero, {100 + t % 60, 144, 124 + t % 60, 176});
    f.Add(Kind::Sprite, kFont + 1, {2, 2, 34, 31});
    for (int i = 0; i < 6; i++)
      f.Add(Kind::Sprite, kFont, {34 + i * 8, 8, 42 + i * 8, 16});
    const std::vector<uint8_t> g = f.Run(b);
    const uint8_t now = b.GroupLayer(g[cycled]);
    jumps += (t > 30 && now != layer) ? 1 : 0;
    layer = now;
    if (t > 60)
    {
      CHECK_EQ(b.GroupLayer(g[g.size() - 7]), kHud);
      CHECK_EQ(b.GroupLayer(g.back()), kHud);
    }
  }
  CHECK_EQ(jumps, 0);
}

/// Tokimeki Memorial's conversations: a scene in two big pieces and a strip of tiles, a person in front in a few big
/// pieces, a box. The person is never behind the scene, nor in two depths.
void TestPersonOverScene()
{
  std::printf("person over a scene\n");
  Buckets b;
  for (int t = 0; t < 200; t++)
  {
    const int page = (t / 100) << 8; // another scene
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    f.Tiles(kTileset, {0, 160, W, H});
    f.Add(Kind::Polygon, kSky + page, {192, 0, W, 160});
    f.Add(Kind::Polygon, kHills + page, {0, 0, 192, 160});
    const size_t body = f.draws.size();
    const bool person = t % 100 >= 40;
    if (person)
    {
      f.Add(Kind::Sprite, kHero + 1, {86, 8, 214, 136}, true);
      f.Add(Kind::Sprite, kHero + 2, {86, 136, 214, 160}, true);
      f.Add(Kind::Sprite, kHero + 3, {134, 48, 182, 94});
    }
    const size_t box = f.draws.size();
    f.Add(Kind::Fill, 0, {26, 166, 292, 218});
    f.Add(Kind::Sprite, kFont, {30, 170, 38, 178});
    const std::vector<uint8_t> g = f.RunInto(b, 0, 0);
    if (t % 100 < 60)
      continue;
    CHECK_EQ(b.GroupLayer(g[box]), kHud);
    CHECK(b.GroupLayer(g[body]) > b.GroupLayer(g[body - 1]));
    CHECK(b.GroupLayer(g[body]) > b.GroupLayer(g[body - 2]));
    CHECK_EQ(b.GroupLayer(g[body]), b.GroupLayer(g[body + 1]));
    CHECK_EQ(b.GroupLayer(g[body]), b.GroupLayer(g[body + 2]));
  }
}

// A box that comes after another piece of the HUD: its own group in every frame, and the plate over it with it.
void TestBoxAfterHud()
{
  std::printf("box after another piece of the HUD\n");
  Buckets b;
  uint8_t box_was = 0, plate_was = 0;
  for (int t = 0; t < 120; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    f.Tiles(kTileset, {0, 160, W, H});
    f.Add(Kind::Fill, 0, {2, 2, 34, 98}); // the bar's box
    const size_t plate = f.draws.size();
    f.Add(Kind::Sprite, kFont + 7, {33, 0, 97, 24});
    const size_t box = f.draws.size();
    f.Add(Kind::Fill, 0, {40, 15, 249, 89}, true);
    f.Add(Kind::Sprite, kFont, {56, 30, 112, 38});
    const std::vector<uint8_t> g = f.RunInto(b, 0, 0);
    if (t >= 60)
    {
      CHECK_EQ(g[box], box_was);
      CHECK_EQ(g[plate], plate_was);
      CHECK_EQ(b.GroupLayer(g[box]), kHud);
      CHECK_EQ(b.GroupLayer(g[plate]), kHud);
      CHECK_EQ(b.GroupLayer(g[box + 1]), kHud);
    }
    box_was = g[box];
    plate_was = g[plate];
  }
}

// A picture cut in pages that overlap (Suikoden II's map): one plane.
void TestOverlappingPages()
{
  std::printf("picture in overlapping pages\n");
  Buckets b;
  for (int t = 0; t < 120; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    const size_t map = f.draws.size();
    f.Add(Kind::Polygon, kHills + 1, {192, 128, W, H});
    f.Add(Kind::Polygon, kHills + 2, {128, 128, 256, H});
    f.Add(Kind::Polygon, kHills + 3, {0, 128, 128, H});
    f.Add(Kind::Polygon, kHills + 4, {256, 0, W, 128});
    f.Add(Kind::Polygon, kHills + 5, {128, 0, 256, 128});
    f.Add(Kind::Polygon, kHills + 6, {0, 0, 128, 128});
    const std::vector<uint8_t> g = f.RunInto(b, 0, 0);
    if (t < 60)
      continue;
    for (size_t i = 1; i < 6; i++)
      CHECK_EQ(b.GroupLayer(g[map + i]), b.GroupLayer(g[map]));
  }
}

// Lines of text over the whole screen, two groups of them: in one layer, however many lines there are.
void TestScrollingText()
{
  std::printf("text scrolling over a picture\n");
  Buckets b;
  for (int t = 0; t < 600; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    f.Add(Kind::Polygon, kSky, {0, 40, 160, 200});
    f.Add(Kind::Polygon, kSky + 1, {160, 40, W, 200});
    const size_t text = f.draws.size();
    for (int side = 0; side < 2; side++)
      for (int line = 0; line < 12; line++)
      {
        const int y = H + line * 36 - t / 2;
        if (y > -16 && y < H)
          f.Add(Kind::Sprite, kFont + side, {side ? 160 : 10, y, side ? 310 : 160, y + 16}, true);
      }
    const std::vector<uint8_t> g = f.RunInto(b, 0, 0);
    if (t < 60)
      continue;
    for (size_t i = text + 1; i < g.size(); i++)
      CHECK_EQ(b.GroupLayer(g[i]), b.GroupLayer(g[text]));
  }
}

/// Castlevania's first scene: a picture that begins some lines into its buffer, clouds and a tower in 3D, a wall with
/// a window, somebody in front of it, the ground over his feet, the HUD.
void TestCastleAfterMenus()
{
  std::printf("menus, then a castle\n");
  constexpr int top = 4, end = 211; // the clear leaves the last lines alone
  constexpr uint64_t kWall = 0x700, kGround = 0x800, kCloud = 0x900, kTower = 0xA00;
  Buckets b;
  const auto menu = [&](int x) {
    Frame f;
    f.Tiles(kPortrait, {0, 0, W, 208});
    f.Add(Kind::Polygon, 0, {0, 208, W, 240});
    for (int i = 0; i < 10; i++) // see-through windows down to the last line
      f.Add(Kind::Polygon, 0, {0, i * 24, 200, i * 24 + 24}, true);
    f.RunInto(b, x, 0);
  };
  for (int t = 0; t < 60; t++)
    menu(t % 2 ? 512 : 0);

  uint8_t settled[6] = {};
  for (int t = 0; t < 400; t++)
  {
    Frame f;
    size_t at[6];
    at[0] = f.draws.size();
    f.Add(Kind::Fill, 0, {0, top, W, end});
    at[1] = f.draws.size();
    for (int i = 0; i < 4; i++)
    {
      Draw& cloud = f.Add(Kind::Polygon, kCloud, {i * 80, top, i * 80 + 80, end}, true);
      cloud.projection = Projection::Perspective;
      cloud.solid = false;
    }
    for (int i = 0; i < 4; i++)
      f.Add(Kind::Polygon, kTower + i, {100 + i * 40, 30, 140 + i * 40, 150}).projection = Projection::Perspective;
    at[2] = f.draws.size() - 1;
    at[3] = f.draws.size();
    f.Tiles(kWall, {0, 80, 96, 160}); // a palette each, and the window between them
    f.Tiles(kWall + 1, {224, 80, W, 160});
    f.Tiles(kWall + 2, {0, 160, W, 176});
    const size_t hero = f.draws.size();
    const int x = 24 + (t < 200 ? t : 400 - t); // walks there and back
    f.Add(Kind::Sprite, kHero, {x, 136, x + 24, 184});
    at[4] = f.draws.size();
    f.Tiles(kGround, {0, 176, W, 208});
    at[5] = f.draws.size();
    for (int i = 0; i < 6; i++) // the HUD
      f.Add(Kind::Sprite, kFont, {8 + i * 8, 8, 16 + i * 8, 16});
    const std::vector<uint8_t> g = f.RunInto(b, t % 2 ? 512 : 0, 0);
    if (t < 100)
      continue;
    const auto layer = [&](size_t i) { return b.GroupLayer(g[i]); };
    CHECK_EQ(b.GetStats().kept_groups, 0); // nothing of the menus counts any more
    CHECK_EQ(layer(at[0]), kBackdrop);
    CHECK_EQ(layer(at[1]), kBackdrop);
    CHECK(layer(at[2]) > kBackdrop);
    CHECK(layer(at[3]) > layer(at[2]));
    CHECK(layer(hero) > layer(at[3]));
    CHECK(layer(at[4]) > layer(hero));
    CHECK_EQ(layer(at[5]), kHud);
    for (int i = 0; i < 6; i++)
    {
      if (t == 100)
        settled[i] = layer(at[i]);
      CHECK_EQ(layer(at[i]), settled[i]); // and none of them moves
    }
  }
}

/// Castlevania's hall: the floor's tiles, then the wall's, which sit on it, over a sky that shows beside them.
void TestFloorUnderWall()
{
  std::printf("a floor and its wall\n");
  Buckets b;
  for (int t = 0; t < 120; t++)
  {
    Frame f;
    const int x = t < 60 ? 240 : 0; // it comes into the picture
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    f.Add(Kind::Sprite, kSky, {0, 0, W, H});
    const size_t floor = f.draws.size();
    f.Tiles(kTileset, {x, 192, W, 224});
    const size_t wall = f.draws.size();
    f.Tiles(kHills + (t < 60 ? 0 : 1), {x, 32, W, 192}); // the next part of the wall: another palette
    const size_t hero = f.draws.size();
    f.Add(Kind::Sprite, kHero, {280 - t, 144, 304 - t, 192});
    const std::vector<uint8_t> g = f.Run(b);
    if (t < 90)
      continue;
    CHECK(b.GroupLayer(g[wall]) % 2 == 1);
    CHECK_EQ(b.GroupLayer(g[floor]), b.GroupLayer(g[wall]));
    CHECK(b.GroupLayer(g[hero]) > b.GroupLayer(g[wall]));
  }
}

/// Tokimeki Memorial's memory card menu: a picture in two rows of big tiles, each row with one more beyond the edge.
void TestPictureBeyondTheEdge()
{
  std::printf("a picture with tiles out of sight\n");
  Buckets b;
  for (int t = 0; t < 80; t++)
  {
    Frame f;
    f.Add(Kind::Fill, 0, {0, 0, W, H});
    for (int picture = 0; picture < 2; picture++) // the paper, then the windows on it
      for (int y = 0; y < 2; y++)
        for (int x = 0; x < 4; x++)
          f.Add(Kind::Sprite, 0x1000 + picture * 16 + y * 4 + x, {x * 128, y * 120, x * 128 + 128, y * 120 + 120});
    f.Add(Kind::Sprite, kHero, {100 + t, 100, 116 + t, 116}); // the pointer
    const std::vector<uint8_t> g = f.Run(b);
    if (t < 30)
      continue;
    for (int picture = 0; picture < 2; picture++)
      for (const int i : {1, 2, 4, 5, 6})
        CHECK_EQ(b.GroupLayer(g[1 + picture * 8 + i]), b.GroupLayer(g[1 + picture * 8]));
  }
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
  TestScreenDrawnOnce();
  TestTypedOnce();
  TestPointerAfterHud();
  Test3DPiecesIn2D();
  TestPaletteCycle();
  TestPersonOverScene();
  TestBoxAfterHud();
  TestOverlappingPages();
  TestScrollingText();
  TestCastleAfterMenus();
  TestFloorUnderWall();
  TestPictureBeyondTheEdge();
  TestDeterministic();
  std::printf("%d checks, %d failed\n", s_checks, s_failures);
  return s_failures == 0 ? 0 : 1;
}
