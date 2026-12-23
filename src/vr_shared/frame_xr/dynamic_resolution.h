// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

// AzaharFrame menuux: Dynamic Resolution (Settings::values.vr_dynamic_resolution, Off by
// default).
//
// The rule: the renderer's factor is the ceiling (Internal Resolution, two steps more in the
// immersive modes) and, AzaharFrame flash3, the Internal Resolution setting the floor
// (kFloorAtSetting; 1x with Auto), one step at a time; at 1x it has nothing to do (the menu shows
// its row disabled), nor outside the immersive modes, where the factor is the setting itself. It lowers the resolution only when the GPU is
// the limit: the GPU's time on the game's frames is near or over the headset's frame budget (its
// display period). Frames missed while the GPU has room are the emulation thread's (CPU-bound):
// a lower resolution would not help them, so they never step it down.
//
// What it measures: each second the XR thread's summary (Runtime::LogSummary) gives the display
// period and how long the GPU took to finish each game frame's last work after it was queued
// (video_core/vr_dynamic_resolution.h). A GPU that keeps up finishes it in a few ms; one that
// cannot is still on earlier work, close to or past a whole display period. Whether the game
// runs at 30 or 60 fps does not count; seconds without game frames (paused, the menu open) are
// not judged, and a started or stopped game starts it again from the setting (AzaharFrame ui2:
// Restart too; fixd: from the level remembered for the game). Turned off and on again in a game, it carries on at the level it had.
//
// Not jarring: a step needs kDownAfter bad (or kUpAfter good) seconds in a row, one step at a
// time; the seconds after a step are not judged (the step's own hitch: the rasterizer cache
// starts again at the new factor); and a step up the GPU cannot hold blocks that level for
// kRetryWait, and for the rest of the game the second time, so it settles instead of going up
// and down. AzaharFrame ui2: good seconds count only kHoldAfterDown seconds after the last step
// down's settle.
//
// AzaharFrame flash3 (report 70, session 573: it only ever went down, 6x to 3x in MK7):
//   - a second that is not bad ends a bad run, so a step down needs kDownAfter bad seconds truly
//     in a row (an ordinary second left the count as it was, and the step to 3x counted a bad
//     second from 24 s before);
//   - a step up is judged by its predicted cost: the GPU's time now times the pixels of the next
//     factor over this one's, ((f + 1) / f)^2, under kUpBudget of the bad line. The old rule (a
//     quarter of the budget, 2.08 ms at 120 Hz) was under the GPU's floor in MK7 (3 ms even at
//     3x), so it never went up. The failed-step blocking above is kept;
//   - the floor (FloorFactor): the owner's choice (option B): the Internal Resolution setting
//     itself (kFloorAtSetting), so only the immersive modes' two extra steps come off (1.1.1 went
//     down to 1x: 3x under a 4x setting in session 573). false brings 1.1.1's rule back.
//
// AzaharFrame fixd (session 651, report 82 item 1; the owner: it steps down too quickly and never
// comes back):
//   - slower down: kDownAfter 5 bad seconds in a row (was 3);
//   - up on the measured cost: the next factor's cost is predicted with Ratio instead of the
//     pixels alone, which are pessimistic at the low factors (report 72's MK7 medians, 3x to
//     4x: x1.13, x1.78 by the pixels; session 651's Majora's Mask: 5.4 ms at 5x, 3.4 ms at 6x)
//     and optimistic at the high ones (4x to 5x: x1.73, x1.56). Ratio starts at the pixels'
//     and comes down to what says the step is cheaper: the medians of the two factors' last
//     judged seconds in this game (Cost, kCostSeconds of each), and a step down's run against
//     the seconds after its settle (that run is the GPU behind, its time the cost plus the
//     wait, so it only ever lowers it). A step up measures the step itself (the good run
//     before against kMeasureSeconds judged seconds after its settle, up to kRatioOverPixels
//     times the pixels'), and Ratio is never under that: a step up that could not be held
//     is not tried again on the medians alone;
//   - no oscillation: a step down from a level within kFailWindow (60 s) of the step up to it
//     is a failed step up: that level waits kRetryWait (60 s), three times that the second
//     time, and is not tried again in the game the third time;
//   - remembered per game: the factor it steps down to, or one held kRememberAfter judged
//     seconds, is kept per title ID (kStoreFile in the user folder; older builds never read
//     it), and a game's start or a Load starts there instead of at the ceiling (StartDrop); the ceiling
//     stays the Internal Resolution setting plus the immersive modes' two steps. Each such
//     change is logged as what it is ("back to the remembered level", "reset to the setting"),
//     never as a step up.
//
// AzaharFrame bfidr (report 76 item 4, the 1.2.x plan's Phase 1: Black Frame Insertion on the top
// screen's quads in the Full modes breaks under GPU load, a late picture lit again doubles):
//   - while it flashes (Second::bfi), a second is also bad on a stricter line (BfiRules::kLine,
//     7.0 ms at 120 Hz) or on its symptoms (BfiRules, SymptomWindow): late releases or late
//     pictures lit again, more than about one a second over the last 10 s, or the compositor
//     missing refreshes (xrEndFrame over 12 ms, under 118 display frames a second), while the
//     GPU is busy; not in the first 10 judged seconds after a start, a Load or a new Internal
//     Resolution, nor 3 after a pause; 3 such seconds in a row step down (BfiRules::kDownAfter;
//     fixd's line keeps kDownAfter);
//   - a step up only on a predicted cost under kUpBudget of the stricter line, in a second
//     without symptoms;
//   - the floor is still the Internal Resolution setting (only the immersive modes' two steps come
//     off), and nothing of it runs with Dynamic Resolution off: it is the setting's rule;
//   - the screen's ceiling (ScreenFactor, CeilingHold): no factor whose picture has more than
//     1.25 times the display pixels the top screen covers, from its live size and distance and
//     the eye's image; its moves are no step, and it is never under the floor. With Dynamic
//     Resolution on it holds in every Full mode, Black Frame Insertion or not (the owner,
//     2026-11-17); with it off the factor is the setting's, with no cap;
//   - two remembered levels a game (the owner, 2026-11-17): one with Black Frame Insertion asked
//     for (Second::bfi_asked), one without. A step taken for it is its own level only, so
//     turning it off goes back to the other level (or the setting) at once.
//
// AzaharFrame kiuhs3a (the owner, 2026-11-25): while Kid Icarus: Uprising runs at 60 FPS
// (Second::sixty_fps) the floor is kSixtyFloor instead of the setting, where the setting is above
// it; every other game, and this one at 30, keep the floor above. The line is the GPU's as before.
// Its levels are its own (two more, LevelKey), so a run at 30 never starts from one.
//
// Standalone headsets (kFastSteps, FastRules; every other product is as above): their GPU has so
// little room that a level that does not fit brings the headset itself to 10-20 frames a second,
// with too few game frames timed for a bad second (kMinGpuFrames), so it steps on the headset's own
// frames too, sooner, and by half the factor where they are starved. A DS game's Layer Depth has a
// remembered level of its own (Second::depth), from half the factor the first time.

