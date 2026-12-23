// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// What a game's picture is made of: the share of the screen that 3D polygons end up showing, and from that, over
// time, whether the game is a 3D game. A 2D game with 3D pieces (Castlevania: a turning sky, a gear) stays a 2D
// game: its picture is mostly 2D. A 3D game stays one through its menus, videos and title screens.
// Standalone, integers only (the same answer on x86_64 and aarch64).

#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>

namespace Picture3D {

/// The share of 3D in one frame: a coarse grid over the screen. 3D polygons fill their cells, opaque 2D drawn over
/// them takes them back.
class Share
{
public:
  void Begin(int32_t width, int32_t height)
  {
    m_w = std::max(width, 1);
    m_h = std::max(height, 1);
    std::fill(std::begin(m_cells), std::end(m_cells), int16_t{0});
    m_draws = 0;
  }

  /// A 3D triangle, screen pixels.
  void Add3D(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
  {
    m_draws++;
    const int32_t left = std::min({x0, x1, x2}), right = std::max({x0, x1, x2});
    const int32_t top = std::min({y0, y1, y2}), bottom = std::max({y0, y1, y2});
    if (right <= 0 || bottom <= 0 || left >= m_w || top >= m_h)
      return;
    const int64_t area2 = Cross(x0, y0, x1, y1, x2, y2);
    if (area2 == 0)
      return;
    const int cx0 = CellX(left), cx1 = CellX(right), cy0 = CellY(top), cy1 = CellY(bottom);
    if (cx1 - cx0 <= 1 && cy1 - cy0 <= 1)
    {
      // Small: its area, in the cell its middle is in.
      const int32_t mx = (x0 + x1 + x2) / 3, my = (y0 + y1 + y2) / 3;
      if (mx < 0 || my < 0 || mx >= m_w || my >= m_h)
        return;
      const int64_t full2 = std::max<int64_t>(2 * int64_t{m_w} * m_h / (kX * kY), 1);
      Add(CellX(mx), CellY(my), static_cast<int>(std::min<int64_t>((area2 < 0 ? -area2 : area2) * kFull / full2, kFull)));
      return;
    }
    // Four points a cell.
    for (int cy = cy0; cy <= cy1; cy++)
      for (int cx = cx0; cx <= cx1; cx++)
      {
        int in = 0;
        for (int s = 0; s < 4; s++)
        {
          const int32_t px = (cx * 4 + 1 + (s & 1) * 2) * m_w / (kX * 4), py = (cy * 4 + 1 + (s >> 1) * 2) * m_h / (kY * 4);
          const int64_t a = Cross(x0, y0, x1, y1, px, py), b = Cross(x1, y1, x2, y2, px, py),
                        c = Cross(x2, y2, x0, y0, px, py);
          in += ((a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0)) ? 1 : 0;
        }
        Add(cx, cy, in * kFull / 4);
      }
  }

  /// An opaque 2D piece over what is there.
  void Add2D(int32_t x0, int32_t y0, int32_t x1, int32_t y1)
  {
    m_draws++;
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, m_w);
    y1 = std::min(y1, m_h);
    if (x0 >= x1 || y0 >= y1)
      return;
    for (int cy = CellY(y0); cy <= CellY(y1 - 1); cy++)
      for (int cx = CellX(x0); cx <= CellX(x1 - 1); cx++)
      {
        const int32_t l = cx * m_w / kX, r = (cx + 1) * m_w / kX, t = cy * m_h / kY, b = (cy + 1) * m_h / kY;
        const int64_t own = std::max<int64_t>(int64_t{r - l} * (b - t), 1);
        const int64_t both = int64_t{std::max(std::min(x1, r) - std::max(x0, l), 0)} *
                             std::max(std::min(y1, b) - std::max(y0, t), 0);
        Add(cx, cy, -static_cast<int>(both * kFull / own));
      }
  }

  /// Draws since Begin.
  uint32_t Draws() const { return m_draws; }

