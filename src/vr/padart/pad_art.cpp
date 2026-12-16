// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// PSXR: copied from Boto VR Source/Core/VideoCommon/VR/FrameUI/PadArt.* (51cf92b46c): its painter
// and callouts; the label sets are assets/pads/pads.py's LABELS.
// PSXR: pads ported from assets/pads/pads.py (the DualShock and the PSP-1000, traced from photos).

#include "vr/padart/pad_art.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <string_view>
#include <utility>
#include <vector>

namespace PSXR::VR::UI
{
namespace
{
using namespace FrameXr::Menu;

constexpr float PI = std::numbers::pi_v<float>;

struct Point
{
  float x = 0.0f;
  float y = 0.0f;
};

constexpr Point operator+(Point a, Point b)
{
  return {a.x + b.x, a.y + b.y};
}

constexpr Point operator-(Point a, Point b)
{
  return {a.x - b.x, a.y - b.y};
}

constexpr Point operator*(Point a, float k)
{
  return {a.x * k, a.y * k};
}

float Length(Point a)
{
  return std::hypot(a.x, a.y);
}

Point Direction(float angle)
{
  return {std::cos(angle), std::sin(angle)};
}

using Contour = std::vector<Point>;
using Contours = std::vector<Contour>;

// Coverage of a shape, in canvas pixels.
struct Mask
{
  int x0 = 0;
  int y0 = 0;
  int w = 0;
  int h = 0;
  std::vector<float> a;

  float* Row(int y) { return a.data() + static_cast<size_t>(y) * static_cast<size_t>(w); }
  const float* Row(int y) const
  {
    return a.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
  }
};

// Adds an edge to the mask's signed area differences (summed along the rows later).
void AccumulateEdge(Mask* mask, Point p0, Point p1)
{
  if (p0.y == p1.y)
    return;
  float dir = 1.0f;
  if (p0.y > p1.y)
  {
    std::swap(p0, p1);
    dir = -1.0f;
  }
  const float dxdy = (p1.x - p0.x) / (p1.y - p0.y);
  float x = p0.x;
  if (p0.y < 0.0f)
    x -= p0.y * dxdy;
  const int first = std::max(0, static_cast<int>(p0.y));
  const int last = std::min(mask->h, static_cast<int>(std::ceil(p1.y)));
  const float limit = static_cast<float>(mask->w) - 2.0f;
  for (int y = first; y < last; ++y)
  {
    float* const row = mask->Row(y);
    const float fy = static_cast<float>(y);
    const float dy = std::min(fy + 1.0f, p1.y) - std::max(fy, p0.y);
    const float x_next = x + dxdy * dy;
    const float d = dy * dir;
    const float xa = std::clamp(std::min(x, x_next), 0.0f, limit);
    const float xb = std::clamp(std::max(x, x_next), 0.0f, limit);
    x = x_next;

    const float xa_floor = std::floor(xa);
    const float xb_ceil = std::ceil(xb);
    const int ia = static_cast<int>(xa_floor);
    const int ib = static_cast<int>(xb_ceil);
    if (ib <= ia + 1)
    {
      const float middle = 0.5f * (xa + xb) - xa_floor;
      row[ia] += d - d * middle;
      row[ia + 1] += d * middle;
      continue;
    }
    const float s = 1.0f / (xb - xa);
    const float fa = xa - xa_floor;
    const float a0 = 0.5f * s * (1.0f - fa) * (1.0f - fa);
    const float fb = xb - xb_ceil + 1.0f;
    const float am = 0.5f * s * fb * fb;
    row[ia] += d * a0;
    if (ib == ia + 2)
    {
      row[ia + 1] += d * (1.0f - a0 - am);
    }
    else
    {
      const float a1 = s * (1.5f - fa);
      row[ia + 1] += d * (a1 - a0);
      for (int i = ia + 2; i < ib - 1; ++i)
        row[i] += d * s;
      const float a2 = a1 + static_cast<float>(ib - ia - 3) * s;
      row[ib - 1] += d * (1.0f - a2 - am);
    }
    row[ib] += d * am;
  }
}

// Draws shapes given in a controller's own units (millimetres).
class Painter
{
public:
  // `scale` is dp per unit; `origin` (dp) is where (0, 0) goes. `canvas` may be null for layout.
  Painter(Kit* kit, Canvas* canvas, Point origin, float scale)
      : m_kit(kit), m_canvas(canvas), m_origin(origin), m_scale(scale)
  {
  }

  Point Dp(Point p) const { return m_origin + p * m_scale; }
  Point Px(Point p) const { return Dp(p) * m_kit->Px(); }
  float UnitPx() const { return m_scale * m_kit->Px(); }
  // A width in dp, in units.
  float FromDp(float dp) const { return dp / m_scale; }

  // An SVG-like path: absolute M, L, C. Mirrored, it is flipped across x = 0.
  Contours Path(std::string_view svg, bool mirror = false) const
  {
    Contours out;
    const char* s = svg.data();
    const char* const end = s + svg.size();
    char op = 0;
    Point at;
    const auto skip = [&] {
      while (s < end && *s == ' ')
        ++s;
    };
    const auto number = [&] {
      skip();
      const bool negative = s < end && *s == '-';
      if (negative)
        ++s;
      float value = 0.0f;
      float digit = 0.0f;  // below the point
      for (; s < end && ((*s >= '0' && *s <= '9') || *s == '.'); ++s)
      {
        if (*s == '.')
        {
          digit = 0.1f;
        }
        else if (digit > 0.0f)
        {
          value += static_cast<float>(*s - '0') * digit;
          digit *= 0.1f;
        }
        else
        {
          value = value * 10.0f + static_cast<float>(*s - '0');
        }
      }
      return negative ? -value : value;
    };
    const auto point = [&] {
      Point p;
      p.x = number();
      p.y = number();
      if (mirror)
        p.x = -p.x;
      return p;
    };
    for (skip(); s < end; skip())
    {
      if (*s >= 'A' && *s <= 'Z')
        op = *s++;
      if (op == 'M')
      {
        at = point();
        out.push_back({Px(at)});
      }
      else if (op == 'L')
      {
        at = point();
        out.back().push_back(Px(at));
      }
      else if (op == 'C')
      {
        const Point c0 = point();
        const Point c1 = point();
        const Point to = point();
        Cubic(&out.back(), at, c0, c1, to);
        at = to;
      }
      else
      {
        break;
      }
    }
    return out;
  }

  Contours Line(Point a, Point b) const { return {{Px(a), Px(b)}}; }

  Contours Arc(Point c, float radius, float from, float to) const
  {
    const int steps = std::max(
        8, static_cast<int>(std::fabs(to - from) * std::sqrt(radius * UnitPx()) * 1.6f));
    Contour out;
    for (int i = 0; i <= steps; ++i)
    {
      const float t = from + (to - from) * static_cast<float>(i) / static_cast<float>(steps);
      out.push_back(Px(c + Direction(t) * radius));
    }
    return {out};
  }

  Contours Circle(Point c, float r) const { return Arc(c, r, 0.0f, 2.0f * PI); }