#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace FrameXr {

namespace DynamicResolution {

/// One second (about) of the XR thread's frames.
struct Second {
    double seconds = 1.0;
    uint32_t display_frames = 0;
    double period_ms = 0.0;  ///< the runtime's display period
    uint32_t emu_frames = 0; ///< game frames (0: paused, the menu, no game)
    uint32_t gpu_frames = 0; ///< game frames whose GPU finish was timed
    double gpu_ms = 0.0;     ///< their average time from the last submit to the fence
    bool live = true;        ///< a game is running (its screens are live)
    /// AzaharFrame flash3: the factor drawn in this second (0: not known; Judge then takes the
    /// steps up to `max_drop` as the factors down to 1x).
    int factor = 0;
    /// AzaharFrame bfidr: Black Frame Insertion flashed the top screen in a Full mode for most of
    /// this second (MotionClarity::InEffect, not held for a slow game nor in the projection
    /// layer); the symptoms below then count too (BfiRules).
    bool bfi = false;
    /// AzaharFrame bfidr: game frames released late (drawn aside, LogSummary's "late" of the top
    /// screen), refreshes Black Frame Insertion lit a late picture again on (MotionClarity's
    /// "lit for: late"), and the longest xrEndFrame call (ms).
    uint32_t late_releases = 0;
    uint32_t late_lit = 0;
    double end_frame_max_ms = 0.0;
    /// AzaharFrame bfidr: the most the top screen can show, unrounded (ScreenCoverage, the
    /// second's average; 0: not known).
    double screen_factor = 0.0;
    /// AzaharFrame bfidr: the setting asks for Black Frame Insertion where the game is on view
    /// for most of this second (the mode's row, at a rate it runs at: MotionClarity::RateGate):
    /// which of the game's two remembered levels is in use (the owner, 2026-11-17: a step taken
    /// for it never lowers the level without it).
    bool bfi_asked = false;
    /// AzaharFrame kiuhs3a: the game on view is Kid Icarus: Uprising at 60 FPS.
    bool sixty_fps = false;
    /// Standalone headsets: a DS game drawn with Layer Depth on (its 3D once more for each eye).
    bool depth = false;
    /// Standalone headsets: a 3DS game (FloorDrop).
    bool n3ds = false;
    /// FastRules::BudgetMs, filled by Controller::Judge (0: the display period).
    double budget_ms = 0.0;
    /// AzaharFrame frameblack (XrRules): the projection screens' pass this second, refreshes it
    /// drew and refreshes it showed the image before again because the one drawn for the refresh
    /// before was still on the GPU (both 0 without the pass: the screens as quads).
    uint32_t xr_draws = 0;
    uint32_t xr_repeats = 0;
    /// AzaharFrame frameblack: the emulator's GPU time a game frame (AZAHARFRAME_GPU_BUSY=1; 0: not
    /// measured) and the XR pass's GPU time a draw (0: not measured).
    double emu_gpu_ms = 0.0;
    double xr_pass_ms = 0.0;
};

/// AzaharFrame frameblack (report 106: one eye flashing in Kid Icarus at 60 FPS while it climbed
/// 3x -> 4x -> 5x): the GPU behind (Second::gpu_ms) times the game's last work from its submit,
/// 1.1-2.5 ms at every factor there, so it saw room. Not timed: the XR side. A game frame's GPU
/// work longer than a display refresh (the emulator's 8-11 ms at 4x and 5x, 5-6 ms at 3x) holds
/// the XR pass queued behind it, and the refresh shows the image before again (7-32 of 120 a
/// second at 4x and 5x, 0-3 most seconds at 3x). So, on every product:
///   - a pressed second: where the emulator's GPU time is measured (AZAHARFRAME_GPU_BUSY=1), a
///     game frame's GPU time and one pass's at kLoadLine of the display period or more (with the
///     screens as quads too: the runtime's own work queues behind it the same way; with at least
///     kMinGameFrames game frames a second); and in seconds the projection screens' pass ran (at
///     least kMinRefreshes of its refreshes) at least kRepeatShare of them shown again. With
///     quads there is no such count: the runtime shows a quad's last image on every refresh by
///     design, and a late picture is a late release, which FastRules (standalone headsets) and
///     BfiRules already judge; a second late-release rule here would race them, and under
///     AZAHARFRAME_XR_FRAME_ENDS=1 (the standalone headsets' default) most frames are drawn aside
///     with the GPU idle (the desktop mock: 40-60 of 60 a second), so late releases alone say
///     nothing about the GPU there;
///   - kDownSeconds pressed seconds among the last kWindow judged ones step down one; the level
///     left waits Controller::kRetryWait (longer when it was a step up that failed); none counts
///     in BfiRules::kAfterStart judged seconds after a start or a Load, nor kAfterPause after a
///     pause (report 106's mock: 9-14 shown again a second for 3 s after a Load);
///   - a step up only in a second with no more than kUpRepeatShare shown again and, where
///     measured, the next factor's load predicted under kLoadLine (the game frame's GPU time by
///     the pixels' ratio, plus the pass's).
/// Without the pass and without the emulator's GPU time nothing changes. Replayed in the tests
/// over report 106's seconds 46-97, with the pass and as quads.
struct XrRules {
    static constexpr double kRepeatShare = 0.05;
    static constexpr double kUpRepeatShare = 0.02;
    static constexpr uint32_t kMinRefreshes = 30;
    static constexpr double kMinGameFrames = 20.0; ///< a second, for the quads' load

