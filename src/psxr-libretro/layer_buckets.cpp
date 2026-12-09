// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// LayerBuckets (layer_buckets.h has the design).

#include "layer_buckets.h"

#include <algorithm>
#ifdef LAYER_BUCKETS_DEBUG
#include <cstdio>
#endif
#include <cstring>
#include <unordered_map>
#include <vector>

namespace LayerBuckets {

namespace {

// Thresholds, permille of the screen unless said otherwise.
constexpr int64_t kBackdropCover = 850;   // a backdrop covers this much
constexpr int64_t kNoClaimCover = 600;    // a semi-transparent draw this big makes no claim
constexpr int64_t kLateRank = 500;        // HUD: starts in the last half of the frame's groups...
constexpr int64_t kLateDraw = 600;        // ...or the last 40% of its draws
constexpr int64_t kHudSmall = 300;        // HUD: covers at most this much...
constexpr int64_t kEdgeBand = 150;        // ...or sits within this share of an edge...
constexpr int64_t kEdgeThick = 400;       // ...and reaches at most this far in from it...
constexpr int64_t kEdgeThickWide = 200;   // ...or this far when it is wider than kWide (a ground strip isn't a HUD)
constexpr int64_t kWide = 600;
constexpr int64_t kHudBoxCover = 450;     // a text box is at most this big
constexpr int kHudAge = 20;               // frames a HUD piece has been around (not needed inside a HUD box)
constexpr int kMotionStep = 128;          // motion score: + this a frame it moves, times 7/8 every frame
constexpr int kHudMotion = 160;           // a HUD piece's motion score is below this
constexpr int kBoxStill = 3;              // frames a text box holds still
constexpr int64_t kBoxInside = 900;       // a piece is in a box when this much of it is
constexpr int kTiledDraws = 12;           // a tiled plane: this many draws...
constexpr int64_t kTiledDensity = 700;    // ...filling this much of their union...
constexpr int64_t kTiledWidth = 300;      // ...at least this wide
constexpr int64_t kPlaneCover = 450;      // a group over this much is a plane whatever it is
constexpr int64_t kSpriteMaxDraw = 450;   // a sprite's biggest single draw
constexpr int kAnchorSlack = 2;           // pixels a still piece may wobble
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
  std::unordered_map<uint64_t, uint8_t> runs; // base key -> runs seen this frame
  uint64_t last_base = 0;
  bool have_last_base = false;
  uint8_t last_ordinal = 0;
  uint32_t frame_no = 1;
  uint32_t draws = 0, no_claim = 0;
  uint32_t max_index = 0;
  int32_t w = 0, h = 0;
  std::vector<uint8_t> touched;
};

Buckets::Buckets() : m(std::make_unique<Impl>())
{
  Reset();
}

Buckets::~Buckets() = default;

void Buckets::Reset()
{
  *m = Impl{};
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
  uint8_t ordinal;
  if (s.have_last_base && base == s.last_base)
  {
    ordinal = s.last_ordinal;
  }
  else
  {
    uint8_t& seen = s.runs[base];
    ordinal = std::min<uint8_t>(seen, kMaxRunOrdinal);
    if (seen < 255)
      seen++;
    s.last_base = base;
    s.have_last_base = true;
    s.last_ordinal = ordinal;
  }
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
  if (s.touched.empty())
  {
    s.no_claim = 0;
    s.runs.clear();
    s.have_last_base = false;
    return;
  }

  const int64_t W = s.w, H = s.h, A = W * H;
  std::vector<uint8_t>& order = s.touched;
  std::sort(order.begin(), order.end(),
            [&s](uint8_t a, uint8_t b) { return s.frame[a].first < s.frame[b].first; });
  const int64_t n = static_cast<int64_t>(order.size());
  const int64_t span = std::max<int64_t>(int64_t{s.max_index}, 1);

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
    if (!still)
    {
      grp.anchor_rect = f.rect;
      grp.anchor_cx = cx;
      grp.anchor_cy = cy;
    }
  }

  // Backdrop: the leading groups that each cover nearly the whole screen (the clear, then the sky).
  size_t lead = 0;
  for (size_t i = 0; i < order.size(); i++)
  {
    const FrameGroup& f = s.frame[order[i]];
    if (cover[i] < kBackdropCover || f.semi || f.perspective > 0)
      break;
    role[i] = kRoleBackdrop;
    lead = i + 1;
  }

