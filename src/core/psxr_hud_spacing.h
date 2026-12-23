// Copyright 2026 AzaharFrame contributors
// SPDX-FileCopyrightText: 2026 PSXR contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
//
// PSXR HUD Spacing in Immersive (psxr_ps1_hud_spacing_x, _y): Azahar VR's (src/video_core/vr_hud_spacing.h: the range,
// ScaleForSpacing, the 2D of a picture scaled about its middle; the ease back to 1 while the game shows a screen of
// its own is frame_xr/immersive_layout.h's MenuExact, 250 ms). A piece's vertices are scaled, so it gets smaller with
// its distance from the middle, and pieces that touch still touch.
//
// Azahar decides vertex by vertex: a 2D vertex on or past an edge of the view stays. On a PS1 that isn't enough:
// - A box is many draws (corners, sides, letters), and one with a corner on the edge would be torn. So a piece moves or
//   stays whole (as Azahar's kiu_hud.h), and so do the pieces that touch it, up to a border or a full-screen picture:
//   a group that reaches from one edge to the opposite one stays.
// - 2D isn't only the HUD: a sky, a stage's painted parts and sprites in the world are 2D draws too. The PS1 has no
//   depth buffer, so the game draws back to front, and what is in front of the 3D is drawn after it. Some games draw
//   the HUD in one go in the middle of the 3D (Tekken 3, before its fighters): a run of upright pieces is one too.
// - A polygon the game worked out without the GTE's own numbers looks 2D as well (Tekken 3's joints). Those lie
//   between the 3D ones and are seldom upright; a game that has them moves upright pieces only.
// Both need the whole frame, and draws come one at a time, so a piece goes by what the same piece was in the game's
// last frame (Pieces). A piece not seen before goes by where the 3D has got to.
//
// Pure, no GPU.

#pragma once

#include "common/types.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace PSXRHudSpacing {

/// Percent of the game's own distance from the middle (Azahar VR's range and default).
inline constexpr int kMinSpacing = 0;
inline constexpr int kMaxSpacing = 150;
inline constexpr int kDefaultSpacing = 100;
/// The scale 0 % gives: a dot, never nothing (a polygon of no size).
inline constexpr float kZeroScale = 0.01f;
/// Fewer 3D polygons than this in a frame: one of the game's own screens (a menu, a map).
inline constexpr unsigned kMenu3DDraws = 15;
/// The ease to and from the game's own screens.
inline constexpr float kMenuEaseSeconds = 0.25f;

/// Exactly 1 at 100, 0.9 at 90, kZeroScale at 0.
inline float ScaleForSpacing(int spacing)
{
  return std::max(static_cast<float>(std::clamp(spacing, kMinSpacing, kMaxSpacing)) / 100.0f, kZeroScale);
}

/// `menu_weight` 0 to 1: 1 while the game shows a screen of its own (no 3D), so its 2D stays as drawn.
inline float ScaleForFrame(int spacing, float menu_weight)
{
  const float s = ScaleForSpacing(spacing);
  return s + (1.0f - s) * std::clamp(menu_weight, 0.0f, 1.0f);
}

/// In native pixels from the picture's top left corner.
struct Rect
{
  float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;

  bool Touches(const Rect& o, float gap) const
  {
    return left <= o.right + gap && o.left <= right + gap && top <= o.bottom + gap && o.top <= bottom + gap;
  }
  void Add(const Rect& o)
  {
    left = std::min(left, o.left);
    top = std::min(top, o.top);
    right = std::max(right, o.right);
    bottom = std::max(bottom, o.bottom);
  }
  /// The largest move of a side.
  float Distance(const Rect& o) const
  {
    return std::max(std::max(std::abs(left - o.left), std::abs(right - o.right)),
                    std::max(std::abs(top - o.top), std::abs(bottom - o.bottom)));
  }
};