  Contours RoundRect(float x0, float y0, float x1, float y1, float r) const
  {
    return Rounded({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, r);
  }

  // A polygon with rounded corners.
  Contours Rounded(const std::vector<Point>& corners, float radius) const
  {
    Contour out;
    const size_t n = corners.size();
    for (size_t i = 0; i < n; ++i)
    {
      const Point p = corners[i];
      const Point before = corners[(i + n - 1) % n] - p;
      const Point after = corners[(i + 1) % n] - p;
      const Point a = p + before * std::min(0.5f, radius / Length(before));
      const Point b = p + after * std::min(0.5f, radius / Length(after));
      out.push_back(Px(a));
      Cubic(&out, a, a + (p - a) * 0.56f, b + (p - b) * 0.56f, b);
    }
    return {out};
  }

  Mask Cover(const Contours& shape, float margin = 0.0f) const
  {
    float x0 = 1e9f;
    float y0 = 1e9f;
    float x1 = -1e9f;
    float y1 = -1e9f;
    for (const Contour& contour : shape)
    {
      for (const Point p : contour)
      {
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
      }
    }
    // A little around the canvas is kept, for blurs.
    constexpr float KEEP = 64.0f;
    const float right = static_cast<float>(m_canvas->w) + KEEP;
    const float bottom = static_cast<float>(m_canvas->h) + KEEP;
    x0 = std::clamp(std::floor(x0 - margin), -KEEP, right);
    y0 = std::clamp(std::floor(y0 - margin), -KEEP, bottom);
    x1 = std::clamp(std::ceil(x1 + margin) + 2.0f, x0 + 3.0f, right + 3.0f);
    y1 = std::clamp(std::ceil(y1 + margin) + 1.0f, y0 + 1.0f, bottom + 1.0f);
    Mask mask;
    mask.x0 = static_cast<int>(x0);
    mask.y0 = static_cast<int>(y0);
    mask.w = static_cast<int>(x1 - x0);
    mask.h = static_cast<int>(y1 - y0);
    mask.a.assign(static_cast<size_t>(mask.w) * static_cast<size_t>(mask.h), 0.0f);
    const Point offset{x0, y0};
    for (const Contour& contour : shape)
    {
      for (size_t i = 0; i < contour.size(); ++i)
        AccumulateEdge(&mask, contour[i] - offset, contour[(i + 1) % contour.size()] - offset);
    }
    for (int y = 0; y < mask.h; ++y)
    {
      float* const row = mask.Row(y);
      float sum = 0.0f;
      for (int x = 0; x < mask.w; ++x)
      {
        sum += row[x];
        row[x] = std::min(std::fabs(sum), 1.0f);
      }
    }
    return mask;
  }

  void Fill(const Contours& shape, uint32_t rgb, float opacity = 1.0f) const
  {
    Paint(Cover(shape), rgb, opacity);
  }

  // Lines `width` units wide, round ended. For smooth lines: sharp corners are not mitred.
  void Stroke(const Contours& lines, float width, uint32_t rgb, float opacity = 1.0f,
              bool closed = false) const
  {
    const float h = width * UnitPx() * 0.5f;
    Contours shape;
    for (const Contour& given : lines)
    {
      Contour line;
      for (const Point p : given)
      {
        if (line.empty() || Length(p - line.back()) > 0.01f)
          line.push_back(p);
      }
      if (closed && line.size() > 1 && Length(line.front() - line.back()) <= 0.01f)
        line.pop_back();
      const size_t n = line.size();
      if (n < 2)
        continue;
      Contour one_side;
      Contour other_side;
      for (size_t i = 0; i < n; ++i)
      {
        const Point before = closed ? line[(i + n - 1) % n] : line[i ? i - 1 : 0];
        const Point after = closed ? line[(i + 1) % n] : line[std::min(i + 1, n - 1)];
        const Point along = after - before;
        const Point side = Point{-along.y, along.x} * (h / std::max(Length(along), 1e-3f));
        one_side.push_back(line[i] + side);
        other_side.push_back(line[i] - side);
      }
      std::ranges::reverse(other_side);
      if (closed)
      {
        shape.push_back(std::move(one_side));
        shape.push_back(std::move(other_side));
        continue;
      }
      const auto cap = [&](Point from, Point centre) {
        const Point d = from - centre;
        const float angle = std::atan2(d.y, d.x);
        for (int k = 1; k < 8; ++k)
          one_side.push_back(centre + Direction(angle - PI * static_cast<float>(k) / 8.0f) * h);
      };
      cap(one_side.back(), line.back());
      one_side.insert(one_side.end(), other_side.begin(), other_side.end());
      cap(one_side.back(), line.front());
      shape.push_back(std::move(one_side));
    }
    Fill(shape, rgb, opacity);
  }

private:
  void Paint(const Mask& mask, uint32_t rgb, float opacity) const
  {
    const Color color = Rgb(rgb, opacity);
    for (int y = 0; y < mask.h; ++y)
    {
      const float* const row = mask.Row(y);
      for (int x = 0; x < mask.w; ++x)
      {
        const int cx = mask.x0 + x;
        const int cy = mask.y0 + y;
        if (row[x] > 0.002f && cx >= 0 && cy >= 0 && cx < m_canvas->w && cy < m_canvas->h)
          m_canvas->Blend(cx, cy, color, row[x]);
      }
    }
  }

  void Cubic(Contour* out, Point p0, Point p1, Point p2, Point p3) const
  {
    const float length = Length(p1 - p0) + Length(p2 - p1) + Length(p3 - p2);
    const int steps = std::clamp(static_cast<int>(std::sqrt(length * UnitPx()) * 1.4f) + 2, 4, 48);
    for (int i = 1; i <= steps; ++i)
    {
      const float t = static_cast<float>(i) / static_cast<float>(steps);
      const float u = 1.0f - t;
      out->push_back(Px(p0 * (u * u * u) + p1 * (3.0f * u * u * t) + p2 * (3.0f * u * t * t) +
                        p3 * (t * t * t)));
    }
  }

  Kit* m_kit;
  Canvas* m_canvas;
  Point m_origin;
  float m_scale;
};

// --- The drawings: outlines over a dark fill, as Boto VR's pads ---

constexpr uint32_t LINE = 0xE6E6EA;
constexpr uint32_t BODY = 0x1F2125;
constexpr uint32_t PART = 0x323238;
constexpr uint32_t GLASS = 0x0B0E12;  // the PSP's screen (Azahar VR's kGlass)
constexpr float OUTLINE_DP = 1.7f;
constexpr float DETAIL_DP = 1.1f;
constexpr float DETAIL_OPACITY = 0.75f;
constexpr float MARK_OPACITY = 0.6f;  // filled marks: the D-pad arrows, the PSP's speakers

// A shape in front of what is drawn so far.
void Solid(const Painter& p, const Contours& shape, uint32_t fill, float line_dp = OUTLINE_DP)
{
  p.Fill(shape, fill);
  p.Stroke(shape, p.FromDp(line_dp), LINE, 1.0f, true);
}

void Detail(const Painter& p, const Contours& lines, bool closed = false)
{
  p.Stroke(lines, p.FromDp(DETAIL_DP), LINE, DETAIL_OPACITY, closed);
}

// A sharp-cornered polygon's outline: each side on its own, so the corners keep their width.
void DetailSides(const Painter& p, const std::vector<Point>& corners)
{
  Contours sides;
  for (size_t i = 0; i < corners.size(); ++i)
    sides.push_back(p.Line(corners[i], corners[(i + 1) % corners.size()])[0]);
  Detail(p, sides);
}

// --- pads.py's tables: millimetres, (0, 0) the middle of the body's top edge, y down. The
// outlines are the left half, mirrored across x = 0: `pads.py --paths` prints them. ---

struct RoundBox
{
  float x0, y0, x1, y1, r;
};

// DualShock (DualShock, DualShock 2, DualShock 3: one body), from ref/owner-ds2-top.jpg.
constexpr Point DS_DPAD{-52.0f, 20.5f};  // the face buttons' centre mirrored
constexpr float DS_FACE_TILT = 1.077f;
constexpr float DS_DISC_R = 27.5f;  // the raised round pads under the D-pad and the face buttons
constexpr float DS_RECESS_HALF = 8.0f;  // the plus-shaped recess on each pad
constexpr float DS_RECESS_REACH = 21.9f;
constexpr float DS_RECESS_R = 1.2f;

// The grips and shoulders are not on the face plane: the photo's tilt is taken out of their y,
// about the D-pad and face line.
constexpr Point OffPlane(Point p)
{
  return {p.x, DS_DPAD.y + (p.y - DS_DPAD.y) / DS_FACE_TILT};
}

constexpr std::string_view DS_HALF =
    "M 0 0 L -33.67 0 C -34.57 -0.63 -37.16 -2.75 -39.09 -3.78 C -41.02 -4.81 -43.13 -5.62 "
    "-45.25 -6.16 C -47.37 -6.7 -49.62 -6.98 -51.81 -7 C -53.99 -7.01 -56.25 -6.76 -58.37 -6.25 "
    "C -60.5 -5.74 -62.62 -4.96 -64.57 -3.96 C -66.51 -2.96 -68.39 -1.69 -70.04 -0.25 C -71.69 "
    "1.18 -73.21 2.86 -74.47 4.65 C -75.73 6.43 -76.81 8.43 -77.6 10.47 C -78.4 12.5 -78.97 14.7 "
    "-79.26 16.86 C -79.55 19.03 -79.58 21.3 -79.34 23.47 C -79.1 25.64 -78.18 27.69 -77.84 "
    "29.91 C -77.5 32.12 -77.58 34.2 -77.3 36.75 C -77.02 39.3 -76.48 41.34 -76.15 45.2 C -75.83 "
    "49.05 -75.61 56.29 -75.35 59.87 C -75.09 63.44 -75.22 64.39 -74.6 66.65 C -73.98 68.91 "
    "-72.93 71.54 -71.65 73.42 C -70.37 75.31 -68.78 76.89 -66.9 77.97 C -65.02 79.06 -62.45 "
    "79.85 -60.35 79.92 C -58.25 80 -56.02 79.2 -54.3 78.44 C -52.57 77.68 -51.12 76.6 -50 75.37 "
    "C -48.88 74.15 -48.33 72.56 -47.6 71.1 C -46.88 69.65 -46.2 68.19 -45.65 66.65 C -45.1 "
    "65.1 -44.86 63.1 -44.3 61.82 C -43.74 60.53 -43.18 59.71 -42.3 58.94 C -41.42 58.17 -41.05 "
    "57.5 -39 57.18 C -36.95 56.85 -33.17 57.45 -30 57 C -26.83 56.55 -23.08 55.25 -20 54.5 C "
    "-16.92 53.75 -12.92 52.83 -11.5 52.5 L 0 52.5";
// L1 and L2 behind the body, as the front shows them: L1 the wide bump, L2 the lip on top.
const std::vector<Point> DS_L1{OffPlane({-65.3f, 3.0f}), OffPlane({-64.0f, -17.5f}),
                               OffPlane({-37.6f, -17.5f}), OffPlane({-35.6f, 3.0f})};
constexpr float DS_L1_R = 3.0f;
const std::vector<Point> DS_L2{OffPlane({-61.5f, -10.0f}), OffPlane({-60.2f, -19.5f}),
                               OffPlane({-40.3f, -19.5f}), OffPlane({-39.0f, -10.0f})};
constexpr float DS_L2_R = 1.8f;
constexpr Point DS_L1_DOT{-50.5f, -10.9f};
constexpr Point DS_L2_DOT{-50.5f, -15.7f};
// One D-pad button pointing up (its tip toward the middle), from the D-pad's centre; the others
// are it turned by 90, 180 and 270 degrees. The arrows are on the recess floor past each button.
const std::vector<Point> DS_DPAD_PAD{
    {-5.0f, -15.0f}, {5.0f, -15.0f}, {5.0f, -7.6f}, {0.0f, -4.0f}, {-5.0f, -7.6f}};
constexpr float DS_DPAD_PAD_R = 1.5f;
const std::vector<Point> DS_DPAD_ARROW{{0.0f, -19.8f}, {2.55f, -17.6f}, {-2.55f, -17.6f}};
constexpr Point DS_FACE{52.0f, 20.5f};
constexpr float DS_FACE_D = 14.2f;  // centre to each button
constexpr float DS_FACE_R = 6.1f;
constexpr Point DS_STICK_L{-26.3f, 47.15f};  // the right stick mirrored
constexpr float DS_STICK_COLLAR_R = 17.9f;   // the round collar the stick stands in
constexpr float DS_STICK_WELL_R = 14.3f;     // its opening
constexpr float DS_STICK_CAP_R = 12.5f;
constexpr float DS_STICK_DISH_R = 9.5f;  // the cap's concave top inside its rim
constexpr RoundBox DS_SELECT{-18.8f, 18.9f, -11.3f, 23.8f, 1.0f};
const std::vector<Point> DS_START{{11.4f, 18.5f}, {20.5f, 21.7f}, {11.4f, 24.5f}};
constexpr float DS_START_R = 1.0f;
constexpr Point DS_SELECT_DOT{-15.05f, 21.35f};
constexpr Point DS_START_DOT{14.5f, 21.5f};
constexpr RoundBox DS_ANALOG{-3.7f, 35.3f, 3.7f, 39.8f, 0.9f};  // PS1, PS2: Analog, its light below
constexpr Point DS_ANALOG_DOT{0.0f, 37.55f};
constexpr RoundBox DS_LED{-3.6f, 46.0f, 3.6f, 47.4f, 0.65f};
constexpr Point DS_HOME{0.0f, 32.95f};  // PS3: the round PS button
constexpr float DS_HOME_R = 4.6f;
constexpr Rect DS_BOUNDS{-81.0f, -18.5f, 81.0f, 96.0f};  // past the grips for the Under label
// Where lines bend, around what is beside them.
constexpr Point DS_SELECT_BEND{-28.0f, -4.0f};
constexpr Point DS_START_BEND{28.0f, -4.0f};
constexpr Point DS_SQUARE_BEND{59.1f, 27.6f};  // between Circle and Cross

// PSP-1000, from ref/owner-psp-1000-diagram.png.
constexpr std::string_view PSP_HALF =
    "M 0 0 L -54 0 C -54.25 0.17 -55 0.5 -55.5 1 C -56 1.5 -56.5 2.4 -57 3 C -57.5 3.6 -58 4.03 "
    "-58.5 4.6 C -59 5.17 -59.42 5.95 -60 6.4 C -60.58 6.85 -61 7.1 -62 7.3 C -63 7.5 -64.67 "
    "7.52 -66 7.6 C -67.33 7.68 -68.92 7.65 -70 7.8 C -71.08 7.95 -71.67 8.15 -72.5 8.5 C -73.33 "
    "8.85 -74.25 9.45 -75 9.9 C -75.75 10.35 -76.42 10.77 -77 11.2 C -77.58 11.63 -78 11.87 "
    "-78.5 12.5 C -79 13.13 -79.53 14.17 -80 15 C -80.47 15.83 -80.92 16.67 -81.3 17.5 C -81.68 "
    "18.33 -81.92 18.75 -82.3 20 C -82.68 21.25 -83.25 23.33 -83.6 25 C -83.95 26.67 -84.22 "
    "28.33 -84.4 30 C -84.58 31.67 -84.67 33.33 -84.7 35 C -84.73 36.67 -84.7 38.33 -84.6 40 C "
    "-84.5 41.67 -84.33 43.33 -84.1 45 C -83.87 46.67 -83.62 48.33 -83.2 50 C -82.78 51.67 "
    "-82.33 53.33 -81.6 55 C -80.87 56.67 -79.55 58.75 -78.8 60 C -78.05 61.25 -77.8 61.7 -77.1 "
    "62.5 C -76.4 63.3 -75.02 64.42 -74.6 64.8 C -74.17 64.88 -73.43 65.17 -72 65.3 C -70.57 "
    "65.43 -67.67 65.47 -66 65.6 C -64.33 65.73 -63 65.78 -62 66.1 C -61 66.42 -60.58 66.93 -60 "
    "67.5 C -59.42 68.07 -59 68.92 -58.5 69.5 C -58 70.08 -57.58 70.5 -57 71 C -56.42 71.5 "
    "-55.75 72.1 -55 72.5 C -54.25 72.9 -52.92 73.25 -52.5 73.4 L 0 73.4";
// L wraps the top corner, behind the body; R mirrored.
constexpr std::string_view PSP_L =
    "M -50 5 L -54.2 0.3 C -54.5 0.38 -55.37 0.62 -56 0.8 C -56.63 0.98 -57 1.25 -58 1.4 C -59 "
    "1.55 -60.67 1.57 -62 1.7 C -63.33 1.83 -64.92 1.95 -66 2.2 C -67.08 2.45 -67.75 2.73 -68.5 "
    "3.2 C -69.25 3.67 -69.83 4.27 -70.5 5 C -71.17 5.73 -71.83 6.72 -72.5 7.6 C -73.17 8.48 "
    "-74.17 9.85 -74.5 10.3 L -64 14 L -50 5";
constexpr Point PSP_L_DOT{-64.0f, 4.7f};
constexpr RoundBox PSP_BEZEL{-52.1f, 6.2f, 52.1f, 64.1f, 0.8f};    // the screen's glass
constexpr RoundBox PSP_SCREEN{-47.6f, 8.25f, 47.6f, 62.05f, 0.3f};  // the picture
// The speakers: centre x (and mirrored), y, width, height.
constexpr float PSP_SPEAKER_X = 57.9f;
constexpr float PSP_SPEAKER_Y = 63.8f;
constexpr float PSP_SPEAKER_W = 3.4f;
constexpr float PSP_SPEAKER_H = 1.0f;
// The dotted strip along the top edge: y and opacity by row.
constexpr std::pair<float, float> PSP_GRILLE_ROWS[] = {{1.8f, 0.5f}, {3.2f, 0.36f}, {4.65f, 0.24f}};
constexpr float PSP_GRILLE_X = 55.0f;
constexpr float PSP_GRILLE_PITCH = 1.43f;
constexpr float PSP_GRILLE_DOT_R = 0.3f;
constexpr Point PSP_DPAD{-68.1f, 34.0f};
constexpr float PSP_DPAD_RING_R = 9.3f;
const std::vector<Point> PSP_DPAD_PAD{
    {-3.9f, -10.25f}, {3.9f, -10.25f}, {3.9f, -5.2f}, {0.0f, -1.9f}, {-3.9f, -5.2f}};
constexpr float PSP_DPAD_PAD_R = 0.9f;
const std::vector<Point> PSP_DPAD_ARROW{{0.0f, -8.8f}, {1.3f, -7.4f}, {-1.3f, -7.4f}};  // outlined
constexpr Point PSP_NUB{-68.4f, 53.9f};
constexpr float PSP_NUB_R = 4.3f;
constexpr float PSP_NUB_TOP_R = 3.0f;  // the textured top inside the smooth rim
constexpr Point PSP_FACE{68.1f, 34.0f};
constexpr float PSP_FACE_RING_R = 8.6f;
constexpr float PSP_FACE_D = 8.2f;
constexpr float PSP_FACE_R = 3.3f;
// The row under the screen: Home, Select and Start are flat on top and round below; the volume,
// display and sound buttons are small rounded bars.
constexpr float PSP_LENS_Y0 = 67.1f;
constexpr float PSP_LENS_Y1 = 70.3f;
constexpr std::pair<float, float> PSP_HOME_LENS{-54.2f, -45.0f};
constexpr std::pair<float, float> PSP_SELECT_LENS{32.5f, 42.1f};
constexpr std::pair<float, float> PSP_START_LENS{44.1f, 53.4f};
constexpr float PSP_BAR_Y0 = 67.5f;
constexpr float PSP_BAR_Y1 = 69.9f;
enum class Bar
{
  VolumeDown,
  VolumeUp,
  Display,
  Sound,
};
struct BarAt
{
  Bar bar;
  float x0, x1;
};
constexpr BarAt PSP_BARS[] = {{Bar::VolumeDown, -35.2f, -30.6f},
                              {Bar::VolumeUp, -26.0f, -21.6f},
                              {Bar::Display, 18.7f, 23.5f},
                              {Bar::Sound, 25.5f, 30.2f}};
constexpr Rect PSP_BOUNDS{-87.0f, -2.0f, 87.0f, 76.0f};
constexpr float PSP_ROW_DOT_Y = 68.5f;
constexpr Point PSP_SELECT_BEND{43.1f, 71.8f};
constexpr Point PSP_SQUARE_BEND{77.0f, 40.5f};  // between Circle and Cross

// The face buttons' symbols (mm): triangle circumradius, circle radius, cross and square half
// widths. The DualShock's fill the button, the PSP's are small.
struct Symbols
{
  float triangle, circle, cross, square;
};
constexpr Symbols DS_SYMBOLS{4.6f, 4.15f, 3.45f, 3.65f};
constexpr Symbols PSP_SYMBOLS{1.5f, 1.55f, 1.3f, 1.43f};
constexpr float SYM_TRIANGLE_DROP = 0.2f;  // of the circumradius: its box sits centred on the button
constexpr float SYM_ROUNDING = 0.08f;      // of the symbol's size

constexpr float RIGHT = 0.0f;  // a face button's dot: on its rim, at this angle

enum class Face
{
  Triangle,
  Circle,
  Cross,
  Square,
};

constexpr Face FACES[] = {Face::Triangle, Face::Circle, Face::Cross, Face::Square};

// A face button's centre: the diamond around `centre`, `d` from it.
Point FaceButton(Point centre, float d, Face which)
{
  switch (which)
  {
  case Face::Triangle:
    return {centre.x, centre.y - d};
  case Face::Circle:
    return {centre.x + d, centre.y};
  case Face::Cross:
    return {centre.x, centre.y + d};
  case Face::Square:
    break;
  }
  return {centre.x - d, centre.y};
}

PadControl FaceControl(Face which)
{
  switch (which)
  {
  case Face::Triangle:
    return PadControl::Triangle;
  case Face::Circle:
    return PadControl::Circle;
  case Face::Cross:
    return PadControl::Cross;
  case Face::Square:
    break;
  }
  return PadControl::Square;
}

Point Rim(Point centre, float r, float angle)
{
  return centre + Direction(angle) * r;
}

constexpr Point Mirror(Point p)
{
  return {-p.x, p.y};
}

// `points` (from `centre`) turned `quarter` quarter turns clockwise, then put at `centre`.
std::vector<Point> Turned(const std::vector<Point>& points, Point centre, int quarter)
{
  std::vector<Point> out;
  for (Point p : points)
  {
    for (int i = 0; i < quarter; ++i)
      p = {-p.y, p.x};
    out.push_back(centre + p);
  }
  return out;
}

// The 12 corners of a plus sign around `c`: arms `half` wide each side, `reach` long.
std::vector<Point> CrossOutline(Point c, float half, float reach)
{
  const float h = half;
  const float r = reach;
  std::vector<Point> corners = {{-h, -r}, {h, -r}, {h, -h}, {r, -h}, {r, h},   {h, h},
                                {h, r},   {-h, r}, {-h, h}, {-r, h}, {-r, -h}, {-h, -h}};
  for (Point& p : corners)
    p = p + c;
  return corners;
}

// The middle of a D-pad button, from the D-pad's centre (its pad's y span, halved).
float ArmOf(const std::vector<Point>& pad)
{
  const auto [lo, hi] = std::ranges::minmax(pad, {}, &Point::y);
  return -(lo.y + hi.y) * 0.5f;
}

// A half outline and its mirror image, as one shape.
Contours Whole(const Painter& p, std::string_view half)
{
  Contour shape = p.Path(half)[0];
  const Contour mirrored = p.Path(half, true)[0];
  shape.insert(shape.end(), mirrored.rbegin(), mirrored.rend());
  return {std::move(shape)};
}

Contours RoundBoxOf(const Painter& p, const RoundBox& b)
{
  return p.RoundRect(b.x0, b.y0, b.x1, b.y1, b.r);
}

// Flat on top, round below (the PSP's Home, Select and Start): a line and two quarter-ellipse
// cubics, rounded to 0.01 mm as pads.py writes them.
Contours Lens(const Painter& p, float x0, float x1, float y0, float y1)
{
  const float w = x1 - x0;
  const float h = y1 - y0;
  const float xc = (x0 + x1) * 0.5f;
  constexpr float k = 0.552f;
  char path[256];
  std::snprintf(path, sizeof(path),
                "M %.2f %.2f L %.2f %.2f C %.2f %.2f %.2f %.2f %.2f %.2f C %.2f %.2f %.2f %.2f "
                "%.2f %.2f",
                x0, y0, x1, y0, x1, y0 + k * h, xc + k * w / 2.0f, y1, xc, y1, xc - k * w / 2.0f,
                y1, x0, y0 + k * h, x0, y0);
  return p.Path(path);
}

void DrawDPad(const Painter& p, Point centre, const std::vector<Point>& pad, float pad_r,
              const std::vector<Point>& arrow, bool arrow_filled)
{
  for (int quarter = 0; quarter < 4; ++quarter)
  {
    Solid(p, p.Rounded(Turned(pad, centre, quarter), pad_r), PART);
    const std::vector<Point> tip = Turned(arrow, centre, quarter);
    if (arrow_filled)
      p.Fill({{p.Px(tip[0]), p.Px(tip[1]), p.Px(tip[2])}}, LINE, MARK_OPACITY);
    else
      DetailSides(p, tip);
  }
}

// The face button's shape, as lines.
void DrawSymbol(const Painter& p, Face which, Point c, const Symbols& symbols)
{
  switch (which)
  {
  case Face::Triangle:
  {
    const float size = symbols.triangle;
    std::vector<Point> corners;
    for (const float a : {-PI / 2.0f, PI / 6.0f, 5.0f * PI / 6.0f})
    {
      corners.push_back(
          {c.x + std::cos(a) * size, c.y + size * SYM_TRIANGLE_DROP + std::sin(a) * size});
    }
    Detail(p, p.Rounded(corners, size * SYM_ROUNDING), true);
    break;
  }
  case Face::Circle:
    Detail(p, p.Circle(c, symbols.circle), true);
    break;
  case Face::Cross:
  {
    const float k = symbols.cross;
    Detail(p, p.Line({c.x - k, c.y - k}, {c.x + k, c.y + k}));
    Detail(p, p.Line({c.x - k, c.y + k}, {c.x + k, c.y - k}));
    break;
  }
  case Face::Square:
  {
    const float k = symbols.square;
    Detail(p, p.RoundRect(c.x - k, c.y - k, c.x + k, c.y + k, k * SYM_ROUNDING), true);
    break;
  }
  }
}

void DrawFace(const Painter& p, Point centre, float d, float r, const Symbols& symbols)
{
  for (const Face which : FACES)
  {
    const Point c = FaceButton(centre, d, which);
    Solid(p, p.Circle(c, r), PART);
    DrawSymbol(p, which, c, symbols);
  }
}

void DrawDualShockBody(const Painter& p, bool home)
{
  // L2 then L1 (and R2, R1) behind the body.
  for (const bool mirrored : {false, true})
  {
    for (const auto& [corners, r] : {std::pair{&DS_L2, DS_L2_R}, std::pair{&DS_L1, DS_L1_R}})
    {
      std::vector<Point> shape = *corners;
      if (mirrored)
        std::ranges::transform(shape, shape.begin(), Mirror);
      Solid(p, p.Rounded(shape, r), PART);
    }
  }
  Solid(p, Whole(p, DS_HALF), BODY);

  // The two raised round pads and the plus-shaped recess on each.
  for (const Point c : {DS_DPAD, Mirror(DS_DPAD)})
  {
    Detail(p, p.Circle(c, DS_DISC_R), true);
    Detail(p, p.Rounded(CrossOutline(c, DS_RECESS_HALF, DS_RECESS_REACH), DS_RECESS_R), true);
  }
  DrawDPad(p, DS_DPAD, DS_DPAD_PAD, DS_DPAD_PAD_R, DS_DPAD_ARROW, true);
  DrawFace(p, DS_FACE, DS_FACE_D, DS_FACE_R, DS_SYMBOLS);

  for (const Point c : {DS_STICK_L, Mirror(DS_STICK_L)})
  {
    Solid(p, p.Circle(c, DS_STICK_COLLAR_R), BODY);
    Detail(p, p.Circle(c, DS_STICK_WELL_R), true);
    Solid(p, p.Circle(c, DS_STICK_CAP_R), PART);
    Detail(p, p.Circle(c, DS_STICK_DISH_R), true);
  }

  Solid(p, RoundBoxOf(p, DS_SELECT), PART);
  Solid(p, p.Rounded(DS_START, DS_START_R), PART);
  if (home)
  {
    Solid(p, p.Circle(DS_HOME, DS_HOME_R), PART);
  }
  else
  {
    Solid(p, RoundBoxOf(p, DS_ANALOG), PART);
    Detail(p, RoundBoxOf(p, DS_LED), true);
  }
}

void DrawDualShock(const Painter& p)
{
  DrawDualShockBody(p, false);
}

void DrawDualShockHome(const Painter& p)
{
  DrawDualShockBody(p, true);
}

void DrawPsp(const Painter& p)
{
  for (const bool mirrored : {false, true})
    Solid(p, p.Path(PSP_L, mirrored), PART);
  Solid(p, Whole(p, PSP_HALF), BODY);

  // The dotted strip along the top edge, and the speakers' slots by the screen's lower corners.
  const int n = static_cast<int>(PSP_GRILLE_X / PSP_GRILLE_PITCH);
  for (const auto& [y, opacity] : PSP_GRILLE_ROWS)
  {
    Contours dots;
    for (int k = -n; k <= n; ++k)
      dots.push_back(p.Circle({static_cast<float>(k) * PSP_GRILLE_PITCH, y}, PSP_GRILLE_DOT_R)[0]);
    p.Fill(dots, LINE, opacity);
  }
  for (const float cx : {-PSP_SPEAKER_X, PSP_SPEAKER_X})
  {
    p.Fill(p.RoundRect(cx - PSP_SPEAKER_W / 2.0f, PSP_SPEAKER_Y - PSP_SPEAKER_H / 2.0f,
                       cx + PSP_SPEAKER_W / 2.0f, PSP_SPEAKER_Y + PSP_SPEAKER_H / 2.0f,
                       PSP_SPEAKER_H / 2.0f),
           LINE, MARK_OPACITY);
  }

  Solid(p, RoundBoxOf(p, PSP_BEZEL), GLASS);
  Detail(p, RoundBoxOf(p, PSP_SCREEN), true);

  Detail(p, p.Circle(PSP_DPAD, PSP_DPAD_RING_R), true);
  DrawDPad(p, PSP_DPAD, PSP_DPAD_PAD, PSP_DPAD_PAD_R, PSP_DPAD_ARROW, false);
  Solid(p, p.Circle(PSP_NUB, PSP_NUB_R), PART);
  Detail(p, p.Circle(PSP_NUB, PSP_NUB_TOP_R), true);
  Detail(p, p.Circle(PSP_FACE, PSP_FACE_RING_R), true);
  DrawFace(p, PSP_FACE, PSP_FACE_D, PSP_FACE_R, PSP_SYMBOLS);

  for (const auto& [x0, x1] : {PSP_HOME_LENS, PSP_SELECT_LENS, PSP_START_LENS})
    Solid(p, Lens(p, x0, x1, PSP_LENS_Y0, PSP_LENS_Y1), PART);
  const float yc = (PSP_BAR_Y0 + PSP_BAR_Y1) * 0.5f;
  const float h = PSP_BAR_Y1 - PSP_BAR_Y0;
  for (const BarAt& b : PSP_BARS)
  {
    Solid(p, p.RoundRect(b.x0, PSP_BAR_Y0, b.x1, PSP_BAR_Y1, h / 2.0f), PART);
    const float xc = (b.x0 + b.x1) * 0.5f;
    switch (b.bar)
    {
    case Bar::VolumeDown:
    case Bar::VolumeUp:
      Detail(p, p.Line({xc - 0.7f, yc}, {xc + 0.7f, yc}));
      if (b.bar == Bar::VolumeUp)
        Detail(p, p.Line({xc, yc - 0.7f}, {xc, yc + 0.7f}));
      break;
    case Bar::Display:
      Detail(p, p.RoundRect(xc - 1.0f, yc - 0.6f, xc + 1.0f, yc + 0.6f, 0.25f), true);
      break;
    case Bar::Sound:  // a note
      p.Fill(p.Circle({xc - 0.35f, yc + 0.5f}, 0.38f), LINE, DETAIL_OPACITY);
      Detail(p, p.Line({xc + 0.02f, yc + 0.5f}, {xc + 0.02f, yc - 0.85f}));
      Detail(p, p.Line({xc + 0.02f, yc - 0.85f}, {xc + 0.6f, yc - 0.35f}));
      break;
    }
  }
}

// --- Callouts ---

enum class Side
{
  Left,
  Right,
  Under,
};

// Where a control's callout starts. `bend`: the line goes there first, around what is beside it.
struct Anchor
{
  PadControl control;
  Side side;
  Point at;
  bool has_bend = false;
  Point bend{};
};

struct Callout
{
  Anchor anchor;
  std::string key;          // what presses it
  std::string action;       // the control
  std::vector<Point> line;  // from the control to the text
  float width = 0.0f;
  float row = 0.0f;  // the middle of its text
  float x0 = 0.0f;   // where its text starts
};

constexpr Type TEXT = Type::RailLabel;
constexpr float LABEL_GAP = 8.0f;  // between a line and its text
constexpr float GUTTER = 24.0f;    // between the texts and the controller
constexpr float MAX_GUTTER = 72.0f;
constexpr float MAX_LABEL_W = 220.0f;
constexpr float ROW_H = 26.0f;
constexpr float LEADER_DP = 1.5f;
constexpr float DOT_DP = 3.5f;
constexpr float LEADER_CLEAR_DP = 2.5f;  // checks: a line's distance from a button it passes

float Turn(Point a, Point b, Point c)
{
  return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

bool LinesCross(const std::vector<Point>& a, const std::vector<Point>& b)
{
  for (size_t i = 0; i + 1 < a.size(); ++i)
  {
    for (size_t k = 0; k + 1 < b.size(); ++k)
    {
      if (Turn(a[i], a[i + 1], b[k]) * Turn(a[i], a[i + 1], b[k + 1]) < 0.0f &&
          Turn(b[k], b[k + 1], a[i]) * Turn(b[k], b[k + 1], a[i + 1]) < 0.0f)
      {
        return true;
      }
    }
  }
  return false;
}

// Shortens what presses it, not the control's name.
void FitTo(const Kit& kit, Callout* callout, float width)
{
  const float action = kit.TextWidth(TEXT, ": " + callout->action);
  callout->key = kit.Fit(TEXT, callout->key, std::max(0.0f, width - action));
  callout->width = kit.TextWidth(TEXT, callout->key + ": ") + kit.TextWidth(TEXT, callout->action);
}

std::vector<Callout> MakeCallouts(const Kit& kit, const std::vector<Anchor>& anchors, Side side,
                                  const PadLabels& labels, PadKind kind)
{
  std::vector<Callout> out;
  for (const Anchor& anchor : anchors)
  {
    const std::string& label = labels[anchor.control];
    if (anchor.side != side || label.empty())
      continue;
    Callout callout;
    callout.anchor = anchor;
    callout.key = label;
    callout.action = PadActionOf(kind, anchor.control);
    FitTo(kit, &callout, MAX_LABEL_W);
    out.push_back(std::move(callout));
  }
  return out;
}

float WidthOf(const std::vector<Callout>& callouts)
{
  float width = 0.0f;
  for (const Callout& callout : callouts)
    width = std::max(width, callout.width);
  return width;
}

// The places nearest to `want` (in order) that are `gap[i]` apart from the one before and stay
// between `low` and `high`.
std::vector<float> Spread(const std::vector<float>& want, const std::vector<float>& gap, float low,
                          float high)
{
  // Groups that touch each other sit where they are off the least, together.
  struct Group
  {
    float sum;
    size_t count;
    float At() const { return sum / static_cast<float>(count); }
  };
  std::vector<Group> groups;
  std::vector<float> offset(want.size(), 0.0f);
  for (size_t i = 0; i < want.size(); ++i)
  {
    offset[i] = i == 0 ? 0.0f : offset[i - 1] + gap[i];
    groups.push_back({want[i] - offset[i], 1});
    while (groups.size() > 1 && groups[groups.size() - 2].At() > groups.back().At())
    {
      const Group last = groups.back();
      groups.pop_back();
      groups.back().sum += last.sum;
      groups.back().count += last.count;
    }
  }
  std::vector<float> out;
  for (const Group& group : groups)
  {
    for (size_t i = 0; i < group.count; ++i)
    {
      const float at = group.At();
      const float most = high - offset.back();
      out.push_back(std::max(low, std::min(at, most)) + offset[out.size()]);
    }
  }
  return out;
}

// Puts the callouts of one side down a column whose text starts (or ends) at `edge`, each as near
// its control's height as there is room.
void PlaceColumn(std::vector<Callout>* callouts, const Painter& painter, const Rect& area,
                 Side side, float edge)
{
  const size_t n = callouts->size();
  if (n == 0)
    return;
  const float pitch = std::min(ROW_H, area.H() / static_cast<float>(n));
  const auto wanted = [&](const Callout& c) {
    return painter.Dp(c.anchor.has_bend ? c.anchor.bend : c.anchor.at).y;
  };
  const auto place = [&] {
    std::vector<float> want;
    for (const Callout& callout : *callouts)
      want.push_back(wanted(callout));
    const std::vector<float> rows = Spread(want, std::vector<float>(n, pitch),
                                           area.y0 + pitch * 0.5f, area.y1 - pitch * 0.5f);
    for (size_t i = 0; i < n; ++i)
    {
      Callout& callout = (*callouts)[i];
      callout.row = rows[i];
      callout.x0 = side == Side::Left ? edge - callout.width : edge;
      callout.line = {painter.Dp(callout.anchor.at)};
      if (callout.anchor.has_bend)
        callout.line.push_back(painter.Dp(callout.anchor.bend));
      callout.line.push_back({edge + (side == Side::Left ? LABEL_GAP : -LABEL_GAP), rows[i]});
    }
  };

  // By height, then exchanged until no two lines cross.
  std::ranges::stable_sort(*callouts, [&](const Callout& a, const Callout& b) {
    return wanted(a) < wanted(b);
  });
  place();
  bool changed = true;
  for (size_t pass = 0; changed && pass < n * n; ++pass)
  {
    changed = false;
    for (size_t i = 0; i + 1 < n && !changed; ++i)
    {
      if (LinesCross((*callouts)[i].line, (*callouts)[i + 1].line))
      {
        std::swap((*callouts)[i], (*callouts)[i + 1]);
        place();
        if (LinesCross((*callouts)[i].line, (*callouts)[i + 1].line))
        {
          std::swap((*callouts)[i], (*callouts)[i + 1]);
          place();
        }
        else
        {
          changed = true;
        }
      }
    }
  }
}

// The lines first, then the dots and texts over them. The highlighted control's line, dot and
// text in the accent colour, its line over the others.
void DrawCallouts(Kit* kit, const std::vector<const Callout*>& callouts, int highlight)
{
  const auto lit = [highlight](const Callout& c) {
    return static_cast<int>(c.anchor.control) == highlight;
  };
  for (const bool lit_pass : {false, true})
  {
    for (const Callout* callout : callouts)
    {
      if (lit(*callout) != lit_pass)
        continue;
      for (size_t i = 0; i + 1 < callout->line.size(); ++i)
      {
        const Point a = callout->line[i];
        const Point b = callout->line[i + 1];
        kit->Line(a.x, a.y, b.x, b.y, LEADER_DP, lit_pass ? Tok::kPrimary : Tok::kOutline);
      }
    }
  }
  for (const Callout* callout : callouts)
  {
    const bool on = lit(*callout);
    kit->Dot(callout->line.front().x, callout->line.front().y, DOT_DP, Tok::kPrimary);
    const std::string key = callout->key + ": ";
    kit->TextMid(callout->x0, callout->row, TEXT, on ? Tok::kPrimary : Tok::kOnSurfaceVariant, key);
    kit->TextMid(callout->x0 + kit->TextWidth(TEXT, key), callout->row, TEXT,
                 on ? Tok::kPrimary : Tok::kOnSurface, callout->action);
  }
}

struct Plan
{
  Rect bounds;  // of the drawing, in its units
  void (*draw)(const Painter&);
  PadKind kind;
  std::vector<Anchor> anchors;
  // For the checks: the body's half outline, the face buttons' diamond.
  std::string_view half;
  Point face_centre{};
  float face_d = 0.0f;
  float face_r = 0.0f;
  float arm = 0.0f;  // the middle of a D-pad button, from the D-pad's centre
};

Plan DualShockPlan(bool home)
{
  using enum PadControl;
  const auto rim = [](Face which) {
    return Rim(FaceButton(DS_FACE, DS_FACE_D, which), DS_FACE_R, RIGHT);
  };
  return {DS_BOUNDS,
          home ? DrawDualShockHome : DrawDualShock,
          home ? PadKind::DualShockHome : PadKind::DualShock,
          {
              {L2, Side::Left, DS_L2_DOT},
              {L1, Side::Left, DS_L1_DOT},
              {Select, Side::Left, DS_SELECT_DOT, true, DS_SELECT_BEND},
              {DPad, Side::Left, DS_DPAD},
              {LeftStick, Side::Left, DS_STICK_L},
              {R2, Side::Right, Mirror(DS_L2_DOT)},
              {R1, Side::Right, Mirror(DS_L1_DOT)},
              {Start, Side::Right, DS_START_DOT, true, DS_START_BEND},
              {Triangle, Side::Right, rim(Face::Triangle)},
              {Square, Side::Right, rim(Face::Square), true, DS_SQUARE_BEND},
              {Circle, Side::Right, rim(Face::Circle)},
              {Cross, Side::Right, rim(Face::Cross)},
              {RightStick, Side::Right, Mirror(DS_STICK_L)},
              {Centre, Side::Under, home ? DS_HOME : DS_ANALOG_DOT},
          },
          DS_HALF,
          DS_FACE,
          DS_FACE_D,
          DS_FACE_R,
          ArmOf(DS_DPAD_PAD)};
}

Plan PspPlan()
{
  using enum PadControl;
  const auto rim = [](Face which) {
    return Rim(FaceButton(PSP_FACE, PSP_FACE_D, which), PSP_FACE_R, RIGHT);
  };
  const auto row = [](std::pair<float, float> lens) {
    return Point{(lens.first + lens.second) * 0.5f, PSP_ROW_DOT_Y};
  };
  return {PSP_BOUNDS,
          DrawPsp,
          PadKind::Psp,
          {
              {L, Side::Left, PSP_L_DOT},
              {DPad, Side::Left, PSP_DPAD},
              {Nub, Side::Left, PSP_NUB},
              {Home, Side::Left, row(PSP_HOME_LENS)},
              {R, Side::Right, Mirror(PSP_L_DOT)},
              {Triangle, Side::Right, rim(Face::Triangle)},
              {Square, Side::Right, rim(Face::Square), true, PSP_SQUARE_BEND},
              {Circle, Side::Right, rim(Face::Circle)},
              {Cross, Side::Right, rim(Face::Cross)},
              {Start, Side::Right, row(PSP_START_LENS)},
              {Select, Side::Right, row(PSP_SELECT_LENS), true, PSP_SELECT_BEND},
          },
          PSP_HALF,
          PSP_FACE,
          PSP_FACE_D,
          PSP_FACE_R,
          ArmOf(PSP_DPAD_PAD)};
}

Plan GetPlan(PadKind kind)
{
  switch (kind)
  {
  case PadKind::DualShock:
    return DualShockPlan(false);
  case PadKind::DualShockHome:
    return DualShockPlan(true);
  case PadKind::Psp:
    break;
  }
  return PspPlan();
}

// The callouts of one drawing, placed in `area`, and where the drawing goes.
struct Arranged
{
  std::vector<Callout> left;
  std::vector<Callout> right;
  std::vector<Callout> under;
  Point origin;
  float scale = 1.0f;

  std::vector<const Callout*> All() const
  {
    std::vector<const Callout*> all;
    for (const auto* column : {&left, &right, &under})
    {
      for (const Callout& callout : *column)
        all.push_back(&callout);
    }
    return all;
  }
};

// Lays out only; nothing is drawn.
Arranged Arrange(Kit* kit, const Rect& area, const Plan& plan, const PadLabels& labels)
{
  Arranged a;
  a.left = MakeCallouts(*kit, plan.anchors, Side::Left, labels, plan.kind);
  a.right = MakeCallouts(*kit, plan.anchors, Side::Right, labels, plan.kind);
  const float left_w = WidthOf(a.left);
  const float right_w = WidthOf(a.right);
  const float room = area.W() - left_w - right_w;

  const float w = plan.bounds.W();
  a.scale = std::max(0.05f, std::min((room - 2.0f * GUTTER) / w, area.H() / plan.bounds.H()));
  const float gutter = std::clamp((room - w * a.scale) * 0.5f, 0.0f, MAX_GUTTER);
  const float left_edge = area.Cx() + (left_w - right_w - w * a.scale) * 0.5f - gutter;
  const float right_edge = left_edge + 2.0f * gutter + w * a.scale;
  a.origin = {left_edge + gutter - plan.bounds.x0 * a.scale, area.Cy() - plan.bounds.Cy() * a.scale};

  const Painter painter(kit, nullptr, a.origin, a.scale);
  PlaceColumn(&a.left, painter, area, Side::Left, left_edge);
  PlaceColumn(&a.right, painter, area, Side::Right, right_edge);

  // Straight down, between the grips (one per pad), and under the body wherever the text is: a
  // small drawing leaves less than a row between the grips, so the text goes lower (pads.py's
  // check: no point of the outline in its box).
  a.under = MakeCallouts(*kit, plan.anchors, Side::Under, labels, plan.kind);
  const Contour outline = Whole(painter, plan.half)[0];
  const float cap = kit->CapHeightSized(14.0f, true);  // Type::RailLabel
  for (Callout& callout : a.under)
  {
    const Point at = painter.Dp(callout.anchor.at);
    FitTo(*kit, &callout, (plan.bounds.W() - 60.0f) * a.scale);
    callout.x0 = at.x - callout.width * 0.5f;
    callout.row = painter.Dp({0.0f, plan.bounds.y1}).y - ROW_H * 0.5f;
    for (const Point q : outline)
    {
      const float x = q.x / kit->Px();
      if (x > callout.x0 - 5.0f && x < callout.x0 + callout.width + 5.0f)
        callout.row = std::max(callout.row, q.y / kit->Px() + cap * 0.5f + 4.0f);
    }
    callout.line = {at, {at.x, callout.row - ROW_H * 0.5f}};
  }
  return a;
}

float SegmentDistance(Point p, Point a, Point b)
{
  const Point d = b - a;
  const float t = std::clamp(
      ((p.x - a.x) * d.x + (p.y - a.y) * d.y) / std::max(d.x * d.x + d.y * d.y, 1e-9f), 0.0f,
      1.0f);
  return Length(a + d * t - p);
}
}  // namespace

bool PadHasControl(PadKind kind, PadControl control)
{
  switch (control)
  {
  case PadControl::L:
  case PadControl::R:
  case PadControl::Nub:
  case PadControl::Home:
    return kind == PadKind::Psp;
  case PadControl::L1:
  case PadControl::L2:
  case PadControl::R1:
  case PadControl::R2:
  case PadControl::LeftStick:
  case PadControl::RightStick:
  case PadControl::Centre:
    return kind != PadKind::Psp;
  case PadControl::Count:
    return false;
  default:
    return true;
  }
}

const char* PadActionOf(PadKind kind, PadControl control)
{
  if (!PadHasControl(kind, control))
    return "";
  switch (control)
  {
  case PadControl::Cross:
    return "Cross";
  case PadControl::Circle:
    return "Circle";
  case PadControl::Square:
    return "Square";
  case PadControl::Triangle:
    return "Triangle";
  case PadControl::L1:
    return "L1";
  case PadControl::L2:
    return "L2";
  case PadControl::R1:
    return "R1";
  case PadControl::R2:
    return "R2";
  case PadControl::L:
    return "L";
  case PadControl::R:
    return "R";
  case PadControl::Select:
    return "Select";
  case PadControl::Start:
    return "Start";
  case PadControl::DPad:
    return "D-Pad";
  case PadControl::LeftStick:
    return "Left Stick and L3";
  case PadControl::RightStick:
    return "Right Stick and R3";
  case PadControl::Nub:
    return "Analog Stick";
  case PadControl::Centre:
    return kind == PadKind::DualShockHome ? "PS Button" : "Analog";
  case PadControl::Home:
    return "Home";
  case PadControl::Count:
    break;
  }
  return "";
}

// pads.py LABELS, string for string.
PadLabels DefaultPadLabels(PadKind kind, PadProfile profile)
{
  using enum PadControl;
  PadLabels labels;
  const bool quest = profile == PadProfile::Quest;
  labels[Cross] = "A";
  labels[Circle] = "B";
  labels[Square] = "X";
  labels[Triangle] = "Y";
  labels[DPad] = quest ? "Left Stick (D-Pad mode)" : "D-Pad";
  labels[Start] = "Menu";
  if (kind == PadKind::Psp)
  {
    labels[L] = quest ? "Left Trigger" : "Left Bumper";
    labels[R] = quest ? "Right Trigger" : "Right Bumper";
    labels[Nub] = "Left Stick";
    labels[Select] = quest ? "Right Stick click" : "View";
    labels[Home] = "VR Menu";
    return labels;
  }
  labels[L1] = quest ? "Left Trigger" : "Left Bumper";
  labels[R1] = quest ? "Right Trigger" : "Right Bumper";
  labels[L2] = quest ? "Left Grip" : "Left Trigger";
  labels[R2] = quest ? "Right Grip" : "Right Trigger";
  labels[LeftStick] = "Left Stick";
  labels[RightStick] = "Right Stick";
  labels[Select] = quest ? "Menu then A" : "View";
  labels[Centre] = "VR Menu";
  return labels;
}

float PadScale(Kit* kit, const Rect& area, PadKind kind, const PadLabels& labels)
{
  return Arrange(kit, area, GetPlan(kind), labels).scale;
}

void DrawPad(Kit* kit, Canvas* canvas, const Rect& area, PadKind kind, const PadLabels& labels,
             int highlight_control)
{
  kit->Begin(*canvas);
  const Plan plan = GetPlan(kind);
  const Arranged a = Arrange(kit, area, plan, labels);
  plan.draw(Painter(kit, canvas, a.origin, a.scale));
  DrawCallouts(kit, a.All(), highlight_control);
}

void DrawPadLinks(Kit* kit, Canvas* canvas, const Rect& area, PadKind kind,
                  const std::vector<PadLink>& links)
{
  kit->Begin(*canvas);
  const Plan plan = GetPlan(kind);
  const float scale = std::min(area.W() / plan.bounds.W(), area.H() / plan.bounds.H());
  const Painter painter(
      kit, canvas, {area.Cx() - plan.bounds.Cx() * scale, area.Cy() - plan.bounds.Cy() * scale},
      scale);
  plan.draw(painter);

  // The D-Pad's dot moves to the arm the link names (Boto's GetArm).
  const float arm = plan.arm * scale;
  const auto dot_of = [&](const PadLink& link, const Anchor& anchor) {
    return painter.Dp(anchor.at) + Point{link.arm_x, link.arm_y} * arm;
  };
  for (const bool lit_pass : {false, true})
  {
    for (const PadLink& link : links)
    {
      const auto anchor = std::ranges::find(plan.anchors, link.control, &Anchor::control);
      if (anchor == plan.anchors.end() || link.lit != lit_pass)
        continue;
      const uint32_t rgb = link.lit ? Tok::kPrimary : Tok::kOutline;
      Point from = dot_of(link, *anchor);
      if (anchor->has_bend && !link.straight)
      {
        const Point bend = painter.Dp(anchor->bend);
        kit->Line(from.x, from.y, bend.x, bend.y, LEADER_DP, rgb);
        from = bend;
      }
      kit->Line(from.x, from.y, link.x, link.y, LEADER_DP, rgb);
    }
  }
  for (const PadLink& link : links)
  {
    const auto anchor = std::ranges::find(plan.anchors, link.control, &Anchor::control);
    if (anchor == plan.anchors.end())
      continue;
    const Point at = dot_of(link, *anchor);
    kit->Dot(at.x, at.y, DOT_DP, Tok::kPrimary);
  }
}

Rect PadDrawingBox(const Rect& area, PadKind kind)
{
  const Rect b = GetPlan(kind).bounds;
  const float scale = std::min(area.W() / b.W(), area.H() / b.H());
  const float w = b.W() * scale, h = b.H() * scale;
  return {area.Cx() - w * 0.5f, area.Cy() - h * 0.5f, area.Cx() + w * 0.5f, area.Cy() + h * 0.5f};
}

std::pair<float, float> PadControlPoint(const Rect& box, PadKind kind, PadControl control,
                                        float arm_x, float arm_y)
{
  // As DrawPadLinks places the drawing and its dots.
  const Plan plan = GetPlan(kind);
  const float scale = std::min(box.W() / plan.bounds.W(), box.H() / plan.bounds.H());
  const Painter painter(
      nullptr, nullptr,
      {box.Cx() - plan.bounds.Cx() * scale, box.Cy() - plan.bounds.Cy() * scale}, scale);
  const auto anchor = std::ranges::find(plan.anchors, control, &Anchor::control);
  if (anchor == plan.anchors.end())
    return {box.Cx(), box.Cy()};
  const Point at = painter.Dp(anchor->at) + Point{arm_x, arm_y} * (plan.arm * scale);
  return {at.x, at.y};
}

std::vector<std::string> CheckPadLayout(Kit* kit, const Rect& area, const Rect& canvas,
                                        PadKind kind, const PadLabels& labels)
{
  std::vector<std::string> problems;
  const Plan plan = GetPlan(kind);
  const Arranged a = Arrange(kit, area, plan, labels);
  const std::vector<const Callout*> all = a.All();
  const auto name = [kind](PadControl control) { return std::string(PadActionOf(kind, control)); };
  const float cap = kit->CapHeightSized(14.0f, true);  // Type::RailLabel
  const Painter painter(kit, nullptr, a.origin, a.scale);

  // A line keeps clear of the face buttons it does not point at (dp: outline plus line).
  for (const Callout* c : all)
  {
    for (const Face which : FACES)
    {
      const PadControl control = FaceControl(which);
      if (control == c->anchor.control)
        continue;
      const Point centre = painter.Dp(FaceButton(plan.face_centre, plan.face_d, which));
      const float r = plan.face_r * a.scale;
      for (size_t i = 0; i + 1 < c->line.size(); ++i)
      {
        if (SegmentDistance(centre, c->line[i], c->line[i + 1]) < r + LEADER_CLEAR_DP)
        {
          problems.push_back("line of " + name(c->anchor.control) + " runs over " + name(control));
          break;
        }
      }
    }
  }
  // A label must not touch the drawing: no point of the body's outline in its box.
  const Contour outline = Whole(painter, plan.half)[0];
  for (const Callout* c : all)
  {
    const float top = c->row - cap * 0.5f - 3.0f;
    const float bottom = c->row + cap * 0.5f + 3.0f;
    for (const Point q : outline)
    {
      const float x = q.x / kit->Px();
      const float y = q.y / kit->Px();
      if (x > c->x0 - 4.0f && x < c->x0 + c->width + 4.0f && y > top && y < bottom)
      {
        problems.push_back("label " + name(c->anchor.control) + " touches the body");
        break;
      }
    }
  }
  for (const Callout* c : all)
  {
    if (c->key != labels[c->anchor.control])
    {
      problems.push_back("label " + name(c->anchor.control) + " is shortened (wider than " +
                         std::to_string(static_cast<int>(MAX_LABEL_W)) + " dp)");
    }
    if (c->x0 < canvas.x0 || c->x0 + c->width > canvas.x1 || c->row - ROW_H / 2.0f < canvas.y0 ||
        c->row + ROW_H / 2.0f > canvas.y1)
    {
      problems.push_back("label " + name(c->anchor.control) + " is off the picture");
    }
  }
  for (size_t i = 0; i < all.size(); ++i)
  {
    for (size_t k = i + 1; k < all.size(); ++k)
    {
      const Callout& x = *all[i];
      const Callout& y = *all[k];
      if (LinesCross(x.line, y.line))
      {
        problems.push_back("lines of " + name(x.anchor.control) + " and " +
                           name(y.anchor.control) + " cross");
      }
      if (x.x0 < y.x0 + y.width && y.x0 < x.x0 + x.width && std::fabs(x.row - y.row) < cap + 6.0f)
      {
        problems.push_back("labels " + name(x.anchor.control) + " and " +
                           name(y.anchor.control) + " overlap");
      }
    }
  }
  return problems;
}
}  // namespace PSXR::VR::UI
