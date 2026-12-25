// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// LayerBuckets (layer_buckets.h has the design).

#include "layer_buckets.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace LayerBuckets {

namespace {

// Thresholds, permille of the screen unless said otherwise.
constexpr int64_t kBackdropCover = 850;   // a backdrop covers this much
constexpr int64_t kCloudsStay = 500;      // see-through 3D that was the backdrop's stays there over this much
constexpr int64_t kNoClaimCover = 600;    // a semi-transparent draw this big makes no claim
constexpr int64_t kEdgeBand = 150;        // HUD: sits within this share of an edge...
constexpr int64_t kEdgeThick = 450;       // ...and reaches at most this far in from it...
constexpr int64_t kEdgeThickWide = 200;   // ...or this far when it is wider than kWide (a ground strip isn't a HUD)
constexpr int64_t kWide = 600;
constexpr int64_t kHudBoxCover = 450;     // a text box is at most this big
constexpr uint32_t kWindowDraws = 16;     // a window is a few draws (a frame), not a piece of the scene in tiles
constexpr int64_t kHudPieceDraw = 25;     // a HUD piece outside a box is drawn in small bits (glyphs, icons)
constexpr int kHudAge = 20;               // frames a HUD piece has been around (not needed inside a HUD box)
constexpr int kMotionStep = 128;          // motion score: + this a frame it moves, times 7/8 every frame
constexpr int kHudMotion = 160;           // a HUD piece's motion score is below this
constexpr int kMovedMotion = 600;         // this much (moving a good few frames running): it walks about
constexpr int kApartMotion = 200;         // motion scores this far apart: one of the two moves past the other
constexpr int kBoxStill = 3;              // frames a text box holds still
constexpr int64_t kBoxInside = 900;       // a piece is in a box when this much of it is
constexpr int kTiledDraws = 12;           // a tiled plane: this many draws...
constexpr int64_t kTiledDensity = 700;    // ...filling this much of their union...
constexpr int64_t kTiledWidth = 300;      // ...at least this wide
constexpr int64_t kPlaneCover = 450;      // a group over this much is a plane whatever it is
constexpr int64_t kSurelyPlane = 700;     // a run of tiles over this much is one even if its pieces were sprites
constexpr int64_t kSpriteMaxDraw = 450;   // a sprite's biggest single draw
constexpr int64_t kBigTile = 60;          // a draw this big is a piece of a picture (a plane cut in big tiles)
constexpr int64_t kBackdropOverlap = 1150; // tiles of a backdrop may add up to this much (they overlap a little)
constexpr int64_t kWallSpan = 500;        // a picture in tiles all over this much of the screen, with holes in it...
constexpr int64_t kWallCover = 180;       // ...that fills this much of it, is a plane (a wall with a window)
constexpr int64_t kApartCover = 100;      // a plane this big can be in front of a character, or behind him
constexpr int64_t kActorCover = 150;      // a character is at most this big
constexpr int64_t kSettledWeight = 8;     // moving a settled plane costs this much more than a new one elsewhere
constexpr int64_t kTogetherCost = 1 << 20; // two planes with a character between them at one depth: only if they must
constexpr uint32_t kSwirlPieces = 128;    // see-through pieces without a texture in one frame: a swirl, not windows
constexpr uint32_t kNew3D = 30;           // frames without 3D pieces after which the next ones are another thing
constexpr int kAnchorSlack = 2;
constexpr int32_t kFrameSlack = 10;
constexpr int64_t kPictureCover = 40;     // tiles of one picture adding up to this much: a sprite in pieces       // a box's frame may stick out this far around it           // pixels a still piece may wobble
constexpr uint8_t kMaxRunOrdinal = 3;
constexpr uint8_t kMaxBoxOrdinal = 15;    // untextured ones are often boxes: one group each
constexpr int64_t kScattered = 120;       // small pieces spread over the screen that fill less than this (or half of it): no plane
constexpr int64_t kScenePiece = 60;       // a piece of the scene drawn after a HUD piece fills at least this much
constexpr int64_t kLoneHudPiece = 60;     // a lone piece of the HUD is at most this big
constexpr int64_t kBig3D = 250;           // 3D pieces spreading over this much are a plane, else they stand on one
constexpr int32_t kPanelFrame = 22;       // a HUD box's frame pieces reach this far out of it
constexpr int32_t kPanelSide = 10;        // a box that holds things is at least this wide and high
constexpr int kCell = 16;                 // a cell of the memory map
constexpr int kCellsX = kMemoryWidth / kCell, kCellsY = kMemoryHeight / kCell;
constexpr uint32_t kIdleFrom = 4;         // frames in a row with no draws until what is shown settles by itself...
constexpr uint32_t kIdleFrames = 48;      // ...for this many frames

constexpr uint64_t Mix(uint64_t x)
{
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdull;
  x ^= x >> 33;
  x *= 0xc4ceb9fe1a85ec53ull;
  x ^= x >> 33;
  return x;
}

int64_t Area(const Rect& r)
{
  return (r.x1 > r.x0 && r.y1 > r.y0) ? int64_t{r.x1 - r.x0} * (r.y1 - r.y0) : 0;
}

Rect Intersect(const Rect& a, const Rect& b)
{
  return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}

Rect Union(const Rect& a, const Rect& b)
{
  if (Area(a) == 0)
    return b;
  if (Area(b) == 0)
    return a;
  return {std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
}

int Abs(int v)
{
  return v < 0 ? -v : v;
}

// Held to an edge of a W x H screen: in the band along it and not reaching far in. `box`: a text box may be wide and
// still reach kEdgeThick in; anything else that wide only kEdgeThickWide (a ground strip isn't a HUD). A piece in the
// middle of the screen (a portrait, a menu cursor) is never HUD by itself.
bool AtEdge(const Rect& r, int64_t W, int64_t H, bool box)
{
  const bool wide_x = int64_t{r.x1 - r.x0} * 1000 > kWide * W;
  const bool wide_y = int64_t{r.y1 - r.y0} * 1000 > kWide * H;
  const int64_t thick_y = (wide_x && !box) ? kEdgeThickWide : kEdgeThick;
  const int64_t thick_x = (wide_y && !box) ? kEdgeThickWide : kEdgeThick;
  const bool top = int64_t{r.y0} * 1000 <= kEdgeBand * H && int64_t{r.y1} * 1000 <= thick_y * H;
  const bool bottom = int64_t{r.y1} * 1000 >= (1000 - kEdgeBand) * H && int64_t{H - r.y0} * 1000 <= thick_y * H;
  const bool left = int64_t{r.x0} * 1000 <= kEdgeBand * W && int64_t{r.x1} * 1000 <= thick_x * W;
  const bool right = int64_t{r.x1} * 1000 >= (1000 - kEdgeBand) * W && int64_t{W - r.x0} * 1000 <= thick_x * W;
  return top || bottom || left || right;
}

Rect Grow(const Rect& r, int32_t by)
{
  return {r.x0 - by, r.y0 - by, r.x1 + by, r.y1 + by};
}

bool Inside(const Rect& r, const Rect& box)
{
  const int64_t own = Area(r);
  return own > 0 && Area(box) > own && Area(Intersect(r, box)) * 1000 >= kBoxInside * own;
}

// A set of groups.
struct GroupSet
{
  uint64_t bits[4] = {};
  void Add(uint8_t g) { bits[g >> 6] |= uint64_t{1} << (g & 63); }
  bool Has(uint8_t g) const { return (bits[g >> 6] >> (g & 63)) & 1; }
  void operator|=(const GroupSet& o)
  {
    for (int i = 0; i < 4; i++)
      bits[i] |= o.bits[i];
  }
};

// The groups that may have pixels in a cell of memory: `now` since `frame` began, `before` from earlier frames.
// Draws that fill the cell in one frame end what was there before.
struct Cell
{
  GroupSet before, now;
  uint32_t frame = 0;
  int32_t filled = 0;
};

Rect ClipToMemory(const Rect& r)
{
  return Intersect(r, {0, 0, kMemoryWidth, kMemoryHeight});
}

} // namespace

LayerInfo DescribeLayer(int id)
{
  // 0 back .. 1 front; sprites are their plane plus kSpriteLift.
  static constexpr float kPlaneDepth[3] = {0.30f, 0.55f, 0.80f};
  switch (id)
  {
    case kBackdrop:
      return {kBackdrop, 0.0f, kFlagBackdrop};
    case kFarPlane:
    case kMidPlane:
    case kNearPlane:
      return {static_cast<uint8_t>(id), kPlaneDepth[(id - 1) / 2], 0};
    case kFarSprites:
    case kMidSprites:
    case kNearSprites:
      return {static_cast<uint8_t>(id), kPlaneDepth[(id - 2) / 2] + kSpriteLift, kFlagSprite};
    case kHud:
    default:
      return {kHud, 1.0f, kFlagHud};
  }
}

// A group across frames.
struct Buckets::Group
{
  bool in_use = false;
  uint64_t key = 0;
  uint8_t panel = 0;        // the group of the HUD box these pieces are in: they go where it goes
  uint32_t last_seen = 0;   // frame number
  uint32_t drawn_before = 0; // the frame before that one it was drawn in
  uint32_t age = 0;         // frames seen
  bool has_layer = false;
  uint8_t layer = kBackdrop;
  uint8_t candidate = kBackdrop;
  int candidate_frames = 0;
  Rect anchor_rect;                 // where it was when it last moved (slow movers add up)
  int64_t anchor_cx = 0, anchor_cy = 0; // area-weighted centre then, 1/16 pixel
  int still_frames = 0;             // frames in a row it held still
  int motion = 0;                   // motion score
  bool glow = false;                // has been many see-through pieces without a texture: an effect, not a window
  bool floor = false;               // a strip of tiles that went with the wall on it: it stays with it
  bool overlay = false;
  bool moved = false;               // it has walked about at some point: a character, never a HUD piece             // last frame: semi-transparent over most of the screen: no claim from now on
};

// A group's draws in this frame.
struct Buckets::FrameGroup
{
  bool touched = false;
  bool kept = false;          // not drawn this frame: still on the screen from an earlier one
  uint64_t first = 0, last = 0; // draw order, counted on over the frames
  uint32_t draws = 0;
  Rect rect;                  // union, clipped to the screen
  int64_t area_sum = 0;
  int64_t cx_sum = 0, cy_sum = 0; // draw centres (1/2 pixel) times area
  int64_t max_draw_area = 0;
  uint32_t sprites = 0, perspective = 0;
  bool semi = false, textured = false;
  uint32_t semi_draws = 0;
  uint32_t tile_draws = 0;    // textured pieces 8, 16, 32 or 64 pixels a side: a plane drawn in tiles
  uint32_t fills_uploads = 0, uploads = 0;
  uint32_t z_count = 0;
  int64_t z_sum = 0;          // 1/4096
  uint32_t scroll_count = 0;
  int64_t scroll_sum = 0;     // |dx| + |dy|
};

struct Buckets::Impl
{
  Group groups[256];
  FrameGroup frame[256];
  FrameGroup last[256];                   // each group's last frame
  std::unordered_map<uint64_t, uint8_t> by_key;
  struct Run
  {
    uint8_t seen = 0;      // runs of this kind of draw so far this frame
    uint8_t ordinal = 0;   // the current one
    uint32_t sep = 0;      // `separators` at its last draw
  };
  std::unordered_map<uint64_t, Run> runs; // base key -> its runs this frame
  uint32_t separators = 0;                // draws so far this frame that end other kinds' runs
  uint32_t glass = 0;                     // see-through 2D pieces without a texture so far this frame
  bool swirl = false;                     // the last frame had so many of them that they are an effect, no windows
  bool opaque_3d = false;                 // an opaque 3D piece was drawn this frame
  uint32_t frame_no = 1;
  uint32_t draws = 0, no_claim = 0;
  uint32_t max_index = 0;
  uint64_t order_base = 0;                // draws of all frames before this one
  uint32_t idle = 0;                      // frames in a row with no draws
  std::vector<Cell> cells;                // the memory map, made with the first target
  Rect buffers[2], shown;                 // where the last frames were drawn, and what was shown last
  uint32_t pins_frame = 0;                // `pins` is of this frame
  GroupSet pins;                          // groups that may be on the screen: their ids aren't given away
  int32_t w = 1, h = 1;
  std::vector<uint8_t> touched;
  // The HUD's boxes: what is drawn in or around one is part of it. The last frame's, and this frame's as they come.
  // `open`: on the screen under what is drawn now (drawn already this frame, or for good some frames ago).
  struct Panel
  {
    uint8_t group;
    Rect rect;
    bool open, drawn;
  };
  std::vector<Panel> panels;
  bool explain = false;
  std::string explain_text;