class Pieces
{
public:
  static constexpr size_t kMaxPieces = 1024; // a frame; the rest go by the fallback
  static constexpr float kEdge = 1.5f;       // this close to an edge is on it
  static constexpr float kGap = 0.5f;        // pieces this close touch
  static constexpr float kSame = 12.0f;      // a piece this near its place in the last frame is the same one
  static constexpr u32 kRun = 8;             // this many upright pieces in a row between 3D draws are a HUD
  static constexpr u32 kSlanted = 3;         // this many slanted ones between 3D draws are pieces of the 3D

  enum class What : u8
  {
    World, // behind some of the 3D: a sky, a sprite in the world
    Whole, // over it, and part of a border, a fade or a full-screen picture
    Moves, // the HUD
  };

  void Reset()
  {
    m_now.clear();
    m_last.clear();
    m_now_3d = m_last_3d = 0;
    m_slanted = m_slanted_run = 0;
    m_slanted_world = false;
    m_hint = 0;
  }

  /// A 3D draw.
  void Add3D()
  {
    m_now_3d++;
    m_slanted += m_slanted_run;
    m_slanted_run = 0;
  }

  /// A 2D draw, in the order the game draws. `key`: its texture, palette and kind. `upright`: a
  /// rectangle, no other shape.
  What Add(const Rect& r, u64 key, bool upright, float width, float height)
  {
    if (!upright && m_now_3d > 0)
      m_slanted_run++;
    if (!upright && m_slanted_world)
      return What::World;
    const What what = Ask(r, key, upright, width, height);
    if (m_now.size() < kMaxPieces)
      m_now.push_back({r, key, m_now_3d, upright, what});
    return what;
  }

  /// The game's frame is done (a picture `width` x `height`): what its pieces were, for the next one.
  void EndFrame(float width, float height)
  {
    m_last.swap(m_now);
    m_now.clear();
    m_last_3d = m_now_3d;
    m_now_3d = 0;
    m_slanted_world = m_slanted >= kSlanted;
    m_slanted = m_slanted_run = 0;
    m_hint = 0;
    Sort(width, height);
  }

  /// Where the game drew the last frame's HUD.
  template<typename F>
  void ForEachMoving(const F& f) const
  {
    for (const Piece& p : m_last)
      if (p.what == What::Moves)
        f(p.rect);
  }

  u32 Last3D() const { return m_last_3d; }

  struct Counts
  {
    u32 world = 0, whole = 0, moves = 0;
  };
  Counts Count() const
  {
    Counts c;
    for (const Piece& p : m_last)
      (p.what == What::World ? c.world : p.what == What::Whole ? c.whole : c.moves)++;
    return c;
  }

private:
  struct Piece
  {
    Rect rect;
    u64 key;
    u32 before; // 3D draws before it
    bool upright;
    What what;
  };

  static bool Across(const Rect& r, float width) { return r.left <= kEdge && r.right >= width - kEdge; }
  static bool UpDown(const Rect& r, float height) { return r.top <= kEdge && r.bottom >= height - kEdge; }

  What Ask(const Rect& r, u64 key, bool upright, float width, float height)
  {
    // The same piece in the last frame: the next one in its order as a rule.
    for (size_t i = m_hint; i < std::min(m_hint + 4, m_last.size()); i++)
    {
      const Piece& p = m_last[i];
      if (p.key == key && p.rect.Distance(r) <= 1.0f)
      {
        m_hint = i + 1;
        return p.what;
      }
    }
    const Piece* near = nullptr;
    float best = 0.0f;
    for (const Piece& p : m_last)
    {
      if (p.key != key)
        continue;
      const float d = p.rect.Distance(r);
      if (!near || d < best)
      {
        near = &p;
        best = d;
      }
    }
    if (near && best <= kSame)
    {
      m_hint = static_cast<size_t>(near - m_last.data()) + 1;
      return near->what;
    }
    // A new one: over the 3D as its likes were (or, with none, as far as the 3D has got), and whole with what it touches.
    // The one before it in the same run says as much.
    const bool in_run = upright && !m_now.empty() && m_now.back().before == m_now_3d && m_now.back().what != What::World;
    if (!in_run && (near ? near->what == What::World : m_now_3d < m_last_3d))
      return What::World;
    if (Across(r, width) || UpDown(r, height))
      return What::Whole;
    for (const Piece& p : m_last)
      if (p.what == What::Whole && !Covers(p.rect, width, height) && p.rect.Touches(r, kGap))
        return What::Whole;
    return What::Moves;
  }