    static constexpr double kLoadLine = 0.9;
    static constexpr int kWindow = 5;
    static constexpr int kDownSeconds = 3;
    /// The pass's refreshes shown again, as a share of those it had (0: none).
    static double RepeatShare(const Second& s);
    static bool Pressed(const Second& s);
    /// The load at `factor` + 1 predicted from this second's (0: not measured).
    static double PredictLoad(const Second& s, int factor);
    /// Room for the step up from `factor`, as far as the XR side says.
    static bool Room(const Second& s, int factor);
};

/// Standalone headsets: the seconds that step down without waiting for kDownAfter bad ones.
///   - starved: under kStarvedShare of the headset's frames. One steps when the GPU says so too
///     (kStarvedGpu periods behind), else kStarvedSeconds in a row; to half the factor.
///   - pressed: at least kLateShare of the game's frames released late, with the GPU's line
///     (Controller::Bad) or under kPressedShare of the headset's frames and the GPU busy
///     (kPressedGpu of the period; a picture waiting behind a headset that stretches its frames is
///     timed too short for the line). kPressedSeconds in a row step down once. A game that waits
///     for the GPU itself (a DS game reading its own capture back, 12-16 frames a second with none
///     late) is not: the line alone steps after Controller::kDownAfter.
///   - a starved second whose game frames were timed and done well in time (Easy: something else
///     held the headset, as a weapon's model and shaders being made: 18-23 frames a second for 4 s)
///     steps only after kStalledSeconds in a row.
/// A game whose pictures come at 30 a second (Kid Icarus), at its full speed and with the headset's
/// frames held, has a picture's time for each, not a refresh's: BudgetMs, kBudgetShare of it, is
/// what the line and the steps up are measured by then. (At 3x and 90 Hz it stepped down with 30
/// pictures a second and 14 ms of the GPU's on each of them.)
/// Neither in fast forward, nor in kAfterStart judged seconds after a start, a Load or a new
/// setting, kAfterPause after a pause (the menu), or kSettle after a step. The level left waits
/// Controller::kRetryWait.
struct FastRules {
    static constexpr double kStarvedShare = 0.5;
    static constexpr double kStarvedGpu = 2.0;
    static constexpr int kStarvedSeconds = 2;
    static constexpr double kPressedShare = 0.92;
    static constexpr double kLateShare = 0.5;
    static constexpr double kPressedGpu = 0.4;
    static constexpr int kPressedSeconds = 3;
    static constexpr double kEasyGpu = 0.2;
    static constexpr int kStalledSeconds = 8;
    static constexpr int kAfterStart = 2;
    static constexpr int kAfterPause = 1;
    static constexpr int kSettle = 2;
    static constexpr double kBudgetShare = 0.75;
    static constexpr double kFullSpeed = 54.0;   ///< game frames a second at the least
    static constexpr double kPictureRate = 36.0; ///< pictures a second at the most
    /// 0: the display period.
    static double BudgetMs(const Second& s);
    static bool Starved(const Second& s);
    static bool Pressed(const Second& s);
    static bool Easy(const Second& s);
};
#ifdef AZAHARVR_QUEST
inline constexpr bool kFastSteps = true;
#else
inline constexpr bool kFastSteps = false;
#endif
/// Standalone headsets: a 3DS game's lowest factor (at 1x its 400 x 240 fill the whole view), and
/// the most steps off `base` with it (`max_drop` without it).
inline constexpr int kStandaloneFloor3ds = 2;
constexpr int FloorDrop(int base, int max_drop, bool n3ds) {
    return n3ds ? std::min(max_drop, std::max(0, base - kStandaloneFloor3ds)) : max_drop;
}
/// Half the factor, rounded up (a starved second's step).
constexpr int HalfFactor(int factor) {
    return factor > 1 ? (factor + 1) / 2 : 1;
}
/// Standalone headsets: the factor Layer Depth starts a DS game at with no level of its own yet:
/// half of `base`, and 2x at the least (where it is above that).
constexpr int DepthStart(int base) {
    return base > 2 ? std::max(2, HalfFactor(base)) : base;
}

/// AzaharFrame bfidr: while Black Frame Insertion flashes in a Full mode, a picture late is lit
/// again and doubles, and the compositor missing a refresh shows as a bright or dark blip. The
/// owner's headset session (report 85, OoT mode 2 on quads: the flashing's rhythm perfect
/// throughout) put the doubling and flicker on GPU overload: at 6x drawn 8-12 ms GPU behind, 8-34
/// late releases a second and xrEndFrame 12-16 ms; at 8x drawn 67-101 display frames a second;
/// at 5x drawn good until heavy rooms, where GPU behind reads 6.6-8.6 ms with no late releases at
/// all; at 4x drawn (4.8 ms) still close to doubling in heavy rooms, with nothing in the log to
/// tell. So a second is bad for Black Frame Insertion (Controller::SymptomBad):
///   - GPU behind at kLine of the period or more (7.0 ms at 120 Hz); or
///   - the GPU busy (kBusyShare of the period, 5.0 ms at 120 Hz; a GPU with room reads its fixed
///     part, 3.5-4.5 ms in reports 72 and 76) and, over the last kWindow judged seconds
///     (SymptomWindow), more than kLatePerSecond late releases a second or late pictures lit
///     again, counted over the whole window (a fixed kWindow seconds however many are in: the
///     pacing's relock after the VR menu, 4-6 late in one second, is no trend), or kSlowSeconds
///     seconds with a compositor miss: an xrEndFrame over kEndFramePeriods display periods (12 ms
///     at 120 Hz), or fewer display frames than kFramesShare of the rate (118 at 120 Hz);
///   - never in fast forward (kGameRateMax), nor in the first kAfterStart judged seconds after a
///     game's start, a Load or a new Internal Resolution, nor kAfterPause after a pause (the
///     rasterizer cache filling again, the pacing relocking; report 79: 4-23 late releases a
///     second and GPU behind 7-8 ms for 6-7 s after each Quick Load at 4x drawn, with the
///     flashing steady around them); a stalled emulation thread (report 76's boot: 9-10 late a
///     second at 2-3 ms) is under the busy line.
/// kDownAfter such seconds in a row step down; fixd's own line (Controller::kBadBudget, never
/// held) still steps after Controller::kDownAfter. A step up only on a predicted cost under
/// Controller::kUpBudget of kLine (0.75 x 7.0 ms at 120 Hz) in a second without symptoms.
/// Replayed over the per-second lines of reports 76, 79, 70 and 85 (handoff tools of report 84,
/// replay_all.py): a step in every window the owner or the reports called bad (MK7 and OoT at 6x
/// and up within 3-11 s, OoT at 5x drawn in report 85's heavy rooms, t=376-441), none at a boot or
/// a Load, in report 79's 504 s of MK7 at 4x drawn, in KIU flat, nor at 4x drawn in report 85.
/// OoT at 6x drawn with Render Margin 1.0 (report 76, 7.3 ms) now steps (report 85 saw doubling
/// at that load).
struct BfiRules {
    static constexpr int kDownAfter = 3;
    static constexpr int kWindow = 10;
    static constexpr double kLatePerSecond = 1.0;
    static constexpr int kSlowSeconds = 2;
    static constexpr double kEndFramePeriods = 1.44;
    static constexpr double kFramesShare = 118.0 / 120.0;
    static constexpr double kBusyShare = 0.6;
    static constexpr double kGameRateMax = 66.0;
    static constexpr int kAfterStart = 10;
    static constexpr int kAfterPause = 3;
    /// The stricter line, a share of the period (7.0 ms at 120 Hz): a bad second by itself, and
    /// the line step ups are judged against (report 76: "about 7.0 ms"; report 85: OoT at 5x drawn
    /// doubled in rooms at 6.6-8.6 ms, MK7's 4x drawn held at 5.1-5.6 ms in reports 72 and 79).
    static constexpr double kLine = 0.84;
};

/// AzaharFrame bfidr: the symptoms of the last BfiRules::kWindow judged seconds (cleared at a
/// step, a pause and while Black Frame Insertion is not in effect).
class SymptomWindow {
public:
    void Add(const Second& s);
    void Clear() {
        *this = SymptomWindow{};
    }
    /// The symptoms say the GPU is the limit, whatever this second's GPU time (Bad's gate is
    /// applied by the caller).
    bool Symptoms() const;
    /// This second had none (a step up's second).
    static bool Clean(const Second& s);
    /// No compositor miss this second: xrEndFrame within BfiRules::kEndFramePeriods periods and
    /// the display frames at least BfiRules::kFramesShare of the rate.
    static bool NoMiss(const Second& s);
    uint32_t LateReleases() const;
    uint32_t LateLit() const;
    int SlowSeconds() const;
    int Size() const {
        return n;
    }

private:
    struct Entry {
        uint32_t late = 0, lit = 0;
        bool slow = false;
    };
    Entry entries[BfiRules::kWindow] = {};
    int next = 0, n = 0;
};

/// AzaharFrame bfidr: the most a top screen can show. The factor whose picture (kTopWidth x
/// kTopHeight times the factor, the same pixels whatever the immersive "draws" widen) has more
/// than kScreenOversample times the display pixels the screen covers on both axes only costs GPU
/// time. `tan_w`, `tan_h`: the screen's width and height over its distance; `eye_tan_w`,
/// `eye_tan_h`: the eye's field of view as tan(right) - tan(left) and tan(up) - tan(down);
/// `eye_px_w`, `eye_px_h`: the runtime's recommended eye image (its pixels at the middle of the
/// view, where the screen is). The axis that needs the most decides; 0: not known.
inline constexpr double kScreenOversample = 1.25;
inline constexpr int kTopWidth = 400, kTopHeight = 240;
struct ScreenCover {
    double tan_w = 0.0, tan_h = 0.0;
    double eye_tan_w = 0.0, eye_tan_h = 0.0;
    uint32_t eye_px_w = 0, eye_px_h = 0;
};
/// The factor unrounded (0: not known), and the whole one (at least 1x; 0: not known).
double ScreenCoverage(const ScreenCover& c);
int ScreenFactor(const ScreenCover& c);

/// AzaharFrame bfidr: the screen's ceiling, with a hold: a new value is taken after
/// kCeilingSeconds seconds in a row (a grip resize passes through many sizes: one step, not one
/// per size), and a higher one only kCeilingMargin past its whole factor (the held quad's size
/// and the eye's distance move with the head: a value near a whole factor would flip the
/// swapchain back and forth).
class CeilingHold {
public:
    static constexpr int kCeilingSeconds = 3;
    static constexpr double kCeilingMargin = 0.2;
    /// Once a second, the factor the screen can show now, unrounded (0: none, no ceiling): the
    /// one in force.
    int Next(double factor);
    int Now() const {
        return now;
    }

private:
    int now = 0, candidate = 0, seen = 0;
};

/// AzaharFrame flash3: whether Dynamic Resolution stops at the Internal Resolution setting
/// (true, the owner's choice: only the immersive modes' two extra steps come off; outside them it
/// has nothing to do) or may go down to 1x (false, as in 1.1.1: in the immersive modes it could
/// go under the setting, e.g. 3x under a 4x setting).
#ifdef AZAHARVR_QUEST
inline constexpr bool kFloorAtSetting = false;
#else
inline constexpr bool kFloorAtSetting = true;
#endif
/// AzaharFrame kiuhs3a: the floor under a higher Internal Resolution setting at 60 FPS.
inline constexpr int kSixtyFloor = 2;

/// AzaharFrame flash3: the lowest factor it draws at for the renderer's factor `base` (with the
/// immersive modes' steps) and the Internal Resolution setting `setting` (0: Auto), and how many
/// steps that leaves (MaxDrop). Internal Resolution 1x leaves none either way.
/// `sixty`: Second::sixty_fps (Auto's 1x is as it is).
constexpr int FloorFactor(int base, int setting, bool floor_at_setting = kFloorAtSetting,
                          bool sixty = false) {
    if (setting == 1) {
        return base; // at 1x it has nothing to do (the menu's row is locked)
    }
    const int at_setting = sixty && setting > kSixtyFloor ? kSixtyFloor : setting;
    const int floor = floor_at_setting && setting > 1 ? at_setting : 1;
    return floor < base ? floor : base;
}
constexpr int MaxDrop(int base, int setting, bool floor_at_setting = kFloorAtSetting,
                      bool sixty = false) {
    return base > 1 ? base - FloorFactor(base, setting, floor_at_setting, sixty) : 0;
}

/// The decisions, without threads or settings (unit-tested).
class Controller {
public:
    /// `fast_steps`: FastRules too (standalone headsets).
    explicit Controller(bool fast_steps = false) : fast(fast_steps) {}