  Cell& At(int x, int y) { return cells[static_cast<size_t>(y) * kCellsX + x]; }

  // The cell as of this frame.
  void Turn(Cell& c) const
  {
    if (c.frame == frame_no)
      return;
    c.before |= c.now;
    c.now = {};
    c.filled = 0;
    c.frame = frame_no;
  }

  void Write(const Rect& target, uint8_t g, bool fills)
  {
    const Rect r = ClipToMemory(target);
    if (Area(r) == 0)
      return;
    if (cells.empty())
      cells.resize(static_cast<size_t>(kCellsX) * kCellsY);
    for (int y = r.y0 / kCell; y <= (r.y1 - 1) / kCell; y++)
      for (int x = r.x0 / kCell; x <= (r.x1 - 1) / kCell; x++)
      {
        Cell& c = At(x, y);
        Turn(c);
        c.now.Add(g);
        if (!fills || c.filled >= kCell * kCell)
          continue;
        c.filled += static_cast<int32_t>(
          Area(Intersect(r, {x * kCell, y * kCell, x * kCell + kCell, y * kCell + kCell})));
        if (c.filled >= kCell * kCell)
          c.before = {};
      }
  }

  // For each two of this frame's groups (in `touched`'s order), the cells of `buffer` that the first was drawn in and
  // that may have the second's pixels too. A group with itself: its cells.
  std::vector<uint16_t> Overlaps(const Rect& buffer)
  {
    const size_t n = touched.size();
    std::vector<uint16_t> out;
    const Rect r = ClipToMemory(buffer);
    if (cells.empty() || Area(r) == 0)
      return out;
    out.resize(n * n);
    uint8_t at[256];
    std::fill(std::begin(at), std::end(at), uint8_t{255});
    for (size_t i = 0; i < n; i++)
      at[touched[i]] = static_cast<uint8_t>(i);
    for (int y = r.y0 / kCell; y <= (r.y1 - 1) / kCell; y++)
      for (int x = r.x0 / kCell; x <= (r.x1 - 1) / kCell; x++)
      {
        const Cell& c = At(x, y);
        if (c.frame != frame_no)
          continue;
        uint8_t now[256], all[256];
        int nows = 0, alls = 0;
        for (int w = 0; w < 4; w++)
          for (uint64_t bits = c.now.bits[w] | c.before.bits[w]; bits; bits &= bits - 1)
          {
            const int g = w * 64 + __builtin_ctzll(bits);
            if (at[g] == 255)
              continue;
            all[alls++] = at[g];
            if (c.now.Has(static_cast<uint8_t>(g)))
              now[nows++] = at[g];
          }
        for (int a = 0; a < nows; a++)
          for (int b = 0; b < alls; b++)
            out[now[a] * n + all[b]]++;
      }
    return out;
  }

