// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// LayerBuckets (layer_buckets.h has the design).

#include "layer_buckets.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace LayerBuckets {

namespace {

// Thresholds, permille of the screen unless said otherwise.
constexpr int64_t kBackdropCover = 850;   // a backdrop covers this much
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
constexpr int kBoxStill = 3;              // frames a text box holds still
constexpr int64_t kBoxInside = 900;       // a piece is in a box when this much of it is
constexpr int kTiledDraws = 12;           // a tiled plane: this many draws...
constexpr int64_t kTiledDensity = 700;    // ...filling this much of their union...
constexpr int64_t kTiledWidth = 300;      // ...at least this wide
constexpr int64_t kPlaneCover = 450;      // a group over this much is a plane whatever it is
constexpr int64_t kSpriteMaxDraw = 450;   // a sprite's biggest single draw
constexpr int64_t kBigTile = 60;          // a draw this big is a piece of a picture (a plane cut in big tiles)
constexpr int64_t kBackdropOverlap = 1150; // tiles of a backdrop may add up to this much (they overlap a little)
constexpr int kAnchorSlack = 2;
constexpr int32_t kFrameSlack = 10;
constexpr int64_t kPictureCover = 40;     // tiles of one picture adding up to this much: a sprite in pieces       // a box's frame may stick out this far around it           // pixels a still piece may wobble
constexpr uint8_t kMaxRunOrdinal = 3;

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
  uint32_t last_seen = 0;   // frame number
  uint32_t age = 0;         // frames seen
  bool has_layer = false;
  uint8_t layer = kBackdrop;
  uint8_t candidate = kBackdrop;
  int candidate_frames = 0;
  Rect anchor_rect;                 // where it was when it last moved (slow movers add up)
  int64_t anchor_cx = 0, anchor_cy = 0; // area-weighted centre then, 1/16 pixel
  int still_frames = 0;             // frames in a row it held still
  int motion = 0;                   // motion score
  bool overlay = false;
  bool moved = false;               // it has walked about at some point: a character, never a HUD piece             // last frame: semi-transparent over most of the screen: no claim from now on
};

// A group's draws in this frame.
struct Buckets::FrameGroup
{
  bool touched = false;
  uint32_t first = 0, last = 0, draws = 0;
  Rect rect;                  // union, clipped to the screen
  int64_t area_sum = 0;
  int64_t cx_sum = 0, cy_sum = 0; // draw centres (1/2 pixel) times area
  int64_t max_draw_area = 0;
  uint32_t sprites = 0, perspective = 0;
  bool semi = false, textured = false;
  uint32_t semi_draws = 0;
  uint32_t tile_draws = 0;    // textured pieces 8, 16, 32 or 64 pixels a side: a plane drawn in tiles
  uint32_t fills_uploads = 0;
  uint32_t z_count = 0;
  int64_t z_sum = 0;          // 1/4096
  uint32_t scroll_count = 0;
  int64_t scroll_sum = 0;     // |dx| + |dy|
};

struct Buckets::Impl
{
  Group groups[256];
  FrameGroup frame[256];
  std::unordered_map<uint64_t, uint8_t> by_key;
  struct Run
  {
    uint8_t seen = 0;      // runs of this kind of draw so far this frame
    uint8_t ordinal = 0;   // the current one
    uint32_t sep = 0;      // `separators` at its last draw
  };
  std::unordered_map<uint64_t, Run> runs; // base key -> its runs this frame
  uint32_t separators = 0;                // draws so far this frame that end other kinds' runs
  uint32_t frame_no = 1;
  uint32_t draws = 0, no_claim = 0;
  uint32_t max_index = 0;
  int32_t w = 1, h = 1;
  std::vector<uint8_t> touched;
  bool explain = false;
  std::string explain_text;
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