    /// The GPU's time as a share of the display period: from kBadBudget on it is the limit.
    static constexpr double kBadBudget = 0.9;
    /// AzaharFrame flash3: a second has room for a step up when the GPU's time, scaled to the
    /// next factor's pixels, is under this share of the bad line (5.6 ms at 120 Hz). AzaharFrame
    /// ui2's rule was a quarter of the budget (0.5 before it: in report 14's logs 3 of 4 steps
    /// up from 2.2-2.9 ms at 120 Hz failed within 8 s), whatever the factor; in session 573 MK7
    /// never went under 3 ms, even at 3x, so it never went up again.
    static constexpr double kUpBudget = 0.75;
    static constexpr uint32_t kMinGpuFrames = 5; ///< fewer timed frames say nothing
    static constexpr int kDownAfter = 5;        ///< bad seconds in a row for a step down (fixd: was 3)
    static constexpr int kUpAfter = 10;         ///< good seconds in a row for a step up
    static constexpr int kSettle = 5;           ///< seconds not judged after a step
    /// AzaharFrame ui2: after a step down (and kSettle), seconds whose good ones do not count
    /// yet, so it does not bounce straight back up; bad ones still do.
    static constexpr int kHoldAfterDown = 5;
    /// A step down this soon (seconds) after the step up to that level: the step up failed
    /// (AzaharFrame fixd: was 20; a step down takes kSettle + kDownAfter = 10 s at the least).
    static constexpr int kFailWindow = 60;
    /// Seconds before a failed level is tried again: this the first time, kRetryGrowth times
    /// that the second, and not again in the game after kFailsForGame failures (AzaharFrame
    /// fixd: was 120, then the game; 180 until report 106, the owner: "30 seconds or 1 minute").
    /// Any step down's level left waits this too.
    static constexpr int kRetryWait = 60;
    static constexpr int kRetryGrowth = 3;
    static constexpr int kFailsForGame = 3;
    /// AzaharFrame fixd: the judged seconds after a step's settle that measure the new factor.
    static constexpr int kMeasureSeconds = 3;
    /// AzaharFrame fixd: a measured ratio is kept from 1 (never cheaper one step up) to this
    /// many times the pixels' ratio after a step up (MK7's x1.73 from 4x to 5x, the pixels'
    /// x1.56, fits; a scene that changed during the measurement cannot block the step for the
    /// rest of the game), and to the pixels' ratio after a step down.
    static constexpr double kRatioMin = 1.0, kRatioOverPixels = 1.25;
    /// AzaharFrame fixd: the cost per factor: the median of its last kCostKeep judged seconds
    /// in this game, once it has kCostSeconds of them.
    static constexpr int kCostKeep = 120, kCostSeconds = 10;
    static constexpr int kMaxSteps = 32;