  // Every group that may have pixels in `r`.
  void Collect(const Rect& r_, GroupSet* out)
  {
    const Rect r = ClipToMemory(r_);
    if (cells.empty() || Area(r) == 0)
      return;
    for (int y = r.y0 / kCell; y <= (r.y1 - 1) / kCell; y++)
      for (int x = r.x0 / kCell; x <= (r.x1 - 1) / kCell; x++)
      {
        const Cell& c = At(x, y);
        *out |= c.before;
        *out |= c.now;
      }
  }
};

Buckets::Buckets() : m(std::make_unique<Impl>())
{
  Reset();
}

Buckets::~Buckets() = default;

void Buckets::Reset()
{
  const int32_t w = m->w, h = m->h; // the screen stays (a reset in the middle of a frame)
  *m = Impl{};
  m->w = w;
  m->h = h;
  std::memset(m_table, kBackdrop, sizeof(m_table));
  m_stats = {};
}

void Buckets::BeginFrame(int32_t screen_width, int32_t screen_height)
{
  m->w = std::max(screen_width, 1);
  m->h = std::max(screen_height, 1);
}

uint8_t Buckets::AddDraw(const Draw& d)
{
  Impl& s = *m;
  if (d.offscreen)
    return kNoClaim;

  const Rect screen{0, 0, s.w, s.h};
  const Rect r = Intersect(d.rect, screen);
  const int32_t dw = d.rect.x1 - d.rect.x0, dh = d.rect.y1 - d.rect.y0;
  const auto tile_side = [](int32_t v) { return v == 8 || v == 16 || v == 32 || v == 64; };
  const bool tile = (d.kind == Kind::Sprite || d.kind == Kind::Polygon) && d.texture_key != 0 && tile_side(dw) &&
                    tile_side(dh);
  const int64_t area = Area(r);
  const int64_t screen_area = int64_t{s.w} * s.h;
  if (d.semi_transparent && area * 1000 >= kNoClaimCover * screen_area)
  {
    s.no_claim++;
    return kNoClaim;
  }
  const bool solid_3d = (d.projection == Projection::Perspective);

  // The group: kind of draw, then which run of that kind this is in the frame.
  const uint8_t shape = (d.kind == Kind::Sprite)                                      ? 1 :
                        (d.kind == Kind::Line)                                        ? 2 :
                        (d.kind == Kind::Fill)                                        ? 3 :
                        (d.kind == Kind::Upload)                                      ? 4 :
                        (d.projection == Projection::Perspective)                     ? 5 :
                                                                                        0;
  // A 3D object is one thing whatever its textures and blending. See-through 3D before the frame's first opaque piece
  // is on its own: the clouds a game draws on its sky, before the tower that turns in front of them (Castlevania).
  const bool veil = solid_3d && d.semi_transparent && !s.opaque_3d;
  s.opaque_3d |= solid_3d && !d.semi_transparent;
  s.glass += (d.texture_key == 0 && d.semi_transparent && !solid_3d) ? 1u : 0u;
  const auto base_in = [&](uint8_t box) {
    return solid_3d ?
             Mix((uint64_t{5} << 1) | (veil ? 1u : 0u)) :
             Mix(d.texture_key ^ Mix((uint64_t{shape} << 1) | (d.semi_transparent ? 1u : 0u) | (uint64_t{box} << 8)));
  };
  const auto key_of = [](uint64_t base, uint8_t ordinal) {
    return Mix(base + 0x9e3779b97f4a7c15ull * (uint64_t{ordinal} + 1));
  };
  const uint8_t max_ordinal = d.texture_key ? kMaxRunOrdinal : kMaxBoxOrdinal;

  // In a HUD box: its frame and text (their own groups per box, whatever else the same texture is used for). A piece
  // around a box that comes later (the last frame's) once the HUD has begun is that box's frame.
  uint8_t panel = 0;
  if (!solid_3d && area > 0)
  {
    bool hud_begun = false;
    for (const Impl::Panel& p : s.panels)
      hud_begun |= p.drawn;
    // The box itself, coming now, isn't a piece of itself.
    uint64_t own = 0;
    if (hud_begun)
    {
      const uint64_t base = base_in(0);
      const auto it = s.runs.find(base);
      own = key_of(base, it == s.runs.end()               ? uint8_t{0} :
                         it->second.sep != s.separators ? std::min<uint8_t>(it->second.seen, max_ordinal) :
                                                          it->second.ordinal);
    }
    for (size_t i = s.panels.size(); i-- > 0 && panel == 0;)
    {
      const Impl::Panel& p = s.panels[i];
      if ((p.open && Inside(r, p.rect)) ||
          (hud_begun && Inside(r, Grow(p.rect, kPanelFrame)) && s.groups[p.group].key != own))
        panel = p.group;
    }
  }

  const uint64_t base = base_in(panel);
  // A new run of this kind when something other than tiles was drawn since its last draw (the tileset again
  // after the sprites is another plane; tiles of one picture with their palettes mixed are one run each).
  const auto [run_it, fresh] = s.runs.try_emplace(base);
  Impl::Run& run = run_it->second;
  if (fresh || (run.sep != s.separators && panel == 0))
  {
    run.ordinal = std::min<uint8_t>(run.seen, max_ordinal);
    if (run.seen < 255)
      run.seen++;
  }
  const uint8_t ordinal = run.ordinal;
  if (!tile)
    s.separators++;
  run.sep = s.separators;
  const uint64_t key = key_of(base, ordinal);

  uint8_t g;
  if (const auto it = s.by_key.find(key); it != s.by_key.end())
  {
    g = it->second;
  }
  else
  {
    // A free id, else the one seen longest ago (never one seen this frame, nor one that may still be on the
    // screen: its pixels would change layer).
    const auto pinned = [&s](int i) {
      if (s.pins_frame != s.frame_no)
      {
        s.pins = {};
        s.Collect(s.buffers[0], &s.pins);
        s.Collect(s.buffers[1], &s.pins);
        s.Collect(s.shown, &s.pins);
        s.pins_frame = s.frame_no;
      }
      return s.pins.Has(static_cast<uint8_t>(i));
    };
    g = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 1; i <= kMaxGroups; i++)
    {
      const Group& c = s.groups[i];
      if (!c.in_use)
      {
        g = static_cast<uint8_t>(i);
        break;
      }
      if (c.last_seen != s.frame_no && c.last_seen < oldest && !pinned(i))
      {
        oldest = c.last_seen;
        g = static_cast<uint8_t>(i);
      }
    }
    if (g == 0)
    {
      s.no_claim++;
      return kNoClaim; // every id is on the screen: keep what's below
    }
    if (s.groups[g].in_use)
    {
      s.by_key.erase(s.groups[g].key);
      m_stats.evictions++;
    }
    s.groups[g] = Group{};
    s.groups[g].in_use = true;
    s.last[g] = FrameGroup{};
    s.groups[g].key = key;
    s.groups[g].panel = panel;
    s.by_key[key] = g;
    m_table[g] = kBackdrop;
  }

  Group& grp = s.groups[g];
  FrameGroup& f = s.frame[g];
  // 3D pieces share a key whatever they are: after a while without any, these are something else (a castle's tower, not
  // the logo before it), and settle anew.
  if (solid_3d && grp.last_seen != 0 && s.frame_no - grp.last_seen > kNew3D)
  {
    grp = Group{};
    grp.in_use = true;
    grp.key = key;
    grp.panel = panel;
    s.last[g] = FrameGroup{};
  }
  if (!f.touched)
  {
    f = FrameGroup{};
    f.touched = true;
    f.first = s.order_base + d.index;
    s.touched.push_back(g);
  }
  if (grp.last_seen != s.frame_no)
    grp.drawn_before = grp.last_seen;
  grp.last_seen = s.frame_no;
  f.last = s.order_base + d.index;
  f.draws++;
  f.rect = Union(f.rect, r);
  f.area_sum += area;
  f.cx_sum += int64_t{r.x0 + r.x1} * area;
  f.cy_sum += int64_t{r.y0 + r.y1} * area;
  f.max_draw_area = std::max(f.max_draw_area, area);
  f.sprites += (d.kind == Kind::Sprite) ? 1u : 0u;
  f.perspective += solid_3d ? 1u : 0u;
  f.semi |= d.semi_transparent;
  f.semi_draws += d.semi_transparent ? 1u : 0u;
  f.tile_draws += tile ? 1u : 0u;
  f.textured |= (d.texture_key != 0);
  f.fills_uploads += (d.kind == Kind::Fill || d.kind == Kind::Upload) ? 1u : 0u;
  f.uploads += (d.kind == Kind::Upload) ? 1u : 0u;
  if (d.has_z)
  {
    const float z = std::clamp(0.5f * (d.z_min + d.z_max), 0.0f, 1.0f);
    f.z_sum += static_cast<int64_t>(z * 4096.0f);
    f.z_count++;
  }
  if (d.has_scroll)
  {
    f.scroll_sum += Abs(d.scroll_dx) + Abs(d.scroll_dy);
    f.scroll_count++;
  }
  s.draws++;
  s.max_index = std::max(s.max_index, d.index);
  // A fade or glow drawn in pieces (each too small to be no claim by itself): its group was one last frame.
  if (grp.overlay)
  {
    s.no_claim++;
    return kNoClaim;
  }
  // A box of the HUD, or what may be one the first time it is drawn: what comes after it can be in it.
  {
    const auto at = std::find_if(s.panels.begin(), s.panels.end(), [g](const Impl::Panel& p) { return p.group == g; });
    const bool unknown = !grp.has_layer || grp.age < static_cast<uint32_t>(kBoxStill);
    if (at != s.panels.end())
    {
      Impl::Panel p = *at;
      if (!p.drawn && d.texture_key == 0)
        p.rect = r;
      else
        p.rect = Union(p.rect, r);
      p.open = p.drawn = true;
      s.panels.erase(at); // the last one drawn is on top
      s.panels.push_back(p);
    }
    else if (d.texture_key == 0 && !solid_3d && !(d.semi_transparent && s.swirl) && d.kind != Kind::Line &&
             d.kind != Kind::Upload && (unknown || grp.layer == kHud) && r.x1 - r.x0 >= kPanelSide &&
             r.y1 - r.y0 >= kPanelSide && area * 1000 <= kHudBoxCover * screen_area && AtEdge(r, s.w, s.h, true))
    {
      s.panels.push_back({g, r, true, true});
    }
  }
  if (d.has_target)
  {
    // Whether it hides what was there: not a texture with holes, which sprites and the HUD's pieces have.
    const bool flat = d.texture_key == 0 ||
                      (grp.has_layer ? (grp.layer == kBackdrop || (grp.layer % 2 && grp.layer != kHud)) :
                                       (tile || area * 1000 >= kBigTile * screen_area));
    s.Write(d.target, g, d.solid && flat);
  }
  return g;
}

void Buckets::Overwrite(const Rect& target)
{
  Impl& s = *m;
  const Rect r = ClipToMemory(target);
  if (Area(r) == 0 || s.cells.empty())
    return;
  // Cells it fills lose what was drawn there, this frame's too (it comes after).
  for (int y = (r.y0 + kCell - 1) / kCell; y < r.y1 / kCell; y++)
    for (int x = (r.x0 + kCell - 1) / kCell; x < r.x1 / kCell; x++)
    {
      Cell& c = s.At(x, y);
      s.Turn(c);
      c.before = {};
      c.now = {};
      c.filled = kCell * kCell;
    }
}

