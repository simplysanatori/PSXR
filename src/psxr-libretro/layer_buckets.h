// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// LayerBuckets: a 2D game's draws sorted into up to eight Diorama layers (WAVE2-CONTRACT.md "Layers").
// Standalone: no emulator or libretro types, so PSXR's PS1 core and Boto VR (Dolphin) share it as is.
//
// How it works:
// - The renderer calls AddDraw for every draw in the order the game makes them. It gets back a group id
//   (1..kMaxGroups) right away and tags the draw's pixels with it (a per-pixel id image next to VRAM or the
//   EFB). At the shown frame it looks each pixel's group up in GroupTable() and puts the pixel in that layer.
//   Pixels keep the group of whatever drew them last, so double buffering and repeated frames just work.
// - A group is one kind of draw: same texture key (page + palette), same shape (sprite or polygon), same
//   blending, and the same run of it in the frame. A new run starts when something other than tiles was drawn
//   since that kind's last draw (the tileset, then sprites, then the tileset again for the near plane: two
//   groups; tiles of one picture with their palettes mixed: one run each). Groups live across frames, so a
//   group's layer is the draw's bucket; after its first kSettleFrames frames it only changes after
//   kHysteresisFrames frames that all want the same new one.
// - EndFrame (at the game's flip) looks at each group's frame: where it was drawn, how much of the screen it
//   covered, where in the draw order it started, whether it held still.
//     backdrop: the leading groups that make up the whole screen (a clear, a sky, a picture in big tiles);
//     planes: groups in tiles or big pieces covering a good part of the screen (a run of such groups whose draws
//       interleave is one plane), and anything else that isn't a sprite; far to near by draw order (or by depth
//       when the console gives one, or by scroll speed when every plane has one: slower is farther), in three
//       tiers. A wall with a window in it is a plane too, and a floor's strip of tiles goes with the wall on it. Two
//       planes with a character between them (the wall he passes, the ground in front of his feet) never share a tier
//       while another one is free, and a new small plane gives way to the big ones that were there;
//     sprites: textured pieces that aren't tiled across the screen, and a picture in tiles that covers less than
//       a plane (a portrait in 16x16 tiles); they stand on the last plane drawn before them and get its depth
//       plus kSpriteLift; a piece inside a sprite drawn before it is part of it;
//     HUD: held to an edge (in the band along it, not reaching far in): untextured boxes holding still, anything
//       inside a box (its frame and text), the window a HUD piece sits in, and standalone rows of small draws
//       (glyphs, digits, icons) that hold still and were never seen walking about (a character standing at the
//       edge isn't one); a textured picture at an edge is scenery. And only what comes after the whole scene:
//       a candidate with an opaque piece of the middle of the scene drawn after it is the scene. Wide planes are
//       never HUD: Azahar's By Role mistake (it marked wide static planes as HUD).
//   Once settled, a piece of a picture keeps being a plane or a sprite, and planes and sprites keep their tier
//   while the frame allows: panning changes where things are, not what a texture is.
// - Semi-transparent draws over most of the screen (fades, glows, fog) make no claim (kNoClaim): their pixels
//   keep the group below them, or one fade would flatten the whole picture into one layer. A fade drawn in
//   pieces makes no claim from its second frame on.
// - What stays on the screen stays in the picture: many games draw a text box, its text or a whole menu once and
//   leave it in the frame buffer. With Draw::target and EndFrame(buffer) the buckets keep a coarse map of which
//   groups may still have pixels where (16x16 cells of the console's memory). In a frame that draws only a part of
//   the screen, the groups still there count with the place in the order they had, so a lone cursor isn't taken
//   for the scene and text keeps the layer of its box; a group still on the screen keeps its id, and VisibleLayers
//   says which layers the shown picture needs.
// - A HUD box, its frame and its text are one thing: what is drawn in or right around a box gets groups of its own
//   for that box (the same font or frame texture is used all over the screen) and always its layer.
// - 3D pieces in a 2D game (a castle turning behind the tiles, a gear) are one group per run, whatever their
//   textures: big ones are a plane, small ones stand on the plane before them. Never the HUD. See-through ones before
//   the first opaque piece are apart (clouds behind the castle's tower), and part of the backdrop when they cover it.
// - Decisions are made in integers (pixels, permille), so x86_64 and aarch64 give the same buckets.
//
// Layer ids are fixed by role, back to front, and are what the host's router indexes by:
//   0 backdrop, 1 far plane, 2 its sprites, 3 middle plane, 4 its sprites, 5 near plane, 6 its sprites, 7 HUD.

#pragma once

#include <cstdint>
#include <memory>