    /// Judges a second; `max_drop` is how far it may go (the factor less 1). Returns the steps
    /// under the factor to draw at now. AzaharFrame bfidr: `min_drop`, the steps the screen's
    /// ceiling takes off (CeilingHold): the factor is never above it, and its moves are no step
    /// (nor a failed step up, nor a level to remember); when it lifts, the level the seconds
    /// decided comes back.
    int Judge(const Second& s, int max_drop, int min_drop = 0);
    int Drop() const {
        return std::max(drop, min_drop_);
    }
    /// AzaharFrame bfidr: the level the seconds decided (Drop without the screen's ceiling).
    int OwnDrop() const {
        return drop;
    }
    /// AzaharFrame bfidr: the screen's ceiling decides the factor now (at or under the level the
    /// seconds decided): held there, it is no level to remember.
    bool Ceilinged() const {
        return min_drop_ > 0 && min_drop_ >= drop;
    }
    /// From the factor itself again (the setting changed, a game started or stopped).
    void Reset();
    /// AzaharFrame fixd: from the factor itself again, then `steps` under it (the level
    /// remembered for the game); the seconds after are not judged and good ones wait a hold.
    /// AzaharFrame bfidr: nor, for BfiRules::kAfterStart judged seconds, the symptoms.
    /// `same_game`: a Load or a Restart in the game it has measured: what it measured (the
    /// costs per factor, the ratios) is kept.
    void Start(int steps, bool same_game = false);
    /// AzaharFrame ui2: carries on from a copy taken when it was turned off (the same game):
    /// the streaks start again and, at a lower level, the seconds after are not judged.
    void Resume();