  const auto late = [&](size_t i) {
    const int64_t rank = static_cast<int64_t>(i) * 1000 / n;
    const int64_t at = int64_t{s.frame[order[i]].first} * 1000 / span;
    return i >= lead && (rank >= kLateRank || at >= kLateDraw);
  };
  // Small, or held to an edge: in the band along it and not reaching far in. `box`: a text box may be wide
  // and still reach kEdgeThick in; anything else that wide only kEdgeThickWide (a ground strip isn't a HUD).
  const auto small_or_edge = [&](size_t i, bool box) {
    const Rect& r = s.frame[order[i]].rect;
    if (cover[i] <= kHudSmall && (box || !(int64_t{r.x1 - r.x0} * 1000 > kWide * W)))
      return true;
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

  // The rest in draw order, so a piece can take the role of a box or sprite drawn before it that holds it.
  for (size_t i = lead; i < order.size(); i++)
  {
    const FrameGroup& f = s.frame[order[i]];
    const Group& grp = s.groups[order[i]];

    // Inside a HUD box or a sprite drawn before it (text in its box, eyes on a portrait): the same role.
    const int64_t own = Area(f.rect);
    Role holder = kRoleNone;
    for (size_t j = lead; j < i && own > 0; j++)
    {
      if ((role[j] == kRoleHud && cover[j] <= kHudBoxCover) || role[j] == kRoleSprite)
      {
        if (Area(Intersect(f.rect, s.frame[order[j]].rect)) * 1000 >= kBoxInside * own &&
            Area(s.frame[order[j]].rect) > own)
        {
          holder = role[j];
        }
      }
    }
    if (holder != kRoleNone && f.perspective == 0)
    {
      role[i] = holder;
      continue;
    }

    // HUD boxes: late, small or at an edge, semi-transparent or untextured, holding still.
    if (late(i) && small_or_edge(i, true) && cover[i] <= kHudBoxCover && (f.semi || !f.textured) &&
        f.perspective == 0 && grp.still_frames >= kBoxStill)
    {
      role[i] = kRoleHud;
      continue;
    }

    // HUD pieces: late, small or at an edge, around a while and holding still.
    if (late(i) && f.perspective == 0 && small_or_edge(i, false) && grp.age >= static_cast<uint32_t>(kHudAge) &&
        grp.motion < kHudMotion)
    {
      role[i] = kRoleHud;
      continue;
    }

    // Sprites and planes. Tiled: many draws side by side making a strip across a good part of the screen.
    const int64_t union_area = std::max<int64_t>(own, 1);
    const bool tiled = (f.draws >= static_cast<uint32_t>(kTiledDraws) && f.area_sum * 1000 >= kTiledDensity * union_area &&
                        int64_t{f.rect.x1 - f.rect.x0} * 1000 >= kTiledWidth * W) ||
                       cover[i] > kPlaneCover;
    const bool sprite = f.textured && f.perspective == 0 && f.fills_uploads == 0 && !tiled &&
                        f.max_draw_area * 1000 <= kSpriteMaxDraw * A;
    role[i] = sprite ? kRoleSprite : kRolePlane;
  }

  // Plane tiers: far to near. By depth if any plane has one, else by scroll speed if every plane has one
  // and they differ, else by draw order (the order list already is).
  std::vector<size_t> planes;
  for (size_t i = 0; i < order.size(); i++)
    if (role[i] == kRolePlane)
      planes.push_back(i);
  bool any_z = false, all_scroll = !planes.empty();
  for (size_t i : planes)
  {
    any_z |= s.frame[order[i]].z_count > 0;
    all_scroll &= s.frame[order[i]].scroll_count > 0;
  }
  std::vector<size_t> sorted = planes;
  if (any_z)
  {
    const auto z = [&](size_t i) {
      const FrameGroup& f = s.frame[order[i]];
      return f.z_count ? f.z_sum / f.z_count : int64_t{4096};
    };
    std::stable_sort(sorted.begin(), sorted.end(), [&](size_t a, size_t b) { return z(a) > z(b); });
  }
  else if (all_scroll)
  {
    const auto speed = [&](size_t i) {
      const FrameGroup& f = s.frame[order[i]];
      return f.scroll_sum * 16 / f.scroll_count;
    };
    bool differ = false;
    for (size_t i : sorted)
      differ |= speed(i) != speed(sorted.front());
    if (differ)
      std::stable_sort(sorted.begin(), sorted.end(), [&](size_t a, size_t b) { return speed(a) < speed(b); });
  }
  std::vector<int> tier(order.size(), 0);
  const int64_t P = static_cast<int64_t>(sorted.size());
  for (int64_t k = 0; k < P; k++)
    tier[sorted[static_cast<size_t>(k)]] = (P == 1) ? 1 : static_cast<int>((k * 2 + (P - 1) / 2) / (P - 1));

  // Each group's layer.
  int last_plane_tier = 0;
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
        layer = static_cast<uint8_t>(kFarPlane + 2 * tier[i]);
        break;
      case kRoleSprite:
      default:
        layer = static_cast<uint8_t>(kFarSprites + 2 * last_plane_tier);
        break;
    }
#ifdef LAYER_BUCKETS_DEBUG
    {
      const FrameGroup& f = s.frame[order[i]];
      const Group& grp = s.groups[order[i]];
      std::fprintf(stderr, "lb f%u g%u first %u draws %u cover %lld rect %d,%d-%d,%d role %d tier %d motion %d age %u -> %u\n",
                   s.frame_no, order[i], f.first, f.draws, static_cast<long long>(cover[i]), f.rect.x0, f.rect.y0,
                   f.rect.x1, f.rect.y1, role[i], tier[i], grp.motion, grp.age, layer);
    }
#endif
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
  s.have_last_base = false;
  s.draws = 0;
  s.no_claim = 0;
  s.max_index = 0;
  s.frame_no++;
}

uint32_t Buckets::UsedLayers() const
{
  uint32_t used = 1u << kBackdrop; // untagged pixels
  for (int i = 1; i <= kMaxGroups; i++)
    if (m->groups[i].in_use && m->groups[i].has_layer)
      used |= 1u << m->groups[i].layer;
  return used;
}

} // namespace LayerBuckets
