// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// padart_test [REF_DIR [-v]]
//
// Every control a pad has has a label in both profiles and a console name; the others have none.
// The menu layout passes pads.py --check for every pad and profile. With REF_DIR (pads.py's out/),
// the menu pictures are drawn as pads.py draws them and compared with its menu-*.png.
//
// The comparison leaves the text out: pads.py's text goes through rsvg, ours through the menu's
// own rasteriser, so every label box (from the kit's text record, grown to take in descenders and
// rsvg's placement) is masked in both pictures. What is left is the drawing, the lines and the
// dots, compared three ways:
//   lines: the drawing's outlines and details (all three channels at least 168: LINE at full and
//          at 0.75, not the leaders' kOutline or the dots' kPrimary);
//   ink:   anything at least 48 off the background in a channel (lines, leaders, dots; not the
//          BODY and PART fills);
//   fill:  inside fills only (our pixel and its neighbours one colour), the share of pixels more
//          than 10 off every reference pixel within 1 px: a wrong BODY, PART or GLASS shows here.
// For lines and ink, "match" is the smaller of: the share of the reference's mask pixels with one
// of ours within 1 px, and the other way round.
// Thresholds: lines and ink at least 0.99, fill at most 0.002. When written, the six pictures
// scored lines 0.9984 or better, ink 1.0000, fill 0.0000. Moved on purpose, they fail: a stick
// 1 mm over, lines 0.937 (0.952 with the Quest labels); every outline 1 mm down, lines 0.69 to
// 0.94; the PSP's glass 1 mm narrower, lines 0.92; the glass in BODY, fill 0.62; the draft's
// hand-drawn outlines, lines 0.78 to 0.87; the placeholder, lines 0.
//
// DrawPadLinks and the highlight: a lit line and dot in kPrimary, an unlit line in kOutline, the
// D-Pad's dot moved to its arm.
#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "vr/padart/pad_art.h"

using namespace FrameXr::Menu;
using namespace PSXR::VR::UI;

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(cond)                                                        \
  do                                                                       \
  {                                                                        \
    ++g_checks;                                                            \
    if (!(cond))                                                           \
    {                                                                      \
      ++g_failed;                                                          \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
    }                                                                      \
  } while (0)

namespace
{
// pads.py's menu pictures: the Controls pane's area at the menu's scale, with a margin.
constexpr float MENU_PX_PER_DP = 1.5f;
constexpr float MENU_AREA_W_DP = 672.0f;
constexpr float MENU_AREA_H_DP = 360.0f;
constexpr float MENU_MARGIN_DP = 16.0f;
constexpr uint32_t BACKGROUND = 0x111418;  // Tok::kSurface

constexpr float MIN_MATCH = 0.99f;
constexpr int NEAR_PX = 1;  // antialiasing
constexpr float MAX_FILL_MISS = 0.002f;
constexpr int FILL_OFF = 10;  // BODY is 14 off the background, GLASS 20 off BODY, PART 19

struct Image
{
  int w = 0;
  int h = 0;
  std::vector<uint8_t> rgb;  // 3 bytes a pixel