namespace LayerBuckets {

constexpr int kMemoryWidth = 1024; // console memory the targets are in (PS1 VRAM; an EFB fits too)
constexpr int kMemoryHeight = 512;
constexpr int kMaxLayers = 8;
constexpr int kMaxGroups = 254;   // group ids 1..254
constexpr uint8_t kNoGroup = 0;   // a pixel no draw has tagged: backdrop
constexpr uint8_t kNoClaim = 255; // the draw keeps the ids below it: don't write its pixels' id
constexpr int kHysteresisFrames = 15; // frames a settled group must want a new layer before it moves
constexpr int kSettleFrames = 24;      // a new group follows its proposal this long (no hysteresis yet)
constexpr int kSettleHold = 4;         // ...once it is the same this many frames
constexpr float kSpriteLift = 0.05f;

enum Layer : uint8_t
{
  kBackdrop = 0,
  kFarPlane = 1,
  kFarSprites = 2,
  kMidPlane = 3,
  kMidSprites = 4,
  kNearPlane = 5,
  kNearSprites = 6,
  kHud = 7,
};

// The same bits as RETRO_PSXR_LAYER_*.
enum Flags : uint32_t
{
  kFlagBackdrop = 1u << 0,
  kFlagHud = 1u << 1,
  kFlagSprite = 1u << 2,
};

enum class Projection : uint8_t
{
  Ortho,
  Perspective,
};

enum class Kind : uint8_t
{
  Polygon, // a triangle or quad
  Sprite,  // a screen-aligned rectangle (PS1 sprites and rects, 2D quads)
  Line,
  Fill,    // a VRAM/EFB fill or clear
  Upload,  // pixels written straight to the frame (CPU upload, VRAM copy into the shown area)
};

/// Screen pixels of the frame the draw goes to, half-open: x0 <= x < x1.
struct Rect
{
  int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

struct Draw
{
  uint32_t index = 0;                 // draw order in this frame, from 0
  Kind kind = Kind::Polygon;
  Projection projection = Projection::Ortho;
  bool has_z = false;                 // the console gives a depth (PS1 doesn't)
  float z_min = 0.0f, z_max = 0.0f;   // 0 near .. 1 far, when has_z
  uint64_t texture_key = 0;           // 0: untextured
  bool semi_transparent = false;      // blended with what is below
  bool offscreen = false;             // drawn somewhere not shown (render to texture): no claim, not counted
  Rect rect;                          // screen pixels, not clipped (the buckets clip it; a tile's size counts)
  bool has_target = false;            // target is set
  Rect target;                        // where its pixels go in the console's memory (kMemoryWidth x kMemoryHeight),
                                      // clipped to the drawing area
  bool solid = true;                  // fills its rect (a triangle doesn't)
  bool has_scroll = false;            // scroll since the last frame is known (a background layer's scroll)
  int32_t scroll_dx = 0, scroll_dy = 0;
};

struct LayerInfo
{
  uint8_t id;
  float depth_norm; // 0 back .. 1 front
  uint32_t flags;
};

/// The fixed depth and flags of each layer id.
LayerInfo DescribeLayer(int id);

struct Stats
{
  uint32_t frames = 0;
  uint32_t groups_live = 0;      // groups seen in the last frame
  uint32_t bucket_changes = 0;   // a settled group's layer changed (after hysteresis), since Reset
  uint32_t settle_changes = 0;   // a new group's layer changed in its first kSettleFrames frames
  uint32_t evictions = 0;        // groups dropped to make room
  uint32_t no_claim_draws = 0;   // last frame
  uint32_t kept_groups = 0;      // last frame: groups counted that an earlier frame drew
  uint32_t draws = 0;            // last frame
};

class Buckets
{
public:
  Buckets();

  /// Forget every group (a new game, a state load).
  void Reset();

  /// The size of the screen the draws' rects are in (the game's drawing area, console pixels).
  void BeginFrame(int32_t screen_width, int32_t screen_height);

  /// Call for every draw, in order. Returns its group (1..kMaxGroups) or kNoClaim. The group's layer is
  /// GroupLayer(group) right away (the last frame's decision) and after EndFrame.
  uint8_t AddDraw(const Draw& draw);

  /// The frame is done (the game flipped): bucket this frame's groups. `buffer`: where in the console's memory the
  /// frame was drawn; what other frames left there counts too, when this one drew only a part of it. A frame with
  /// no draws changes nothing (once what is on the screen has settled).
  void EndFrame(const Rect* buffer = nullptr);

  /// Pixels written straight to memory outside any frame (an upload), or a copy: keeps the map of what is where.
  void Overwrite(const Rect& target);
  void Copy(const Rect& from, int32_t to_x, int32_t to_y);

  /// Layers the picture at `shown` may have pixels in (bit per id; the backdrop always).
  uint32_t VisibleLayers(const Rect& shown);

  /// Layer id of a group (kNoGroup: backdrop). For kNoClaim: kBackdrop, but such pixels never carry it.
  uint8_t GroupLayer(uint8_t group) const { return m_table[group]; }

  /// 256 entries, group id -> layer id: what the split pass looks pixels up in.
  const uint8_t* GroupTable() const { return m_table; }

  /// Layers that some group seen in the last `within_frames` frames is in (bit per id; the backdrop always), so
  /// the sender can leave empty ones out.
  uint32_t UsedLayers(uint32_t within_frames = 0xFFFFFFFFu) const;

  const Stats& GetStats() const { return m_stats; }

  /// For tuning: with SetExplain(true), Explain() is the last EndFrame's groups, one line each (what they were
  /// seen as and the layer they were proposed for).
  void SetExplain(bool on);
  const char* Explain() const;

  ~Buckets();
  Buckets(const Buckets&) = delete;
  Buckets& operator=(const Buckets&) = delete;

private:
  struct Group;
  struct FrameGroup;
  struct Impl;
  void Commit(uint8_t g, uint8_t proposed);
  bool AddKept(const Rect& buffer);

  std::unique_ptr<Impl> m;
  uint8_t m_table[256];
  Stats m_stats;
};

} // namespace LayerBuckets
