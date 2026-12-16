// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR: copied from Azahar VR src/frame_xr/input/screen_rig.h (release/v1.6.0-rc3 c00087c07), unchanged.

#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include "frame_xr/input/geometry.h"
#include "frame_xr/input/input_frame.h"
#include "frame_xr/input/types.h"

// AzaharFrame vrsize: the normal (not immersive) screens' size and the grip + D-pad nudge, with
// no OpenXR calls. Unit tested in src/tests/frame_xr/screen_rig.cpp.
//
// The normal screens are a pair: the top screen (1 m high at size 1, 2 m ahead to start) and
// the bottom one, which follows it. A grip on either moves both (mapper.h); while it holds them
// the stick of that hand moves them nearer or farther (up, down) and makes them bigger or
// smaller (right, left), and the D-pad turns them a small step about the head. The size is a
// scale, not a nearer screen: the top screen goes no nearer than 1 m, the bottom one is 0.5 m
// nearer than that, and a scale keeps both well away from the eyes.
// A bigger screen also gets less 3D depth (DepthScale).
namespace FrameXr::Input::ScreenRig {

/// The top screen's scale, times its normal size (1 m high).
inline constexpr float kMinScale = 0.5f;
/// The secondary screen's minimum scale (25% of its normal size).
inline constexpr float kMinSecondScale = 0.25f;
/// Up to 10x normal screen size (1000%) so users can scale screens as large as desired (e.g. pushed far back).
inline constexpr float kMaxScale = 10.0f;
/// Full stick sideways: the scale changes by e^(rate x seconds) (as the immersive screen's size).
inline constexpr float kScaleRate = 0.5f;
/// The top screen stays at least this far ahead (z), as when it is dragged.
inline constexpr float kNearestTopZ = -1.0f;
/// The bottom screen at scale 1 (CitraVR GameSurfaceLayer.cpp:125-139): 0.75 m below the top
/// screen's centre, 0.5 m nearer, tilted back 45 degrees.
inline constexpr float kBottomBelow = 0.75f;
inline constexpr float kBottomNearer = 0.5f;
inline constexpr float kBottomPitch = -0.785398163f;
/// Its height (a 3DS game's, and a GBA or Game Boy game's map).
inline constexpr float kBottomHeight = 0.5625f;
/// The top screen's half height at scale 1.
inline constexpr float kTopHalfHeight = 0.5f;
/// A DS game's screens are the same size. The second one is nearer when they are stacked: at this
/// scale it looks as large as the main one does.
inline constexpr float kEqualStackedScale = 0.82f;
/// One D-pad press turns the pair this far about the head (degrees).
inline constexpr float kNudgeStepDeg = 0.5f;
/// A nudge never takes the top screen further than this from straight ahead, either axis.
inline constexpr float kMaxNudgeAngleDeg = 60.0f;

float ClampScale(float scale);
float ClampSecondScale(float scale);
/// The scale after `dt` seconds of the stick at `stick_x` (-1..1; within `threshold` nothing).
float ScaleWithStick(float scale, float stick_x, float dt, float threshold);

/// The share of the 3D depth setting the game gets at this scale: 1 up to the normal size, then
/// 1 / scale, so the two eyes' pictures of a distant object stay as far apart in metres as at the
/// normal size (common/frame_vr_depth.h).
float DepthScale(float scale);

/// Where the bottom screen goes for the top screen's pose and scale, in the top screen's frame:
/// its top edge keeps its place just under the top screen's bottom edge, so a bigger top screen
/// never covers it, and it is 0.5 m nearer. Its own size does not change (it stays a touch
/// screen in reach of the beam). Heights as they stand (a turned DS screen's is its width):
/// `main_height` at scale 1. A taller second screen keeps the same top edge and reaches lower.
Vec3f BottomOffset(float scale, float main_height = 2.0f * kTopHalfHeight,
                   float second_height = kBottomHeight);
Posef BottomFromTop(const Posef& top, float scale, float main_height = 2.0f * kTopHalfHeight,
                    float second_height = kBottomHeight);

// ---- AzaharFrame layout: Screen Layout --------------------------------------------------------
//
// Where the second slot goes for the main one (Settings::values.vr_screen_layout):
// Stacked is BottomFromTop; Side by Side is the main slot turned about the viewer (the LOCAL
// origin's vertical axis) far enough that the second screen sits kSideGap to the right of it,
// at the same distance and height (vertically centred on the main screen), facing you as the
// main one does, not tilted back. The widths are the unswapped ones (the top screen in the main
// slot); swapped, the bottom screen in the main slot is narrower, so the gap only grows.

inline constexpr uint32_t kLayoutStacked = 0;
inline constexpr uint32_t kLayoutSideBySide = 1;
/// AzaharVR: the second screen on the free hand's wrist (immersive.cpp Screens); Stacked's place
/// here, which it has while it is in the main slot's stead (the screens swapped).
inline constexpr uint32_t kLayoutWrist = 2;
/// The gap between the main screen's right edge and the second screen's left edge, in metres.
inline constexpr float kSideGap = 0.1f;

/// "Stacked", "Side by Side", "Wrist".
const char* LayoutName(uint32_t layout);
/// "Screen Layout: Side by Side".
std::string LayoutToast(uint32_t layout);
/// The next layout.
uint32_t NextLayout(uint32_t layout);
/// Screen Gap (Settings::values.vr_screen_gap): the linked second screen's distance from the main
/// one in degrees, as a nominal number: kScreenGapDefaultDeg is the layout's own place (stacked
/// 0.25 m under the main screen's edge, 0.5 m nearer and tilted back; side by side kSideGap to its
/// right), more turns the second screen further away about the viewer by the difference, and less
/// brings it into the main screen's own plane (or cylinder), where 0 joins their edges
/// (PlaceLinked).
inline constexpr uint32_t kMaxScreenGapDeg = 20;
inline constexpr uint32_t kScreenGapDefaultDeg = 4;
/// What SecondFromMain turns the second screen by at this setting (0 up to the default).
float GapTurnDeg(float setting_deg);
/// 1: the screens are joined, 0: the layout's own place (or further), between: part of the way.
float JoinShare(float setting_deg);

/// The second slot's pose for the main slot's pose, scale and width and the second screen's
/// width (and their heights, as BottomOffset), `gap_deg` (GapTurnDeg) further away: down about
/// the viewer when stacked, to the right when side by side. It keeps its distance and its tilt.
Posef SecondFromMain(const Posef& main, float scale, float main_width, float second_width,
                     uint32_t layout, float main_height = 2.0f * kTopHalfHeight,
                     float second_height = kBottomHeight, float gap_deg = 0.0f);
/// The second screen's scale while it follows the main one (`equal`: ScreenMetrics::equal_screens).
float LinkedScale(bool equal, uint32_t layout);

/// Joined edges overlap by this much (metres), far less than a pixel, so rounding leaves no crack
/// between the two layers.
inline constexpr float kJoinOverlap = 0.00005f;
/// The same with one of them drawn into the projection layer, whose edge is rounded to that
/// layer's pixels: this much for each metre away (about 0.09 degrees, under the edge).
inline constexpr float kJoinOverlapProjected = 0.0015f;

/// The linked second screen: its pose, its size times the one at the layout's own place, and the
/// radius it is bent with (0: flat).
struct Linked {
    Posef pose;
    float size = 1.0f;
    float curve_radius = 0.0f;
};
/// What PlaceLinked goes by. Widths and heights as the screens are drawn and stand (swapped
/// screens each in the other's slot, a turned DS screen's width is its height).
struct LinkedIn {
    Posef main;
    float main_width = 0.0f, main_height = 0.0f;
    float main_curve_radius = 0.0f; ///< 0: flat
    Posef apart;                    ///< SecondFromMain
    float apart_width = 0.0f, apart_height = 0.0f;
    float join_size = 1.0f; ///< the second screen's size when joined, times the apart one
    float overlap = kJoinOverlap; ///< of the joined edges (metres)
    uint32_t layout = kLayoutStacked;
    float share = 0.0f; ///< JoinShare
};
/// At share 0 `apart` as it is. At 1 the second screen carries the main one on, in its plane or on
/// its cylinder, straight below it or straight right of it, centred and edge to edge. Between, the
/// edge of the second screen that is next to the main one goes straight from one place to the
/// other while the screen turns, bends and grows, and it is kept off the main one as you see them.
Linked PlaceLinked(const LinkedIn& in);
/// The top screen turned about the viewer (the LOCAL origin) by `right_steps` and `up_steps`
/// presses: its distance does not change and it faces the viewer. Nothing (no move) when that
/// would take it past kMaxNudgeAngleDeg or nearer than kNearestTopZ.
std::optional<Posef> NudgeTop(const Posef& top, int right_steps, int up_steps);

/// "Moved Right", "Moved Left", "Moved Up", "Moved Down".
const char* MovedToast(int right_steps, int up_steps);

// ---- AzaharFrame curve: Screen Curve ------------------------------------------------------
//
// The normal screens can be cylinder layers (XR_KHR_composition_layer_cylinder) instead of
// quads, bent about a vertical axis (their own +Y) so the sides come towards you. The setting
// (Settings::values.vr_screen_curve, global) is the angle the main screen's width spans: its
// radius is width / angle, so the arc is as long as the flat screen was wide and the picture
// keeps its shape and size. Only the screen in the main slot bends (the top screen, or the bottom
// one when swapped); the smaller one in the second slot always stays flat. At the step where
// the radius equals the distance, the centre of curvature is you. A cylinder layer's middle is at its pose's -Z, `radius` away: the pose
// is the screen's own, moved `radius` towards the viewer (CylinderFor), so the screen's place,
// the grip move, the size and the nudge all stay as they are for the flat screen.

/// The steps of grip + D-pad up and down and of the settings, in degrees (0 = flat): Off,
/// 15, 30, 45, 60, 75, 90 (CurveName).
inline constexpr std::array<uint32_t, 7> kCurveStepsDeg{0, 15, 30, 45, 60, 75, 90};
/// Never bent further than this (a value typed into the config).
inline constexpr uint32_t kMaxCurveDeg = 180;

/// The next step up (dir > 0) or down (dir < 0) from `deg`; a value between two steps goes to
/// the next one that way. At the ends it stays.
uint32_t StepCurve(uint32_t deg, int dir);
/// "Off", "15°" and so on up to "90°" for the steps; a value between steps (typed into
/// the config) has the label of the nearest one.
const char* CurveName(uint32_t deg);
/// "Screen Curve: 45°".
std::string CurveToast(uint32_t deg);
/// The radius that bends a screen `width` wide by `deg` degrees (arc length = width); 0 = flat.
float CurveRadius(float width, uint32_t deg);
/// Sets curve_radius for `deg`: the screen in the main slot bends (0 leaves it flat), the one in
/// the second slot is flat (unless it carries the main one on: Linked::curve_radius).
void ApplyCurve(PanelQuad& main, PanelQuad& secondary, uint32_t deg);

/// What a cylinder layer needs to show a screen of this size bent with this radius.
struct Cylinder {
    Posef pose;
    float radius = 0.0f;
    float central_angle = 0.0f; ///< radians: width / radius
    float aspect_ratio = 1.0f;  ///< width / height of the arc, as the flat screen
};
Cylinder CylinderFor(const Posef& screen, float width, float height, float radius);

/// Where a point `right` metres along a screen from its middle is, facing as the screen does there.
Posef Along(const Posef& screen, float right, float radius);

// ---- AzaharFrame move: Detach Screens ---------------------------------------------------------
//
// Settings::values.vr_move_screens (global, read every frame): 0 Off, the second slot follows the
// main one (SecondFromMain) and a grip on either moves both, the main slot turned and tilted
// about you as above; 1 Secondary, the main slot as in Off and the second slot free; 2 Both, both
// slots free. A free slot is moved as the stats panel In Front is (vis/stats_place.h): a grip
// carries it round you on the sphere it is on (FreeGrab), it faces you, and that hand's stick
// sets its distance (FreeDistance) and size; the D-pad left and right turn it about you
// (NudgeFree). Each slot has its own scale (the second one too, kMinScale to kMaxScale, times its
// normal size). The slots are slots: swapped, the second slot holds the top screen.
//
// The second slot keeps a pose of its own (Slots::second_free) from the first grab in a detached
// mode (Detach) until it is linked again (Relink): by the reset, by Off, by a new Screen Layout.

inline constexpr uint32_t kDetachOff = 0;
inline constexpr uint32_t kDetachOther = 1;
inline constexpr uint32_t kDetachBoth = 2;
/// A free slot is kept this far from the eyes (metres).
inline constexpr float kFreeMinDistance = 0.5f;
inline constexpr float kFreeMaxDistance = 30.0f;
/// A free slot's middle goes no further up or down than this, seen from the eyes (degrees).
inline constexpr float kFreeMaxPitchDeg = 75.0f;

/// 0, 1 or 2 (a larger value typed into the config is Both).
uint32_t ClampDetach(uint32_t mode);
/// "Off", "Secondary", "Both".
const char* DetachName(uint32_t mode);
/// "Detach Screens: Secondary".
std::string DetachToast(uint32_t mode);
/// A grip moves this slot freely in `mode` (else as the pair, Off).
bool SlotFree(uint32_t mode, bool main_slot);

/// The placement of the two slots, without sizes in metres (app.cpp ScreenPlacement holds them).
struct Slots {
    Posef main{Quatf{}, Vec3f{0.0f, 0.0f, -2.0f}};
    float main_scale = 1.0f;
    /// The second slot has a pose of its own (else it follows the main one by the layout).
    bool second_free = false;
    Posef second{};
    float second_scale = 1.0f;
};

/// The second slot follows the main one again, at 1.0x.
void Relink(Slots& s);
/// A grab starts in `mode`: in Secondary and Both the second slot stops following the main one and
/// keeps `linked_second` and `linked_scale`, as it is drawn now. Nothing in Off or when it already
/// is free. True when it changed.
bool Detach(Slots& s, uint32_t mode, const Posef& linked_second, float linked_scale = 1.0f);
/// The slots as they may be in `mode`: in Off the second one follows the main one; outside Both
/// a main slot that the Off grip cannot move (nearer than kNearestTopZ ahead: moved round you in
/// Both) goes back to its default place, at its own scale. Scales clamped.
Slots ForMode(Slots s, uint32_t mode);

/// A grip holding a free slot: it keeps its distance from the eyes and the angle between the
/// beam's point and its middle as seen from them (as Vis::StatsGrab).
class FreeGrab {
public:
    /// The grip closed (or the slot moved under the hand) with the beam `ray`.
    void Begin(const Vec3f& eye, const Posef& slot, const Ray& ray);
    /// Each frame while held: the direction its middle goes in for this beam at `distance`.
    Vec3f Direction(const Vec3f& eye, const Ray& ray, float distance) const;

private:
    float yaw_offset_ = 0.0f, pitch_offset_ = 0.0f;
};
/// The pose `distance` along `dir` from `eye`, facing the eye.
Posef FreePose(const Vec3f& eye, const Vec3f& dir, float distance);
/// The distance after this frame's stick (`delta_z` as PanelCommands::top_depth_delta_z:
/// negative = further away), kept in [kFreeMinDistance, kFreeMaxDistance].
float FreeDistance(float distance, float delta_z);
/// A free slot turned about the vertical through the eyes by `right_steps` presses of
/// kNudgeStepDeg, facing the eyes.
Posef NudgeFree(const Posef& slot, const Vec3f& eye, int right_steps);

// ---- AzaharFrame move: the per-game file (screen-placement.txt in the user directory) ---------
//
// Lines "<title id, 16 hex digits> main|second <x> <y> <z> <qx> <qy> <qz> <qw> <scale>" (LOCAL
// space, metres); '#' starts a comment. "main" is the main slot, "second" the second slot when it
// has a pose of its own. A game with no "main" line starts at the defaults. Broken lines are kept
// out (and dropped when saving).
class PlacementFile {
public:
    void Parse(const std::string& text);
    std::string Format() const;
    std::optional<Slots> Get(uint64_t title_id) const;
    /// The second slot is written only when it is free.
    void Set(uint64_t title_id, const Slots& slots);
    void Erase(uint64_t title_id);
    std::size_t Size() const {
        return entries_.size();
    }

private:
    struct Slot {
        Posef pose;
        float scale = 1.0f;
    };
    struct Entry {
        std::optional<Slot> main;
        std::optional<Slot> second;
    };
    std::map<uint64_t, Entry> entries_;
};

/// The D-pad while a grip holds a screen (the normal pair or the immersive screen). While
/// `holding`, the D-pad never reaches the game; a direction pressed then stays away from it until
/// it is let go, even after the grip. A press is one step, and held it repeats.
class DpadNudger {
public:
    static constexpr int64_t kRepeatDelayNs = 400'000'000;
    static constexpr int64_t kRepeatNs = 100'000'000;

    struct Steps {
        int right = 0;
        int up = 0;
        /// AzaharFrame curve: the new presses of up (+1) and down (-1) only, without repeats.
        int up_presses = 0;
        bool Any() const {
            return right != 0 || up != 0;
        }
    };

    /// One frame (in.time_ns): clears the D-pad in `in` as above; returns this frame's steps
    /// (none unless `holding`).
    Steps Filter(InputFrame& in, bool holding);
    void Reset();

private:
    struct Dir {
        bool down = false;
        bool swallowed = false;
        int64_t next_ns = 0;
    };
    std::array<Dir, 4> dirs_{}; ///< right, left, up, down
};

} // namespace FrameXr::Input::ScreenRig