  const uint8_t* At(int x, int y) const { return &rgb[(static_cast<size_t>(y) * w + x) * 3]; }
};

uint32_t BE32(const uint8_t* p)
{
  return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
}

// 8-bit RGB or RGBA, not interlaced (what rsvg-convert writes). False with a message otherwise.
bool ReadPNG(const std::string& path, Image* out)
{
  FILE* fp = std::fopen(path.c_str(), "rb");
  if (!fp)
  {
    std::printf("%s: can't open\n", path.c_str());
    return false;
  }
  std::vector<uint8_t> file;
  uint8_t buf[65536];
  for (size_t n; (n = std::fread(buf, 1, sizeof(buf), fp)) > 0;)
    file.insert(file.end(), buf, buf + n);
  std::fclose(fp);

  static const uint8_t SIGNATURE[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  if (file.size() < 8 || std::memcmp(file.data(), SIGNATURE, 8) != 0)
  {
    std::printf("%s: not a PNG\n", path.c_str());
    return false;
  }
  int channels = 0;
  std::vector<uint8_t> z;
  for (size_t at = 8; at + 12 <= file.size();)
  {
    const uint32_t len = BE32(&file[at]);
    if (at + 12 + len > file.size())
      break;
    const std::string type(reinterpret_cast<const char*>(&file[at + 4]), 4);
    const uint8_t* data = &file[at + 8];
    if (type == "IHDR")
    {
      out->w = static_cast<int>(BE32(data));
      out->h = static_cast<int>(BE32(data + 4));
      const int depth = data[8];
      const int colour = data[9];
      const int interlace = data[12];
      channels = colour == 2 ? 3 : colour == 6 ? 4 : 0;
      if (depth != 8 || channels == 0 || interlace != 0)
      {
        std::printf("%s: only 8-bit RGB or RGBA, not interlaced (depth %d, colour type %d)\n",
                    path.c_str(), depth, colour);
        return false;
      }
    }
    else if (type == "IDAT")
    {
      z.insert(z.end(), data, data + len);
    }
    else if (type == "IEND")
    {
      break;
    }
    at += 12 + len;
  }
  if (channels == 0 || out->w <= 0 || out->h <= 0)
  {
    std::printf("%s: no IHDR\n", path.c_str());
    return false;
  }
  const size_t stride = static_cast<size_t>(out->w) * channels;
  std::vector<uint8_t> raw((stride + 1) * out->h);
  uLongf raw_size = static_cast<uLongf>(raw.size());
  if (uncompress(raw.data(), &raw_size, z.data(), static_cast<uLong>(z.size())) != Z_OK ||
      raw_size != raw.size())
  {
    std::printf("%s: bad image data\n", path.c_str());
    return false;
  }

  // Undo the filters, row by row.
  std::vector<uint8_t> pixels(stride * out->h);
  for (int y = 0; y < out->h; ++y)
  {
    const uint8_t filter = raw[y * (stride + 1)];
    const uint8_t* in = &raw[y * (stride + 1) + 1];
    uint8_t* row = &pixels[y * stride];
    const uint8_t* up = y ? &pixels[(y - 1) * stride] : nullptr;
    for (size_t i = 0; i < stride; ++i)
    {
      const int a = i >= static_cast<size_t>(channels) ? row[i - channels] : 0;
      const int b = up ? up[i] : 0;
      const int c = up && i >= static_cast<size_t>(channels) ? up[i - channels] : 0;
      int pred = 0;
      switch (filter)
      {
      case 0:
        break;
      case 1:
        pred = a;
        break;
      case 2:
        pred = b;
        break;
      case 3:
        pred = (a + b) / 2;
        break;
      case 4:
      {
        const int p = a + b - c;
        const int pa = std::abs(p - a);
        const int pb = std::abs(p - b);
        const int pc = std::abs(p - c);
        pred = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
        break;
      }
      default:
        std::printf("%s: unknown filter %d\n", path.c_str(), filter);
        return false;
      }
      row[i] = static_cast<uint8_t>(in[i] + pred);
    }
  }
  out->rgb.resize(static_cast<size_t>(out->w) * out->h * 3);
  for (size_t i = 0; i < static_cast<size_t>(out->w) * out->h; ++i)
  {
    // RGBA (none of pads.py's are see-through): over the background.
    const uint8_t* p = &pixels[i * channels];
    const float alpha = channels == 4 ? p[3] / 255.0f : 1.0f;
    for (int k = 0; k < 3; ++k)
    {
      const float bg = static_cast<float>((BACKGROUND >> (16 - 8 * k)) & 255);
      out->rgb[i * 3 + k] = static_cast<uint8_t>(std::lround(p[k] * alpha + bg * (1.0f - alpha)));
    }
  }
  return true;
}

Image FromCanvas(const Canvas& canvas)
{
  Image image;
  image.w = canvas.w;
  image.h = canvas.h;
  image.rgb.resize(static_cast<size_t>(canvas.w) * canvas.h * 3);
  for (size_t i = 0; i < static_cast<size_t>(canvas.w) * canvas.h; ++i)
  {
    const uint32_t px = canvas.px[i];  // R in the low byte
    image.rgb[i * 3] = static_cast<uint8_t>(px);
    image.rgb[i * 3 + 1] = static_cast<uint8_t>(px >> 8);
    image.rgb[i * 3 + 2] = static_cast<uint8_t>(px >> 16);
  }
  return image;
}

using Mask = std::vector<uint8_t>;

template <typename Test>
Mask MaskOf(const Image& image, const Mask& keep, Test test)
{
  Mask mask(static_cast<size_t>(image.w) * image.h, 0);
  for (int y = 0; y < image.h; ++y)
  {
    for (int x = 0; x < image.w; ++x)
    {
      const size_t i = static_cast<size_t>(y) * image.w + x;
      mask[i] = keep[i] && test(image.At(x, y));
    }
  }
  return mask;
}

// The share of `a`'s pixels with one of `b`'s within `r` px.
float Covered(const Mask& a, const Mask& b, int w, int h, int r)
{
  size_t total = 0;
  size_t found = 0;
  for (int y = 0; y < h; ++y)
  {
    for (int x = 0; x < w; ++x)
    {
      if (!a[static_cast<size_t>(y) * w + x])
        continue;
      ++total;
      bool near = false;
      for (int dy = -r; dy <= r && !near; ++dy)
      {
        for (int dx = -r; dx <= r && !near; ++dx)
        {
          const int xx = x + dx;
          const int yy = y + dy;
          near = xx >= 0 && yy >= 0 && xx < w && yy < h && b[static_cast<size_t>(yy) * w + xx];
        }
      }
      found += near;
    }
  }
  return total ? static_cast<float>(found) / static_cast<float>(total) : 1.0f;
}

int Off(const uint8_t* p, uint32_t rgb)
{
  int most = 0;
  for (int k = 0; k < 3; ++k)
    most = std::max(most, std::abs(p[k] - static_cast<int>((rgb >> (16 - 8 * k)) & 255)));
  return most;
}

int Off(const uint8_t* p, const uint8_t* q)
{
  return std::max({std::abs(p[0] - q[0]), std::abs(p[1] - q[1]), std::abs(p[2] - q[2])});
}

struct Score
{
  float lines = 0.0f;
  float ink = 0.0f;
  float fill = 1.0f;
};

Score Compare(const Image& ours, const Image& ref, const Mask& keep)
{
  const int w = ours.w;
  const int h = ours.h;
  const auto bright = [](const uint8_t* p) { return std::min({p[0], p[1], p[2]}) >= 168; };
  const auto ink = [](const uint8_t* p) { return Off(p, BACKGROUND) >= 48; };
  Score score;
  const Mask lines_ours = MaskOf(ours, keep, bright);
  const Mask lines_ref = MaskOf(ref, keep, bright);
  score.lines = std::min(Covered(lines_ref, lines_ours, w, h, NEAR_PX), Covered(lines_ours, lines_ref, w, h, NEAR_PX));
  const Mask ink_ours = MaskOf(ours, keep, ink);
  const Mask ink_ref = MaskOf(ref, keep, ink);
  score.ink = std::min(Covered(ink_ref, ink_ours, w, h, NEAR_PX), Covered(ink_ours, ink_ref, w, h, NEAR_PX));

  size_t total = 0;  // the filled pixels, in either picture
  size_t missed = 0;
  for (int y = 0; y < h; ++y)
  {
    for (int x = 0; x < w; ++x)
    {
      if (!keep[static_cast<size_t>(y) * w + x])
        continue;
      // Only inside a fill: where our pixel and its eight neighbours are one colour.
      const uint8_t* here = ours.At(x, y);
      bool flat = true;
      int best = 255;
      for (int dy = -1; dy <= 1; ++dy)
      {
        for (int dx = -1; dx <= 1; ++dx)
        {
          const int xx = std::clamp(x + dx, 0, w - 1);
          const int yy = std::clamp(y + dy, 0, h - 1);
          flat = flat && Off(here, ours.At(xx, yy)) < FILL_OFF;
          best = std::min(best, Off(here, ref.At(xx, yy)));
        }
      }
      if (!flat || (Off(here, BACKGROUND) < FILL_OFF && Off(ref.At(x, y), BACKGROUND) < FILL_OFF))
        continue;
      ++total;
      missed += best >= FILL_OFF;
    }
  }
  score.fill = total ? static_cast<float>(missed) / static_cast<float>(total) : 1.0f;
  return score;
}

// Draws the menu picture as pads.py's menu-<stem>.png and compares it with it.
void ComparePicture(const std::string& dir, const char* stem, PadKind kind, PadProfile profile,
                    bool verbose)
{
  const std::string name = std::string("menu-") + stem + (profile == PadProfile::Quest ? "-quest" : "");
  Image ref;
  if (!ReadPNG(dir + "/" + name + ".png", &ref))
  {
    CHECK(!"reference picture read");
    return;
  }
  Kit kit(MENU_PX_PER_DP);
  Canvas canvas;
  canvas.Init(static_cast<int>(std::lround((MENU_AREA_W_DP + 2.0f * MENU_MARGIN_DP) * MENU_PX_PER_DP)),
              static_cast<int>(std::lround((MENU_AREA_H_DP + 2.0f * MENU_MARGIN_DP) * MENU_PX_PER_DP)));
  canvas.Clear(Rgb(BACKGROUND));
  const Rect area{MENU_MARGIN_DP, MENU_MARGIN_DP, MENU_MARGIN_DP + MENU_AREA_W_DP,
                  MENU_MARGIN_DP + MENU_AREA_H_DP};
  std::vector<DrawnText> texts;
  kit.RecordText(&texts);
  DrawPad(&kit, &canvas, area, kind, DefaultPadLabels(kind, profile));
  kit.RecordText(nullptr);
  const Image ours = FromCanvas(canvas);
  if (ref.w != ours.w || ref.h != ours.h)
  {
    std::printf("%s: reference is %d x %d, ours %d x %d\n", name.c_str(), ref.w, ref.h, ours.w, ours.h);
    CHECK(ref.w == ours.w && ref.h == ours.h);
    return;
  }

  // Everything but the text (dp boxes, cap height to baseline, grown for descenders).
  Mask keep(static_cast<size_t>(ours.w) * ours.h, 1);
  for (const DrawnText& t : texts)
  {
    if (verbose)
      std::printf("  text '%s' at %.2f..%.2f, %.2f..%.2f dp\n", t.text.c_str(), t.box.x0, t.box.x1, t.box.y0, t.box.y1);
    const int x0 = std::max(0, static_cast<int>((t.box.x0 - 6.0f) * MENU_PX_PER_DP));
    const int x1 = std::min(ours.w, static_cast<int>(std::ceil((t.box.x1 + 6.0f) * MENU_PX_PER_DP)));
    const int y0 = std::max(0, static_cast<int>((t.box.y0 - 6.0f) * MENU_PX_PER_DP));
    const int y1 = std::min(ours.h, static_cast<int>(std::ceil((t.box.y1 + 8.0f) * MENU_PX_PER_DP)));
    for (int y = y0; y < y1; ++y)
      std::fill(keep.begin() + static_cast<size_t>(y) * ours.w + x0, keep.begin() + static_cast<size_t>(y) * ours.w + x1, 0);
  }

  const Score score = Compare(ours, ref, keep);
  std::printf("%-24s lines %.4f  ink %.4f  fill %.4f\n", name.c_str(), score.lines, score.ink, score.fill);
  CHECK(score.lines >= MIN_MATCH);
  CHECK(score.ink >= MIN_MATCH);
  CHECK(score.fill <= MAX_FILL_MISS);
}
}  // namespace

int main(int argc, char** argv)
{
  for (const PadKind kind : {PadKind::DualShock, PadKind::DualShockHome, PadKind::Psp})
  {
    for (const PadProfile profile : {PadProfile::Frame, PadProfile::Quest})
    {
      const PadLabels labels = DefaultPadLabels(kind, profile);
      for (int i = 0; i < static_cast<int>(PadControl::Count); ++i)
      {
        const auto control = static_cast<PadControl>(i);
        const bool has = PadHasControl(kind, control);
        CHECK(has == !labels[control].empty());
        CHECK(has == (std::string(PadActionOf(kind, control)) != ""));
      }
    }
  }
  CHECK(std::string(PadActionOf(PadKind::DualShock, PadControl::Centre)) == "Analog");
  CHECK(std::string(PadActionOf(PadKind::DualShockHome, PadControl::Centre)) == "PS Button");
  CHECK(DefaultPadLabels(PadKind::Psp, PadProfile::Quest)[PadControl::Select] == "Right Stick click");
  CHECK(DefaultPadLabels(PadKind::DualShock, PadProfile::Quest)[PadControl::L2] == "Left Grip");
  CHECK(DefaultPadLabels(PadKind::DualShock, PadProfile::Frame)[PadControl::Select] == "View");

  // pads.py --check in the menu's area.
  {
    Kit kit(MENU_PX_PER_DP);
    const Rect area{MENU_MARGIN_DP, MENU_MARGIN_DP, MENU_MARGIN_DP + MENU_AREA_W_DP,
                    MENU_MARGIN_DP + MENU_AREA_H_DP};
    const Rect picture{0.0f, 0.0f, MENU_AREA_W_DP + 2.0f * MENU_MARGIN_DP,
                       MENU_AREA_H_DP + 2.0f * MENU_MARGIN_DP};
    for (const PadKind kind : {PadKind::DualShock, PadKind::DualShockHome, PadKind::Psp})
    {
      for (const PadProfile profile : {PadProfile::Frame, PadProfile::Quest})
      {
        const std::vector<std::string> problems =
            CheckPadLayout(&kit, area, picture, kind, DefaultPadLabels(kind, profile));
        for (const std::string& problem : problems)
        {
          std::printf("layout, kind %d, profile %d: %s\n", static_cast<int>(kind),
                      static_cast<int>(profile), problem.c_str());
        }
        CHECK(problems.empty());
      }
    }
  }

  // The VR menu's Controls picture (menu_panel.cpp PadPictureArea: the pane's width under Edit
  // Controls' place, 692 x 292 dp as the mock runs log it): pads.py's checks, and the controller
  // drawn at least 1.5 dp a unit (0.54 in Azahar's 502 dp left of Edit Controls' column, the
  // Under label on the body).
  {
    Kit kit(MENU_PX_PER_DP);
    const Rect area{112.0f, 180.0f, 804.0f, 472.0f};
    const Rect picture{area.x0 - 8.0f, area.y0 - 8.0f, area.x1 + 8.0f, area.y1 + 8.0f};
    for (const PadKind kind : {PadKind::DualShock, PadKind::DualShockHome, PadKind::Psp})
    {
      for (const PadProfile profile : {PadProfile::Frame, PadProfile::Quest})
      {
        const PadLabels labels = DefaultPadLabels(kind, profile);
        const std::vector<std::string> problems = CheckPadLayout(&kit, area, picture, kind, labels);
        for (const std::string& problem : problems)
        {
          std::printf("menu layout, kind %d, profile %d: %s\n", static_cast<int>(kind),
                      static_cast<int>(profile), problem.c_str());
        }
        CHECK(problems.empty());
        CHECK(PadScale(&kit, area, kind, labels) >= 1.5f);
      }
    }
    // Left of Edit Controls' column (Azahar's area: 12 dp left of the button, from the picture's
    // top, 502 dp wide): the Under label off the body.
    const float edit_w = std::min(200.0f, kit.TextWidth(Type::Label, "Edit Controls") + 82.0f);
    const Rect narrow{112.0f, 100.0f, 804.0f - edit_w - 12.0f, 472.0f};
    const Rect narrow_picture{narrow.x0 - 8.0f, narrow.y0 - 8.0f, narrow.x1 + 8.0f, narrow.y1 + 8.0f};
    for (const std::string& problem :
         CheckPadLayout(&kit, narrow, narrow_picture, PadKind::DualShock,
                        DefaultPadLabels(PadKind::DualShock, PadProfile::Frame)))
    {
      CHECK(problem != "label Analog touches the body");
    }
  }

  // DrawPadLinks: a lit and an unlit line out to the right of the drawing, and the D-Pad's dot on
  // its arm. The highlight: DrawPad with Cross lit only turns pixels bluer (kPrimary is the only
  // blue token: B - R 0x5D, the others 0x04 to 0x0C).
  {
    Kit kit(MENU_PX_PER_DP);
    const Rect area{100.0f, 40.0f, 400.0f, 240.0f};
    const auto draw = [&](const std::vector<PadLink>& links) {
      Canvas canvas;
      canvas.Init(900, 450);
      canvas.Clear(Rgb(BACKGROUND));
      DrawPadLinks(&kit, &canvas, area, PadKind::DualShock, links);
      return FromCanvas(canvas);
    };
    const auto at = [](const Image& image, float x_dp, float y_dp) {
      return image.At(static_cast<int>(x_dp * MENU_PX_PER_DP), static_cast<int>(y_dp * MENU_PX_PER_DP));
    };
    PadLink lit;
    lit.control = PadControl::Cross;
    lit.x = 560.0f;
    lit.y = 100.0f;
    lit.lit = true;
    PadLink unlit;
    unlit.control = PadControl::L1;
    unlit.x = 560.0f;
    unlit.y = 20.0f;
    const Image links = draw({lit, unlit});
    // Both lines end at their points, past the drawing (which ends at area.x1 = 400 dp).
    const auto near = [&](const Image& image, float x_dp, float y_dp, uint32_t rgb) {
      int best = 255;
      for (float dy = -1.0f; dy <= 1.0f; dy += 0.5f)
      {
        for (float dx = -1.0f; dx <= 1.0f; dx += 0.5f)
          best = std::min(best, Off(at(image, x_dp + dx, y_dp + dy), rgb));
      }
      return best;
    };
    CHECK(near(links, lit.x, lit.y, Tok::kPrimary) < 24);
    CHECK(near(links, unlit.x, unlit.y, Tok::kOutline) < 24);
    CHECK(near(draw({}), lit.x, lit.y, BACKGROUND) == 0);

    PadLink centre;
    centre.control = PadControl::DPad;
    centre.x = 20.0f;
    centre.y = 400.0f;
    PadLink arm = centre;
    arm.arm_y = -1.0f;
    const Image a = draw({centre});
    const Image b = draw({arm});
    CHECK(a.rgb != b.rgb);

    const Rect menu{MENU_MARGIN_DP, MENU_MARGIN_DP, MENU_MARGIN_DP + MENU_AREA_W_DP,
                    MENU_MARGIN_DP + MENU_AREA_H_DP};
    const auto pad = [&](int highlight) {
      Canvas canvas;
      canvas.Init(1056, 588);
      canvas.Clear(Rgb(BACKGROUND));
      DrawPad(&kit, &canvas, menu, PadKind::Psp, DefaultPadLabels(PadKind::Psp, PadProfile::Frame), highlight);
      return FromCanvas(canvas);
    };
    const Image plain = pad(-1);
    const Image cross = pad(static_cast<int>(PadControl::Cross));
    size_t changed = 0;
    size_t primary = 0;
    for (int y = 0; y < plain.h; ++y)
    {
      for (int x = 0; x < plain.w; ++x)
      {
        if (Off(plain.At(x, y), cross.At(x, y)) == 0)
          continue;
        ++changed;
        const auto blue = [](const uint8_t* p) { return p[2] - p[0]; };
        primary += blue(cross.At(x, y)) > blue(plain.At(x, y));
      }
    }
    CHECK(changed > 100);
    CHECK(primary == changed);
  }

  if (argc < 2)
  {
    std::printf("no reference directory given: pictures not compared\n");
  }
  else if (FILE* fp = std::fopen((std::string(argv[1]) + "/menu-psp.png").c_str(), "rb"); !fp)
  {
    std::printf("no %s/menu-psp.png: pictures not compared (pads.py writes them)\n", argv[1]);
  }
  else
  {
    std::fclose(fp);
    const bool verbose = argc > 2 && std::string(argv[2]) == "-v";
    for (const PadProfile profile : {PadProfile::Frame, PadProfile::Quest})
    {
      ComparePicture(argv[1], "dualshock-ps2", PadKind::DualShock, profile, verbose);
      ComparePicture(argv[1], "dualshock-ps3", PadKind::DualShockHome, profile, verbose);
      ComparePicture(argv[1], "psp", PadKind::Psp, profile, verbose);
    }
  }
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