  static bool Covers(const Rect& r, float width, float height) { return Across(r, width) && UpDown(r, height); }

  void Sort(float width, float height)
  {
    // Over the 3D: nothing 3D drawn after it, or a HUD's run in the middle of it.
    m_over.clear();
    for (u32 first = 0, next; first < static_cast<u32>(m_last.size()); first = next)
    {
      const u32 before = m_last[first].before;
      u32 upright = 0;
      for (next = first; next < static_cast<u32>(m_last.size()) && m_last[next].before == before; next++)
        upright += m_last[next].upright;
      const bool last = before >= m_last_3d, run = before > 0 && upright >= kRun;
      for (u32 i = first; i < next; i++)
      {
        Piece& p = m_last[i];
        p.what = What::World;
        if (p.upright ? (last || run) : (last && !m_slanted_world))
          m_over.push_back(i);
      }
    }

    // Fades and full-screen pictures of one piece or of strips (a PS1 texture page is 256 wide, so a picture is two or
    // more side by side) stay, and hold nothing back that is over them.
    m_strips.clear();
    for (const u32 i : m_over)
      if (Across(m_last[i].rect, width) || UpDown(m_last[i].rect, height))
        m_strips.push_back(i);
    Group(m_strips);
    for (size_t g = 0; g < m_bounds.size(); g++)
      if (Covers(m_bounds[g], width, height))
        for (size_t k = 0; k < m_strips.size(); k++)
          if (m_group[k] == g)
            m_last[m_strips[k]].what = What::Whole;
    std::erase_if(m_over, [this](u32 i) { return m_last[i].what == What::Whole; });

    // The rest in groups that touch: one from an edge to the opposite one stays (a border, a box as wide as the
    // picture with its letters, a picture made of tiles).
    Group(m_over);
    for (size_t k = 0; k < m_over.size(); k++)
    {
      const Rect& b = m_bounds[m_group[k]];
      m_last[m_over[k]].what = (Across(b, width) || UpDown(b, height)) ? What::Whole : What::Moves;
    }
  }

  /// `list`'s pieces in groups that touch: m_group[k] is list[k]'s, m_bounds[g] a group's bounds.
  void Group(const std::vector<u32>& list)
  {
    static constexpr u32 kNone = ~0u;
    m_group.assign(list.size(), kNone);
    m_bounds.clear();
    for (size_t first = 0; first < list.size(); first++)
    {
      if (m_group[first] != kNone)
        continue;
      const u32 g = static_cast<u32>(m_bounds.size());
      m_bounds.push_back(m_last[list[first]].rect);
      m_group[first] = g;
      m_stack.assign(1, static_cast<u32>(first));
      while (!m_stack.empty())
      {
        const Rect r = m_last[list[m_stack.back()]].rect;
        m_stack.pop_back();
        for (size_t k = first + 1; k < list.size(); k++)
        {
          if (m_group[k] != kNone || !m_last[list[k]].rect.Touches(r, kGap))
            continue;
          m_group[k] = g;
          m_bounds[g].Add(m_last[list[k]].rect);
          m_stack.push_back(static_cast<u32>(k));
        }
      }
    }
  }

  std::vector<Piece> m_now, m_last;
  std::vector<u32> m_over, m_strips, m_group, m_stack;
  std::vector<Rect> m_bounds;
  u32 m_now_3d = 0, m_last_3d = 0;
  u32 m_slanted = 0, m_slanted_run = 0; // this frame's between 3D draws, and since the last 3D draw
  bool m_slanted_world = false;
  size_t m_hint = 0; // where in m_last the next piece is likely to be
};

} // namespace PSXRHudSpacing