void Buckets::Copy(const Rect& from_, int32_t to_x, int32_t to_y)
{
  Impl& s = *m;
  const Rect from = ClipToMemory(from_);
  const int32_t dx = to_x - from_.x0, dy = to_y - from_.y0;
  const Rect to = ClipToMemory({from.x0 + dx, from.y0 + dy, from.x1 + dx, from.y1 + dy});
  if (Area(from) == 0 || Area(to) == 0)
    return;
  if (s.cells.empty())
    s.cells.resize(static_cast<size_t>(kCellsX) * kCellsY);
  std::vector<std::pair<int, GroupSet>> put; // read first: the two may share cells
  for (int y = to.y0 / kCell; y <= (to.y1 - 1) / kCell; y++)
    for (int x = to.x0 / kCell; x <= (to.x1 - 1) / kCell; x++)
    {
      const Rect r = Intersect(to, {x * kCell, y * kCell, x * kCell + kCell, y * kCell + kCell});
      GroupSet set;
      s.Collect({r.x0 - dx, r.y0 - dy, r.x1 - dx, r.y1 - dy}, &set);
      put.emplace_back(y * kCellsX + x, set);
    }
  for (const auto& [at, set] : put)
  {
    Cell& c = s.cells[static_cast<size_t>(at)];
    s.Turn(c);
    const Rect cell{(at % kCellsX) * kCell, (at / kCellsX) * kCell, (at % kCellsX) * kCell + kCell,
                    (at / kCellsX) * kCell + kCell};
    if (Area(Intersect(cell, to)) == kCell * kCell)
    {
      c.before = {};
      c.now = {};
      c.filled = kCell * kCell;
    }
    c.now |= set;
  }
}

uint32_t Buckets::VisibleLayers(const Rect& shown)
{
  m->shown = shown;
  GroupSet set;
  m->Collect(shown, &set);
  uint32_t used = 1u << kBackdrop;
  for (int g = 1; g <= kMaxGroups; g++)
    if (set.Has(static_cast<uint8_t>(g)))
      used |= 1u << m_table[g];
  return used;
}

bool Buckets::AddKept(const Rect& buffer_)
{
  Impl& s = *m;
  const Rect buffer = ClipToMemory(buffer_);
  if (s.cells.empty() || Area(buffer) == 0)
    return false;
  if (std::memcmp(&buffer, &s.buffers[0], sizeof(Rect)) != 0)
  {
    s.buffers[1] = s.buffers[0];
    s.buffers[0] = buffer;
  }

  // What earlier frames left in the buffer, and where. A frame that draws the whole screen has all there is to see.
  Rect where[256] = {};
  int64_t filled = 0, pixels = 0;
  for (int y = buffer.y0 / kCell; y <= (buffer.y1 - 1) / kCell; y++)
    for (int x = buffer.x0 / kCell; x <= (buffer.x1 - 1) / kCell; x++)
    {
      const Cell& c = s.At(x, y);
      GroupSet set = c.before;
      if (c.frame != s.frame_no)
        set |= c.now;
      // By pixels: a cell at the buffer's edge is never all drawn (Castlevania's picture begins at line 4), and a row
      // of those kept the menus before the game in the picture for as long as it ran.
      const int64_t seen = Area(Intersect(buffer, {x * kCell, y * kCell, x * kCell + kCell, y * kCell + kCell}));
      pixels += seen;
      filled += (c.frame == s.frame_no) ? std::min<int64_t>(c.filled, seen) : 0;
      const Rect r{x * kCell - buffer_.x0, y * kCell - buffer_.y0, (x + 1) * kCell - buffer_.x0,
                   (y + 1) * kCell - buffer_.y0};
      for (int i = 0; i < 4; i++)
        for (uint64_t bits = set.bits[i]; bits; bits &= bits - 1)
        {
          const int g = i * 64 + __builtin_ctzll(bits);
          where[g] = Union(where[g], r);
        }
    }

  if (filled * 1000 >= kBackdropCover * pixels)
    return false;

  const size_t drawn_groups = s.touched.size();
  for (int g = 1; g <= kMaxGroups; g++)
  {
    const FrameGroup& old = s.last[g];
    FrameGroup& f = s.frame[g];
    if (Area(where[g]) == 0 || !s.groups[g].in_use || old.draws == 0)
      continue;
    const Rect left = Intersect(old.rect, where[g]);
    if (Area(left) == 0)
      continue;
    if (!f.touched)
    {
      f = old;
      f.kept = true;
      f.touched = true;
      f.rect = left;
      s.touched.push_back(static_cast<uint8_t>(g));
      continue;
    }
    // Drawn again in part (a glyph more, a piece of the scene over an old cursor): it is all of it, at its old
    // place in the order. Something drawn every frame somewhere else is moving: it is where it is now.
    const Rect now = f.rect;
    if (Area(Intersect(now, left)) != Area(now) && s.groups[g].drawn_before + 2 >= s.frame_no)
      continue;
    if (Area(Intersect(now, left)) == Area(left) && f.draws * 10 >= old.draws * 9)
      continue; // all of it drawn again
    const FrameGroup add = f;
    const Rect all = Union(left, now);
    if (old.area_sum + add.area_sum <= Area(all))
    {
      f.draws += old.draws;
      f.area_sum += old.area_sum;
      f.cx_sum += old.cx_sum;
      f.cy_sum += old.cy_sum;
      f.sprites += old.sprites;
      f.perspective += old.perspective;
      f.semi_draws += old.semi_draws;
      f.tile_draws += old.tile_draws;
      f.fills_uploads += old.fills_uploads;
      f.uploads += old.uploads;
    }
    else if (old.area_sum > add.area_sum)
    {
      f = old;
      f.touched = true;
    }
    f.max_draw_area = std::max(old.max_draw_area, add.max_draw_area);
    f.semi = old.semi || add.semi;
    f.textured = old.textured || add.textured;
    f.rect = all;
    f.first = old.first;
    f.last = old.last;
    f.kept = false;
  }
  m_stats.kept_groups = static_cast<uint32_t>(s.touched.size() - drawn_groups);
  return !s.touched.empty();
}

void Buckets::Commit(uint8_t g, uint8_t proposed)
{
  Group& grp = m->groups[g];
  // New: at once. Settling in: after kSettleHold frames the same (a game drawing two buffers may look different in
  // each: no flicker between two layers).
  if (grp.has_layer && grp.age > static_cast<uint32_t>(kSettleHold) &&
      grp.age <= static_cast<uint32_t>(kSettleFrames) && proposed != grp.layer)
  {
    grp.candidate_frames = (proposed == grp.candidate) ? grp.candidate_frames + 1 : 1;
    grp.candidate = proposed;
    if (grp.candidate_frames < kSettleHold)
    {
      m_table[g] = grp.layer;
      return;
    }
  }
  if (!grp.has_layer || grp.age <= static_cast<uint32_t>(kSettleFrames))
  {
    if (grp.has_layer && grp.layer != proposed)
      m_stats.settle_changes++;
    grp.layer = proposed;
    grp.candidate = proposed;
    grp.candidate_frames = 0;
    grp.has_layer = true;
  }
  else if (proposed == grp.layer)
  {
    grp.candidate = proposed;
    grp.candidate_frames = 0;
  }
  else
  {
    if (proposed == grp.candidate)
      grp.candidate_frames++;
    else
    {
      grp.candidate = proposed;
      grp.candidate_frames = 1;
    }
    if (grp.candidate_frames >= kHysteresisFrames)
    {
      if (m->explain)
      {
        char line[64];
        std::snprintf(line, sizeof(line), "change g%u %u -> %u\n", g, grp.layer, proposed);
        m->explain_text += line;
      }
      grp.layer = proposed;
      grp.candidate_frames = 0;
      m_stats.bucket_changes++;
    }
  }
  m_table[g] = grp.layer;
}