    /// Whether a second is bad (the GPU is the limit) or good (it has room for the next factor
    /// up from `factor`, AzaharFrame flash3); neither: neutral.
    static bool Bad(const Second& s);
    bool Good(const Second& s, int factor) const;
    /// AzaharFrame bfidr: with Black Frame Insertion, the stricter line or the symptoms of the
    /// window with this second (the GPU busy too); false without it, in fast forward, or in the
    /// hold after a start, a Load, a reset or a pause.
    bool SymptomBad(const Second& s) const;
    /// AzaharFrame bfidr: the symptoms wait BfiRules::kAfterStart judged seconds (a new Internal
    /// Resolution: the rasterizer cache fills again).
    void HoldSymptoms() {
        symptom_hold = BfiRules::kAfterStart;
    }
    /// AzaharFrame bfidr: what the last step down was for: the symptoms (true) or the GPU's line.
    bool LastStepSymptoms() const {
        return last_symptoms;
    }
    /// What FastRules' last step down was for (None: it was not theirs).
    enum class Fast { None, Starved, Pressed };
    Fast LastStepFast() const {
        return last_fast;
    }
    /// AzaharFrame frameblack: the last step down was XrRules'.
    bool LastStepXr() const {
        return last_xr;
    }
    /// AzaharFrame frameblack: XrRules' pressed seconds among the last kWindow judged ones.
    int XrPressed() const {
        int n = 0;
        for (int i = 0; i < xr_n; i++) {
            n += xr_window[i] ? 1 : 0;
        }
        return n;
    }
    const SymptomWindow& Symptoms() const {
        return window;
    }
    /// AzaharFrame bfidr: the window as it was at the last step down (for the log).
    const SymptomWindow& StepWindow() const {
        return step_window;
    }
    /// AzaharFrame flash3: the GPU's time predicted at `factor` + 1 from the time at `factor`.
    /// AzaharFrame fixd: times Ratio.
    double PredictUp(double gpu_ms, int factor) const;
    /// The next factor's pixels over this one's, ((f + 1) / f)^2.
    static double PixelRatio(int factor);
    /// AzaharFrame fixd: the cost of `factor` + 1 over `factor` a step up is predicted with: the
    /// pixels', lowered by what says the step is cheaper (a step down's measurement, the
    /// medians of the two factors' seconds), never under a step up's own measurement.
    double Ratio(int factor) const;
    /// AzaharFrame fixd: Ratio and where it came from, for the log.
    std::string RatioWhy(int factor) const;
    /// AzaharFrame fixd: the ratio measured at the step ups and the step downs between `factor`
    /// and `factor` + 1 (0: none yet).
    double MeasuredUp(int factor) const;
    double MeasuredDown(int factor) const;
    /// AzaharFrame fixd: the median GPU time of the last kCostKeep judged seconds at `factor`
    /// (0: under kCostSeconds of them), and `factor` + 1's over `factor`'s (0: either unknown).
    double Cost(int factor) const;
    double CostRatio(int factor) const;
    /// AzaharFrame fixd: judged seconds since the level last changed (what "settled" means).
    int Held() const {
        return held;
    }
    /// AzaharFrame fixd: the level a failed step up went to is waiting (or for the game).
    bool Blocked(int level) const;
    /// AzaharFrame fixd: what the last Judge did: 1 a step down, -1 a step up, 0 neither (a
    /// change of the drop without a step is the ceiling or the floor moving, or a reset).
    int LastStep() const {
        return last_step;
    }

private:
    void StepDone(bool down, int from_factor, double from_cost);
    void Measure(const Second& s, int factor);
    bool FailedUp(int level);
    bool JudgeFast(const Second& s, int factor, int max_drop);
    int SettleSeconds() const {
        return fast ? FastRules::kSettle : kSettle;
    }