  // The group: kind of draw, then which run of that kind this is in the frame.
  const uint8_t shape = (d.kind == Kind::Sprite)                                      ? 1 :
                        (d.kind == Kind::Line)                                        ? 2 :
                        (d.kind == Kind::Fill)                                        ? 3 :
                        (d.kind == Kind::Upload)                                      ? 4 :
                        (d.projection == Projection::Perspective)                     ? 5 :
                                                                                        0;
  const uint64_t base = Mix(d.texture_key ^ Mix((uint64_t{shape} << 1) | (d.semi_transparent ? 1u : 0u)));
  // A new run of this kind when something other than tiles was drawn since its last draw (the tileset again
  // after the sprites is another plane; tiles of one picture with their palettes mixed are one run each).
  const auto [run_it, fresh] = s.runs.try_emplace(base);
  Impl::Run& run = run_it->second;
  if (fresh || run.sep != s.separators)
  {
    run.ordinal = std::min<uint8_t>(run.seen, kMaxRunOrdinal);
    if (run.seen < 255)
      run.seen++;
  }
  const uint8_t ordinal = run.ordinal;
  if (!tile)
    s.separators++;
  run.sep = s.separators;
  const uint64_t key = Mix(base + 0x9e3779b97f4a7c15ull * (uint64_t{ordinal} + 1));

  uint8_t g;
  if (const auto it = s.by_key.find(key); it != s.by_key.end())
  {
    g = it->second;
  }
  else
  {
    // A free id, else the one seen longest ago (never one seen this frame).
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
      if (c.last_seen != s.frame_no && c.last_seen < oldest)
      {
        oldest = c.last_seen;
        g = static_cast<uint8_t>(i);
      }
    }
    if (g == 0)
    {
      s.no_claim++;
      return kNoClaim; // every id is in this frame: keep what's below
    }
    if (s.groups[g].in_use)
    {
      s.by_key.erase(s.groups[g].key);
      m_stats.evictions++;
    }
    s.groups[g] = Group{};
    s.groups[g].in_use = true;
    s.groups[g].key = key;
    s.by_key[key] = g;
    m_table[g] = kBackdrop;
  }

  Group& grp = s.groups[g];
  FrameGroup& f = s.frame[g];
  if (!f.touched)
  {
    f = FrameGroup{};
    f.touched = true;
    f.first = d.index;
    s.touched.push_back(g);
  }
  grp.last_seen = s.frame_no;
  f.last = d.index;
  f.draws++;
  f.rect = Union(f.rect, r);
  f.area_sum += area;
  f.cx_sum += int64_t{r.x0 + r.x1} * area;
  f.cy_sum += int64_t{r.y0 + r.y1} * area;
  f.max_draw_area = std::max(f.max_draw_area, area);
  f.sprites += (d.kind == Kind::Sprite) ? 1u : 0u;
  f.perspective += (d.projection == Projection::Perspective) ? 1u : 0u;
  f.semi |= d.semi_transparent;
  f.semi_draws += d.semi_transparent ? 1u : 0u;
  f.tile_draws += tile ? 1u : 0u;
  f.textured |= (d.texture_key != 0);
  f.fills_uploads += (d.kind == Kind::Fill || d.kind == Kind::Upload) ? 1u : 0u;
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
  return g;
}