void Buckets::EndFrame(const Rect* buffer)
{
  Impl& s = *m;
  m_stats.kept_groups = 0;
  s.idle = s.touched.empty() ? s.idle + 1 : 0;
  if (buffer && (s.idle == 0 || (s.idle >= kIdleFrom && s.idle < kIdleFrom + kIdleFrames)))
    AddKept(*buffer);
  m_stats.draws = s.draws;
  m_stats.no_claim_draws = s.no_claim;
  if (s.explain)
  {
    char head[96];
    std::snprintf(head, sizeof(head), "frame %u: %u draws, %u no claim, screen %dx%d\n", s.frame_no, s.draws,
                  s.no_claim, s.w, s.h);
    s.explain_text = head;
  }
  if (s.touched.empty())
  {
    s.no_claim = 0;
    s.runs.clear();
    s.separators = 0;
    s.opaque_3d = false;
    s.glass = 0;
    return;
  }

  // Another palette or texture page for the same pieces (Castlevania turns a tile set's palettes every few frames):
  // the group they were in until the last frame passes on what it was, or they would change layer every time.
  for (const uint8_t g : s.touched)
  {
    const FrameGroup& f = s.frame[g];
    Group& grp = s.groups[g];
    if (f.kept || !f.textured || grp.drawn_before + 1 == s.frame_no)
      continue;
    for (int h = 1; h <= kMaxGroups; h++)
    {
      const Group& from = s.groups[h];
      const FrameGroup& old = s.last[h];
      if (h == g || !from.in_use || !from.has_layer || from.last_seen + 1 != s.frame_no || from.panel != grp.panel ||
          !old.textured || old.semi != f.semi || old.draws != f.draws || old.area_sum != f.area_sum ||
          old.max_draw_area != f.max_draw_area || std::memcmp(&old.rect, &f.rect, sizeof(Rect)) != 0)
      {
        continue;
      }
      const Group own = grp;
      grp = from;
      grp.key = own.key;
      grp.last_seen = own.last_seen;
      grp.drawn_before = own.drawn_before;
      break;
    }
  }

  const int64_t W = s.w, H = s.h, A = W * H;
  std::vector<uint8_t>& order = s.touched;
  std::sort(order.begin(), order.end(),
            [&s](uint8_t a, uint8_t b) { return s.frame[a].first < s.frame[b].first; });

  enum Role : uint8_t
  {
    kRoleNone,
    kRoleBackdrop,
    kRoleHud,
    kRoleSprite,
    kRolePlane,
  };
  std::vector<Role> role(order.size(), kRoleNone);
  std::vector<int64_t> cover(order.size());

  // Stillness against the last frame, and coverage.
  for (size_t i = 0; i < order.size(); i++)
  {
    Group& grp = s.groups[order[i]];
    const FrameGroup& f = s.frame[order[i]];
    cover[i] = Area(f.rect) * 1000 / A;
    // It held still: its top left corner and its centre are within kAnchorSlack of where it was when it last
    // moved (one sprite of two moving moves the centre; text being typed keeps its corner but moves its
    // centre, and is caught by the text box rule instead).
    const Rect& p = grp.anchor_rect;
    const int64_t cx = f.area_sum ? f.cx_sum * 8 / f.area_sum : 0, cy = f.area_sum ? f.cy_sum * 8 / f.area_sum : 0;
    if (f.kept)
    {
      grp.still_frames++;
      grp.motion = grp.motion * 7 / 8;
      continue;
    }
    const bool still = grp.age > 0 && Abs(f.rect.x0 - p.x0) <= kAnchorSlack && Abs(f.rect.y0 - p.y0) <= kAnchorSlack &&
                       Abs(static_cast<int>(cx - grp.anchor_cx)) <= kAnchorSlack * 16 &&
                       Abs(static_cast<int>(cy - grp.anchor_cy)) <= kAnchorSlack * 16;
    grp.still_frames = still ? grp.still_frames + 1 : 0;
    grp.motion = grp.motion * 7 / 8 + ((still || grp.age == 0) ? 0 : kMotionStep);
    grp.moved |= grp.motion >= kMovedMotion;
    if (!still)
    {
      grp.anchor_rect = f.rect;
      grp.anchor_cx = cx;
      grp.anchor_cy = cy;
    }
  }

  // How much of the screen a group really covers: its union, but no more than its draws' area (tiles spread over
  // the screen have a big union and cover little of it).
  std::vector<int64_t> covered(order.size());
  for (size_t i = 0; i < order.size(); i++)
    covered[i] = std::min(cover[i], s.frame[order[i]].area_sum * 1000 / A);
  // A plane's piece: flat, and a big draw or all tiles; opaque, or a big textured picture drawn in the
  // semi-transparent mode (Tokimeki Memorial's scenes: most texels opaque, the see-through bit on a few).
  const auto plane_piece = [&](size_t k) {
    const FrameGroup& f = s.frame[order[k]];
    const bool big = f.max_draw_area * 1000 >= kBigTile * A;
    return f.perspective == 0 && s.groups[order[k]].panel == 0 && (!f.semi || (f.textured && big)) &&
           (big || (f.tile_draws == f.draws && f.draws > 0));
  };

  // Overlays (fades, glows) in pieces: no claim from the next frame on.
  for (size_t i = 0; i < order.size(); i++)
  {
    const FrameGroup& f = s.frame[order[i]];
    s.groups[order[i]].overlay = f.semi_draws == f.draws && cover[i] >= kNoClaimCover;
  }

  // Backdrop: the leading groups that make up the whole screen: a clear, a sky, or a picture in big tiles (one
  // group each when every tile has its own texture page). Opaque, flat, each a big piece (or nothing on screen).
  size_t lead = 0;
  {
    int64_t sum = 0;
    int64_t over = 0;        // a picture in big pieces side by side, over a clear
    std::vector<size_t> over_pieces;
    bool tiles = false; // made up of tiles (else of whole-screen pieces)
    for (size_t i = 0; i < order.size(); i++)
    {
      const FrameGroup& f = s.frame[order[i]];
      if (s.groups[order[i]].panel != 0)
        continue;
      const bool behind_all = f.perspective > 0 && covered[i] >= kBackdropCover; // a 3D sky
      // Clouds in 3D, see-through, all over the sky that is there already: a part of it, and it stays one while
      // they are over half of the screen.
      const Group& grp = s.groups[order[i]];
      if (sum >= kBackdropCover && f.perspective == f.draws && f.semi_draws == f.draws &&
          cover[i] >= ((grp.has_layer && grp.layer == kBackdrop && grp.age > 0) ? kCloudsStay : kBackdropCover))
      {
        lead = i + 1;
        continue;
      }
      if (!(cover[i] == 0 && !f.semi && f.perspective == 0) && !plane_piece(i) && !behind_all)
        break;
      if (sum >= kBackdropCover)
      {
        // Made up already: only another whole-screen piece (the sky over the clear), or the last tiles of a
        // picture in tiles.
        if (covered[i] < kBackdropCover && (!tiles || sum + covered[i] > kBackdropOverlap))
        {
          bool beside = !tiles && f.textured && f.perspective == 0 && (f.draws == 1 || f.tile_draws == f.draws) &&
                        covered[i] >= kBigTile;
          for (const size_t k : over_pieces)
            beside &= Area(Intersect(f.rect, s.frame[order[k]].rect)) * 50 <= Area(f.rect);
          if (!beside)
            break;
          over_pieces.push_back(i);
          over += covered[i];
          if (over >= kBackdropCover)
            lead = i + 1;
          continue;
        }
      }
      else
      {
        tiles |= covered[i] > 0 && covered[i] < kBackdropCover;
      }
      sum += covered[i];
      if (sum >= kBackdropCover)
        lead = i + 1;
    }
    for (size_t i = 0; i < lead; i++)
      role[i] = s.groups[order[i]].panel ? kRoleHud : kRoleBackdrop;
  }

  const auto edge = [&](size_t i, bool box) { return AtEdge(s.frame[order[i]].rect, W, H, box); };

  // Planes in tiles: a run of groups one after another, each opaque big pieces or small square tiles, that
  // together cover a good part of the screen is one plane (a picture cut in tiles, each tile with its own texture
  // page or palette).
  std::vector<size_t> unit(order.size());
  for (size_t i = 0; i < order.size(); i++)
    unit[i] = i;
  std::vector<bool> in_run(order.size(), false);
  std::vector<Role> run_role(order.size(), kRoleNone);
  for (size_t i = lead; i < order.size();)
  {
    // Pieces of one plane are at one depth and scroll together, when the console says.
    const auto together = [&](size_t a, size_t b) {
      const FrameGroup& fa = s.frame[order[a]];
      const FrameGroup& fb = s.frame[order[b]];
      if ((fa.z_count > 0) != (fb.z_count > 0) || (fa.scroll_count > 0) != (fb.scroll_count > 0))
        return false;
      if (fa.z_count && Abs(static_cast<int>(fa.z_sum / fa.z_count - fb.z_sum / fb.z_count)) > 64)
        return false;
      if (fa.scroll_count && fa.scroll_sum / fa.scroll_count != fb.scroll_sum / fb.scroll_count)
        return false;
      return true;
    };
    // A plane in small tiles is drawn with its palettes mixed (its groups' draws interleave); one in big tiles
    // piece after piece. Two planes in tiles one after the other don't interleave.
    const auto big = [&](size_t k) { return s.frame[order[k]].max_draw_area * 1000 >= kBigTile * A; };
    // Big pieces of one picture are side by side: one on top of the others is something in front of it (a person).
    // Pieces of one row or column may overlap (a picture cut in 256 pixel pages, Suikoden II's map).
    const auto beside = [&](size_t k) {
      const Rect& r = s.frame[order[k]].rect;
      for (size_t n = i; n < k; n++)
      {
        const Rect& o = s.frame[order[n]].rect;
        const bool row = r.y0 == o.y0 && r.y1 == o.y1 && (r.x0 < o.x0) == (r.x1 < o.x1) && r.x0 != o.x0 && r.x1 != o.x1;
        const bool column =
          r.x0 == o.x0 && r.x1 == o.x1 && (r.y0 < o.y0) == (r.y1 < o.y1) && r.y0 != o.y0 && r.y1 != o.y1;
        if (!row && !column && Area(Intersect(r, o)) * 50 > Area(r))
          return false;
      }
      return true;
    };
    // Tile sets drawn straight one after another are one plane too, as long as they fit side by side. Two whole
    // strips (hills, then the ground) are two planes.
    const auto strip = [&](const Rect& r, int64_t area) {
      return int64_t{r.x1 - r.x0} * 1000 >= kWide * W && area * 100 >= Area(r) * 95;
    };
    const auto fits = [&](size_t k, size_t before, const Rect& all, int64_t area, uint64_t last) {
      return !big(k) && !big(before) && s.frame[order[k]].first == last + 1 &&
             Area(Intersect(s.frame[order[k]].rect, Grow(all, 1))) > 0 &&
             !(strip(all, area) && strip(s.frame[order[k]].rect, s.frame[order[k]].area_sum)) &&
             (area + s.frame[order[k]].area_sum) * 100 <= Area(Union(all, s.frame[order[k]].rect)) * 105;
    };
    size_t j = i;
    int64_t sum = 0, area = 0;
    uint64_t last = 0;
    Rect all{};
    // Textured only: an untextured block after a picture is a box, not a piece of it. A piece beyond the screen's edge
    // doesn't end the picture (Tokimeki Memorial's menus: two rows of big tiles, each with one more out of sight).
    size_t before = i;
    for (size_t k = i; k < order.size(); k++)
    {
      const FrameGroup& f = s.frame[order[k]];
      if (k > i && f.textured && Area(f.rect) == 0 && f.perspective == 0)
      {
        last = std::max(last, f.last);
        continue;
      }
      if (!plane_piece(k) || !f.textured || !together(i, k) ||
          !(k == i || f.first < last || (big(k) && big(before) && beside(k)) || fits(k, before, all, area, last)))
        break;
      last = std::max(last, f.last);
      all = Union(all, f.rect);
      area += f.area_sum;
      sum += covered[k];
      before = k;
      j = k + 1;
    }
    // Enough of the screen: a plane. Less, but a solid picture in pieces (a portrait in 16x16 tiles, one group
    // per palette): a sprite, all of it.
    const bool plane = sum >= kPlaneCover || (sum >= kWallCover && Area(all) * 1000 >= kWallSpan * A);
    if (j - i >= 2 && (plane || sum >= kPictureCover))
    {
      for (size_t k = i; k < j; k++)
      {
        in_run[k] = true;
        run_role[k] = plane ? kRolePlane : kRoleSprite;
        unit[k] = i;
      }
    }
    i = (j > i) ? j : i + 1;
  }

  // The rest in draw order, so a piece can take the role of a box or sprite drawn before it that holds it.
  // `fallback`: what a HUD candidate is if it turns out not to be the HUD (below).
  std::vector<Role> fallback(order.size(), kRolePlane);
  std::vector<bool> holds(order.size(), false); // a HUD box or window: what is inside it is HUD
  for (size_t i = lead; i < order.size(); i++)
  {
    const FrameGroup& f = s.frame[order[i]];
    const Group& grp = s.groups[order[i]];
    const int64_t own = Area(f.rect);
    if (grp.panel) // in a HUD box: goes where that goes (below)
    {
      role[i] = kRoleHud;
      continue;
    }

    // Sprite or plane. Tiled: many draws side by side making a strip across a good part of the screen.
    const int64_t union_area = std::max<int64_t>(own, 1);
    const bool tiled = (f.draws >= static_cast<uint32_t>(kTiledDraws) && f.area_sum * 1000 >= kTiledDensity * union_area &&
                        int64_t{f.rect.x1 - f.rect.x0} * 1000 >= kTiledWidth * W) ||
                       (cover[i] > kPlaneCover &&
                        ((covered[i] > kScattered && covered[i] * 2 > cover[i]) || f.tile_draws == f.draws));
    const bool sprite = (f.textured || f.uploads == f.draws) && f.perspective == 0 &&
                        f.fills_uploads == f.uploads && !tiled && f.max_draw_area * 1000 <= kSpriteMaxDraw * A;
    fallback[i] = sprite ? kRoleSprite : kRolePlane;
    if (f.perspective > 0)
    {
      role[i] = fallback[i] = cover[i] >= kBig3D ? kRolePlane : kRoleSprite;
      continue;
    }

    // Inside a HUD box or a sprite drawn before it (text in its box, eyes on a portrait): the same role (a
    // sprite's only if the piece isn't HUD by itself: text on a window that looked like a sprite).
    Role holder = kRoleNone;
    for (size_t j = lead; j < i && own > 0; j++)
    {
      if ((role[j] == kRoleHud && holds[j]) || role[j] == kRoleSprite)
      {
        // A HUD box holds its frame too, which sits just outside it.
        Rect hold = s.frame[order[j]].rect;
        if (holds[j])
          hold = {hold.x0 - kFrameSlack, hold.y0 - kFrameSlack, hold.x1 + kFrameSlack, hold.y1 + kFrameSlack};
        if (Area(Intersect(f.rect, hold)) * 1000 >= kBoxInside * own && Area(hold) > own)
        {
          holder = role[j];
        }
      }
    }
    if (holder == kRoleHud && f.perspective == 0)
    {
      role[i] = holder;
      continue;
    }

    // A piece of a plane or picture in tiles (found above): that, not HUD.
    if (in_run[i])
    {
      role[i] = fallback[i] = run_role[i];
      continue;
    }

    // HUD boxes: untextured (a textured window is found through the text it holds, below), at an edge, holding
    // still. A textured picture drawn semi-transparent at an edge is scenery, not a box.
    if (edge(i, true) && cover[i] <= kHudBoxCover && !f.textured && !(s.swirl && f.semi_draws == f.draws) &&
        f.perspective == 0 && (grp.still_frames >= kBoxStill || grp.age < static_cast<uint32_t>(kBoxStill)))
    {
      role[i] = kRoleHud;
      holds[i] = true;
      continue;
    }

    // HUD pieces: at an edge, around a while, holding still and never seen walking about (a character standing
    // still at the bottom is not a HUD), a row of things (glyphs, digits, icons: a lone sprite isn't, nor a
    // shadow), drawn in small bits (still scenery at an edge,
    // rocks in front, is drawn in bigger ones) and not a wide tiled strip (the ground).
    const bool wide_strip = tiled && int64_t{f.rect.x1 - f.rect.x0} * 1000 >= kWide * W; // a line of text isn't
    if (f.perspective == 0 && !wide_strip && f.max_draw_area * 1000 <= kHudPieceDraw * A && edge(i, false) && grp.age >= static_cast<uint32_t>(kHudAge) &&
        grp.motion < kHudMotion && !grp.moved && f.draws >= 2 && f.semi_draws < f.draws)
    {
      role[i] = kRoleHud;
      continue;
    }

    // Not HUD itself but on a sprite (eyes on a portrait): a part of that sprite.
    role[i] = (holder == kRoleSprite && f.perspective == 0) ? kRoleSprite : fallback[i];
  }

  // A window the HUD's text sits in is HUD too, whatever it is drawn with (Valkyrie Profile's windows are opaque
  // textured frames): held to an edge, not too big, drawn before HUD pieces it holds.
  for (size_t i = lead; i < order.size(); i++)
  {
    if (role[i] != kRoleHud)
      continue;
    const Rect& r = s.frame[order[i]].rect;
    const int64_t own = Area(r);
    for (size_t j = lead; j < i && own > 0; j++)
    {
      const Rect& b = s.frame[order[j]].rect;
      const FrameGroup& fj = s.frame[order[j]];
      if (role[j] != kRoleHud && !in_run[j] && fj.perspective == 0 && fj.draws <= kWindowDraws &&
          fj.tile_draws < fj.draws && cover[j] <= kHudBoxCover && edge(j, true) &&
          Area(b) > own && Area(Intersect(r, b)) * 1000 >= kBoxInside * own)
      {
        role[j] = kRoleHud;
        holds[j] = true;
      }
    }
  }

  // A small piece that has stood still all along and touches the HUD is a piece of it, if it is at an edge (the
  // medallion at the end of Castlevania's health bar) or drawn after the HUD (the icons between Tokimeki Memorial's
  // boxes). What touches such a piece is too, and so on.
  size_t first_hud = lead;
  while (first_hud < order.size() && role[first_hud] != kRoleHud)
    first_hud++;
  for (bool more = first_hud < order.size(); more;)
  {
    more = false;
    for (size_t i = lead; i < order.size(); i++)
    {
      const FrameGroup& f = s.frame[order[i]];
      const Group& grp = s.groups[order[i]];
      if (role[i] != kRoleSprite || in_run[i] || f.perspective > 0 || cover[i] > kLoneHudPiece ||
          !(i > first_hud || (!f.semi && edge(i, false))) || grp.age < static_cast<uint32_t>(kHudAge) ||
          grp.still_frames < kHudAge || grp.moved)
      {
        continue;
      }
      for (size_t j = lead; j < order.size(); j++)
      {
        if (role[j] == kRoleHud && s.groups[order[j]].age >= static_cast<uint32_t>(kHudAge) &&
            Area(Intersect(f.rect, Grow(s.frame[order[j]].rect, 1))) > 0)
        {
          role[i] = kRoleHud;
          more = true;
          break;
        }
      }
    }
  }

  // The HUD is what the game draws last, over the whole scene: a HUD candidate with an opaque piece of the middle
  // of the scene drawn after it (a character standing still, then the tree in front of her) is the scene after
  // all. Semi-transparent effects over the scene (glows, light rays) and pieces held to an edge (a portrait in
  // the corner, rocks in front at the bottom) may come after the HUD.
  {
    bool scene_after = false;
    for (size_t i = order.size(); i-- > lead;)
    {
      if (s.groups[order[i]].panel)
        continue;
      if (role[i] == kRoleHud)
      {
        if (scene_after)
          role[i] = fallback[i];
        continue;
      }
      const FrameGroup& f = s.frame[order[i]];
      if ((f.semi_draws < f.draws && !edge(i, true) && covered[i] >= kScenePiece) || covered[i] > kHudBoxCover)
        scene_after = true;
    }
  }

  // A settled piece of a picture (big pieces or tiles) keeps being a plane or a sprite, whichever it has been:
  // which of its tiles are on the screen changes as the camera pans, and with it whether its run covers enough
  // to count as a plane. Its texture decides what it is, not where it is.
  for (size_t i = lead; i < order.size(); i++)
  {
    const Group& grp = s.groups[order[i]];
    if ((role[i] != kRolePlane && role[i] != kRoleSprite) ||
        (!plane_piece(i) && s.frame[order[i]].perspective == 0) || !grp.has_layer ||
        grp.age <= static_cast<uint32_t>(kSettleFrames) || grp.layer == kBackdrop || grp.layer == kHud)
    {
      continue;
    }
    role[i] = (grp.layer % 2) ? kRolePlane : kRoleSprite;
  }
  // The pieces of one run are one thing: a plane if it covers enough to be one and isn't mostly pieces that have been
  // sprites, or if most of it has been a plane.
  for (size_t i = lead; i < order.size();)
  {
    size_t j = i;
    int64_t sum = 0, plane = 0, sprite = 0;
    for (; j < order.size() && in_run[i] && in_run[j] && unit[j] == unit[i]; j++)
    {
      const Group& grp = s.groups[order[j]];
      sum += covered[j];
      if (grp.has_layer && grp.age > static_cast<uint32_t>(kSettleFrames) && grp.layer != kBackdrop && grp.layer != kHud)
        (grp.layer % 2 ? plane : sprite) += covered[j];
    }
    if (j == i)
    {
      i++;
      continue;
    }
    const bool is_plane = plane > sprite || (run_role[i] == kRolePlane && (plane * 3 >= sprite || sum >= kSurelyPlane));
    for (; i < j; i++)
      if (role[i] == kRolePlane || role[i] == kRoleSprite)
        role[i] = is_plane ? kRolePlane : kRoleSprite;
  }
  const std::vector<size_t> run = unit; // the pieces of one picture, plane or sprite
  for (size_t i = 0; i < order.size(); i++)
    if (role[i] == kRoleSprite)
      unit[i] = i; // out of any plane unit
  for (size_t i = 0; i < order.size(); i++)
    if (role[i] == kRolePlane && role[unit[i]] != kRolePlane)
      unit[i] = i; // its run's first group isn't a plane any more: a plane of its own

  // A long strip of tiles (a floor), too low for a plane of its own, with the picture in tiles drawn right
  // after it sitting on it edge to edge: one picture. On its own it stood on the plane behind that wall.
  for (size_t u = 0; u < order.size(); u++)
  {
    const auto tiles = [&](size_t i) {
      const FrameGroup& f = s.frame[order[i]];
      return plane_piece(i) && f.textured && !f.kept && f.tile_draws == f.draws;
    };
    const auto low = [&](size_t i) {
      return role[i] == kRoleSprite || (role[i] == kRolePlane && s.groups[order[i]].floor);
    };
    if (!low(u) || unit[u] != u || !tiles(u))
      continue;
    Rect strip = s.frame[order[u]].rect;
    size_t next = u + 1;
    for (; next < order.size() && low(next) && tiles(next); next++)
      strip = Union(strip, s.frame[order[next]].rect);
    if (next == order.size() || role[next] != kRolePlane || !tiles(next) ||
        Area(strip) * 1000 < kPictureCover * A || strip.x1 - strip.x0 < 2 * (strip.y1 - strip.y0))
      continue;
    Rect wall{};
    const size_t v = unit[next];
    for (size_t i = next; i < order.size(); i++)
      if (unit[i] == v)
        wall = Area(wall) ? Union(wall, s.frame[order[i]].rect) : s.frame[order[i]].rect;
    if (Area(Intersect(strip, wall)) * 50 > Area(strip) || Area(Intersect(Grow(strip, 1), wall)) == 0)
      continue;
    for (size_t i = u; i < next; i++)
    {
      role[i] = kRolePlane;
      s.groups[order[i]].floor = true;
    }
    for (size_t i = u; i < order.size(); i++)
      if (i < next || unit[i] == v)
        unit[i] = u;
  }

  // Two planes in tiles that a character stood between stay two when he is gone or drawn after both for a while: far to
  // near in draw order, their settled pieces have two tiers. (Mixed ones are one picture: the tier most of it has.)
  for (size_t u = 0; u < order.size(); u++)
  {
    if (role[u] != kRolePlane || unit[u] != u)
      continue;
    const auto settled_tier = [&](size_t i) {
      const Group& grp = s.groups[order[i]];
      return (grp.has_layer && grp.age > static_cast<uint32_t>(kSettleFrames) && grp.layer % 2 && grp.layer != kHud) ?
               (grp.layer - 1) / 2 :
               -1;
    };
    int last_tier = -1;
    bool rising = true;
    size_t end = u;
    for (size_t i = u; i < order.size() && unit[i] == u; i++)
    {
      const int t = settled_tier(i);
      rising &= t < 0 || t >= last_tier;
      last_tier = std::max(last_tier, t);
      end = i + 1;
    }
    if (!rising)
      continue;
    last_tier = -1;
    for (size_t i = u, head = u; i < end; i++)
    {
      const int t = settled_tier(i);
      if (t > last_tier && last_tier >= 0)
        head = i;
      last_tier = std::max(last_tier, t);
      unit[i] = head;
    }
  }

  // A glow over a plane (lightning, an aura: many see-through pieces without a texture) is on it like a sprite, no
  // plane of its own that moves what is drawn after it.
  {
    const auto glow = [&](size_t i) {
      const FrameGroup& f = s.frame[order[i]];
      Group& grp = s.groups[order[i]];
      grp.glow |= f.draws > kWindowDraws;
      return grp.glow && !f.textured && f.perspective == 0 && f.semi_draws == f.draws;
    };
    bool others = false;
    for (size_t i = 0; i < order.size() && !others; i++)
      others = role[i] == kRolePlane && !glow(i);
    for (size_t i = 0; i < order.size() && others; i++)
      if (role[i] == kRolePlane && glow(i))
        role[i] = kRoleSprite;
  }

  // Plane tiers: far to near, a plane in tiles as one. By depth if any plane has one, else by scroll speed if
  // every plane has one and they differ, else by draw order (the order list already is).
  std::vector<size_t> planes; // one entry per plane (its first group)
  for (size_t i = 0; i < order.size(); i++)
    if (role[i] == kRolePlane && unit[i] == i)
      planes.push_back(i);
  const auto unit_z = [&](size_t u) {
    int64_t sum = 0, count = 0;
    for (size_t i = u; i < order.size() && unit[i] == u; i++)
    {
      sum += s.frame[order[i]].z_sum;
      count += s.frame[order[i]].z_count;
    }
    return count ? sum / count : int64_t{-1};
  };
  const auto unit_speed = [&](size_t u) {
    int64_t sum = 0, count = 0;
    for (size_t i = u; i < order.size() && unit[i] == u; i++)
    {
      sum += s.frame[order[i]].scroll_sum;
      count += s.frame[order[i]].scroll_count;
    }
    return count ? sum * 16 / count : int64_t{-1};
  };
  bool any_z = false, all_scroll = !planes.empty();
  for (size_t u : planes)
  {
    any_z |= unit_z(u) >= 0;
    all_scroll &= unit_speed(u) >= 0;
  }
  std::vector<size_t> sorted = planes;
  if (any_z)
  {
    const auto z = [&](size_t u) {
      const int64_t v = unit_z(u);
      return v >= 0 ? v : int64_t{4096};
    };
    std::stable_sort(sorted.begin(), sorted.end(), [&](size_t a, size_t b) { return z(a) > z(b); });
  }
  else if (all_scroll)
  {
    bool differ = false;
    for (size_t u : sorted)
      differ |= unit_speed(u) != unit_speed(sorted.front());
    if (differ)
      std::stable_sort(sorted.begin(), sorted.end(),
                       [&](size_t a, size_t b) { return unit_speed(a) < unit_speed(b); });
  }
  // A plane keeps the tier it has if it can (planes coming and going while the camera pans would otherwise move every
  // other one); a new one gets the tier its place among this frame's planes gives.
  const auto committed_tier = [&](size_t i, bool sprite) {
    const Group& grp = s.groups[order[i]];
    if (!grp.has_layer || grp.layer == kBackdrop || grp.layer == kHud)
      return -1;
    const bool is_sprite = (grp.layer % 2) == 0;
    return is_sprite == sprite ? (grp.layer - 1) / 2 : -1;
  };
  const size_t n = order.size();
  const std::vector<uint16_t> under = buffer ? s.Overlaps(*buffer) : std::vector<uint16_t>(); // n x n, in cells
  // Something that walks about, over plane `p` and under plane `u`.
  const auto drawn_over_actor = [&](size_t p, size_t u) {
    if (under.empty())
      return false;
    for (size_t a = p + 1; a < u; a++)
    {
      const FrameGroup& f = s.frame[order[a]];
      // It has walked about, or the scene scrolls past it.
      const Group& grp = s.groups[order[a]];
      const bool walks = grp.moved || Abs(grp.motion - s.groups[order[u]].motion) >= kApartMotion;
      if (role[a] != kRoleSprite || in_run[a] || !walks || f.kept || f.perspective > 0 ||
          f.semi_draws == f.draws || covered[a] > kActorCover)
        continue;
      bool on = false, below = false;
      for (size_t i = p; i < a && !on; i++)
        on = unit[i] == p && under[a * n + i] > 0;
      for (size_t i = u; i < n && !below; i++)
        below = unit[i] == u && under[i * n + a] > 0;
      if (on && below)
        return true;
    }
    return false;
  };
  std::vector<int> tier(order.size(), 0);
  // A curtain (a wipe or fade in flat black over all of it) takes no plane's place: it is in front, and soon gone.
  int64_t P = static_cast<int64_t>(sorted.size());
  while (P > 1 && !s.frame[order[sorted[static_cast<size_t>(P - 1)]]].textured &&
         s.frame[order[sorted[static_cast<size_t>(P - 1)]]].perspective == 0 &&
         cover[sorted[static_cast<size_t>(P - 1)]] >= kBackdropCover)
  {
    P--;
  }
  // Never nearer than the next one, and as little moved as can be: a small plane that comes into the picture gives way
  // to the big ones that were there. One still settling in goes where it belongs among this frame's: in a scene's first
  // frames wall and ground were one plane, for good, until the character stood between them.
  const size_t count = sorted.size();
  std::vector<std::array<int64_t, 3>> cost(count);
  std::vector<std::array<uint8_t, 3>> from(count);
  size_t big = n; // the last big plane before this one
  for (size_t k = 0; k < count; k++)
  {
    const size_t u = sorted[k];
    const int64_t at = static_cast<int64_t>(k);
    const bool curtain = at >= P;
    const int64_t want = curtain ? 2 : (P == 1) ? 1 : (at * 2 + (P - 1) / 2) / (P - 1);
    int64_t settled[3] = {}, area = 1;
    for (size_t i = 0; i < n; i++)
    {
      if (unit[i] != u)
        continue;
      area += covered[i];
      const int c = committed_tier(i, false);
      if (c >= 0 && s.groups[order[i]].age > static_cast<uint32_t>(kSettleFrames))
        settled[c] += curtain ? 1 : covered[i] + 1;
    }
    if (curtain)
      area = 1;
    const bool any = settled[0] + settled[1] + settled[2] > 0;
    // A character walks between the two (the wall he passes, the ground in front of his feet): not at one depth.
    // Pictures only: a window closing over him isn't a place in the scene.
    const bool scene = area > kApartCover && s.frame[order[u]].textured;
    const bool apart = big < n && scene && drawn_over_actor(big, u);
    if (scene)
      big = u;
    for (int t = 0; t < 3; t++)
    {
      int64_t own = any ? 0 : area * Abs(t - static_cast<int>(want));
      for (int c = 0; c < 3; c++)
        own += settled[c] * kSettledWeight * Abs(t - c);
      int64_t best = 0;
      uint8_t best_from = 0;
      for (int b = 0; k > 0 && b <= t; b++)
      {
        const int64_t with = cost[k - 1][static_cast<size_t>(b)] + ((apart && b == t) ? kTogetherCost : 0);
        if (b == 0 || with <= best)
        {
          best = with;
          best_from = static_cast<uint8_t>(b);
        }
      }
      cost[k][static_cast<size_t>(t)] = best + own;
      from[k][static_cast<size_t>(t)] = best_from;
    }
  }
  if (count > 0)
  {
    size_t t = 0;
    for (size_t c = 1; c < 3; c++)
      if (cost[count - 1][c] < cost[count - 1][t])
        t = c;
    for (size_t k = count; k-- > 0; t = from[k][t])
      tier[sorted[k]] = static_cast<int>(t);
  }
  for (size_t i = 0; i < order.size(); i++)
    tier[i] = tier[unit[i]];

  // Each group's layer. A sprite stands on the last plane drawn before it, or keeps the plane it stood on if one
  // of that tier was drawn before it this frame too.
  std::vector<uint8_t> least(n, 0);
  // The layer that what `u`'s run (a picture in pieces, or one group) is drawn on asks for: at least as near as what
  // is under a good part of it, and it stays there while some of that is.
  const auto under_layer = [&](size_t u) {
    uint8_t need = 0;
    for (size_t j = 0; j < u; j++)
    {
      const Group& below = s.groups[order[j]];
      if (!below.has_layer || below.layer == kHud || below.layer == kBackdrop || role[j] == kRoleHud)
        continue;
      // A sprite on a plane: the sprites' layer on it; on sprites: with them. A plane on a plane: no farther; on
      // sprites: the next plane.
      const bool sprite = role[u] == kRoleSprite;
      const uint8_t on = std::min<uint8_t>(
        static_cast<uint8_t>(below.layer + ((below.layer % 2 != 0) == sprite ? 1 : 0)), kNearSprites);
      if (on <= need)
        continue;
      int own = 0, both = 0;
      bool stays = false;
      for (size_t i = u; i < n && run[i] == u; i++)
      {
        const Group& grp = s.groups[order[i]];
        own += under[i * n + i];
        both += under[i * n + j];
        stays |= grp.has_layer && grp.layer != kHud && grp.layer >= on;
      }
      if (own > 0 && both * (stays ? 10 : 4) >= own)
        need = on;
    }
    return need;
  };
  int last_plane_tier = 0;
  uint32_t tiers_before = 0; // bit per tier of the planes drawn so far
  for (size_t i = 0; i < order.size(); i++)
  {
    uint8_t layer = kBackdrop;
    switch (role[i])
    {
      case kRoleBackdrop:
        layer = kBackdrop;
        break;
      case kRoleHud:
        layer = kHud;
        break;
      case kRolePlane:
        last_plane_tier = tier[i];
        tiers_before |= 1u << tier[i];
        layer = static_cast<uint8_t>(kFarPlane + 2 * tier[i]);
        break;
      case kRoleSprite:
      default:
      {
        const int old = committed_tier(i, true);
        const int t = (old >= 0 && (tiers_before & (1u << old))) ? old : last_plane_tier;
        layer = static_cast<uint8_t>(kFarSprites + 2 * t);
        break;
      }
    }
    // Nothing is behind what it is drawn over (it would be a hole in it).
    if ((role[i] == kRolePlane || role[i] == kRoleSprite) && run[i] == i && !under.empty())
      least[i] = under_layer(i);
    if ((role[i] == kRolePlane || role[i] == kRoleSprite) && least[run[i]] > layer)
    {
      layer = least[run[i]];
      if (role[i] == kRolePlane && layer % 2)
      {
        last_plane_tier = std::max(last_plane_tier, (layer - 1) / 2);
        tiers_before |= 1u << ((layer - 1) / 2);
      }
    }
    if (s.explain)
    {
      static constexpr const char* kRoles[] = {"none", "backdrop", "hud", "sprite", "plane"};
      const FrameGroup& f = s.frame[order[i]];
      const Group& grp = s.groups[order[i]];
      char line[300];
      std::snprintf(line, sizeof(line),
                    "g%u%s in %u key %llx first %lld draws %u cover %lld (%lld) rect %d,%d-%d,%d semi %d tex %d persp %u role %s tier %d "
                    "motion %d still %d age %u -> %u (now %u)\n",
                    order[i], f.kept ? " kept" : "", grp.panel, static_cast<unsigned long long>(grp.key & 0xffffffffu),
                    static_cast<long long>(f.first - s.order_base), f.draws, static_cast<long long>(cover[i]),
                    static_cast<long long>(covered[i]), f.rect.x0, f.rect.y0, f.rect.x1, f.rect.y1, f.semi ? 1 : 0,
                    f.textured ? 1 : 0, f.perspective, kRoles[role[i]], tier[i], grp.motion, grp.still_frames, grp.age,
                    layer, grp.has_layer ? grp.layer : 255u);
      s.explain_text += line;
    }
    if (const uint8_t box = s.groups[order[i]].panel; box && s.groups[box].has_layer)
    {
      Group& grp = s.groups[order[i]];
      grp.layer = grp.candidate = m_table[order[i]] = s.groups[box].layer;
      grp.candidate_frames = 0;
      grp.has_layer = true;
    }
    else
    {
      Commit(order[i], layer);
    }
  }

  // The boxes for the next frame.
  s.panels.clear();
  for (size_t i = lead; i < order.size(); i++)
  {
    const Group& grp = s.groups[order[i]];
    if (role[i] == kRoleHud && holds[i] && grp.layer == kHud && grp.panel == 0)
      s.panels.push_back({order[i], s.frame[order[i]].rect, s.frame_no - grp.last_seen >= 2, false});
  }

  // The next frame.
  for (uint8_t g : order)
  {
    s.groups[g].age++;
    s.last[g] = s.frame[g];
    s.frame[g].touched = s.frame[g].kept = false;
  }
  m_stats.frames++;
  m_stats.groups_live = static_cast<uint32_t>(order.size());
  order.clear();
  s.runs.clear();
  s.separators = 0;
  s.opaque_3d = false;
  s.swirl = s.glass >= kSwirlPieces;
  s.glass = 0;
  s.draws = 0;
  s.no_claim = 0;
  s.order_base += uint64_t{s.max_index} + 1;
  s.max_index = 0;
  s.frame_no++;
}

void Buckets::SetExplain(bool on)
{
  m->explain = on;
  m->explain_text.clear();
}

const char* Buckets::Explain() const
{
  return m->explain_text.c_str();
}

uint32_t Buckets::UsedLayers(uint32_t within_frames) const
{
  uint32_t used = 1u << kBackdrop; // untagged pixels
  for (int i = 1; i <= kMaxGroups; i++)
  {
    const Group& g = m->groups[i];
    if (g.in_use && g.has_layer && m->frame_no - g.last_seen <= within_frames)
      used |= 1u << g.layer;
  }
  return used;
}

} // namespace LayerBuckets