  /// Permille of the screen that shows 3D.
  int Permille() const
  {
    int64_t sum = 0;
    for (const int16_t c : m_cells)
      sum += c;
    return static_cast<int>(sum * 1000 / (int64_t{kX} * kY * kFull));
  }

private:
  static constexpr int kX = 20, kY = 15, kFull = 4096;

  static int64_t Cross(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t cx, int64_t cy)
  {
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
  }
  int CellX(int32_t x) const { return static_cast<int>(std::clamp<int64_t>(int64_t{x} * kX / m_w, 0, kX - 1)); }
  int CellY(int32_t y) const { return static_cast<int>(std::clamp<int64_t>(int64_t{y} * kY / m_h, 0, kY - 1)); }
  void Add(int cx, int cy, int v)
  {
    int16_t& c = m_cells[cy * kX + cx];
    c = static_cast<int16_t>(std::clamp(c + v, 0, kFull));
  }

  int32_t m_w = 1, m_h = 1;
  uint32_t m_draws = 0;
  int16_t m_cells[kX * kY] = {};
};

/// Whether the game is 3D, from each frame's share.
class Rule
{
public:
  static constexpr int kMostly = 600;  // the picture is 3D (3D games: 620 to 1000 while they are played)
  static constexpr int kPartly = 350;  // a 2D game's 3D pieces: from here up it doesn't count as 2D either
  static constexpr int kInARow = 8 * 60; // this many v-blanks of kMostly make a 3D game. Castlevania's tunnel, the most
                                         // a 2D game was seen to have, gets to a third of it (kMostly 550: past it)
  static constexpr int kGap = 2;         // a frame under kMostly takes back this many (a cut, a menu)
  static constexpr int kInPieces = 20 * 60; // the same in pieces, for a game that cuts between short scenes (Gran
                                            // Turismo's races, pauses and replays): a frame under kMostly takes back
                                            // a quarter of one. Castlevania's tunnel gets to 8 s of these 20
  static constexpr uint32_t kFor3DGame = 60 * 60;    // this many in all since it is one: 3D for good. A game
                                                     // with 3D battles on 2D fields (Final Fantasy VII) gets there
  static constexpr uint32_t kSceneOver = 20 * 60 * 60; // before that: 2D again after this long in 2D (one battle of
                                                       // Final Fantasy VII is half a minute, then come its fields)

  void Reset() { *this = {}; }

  /// Once a v-blank with the last finished frame's share. `played`: the game draws its frames (a video, or a
  /// loading screen that stands still, says nothing). Returns whether the game is 3D.
  bool Add(int permille, bool played)
  {
    if (!played)
      return m_is_3d;
    if (permille >= kMostly)
    {
      m_flat = 0;
      m_points = std::min(m_points + 1, kInARow);
      m_pieces = std::min(m_pieces + 4, kInPieces * 4);
      if (m_is_3d)
        m_total++;
      else if (m_points >= kInARow || m_pieces >= kInPieces * 4)
      {
        m_is_3d = true;
        m_total += static_cast<uint32_t>(std::max(m_points, m_pieces / 4));
      }
      m_known |= m_total >= kFor3DGame;
      return m_is_3d;
    }
    m_points = std::max(m_points - kGap, 0);
    m_pieces = std::max(m_pieces - 1, 0);
    if (permille >= kPartly)
      return m_is_3d;
    m_flat++;
    if (m_is_3d && !m_known && m_flat >= kSceneOver)
    {
      m_is_3d = false;
      m_points = 0;
      m_pieces = 0;
    }
    return m_is_3d;
  }

  bool Is3D() const { return m_is_3d; }
  /// A 3D game for good: the frontend keeps it for the next time.
  bool Known() const { return m_known; }

private:
  bool m_is_3d = false;
  bool m_known = false;
  int m_points = 0;
  int m_pieces = 0;     // in quarters of a frame
  uint32_t m_flat = 0;  // frames in a row that weren't 3D
  uint32_t m_total = 0; // frames of kMostly as a 3D game
};

} // namespace Picture3D
