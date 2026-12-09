// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// padart_dump OUT_DIR: writes the Controls tab's controller pictures at the menu's size, the same
// size as assets/pads/pads.py's menu-*.png: 1.5 px per dp, a 672 x 360 dp area with 16 dp around it, on
// kSurface. menu-dualshock-ps1, -ps2, -ps3 and menu-psp, each with and without -quest. The placeholder drawing for now.
#include <zlib.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "vr/padart/pad_art.h"

namespace
{
using namespace FrameXr::Menu;
using namespace PSXR::VR::UI;

constexpr float MENU_PX_PER_DP = 1.5f;
constexpr float MENU_AREA_W_DP = 672.0f;
constexpr float MENU_AREA_H_DP = 360.0f;
constexpr float MENU_MARGIN_DP = 16.0f;

void PutBE32(std::vector<uint8_t>& out, uint32_t v)
{
  out.push_back(static_cast<uint8_t>(v >> 24));
  out.push_back(static_cast<uint8_t>(v >> 16));
  out.push_back(static_cast<uint8_t>(v >> 8));
  out.push_back(static_cast<uint8_t>(v));
}

void PutChunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data)
{
  PutBE32(out, static_cast<uint32_t>(data.size()));
  const size_t start = out.size();
  out.insert(out.end(), type, type + 4);
  out.insert(out.end(), data.begin(), data.end());
  PutBE32(out, static_cast<uint32_t>(crc32(0, out.data() + start, static_cast<uInt>(out.size() - start))));
}

// RGB8 PNG from the canvas's pixels (R in the low byte).
bool WritePNG(const std::string& path, const Canvas& canvas)
{
  const unsigned w = static_cast<unsigned>(canvas.w);
  const unsigned h = static_cast<unsigned>(canvas.h);
  std::vector<uint8_t> raw;
  raw.reserve((w * 3 + 1) * h);
  for (unsigned y = 0; y < h; y++)
  {
    raw.push_back(0);
    for (unsigned x = 0; x < w; x++)
    {
      const uint32_t px = canvas.px[static_cast<size_t>(y) * w + x];
      raw.push_back(static_cast<uint8_t>(px));
      raw.push_back(static_cast<uint8_t>(px >> 8));
      raw.push_back(static_cast<uint8_t>(px >> 16));
    }
  }
  uLongf zsize = compressBound(static_cast<uLong>(raw.size()));
  std::vector<uint8_t> z(zsize);
  if (compress2(z.data(), &zsize, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK)
    return false;
  z.resize(zsize);

  std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  std::vector<uint8_t> ihdr;
  PutBE32(ihdr, w);
  PutBE32(ihdr, h);
  ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
  PutChunk(png, "IHDR", ihdr);
  PutChunk(png, "IDAT", z);
  PutChunk(png, "IEND", {});

  FILE* fp = std::fopen(path.c_str(), "wb");
  if (!fp)
    return false;
  const bool ok = std::fwrite(png.data(), 1, png.size(), fp) == png.size();
  std::fclose(fp);
  return ok;
}
}  // namespace

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::fprintf(stderr, "usage: padart_dump OUT_DIR\n");
    return 2;
  }
  const std::string dir = argv[1];
  struct Variant
  {
    const char* name;
    PadKind kind;
  };
  const Variant variants[] = {{"dualshock-ps1", PadKind::DualShock},
                              {"dualshock-ps2", PadKind::DualShock},
                              {"dualshock-ps3", PadKind::DualShockHome},
                              {"psp", PadKind::Psp}};
  Kit kit(MENU_PX_PER_DP);
  int failures = 0;
  for (const PadProfile profile : {PadProfile::Frame, PadProfile::Quest})
  {
    for (const Variant& v : variants)
    {
      const float w_dp = MENU_AREA_W_DP + 2.0f * MENU_MARGIN_DP;
      const float h_dp = MENU_AREA_H_DP + 2.0f * MENU_MARGIN_DP;
      Canvas canvas;
      canvas.Init(static_cast<int>(w_dp * MENU_PX_PER_DP + 0.5f), static_cast<int>(h_dp * MENU_PX_PER_DP + 0.5f));
      canvas.Clear(Rgb(Tok::kSurface));
      const Rect area{MENU_MARGIN_DP, MENU_MARGIN_DP, MENU_MARGIN_DP + MENU_AREA_W_DP,
                      MENU_MARGIN_DP + MENU_AREA_H_DP};
      const PadLabels labels = DefaultPadLabels(v.kind, profile);
      DrawPad(&kit, &canvas, area, v.kind, labels);
      const std::string path = dir + "/menu-" + v.name + (profile == PadProfile::Quest ? "-quest" : "") + ".png";
      if (!WritePNG(path, canvas))
      {
        std::fprintf(stderr, "failed to write %s\n", path.c_str());
        return 1;
      }
      std::printf("wrote %s (%d x %d)\n", path.c_str(), canvas.w, canvas.h);
    }
  }
  return failures ? 1 : 0;
}
