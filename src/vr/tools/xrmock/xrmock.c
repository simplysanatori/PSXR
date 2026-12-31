// A mock OpenXR runtime for testing an OpenXR app's frame loop without a
// headset.  Loaded by the OpenXR loader through XR_RUNTIME_JSON (see
// runtime.json.in), in the app's process.
//
// Ported from GalaxyFrame's tools/xrmock (Unlicense), which was written for
// GalaxyFrame's xr_app.cpp.  Azahar for Frame's changes: Vulkan only, thread-safe
// (the app calls it from several threads), real action state with scripted
// input, action-space and reference-space poses, quad layer details, swapchain
// image dumps to PNG, and a per-second summary in the trace.
//
// PSXR: copied from Azahar VR (fix/super-res-stabilise b10dbbfca, tools/xrmock) unchanged;
// src/vr/tools/xrmock/build.sh builds it without Azahar's bench locks.
//
// It keeps the call discipline of a real runtime where the app can get it
// wrong (swapchain acquire / wait / release order, images in flight, frame
// call order, extensions and profiles the runtime does not offer) and a frame
// clock, and writes a trace of the calls that decide how the app paces:
// swapchain creation, acquire, release, frame begin / end with the layers.
//
// Environment:
//   MOCK_XR_TRACE=<file>      trace output (none: no trace)
//   MOCK_XR_SECONDS=<s>       run time, then the session stops (20; 0: never)
//   MOCK_XR_HZ=<hz>           display refresh (120)
//   MOCK_XR_SWAY=0            keep the head still (default: it turns slowly
//                             from side to side, so poses located for
//                             different times differ)
//   MOCK_XR_EYE=WxH[,WxH]    PSXR display: the recommended (and largest) eye image
//   MOCK_XR_EYE_WOBBLE=<deg>  the right eye's view pitched up and down by this much
//                             relative to the head, the sign alternating each display
//                             frame (eye views that differ from frame to frame)
//   MOCK_XR_TURN=<deg/s>[,<deg>]  the head turns from side to side at this speed, this far
//                             either way (default 40), instead of the slow sway
//   MOCK_XR_ROLL=<deg/s>[,<deg>]  the head rolls (about its forward axis, after the yaw) from
//                             side to side at this speed, this far either way (default 20); the
//                             trace's endFrame lines (MOCK_XR_TRACE_POSE=5) add roll=
//   MOCK_XR_NECK=<m>          the head turns about a neck this far behind the eyes (0: about
//                             the eyes), so a turn moves the eyes as a real head does
//   MOCK_XR_CANT=<deg>        each display turned outwards by this much (default 0)
//   MOCK_XR_IPD=<m>[,<m>@<s>] the distance between the eyes (0.064), and optionally the one it
//                             changes to at <s> seconds after the session began (a dial turn)
//   MOCK_XR_EYES_UNTRACKED=<s> no valid eye positions (only orientations) for the first <s>
//                             seconds after the session began
//   MOCK_XR_IPD_JITTER=<m>    the eyes this much further apart and closer, alternating each
//                             display frame (eye positions that jitter)
//   MOCK_XR_SPACEWARP=1       offer XR_FB_space_warp
//   MOCK_XR_EXTENSIONS=a,b    replace the list of extensions offered
//   MOCK_XR_SKIP=1            a frame begun late loses refreshes (the display
//                             times jump), as on a headset
//   MOCK_XR_END_GPU=1         xrEndFrame waits for the app's queue to go idle, as
//                             SteamVR's did on the Frame with a GPU-heavy game
//                             (13-23 ms xrEndFrame calls, under the app's queue lock)
//   MOCK_XR_BUSY_MS=<ms>      a release that waits longer than this for the
//                             app's queue to go idle is an error (off unless
//                             set: it stalls the app's queue)
//   MOCK_XR_INPUT_SCRIPT=<f>  scripted controller input, see README.md
//   MOCK_XR_RUNTIME_NAME=<n>  AzaharVR: the runtime name reported (e.g. "VIVE WAVE" for the XR Elite)
//   MOCK_XR_HTC_PASSTHROUGH=1 AzaharVR: offer XR_HTC_passthrough (create/destroy, its layer type)
//   MOCK_XR_MAX_LAYERS=<n>    AzaharVR: a frame with more layers is an error (the XR Elite
//                             freezes over 8 while passthrough shows)
//   MOCK_XR_PROFILE=<p>       AzaharVR: the controllers' interaction profile once the action
//                             sets are attached (oculus/touch_controller, valve/index_controller,
//                             htc/vive_focus3_controller, valve/frame_controller, ...); default:
//                             the Frame's if the app suggested it, else the first suggested
//   MOCK_XR_TRACE_POSE=1      quad layer positions in the trace (5: to 5 decimals, sizes too)
//   MOCK_XR_DUMP_DIR=<dir>    write swapchain images as PNG into this dir
//   MOCK_XR_DUMP_FRAME=<n|last>  the first image of each swapchain released at
//                             or after frame n, or (default) the last image
//                             released, written when the session ends; a
//                             comma list n1,n2,... dumps once after each
//   MOCK_XR_DUMP_SHOWN=t1,t2,...  at the first endFrame at or after each time
//                             (s since the session began), the image each
//                             submitted quad shows, and (PSXR) each projection
//                             layer's, as sc<id>_proj_f<frame>.png
//
// Checks (ERROR lines in the trace, and a summary on stderr when the session
// ends): acquire / wait / release order per swapchain; frame call order; a
// layer that submits a swapchain with no image released; with
// MOCK_XR_BUSY_MS, that the app's GPU work had finished at each release; that
// both eyes of a projection layer come from one xrLocateViews. PSXR imm-polish: each tracked
// picture's age at its first display (a pose set new to the projection layer), in the summary.
#define _GNU_SOURCE
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>

#include "xrmock_gfx.h"

#ifdef _WIN32 // PSXR: the Windows runtime DLL (build-windows.sh, mingw-w64)
#include <direct.h>
#include <windows.h>
#define mkdir(path, mode) _mkdir(path)
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP PTHREAD_RECURSIVE_MUTEX_INITIALIZER
// Loaders may unload the runtime with the last XrInstance; the mock's state must outlive that
// (what -z nodelete is for the .so).
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID reserved) {
    (void)reserved;
    HMODULE self;
    if (reason == DLL_PROCESS_ATTACH)
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)module, &self);
    return TRUE;
}
#define MOCK_EXPORT __declspec(dllexport)
#else
#define MOCK_EXPORT __attribute__((visibility("default")))
#endif

// ---- trace, lock, clock ----------------------------------------------------

static pthread_mutex_t gMu = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
#define LOCK() pthread_mutex_lock(&gMu)
#define UNLOCK() pthread_mutex_unlock(&gMu)

static FILE* gTrace;
static int gFrame = 0;
static int gErrors = 0;  // ERROR lines in the trace

static void vtrace(const char* fmt, va_list ap) {
    if (!gTrace) return;
    LOCK();
    fprintf(gTrace, "f%d ", gFrame);
    vfprintf(gTrace, fmt, ap);
    fputc('\n', gTrace);
    fflush(gTrace);
    UNLOCK();
}
static void trace(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vtrace(fmt, ap);
    va_end(ap);
}
void mock_error(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    LOCK();
    gErrors++;
    UNLOCK();
    trace("ERROR %s", buf);
    if (!gTrace) fprintf(stderr, "xrmock: ERROR %s\n", buf);
}

static int64_t nowNs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec;
}

static const MockGfx* const kGfxTables[] = {&kMockGfxVk};
static const MockGfx* gGfx = NULL;  // the one the session is bound to

// ---- poses -----------------------------------------------------------------

