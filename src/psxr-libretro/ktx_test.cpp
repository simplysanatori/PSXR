// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0

// Unit tests for core/psxr_ktx.h (Optimize for Frame's textures). Exit code 0: all passed.

#include "core/psxr_ktx.h"

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using File = std::vector<std::uint8_t>;

static int s_failed = 0;
#define CHECK(x) \
  do \
  { \
    if (!(x)) \
    { \
      std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); \
      s_failed++; \
    } \
  } while (0)

static void Put(File& f, std::uint32_t v)
{
  for (int i = 0; i < 4; i++)
    f.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

static void Set(File& f, std::size_t at, std::uint32_t v)
{
  for (int i = 0; i < 4; i++)
    f[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
}

/// As ktx_encode.cpp writes it.
static File Make(std::uint32_t w, std::uint32_t h, std::uint32_t levels, const std::string& orientation = "S=r,T=d")
{
  File f = {0xAB, 'K', 'T', 'X', ' ', '1', '1', 0xBB, '\r', '\n', 0x1A, '\n'};
  std::string entry = std::string("KTXorientation") + '\0' + orientation + '\0';
  File kv;
  if (!orientation.empty())
  {
    Put(kv, static_cast<std::uint32_t>(entry.size()));
    kv.insert(kv.end(), entry.begin(), entry.end());
    kv.resize((kv.size() + 3) & ~std::size_t{3});
  }
  for (std::uint32_t v : {0x04030201u, 0u, 1u, 0u, 0x93B0u, 0x1908u, w, h, 0u, 0u, 1u, levels,
                          static_cast<std::uint32_t>(kv.size())})
    Put(f, v);
  f.insert(f.end(), kv.begin(), kv.end());
  for (std::uint32_t i = 0; i < levels; i++)
  {
    const std::uint32_t size = ((std::max(w >> i, 1u) + 3) / 4) * ((std::max(h >> i, 1u) + 3) / 4) * 16;
    Put(f, size);
    f.insert(f.end(), size, static_cast<std::uint8_t>(i + 1));
  }
  return f;
}

int main()
{
  {
    const File f = Make(66, 30, 1);
    const PSXRKtx::Picture p = PSXRKtx::Parse(f);
    CHECK(!p.error && p.width == 66 && p.height == 30);
    CHECK(p.pitch == 17 * 16 && p.blocks.size() == 17u * 8 * 16 && p.blocks.back() == 1);
  }
  {
    const File f = Make(64, 32, 7); // the PS2's has more levels: the full size is used
    const PSXRKtx::Picture p = PSXRKtx::Parse(f);
    CHECK(!p.error && p.blocks.size() == 16u * 8 * 16 && p.blocks.front() == 1 && p.blocks.back() == 1);
  }
  CHECK(!PSXRKtx::Parse(Make(1, 1, 1)).error);
  CHECK(!PSXRKtx::Parse(Make(16384, 4, 1)).error);

  // Files that aren't, or lie
  const auto bad = [](const std::function<void(File&)>& change) {
    File f = Make(64, 32, 1);
    change(f);
    return PSXRKtx::Parse(f).error != nullptr;
  };
  CHECK(PSXRKtx::Parse({}).error);
  CHECK(PSXRKtx::Parse(Make(64, 32, 1, "S=r,T=u")).error);
  CHECK(PSXRKtx::Parse(Make(64, 32, 1, "")).error);
  CHECK(PSXRKtx::Parse(Make(16388, 4, 1)).error);
  CHECK(PSXRKtx::Parse(Make(0, 4, 1)).error);
  CHECK(PSXRKtx::Parse(Make(64, 32, 8)).error); // more levels than there are
  CHECK(bad([](File& f) { f[1] = 'X'; }));
  CHECK(bad([](File& f) { Set(f, 12, 0x01020304); }));
  CHECK(bad([](File& f) { Set(f, 28, 0x93D0); })); // sRGB
  CHECK(bad([](File& f) { Set(f, 48, 2); }));      // an array
  CHECK(bad([](File& f) { Set(f, 52, 6); }));      // a cube
  CHECK(bad([](File& f) { Set(f, 56, 0); }));
  CHECK(bad([](File& f) { Set(f, 60, 0xFFFFFFF0u); })); // key/value data past the end
  CHECK(bad([](File& f) { Set(f, 64, 0xFFFFFFFFu); })); // an entry past the end
  CHECK(bad([](File& f) { Set(f, 64, 0); }));
  CHECK(bad([](File& f) { Set(f, 36, 16384); })); // bigger than what is there
  CHECK(bad([](File& f) { f.push_back(0); }));
  // Cut off anywhere
  const File whole = Make(64, 32, 3);
  for (std::size_t n = 0; n < whole.size(); n++)
    CHECK(PSXRKtx::Parse(std::span(whole).first(n)).error);

  std::printf("ktx_test: %s\n", s_failed ? "FAILED" : "ok");
  return s_failed ? 1 : 0;
}