void Buckets::Commit(uint8_t g, uint8_t proposed)
{
  Group& grp = m->groups[g];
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

void Buckets::EndFrame()
{
  Impl& s = *m;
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
    return;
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
    return f.perspective == 0 && (!f.semi || (f.textured && big)) &&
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
    bool tiles = false; // made up of tiles (else of whole-screen pieces)
    for (size_t i = 0; i < order.size(); i++)
    {
      const FrameGroup& f = s.frame[order[i]];
      if (!(cover[i] == 0 && !f.semi && f.perspective == 0) && !plane_piece(i))
        break;
      if (sum >= kBackdropCover)
      {
        // Made up already: only another whole-screen piece (the sky over the clear), or the last tiles of a
        // picture in tiles.
        if (covered[i] < kBackdropCover && (!tiles || sum + covered[i] > kBackdropOverlap))
          break;
      }
      else
      {
        tiles |= covered[i] < kBackdropCover;
      }
      sum += covered[i];
      if (sum >= kBackdropCover)
        lead = i + 1;
    }
    for (size_t i = 0; i < lead; i++)
      role[i] = kRoleBackdrop;
  }

  // Held to an edge: in the band along it and not reaching far in. `box`: a text box may be wide and still
  // reach kEdgeThick in; anything else that wide only kEdgeThickWide (a ground strip isn't a HUD). A piece in the
  // middle of the screen (a portrait, a menu cursor) is never HUD by itself.
  const auto edge = [&](size_t i, bool box) {
    const Rect& r = s.frame[order[i]].rect;
    const bool wide_x = int64_t{r.x1 - r.x0} * 1000 > kWide * W;
    const bool wide_y = int64_t{r.y1 - r.y0} * 1000 > kWide * H;
    const int64_t thick_y = (wide_x && !box) ? kEdgeThickWide : kEdgeThick;
    const int64_t thick_x = (wide_y && !box) ? kEdgeThickWide : kEdgeThick;
    const bool top = int64_t{r.y0} * 1000 <= kEdgeBand * H && int64_t{r.y1} * 1000 <= thick_y * H;
    const bool bottom = int64_t{r.y1} * 1000 >= (1000 - kEdgeBand) * H && int64_t{H - r.y0} * 1000 <= thick_y * H;
    const bool left = int64_t{r.x0} * 1000 <= kEdgeBand * W && int64_t{r.x1} * 1000 <= thick_x * W;
    const bool right = int64_t{r.x1} * 1000 >= (1000 - kEdgeBand) * W && int64_t{W - r.x0} * 1000 <= thick_x * W;
    return top || bottom || left || right;
  };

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
    size_t j = i;
    int64_t sum = 0;
    uint32_t last = 0;
    // Textured only: an untextured block after a picture is a box, not a piece of it.
    while (j < order.size() && plane_piece(j) && s.frame[order[j]].textured && together(i, j) &&
           (j == i || s.frame[order[j]].first < last || (big(j) && big(j - 1))))
    {
      last = std::max(last, s.frame[order[j]].last);
      sum += covered[j++];
    }
    // Enough of the screen: a plane. Less, but a solid picture in pieces (a portrait in 16x16 tiles, one group
    // per palette): a sprite, all of it.
    if (j - i >= 2 && (sum >= kPlaneCover || sum >= kPictureCover))
    {
      for (size_t k = i; k < j; k++)
      {
        in_run[k] = true;
        run_role[k] = (sum >= kPlaneCover) ? kRolePlane : kRoleSprite;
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

    // Sprite or plane. Tiled: many draws side by side making a strip across a good part of the screen.
    const int64_t union_area = std::max<int64_t>(own, 1);
    const bool tiled = (f.draws >= static_cast<uint32_t>(kTiledDraws) && f.area_sum * 1000 >= kTiledDensity * union_area &&
                        int64_t{f.rect.x1 - f.rect.x0} * 1000 >= kTiledWidth * W) ||
                       cover[i] > kPlaneCover;
    const bool sprite = f.textured && f.perspective == 0 && f.fills_uploads == 0 && !tiled &&
                        f.max_draw_area * 1000 <= kSpriteMaxDraw * A;
    fallback[i] = sprite ? kRoleSprite : kRolePlane;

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
    if (edge(i, true) && cover[i] <= kHudBoxCover && !f.textured &&
        f.perspective == 0 && grp.still_frames >= kBoxStill)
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

  // The HUD is what the game draws last, over the whole scene: a HUD candidate with an opaque piece of the middle
  // of the scene drawn after it (a character standing still, then the tree in front of her) is the scene after
  // all. Semi-transparent effects over the scene (glows, light rays) and pieces held to an edge (a portrait in
  // the corner, rocks in front at the bottom) may come after the HUD.
  {
    bool scene_after = false;
    for (size_t i = order.size(); i-- > lead;)
    {
      if (role[i] == kRoleHud)
      {
        if (scene_after)
          role[i] = fallback[i];
        continue;
      }
      const FrameGroup& f = s.frame[order[i]];
      if ((f.semi_draws < f.draws && !edge(i, true)) || cover[i] > kHudBoxCover)
        scene_after = true;
    }
  }

  // A settled piece of a picture (big pieces or tiles) keeps being a plane or a sprite, whichever it has been:
  // which of its tiles are on the screen changes as the camera pans, and with it whether its run covers enough
  // to count as a plane. Its texture decides what it is, not where it is.
  for (size_t i = lead; i < order.size(); i++)
  {
    const Group& grp = s.groups[order[i]];
    if ((role[i] != kRolePlane && role[i] != kRoleSprite) || !plane_piece(i) || !grp.has_layer ||
        grp.age <= static_cast<uint32_t>(kSettleFrames) || grp.layer == kBackdrop || grp.layer == kHud)
    {
      continue;
    }
    role[i] = (grp.layer % 2) ? kRolePlane : kRoleSprite;
    if (role[i] == kRoleSprite)
      unit[i] = i; // out of any plane unit
  }
  for (size_t i = 0; i < order.size(); i++)
    if (role[i] == kRolePlane && role[unit[i]] != kRolePlane)
      unit[i] = i; // its run's first group isn't a plane any more: a plane of its own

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
  // A plane keeps the tier it has (planes coming and going while the camera pans would otherwise move every
  // other one): far to near, a plane takes its old tier if that is no nearer than the planes before it allow
  // and no farther than the one before it, else the tier its place among this frame's planes gives.
  const auto committed_tier = [&](size_t i, bool sprite) {
    const Group& grp = s.groups[order[i]];
    if (!grp.has_layer || grp.layer == kBackdrop || grp.layer == kHud)
      return -1;
    const bool is_sprite = (grp.layer % 2) == 0;
    return is_sprite == sprite ? (grp.layer - 1) / 2 : -1;
  };
  std::vector<int> tier(order.size(), 0);
  const int64_t P = static_cast<int64_t>(sorted.size());
  int prev = 0;
  for (int64_t k = 0; k < P; k++)
  {
    const size_t u = sorted[static_cast<size_t>(k)];
    const int want = (P == 1) ? 1 : static_cast<int>((k * 2 + (P - 1) / 2) / (P - 1));
    const int old = committed_tier(u, false);
    const int t = (old >= prev) ? old : std::max(prev, want);
    tier[u] = t;
    prev = t;
  }
  for (size_t i = 0; i < order.size(); i++)
    tier[i] = tier[unit[i]];

  // Each group's layer. A sprite stands on the last plane drawn before it, or keeps the plane it stood on if one
  // of that tier was drawn before it this frame too.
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
    if (s.explain)
    {
      static constexpr const char* kRoles[] = {"none", "backdrop", "hud", "sprite", "plane"};
      const FrameGroup& f = s.frame[order[i]];
      const Group& grp = s.groups[order[i]];
      char line[256];
      std::snprintf(line, sizeof(line),
                    "g%u key %llx first %u draws %u cover %lld rect %d,%d-%d,%d semi %d tex %d persp %u role %s tier %d "
                    "motion %d still %d age %u -> %u (now %u)\n",
                    order[i], static_cast<unsigned long long>(grp.key & 0xffffffffu), f.first, f.draws,
                    static_cast<long long>(cover[i]), f.rect.x0, f.rect.y0, f.rect.x1, f.rect.y1, f.semi ? 1 : 0,
                    f.textured ? 1 : 0, f.perspective, kRoles[role[i]], tier[i], grp.motion, grp.still_frames, grp.age,
                    layer, grp.has_layer ? grp.layer : 255u);
      s.explain_text += line;
    }
    Commit(order[i], layer);
  }

  // The next frame.
  for (uint8_t g : order)
  {
    s.groups[g].age++;
    s.frame[g].touched = false;
  }
  m_stats.frames++;
  m_stats.groups_live = static_cast<uint32_t>(order.size());
  order.clear();
  s.runs.clear();
  s.separators = 0;
  s.draws = 0;
  s.no_claim = 0;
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