static XrQuaternionf qmul(XrQuaternionf a, XrQuaternionf b) {
    return (XrQuaternionf){a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                           a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
static XrQuaternionf qconj(XrQuaternionf q) { return (XrQuaternionf){-q.x, -q.y, -q.z, q.w}; }
static XrVector3f qrot(XrQuaternionf q, XrVector3f v) {
    XrQuaternionf p = {v.x, v.y, v.z, 0};
    XrQuaternionf r = qmul(qmul(q, p), qconj(q));
    return (XrVector3f){r.x, r.y, r.z};
}
static XrPosef pmul(XrPosef a, XrPosef b) {
    XrVector3f t = qrot(a.orientation, b.position);
    return (XrPosef){qmul(a.orientation, b.orientation), {a.position.x + t.x, a.position.y + t.y, a.position.z + t.z}};
}
static XrPosef pinv(XrPosef a) {
    XrQuaternionf c = qconj(a.orientation);
    XrVector3f t = qrot(c, a.position);
    return (XrPosef){c, {-t.x, -t.y, -t.z}};
}
static XrPosef pident(void) { return (XrPosef){{0, 0, 0, 1}, {0, 0, 0}}; }
// yaw (left positive) then pitch (up positive), degrees; -Z forward.
static XrQuaternionf qyawpitch(float yawDeg, float pitchDeg) {
    float y = yawDeg * 3.14159265f / 360.0f, p = pitchDeg * 3.14159265f / 360.0f;
    XrQuaternionf qy = {0, sinf(y), 0, cosf(y)}, qp = {sinf(p), 0, 0, cosf(p)};
    return qmul(qy, qp);
}

static int gSway = 1;
static float gCantRad = 0.0f;      // MOCK_XR_CANT, in radians
static float gEyeWobbleRad = 0.0f; // MOCK_XR_EYE_WOBBLE, in radians
// AzaharFrame turns: MOCK_XR_TURN (speed in degrees a second, how far either way) and MOCK_XR_NECK.
static double gTurnRate = 0.0, gTurnAmp = 40.0, gNeck = 0.0;
// AzaharFrame fovscale: MOCK_XR_ROLL (speed in degrees a second, how far either way).
static double gRollRate = 0.0, gRollAmp = 20.0;
// AzaharFrame ipd: MOCK_XR_IPD (the distance between the eyes, and the one after the step) and
// MOCK_XR_IPD_JITTER.
static double gIpd = 0.064, gIpd2 = 0.0, gIpdAt = 0.0, gIpdJitter = 0.0;
// AzaharFrame kiufov: MOCK_XR_FOV, the left eye's angles (left, right, up, down), radians.
static float gFov[4] = {-0.84f, 0.84f, 0.84f, -0.84f};
static int gIpdStepSaid = 0;
static double gEyesUntrackedS = 0.0; // MOCK_XR_EYES_UNTRACKED
static int gEyesTrackedSaid = 0;
static int64_t gT0 = 0, gPeriod = 8333333, gEndAt = 0;
// Sessions begun so far. A later session (an app that ended its session and made a new one)
// keeps the first one's timeline: script times, shown dumps and MOCK_XR_SECONDS count from the
// first xrBeginSession; the refresh count is resynced (gResync) at its first xrWaitFrame.
static int gSessionsBegun = 0, gResync = 0;
// AzaharFrame flat2: instances and the sessions made on the current one. MOCK_XR_FOCUS_ONCE=1
// acts as SteamVR does: only the first session of an instance captures the scene focus, so a later
// one gets no controller input (every action inactive) and an ERROR says so.
static int gInstances = 0, gSessionsOnInstance = 0, gFocusOnce = 0, gNoFocus = 0, gNoFocusSaid = 0;

// AzaharFrame reticle: a scripted head (input script path /user/head/pose): it replaces the sway
// from its first event on.
static int gHeadScripted = 0;
static XrPosef gHeadPose;

// AzaharFrame fovscale: a triangle wave, `rate` degrees a second, `amp` degrees either way, in
// radians.
static float triangleRad(XrTime t, double rate, double amp) {
    const double period = 4.0 * amp / rate;
    const double phase = fmod((double)(t - gT0) / 1e9, period) / period;
    const double tri = phase < 0.5 ? 4.0 * phase - 1.0 : 3.0 - 4.0 * phase;
    return (float)(amp * tri * 3.14159265358979 / 180.0);
}

// AzaharFrame fovscale: the head's roll at `t` (MOCK_XR_ROLL), radians; 0 without it.
static float headRoll(XrTime t) {
    return gRollRate > 0.0 && !gHeadScripted ? triangleRad(t, gRollRate, gRollAmp) : 0.0f;
}

// The head: 1.6 m up, turning about the vertical axis (and rolling, MOCK_XR_ROLL).
static XrPosef headAt(XrTime t) {
    if (gHeadScripted) return gHeadPose;
    float yaw = 0;
    if (gTurnRate > 0.0) {
        // AzaharFrame turns: a triangle wave, the same speed all the way, turning back at the ends.
        const double period = 4.0 * gTurnAmp / gTurnRate;
        const double phase = fmod((double)(t - gT0) / 1e9, period) / period;
        const double tri = phase < 0.5 ? 4.0 * phase - 1.0 : 3.0 - 4.0 * phase;
        yaw = (float)(gTurnAmp * tri * 3.14159265358979 / 180.0);
    } else if (gSway) {
        yaw = (float)(0.3 * sin((double)(t - gT0) / 1e9 * 2.0 * 3.14159265 * 0.5));
    }
    // The eyes this far ahead of the neck they turn about: they move with the turn.
    const float n = (float)gNeck;
    XrPosef p = {{0, sinf(yaw * 0.5f), 0, cosf(yaw * 0.5f)}, {-n * sinf(yaw), 1.6f, n - n * cosf(yaw)}};
    const float roll = headRoll(t);
    if (roll != 0.0f) {
        // About the head's own forward axis, after the yaw: yaw x roll(z).
        const XrQuaternionf qr = {0, 0, sinf(roll * 0.5f), cosf(roll * 0.5f)};
        p.orientation = qmul(p.orientation, qr);
    }
    return p;
}

// ---- paths -----------------------------------------------------------------

static XrPath gPaths[1024];
static char gPathStr[1024][128];
static int gPathCount = 0;

static const char* pathStr(XrPath p) {
    for (int k = 0; k < gPathCount; k++)
        if (gPaths[k] == p) return gPathStr[k];
    return "";
}

// ---- extensions ------------------------------------------------------------

static char gExtNames[64][XR_MAX_EXTENSION_NAME_SIZE];
static int gExtCount = 0;
static int gFrameControllerExt = 0;  // XR_VALVE_frame_controller_interaction enabled
static int gFocus3Ext = 0;           // AzaharVR: XR_HTC_vive_focus3_controller_interaction enabled
static int gEyeGazeExt = 0;          // PSXR foveation: XR_EXT_eye_gaze_interaction enabled
static int gCylinderExt = 0;        // XR_KHR_composition_layer_cylinder enabled

static XrResult XRAPI_CALL mEnumExt(const char* layer, uint32_t cap, uint32_t* count, XrExtensionProperties* props) {
    (void)layer;
    *count = (uint32_t)gExtCount;
    if (cap == 0) return XR_SUCCESS;
    if (cap < (uint32_t)gExtCount) return XR_ERROR_SIZE_INSUFFICIENT;
    for (int i = 0; i < gExtCount; i++) {
        memset(props[i].extensionName, 0, sizeof(props[i].extensionName));
        strcpy(props[i].extensionName, gExtNames[i]);
        props[i].extensionVersion = 1;
    }
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL mCreateInstance(const XrInstanceCreateInfo* ci, XrInstance* out) {
    char line[2048] = "";
    XrResult res = XR_SUCCESS;
    for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) {
        const char* name = ci->enabledExtensionNames[i];
        int known = 0;
        for (int k = 0; k < gExtCount; k++) known |= !strcmp(gExtNames[k], name);
        if (!known) {
            mock_error("createInstance with extension %s, which the runtime does not offer", name);
            res = XR_ERROR_EXTENSION_NOT_PRESENT;
        }
        if (!strcmp(name, "XR_VALVE_frame_controller_interaction")) gFrameControllerExt = 1;
        if (!strcmp(name, "XR_HTC_vive_focus3_controller_interaction")) gFocus3Ext = 1;
        if (!strcmp(name, "XR_EXT_eye_gaze_interaction")) gEyeGazeExt = 1;
        if (!strcmp(name, "XR_KHR_composition_layer_cylinder")) gCylinderExt = 1;
        if (strlen(line) + strlen(name) + 2 < sizeof(line)) {
            strcat(line, " ");
            strcat(line, name);
        }
    }
    trace("createInstance extensions:%s", line);
    if (res != XR_SUCCESS) return res;
    gInstances++;
    gSessionsOnInstance = 0;
    mock_vk_instance_made();
    if (gInstances > 1) trace("createInstance again (%d)", gInstances);
    *out = (XrInstance)(uintptr_t)1;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mDestroyInstance(XrInstance i) {
    (void)i;
    trace("destroyInstance");
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mResultToString(XrInstance i, XrResult r, char buf[XR_MAX_RESULT_STRING_SIZE]) {
    (void)i;
    snprintf(buf, XR_MAX_RESULT_STRING_SIZE, "XrResult_%d", (int)r);
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mGetInstanceProps(XrInstance i, XrInstanceProperties* p) {
    (void)i;
    p->runtimeVersion = XR_MAKE_VERSION(0, 1, 0);
    const char* rn = getenv("MOCK_XR_RUNTIME_NAME");
    snprintf(p->runtimeName, sizeof(p->runtimeName), "%s", rn && rn[0] ? rn : "xrmock");
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mGetSystem(XrInstance i, const XrSystemGetInfo* gi, XrSystemId* id) {
    (void)i;
    (void)gi;
    *id = 1;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mGetSystemProps(XrInstance i, XrSystemId s, XrSystemProperties* p) {
    (void)i;
    (void)s;
    strcpy(p->systemName, "mock frame");
    p->graphicsProperties.maxSwapchainImageWidth = 4096;
    p->graphicsProperties.maxSwapchainImageHeight = 4096;
    p->graphicsProperties.maxLayerCount = 16;
    p->trackingProperties.orientationTracking = XR_TRUE;
    p->trackingProperties.positionTracking = XR_TRUE;
    for (XrBaseOutStructure* n = (XrBaseOutStructure*)p->next; n; n = n->next) {
        if (n->type == XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT) {
            ((XrSystemEyeGazeInteractionPropertiesEXT*)n)->supportsEyeGazeInteraction = XR_TRUE;
        }
        if (n->type == XR_TYPE_SYSTEM_SPACE_WARP_PROPERTIES_FB) {
            XrSystemSpaceWarpPropertiesFB* w = (XrSystemSpaceWarpPropertiesFB*)n;
            w->recommendedMotionVectorImageRectWidth = 420;
            w->recommendedMotionVectorImageRectHeight = 440;
        }
    }
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mEnumViewConfigs(XrInstance i, XrSystemId s, uint32_t cap, uint32_t* count, XrViewConfigurationType* t) {
    (void)i;
    (void)s;
    *count = 1;
    if (cap && t) t[0] = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mGetViewConfigProps(XrInstance i, XrSystemId s, XrViewConfigurationType t, XrViewConfigurationProperties* p) {
    (void)i;
    (void)s;
    p->viewConfigurationType = t;
    p->fovMutable = XR_FALSE;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mEnumBlend(XrInstance i, XrSystemId s, XrViewConfigurationType t, uint32_t cap, uint32_t* count, XrEnvironmentBlendMode* m) {
    (void)i;
    (void)s;
    (void)t;
    // XRMOCK_ALPHA_BLEND=1 also offers alpha blending, as SteamVR on the Frame is said to.
    const char* alpha = getenv("XRMOCK_ALPHA_BLEND");
    const int with_alpha = alpha && alpha[0] == '1';
    *count = with_alpha ? 2 : 1;
    if (cap && m) {
        m[0] = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        if (with_alpha && cap > 1) m[1] = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
    }
    return XR_SUCCESS;
}

// ---- spaces ----------------------------------------------------------------

enum { SP_LOCAL, SP_STAGE, SP_VIEW, SP_ACTION };
typedef struct {
    int kind;
    int act;      // SP_ACTION: the action index
    XrPath sub;   // SP_ACTION: /user/hand/left or right
    XrPosef offset;
} Space;
#define MAXSP 256
static Space gSp[MAXSP];
static int gSpCount = 0;
static const char* kSpaceNames[] = {"local", "stage", "view", "action"};

static XrSpace newSpace(int kind, int act, XrPath sub, XrPosef off) {
    LOCK();
    if (gSpCount >= MAXSP) {
        UNLOCK();
        return XR_NULL_HANDLE;
    }
    gSp[gSpCount] = (Space){kind, act, sub, off};
    XrSpace h = (XrSpace)(uintptr_t)(100 + gSpCount++);
    UNLOCK();
    return h;
}
static Space* spaceOf(XrSpace s) {
    uintptr_t i = (uintptr_t)s;
    if (i < 100 || i - 100 >= (uintptr_t)gSpCount) return NULL;
    return &gSp[i - 100];
}

// ---- actions and scripted input --------------------------------------------

typedef struct {
    char name[XR_MAX_ACTION_NAME_SIZE];
    XrActionType type;
} Act;
#define MAXACT 256
static Act gAct[MAXACT];
static int gActCount = 0;

typedef struct {
    int act;
    int profile;  // index into gProfiles
    char path[128];
} Bind;
#define MAXBIND 2048
static Bind gBind[MAXBIND];
static int gBindCount = 0;

static const char* kProfiles[] = {"/interaction_profiles/valve/frame_controller", "/interaction_profiles/khr/simple_controller",
                                  "/interaction_profiles/oculus/touch_controller", "/interaction_profiles/meta/touch_controller_plus",
                                  "/interaction_profiles/valve/index_controller",
                                  // AzaharVR: the Vive Focus 3 and XR Elite controllers (XR_HTC_vive_focus3_controller_interaction)
                                  "/interaction_profiles/htc/vive_focus3_controller"};
#define NPROFILES 6
#define PROFILE_FOCUS3 5
// PSXR foveation: XR_EXT_eye_gaze_interaction's profile. Not a controller: its bindings are live beside the active
// controller profile's. The gaze pose is active only while the input script gives one
// (/user/eyes_ext/input/gaze_ext/pose, x y z [yaw pitch | quaternion] in the HEAD's space, -Z ahead), as a
// runtime without a tracked gaze.
#define EYE_GAZE_PROFILE "/interaction_profiles/ext/eye_gaze_interaction"
#define PROFILE_EYE_GAZE NPROFILES
static int gProfileSuggested[NPROFILES];
static int gProfile = -1;  // the active profile once the action sets are attached
static int gAttached = 0, gSynced = 0;

// Injected input, by full input path.
typedef struct {
    char path[128];
    double v[2];
    XrPosef pose;
    int isPose;
} In;
#define MAXIN 256
static In gIn[MAXIN], gInPrev[MAXIN];
static int gInCount = 0;

typedef struct {
    double when;  // seconds since the session began, or
    int frame;    // a frame number (when < 0)
    char path[128];
    int n;
    double v[7];
    int lost;  // PSXR: "none", the pose is gone (closed eyes)
    int applied;
} Ev;
#define MAXEV 4096
static Ev gEv[MAXEV];
static int gEvCount = 0;

static In* inFind(In* tab, const char* path) {
    for (int i = 0; i < gInCount; i++)
        if (!strcmp(tab[i].path, path)) return &tab[i];
    return NULL;
}
static In* inGet(const char* path) {
    In* in = inFind(gIn, path);
    if (in) return in;
    if (gInCount >= MAXIN) return NULL;
    memset(&gIn[gInCount], 0, sizeof(In));
    memset(&gInPrev[gInCount], 0, sizeof(In));
    strncpy(gIn[gInCount].path, path, sizeof(gIn[0].path) - 1);
    strncpy(gInPrev[gInCount].path, path, sizeof(gInPrev[0].path) - 1);
    gIn[gInCount].pose = gInPrev[gInCount].pose = pident();
    return &gIn[gInCount++];
}

// A scalar value of an input path: exact, or a component (/x /y) of a 2D one.
static int inValue(In* tab, const char* path, double* x, double* y) {
    In* in = inFind(tab, path);
    if (in && !in->isPose) {
        *x = in->v[0];
        *y = in->v[1];
        return 1;
    }
    size_t n = strlen(path);
    if (n > 2 && (!strcmp(path + n - 2, "/x") || !strcmp(path + n - 2, "/y"))) {
        char parent[128];
        memcpy(parent, path, n - 2);
        parent[n - 2] = 0;
        in = inFind(tab, parent);
        if (in && !in->isPose) {
            *x = path[n - 1] == 'x' ? in->v[0] : in->v[1];
            *y = 0;
            return 1;
        }
    }
    return 0;
}

static void loadScript(const char* file) {
    FILE* f = fopen(file, "r");
    if (!f) {
        fprintf(stderr, "xrmock: cannot read MOCK_XR_INPUT_SCRIPT %s\n", file);
        return;
    }
    char line[512];
    while (fgets(line, sizeof(line), f) && gEvCount < MAXEV) {
        char* hash = strchr(line, '#');
        if (hash) *hash = 0;
        char* tok[16];
        int nt = 0;
        for (char* t = strtok(line, " \t\r\n"); t && nt < 16; t = strtok(NULL, " \t\r\n")) tok[nt++] = t;
        if (nt < 3) continue;
        Ev* e = &gEv[gEvCount];
        memset(e, 0, sizeof(*e));
        if (tok[0][0] == 'f') {
            e->frame = atoi(tok[0] + 1);
            e->when = -1;
        } else {
            e->when = atof(tok[0]);
            e->frame = -1;
        }
        strncpy(e->path, tok[1], sizeof(e->path) - 1);
        for (int i = 2; i < nt && e->n < 7; i++) {
            if (!strcmp(tok[i], "none")) e->lost = 1;
            else if (!strcmp(tok[i], "true")) e->v[e->n++] = 1;
            else if (!strcmp(tok[i], "false")) e->v[e->n++] = 0;
            else e->v[e->n++] = atof(tok[i]);
        }
        gEvCount++;
    }
    fclose(f);
}

// Applies the script events that are due; at a sync.
static void applyScript(void) {
    double now = gT0 ? (double)(nowNs() - gT0) / 1e9 : 0.0;
    for (int i = 0; i < gInCount; i++) gInPrev[i] = gIn[i];
    for (int i = 0; i < gEvCount; i++) {
        Ev* e = &gEv[i];
        if (e->applied) continue;
        if (e->when >= 0 ? now < e->when : gFrame < e->frame) continue;
        e->applied = 1;
        In* in = inGet(e->path);
        if (!in) continue;
        size_t n = strlen(e->path);
        if (n > 5 && !strcmp(e->path + n - 5, "/pose")) {
            // pos x y z, then nothing, "yaw pitch" in degrees, or a quaternion; "none": lost
            in->isPose = !e->lost;
            if (e->lost) {
                trace("input %s none", e->path);
                continue;
            }
            in->pose = pident();
            if (e->n >= 3) in->pose.position = (XrVector3f){(float)e->v[0], (float)e->v[1], (float)e->v[2]};
            if (e->n == 5) in->pose.orientation = qyawpitch((float)e->v[3], (float)e->v[4]);
            if (e->n == 7) in->pose.orientation = (XrQuaternionf){(float)e->v[3], (float)e->v[4], (float)e->v[5], (float)e->v[6]};
            trace("input %s pose %.2f %.2f %.2f", e->path, in->pose.position.x, in->pose.position.y, in->pose.position.z);
            if (!strcmp(e->path, "/user/head/pose")) {
                // AzaharFrame reticle: LOCAL begins at the head, 1.6 m up
                gHeadPose = in->pose;
                gHeadPose.position.y += 1.6f;
                gHeadScripted = 1;
                if (e->n == 5) trace("head yaw=%.2f pitch=%.2f", e->v[3], e->v[4]);
                continue;
            }
        } else {
            in->v[0] = e->n > 0 ? e->v[0] : 0;
            in->v[1] = e->n > 1 ? e->v[1] : 0;
            trace("input %s %.3f %.3f", e->path, in->v[0], in->v[1]);
        }
        int bound = 0;
        for (int b = 0; b < gBindCount; b++) {
            if (gBind[b].profile != gProfile && gBind[b].profile != PROFILE_EYE_GAZE) continue;
            const char* bp = gBind[b].path;
            size_t bl = strlen(bp);
            if (!strcmp(bp, e->path) || (!strncmp(bp, e->path, bl) && e->path[bl] == '/') ||
                (!strncmp(bp, e->path, strlen(e->path)) && bp[strlen(e->path)] == '/'))
                bound = 1;
        }
        if (!bound) trace("WARN input %s is bound by no action", e->path);
    }
}

static XrResult XRAPI_CALL mCreateActionSet(XrInstance i, const XrActionSetCreateInfo* ci, XrActionSet* o) {
    (void)i;
    (void)ci;
    *o = (XrActionSet)(uintptr_t)3;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mCreateAction(XrActionSet s, const XrActionCreateInfo* ci, XrAction* o) {
    (void)s;
    LOCK();
    if (gActCount >= MAXACT) {
        UNLOCK();
        return XR_ERROR_LIMIT_REACHED;
    }
    for (int i = 0; i < gActCount; i++) {
        if (!strcmp(gAct[i].name, ci->actionName)) {
            UNLOCK();
            mock_error("createAction %s twice", ci->actionName);
            return XR_ERROR_NAME_DUPLICATED;
        }
    }
    strncpy(gAct[gActCount].name, ci->actionName, XR_MAX_ACTION_NAME_SIZE - 1);
    gAct[gActCount].type = ci->actionType;
    *o = (XrAction)(uintptr_t)(200 + gActCount++);
    UNLOCK();
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mDestroyHandle(uint64_t h) {
    (void)h;
    return XR_SUCCESS;
}
// The app has one action set: destroying it frees its action names and bindings, so a new
// session can make, suggest and attach them again (as a runtime does).
static XrResult XRAPI_CALL mDestroyActionSet(XrActionSet h) {
    LOCK();
    gActCount = 0;
    gBindCount = 0;
    memset(gProfileSuggested, 0, sizeof(gProfileSuggested));
    gAttached = 0;
    gProfile = -1;
    trace("destroyActionSet");
    UNLOCK();
    return mDestroyHandle((uint64_t)(uintptr_t)h);
}
static XrResult XRAPI_CALL mDestroyAction(XrAction h) { return mDestroyHandle((uint64_t)(uintptr_t)h); }

static XrResult XRAPI_CALL mStringToPath(XrInstance i, const char* s, XrPath* p) {
    (void)i;
    LOCK();
    for (int k = 0; k < gPathCount; k++)
        if (!strcmp(gPathStr[k], s)) {
            *p = gPaths[k];
            UNLOCK();
            return XR_SUCCESS;
        }
    if (gPathCount >= 1024) {
        UNLOCK();
        return XR_ERROR_LIMIT_REACHED;
    }
    strncpy(gPathStr[gPathCount], s, 127);
    gPaths[gPathCount] = (XrPath)(5000 + gPathCount);
    *p = gPaths[gPathCount++];
    UNLOCK();
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mPathToString(XrInstance i, XrPath p, uint32_t cap, uint32_t* len, char* buf) {
    (void)i;
    LOCK();
    for (int k = 0; k < gPathCount; k++)
        if (gPaths[k] == p) {
            *len = (uint32_t)strlen(gPathStr[k]) + 1;
            if (cap) strncpy(buf, gPathStr[k], cap);
            UNLOCK();
            return XR_SUCCESS;
        }
    UNLOCK();
    return XR_ERROR_PATH_INVALID;
}

static XrResult XRAPI_CALL mSuggest(XrInstance i, const XrInteractionProfileSuggestedBinding* b) {
    (void)i;
    const char* prof = pathStr(b->interactionProfile);
    int pi = -1;
    for (int k = 0; k < NPROFILES; k++)
        if (!strcmp(prof, kProfiles[k])) pi = k;
    if (!strcmp(prof, EYE_GAZE_PROFILE)) { // PSXR foveation
        if (!gEyeGazeExt) {
            mock_error("suggested bindings for %s without XR_EXT_eye_gaze_interaction", prof);
            return XR_ERROR_PATH_UNSUPPORTED;
        }
        pi = PROFILE_EYE_GAZE;
    }
    if (pi < 0) {
        mock_error("suggested bindings for unknown profile %s", prof);
        return XR_ERROR_PATH_UNSUPPORTED;
    }
    if (pi == 0 && !gFrameControllerExt) {
        mock_error("suggested bindings for %s without XR_VALVE_frame_controller_interaction", prof);
        return XR_ERROR_PATH_UNSUPPORTED;
    }
    if (pi == PROFILE_FOCUS3 && !gFocus3Ext) {
        mock_error("suggested bindings for %s without XR_HTC_vive_focus3_controller_interaction", prof);
        return XR_ERROR_PATH_UNSUPPORTED;
    }
    LOCK();
    if (gAttached) {
        UNLOCK();
        return XR_ERROR_ACTIONSETS_ALREADY_ATTACHED;
    }
    // A new suggestion for a profile replaces the old one.
    int w = 0;
    for (int k = 0; k < gBindCount; k++)
        if (gBind[k].profile != pi) gBind[w++] = gBind[k];
    gBindCount = w;
    for (uint32_t k = 0; k < b->countSuggestedBindings && gBindCount < MAXBIND; k++) {
        Bind* bd = &gBind[gBindCount++];
        bd->act = (int)((uintptr_t)b->suggestedBindings[k].action - 200);
        bd->profile = pi;
        strncpy(bd->path, pathStr(b->suggestedBindings[k].binding), sizeof(bd->path) - 1);
        bd->path[sizeof(bd->path) - 1] = 0;
    }
    if (pi < NPROFILES) gProfileSuggested[pi] = 1;
    trace("suggestBindings %s count=%u", prof, b->countSuggestedBindings);
    UNLOCK();
    return XR_SUCCESS;
}

// ---- events ----------------------------------------------------------------

#define EV_PROFILE_CHANGED 1000
static int gEventQueue[16], gEventCount = 0;
static int gQuitSent = 0;

static void pushState(int s) {
    LOCK();
    if (gEventCount < 16) gEventQueue[gEventCount++] = s;
    UNLOCK();
}

static XrResult XRAPI_CALL mAttach(XrSession s, const XrSessionActionSetsAttachInfo* a) {
    (void)s;
    (void)a;
    LOCK();
    gAttached = 1;
    // AzaharVR: MOCK_XR_PROFILE picks the controllers that are "connected" (vendor/name, as
    // oculus/touch_controller, or the full path); without it the first profile with bindings,
    // the Frame's first, as before.
    const char* want = getenv("MOCK_XR_PROFILE");
    if (want && *want) {
        gProfile = -1;
        for (int k = 0; k < NPROFILES; k++) {
            const char* tail = kProfiles[k] + strlen("/interaction_profiles/");
            if (!strcmp(want, kProfiles[k]) || !strcmp(want, tail)) gProfile = k;
        }
        if (gProfile < 0) {
            mock_error("MOCK_XR_PROFILE=%s is not a profile the mock knows", want);
        } else if (!gProfileSuggested[gProfile]) {
            mock_error("MOCK_XR_PROFILE=%s: the app suggested no bindings for it", want);
            gProfile = -1;
        }
    } else {
        gProfile = gProfileSuggested[0] ? 0 : -1;
        for (int k = 1; k < NPROFILES && gProfile < 0; k++)
            if (gProfileSuggested[k]) gProfile = k;
    }
    trace("attachActionSets profile=%s", gProfile >= 0 ? kProfiles[gProfile] : "none");
    if (gProfile >= 0) pushState(EV_PROFILE_CHANGED);
    UNLOCK();
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mSync(XrSession s, const XrActionsSyncInfo* a) {
    (void)s;
    (void)a;
    LOCK();
    if (!gAttached) {
        UNLOCK();
        return XR_ERROR_ACTIONSET_NOT_ATTACHED;
    }
    if (gNoFocus) {
        // As SteamVR with a second session on one instance: synced, but nothing is active.
        gSynced = 0;
        if (!gNoFocusSaid) {
            gNoFocusSaid = 1;
            mock_error("syncActions: session %d of one instance has no input focus: SteamVR gives the controllers only to an instance's first session (MOCK_XR_FOCUS_ONCE)", gSessionsOnInstance);
        }
        UNLOCK();
        return XR_SUCCESS;
    }
    gSynced = 1;
    applyScript();
    UNLOCK();
    return XR_SUCCESS;
}

// The state of an action for a subaction path: 1 when it has a binding in the
// active profile.  `tab`: the live or previous input table.
static int actionState(XrAction action, XrPath sub, In* tab, double* x, double* y) {
    int ai = (int)((uintptr_t)action - 200);
    const char* subs = sub ? pathStr(sub) : "";
    size_t sl = strlen(subs);
    int bound = 0;
    *x = *y = 0;
    for (int b = 0; b < gBindCount; b++) {
        if (gBind[b].act != ai || (gBind[b].profile != gProfile && gBind[b].profile != PROFILE_EYE_GAZE)) continue;
        if (sl && (strncmp(gBind[b].path, subs, sl) || gBind[b].path[sl] != '/')) continue;
        if (gBind[b].profile == PROFILE_EYE_GAZE) { // PSXR foveation: a gaze only while the script gives one
            In* in = inFind(tab, gBind[b].path);
            if (!in || !in->isPose) continue;
        }
        bound = 1;
        double vx, vy;
        if (inValue(tab, gBind[b].path, &vx, &vy) && fabs(vx) + fabs(vy) > fabs(*x) + fabs(*y)) {
            *x = vx;
            *y = vy;
        }
    }
    return bound;
}

static XrResult stateCheck(const XrActionStateGetInfo* g, XrActionType want) {
    int ai = (int)((uintptr_t)g->action - 200);
    if (ai < 0 || ai >= gActCount) return XR_ERROR_HANDLE_INVALID;
    if (gAct[ai].type != want) {
        mock_error("action %s read with the wrong type", gAct[ai].name);
        return XR_ERROR_ACTION_TYPE_MISMATCH;
    }
    if (!gAttached) {
        mock_error("action %s read before the action sets were attached", gAct[ai].name);
        return XR_ERROR_ACTIONSET_NOT_ATTACHED;
    }
    return XR_SUCCESS;
}

static XrResult XRAPI_CALL mGetBool(XrSession s, const XrActionStateGetInfo* g, XrActionStateBoolean* o) {
    (void)s;
    LOCK();
    XrResult r = stateCheck(g, XR_ACTION_TYPE_BOOLEAN_INPUT);
    if (r == XR_SUCCESS) {
        double x, y, px, py;
        int bound = actionState(g->action, g->subactionPath, gIn, &x, &y);
        actionState(g->action, g->subactionPath, gInPrev, &px, &py);
        o->isActive = gSynced && bound ? XR_TRUE : XR_FALSE;
        o->currentState = o->isActive && (x > 0.5 || x < -0.5) ? XR_TRUE : XR_FALSE;
        o->changedSinceLastSync = o->isActive && ((x > 0.5 || x < -0.5) != (px > 0.5 || px < -0.5)) ? XR_TRUE : XR_FALSE;
        o->lastChangeTime = 0;
    }
    UNLOCK();
    return r;
}
static XrResult XRAPI_CALL mGetFloat(XrSession s, const XrActionStateGetInfo* g, XrActionStateFloat* o) {
    (void)s;
    LOCK();
    XrResult r = stateCheck(g, XR_ACTION_TYPE_FLOAT_INPUT);
    if (r == XR_SUCCESS) {
        double x, y, px, py;
        int bound = actionState(g->action, g->subactionPath, gIn, &x, &y);
        actionState(g->action, g->subactionPath, gInPrev, &px, &py);
        o->isActive = gSynced && bound ? XR_TRUE : XR_FALSE;
        o->currentState = o->isActive ? (float)x : 0.0f;
        o->changedSinceLastSync = o->isActive && x != px ? XR_TRUE : XR_FALSE;
        o->lastChangeTime = 0;
    }
    UNLOCK();
    return r;
}
static XrResult XRAPI_CALL mGetVec2(XrSession s, const XrActionStateGetInfo* g, XrActionStateVector2f* o) {
    (void)s;
    LOCK();
    XrResult r = stateCheck(g, XR_ACTION_TYPE_VECTOR2F_INPUT);
    if (r == XR_SUCCESS) {
        double x, y, px, py;
        int bound = actionState(g->action, g->subactionPath, gIn, &x, &y);
        actionState(g->action, g->subactionPath, gInPrev, &px, &py);
        o->isActive = gSynced && bound ? XR_TRUE : XR_FALSE;
        o->currentState.x = o->isActive ? (float)x : 0.0f;
        o->currentState.y = o->isActive ? (float)y : 0.0f;
        o->changedSinceLastSync = o->isActive && (x != px || y != py) ? XR_TRUE : XR_FALSE;
        o->lastChangeTime = 0;
    }
    UNLOCK();
    return r;
}
static XrResult XRAPI_CALL mGetPoseState(XrSession s, const XrActionStateGetInfo* g, XrActionStatePose* o) {
    (void)s;
    LOCK();
    XrResult r = stateCheck(g, XR_ACTION_TYPE_POSE_INPUT);
    if (r == XR_SUCCESS) {
        double x, y;
        o->isActive = gSynced && actionState(g->action, g->subactionPath, gIn, &x, &y) ? XR_TRUE : XR_FALSE;
    }
    UNLOCK();
    return r;
}
static XrResult XRAPI_CALL mHaptic(XrSession s, const XrHapticActionInfo* h, const XrHapticBaseHeader* b) {
    (void)s;
    const XrHapticVibration* v = (const XrHapticVibration*)b;
    int ai = (int)((uintptr_t)h->action - 200);
    if (b->type == XR_TYPE_HAPTIC_VIBRATION)
        trace("haptic %s %s amp=%.2f freq=%.0f dur=%lld", ai >= 0 && ai < gActCount ? gAct[ai].name : "?", pathStr(h->subactionPath), v->amplitude,
              v->frequency, (long long)v->duration);
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mHapticStop(XrSession s, const XrHapticActionInfo* h) {
    (void)s;
    (void)h;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mGetProfile(XrSession s, XrPath p, XrInteractionProfileState* o) {
    (void)s;
    const char* ps = pathStr(p);
    int hand = !strcmp(ps, "/user/hand/left") || !strcmp(ps, "/user/hand/right");
    if (hand && gAttached && gProfile >= 0) {
        XrPath out = XR_NULL_PATH;
        mStringToPath(0, kProfiles[gProfile], &out);
        o->interactionProfile = out;
    } else {
        o->interactionProfile = XR_NULL_PATH;
    }
    return XR_SUCCESS;
}

// ---- session, spaces -------------------------------------------------------

static XrResult XRAPI_CALL mCreateSession(XrInstance i, const XrSessionCreateInfo* ci, XrSession* out) {
    (void)i;
    // Each session's binding, not only the first's: a new session may be on a new device (PSXR
    // qt-cores: pcsx2-qt's PS1/PSP slot ends the session for Flat and makes a new one for VR).
    const MockGfx* bound = NULL;
    for (const XrBaseInStructure* n = (const XrBaseInStructure*)ci->next; n && !bound; n = n->next) {
        for (unsigned t = 0; t < sizeof(kGfxTables) / sizeof(kGfxTables[0]); t++) {
            if (kGfxTables[t]->owns_binding(n->type)) {
                bound = kGfxTables[t];
                char desc[256];
                gGfx = kGfxTables[t];
                gGfx->describe_binding(n, desc, sizeof(desc));
                trace("createSession %s", desc);
                break;
            }
        }
    }
    if (!gGfx) {
        mock_error("createSession: no graphics binding the mock knows");
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    }
    static int sessions = 0;
    if (sessions++ > 0) trace("createSession again (%d)", sessions);
    gSessionsOnInstance++;
    gNoFocus = gFocusOnce && gSessionsOnInstance > 1;
    gNoFocusSaid = 0;
    if (gSessionsOnInstance > 1) trace("createSession: session %d of this instance%s", gSessionsOnInstance, gNoFocus ? ": no input focus (MOCK_XR_FOCUS_ONCE)" : "");
    *out = (XrSession)(uintptr_t)2;
    pushState(XR_SESSION_STATE_IDLE);
    pushState(XR_SESSION_STATE_READY);
    return XR_SUCCESS;
}
static void destroyChainImages(void);
static XrResult XRAPI_CALL mDestroySession(XrSession s) {
    (void)s;
    trace("destroySession");
    destroyChainImages();
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mCreateRefSpace(XrSession s, const XrReferenceSpaceCreateInfo* ci, XrSpace* out) {
    (void)s;
    int kind = SP_STAGE;
    switch (ci->referenceSpaceType) {
    case XR_REFERENCE_SPACE_TYPE_VIEW: kind = SP_VIEW; break;
    case XR_REFERENCE_SPACE_TYPE_LOCAL: kind = SP_LOCAL; break;
    default: kind = SP_STAGE; break;
    }
    *out = newSpace(kind, 0, XR_NULL_PATH, ci->poseInReferenceSpace);
    trace("createReferenceSpace %s", kSpaceNames[kind]);
    return *out ? XR_SUCCESS : XR_ERROR_LIMIT_REACHED;
}
static XrResult XRAPI_CALL mEnumRefSpaces(XrSession s, uint32_t cap, uint32_t* count, XrReferenceSpaceType* t) {
    (void)s;
    *count = 3;
    if (cap >= 3 && t) {
        t[0] = XR_REFERENCE_SPACE_TYPE_VIEW;
        t[1] = XR_REFERENCE_SPACE_TYPE_LOCAL;
        t[2] = XR_REFERENCE_SPACE_TYPE_STAGE;
    }
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mCreateActionSpace(XrSession s, const XrActionSpaceCreateInfo* ci, XrSpace* out) {
    (void)s;
    *out = newSpace(SP_ACTION, (int)((uintptr_t)ci->action - 200), ci->subactionPath, ci->poseInActionSpace);
    return *out ? XR_SUCCESS : XR_ERROR_LIMIT_REACHED;
}
static XrResult XRAPI_CALL mDestroySpace(XrSpace s) {
    (void)s;
    return XR_SUCCESS;
}

// The pose of an action's space in LOCAL space (origin where the head began):
// the script's pose for a path the action is bound to under the hand, else a
// hand at rest.
// PSXR foveation: the scripted gaze of an action bound to the eye gaze profile (head space), if any.
static int gazePose(int act, XrPosef* out) {
    for (int b = 0; b < gBindCount; b++) {
        if (gBind[b].act != act || gBind[b].profile != PROFILE_EYE_GAZE) continue;
        In* in = inFind(gIn, gBind[b].path);
        if (in && in->isPose) {
            *out = in->pose;
            return 1;
        }
    }
    return 0;
}

static XrPosef handPose(int act, XrPath sub) {
    const char* subs = sub ? pathStr(sub) : "";
    size_t sl = strlen(subs);
    for (int b = 0; b < gBindCount; b++) {
        if (gBind[b].act != act || gBind[b].profile != gProfile) continue;
        if (sl && (strncmp(gBind[b].path, subs, sl) || gBind[b].path[sl] != '/')) continue;
        In* in = inFind(gIn, gBind[b].path);
        if (in && in->isPose) return in->pose;
    }
    int left = sl && !strcmp(subs, "/user/hand/left");
    return (XrPosef){{0, 0, 0, 1}, {left ? -0.25f : 0.25f, -0.4f, -0.35f}};
}

static XrPosef worldOf(const Space* sp, XrTime t) {
    XrPosef w;
    switch (sp->kind) {
    case SP_LOCAL: w = (XrPosef){{0, 0, 0, 1}, {0, 1.6f, 0}}; break;  // where the head began
    case SP_VIEW: w = headAt(t); break;
    case SP_ACTION: {
        XrPosef gaze;
        if (gazePose(sp->act, &gaze)) { // PSXR foveation: the eyes look from the head
            w = pmul(headAt(t), gaze);
            break;
        }
        w = pmul((XrPosef){{0, 0, 0, 1}, {0, 1.6f, 0}}, handPose(sp->act, sp->sub));
        break;
    }
    default: w = pident(); break;
    }
    return pmul(w, sp->offset);
}

static XrResult XRAPI_CALL mLocateSpace(XrSpace spc, XrSpace base, XrTime t, XrSpaceLocation* loc) {
    LOCK();
    Space *a = spaceOf(spc), *b = spaceOf(base);
    if (!a || !b) {
        UNLOCK();
        return XR_ERROR_HANDLE_INVALID;
    }
    loc->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT |
                         XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    loc->pose = pmul(pinv(worldOf(b, t)), worldOf(a, t));
    UNLOCK();
    return XR_SUCCESS;
}

// ---- views, swapchains -----------------------------------------------------

static XrResult XRAPI_CALL mEnumViewConfigViews(XrInstance i, XrSystemId s, XrViewConfigurationType t, uint32_t cap, uint32_t* count,
                                                XrViewConfigurationView* v) {
    (void)i;
    (void)s;
    (void)t;
    *count = 2;
    if (cap == 0) return XR_SUCCESS;
    // PSXR display: MOCK_XR_EYE=WxH[,MWxMH] the recommended (and largest) eye image.
    unsigned rw = 1680, rh = 1760, mw = 4096, mh = 4096;
    const char* eye = getenv("MOCK_XR_EYE");
    if (eye) sscanf(eye, "%ux%u,%ux%u", &rw, &rh, &mw, &mh);
    for (int e = 0; e < 2; e++) {
        v[e].recommendedImageRectWidth = rw;
        v[e].recommendedImageRectHeight = rh;
        v[e].maxImageRectWidth = mw;
        v[e].maxImageRectHeight = mh;
        v[e].recommendedSwapchainSampleCount = 1;
        v[e].maxSwapchainSampleCount = 1;
    }
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mEnumFormats(XrSession s, uint32_t cap, uint32_t* count, int64_t* f) {
    (void)s;
    const int64_t* list;
    int n = gGfx->formats(&list);
    *count = (uint32_t)n;
    if (cap == 0) return XR_SUCCESS;
    for (int i = 0; i < n && i < (int)cap; i++) f[i] = list[i];
    return XR_SUCCESS;
}

#define MAXSC 256
typedef struct {
    int w, h, mips, count;
    int layers;  // PSXR picture-fix: array layers (1, or 2: an eye a layer)
    int64_t format;
    void* images;
    int acquired, next;
    int waited;       // of the images acquired, how many were waited for
    int live;
    long releases;    // total
    int lastRel;      // index of the image released last (-1: none)
    int dumped;       // how many of gDumpFrames were dumped
    // AzaharFrame imglag (MOCK_XR_IMAGE_LAG=1): what the last endFrame that submitted this chain
    // carried (its release count and image index), shown with the NEXT endFrame's layer pose;
    // sentRel 0: the last endFrame did not submit it (its next layer shows the newest at once).
    long sentRel;
    int sentIdx;
} Chain;
static Chain gChains[MAXSC];
static int gChainCount = 0;

static XrResult XRAPI_CALL mCreateSwapchain(XrSession s, const XrSwapchainCreateInfo* ci, XrSwapchain* out) {
    (void)s;
    LOCK();
    if (gChainCount >= MAXSC) {
        UNLOCK();
        return XR_ERROR_LIMIT_REACHED;
    }
    const int64_t* fl;
    int nf = gGfx->formats(&fl);
    int okf = 0;
    for (int i = 0; i < nf; i++) okf |= fl[i] == ci->format;
    if (!okf) {
        UNLOCK();
        mock_error("createSwapchain with format 0x%llx, which the runtime does not offer", (long long)ci->format);
        return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED;
    }
    if (ci->arraySize < 1 || ci->arraySize > 2 || ci->faceCount > 1 || ci->sampleCount > 1) {
        UNLOCK();
        mock_error("createSwapchain with arraySize %u faceCount %u sampleCount %u (the mock makes plain images, 2 layers at most)", ci->arraySize, ci->faceCount,
                   ci->sampleCount);
        return XR_ERROR_FEATURE_UNSUPPORTED;
    }
    Chain* c = &gChains[gChainCount];
    memset(c, 0, sizeof(*c));
    c->w = (int)ci->width;
    c->h = (int)ci->height;
    c->layers = (int)ci->arraySize;
    c->mips = (int)ci->mipCount;
    c->format = ci->format;
    c->count = 3;
    c->live = 1;
    c->lastRel = -1;
    c->images = gGfx->create_images(c->format, ci->usageFlags, c->w, c->h, c->mips, c->count, c->layers);
    trace("createSwapchain sc%d %dx%d mips=%d format=0x%llx usage=0x%llx", gChainCount, c->w, c->h, c->mips, (long long)c->format,
          (unsigned long long)ci->usageFlags);
    if (ci->mipCount > 1) {
        // SteamVR on the Frame allocates a Vulkan swapchain image's memory for
        // level 0 only: levels below it are written past the image.
        mock_error("createSwapchain sc%d with %u mip levels: SteamVR allocates one", gChainCount, ci->mipCount);
    }
    *out = (XrSwapchain)(uintptr_t)(1000 + gChainCount);
    gChainCount++;
    UNLOCK();
    return XR_SUCCESS;
}
static Chain* chainOf(XrSwapchain sc) {
    uintptr_t i = (uintptr_t)sc;
    if (i < 1000 || i - 1000 >= (uintptr_t)gChainCount) return NULL;
    return &gChains[i - 1000];
}
static int chainId(XrSwapchain sc) { return (int)((uintptr_t)sc - 1000); }
// PSXR vr-menu: at xrDestroySession the swapchains' images go while the app's device is still
// there (they were left to vkDestroyDevice: a validation error that was the mock's).
static void destroyChainImages(void) {
    LOCK();
    for (int i = 0; i < gChainCount; i++) {
        if (gGfx && gGfx->destroy_images && gChains[i].images) {
            gGfx->destroy_images(gChains[i].images, gChains[i].count);
            gChains[i].images = NULL;
        }
    }
    UNLOCK();
}
static XrResult XRAPI_CALL mDestroySwapchain(XrSwapchain sc) {
    LOCK();
    Chain* c = chainOf(sc);
    if (c) {
        if (c->acquired) mock_error("destroySwapchain sc%d with %d images still acquired", chainId(sc), c->acquired);
        c->live = 0;
        trace("destroySwapchain sc%d releases=%ld", chainId(sc), c->releases);
    }
    UNLOCK();
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mEnumSwapImages(XrSwapchain sc, uint32_t cap, uint32_t* count, XrSwapchainImageBaseHeader* im) {
    Chain* c = chainOf(sc);
    if (!c) return XR_ERROR_HANDLE_INVALID;
    *count = (uint32_t)c->count;
    if (cap == 0) return XR_SUCCESS;
    return gGfx->fill_images(c->images, c->count < (int)cap ? c->count : (int)cap, im);
}

// ---- per-second summary ----------------------------------------------------

static struct {
    int waits, begins, ends;
    int layersMin, layersMax, quads, projs, cyls;
    int rel[MAXSC];
    int busy;
} gSec;
static int gSecIdx = 0;
static long gTotalWaits = 0, gTotalEnds = 0;

static void secReset(void) {
    memset(&gSec, 0, sizeof(gSec));
    gSec.layersMin = 1 << 20;
}

static void secEmit(void) {
    char rel[1024] = "";
    for (int i = 0; i < gChainCount; i++) {
        if (!gChains[i].live) continue;
        char t[32];
        snprintf(t, sizeof(t), " sc%d=%d", i, gSec.rel[i]);
        if (strlen(rel) + strlen(t) < sizeof(rel)) strcat(rel, t);
    }
    trace("summary t=%ds waits=%d begins=%d ends=%d layers=%d..%d quads=%d proj=%d cyl=%d releases:%s busy=%d errors=%d", gSecIdx, gSec.waits,
          gSec.begins, gSec.ends, gSec.ends ? gSec.layersMin : 0, gSec.layersMax, gSec.quads, gSec.projs, gSec.cyls, rel, gSec.busy, gErrors);
    secReset();
}

// Called with the lock held, from the frame and release calls.
static void secTick(void) {
    if (!gT0) return;
    int idx = (int)((nowNs() - gT0) / 1000000000ll);
    if (idx > gSecIdx) {
        gSecIdx = idx;
        secEmit();
    }
}

// ---- image dumps -----------------------------------------------------------

static const char* gDumpDir = NULL;
static int gDumpFrame = -1;  // -1: the last image of each swapchain, at the end
#define MAXDUMPS 64
static int gDumpFrames[MAXDUMPS];  // ascending; gDumpFrame = gDumpFrames[0]
static int gDumpCount = 0;
// MOCK_XR_DUMP_SHOWN=t1,t2,...: at the first xrEndFrame at or after each time (seconds
// since the session began), the image each submitted quad shows (its last released
// one), as sc<id>_shown_f<frame>.png.
static double gShownTimes[MAXDUMPS];
static int gShownCount = 0, gShownNext = 0;

// AzaharFrame projscreen: MOCK_XR_PROJ_SCAN=<t0>,<t1>[,<frames>[,<crop>[,<eyes>[,<crop height>]]]]:
// from t0 to t1 seconds after the session began (at most <frames> endFrames, default 48), the
// middle <crop> x <crop height> pixels (default 1152, the height the width) of each eye of the first projection layer (<eyes>: 1 left, 2 right,
// 3 both, the default) and the top left strip are copied on the app's queue without a wait. After
// the window a thread of the mock reads them: the picture's serial from the strip and the centres
// of the magenta dots (AZAHARFRAME_XR_PROJ_MARKS=1), weighted, in the eye's pixels; one line each:
//   projscan frame=N t=T yaw=Y eye=E serial=S pos=x,y,z q=x,y,z,w fov=l,r,u,d rect=WxH marks=K x,y ...
// with the view's pose and FOV as the layer submitted them (hold.py --proj reads them).
#define SCAN_MAX 128
#define SCAN_CODE_BITS 16
#define SCAN_CODE_CELL 4
typedef struct {
    int frame, eye;
    double t, yaw;
    XrPosef pose;
    XrFovf fov;
    int rw, rh;          // the eye's rect
    int cx, cy, cw, ch;  // the crop, in the eye's rect
    void* copy;
} ScanRec;
static double gScanT0 = -1.0, gScanT1 = -1.0;
static int gScanMaxFrames = 48, gScanCrop = 1152, gScanCropH = 1152, gScanEyes = 3;
static ScanRec gScans[2 * SCAN_MAX];
static int gScanCount = 0, gScanFrames = 0, gScanState = 0;  // 0 waiting, 1 copying, 2 reading, 3 done
static pthread_t gScanThread;

static double srgbToLinear(int v) {
    double c = v / 255.0;
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static void* scanReader(void* arg) {
    (void)arg;
    double lin[256];
    for (int i = 0; i < 256; i++) lin[i] = srgbToLinear(i);
    for (int r = 0; r < gScanCount; r++) {
        ScanRec* s = &gScans[r];
        const int stripW = (SCAN_CODE_BITS + 2) * SCAN_CODE_CELL, stripH = SCAN_CODE_CELL;
        size_t n = (size_t)stripW * stripH * 4 + (size_t)s->cw * s->ch * 4;
        uint8_t* px = (uint8_t*)malloc(n);
        int ok = px && gGfx->read_copy(s->copy, px) == 0;
        gGfx->free_copy(s->copy);
        s->copy = NULL;
        if (!ok) {
            trace("projscan frame=%d eye=%d not read", s->frame, s->eye);
            free(px);
            continue;
        }
        // The serial: a cell's middle pixel, white 1, black 0; then a white and a black cell.
        int serial = 0, valid = 1;
        for (int b = 0; b < SCAN_CODE_BITS + 2; b++) {
            const uint8_t* p = px + ((size_t)(SCAN_CODE_CELL / 2) * stripW + (size_t)b * SCAN_CODE_CELL + SCAN_CODE_CELL / 2) * 4;
            int white = p[0] > 200 && p[1] > 200 && p[2] > 200, black = p[0] < 50 && p[1] < 50 && p[2] < 50;
            if (!white && !black) valid = 0;
            if (b < SCAN_CODE_BITS && white) serial |= 1 << b;
            if (b == SCAN_CODE_BITS && !white) valid = 0;
            if (b == SCAN_CODE_BITS + 1 && !black) valid = 0;
        }
        // The dots: bright magenta cores (4-connected), each centred by the linear weights of the
        // magenta pixels within 4 pixels of its brightest one.
        const uint8_t* img = px + (size_t)stripW * stripH * 4;
        const int W = s->cw, H = s->ch;
        uint8_t* seen = (uint8_t*)calloc((size_t)W * H, 1);
        int* stack = (int*)malloc(sizeof(int) * (size_t)W * H);
        char line[4096];
        int len = 0, marks = 0;
        char pts[3000];
        int plen = 0;
        pts[0] = 0;
#define CORE(i) (img[(i) * 4] >= 128 && img[(i) * 4 + 1] <= 8 && abs((int)img[(i) * 4] - (int)img[(i) * 4 + 2]) <= 8)
#define MAG(i) (img[(i) * 4 + 1] <= 8 && abs((int)img[(i) * 4] - (int)img[(i) * 4 + 2]) <= 12)
        for (int i = 0; seen && stack && i < W * H; i++) {
            if (seen[i] || !CORE(i)) continue;
            int top = 0, size = 0, best = i;
            stack[top++] = i;
            seen[i] = 1;
            while (top) {
                int j = stack[--top];
                size++;
                if (img[j * 4] > img[best * 4]) best = j;
                int x = j % W, y = j / W;
                int nb[4] = {x > 0 ? j - 1 : -1, x < W - 1 ? j + 1 : -1, y > 0 ? j - W : -1, y < H - 1 ? j + W : -1};
                for (int k = 0; k < 4; k++)
                    if (nb[k] >= 0 && !seen[nb[k]] && CORE(nb[k])) {
                        seen[nb[k]] = 1;
                        stack[top++] = nb[k];
                    }
            }
            if (size > 80) continue;  // not a dot (magenta in the picture)
            int bx = best % W, by = best / W;
            // A dot sits on a disc the app drew all in magenta shades (G 0, R = B) 5.5 pixels
            // round: game pixels that happen to be magenta are not ringed by that.
            int ring = 0, ringMag = 0;
            for (int y = by - 4; y <= by + 4; y++)
                for (int x = bx - 4; x <= bx + 4; x++) {
                    if (x < 0 || y < 0 || x >= W || y >= H || (x - bx) * (x - bx) + (y - by) * (y - by) > 20) continue;
                    ring++;
                    ringMag += MAG(y * W + x) ? 1 : 0;
                }
            if (ringMag * 10 < ring * 9) continue;
            double sw = 0, sx = 0, sy = 0;
            for (int y = by - 4; y <= by + 4; y++)
                for (int x = bx - 4; x <= bx + 4; x++) {
                    if (x < 0 || y < 0 || x >= W || y >= H) continue;
                    int j = y * W + x;
                    if (!MAG(j)) continue;
                    double w = lin[img[j * 4]];
                    sw += w;
                    sx += w * (x + 0.5);
                    sy += w * (y + 0.5);
                }
            if (sw <= 0) continue;
            marks++;
            if (plen < (int)sizeof(pts) - 40)
                plen += snprintf(pts + plen, sizeof(pts) - (size_t)plen, " %.4f,%.4f", s->cx + sx / sw, s->cy + sy / sw);
        }
#undef CORE
#undef MAG
        len = snprintf(line, sizeof(line),
                       "projscan frame=%d t=%.6f yaw=%.6f eye=%d serial=%d pos=%.6f,%.6f,%.6f q=%.6f,%.6f,%.6f,%.6f fov=%.6f,%.6f,%.6f,%.6f "
                       "rect=%dx%d marks=%d%s",
                       s->frame, s->t, s->yaw, s->eye, valid ? serial : -1, s->pose.position.x, s->pose.position.y, s->pose.position.z,
                       s->pose.orientation.x, s->pose.orientation.y, s->pose.orientation.z, s->pose.orientation.w, s->fov.angleLeft,
                       s->fov.angleRight, s->fov.angleUp, s->fov.angleDown, s->rw, s->rh, marks, pts);
        (void)len;
        trace("%s", line);
        free(seen);
        free(stack);
        free(px);
    }
    trace("projscan done: %d eye images of %d endFrames read", gScanCount, gScanFrames);
    return NULL;
}

// At an endFrame: the projection layer's eyes copied while in the window; the reader started after it.
static void scanFrame(const XrFrameEndInfo* ei) {
    if (gScanT0 < 0 || gScanState >= 2 || !gGfx || !gGfx->copy_regions) return;
    const double since = (nowNs() - gT0) * 1e-9;
    if (since < gScanT0) return;
    if (since > gScanT1 || gScanFrames >= gScanMaxFrames) {
        gScanState = 2;
        if (pthread_create(&gScanThread, NULL, scanReader, NULL) != 0) gScanState = 3;
        return;
    }
    gScanState = 1;
    for (uint32_t i = 0; i < ei->layerCount; i++) {
        const XrCompositionLayerBaseHeader* l = ei->layers[i];
        if (l->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) continue;
        const XrCompositionLayerProjection* p = (const XrCompositionLayerProjection*)l;
        for (uint32_t e = 0; e < p->viewCount && e < 2; e++) {
            if (!(gScanEyes & (1 << e)) || gScanCount >= 2 * SCAN_MAX) continue;
            const XrCompositionLayerProjectionView* v = &p->views[e];
            Chain* c = chainOf(v->subImage.swapchain);
            if (!c || c->lastRel < 0) continue;
            const XrRect2Di* r = &v->subImage.imageRect;
            ScanRec* s = &gScans[gScanCount];
            s->frame = gFrame;
            s->eye = (int)e;
            s->t = (double)(ei->displayTime - gT0) / 1e9;
            const XrPosef hp = headAt(ei->displayTime);
            s->yaw = 2.0 * atan2((double)hp.orientation.y, (double)hp.orientation.w) * 57.29577951308232;
            s->pose = v->pose;
            s->fov = v->fov;
            s->rw = r->extent.width;
            s->rh = r->extent.height;
            s->cw = gScanCrop < s->rw ? gScanCrop : s->rw;
            s->ch = gScanCropH < s->rh ? gScanCropH : s->rh;
            s->cx = (s->rw - s->cw) / 2;
            s->cy = (s->rh - s->ch) / 2;
            const int rects[8] = {r->offset.x, r->offset.y, (SCAN_CODE_BITS + 2) * SCAN_CODE_CELL, SCAN_CODE_CELL,
                                  r->offset.x + s->cx, r->offset.y + s->cy, s->cw, s->ch};
            s->copy = gGfx->copy_regions(c->images, c->lastRel, c->format, rects, 2);
            if (s->copy) gScanCount++;
        }
        break;  // the first projection layer only
    }
    gScanFrames++;
}

static uint32_t crcTab[256];
static uint32_t crc32(uint32_t crc, const uint8_t* p, size_t n) {
    if (!crcTab[1]) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            crcTab[i] = c;
        }
    }
    crc = ~crc;
    while (n--) crc = crcTab[(crc ^ *p++) & 0xff] ^ (crc >> 8);
    return ~crc;
}
static void be32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
static void chunk(FILE* f, const char* type, const uint8_t* data, uint32_t n) {
    uint8_t h[8];
    be32(h, n);
    memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    if (n) fwrite(data, 1, n, f);
    uint32_t c = crc32(0, (const uint8_t*)type, 4);
    c = crc32(c, data, n);
    uint8_t t[4];
    be32(t, c);
    fwrite(t, 1, 4, f);
}
// RGBA8 as a PNG with stored (uncompressed) deflate blocks: no zlib needed.
static int writePng(const char* path, const uint8_t* rgba, int w, int h) {
    FILE* f = fopen(path, "wb");
    if (!f) return -1;
    size_t row = (size_t)w * 4 + 1, raw = row * (size_t)h;
    uint8_t* z = (uint8_t*)malloc(raw + raw / 65535 * 5 + 64);
    if (!z) {
        fclose(f);
        return -1;
    }
    size_t zn = 0;
    z[zn++] = 0x78;
    z[zn++] = 0x01;
    uint32_t a = 1, b = 0;
    size_t pos = 0;
    while (pos < raw || raw == 0) {
        size_t n = raw - pos > 65535 ? 65535 : raw - pos;
        z[zn++] = pos + n >= raw ? 1 : 0;
        z[zn++] = (uint8_t)n;
        z[zn++] = (uint8_t)(n >> 8);
        z[zn++] = (uint8_t)~n;
        z[zn++] = (uint8_t)(~n >> 8);
        for (size_t i = 0; i < n; i++) {
            size_t k = pos + i;
            uint8_t v = (k % row == 0) ? 0 : rgba[(k / row) * (size_t)w * 4 + (k % row) - 1];
            z[zn++] = v;
            a = (a + v) % 65521;
            b = (b + a) % 65521;
        }
        pos += n;
        if (raw == 0) break;
    }
    be32(z + zn, (b << 16) | a);
    zn += 4;
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13];
    be32(ihdr, (uint32_t)w);
    be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8;
    ihdr[9] = 6;
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, (uint32_t)zn);
    chunk(f, "IEND", NULL, 0);
    free(z);
    return fclose(f);
}

static void dumpImage(int id, int index, const char* tag) {
    Chain* c = &gChains[id];
    if (!gDumpDir || !gGfx->read_image || index < 0 || !c->images) return;
    // PSXR picture-fix: an array swapchain's layers one below the other.
    const int hl = c->h * (c->layers > 1 ? c->layers : 1);
    uint8_t* px = (uint8_t*)malloc((size_t)c->w * (size_t)hl * 4);
    if (!px) return;
    char path[512];
    snprintf(path, sizeof(path), "%s/sc%d_%s.png", gDumpDir, id, tag);
    if (gGfx->read_image(c->images, index, c->w, c->h, c->layers, c->format, px) == 0 && writePng(path, px, c->w, hl) == 0)
        trace("dump sc%d image %d %dx%d%s -> %s", id, index, c->w, c->h, c->layers > 1 ? " (2 layers, one below the other)" : "", path);
    else
        trace("dump sc%d not written (format 0x%llx)", id, (long long)c->format);
    free(px);
}

// ---- acquire / wait / release ----------------------------------------------

static int gReleases = 0, gBusyReleases = 0;
static double gBusyMaxMs = 0.0;
static int gWaitHist[5];
static int gPoseAge[6];  // display time minus locate time in refreshes: <0, 0, 1, 2, 3, more
static int gPoseSets = 0, gPoseSameTime = 0, gPoseEarlier = 0, gPoseLater = 0, gPoseSplit = 0, gPoseUnknown = 0;
// PSXR imm-polish: each tracked picture once, at its first display (the first endFrame whose
// projection layer carries a pose set the one before did not): display time minus the time its
// eyes were located for, in refreshes, -4 or less .. 8 or more. With a host that locates the
// core's eyes for the display time it predicts, this is the actual first display against the
// predicted one (negative: shown before the time it was drawn for).
#define FIRST_LO (-4)
#define FIRST_HI 8
static int gFirstAge[FIRST_HI - FIRST_LO + 1];
static int gFirstSets = 0, gFirstUnknown = 0, gPoseCentre = 0;
static double gFirstSum = 0.0;
static XrPosef gLastProjPose[2];
static int gLastProjSet = 0;
static void checkPoses(const XrCompositionLayerProjection* p, XrTime displayTime);

static XrResult XRAPI_CALL mAcquire(XrSwapchain sc, const XrSwapchainImageAcquireInfo* ai, uint32_t* idx) {
    (void)ai;
    LOCK();
    Chain* c = chainOf(sc);
    if (!c) {
        UNLOCK();
        return XR_ERROR_HANDLE_INVALID;
    }
    if (c->acquired >= c->count) {
        mock_error("acquire sc%d with all images acquired", chainId(sc));
        UNLOCK();
        return XR_ERROR_CALL_ORDER_INVALID;
    }
    *idx = (uint32_t)c->next;
    c->next = (c->next + 1) % c->count;
    c->acquired++;
    trace("acquire sc%d idx=%u", chainId(sc), *idx);
    UNLOCK();
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mWaitImage(XrSwapchain sc, const XrSwapchainImageWaitInfo* wi) {
    (void)wi;
    LOCK();
    Chain* c = chainOf(sc);
    if (!c) {
        UNLOCK();
        return XR_ERROR_HANDLE_INVALID;
    }
    if (c->waited >= c->acquired) {
        mock_error("wait sc%d without an image acquired", chainId(sc));
        UNLOCK();
        return XR_ERROR_CALL_ORDER_INVALID;
    }
    // OpenXR: one image of a swapchain waited for at a time (SteamVR returns
    // XR_ERROR_CALL_ORDER_INVALID, and GalaxyFrame aborted on it in round 3).
    if (c->waited > 0) {
        mock_error("wait sc%d with an image already waited for and not released", chainId(sc));
        UNLOCK();
        return XR_ERROR_CALL_ORDER_INVALID;
    }
    c->waited++;
    UNLOCK();
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mRelease(XrSwapchain sc, const XrSwapchainImageReleaseInfo* ri) {
    (void)ri;
    LOCK();
    Chain* c = chainOf(sc);
    if (!c) {
        UNLOCK();
        return XR_ERROR_HANDLE_INVALID;
    }
    if (c->acquired <= 0) {
        mock_error("release sc%d without acquire", chainId(sc));
        UNLOCK();
        return XR_ERROR_CALL_ORDER_INVALID;
    }
    if (c->waited <= 0) {
        mock_error("release sc%d of an image not waited for", chainId(sc));
        UNLOCK();
        return XR_ERROR_CALL_ORDER_INVALID;
    }
    // Opt-in (MOCK_XR_BUSY_MS): waits for the app's queue to go idle.
    static int busyCheck = -1;
    if (busyCheck < 0) busyCheck = getenv("MOCK_XR_BUSY_MS") != NULL;
    if (busyCheck && gGfx && gGfx->release_wait_ms) {
        static double limit = -1.0;
        if (limit < 0.0) limit = getenv("MOCK_XR_BUSY_MS") ? atof(getenv("MOCK_XR_BUSY_MS")) : 4.0;
        double ms = gGfx->release_wait_ms();
        gReleases++;
        gWaitHist[ms < 0.5 ? 0 : ms < 1.0 ? 1 : ms < 2.0 ? 2 : ms < 4.0 ? 3 : 4]++;
        if (ms > limit) {
            gBusyReleases++;
            gSec.busy++;
            if (ms > gBusyMaxMs) gBusyMaxMs = ms;
            mock_error("release sc%d before the GPU finished (%.1f ms)", chainId(sc), ms);
        }
    }
    int idx = ((c->next - c->acquired) % c->count + c->count) % c->count;
    if (gDumpDir && gDumpFrame >= 0 && c->dumped < gDumpCount && gFrame >= gDumpFrames[c->dumped]) {
        char tag[32];
        snprintf(tag, sizeof(tag), "f%d", gFrame);
        dumpImage(chainId(sc), idx, tag);
        while (c->dumped < gDumpCount && gFrame >= gDumpFrames[c->dumped]) c->dumped++;
    }
    c->acquired--;
    c->waited--;
    c->releases++;
    c->lastRel = idx;
    gSec.rel[chainId(sc)]++;
    trace("release sc%d", chainId(sc));
    secTick();
    UNLOCK();
    return XR_SUCCESS;
}

// ---- session, frames -------------------------------------------------------

static XrResult XRAPI_CALL mBeginSession(XrSession s, const XrSessionBeginInfo* bi) {
    (void)s;
    (void)bi;
    LOCK();
    secReset();
    if (gSessionsBegun++ == 0) {
        gT0 = nowNs();
        const char* secs = getenv("MOCK_XR_SECONDS");
        double limit = secs ? atof(secs) : 20.0;  // 0: no limit
        gEndAt = limit > 0 ? gT0 + (int64_t)(limit * 1e9) : 0;
    } else {
        gResync = 1;
    }
    pushState(XR_SESSION_STATE_SYNCHRONIZED);
    pushState(XR_SESSION_STATE_VISIBLE);
    pushState(XR_SESSION_STATE_FOCUSED);
    trace("beginSession %d at %.2f s", gSessionsBegun, (double)(nowNs() - gT0) / 1e9);
    UNLOCK();
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mEndSession(XrSession s) {
    (void)s;
    // AzaharFrame projscreen: the scan's copies read before the session's images go.
    if (gScanState == 1) {
        gScanState = 2;
        if (pthread_create(&gScanThread, NULL, scanReader, NULL) != 0) gScanState = 3;
    }
    if (gScanState == 2) {
        pthread_join(gScanThread, NULL);
        gScanState = 3;
    }
    LOCK();
    secEmit();
    for (int i = 0; i < gChainCount; i++) {
        Chain* c = &gChains[i];
        if (gDumpDir && gDumpFrame < 0 && c->releases > 0) dumpImage(i, c->lastRel, "last");
        if (c->live) trace("total sc%d %dx%d releases=%ld", i, c->w, c->h, c->releases);
    }
    trace("total waits=%ld ends=%ld errors=%d", gTotalWaits, gTotalEnds, gErrors);
    fprintf(stderr,
            "xrmock: summary: %d errors; %d releases checked for finished GPU work, %d before it finished (worst %.1f ms); "
            "%d projection layers: eyes from one locate for the display time submitted %d, for an earlier one %d, a later one %d; eyes from "
            "different locates %d, poses not from a locate %d\n",
            gErrors, gReleases, gBusyReleases, gBusyMaxMs, gPoseSets, gPoseSameTime, gPoseEarlier, gPoseLater, gPoseSplit, gPoseUnknown);
    if (gPoseSets)
        fprintf(stderr, "xrmock: projection layers by refreshes from the locate to the display time: later %d, 0: %d, 1: %d, 2: %d, 3: %d, more %d\n",
                gPoseAge[0], gPoseAge[1], gPoseAge[2], gPoseAge[3], gPoseAge[4], gPoseAge[5]);
    if (gFirstSets) {
        char hist[512] = "";
        for (int k = FIRST_LO; k <= FIRST_HI; k++) {
            const int n = gFirstAge[k - FIRST_LO];
            if (!n) continue;
            char t[48];
            snprintf(t, sizeof(t), "%s%s%d: %d", hist[0] ? ", " : "", k == FIRST_LO ? "<=" : k == FIRST_HI ? ">=" : "", k, n);
            strcat(hist, t);
        }
        const int known = gFirstSets - gFirstUnknown;
        int median = 0, below = 0;
        for (int k = FIRST_LO; k <= FIRST_HI; k++) {
            below += gFirstAge[k - FIRST_LO];
            if (2 * below >= known) {
                median = k;
                break;
            }
        }
        fprintf(stderr,
                "xrmock: tracked pictures at their first display, refreshes from the time their eyes were located for (actual minus "
                "predicted): %s; median %d, mean %.2f; %d pictures, %d with poses not from a locate (%d projection layers with both eyes "
                "at the centre eye)\n",
                hist, known ? median : 0, known ? gFirstSum / known : 0.0, gFirstSets, gFirstUnknown, gPoseCentre);
    }
    if (gReleases) {
        fprintf(stderr, "xrmock: queue drain time at the releases: <0.5 ms %d, 0.5-1 %d, 1-2 %d, 2-4 %d, >4 %d\n", gWaitHist[0], gWaitHist[1], gWaitHist[2],
                gWaitHist[3], gWaitHist[4]);
    }
    fprintf(stderr, "xrmock: %ld frames waited, %ld submitted, %d errors\n", gTotalWaits, gTotalEnds, gErrors);
    pushState(XR_SESSION_STATE_EXITING);
    trace("endSession");
    UNLOCK();
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mRequestExit(XrSession s) {
    (void)s;
    pushState(XR_SESSION_STATE_STOPPING);
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mPollEvent(XrInstance i, XrEventDataBuffer* ev) {
    (void)i;
    LOCK();
    if (gEventCount == 0) {
        UNLOCK();
        return XR_EVENT_UNAVAILABLE;
    }
    int st = gEventQueue[0];
    memmove(gEventQueue, gEventQueue + 1, (size_t)(--gEventCount) * sizeof(int));
    UNLOCK();
    if (st == EV_PROFILE_CHANGED) {
        XrEventDataInteractionProfileChanged* e = (XrEventDataInteractionProfileChanged*)ev;
        e->type = XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED;
        e->next = NULL;
        e->session = (XrSession)(uintptr_t)2;
        trace("event interactionProfileChanged");
        return XR_SUCCESS;
    }
    XrEventDataSessionStateChanged* e = (XrEventDataSessionStateChanged*)ev;
    e->type = XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED;
    e->next = NULL;
    e->session = (XrSession)(uintptr_t)2;
    e->state = (XrSessionState)st;
    e->time = 0;
    trace("event sessionState=%d", st);
    return XR_SUCCESS;
}

static int gWaits = 0;     // refreshes handed out
static int gWaitedFrames;  // xrWaitFrame calls not yet begun
static int gBegun;         // xrBeginFrame calls not yet ended
static XrResult XRAPI_CALL mWaitFrame(XrSession s, const XrFrameWaitInfo* wi, XrFrameState* fs) {
    (void)s;
    (void)wi;
    int64_t now = nowNs();
    // MOCK_XR_SKIP=1: a frame loop that falls behind loses refreshes, as on a
    // headset (the next frame waits for the next refresh to come).
    static int skip = -1;
    if (skip < 0) skip = getenv("MOCK_XR_SKIP") != NULL;
    LOCK();
    if (gResync || (skip && gT0 && now > gT0 + (int64_t)gWaits * gPeriod + gPeriod / 2)) {
        gResync = 0;
        gWaits = (int)((now - gT0) / gPeriod) + 1;
    }
    int64_t wake = gT0 + (int64_t)gWaits * gPeriod;
    gWaits++;
    UNLOCK();
    if (wake > now) {
        struct timespec ts = {(time_t)((wake - now) / 1000000000ll), (long)((wake - now) % 1000000000ll)};
        nanosleep(&ts, NULL);
    }
    LOCK();
    fs->predictedDisplayTime = wake + 2 * gPeriod;
    fs->predictedDisplayPeriod = gPeriod;
    fs->shouldRender = XR_TRUE;
    if (gEndAt && nowNs() > gEndAt && !gQuitSent) {
        gQuitSent = 1;
        pushState(XR_SESSION_STATE_STOPPING);
    }
    gFrame++;
    gWaitedFrames++;
    gTotalWaits++;
    gSec.waits++;
    trace("waitFrame");
    secTick();
    UNLOCK();
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mBeginFrame(XrSession s, const XrFrameBeginInfo* bi) {
    (void)s;
    (void)bi;
    LOCK();
    if (gWaitedFrames <= 0) {
        mock_error("beginFrame without a waitFrame");
        UNLOCK();
        return XR_ERROR_CALL_ORDER_INVALID;
    }
    gWaitedFrames--;
    gSec.begins++;
    XrResult r = XR_SUCCESS;
    if (gBegun) {
        trace("beginFrame discards the frame begun before it");
        r = XR_FRAME_DISCARDED;
    } else {
        trace("beginFrame");
    }
    gBegun = 1;
    UNLOCK();
    return r;
}
// AzaharFrame imglag: the image an endFrame carries is shown one refresh late, with the next
// endFrame's layer pose, as SteamVR does on the Steam Frame (38/dbl/advisor.md, cause 1a): the
// default, as the app's image lag is 1 by default; MOCK_XR_IMAGE_LAG=0 shows it at once.
static int imageLag(void) {
    static int lag = -1;
    if (lag < 0) lag = !(getenv("MOCK_XR_IMAGE_LAG") && getenv("MOCK_XR_IMAGE_LAG")[0] == '0');
    return lag;
}
// The image a layer of chain `c` shows on this refresh: its release count (the picture) and index.
static long shownRel(const Chain* c, int* idx) {
    if (imageLag() && c->sentRel > 0) {
        if (idx) *idx = c->sentIdx;
        return c->sentRel;
    }
    if (idx) *idx = c->lastRel;
    return c->releases;
}
// AzaharVR xremock: XR_HTC_passthrough (VIVE WAVE, the XR Elite standalone).
static int gHtcPassthrough;
static XrResult XRAPI_CALL mCreatePassthroughHTC(XrSession s, const XrPassthroughCreateInfoHTC* ci, XrPassthroughHTC* out) {
    (void)s;
    if (!ci || ci->type != XR_TYPE_PASSTHROUGH_CREATE_INFO_HTC) mock_error("createPassthroughHTC: bad create info");
    if (gHtcPassthrough) mock_error("createPassthroughHTC while one exists");
    gHtcPassthrough = 1;
    *out = (XrPassthroughHTC)(uintptr_t)0x7701;
    trace("passthroughHTC created");
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mDestroyPassthroughHTC(XrPassthroughHTC p) {
    if (!gHtcPassthrough || p != (XrPassthroughHTC)(uintptr_t)0x7701) mock_error("destroyPassthroughHTC of an unknown handle");
    gHtcPassthrough = 0;
    trace("passthroughHTC destroyed");
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mEndFrame(XrSession s, const XrFrameEndInfo* ei) {
    (void)s;
    char buf[2048] = "";
    // Opt-in (MOCK_XR_END_GPU=1): the call lasts until the app's queue is idle.
    static int endGpu = -1;
    if (endGpu < 0) endGpu = getenv("MOCK_XR_END_GPU") && getenv("MOCK_XR_END_GPU")[0] == '1';
    if (endGpu && gGfx && gGfx->release_wait_ms) gGfx->release_wait_ms();
    LOCK();
    if (!gBegun) {
        mock_error("endFrame without a beginFrame");
        UNLOCK();
        return XR_ERROR_CALL_ORDER_INVALID;
    }
    gBegun = 0;
    int quads = 0, projs = 0, cyls = 0;
    int shown[32];
    int pshown[32], npshown = 0; // PSXR: the projection layers' swapchains
    int nshown = 0;
    XrResult res = XR_SUCCESS;
    // PSXR next-picture: the blend mode, as a runtime checks it: only the ones mEnumBlend offers
    // (XRMOCK_ALPHA_BLEND=1 adds alpha blending). Named in the trace when not opaque.
    if (ei->environmentBlendMode != XR_ENVIRONMENT_BLEND_MODE_OPAQUE) {
        const char* alpha_env = getenv("XRMOCK_ALPHA_BLEND");
        const int alpha_ok = alpha_env && alpha_env[0] == '1';
        if (ei->environmentBlendMode != XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND || !alpha_ok) {
            mock_error("endFrame: environment blend mode %d is not offered", (int)ei->environmentBlendMode);
            UNLOCK();
            return XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED;
        }
        strcat(buf, " blend=alpha_blend");
    }
    for (uint32_t i = 0; i < ei->layerCount; i++) {
        const XrCompositionLayerBaseHeader* l = ei->layers[i];
        char t[320];
        if (l->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            const XrCompositionLayerProjection* p = (const XrCompositionLayerProjection*)l;
            projs++;
            checkPoses(p, ei->displayTime);
            for (uint32_t v = 0; v < p->viewCount; v++) { // PSXR: MOCK_XR_DUMP_SHOWN dumps these too
                int id = chainId(p->views[v].subImage.swapchain), dup = 0;
                for (int k = 0; k < npshown; k++) dup |= pshown[k] == id;
                if (!dup && npshown < 32 && chainOf(p->views[v].subImage.swapchain)) pshown[npshown++] = id;
            }
            snprintf(t, sizeof(t), " proj[flags=%llx", (unsigned long long)p->layerFlags);
            strcat(buf, t);
            for (uint32_t v = 0; v < p->viewCount; v++) {
                const XrCompositionLayerProjectionView* pv = &p->views[v];
                int warp = 0;
                for (const XrBaseInStructure* n = (const XrBaseInStructure*)pv->next; n; n = n->next) warp |= n->type == XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB;
                snprintf(t, sizeof(t), " sc%d:%dx%d%s", chainId(pv->subImage.swapchain), pv->subImage.imageRect.extent.width,
                         pv->subImage.imageRect.extent.height, warp ? "+warp" : "");
                strcat(buf, t);
                // PSXR imm-polish: MOCK_XR_TRACE_POSE: each view's field of view (tangents left, right, up, down).
                if (getenv("MOCK_XR_TRACE_POSE")) {
                    snprintf(t, sizeof(t), " fov=%.3f,%.3f,%.3f,%.3f", tan(-pv->fov.angleLeft), tan(pv->fov.angleRight), tan(pv->fov.angleUp),
                             tan(-pv->fov.angleDown));
                    strcat(buf, t);
                    // =5: its pose too, for a check of what the headset shows where.
                    if (getenv("MOCK_XR_TRACE_POSE")[0] == '5') {
                        const XrPosef* o = &pv->pose;
                        snprintf(t, sizeof(t), " pos=%.5f,%.5f,%.5f q=%.6f,%.6f,%.6f,%.6f", o->position.x, o->position.y, o->position.z,
                                 o->orientation.x, o->orientation.y, o->orientation.z, o->orientation.w);
                        strcat(buf, t);
                    }
                }
            }
            strcat(buf, "]");
        } else if (l->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
            const XrCompositionLayerQuad* q = (const XrCompositionLayerQuad*)l;
            quads++;
            if (nshown < 32 && chainOf(q->subImage.swapchain)) {
                int id = chainId(q->subImage.swapchain), dup = 0;
                for (int k = 0; k < nshown; k++) dup |= shown[k] == id;
                if (!dup) shown[nshown++] = id;
            }
            Chain* c = chainOf(q->subImage.swapchain);
            Space* sp = spaceOf(q->space);
            if (!c) {
                mock_error("endFrame quad layer %u with an unknown swapchain", i);
                res = XR_ERROR_LAYER_INVALID;
                continue;
            }
            if (c->releases == 0) {
                mock_error("endFrame quad layer %u submits sc%d, which has no image released", i, chainId(q->subImage.swapchain));
                res = XR_ERROR_LAYER_INVALID;
            }
            const XrRect2Di* r = &q->subImage.imageRect;
            if (r->offset.x < 0 || r->offset.y < 0 || r->offset.x + r->extent.width > c->w || r->offset.y + r->extent.height > c->h) {
                mock_error("endFrame quad layer %u: image rect %d,%d %dx%d outside sc%d (%dx%d)", i, r->offset.x, r->offset.y, r->extent.width,
                           r->extent.height, chainId(q->subImage.swapchain), c->w, c->h);
                res = XR_ERROR_VALIDATION_FAILURE;
            }
            if ((int)q->subImage.imageArrayIndex >= c->layers) mock_error("endFrame quad layer %u with array index %u", i, q->subImage.imageArrayIndex);
            if (!sp) {
                mock_error("endFrame quad layer %u with an unknown space", i);
                res = XR_ERROR_LAYER_INVALID;
            }
            static int poseTrace = -1;
            if (poseTrace < 0) poseTrace = getenv("MOCK_XR_TRACE_POSE") != NULL;
            // AzaharFrame dbl: MOCK_XR_TRACE_POSE=5 gives 5 decimals (per-refresh slips are hundredths of a degree).
            // AzaharFrame heldquad: the size too (a picture held on a later refresh is resized each refresh).
            const int dp = poseTrace && getenv("MOCK_XR_TRACE_POSE")[0] == '5' ? 5 : 2;
            snprintf(t, sizeof(t), " quad[sc%d:%dx%d at %d,%d eye=%d sp=%s size=%.*fx%.*f", chainId(q->subImage.swapchain), r->extent.width,
                     r->extent.height, r->offset.x, r->offset.y, (int)q->eyeVisibility, sp ? kSpaceNames[sp->kind] : "?", dp, q->size.width, dp,
                     q->size.height);
            strcat(buf, t);
            if (poseTrace) {
                snprintf(t, sizeof(t), " pos=%.*f,%.*f,%.*f q=%.*f,%.*f,%.*f,%.*f", dp, q->pose.position.x, dp, q->pose.position.y, dp,
                         q->pose.position.z, dp, q->pose.orientation.x, dp, q->pose.orientation.y, dp, q->pose.orientation.z, dp,
                         q->pose.orientation.w);
                strcat(buf, t);
                // AzaharFrame imglag: with MOCK_XR_IMAGE_LAG=1, the picture (release count) this
                // layer shows on this refresh (without it, the releases before this endFrame).
                if (imageLag()) {
                    snprintf(t, sizeof(t), " img=%ld", shownRel(c, NULL));
                    strcat(buf, t);
                }
            }
            strcat(buf, "]");
        } else if (l->type == XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR) {
            // XR_KHR_composition_layer_cylinder: the same checks as a quad, and its shape logged.
            const XrCompositionLayerCylinderKHR* c = (const XrCompositionLayerCylinderKHR*)l;
            cyls++;
            if (!gCylinderExt) mock_error("endFrame cylinder layer %u without XR_KHR_composition_layer_cylinder", i);
            Chain* ch = chainOf(c->subImage.swapchain);
            Space* sp = spaceOf(c->space);
            if (!ch || !sp) {
                mock_error("endFrame cylinder layer %u with an unknown swapchain or space", i);
                res = XR_ERROR_LAYER_INVALID;
                continue;
            }
            if (nshown < 32) {
                int id = chainId(c->subImage.swapchain), dup = 0;
                for (int k = 0; k < nshown; k++) dup |= shown[k] == id;
                if (!dup) shown[nshown++] = id;
            }
            if (ch->releases == 0) {
                mock_error("endFrame cylinder layer %u submits sc%d, which has no image released", i, chainId(c->subImage.swapchain));
                res = XR_ERROR_LAYER_INVALID;
            }
            const XrRect2Di* r = &c->subImage.imageRect;
            if (r->offset.x < 0 || r->offset.y < 0 || r->offset.x + r->extent.width > ch->w || r->offset.y + r->extent.height > ch->h) {
                mock_error("endFrame cylinder layer %u: image rect outside sc%d", i, chainId(c->subImage.swapchain));
                res = XR_ERROR_VALIDATION_FAILURE;
            }
            if (!(c->radius >= 0.0f) || !(c->centralAngle > 0.0f) || !(c->centralAngle < 6.2831853f) || !(c->aspectRatio > 0.0f)) {
                mock_error("endFrame cylinder layer %u: radius %.3f, central angle %.3f, aspect %.3f out of range", i, c->radius, c->centralAngle,
                           c->aspectRatio);
                res = XR_ERROR_VALIDATION_FAILURE;
            }
            // The arc's width and height in metres, as a quad's size.
            const float w = c->radius * c->centralAngle, h = c->aspectRatio > 0.0f ? w / c->aspectRatio : 0.0f;
            snprintf(t, sizeof(t), " cyl[sc%d:%dx%d eye=%d sp=%s r=%.5f angle=%.4f aspect=%.5f arc=%.2fx%.2f", chainId(c->subImage.swapchain),
                     r->extent.width, r->extent.height, (int)c->eyeVisibility, kSpaceNames[sp->kind], c->radius, c->centralAngle * 57.2957795f,
                     c->aspectRatio, w, h);
            strcat(buf, t);
            static int poseTraceC = -1;
            if (poseTraceC < 0) poseTraceC = getenv("MOCK_XR_TRACE_POSE") != NULL;
            if (poseTraceC) {
                // AzaharFrame projscreen: 5 decimals with MOCK_XR_TRACE_POSE=5, as quads.
                const int dpc = getenv("MOCK_XR_TRACE_POSE")[0] == '5' ? 5 : 2;
                snprintf(t, sizeof(t), " pos=%.*f,%.*f,%.*f q=%.*f,%.*f,%.*f,%.*f", dpc, c->pose.position.x, dpc, c->pose.position.y, dpc,
                         c->pose.position.z, dpc, c->pose.orientation.x, dpc, c->pose.orientation.y, dpc, c->pose.orientation.z, dpc,
                         c->pose.orientation.w);
                strcat(buf, t);
            }
            strcat(buf, "]");
        } else {
            snprintf(t, sizeof(t), " layer%d", (int)l->type);
            strcat(buf, t);
        }
        if (strlen(buf) > sizeof(buf) - 400) break;
    }
    static int maxLayers = -2, overCount = 0, htcFrames = 0;
    if (maxLayers == -2) maxLayers = getenv("MOCK_XR_MAX_LAYERS") ? atoi(getenv("MOCK_XR_MAX_LAYERS")) : -1;
    int htcLayer = 0;
    for (uint32_t i = 0; i < ei->layerCount; i++) htcLayer |= ei->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_HTC;
    if (htcLayer) {
        if (!gHtcPassthrough) mock_error("endFrame with an HTC passthrough layer but no passthrough");
        if (++htcFrames == 1) trace("first frame with the HTC passthrough layer: %u layers", ei->layerCount);
    }
    if (maxLayers > 0 && (int)ei->layerCount > maxLayers) {
        overCount++;
        if (overCount <= 5 || overCount % 600 == 0)
            mock_error("endFrame with %u layers, over MOCK_XR_MAX_LAYERS=%d%s (%d such frames)", ei->layerCount, maxLayers,
                       htcLayer ? " with HTC passthrough" : "", overCount);
    }
    gTotalEnds++;
    gSec.ends++;
    gSec.quads += quads;
    gSec.projs += projs;
    gSec.cyls += cyls;
    if ((int)ei->layerCount < gSec.layersMin) gSec.layersMin = (int)ei->layerCount;
    if ((int)ei->layerCount > gSec.layersMax) gSec.layersMax = (int)ei->layerCount;
    // AzaharFrame dbl: with MOCK_XR_TRACE_POSE=5 the frame's display time and the head's yaw at it too.
    static int poseTraceE = -1;
    if (poseTraceE < 0) poseTraceE = getenv("MOCK_XR_TRACE_POSE") && getenv("MOCK_XR_TRACE_POSE")[0] == '5';
    if (poseTraceE) {
        const XrPosef hp = headAt(ei->displayTime);
        if (gRollRate > 0.0) {
            // AzaharFrame fovscale: the yaw from the forward axis (the roll comes after it).
            const XrQuaternionf q = hp.orientation;
            const double fx = -2.0 * (q.x * q.z + q.w * q.y), fz = -(1.0 - 2.0 * (q.x * q.x + q.y * q.y));
            trace("endFrame layers=%u t=%.6f yaw=%.6f roll=%.6f%s", ei->layerCount,
                  (double)(ei->displayTime - gT0) / 1e9, atan2(-fx, -fz) * 57.29577951308232,
                  (double)headRoll(ei->displayTime) * 57.29577951308232, buf);
        } else {
            trace("endFrame layers=%u t=%.6f yaw=%.6f%s", ei->layerCount, (double)(ei->displayTime - gT0) / 1e9,
                  2.0 * atan2((double)hp.orientation.y, (double)hp.orientation.w) * 57.29577951308232, buf);
        }
    } else {
        trace("endFrame layers=%u%s", ei->layerCount, buf);
    }
    scanFrame(ei);  // AzaharFrame projscreen
    const double since = (nowNs() - gT0) * 1e-9;
    if (gDumpDir && gShownNext < gShownCount && since >= gShownTimes[gShownNext]) {
        trace("shown f%d t=%.2f: %d quad swapchains", gFrame, since, nshown);
        for (int k = 0; k < nshown; k++) {
            char tag[32];
            snprintf(tag, sizeof(tag), "shown_f%d", gFrame);
            int idx = -1;
            shownRel(&gChains[shown[k]], &idx); // AzaharFrame imglag: the image on view
            dumpImage(shown[k], idx, tag);
        }
        for (int k = 0; k < npshown; k++) {
            char tag[32];
            snprintf(tag, sizeof(tag), "proj_f%d", gFrame);
            if (gChains[pshown[k]].lastRel >= 0) dumpImage(pshown[k], gChains[pshown[k]].lastRel, tag);
        }
        while (gShownNext < gShownCount && since >= gShownTimes[gShownNext]) gShownNext++;
    }
    // AzaharFrame imglag: what this endFrame carried, on view on the next refresh (a failed one
    // carried nothing).
    for (int i = 0; i < gChainCount; i++) {
        int carried = 0;
        for (int k = 0; k < nshown; k++) carried |= shown[k] == i;
        gChains[i].sentRel = carried && res == XR_SUCCESS ? gChains[i].releases : 0;
        gChains[i].sentIdx = carried && res == XR_SUCCESS ? gChains[i].lastRel : -1;
    }
    secTick();
    UNLOCK();
    return res;
}

// The head turns slowly from side to side, so views located for different
// times differ.  The last locates are kept for the pose check in mEndFrame.
#define LOCATES 256
static struct {
    XrTime time;
    XrPosef pose[2];
    long seq; // PSXR imm-polish: the newest of several locates with the same poses wins
} gLocates[LOCATES];
static int gLocateNext = 0;
static long gLocateSeq = 0;
static XrResult XRAPI_CALL mLocateViews(XrSession s, const XrViewLocateInfo* li, XrViewState* vs, uint32_t cap, uint32_t* count, XrView* v) {
    (void)s;
    vs->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_TRACKED_BIT |
                         XR_VIEW_STATE_POSITION_TRACKED_BIT;
    if (gEyesUntrackedS > 0.0 && gT0 != 0) {
        if ((li->displayTime - gT0) / 1e9 < gEyesUntrackedS) {
            vs->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_TRACKED_BIT;
        } else if (!gEyesTrackedSaid) {
            gEyesTrackedSaid = 1;
            trace("eye positions valid from t=%.3f", (li->displayTime - gT0) / 1e9);
        }
    }
    *count = 2;
    if (cap == 0) return XR_SUCCESS;
    LOCK();
    Space* base = spaceOf(li->space);
    XrPosef inv = base ? pinv(worldOf(base, li->displayTime)) : pident();
    XrPosef head = headAt(li->displayTime);
    for (uint32_t e = 0; e < 2 && e < cap; e++) {
        XrQuaternionf tilt = {0, 0, 0, 1};
        if (e == 1 && gEyeWobbleRad != 0.0f) {
            const float a = ((li->displayTime / gPeriod) & 1) ? gEyeWobbleRad : -gEyeWobbleRad;
            tilt = (XrQuaternionf){sinf(a / 2), 0, 0, cosf(a / 2)};
        }
        const int stepped = gIpd2 > 0.0 && (li->displayTime - gT0) / 1e9 >= gIpdAt;
        if (stepped && e == 0 && !gIpdStepSaid) {
            gIpdStepSaid = 1;
            trace("ipd %.4f from t=%.3f", gIpd2, (li->displayTime - gT0) / 1e9);
        }
        double ipd = stepped ? gIpd2 : gIpd;
        if (gIpdJitter != 0.0) ipd += ((li->displayTime / gPeriod) & 1) ? gIpdJitter : -gIpdJitter;
        const float half = (float)(ipd / 2.0);
        if (gCantRad != 0.0f) {
            const float a = e ? -gCantRad : gCantRad;
            tilt = qmul((XrQuaternionf){0, sinf(a / 2), 0, cosf(a / 2)}, tilt);
        }
        XrPosef eye = pmul(head, (XrPosef){tilt, {e ? half : -half, 0, 0}});
        v[e].pose = pmul(inv, eye);
        // AzaharFrame kiufov: MOCK_XR_FOV (the left eye's; the right eye's is its mirror).
        v[e].fov = e ? (XrFovf){-gFov[1], -gFov[0], gFov[2], gFov[3]}
                     : (XrFovf){gFov[0], gFov[1], gFov[2], gFov[3]};
        gLocates[gLocateNext].pose[e] = v[e].pose;
    }
    gLocates[gLocateNext].time = li->displayTime;
    gLocates[gLocateNext].seq = ++gLocateSeq;
    gLocateNext = (gLocateNext + 1) % LOCATES;
    UNLOCK();
    return XR_SUCCESS;
}

static int samePose(const XrPosef* a, const XrPosef* b) { return !memcmp(a, b, sizeof(XrPosef)); }

// Both eyes of a projection layer: from one locate, and for which time.
static void checkPoses(const XrCompositionLayerProjection* p, XrTime displayTime) {
    if (p->viewCount != 2) return;
    gPoseSets++;
    // A pose set the endFrame before did not carry: a new picture's first display.
    const int first = !gLastProjSet || !samePose(&gLastProjPose[0], &p->views[0].pose) || !samePose(&gLastProjPose[1], &p->views[1].pose);
    gLastProjPose[0] = p->views[0].pose;
    gLastProjPose[1] = p->views[1].pose;
    gLastProjSet = 1;
    if (first) gFirstSets++;
    int left = -1, both = -1;
    for (int i = 0; i < LOCATES; i++) {
        if (!gLocates[i].time) continue;
        if (samePose(&gLocates[i].pose[0], &p->views[0].pose)) {
            if (left < 0 || gLocates[i].seq > gLocates[left].seq) left = i;
            if (samePose(&gLocates[i].pose[1], &p->views[1].pose) && (both < 0 || gLocates[i].seq > gLocates[both].seq)) both = i;
        }
    }
    // PSXR imm-polish: one picture both eyes share (PS1's mono Immersive) is sent with both eyes at the
    // point between the located eyes, the left eye's orientation.
    if (both < 0 && left < 0) {
        for (int i = 0; i < LOCATES; i++) {
            if (!gLocates[i].time || (both >= 0 && gLocates[i].seq < gLocates[both].seq)) continue;
            const XrVector3f a = gLocates[i].pose[0].position, b = gLocates[i].pose[1].position;
            const XrVector3f mid = {0.5f * (a.x + b.x), 0.5f * (a.y + b.y), 0.5f * (a.z + b.z)};
            int ok = !memcmp(&gLocates[i].pose[0].orientation, &p->views[0].pose.orientation, sizeof(XrQuaternionf));
            for (int e = 0; e < 2 && ok; e++) ok = !memcmp(&mid, &p->views[e].pose.position, sizeof(mid));
            if (ok) both = i;
        }
        if (both >= 0) gPoseCentre++;
    }
    if (both < 0) {
        if (left >= 0) {
            gPoseSplit++;
            mock_error("projection layer eyes from different locates");
        } else {
            gPoseUnknown++;
            if (gPoseUnknown <= 3) {
                const XrPosef* a = &p->views[0].pose;
                const XrPosef* b = &gLocates[(gLocateNext + LOCATES - 1) % LOCATES].pose[0];
                trace("projection pose not from a locate: left eye q %.6f %.6f %.6f %.6f p %.4f %.4f %.4f; newest locate q %.6f %.6f %.6f %.6f p "
                      "%.4f %.4f %.4f",
                      a->orientation.x, a->orientation.y, a->orientation.z, a->orientation.w, a->position.x, a->position.y, a->position.z,
                      b->orientation.x, b->orientation.y, b->orientation.z, b->orientation.w, b->position.x, b->position.y, b->position.z);
            }
        }
        if (first) gFirstUnknown++;
        return;
    }
    XrTime t = gLocates[both].time;
    if (first) {
        const long f = lround((double)(displayTime - t) / (double)gPeriod);
        gFirstAge[(f < FIRST_LO ? FIRST_LO : f > FIRST_HI ? FIRST_HI : f) - FIRST_LO]++;
        gFirstSum += (double)(displayTime - t) / (double)gPeriod;
        if (f >= FIRST_HI || f <= FIRST_LO)
            trace("first display %ld refreshes from the locate (locate %ld of %ld)", f, gLocates[both].seq, gLocateSeq);
    }
    if (t == displayTime) gPoseSameTime++;
    else if (t < displayTime) gPoseEarlier++;
    else gPoseLater++;
    long k = lround((double)(displayTime - t) / (double)gPeriod);
    gPoseAge[k < 0 ? 0 : k > 3 ? 5 : k + 1]++;
}

static XrResult XRAPI_CALL mReqRefresh(XrSession s, float hz) {
    (void)s;
    trace("requestRefreshRate %.0f", hz);
    // PSXR display: an offered rate takes effect, as on a real runtime. PSXR next-picture: by
    // nearness, not ==: the rate an app read back (xrGetDisplayRefreshRateFB, 1e9 / the period)
    // is 120.0000048, and asking for it again kept the old rate.
    static const float kOffered[] = {72.0f, 90.0f, 120.0f};
    for (int k = 0; k < 3; k++) {
        if (fabsf(hz - kOffered[k]) < 0.5f) {
            gPeriod = (int64_t)(1e9 / kOffered[k]);
            gResync = 1; // the frame count starts again at the new period
        }
    }
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mEnumRefresh(XrSession s, uint32_t cap, uint32_t* count, float* r) {
    (void)s;
    *count = 3;
    if (cap >= 3) {
        r[0] = 72;
        r[1] = 90;
        r[2] = 120;
    }
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mGetRefresh(XrSession s, float* hz) {
    (void)s;
    *hz = (float)(1e9 / (double)gPeriod);
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL mPerfLevel(XrSession s, XrPerfSettingsDomainEXT d, XrPerfSettingsLevelEXT l) {
    (void)s;
    (void)d;
    (void)l;
    return XR_SUCCESS;
}

// ---- entry points ----------------------------------------------------------

typedef struct {
    const char* name;
    PFN_xrVoidFunction fn;
} Entry;
#define E(n, f) {n, (PFN_xrVoidFunction)f}
static const Entry kTable[] = {
    E("xrEnumerateInstanceExtensionProperties", mEnumExt), E("xrCreateInstance", mCreateInstance), E("xrDestroyInstance", mDestroyInstance),
    E("xrGetInstanceProperties", mGetInstanceProps), E("xrResultToString", mResultToString), E("xrGetSystem", mGetSystem),
    E("xrGetSystemProperties", mGetSystemProps), E("xrEnumerateViewConfigurations", mEnumViewConfigs),
    E("xrGetViewConfigurationProperties", mGetViewConfigProps), E("xrEnumerateEnvironmentBlendModes", mEnumBlend), E("xrCreateSession", mCreateSession),
    E("xrDestroySession", mDestroySession), E("xrCreateReferenceSpace", mCreateRefSpace), E("xrEnumerateReferenceSpaces", mEnumRefSpaces),
    E("xrCreateActionSpace", mCreateActionSpace), E("xrDestroySpace", mDestroySpace), E("xrLocateSpace", mLocateSpace),
    E("xrEnumerateViewConfigurationViews", mEnumViewConfigViews), E("xrEnumerateSwapchainFormats", mEnumFormats), E("xrCreateSwapchain", mCreateSwapchain),
    E("xrDestroySwapchain", mDestroySwapchain), E("xrEnumerateSwapchainImages", mEnumSwapImages), E("xrAcquireSwapchainImage", mAcquire),
    E("xrWaitSwapchainImage", mWaitImage), E("xrReleaseSwapchainImage", mRelease), E("xrBeginSession", mBeginSession), E("xrEndSession", mEndSession),
    E("xrRequestExitSession", mRequestExit), E("xrPollEvent", mPollEvent), E("xrWaitFrame", mWaitFrame), E("xrBeginFrame", mBeginFrame),
    E("xrEndFrame", mEndFrame), E("xrLocateViews", mLocateViews), E("xrStringToPath", mStringToPath), E("xrPathToString", mPathToString),
    E("xrCreateActionSet", mCreateActionSet), E("xrDestroyActionSet", mDestroyActionSet), E("xrCreateAction", mCreateAction),
    E("xrDestroyAction", mDestroyAction), E("xrSuggestInteractionProfileBindings", mSuggest), E("xrAttachSessionActionSets", mAttach),
    E("xrSyncActions", mSync), E("xrGetActionStateBoolean", mGetBool), E("xrGetActionStateFloat", mGetFloat), E("xrGetActionStateVector2f", mGetVec2),
    E("xrGetActionStatePose", mGetPoseState), E("xrApplyHapticFeedback", mHaptic), E("xrStopHapticFeedback", mHapticStop),
    E("xrGetCurrentInteractionProfile", mGetProfile), E("xrRequestDisplayRefreshRateFB", mReqRefresh),
    E("xrEnumerateDisplayRefreshRatesFB", mEnumRefresh), E("xrGetDisplayRefreshRateFB", mGetRefresh),
    E("xrPerfSettingsSetPerformanceLevelEXT", mPerfLevel), E("xrCreatePassthroughHTC", mCreatePassthroughHTC),
    E("xrDestroyPassthroughHTC", mDestroyPassthroughHTC),
};

static void init(void) {
    static int done;
    if (done) return;
    done = 1;
    const char* tp = getenv("MOCK_XR_TRACE");
    if (tp) gTrace = fopen(tp, "w");
    const char* hz = getenv("MOCK_XR_HZ");
    if (hz) gPeriod = (int64_t)(1e9 / atof(hz));
    const char* sway = getenv("MOCK_XR_SWAY");
    if (sway && atoi(sway) == 0) gSway = 0;
    const char* cant = getenv("MOCK_XR_CANT");
    if (cant && *cant) gCantRad = (float)(atof(cant) * 3.14159265 / 180.0);
    const char* wobble = getenv("MOCK_XR_EYE_WOBBLE");
    if (wobble) gEyeWobbleRad = (float)(atof(wobble) * 3.14159265358979 / 180.0);
    const char* turn = getenv("MOCK_XR_TURN");
    if (turn && *turn) {
        gTurnRate = atof(turn);
        const char* comma = strchr(turn, ',');
        if (comma && atof(comma + 1) > 0.0) gTurnAmp = atof(comma + 1);
    }
    const char* roll = getenv("MOCK_XR_ROLL"); // AzaharFrame fovscale
    if (roll && *roll) {
        gRollRate = atof(roll);
        const char* comma = strchr(roll, ',');
        if (comma && atof(comma + 1) > 0.0) gRollAmp = atof(comma + 1);
    }
    // AzaharFrame kiufov: MOCK_XR_FOV=left,right,up,down (degrees, the left eye's, e.g. the
    // Frame's -59.1,50.4,49.5,-60.0); the right eye's is its mirror. Default +-48.1 (0.84 rad).
    const char* fovEnv = getenv("MOCK_XR_FOV");
    if (fovEnv && *fovEnv) {
        float d[4];
        if (sscanf(fovEnv, "%f,%f,%f,%f", &d[0], &d[1], &d[2], &d[3]) == 4) {
            for (int i = 0; i < 4; i++) gFov[i] = d[i] * 3.14159265f / 180.0f;
            trace("fov %.4f %.4f %.4f %.4f", gFov[0], gFov[1], gFov[2], gFov[3]);
        }
    }
    const char* neck = getenv("MOCK_XR_NECK");
    if (neck && *neck) gNeck = atof(neck);
    const char* ipdEnv = getenv("MOCK_XR_IPD");
    if (ipdEnv && *ipdEnv) {
        if (atof(ipdEnv) > 0.0) gIpd = atof(ipdEnv);
        const char* comma = strchr(ipdEnv, ',');
        const char* at = comma ? strchr(comma, '@') : NULL;
        if (comma && at) {
            gIpd2 = atof(comma + 1);
            gIpdAt = atof(at + 1);
        }
    }
    const char* untracked = getenv("MOCK_XR_EYES_UNTRACKED");
    if (untracked && *untracked) gEyesUntrackedS = atof(untracked);
    const char* ipdJitter = getenv("MOCK_XR_IPD_JITTER");
    if (ipdJitter && *ipdJitter) gIpdJitter = atof(ipdJitter);
    gDumpDir = getenv("MOCK_XR_DUMP_DIR");
    if (gDumpDir) {
        mkdir(gDumpDir, 0755);
        const char* df = getenv("MOCK_XR_DUMP_FRAME");
        if (df && strcmp(df, "last")) {
            char* copy = strdup(df);
            for (char* tok = strtok(copy, ","); tok && gDumpCount < MAXDUMPS; tok = strtok(NULL, ",")) {
                int n = atoi(tok);
                if (gDumpCount == 0 || n > gDumpFrames[gDumpCount - 1]) gDumpFrames[gDumpCount++] = n;
            }
            free(copy);
            if (gDumpCount > 0) gDumpFrame = gDumpFrames[0];
        }
    }
    const char* shownList = getenv("MOCK_XR_DUMP_SHOWN");
    if (gDumpDir && shownList) {
        char* copy = strdup(shownList);
        for (char* tok = strtok(copy, ","); tok && gShownCount < MAXDUMPS; tok = strtok(NULL, ",")) {
            double t = atof(tok);
            if (gShownCount == 0 || t > gShownTimes[gShownCount - 1]) gShownTimes[gShownCount++] = t;
        }
        free(copy);
    }
    const char* scan = getenv("MOCK_XR_PROJ_SCAN");  // AzaharFrame projscreen
    if (scan) {
        double t0 = -1, t1 = -1;
        int frames = 48, crop = 1152, eyes = 3, cropH = -1;
        if (sscanf(scan, "%lf,%lf,%d,%d,%d,%d", &t0, &t1, &frames, &crop, &eyes, &cropH) >= 2 && t1 > t0) {
            gScanT0 = t0;
            gScanT1 = t1;
            gScanMaxFrames = frames < 1 ? 1 : frames > SCAN_MAX ? SCAN_MAX : frames;
            gScanCrop = crop < 64 ? 64 : crop;
            gScanCropH = cropH < 0 ? gScanCrop : cropH < 64 ? 64 : cropH;
            gScanEyes = eyes & 3 ? eyes & 3 : 3;
            trace("config proj scan %.2f to %.2f s, at most %d frames, crop %dx%d, eyes %d", gScanT0, gScanT1, gScanMaxFrames, gScanCrop,
                  gScanCropH, gScanEyes);
        }
    }
    gFocusOnce = getenv("MOCK_XR_FOCUS_ONCE") && getenv("MOCK_XR_FOCUS_ONCE")[0] == '1';
    // AzaharFrame imglag: in the trace's head, so a run's pairing model is on record.
    trace("config image lag %d refresh (MOCK_XR_IMAGE_LAG; default 1, as SteamVR)", imageLag());
    const char* script = getenv("MOCK_XR_INPUT_SCRIPT");
    if (script) loadScript(script);
    secReset();
    const char* list = getenv("MOCK_XR_EXTENSIONS");
    if (list) {
        char* copy = strdup(list);
        for (char* tok = strtok(copy, ","); tok && gExtCount < 64; tok = strtok(NULL, ",")) strcpy(gExtNames[gExtCount++], tok);
        free(copy);
    } else {
        const char* exts[] = {"XR_KHR_vulkan_enable2", "XR_FB_display_refresh_rate", "XR_EXT_performance_settings",
                              "XR_VALVE_frame_controller_interaction", "XR_KHR_composition_layer_depth", "XR_EXT_eye_gaze_interaction",
                              "XR_KHR_composition_layer_cylinder", "XR_HTC_vive_focus3_controller_interaction"};
        for (unsigned i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) strcpy(gExtNames[gExtCount++], exts[i]);
        if (getenv("MOCK_XR_SPACEWARP")) strcpy(gExtNames[gExtCount++], "XR_FB_space_warp");
        if (getenv("MOCK_XR_HTC_PASSTHROUGH")) strcpy(gExtNames[gExtCount++], "XR_HTC_passthrough");
    }
}

static XRAPI_ATTR XrResult XRAPI_CALL mockGetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* fn) {
    (void)instance;
    init();
    for (unsigned i = 0; i < sizeof(kTable) / sizeof(kTable[0]); i++) {
        if (!strcmp(kTable[i].name, name)) {
            *fn = kTable[i].fn;
            return XR_SUCCESS;
        }
    }
    // The graphics extension's own functions: the app asks for them before
    // the session exists, so any table may answer.
    for (unsigned t = 0; t < sizeof(kGfxTables) / sizeof(kGfxTables[0]); t++) {
        PFN_xrVoidFunction f = kGfxTables[t]->get_proc(name);
        if (f) {
            *fn = f;
            return XR_SUCCESS;
        }
    }
    *fn = NULL;
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}

MOCK_EXPORT XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(const XrNegotiateLoaderInfo* li,
                                                                                            XrNegotiateRuntimeRequest* rr) {
    (void)li;
    init();
    rr->runtimeInterfaceVersion = 1;
    rr->runtimeApiVersion = XR_CURRENT_API_VERSION;
    rr->getInstanceProcAddr = mockGetInstanceProcAddr;
    return XR_SUCCESS;
}