    void XrClear() {
        xr_n = xr_next = 0;
    }
    bool fast = false;  ///< FastRules apply
    bool xr_window[XrRules::kWindow] = {}; ///< AzaharFrame frameblack: XrRules' pressed seconds
    int xr_n = 0, xr_next = 0;
    bool last_xr = false;
    int fast_hold = 0;  ///< FastRules::kAfterStart or kAfterPause left
    int starved = 0;    ///< starved seconds in a row
    int stalled = 0;    ///< starved seconds in a row with the game done in time
    int pressed = 0;    ///< pressed (or starved) seconds in a row
    Fast last_fast = Fast::None;
    int drop = 0;
    int min_drop_ = 0; ///< AzaharFrame bfidr: the screen's ceiling (Judge)
    int bad = 0;
    int symptom_bad = 0; ///< AzaharFrame bfidr: SymptomBad seconds in a row
    int symptom_hold = 0; ///< AzaharFrame bfidr: BfiRules::kAfterStart left
    bool last_symptoms = false;
    SymptomWindow window; ///< AzaharFrame bfidr
    SymptomWindow step_window; ///< AzaharFrame bfidr: StepWindow
    int good = 0;
    int settle = 0;
    int hold = 0; ///< AzaharFrame ui2: kHoldAfterDown left
    int held = 0; ///< AzaharFrame fixd: judged seconds at this level
    int last_step = 0; ///< AzaharFrame fixd: LastStep
    double now = 0.0; ///< seconds since the start
    double last_up = -1e9;
    /// Per drop level (the level a step up went to): failed step ups and until when it waits.
    int failed[kMaxSteps] = {};
    double blocked_until[kMaxSteps] = {};
    /// AzaharFrame fixd: the measured cost ratios, per factor (f to f + 1; 0 not measured), the
    /// last judged seconds' GPU times per factor, the current run's GPU time (bad or good
    /// seconds), and a step's measurement under way.
    double up_ratio[kMaxSteps + 1] = {};
    double down_ratio[kMaxSteps + 1] = {};
    float costs[kMaxSteps + 1][kCostKeep] = {};
    int cost_n[kMaxSteps + 1] = {};
    double run_sum = 0.0;
    int run_n = 0;
    int measure_from = 0;      ///< the factor stepped from (0: nothing to measure)
    bool measure_down = false; ///< the step was down (its run the GPU behind)
    double measure_cost = 0.0; ///< its cost, the run that led to the step
    double measure_sum = 0.0;
    int measure_n = 0;
};

/// AzaharFrame fixd: the steps under `base` to start a game at, for the factor remembered for it
/// (0: none): never above the ceiling nor under the floor (max_drop).
constexpr int StartDrop(int base, int remembered, int max_drop) {
    if (remembered <= 0 || base <= remembered) {
        return 0;
    }
    const int steps = base - remembered;
    return steps < max_drop ? steps : max_drop;
}

/// AzaharFrame fixd: the remembered levels, one line per game: "<title ID, 16 hex> <factor>".
/// Lines this build cannot read are left out; a title ID of 0 is never kept. AzaharFrame bfidr:
/// a game's level with Black Frame Insertion asked for is a line of its own, "<title ID>
/// <factor> bfi" (builds before it skip such a line: a third word was never read).
/// AzaharFrame kiuhs3a: the 60 FPS levels are "60" and "bfi60" lines, skipped the same way.
inline constexpr const char* kStoreFile = "dynamic-resolution.txt";
/// AzaharFrame fixd: judged seconds at one level before it is remembered for the game (a level
/// it steps down to is remembered at once).
inline constexpr int kRememberAfter = 60;
/// AzaharFrame bfidr: a remembered level's key: the game's title ID, and whether it is the level
/// with Black Frame Insertion asked for (kLevelBfi), at 60 FPS (kLevelSixty), both or neither.
/// With Layer Depth (kLevelDepth) the words end in "3d", skipped the same way.
inline constexpr int kLevelBfi = 1, kLevelSixty = 2, kLevelDepth = 4;
constexpr int LevelMode(bool bfi, bool sixty, bool depth = false) {
    return (bfi ? kLevelBfi : 0) | (sixty ? kLevelSixty : 0) | (depth ? kLevelDepth : 0);
}
using LevelKey = std::pair<uint64_t, int>;
using LevelList = std::vector<std::pair<LevelKey, int>>;
std::string FormatStore(const LevelList& levels);
LevelList ParseStore(const std::string& text);

/// AzaharFrame fixd: where the remembered levels live (the file under the user folder by
/// default; a test sets its own). `load` gives the whole list, `save` writes it (it may run on
/// another thread).
struct LevelStore {
    std::function<LevelList()> load;
    std::function<void(LevelList)> save;
    std::function<uint64_t()> title; ///< the running game's title ID (0: none)
};
void SetLevelStore(LevelStore store);
/// The factor remembered for `title` (0: none), without or (`bfi`) with Black Frame Insertion, at
/// 60 FPS (`sixty`) or not, with Layer Depth (`depth`) or not.
int RememberedFactor(uint64_t title, bool bfi = false, bool sixty = false, bool depth = false);

/// AzaharVR: Optimize: the running game's remembered levels go; `factor` above 0 is its level now
/// (the mode in use).
void SetGameLevel(int factor);

/// Frame loop side: the controller for the running session, fed by Runtime::LogSummary.
void Install();
void Uninstall();
/// A host whose one build runs on standalone headsets and on others: whether FastRules judge too
/// (kFastSteps unless it says so). Another answer starts the controller afresh; before Install.
void SetFastSteps(bool on);
/// XR thread, once a second: judges it when the setting is on (else nothing is taken off).
void NoteSecond(const Second& s);
/// The steps taken off now.
int Drop();
/// Any thread: from the factor itself again.
void Reset();
/// AzaharFrame ui2: the setting was turned off or on in this game. Off: the full factor at once,
/// and the controller is kept aside; on again: it carries on where it was (its level and what it
/// learnt), so turning it off and on is not a start from the full factor that needs bad seconds
/// all over again. A new game or a new Internal Resolution drops the copy (Reset).
void SetEnabled(bool on);

} // namespace DynamicResolution

} // namespace FrameXr
