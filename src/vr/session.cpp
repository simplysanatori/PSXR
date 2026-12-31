// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR vr-core: see session.h. CreateXrInstance, CreateSession, OnState, PollEvents, StateName,
// MakeQuad / MakeCylinder, EnsureSwapchain, Acquire and ReleaseFrame follow Azahar VR's
// src/frame_xr/session.cpp and app.cpp (b10dbbfca), with one screen instead of three.

#include "vr/session.h"
#include "vr/refresh_rate.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "vr/diorama/diorama_host.h"
#include "vr/dynamic_res.h" // PSXR next-rows: Dynamic Resolution
#include "vr/vis/controller_pass.h" // PSXR next-visuals
#include "vr/foveation/foveation_xr.h" // PSXR foveation
#include "vr/layer_plan.h"
#include "vr/stereo/immersive_window.h"
#include "vr/stereo/window_parallax.h"
#include "vr/log.h"
#include "vr/platform.h"
#include "vr/post/shader_files.h"
#include "vr/retired_swapchains.h"
#include "vr/screen_geometry.h"
#include "vr/settings_keys.h"
#include "vr/test_gpu.h"
#include "vr/xr_loader.h"
#include "vr/xr_pacer.h"

namespace PSXR::VR {

namespace {

using Clock = std::chrono::steady_clock;

std::atomic<bool> g_passthrough_offered{false}; // PSXR next-picture: PassthroughOffered()

/// PSXR next-picture: Azahar VR's VideoCore::SeeThrough::KeyColorBytes (Green, Blue, Magenta) as
/// one premultiplied RGBA8 pixel, R in the low byte (OverlayPixels).
uint32_t KeyColorPixel(int key_color) {
    switch (key_color) {
    case 1:
        return 0xFFFF0000u; // blue
    case 2:
        return 0xFFFF00FFu; // magenta
    default:
        return 0xFF00FF00u; // green
    }
}

/// The screen's placement moved from LOCAL's origin to `anchor` (Reset Position).
Screen::Placement Anchored(const XrPosef& anchor, Screen::Placement place) {
    const XrQuaternionf& a = anchor.orientation;
    const XrQuaternionf& b = place.pose.orientation;
    const XrVector3f p = Screen::Rotate(a, place.pose.position);
    place.pose.position = {anchor.position.x + p.x, anchor.position.y + p.y,
                           anchor.position.z + p.z};
    place.pose.orientation = {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                              a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                              a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                              a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    return place;
}

// Azahar's preference: sRGB first (the screen pass writes linear values into it).
constexpr VkFormat kFormatPreference[] = {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB,
                                          VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM};

const char* StateName(XrSessionState s) {
    switch (s) {
    case XR_SESSION_STATE_IDLE:
        return "IDLE";
    case XR_SESSION_STATE_READY:
        return "READY";
    case XR_SESSION_STATE_SYNCHRONIZED:
        return "SYNCHRONIZED";
    case XR_SESSION_STATE_VISIBLE:
        return "VISIBLE";
    case XR_SESSION_STATE_FOCUSED:
        return "FOCUSED";
    case XR_SESSION_STATE_STOPPING:
        return "STOPPING";
    case XR_SESSION_STATE_LOSS_PENDING:
        return "LOSS_PENDING";
    case XR_SESSION_STATE_EXITING:
        return "EXITING";
    default:
        return "UNKNOWN";
    }
}

struct Quad {
    XrSwapchain swapchain = XR_NULL_HANDLE;
    XrRect2Di image_rect{};
    uint32_t array_index = 0;
    XrPosef pose{};
    XrExtent2Df size{};
    XrEyeVisibility eye = XR_EYE_VISIBILITY_BOTH;
    XrCompositionLayerFlags flags = 0;
};

XrCompositionLayerQuad MakeQuad(XrSpace space, const Quad& q) {
    XrCompositionLayerQuad layer{XR_TYPE_COMPOSITION_LAYER_QUAD};
    layer.layerFlags = q.flags;
    layer.space = space;
    layer.eyeVisibility = q.eye;
    layer.subImage.swapchain = q.swapchain;
    layer.subImage.imageRect = q.image_rect;
    layer.subImage.imageArrayIndex = q.array_index;
    layer.pose = q.pose;
    layer.size = q.size;
    return layer;
}

// AzaharFrame curve: a game screen may be a cylinder layer; the rest are quads. Both start with
// the base header, so the list of layers points into this.
union ScreenLayer {
    XrCompositionLayerQuad quad;
    XrCompositionLayerCylinderKHR cylinder;
    ScreenLayer() : quad{XR_TYPE_COMPOSITION_LAYER_QUAD} {}
    ScreenLayer(const XrCompositionLayerQuad& q) : quad(q) {}
    ScreenLayer(const XrCompositionLayerCylinderKHR& c) : cylinder(c) {}
    const XrCompositionLayerBaseHeader* Header() const {
        return reinterpret_cast<const XrCompositionLayerBaseHeader*>(this);
    }
};

/// The quad `q` bent as a section of a cylinder of `radius` (screen_geometry.h CylinderFor).
XrCompositionLayerCylinderKHR MakeCylinder(XrSpace space, const Quad& q, float radius) {
    const Screen::Cylinder c = Screen::CylinderFor(q.pose, q.size.width, q.size.height, radius);
    XrCompositionLayerCylinderKHR layer{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
    layer.layerFlags = q.flags;
    layer.space = space;
    layer.eyeVisibility = q.eye;
    layer.subImage.swapchain = q.swapchain;
    layer.subImage.imageRect = q.image_rect;
    layer.subImage.imageArrayIndex = q.array_index;
    layer.pose = c.pose;
    layer.radius = c.radius;
    layer.centralAngle = c.central_angle;
    layer.aspectRatio = c.aspect_ratio;
    return layer;
}

uint32_t RoundUp(uint32_t v, uint32_t to) {
    return (v + to - 1) / to * to;
}

} // namespace

Runtime::Runtime(RuntimeOptions options_) : options{std::move(options_)} {}

Runtime::~Runtime() {
    Shutdown();
}

bool Runtime::HasExtension(const char* name) const {
    return std::find(enabled_extensions.begin(), enabled_extensions.end(), name) !=
           enabled_extensions.end();
}

bool Runtime::CreateInstance() {
    if (!LoadLoader()) {
        return false;
    }
    auto& xr = Xr();
#ifdef __ANDROID__
    // PSXR android: the Khronos loader finds the runtime through the activity (Azahar VR's).
    if (options.android_vm && options.android_activity && xr.xrInitializeLoaderKHR) {
        XrLoaderInitInfoAndroidKHR init{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
        init.applicationVM = options.android_vm;
        init.applicationContext = options.android_activity;
        const XrResult init_r =
            xr.xrInitializeLoaderKHR(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&init));
        if (XR_FAILED(init_r)) {
            VR_LOG_ERROR("xr: xrInitializeLoaderKHR: %s", ResultName(init_r));
            return false;
        }
        VR_LOG_INFO("xr: Android OpenXR loader initialized");
    }
#endif
    uint32_t count = 0;
    XrResult r = xr.xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr);
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("xr: no OpenXR runtime (%s): is SteamVR installed and XR_RUNTIME_JSON right?",
                     ResultName(r));
        return false;
    }
    std::vector<XrExtensionProperties> offered(count, {XR_TYPE_EXTENSION_PROPERTIES});
    xr.xrEnumerateInstanceExtensionProperties(nullptr, count, &count, offered.data());
    const auto offers = [&](const char* name) {
        return std::any_of(offered.begin(), offered.end(),
                           [&](const auto& p) { return std::strcmp(name, p.extensionName) == 0; });
    };
    if (!offers(XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME)) {
        VR_LOG_ERROR("xr: the runtime has no Vulkan binding (XR_KHR_vulkan_enable2)");
        return false;
    }
    enabled_extensions = {XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
    // Screen Curve; the refresh rate (120 Hz on the Frame). Never a reason to fail.
    for (const char* name : {XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME,
                             XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME}) {
        if (offers(name)) {
            enabled_extensions.emplace_back(name);
        }
    }
    // The Frame's own controller profile, for the menu and the pad (xr_actions.h).
    if (options.hooks && offers(XrActions::kFrameControllerExtension)) {
        enabled_extensions.emplace_back(XrActions::kFrameControllerExtension);
    }
    // The XR Elite's and Focus 3's controllers by their own profile, on a PC too (Azahar VR).
    if (options.hooks && offers(XrActions::kFocus3ControllerExtension)) {
        enabled_extensions.emplace_back(XrActions::kFocus3ControllerExtension);
    }
#ifdef __ANDROID__
    // PSXR android: the activity for the instance.
    if (options.android_vm && options.android_activity &&
        offers(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME)) {
        enabled_extensions.emplace_back(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME);
    }
    for (const char* name : {XR_FB_PASSTHROUGH_EXTENSION_NAME, XR_HTC_PASSTHROUGH_EXTENSION_NAME}) {
        if (options.hooks && offers(name)) {
            enabled_extensions.emplace_back(name);
        }
    }
#endif
    // PSXR foveation: the eye gaze where the runtime offers it (only this one: SteamVR on the
    // Frame refused the instance with META/FB foveation's). Never a reason to fail: dropped
    // and asked again below.
    if (options.hooks && offers(Foveation::kEyeGazeExtension)) {
        enabled_extensions.emplace_back(Foveation::kEyeGazeExtension);
    }
    std::vector<const char*> names;
    std::string list;
    for (const auto& n : enabled_extensions) {
        names.push_back(n.c_str());
        list += " " + n;
    }
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
#ifdef __ANDROID__
    XrInstanceCreateInfoAndroidKHR android_ci{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    if (HasExtension(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME)) {
        android_ci.applicationVM = options.android_vm;
        android_ci.applicationActivity = options.android_activity;
        ci.next = &android_ci;
    }
#endif
    std::strncpy(ci.applicationInfo.applicationName, options.app_name.c_str(),
                 XR_MAX_APPLICATION_NAME_SIZE - 1);
    ci.applicationInfo.applicationVersion = 1;
    std::strncpy(ci.applicationInfo.engineName, "PSXR", XR_MAX_ENGINE_NAME_SIZE - 1);
    ci.applicationInfo.engineVersion = 1;
    ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    ci.enabledExtensionCount = static_cast<uint32_t>(names.size());
    ci.enabledExtensionNames = names.data();
    r = xr.xrCreateInstance(&ci, &instance);
    if (XR_FAILED(r) && HasExtension(Foveation::kEyeGazeExtension)) { // PSXR foveation
        VR_LOG_ERROR("xr: xrCreateInstance with eye gaze: %s; again without it", ResultName(r));
        enabled_extensions.erase(std::find(enabled_extensions.begin(), enabled_extensions.end(),
                                           std::string{Foveation::kEyeGazeExtension}));
        names.clear();
        list.clear();
        for (const auto& n : enabled_extensions) {
            names.push_back(n.c_str());
            list += " " + n;
        }
        ci.enabledExtensionCount = static_cast<uint32_t>(names.size());
        ci.enabledExtensionNames = names.data();
        r = xr.xrCreateInstance(&ci, &instance);
    }
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("xr: xrCreateInstance: %s", ResultName(r));
        instance = XR_NULL_HANDLE;
        return false;
    }
    if (!LoadInstanceFunctions(instance)) {
        Shutdown();
        return false;
    }
    // Before the session: the bindings are suggested once, then attached to it.
    if (options.hooks) {
        actions_ok = actions.Create(instance, HasExtension(XrActions::kFrameControllerExtension),
                                    HasExtension(XrActions::kFocus3ControllerExtension));
        if (!actions_ok) {
            VR_LOG_ERROR("xr: no controller actions: the menu and the pad get no input");
        }
        Foveation::XrInstanceMade(instance, actions_ok ? actions.Set() : XR_NULL_HANDLE,
                                  HasExtension(Foveation::kEyeGazeExtension)); // PSXR foveation
    }
    XrInstanceProperties props{XR_TYPE_INSTANCE_PROPERTIES};
    xr.xrGetInstanceProperties(instance, &props);
    runtime_name = props.runtimeName;
    VR_LOG_INFO("xr: runtime %s %u.%u.%u, extensions:%s", props.runtimeName,
                static_cast<unsigned>(XR_VERSION_MAJOR(props.runtimeVersion)),
                static_cast<unsigned>(XR_VERSION_MINOR(props.runtimeVersion)),
                static_cast<unsigned>(XR_VERSION_PATCH(props.runtimeVersion)), list.c_str());

    XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    r = xr.xrGetSystem(instance, &sgi, &system);
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("xr: no headset (%s)", ResultName(r));
        Shutdown();
        return false;
    }
    XrSystemProperties sys{XR_TYPE_SYSTEM_PROPERTIES};
    XrSystemPassthroughPropertiesFB fb_pt_props{XR_TYPE_SYSTEM_PASSTHROUGH_PROPERTIES_FB};
    if (HasExtension(XR_FB_PASSTHROUGH_EXTENSION_NAME)) {
        sys.next = &fb_pt_props;
    }
    xr.xrGetSystemProperties(instance, system, &sys);
    // PSXR android: passthrough as Azahar VR finds it.
    fb_passthrough_supported = HasExtension(XR_FB_PASSTHROUGH_EXTENSION_NAME) &&
                               fb_pt_props.supportsPassthrough == XR_TRUE && xr.xrCreatePassthroughFB &&
                               xr.xrCreatePassthroughLayerFB && xr.xrPassthroughStartFB &&
                               xr.xrPassthroughLayerResumeFB;
    htc_passthrough_supported = HasExtension(XR_HTC_PASSTHROUGH_EXTENSION_NAME) &&
                                xr.xrCreatePassthroughHTC && xr.xrDestroyPassthroughHTC;
    if (fb_passthrough_supported || htc_passthrough_supported) {
        VR_LOG_INFO("xr: passthrough available (%s)",
                    fb_passthrough_supported ? "XR_FB_passthrough" : "XR_HTC_passthrough");
    }
    // PSXR next-picture: Azahar VR's CreateXrInstance: the environment blend modes, and with alpha
    // blending Background Passthrough (SteamVR on the Frame: "opaque alpha_blend").
    {
        uint32_t modes = 0;
        std::vector<XrEnvironmentBlendMode> blend;
        if (XR_SUCCEEDED(xr.xrEnumerateEnvironmentBlendModes(
                instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &modes, nullptr)) &&
            modes > 0) {
            blend.resize(modes);
            xr.xrEnumerateEnvironmentBlendModes(instance, system,
                                                XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, modes,
                                                &modes, blend.data());
            blend.resize(modes);
        }
        std::string text;
        bool alpha = false;
        for (const auto mode : blend) {
            text += mode == XR_ENVIRONMENT_BLEND_MODE_OPAQUE        ? " opaque"
                    : mode == XR_ENVIRONMENT_BLEND_MODE_ADDITIVE    ? " additive"
                    : mode == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND ? " alpha_blend"
                                                                    : " other";
            alpha |= mode == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
        }
        alpha_blend_supported = alpha;
        VR_LOG_INFO("xr: environment blend modes:%s (passthrough background %s)", text.c_str(),
                    alpha ? "available" : "not available");
    }
    g_passthrough_offered.store(PassthroughSupported(), std::memory_order_relaxed);
    EyeConvergence::SetOffered(HasExtension(Foveation::kEyeGazeExtension));
    system_name = sys.systemName;
    max_layers = std::max<uint32_t>(1, LayerLimitFor(system_name, sys.graphicsProperties.maxLayerCount));
    max_width = std::max<uint32_t>(256, sys.graphicsProperties.maxSwapchainImageWidth);
    max_height = std::max<uint32_t>(256, sys.graphicsProperties.maxSwapchainImageHeight);
    VR_LOG_INFO("xr: system %s (max %u layers, %ux%u max swapchain)", sys.systemName, max_layers,
                max_width, max_height);

    vulkan = std::make_unique<VulkanBridge>(instance, system);
    if (!vulkan->Init()) {
        Shutdown();
        return false;
    }
    return true;
}

bool Runtime::Start(VkQueue queue_) {
    queue = queue_;
    if (!vulkan || !vulkan->Device() || !queue) {
        VR_LOG_ERROR("xr: Start without the Vulkan device");
        return false;
    }
    if (!presenter.Init(vulkan->GetInstanceProcAddr(), vulkan->Instance(),
                        vulkan->PhysicalDevice(), vulkan->Device(), vulkan->QueueFamily(), queue,
                        &queue_lock)) {
        return false;
    }
    // PSXR next-rows: Dynamic Resolution's controller runs with the session (Azahar's Install).
    DynamicRes::Start(options.user_dir);
    // host3d's Z-Buffer 3D, PSXR's Super Resolution and Shader (vr/frame_passes.h).
    passes.Init(vulkan->GetInstanceProcAddr(), vulkan->Instance(), vulkan->PhysicalDevice(),
                vulkan->Device(), vulkan->QueueFamily(), queue, &queue_lock);
    // Eye-Tracked Convergence (nothing made until the first probe).
    gaze_probe.Init(vulkan->GetInstanceProcAddr(), vulkan->Instance(), vulkan->PhysicalDevice(),
                    vulkan->Device(), vulkan->QueueFamily(), queue, &queue_lock);
    // PSXR diorama: 2D games' layers, drawn as Azahar's Diorama instead of the screen's quad.
    diorama = std::make_unique<Diorama::DioramaHost>();
    if (!diorama->Init(vulkan->GetInstanceProcAddr(), vulkan->Instance(), vulkan->PhysicalDevice(),
                       vulkan->Device(), vulkan->QueueFamily(), queue, &queue_lock,
                       options.settings)) {
        diorama.reset();
    }
    // PSXR next-visuals: Show Controllers' models (Azahar VR's ControllerModels).
    controllers = std::make_unique<Vis::ControllerPass>();
    if (!controllers->Init(vulkan->GetInstanceProcAddr(), vulkan->Instance(),
                           vulkan->PhysicalDevice(), vulkan->Device(), vulkan->QueueFamily(), queue,
                           &queue_lock, options.models_dir)) {
        controllers.reset();
    }
    // PSXR frame gen: the same (without it Frame Generation stays off).
    frame_gen.Init(vulkan->GetInstanceProcAddr(), vulkan->Instance(), vulkan->PhysicalDevice(),
                   vulkan->Device(), vulkan->QueueFamily(), queue, &queue_lock);
    fg_presenter_ok = fg_presenter.Init(vulkan->GetInstanceProcAddr(), vulkan->Instance(),
                                        vulkan->PhysicalDevice(), vulkan->Device(),
                                        vulkan->QueueFamily(), queue, &queue_lock);
    if (options.hooks &&
        !overlays.Init(vulkan->GetInstanceProcAddr(), vulkan->Instance(), vulkan->PhysicalDevice(),
                       vulkan->Device(), vulkan->QueueFamily(), queue, &queue_lock)) {
        VR_LOG_ERROR("xr: no overlays: the menu is not shown");
    }
    if (!CreateSession()) {
        return false;
    }
    pacing.Configure(true); // releases set under screens_mutex: one ended frame shows one picture
    quit = false;
    frame_thread = std::thread([this] { FrameLoop(); });
    release_thread = std::thread([this] { ReleaseLoop(); });
    return true;
}

void Runtime::SetCoreFps(double fps) {
    core_fps.store(fps);
    XrPacer::Get().emu_frame_us.store(XrPacer::FramePeriodUs(fps), std::memory_order_relaxed);
    VR_LOG_INFO("xr: the core runs at %.3f fps%s", fps,
                XrPacer::NearSixty(fps) ? ""
                                        : " (not near 60: the 120 Hz pacing gate stays off; "
                                          "PAL pacing is a todo, xr_pacer.h)");
}

bool Runtime::CreateSession() {
    auto& xr = Xr();
    session_ended = false;
    state = XR_SESSION_STATE_UNKNOWN;
    XrGraphicsBindingVulkan2KHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    binding.instance = vulkan->Instance();
    binding.physicalDevice = vulkan->PhysicalDevice();
    binding.device = vulkan->Device();
    binding.queueFamilyIndex = vulkan->QueueFamily();
    binding.queueIndex = 0; // the cores and the screen pass share queue 0 of the family
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &binding;
    sci.systemId = system;
    XrResult r = xr.xrCreateSession(instance, &sci, &session);
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("xr: xrCreateSession: %s", ResultName(r));
        session = XR_NULL_HANDLE;
        return false;
    }
    RequestRefreshRate();
    { // PSXR display: the eye image the runtime asks for (SteamVR's per-app Render Resolution)
        uint32_t n = 0;
        XrViewConfigurationView cv[2]{{XR_TYPE_VIEW_CONFIGURATION_VIEW},
                                      {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
        if (XR_SUCCEEDED(xr.xrEnumerateViewConfigurationViews(
                instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, cv)) &&
            n >= 1) {
            rec_eye_w = cv[0].recommendedImageRectWidth;
            rec_eye_h = cv[0].recommendedImageRectHeight;
            max_eye_w = cv[0].maxImageRectWidth;
            max_eye_h = cv[0].maxImageRectHeight;
        }
        const EyeSize e = RecommendedEye();
        VR_LOG_INFO("xr: the runtime's eye image: %ux%u recommended, %ux%u at most; PSXR draws an "
                    "eye at %ux%u (no image side over %u)",
                    rec_eye_w.load(), rec_eye_h.load(), max_eye_w.load(), max_eye_h.load(),
                    e.width, e.height, kMaxImageSide);
    }

    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.poseInReferenceSpace = {{0, 0, 0, 1}, {0, 0, 0}};
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    r = xr.xrCreateReferenceSpace(session, &rs, &local_space);
    if (XR_SUCCEEDED(r)) {
        rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
        r = xr.xrCreateReferenceSpace(session, &rs, &view_space);
    }
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("xr: xrCreateReferenceSpace: %s", ResultName(r));
        DestroySession();
        return false;
    }
    if (actions_ok && !actions.Attach(session)) {
        actions_ok = false;
    }
    if (actions_ok) {
        Foveation::XrSessionMade(session); // PSXR foveation: the gaze's space
    }
    uint32_t format_count = 0;
    xr.xrEnumerateSwapchainFormats(session, 0, &format_count, nullptr);
    std::vector<int64_t> formats(format_count);
    xr.xrEnumerateSwapchainFormats(session, format_count, &format_count, formats.data());
    for (const VkFormat f : kFormatPreference) {
        if (std::find(formats.begin(), formats.end(), static_cast<int64_t>(f)) != formats.end()) {
            swapchain_format = f;
            break;
        }
    }
    if (swapchain_format == VK_FORMAT_UNDEFINED) {
        VR_LOG_ERROR("xr: the runtime offers no 8-bit RGBA swapchain format");
        DestroySession();
        return false;
    }
    VR_LOG_INFO("xr: session made; the screen's swapchain in VkFormat %d",
                static_cast<int>(swapchain_format));
    return true;
}

// AzaharFrame dbl: the rates offered, logged. PSXR display: then Azahar VR's Refresh Rate
// (refresh_rate.h): the highest rate offered up to VR/refresh_rate (120 by default; PS1/PS2 at
// 59.94 show each picture twice there, PAL's 50 has no even cadence, xr_pacer.h). SteamVR on the
// Frame offers only its per-app rate (the launcher sets it with vrcmd): nothing to choose there.
void Runtime::RequestRefreshRate() {
    auto& xr = Xr();
    if (!xr.xrEnumerateDisplayRefreshRatesFB || !xr.xrGetDisplayRefreshRateFB ||
        !HasExtension(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME)) {
        return;
    }
    uint32_t n = 0;
    std::vector<float> rates;
    if (XR_SUCCEEDED(xr.xrEnumerateDisplayRefreshRatesFB(session, 0, &n, nullptr)) && n > 0) {
        rates.resize(n);
        if (XR_FAILED(xr.xrEnumerateDisplayRefreshRatesFB(session, n, &n, rates.data()))) {
            rates.clear();
        }
    }
    float now = 0.0f;
    xr.xrGetDisplayRefreshRateFB(session, &now);
    std::string list;
    for (const float hz : rates) {
        char text[16];
        std::snprintf(text, sizeof(text), "%s%.1f", list.empty() ? "" : " ", hz);
        list += text;
    }
    VR_LOG_INFO("xr: display refresh rates offered: %s Hz (now %.1f Hz)",
                list.empty() ? "none listed" : list.c_str(), now);
    native_refresh_hz = now;
    chosen_hz = 0;
    auto_refresh.Reset();
    RefreshRate::g_offered = RefreshRate::Mask(rates);
    refresh_setting = ReadRefreshSetting();
    FollowRefreshRate(false, false, 0.0);
}

// PSXR display: VR/refresh_rate, the game's own, else the global one (the XR thread, once a second).
int Runtime::ReadRefreshSetting() {
    std::string game;
    {
        std::scoped_lock lock{game_mutex};
        game = game_key;
    }
    int setting = Keys::kRefreshRateDefault;
    if (SettingsStore* st = options.settings) {
        setting = static_cast<int>(IntFor(*st, game, Keys::kRefreshRate, setting));
    }
    return setting;
}

// Azahar VR's Runtime::FollowRefreshRate (release/v1.6.0-rc3 c00087c07 frame_xr/session.cpp):
// Off back to the rate the session started at, Auto by the game's pictures (AutoSelector), else
// the highest offered rate up to the setting; asked for only when it changes. PSXR: not while
// Frame Generation holds a rate of its own; Motion Clarity is not in PSXR (false). The XR thread,
// each frame.
void Runtime::FollowRefreshRate(bool game_live, bool bfi_on, double dt_sec) {
    auto& xr = Xr();
    const unsigned offered = RefreshRate::g_offered.load(std::memory_order_relaxed);
    if (offered == 0 || !xr.xrRequestDisplayRefreshRateFB || !options.frame_120hz ||
        fg_asked_hz != 0.0f) {
        return;
    }
    const int setting = refresh_setting;
    int want = RefreshRate::Wanted(offered, setting);
    const auto ask = [&](float hz, const char* why) {
        const XrResult r = xr.xrRequestDisplayRefreshRateFB(session, hz);
        if (XR_SUCCEEDED(r)) {
            display_period.Reset(hz);
        }
        VR_LOG_INFO("xr: Refresh Rate: asked for %.0f Hz (%s): %s", hz, why, ResultName(r));
    };
    if (want == RefreshRate::kOffSetting) {
        auto_refresh.Reset();
        const int native = static_cast<int>(std::lround(native_refresh_hz));
        if (chosen_hz != 0 && native > 0) {
            chosen_hz = 0;
            ask(native_refresh_hz, "Off: the rate the session started at");
        }
        return;
    }
    const bool automatic = want == RefreshRate::kAutoSetting;
    if (automatic) {
        want = auto_refresh.Update(offered, pacing.GameSwaps(), game_live, bfi_on, dt_sec);
    } else {
        auto_refresh.Reset();
    }
    if (want > 0 && want != chosen_hz) { // another choice, Auto step, or another game's
        chosen_hz = want;
        float now = 0.0f;
        if (xr.xrGetDisplayRefreshRateFB) {
            xr.xrGetDisplayRefreshRateFB(session, &now);
        }
        if (std::abs(now - static_cast<float>(want)) < 0.5f) {
            VR_LOG_INFO("xr: Refresh Rate %d Hz (setting %d): the display is at it", want, setting);
            return;
        }
        char why[64];
        if (automatic) {
            std::snprintf(why, sizeof(why), "Auto, the game at %.0f FPS",
                          static_cast<double>(auto_refresh.measured_fps()));
        } else {
            std::snprintf(why, sizeof(why), "setting %d Hz", setting);
        }
        ask(static_cast<float>(want), why);
    }
}

void Runtime::OnState(XrSessionState new_state) {
    auto& xr = Xr();
    const XrSessionState old_state = state.exchange(new_state);
    VR_LOG_INFO("xr: session %s -> %s", StateName(old_state), StateName(new_state));
    switch (new_state) {
    case XR_SESSION_STATE_READY: {
        XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
        bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        const XrResult r = xr.xrBeginSession(session, &bi);
        display_period.Reset();
        if (XR_FAILED(r)) {
            VR_LOG_ERROR("xr: xrBeginSession: %s", ResultName(r));
        } else {
            running = true;
        }
        break;
    }
    case XR_SESSION_STATE_STOPPING: {
        running = false;
        // PSXR android: VIVE's XR_HTC_passthrough handle goes stale across sleep and wake (Azahar
        // VR's xrept): gone before the session ends, made again when it runs.
        if (htc_passthrough && xr.xrDestroyPassthroughHTC) {
            queue_lock.With([&] { return xr.xrDestroyPassthroughHTC(htc_passthrough); });
            htc_passthrough = XR_NULL_HANDLE;
            VR_LOG_INFO("xr: XR_HTC_passthrough stopped (session stopping)");
        }
        htc_wanted_frames = 0;
        // No acquire is started from here on (WantsFrames); the frame being drawn finishes and
        // is released first, so the runtime has the last picture when the session ends.
        {
            std::scoped_lock produce{produce_mutex};
            WaitReleased();
        }
        const XrResult r = queue_lock.With([&] { return xr.xrEndSession(session); });
        if (XR_FAILED(r)) {
            VR_LOG_ERROR("xr: xrEndSession: %s", ResultName(r));
        }
        break;
    }
    case XR_SESSION_STATE_EXITING:
    case XR_SESSION_STATE_LOSS_PENDING: {
        running = false;
        std::scoped_lock lock{ended_mutex};
        session_ended = true;
        ended_cv.notify_all();
        break;
    }
    default:
        break;
    }
}

// Returns false once the instance is lost.
bool Runtime::PollEvents() {
    auto& xr = Xr();
    while (true) {
        XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
        const XrResult r = xr.xrPollEvent(instance, &event);
        if (r == XR_EVENT_UNAVAILABLE) {
            return true;
        }
        if (XR_FAILED(r)) {
            VR_LOG_ERROR("xr: xrPollEvent: %s", ResultName(r));
            lost = true;
            return false;
        }
        switch (event.type) {
        case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED: {
            const auto& e = reinterpret_cast<const XrEventDataSessionStateChanged&>(event);
            OnState(e.state);
            break;
        }
        case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING: {
            VR_LOG_ERROR("xr: instance loss pending (the runtime is going away)");
            running = false;
            lost = true;
            std::scoped_lock lock{ended_mutex};
            ended_cv.notify_all();
            return false;
        }
        case XR_TYPE_EVENT_DATA_EVENTS_LOST:
            VR_LOG_WARNING("xr: events lost");
            break;
        case XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB: {
            const auto& e = reinterpret_cast<const XrEventDataDisplayRefreshRateChangedFB&>(event);
            VR_LOG_INFO("xr: the display went from %.1f to %.1f Hz", e.fromDisplayRefreshRate,
                        e.toDisplayRefreshRate);
            display_period.Reset(e.toDisplayRefreshRate);
            break;
        }
        case XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED:
            profile = actions.CurrentProfile();
            VR_LOG_INFO("xr: controllers: %s", profile.empty() ? "none" : profile.c_str());
            break;
        case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING:
            // SteamVR's recenter moves LOCAL, and the screen (placed in LOCAL) with it.
            VR_LOG_INFO("xr: the runtime recentred");
            break;
        default:
            break;
        }
    }
}

bool Runtime::WantsFrames() const {
    return running.load() && session != XR_NULL_HANDLE && !quit.load() && !core_stopped.load();
}

// The core's thread. Never two swapchains changed at once: the old one waits for its held image,
// and goes only once the new one has a picture on view (Azahar's flash3 rule).
bool Runtime::EnsureSwapchain(uint32_t width, uint32_t height, EyesIn eyes) {
    // PSXR picture-fix: Immersive's picture an eye a layer (at up to the largest image the runtime
    // makes, not half of it), in a projection layer. The screen's two eyes one over the other in one
    // layer, as Azahar VR has them: DQ8's Geometry 3D looked flat on the Frame with an eye a layer
    // in its quads (2026-12-24), though the two pictures differ; not proven to be why. A change makes
    // a new swapchain.
    const bool same_eyes = chain.eyes == eyes;
    const uint32_t layers = eyes == EyesIn::Layers ? 2u : 1u;
    if (eyes == EyesIn::Stacked) {
        height *= 2;
    }
    if (chain.handle && same_eyes && chain.width >= width && chain.height >= height) {
        return true;
    }
    // Frame lesson: no swapchain changes unless the session is FOCUSED (SteamVR on the Frame
    // dropped frames and once lost the session on changes while VISIBLE). The first one is made
    // as soon as the session runs.
    if (chain.handle && state.load() != XR_SESSION_STATE_FOCUSED) {
        return true; // the picture is scaled into the one there is
    }
    // Grow only, rounded: PS2 games change their resolution often.
    width = std::min(RoundUp(std::max(width, same_eyes ? chain.width : 0u), 64), max_width);
    height = std::min(RoundUp(std::max(height, same_eyes ? chain.height : 0u), 64), max_height);
    auto& xr = Xr();
    XrSwapchain made = XR_NULL_HANDLE;
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
                    XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    ci.format = swapchain_format;
    ci.sampleCount = 1;
    ci.width = width;
    ci.height = height;
    ci.faceCount = 1;
    ci.arraySize = layers;
    ci.mipCount = 1; // SteamVR on the Frame allocates level 0 only
    const XrResult r = queue_lock.With([&] { return xr.xrCreateSwapchain(session, &ci, &made); });
    if (XR_FAILED(r)) {
        VR_LOG_ERROR("xr: xrCreateSwapchain %ux%u, %u layer(s): %s", width, height, layers, ResultName(r));
        return chain.handle != XR_NULL_HANDLE;
    }
    uint32_t count = 0;
    xr.xrEnumerateSwapchainImages(made, 0, &count, nullptr);
    std::vector<XrSwapchainImageVulkan2KHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    xr.xrEnumerateSwapchainImages(made, count, &count,
                                  reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()));
    Chain fresh;
    fresh.handle = made;
    fresh.width = width;
    fresh.height = height;
    fresh.layers = layers;
    fresh.eyes = eyes;
    for (const auto& image : images) {
        fresh.images.push_back(image.image);
    }
    presenter.AddTargets(fresh.images, swapchain_format, width, height, layers);
    {
        std::scoped_lock lock{screens_mutex};
        if (old_chain.handle) {
            DestroyChain(old_chain); // never shown again: the newer one had a picture
            old_chain_done = false;
        }
        if (chain.handle) {
            if (chain.has_image) {
                old_chain = std::move(chain); // on view until `fresh` has a picture
            } else {
                DestroyChain(chain);
            }
        }
        chain = std::move(fresh);
    }
    VR_LOG_INFO("xr: screen swapchain %ux%u%s, %u images%s", width, height,
                eyes == EyesIn::Layers    ? " an eye, 2 layers"
                : eyes == EyesIn::Stacked ? ", an eye over the other"
                                          : "",
                count,
                old_chain.handle ? " (the one before stays on view until it has a picture)" : "");
    return true;
}

void Runtime::DestroyChain(Chain& c) {
    if (!c.handle) {
        return;
    }
    presenter.ForgetTargets(c.images);
    if (c.waited) {
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        queue_lock.With([&] { return Xr().xrReleaseSwapchainImage(c.handle, &ri); });
    }
    queue_lock.With([&] { return Xr().xrDestroySwapchain(c.handle); });
    RetiredSwapchains::Note(reinterpret_cast<uint64_t>(c.handle));
    c = {};
}

void Runtime::WaitReleased() {
    std::unique_lock lock{handoff_mutex};
    handoff_cv.wait(lock, [&] { return !pending.set || quit.load(); });
}

void Runtime::SetZBuffer(const ZBufferSettings& settings) {
    passes.SetZBuffer(settings);
}

bool Runtime::LatestViews(CoreFrame::EyeView out[2], bool* recentred) {
    HeadViews v;
    if (!views.Read(v)) {
        return false;
    }
    out[0] = v.eye[0];
    out[1] = v.eye[1];
    if (recentred) {
        *recentred = v.recentres != recentres_told;
    }
    recentres_told = v.recentres;
    return true;
}

void Runtime::SubmitFrame(const CoreFrame& core_frame) {
    if (!WantsFrames() || !core_frame.HasPicture()) {
        s_dropped++;
        return;
    }
    std::scoped_lock produce{produce_mutex};
    { // PSXR next-rows: the size the game draws at, each time it changes (Internal Resolution,
      // Immersive's steps, Dynamic Resolution's).
        static uint64_t s_size = 0;
        const PixelRect l = core_frame.RectOf(Eye::Left);
        const uint64_t size = (uint64_t{l.width} << 32) | l.height | (core_frame.stereo ? 1ull << 63 : 0);
        if (size != s_size) {
            s_size = size;
            VR_LOG_INFO("xr: the game's picture is %ux%u%s", l.width, l.height,
                        core_frame.stereo ? " an eye" : "");
        }
    }
    // One frame in flight: the last one is released (its fence waited, its pacing slot taken).
    WaitReleased();
    if (!WantsFrames()) {
        return;
    }
    {
        // The swapchain before went off view (the frame loop saw the new one shown): it goes
        // here, on the thread that owns the screen pass.
        std::scoped_lock lock{screens_mutex};
        if (old_chain.handle && old_chain_done) {
            DestroyChain(old_chain);
            old_chain_done = false;
        }
    }
    // host3d: Z-Buffer 3D makes both eyes of a mono picture from its depth (vr/frame_passes.h).
    // Eye-Tracked Convergence, off: one atomic read.
    const bool eyes_followed = gaze_probe.Active();
    const float convergence_depth =
        eyes_followed ? gaze_probe.Follow(core_frame, passes.ZBufferOn()) : 0.0f;
    const CoreFrame eyes_frame =
        passes.MakeEyes(core_frame, holo.load(), max_shift.load(), convergence_depth);
    // ==== PSXR shaders: the post-process pass, on each eye's finished picture, after the passes
    // that make the eyes' pictures (Z-Buffer 3D above); the screen pass and the swapchain's size
    // take what it gives (its own images when a shader is on). ====
    CoreFrame shaded;
    const CoreFrame& shown = ShadeFrame(eyes_frame, &shaded) ? shaded : eyes_frame;
    // ==== end PSXR shaders ====
    // ==== PSXR frame gen: the screen as always, then the picture to Frame Generation (after the
    // screen pass's submit, which waited on the core's semaphores). ====
    if (PresentFrame(shown)) {
        StageFrame(shown);
        if (eyes_followed) { // after the passes that waited for the core's picture
            gaze_probe.Start(core_frame);
        }
    }
}

bool Runtime::PresentFrame(const CoreFrame& frame) {
    // ==== end PSXR frame gen ====
    const PixelRect left = frame.RectOf(Eye::Left);
    const PixelRect right = frame.RectOf(Eye::Right);
    const bool stereo = frame.stereo && !right.Empty();
    const uint32_t eye_w = std::max(left.width, stereo ? right.width : 0u);
    const uint32_t eye_h = std::max(left.height, stereo ? right.height : 0u);
    // A picture without the head's place now and then (Immersive starting or stopping, a menu) keeps
    // the swapchain there is: a new one only after half a second of them.
    const bool eyes_apart = frame.tracked && frame.view_valid;
    const auto now = std::chrono::steady_clock::now();
    if (eyes_apart || !stereo) {
        stacked_since = {};
    } else if (stacked_since == std::chrono::steady_clock::time_point{}) {
        stacked_since = now;
    }
    const bool keep = chain.handle && chain.eyes == EyesIn::Layers &&
                      now - stacked_since < std::chrono::milliseconds(500);
    const EyesIn eyes_in = !stereo                 ? EyesIn::One
                           : (eyes_apart || keep) ? EyesIn::Layers
                                                  : EyesIn::Stacked;
    if (!EnsureSwapchain(eye_w, eye_h, eyes_in)) {
        s_dropped++;
        return false;
    }
    // Acquire and wait (Azahar's Acquire): the acquire under the queue lock, the wait without.
    auto& xr = Xr();
    if (!chain.acquired) {
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        const XrResult r = queue_lock.With(
            [&] { return xr.xrAcquireSwapchainImage(chain.handle, &ai, &chain.index); });
        if (XR_FAILED(r)) {
            VR_LOG_ERROR("xr: xrAcquireSwapchainImage: %s", ResultName(r));
            s_dropped++;
            return false;
        }
        chain.acquired = true;
    }
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = 100'000'000; // 100 ms; the compositor holds an image for a refresh or two
    const XrResult wr = xr.xrWaitSwapchainImage(chain.handle, &wi);
    if (wr == XR_TIMEOUT_EXPIRED) {
        s_timeouts++; // kept acquired: the next frame waits for the same image again
        return false;
    }
    if (XR_FAILED(wr)) {
        VR_LOG_ERROR("xr: xrWaitSwapchainImage: %s", ResultName(wr));
        s_dropped++;
        return false;
    }
    chain.acquired = false;
    chain.waited = true;

    // Mono: the whole image (layer 0). Stereo: in one layer the left eye on top, the right eye below;
    // in two an eye a layer.
    ScreenPresenter::Region regions[2];
    if (stereo && chain.layers == 1) {
        regions[0] = {0.0f, 0.0f, 1.0f, 0.5f};
        regions[1] = {0.0f, 0.5f, 1.0f, 0.5f};
    }
    bool drawn = true; // PSXR frame gen
    if (!presenter.Draw(frame, chain.images[chain.index], regions, stereo)) {
        // Nothing drawn: released as it is (it still holds an older picture or nothing).
        s_dropped++;
        drawn = false;
    } else {
        s_draws++;
    }
    std::scoped_lock lock{handoff_mutex};
    pending.set = true;
    last_submit_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count(),
                         std::memory_order_relaxed);
    pending.stereo = stereo;
    pending.tracked = frame.tracked && frame.view_valid;
    pending.one_picture = !stereo || (left.x == right.x && left.y == right.y &&
                                      left.width == right.width && left.height == right.height);
    pending.view[0] = frame.view[0];
    pending.view[1] = frame.view[1];
    pending.aspect = frame.aspect > 0.1f ? frame.aspect : 4.0f / 3.0f;
    pending.picture = frame.picture;
    handoff_cv.notify_all();
    return drawn; // PSXR frame gen
}

// Azahar's handoff thread: an image goes to the runtime only once the GPU finished it, and then
// at the pacing gate's slot.
void Runtime::ReleaseLoop() {
    while (true) {
        Pending job;
        {
            std::unique_lock lock{handoff_mutex};
            handoff_cv.wait(lock, [&] { return pending.set || quit.load(); });
            if (!pending.set) {
                return; // quit with nothing in flight
            }
            job = pending;
        }
        const bool finished = presenter.Wait();
        if (!finished) {
            s_unfinished++;
        }
        // The gate keeps a ~60 (30, 20) picture game's pictures 2 (4, 6) refreshes each at 120 Hz;
        // PAL's 50 has no such cadence, so its pictures go at once (todo, xr_pacer.h).
        const double fps = core_fps.load();
        if (fps <= 0.0 || XrPacer::NearSixty(fps)) {
            pacing.WaitSlot(release_serial, job.picture);
        }
        {
            // Set releases: under screens_mutex, so a frame's layers see this picture or the one
            // before, whole.
            std::scoped_lock lock{screens_mutex};
            if (chain.handle && chain.waited) {
                XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                const XrResult r = queue_lock.With(
                    [&] { return Xr().xrReleaseSwapchainImage(chain.handle, &ri); });
                if (XR_FAILED(r)) {
                    VR_LOG_ERROR("xr: xrReleaseSwapchainImage: %s", ResultName(r));
                }
                chain.waited = false;
                chain.has_image = true;
                chain.stereo = job.stereo;
                chain.tracked = job.tracked;
                chain.one_picture = job.one_picture;
                chain.view[0] = job.view[0];
                chain.view[1] = job.view[1];
                chain.aspect = job.aspect;
                chain.serial = ++release_serial;
                s_releases++;
                screen_live = !core_stopped.load();
            }
        }
        std::scoped_lock lock{handoff_mutex};
        pending.set = false;
        handoff_cv.notify_all();
    }
}

void Runtime::FrameLoop() {
    QueueLock::MarkXrThread();
    auto& xr = Xr();
    auto second_start = Clock::now();
    std::vector<ScreenLayer> screen_layers;
    std::vector<const XrCompositionLayerBaseHeader*> layers;
    const XrCompositionLayerBaseHeader* diorama_layer = nullptr; // PSXR diorama
    SettingsStore* settings = options.settings;
    FrameXr::Input::InputFrame input_frame;
    std::string game;
    Clock::time_point last_work_end{}; // XrFrameTimes
    while (!quit.load()) {
        if (!lost.load() && !PollEvents()) {
            break;
        }
        const auto now = Clock::now();
        const double seconds = std::chrono::duration<double>(now - second_start).count();
        if (seconds >= 1.0) {
            LogSummary(seconds);
            second_start = now;
            if (running.load()) {
                refresh_setting = ReadRefreshSetting(); // PSXR display: a game's own, a change
            }
        }
        {
            // PSXR display: Refresh Rate, Auto's steps by the game's pictures (AutoSelector).
            static thread_local Clock::time_point last_follow{};
            const double dt = last_follow == Clock::time_point{}
                                  ? 0.0
                                  : std::chrono::duration<double>(now - last_follow).count();
            last_follow = now;
            // PSXR next-picture: Azahar's: Auto keeps 120 Hz for Black Frame Insertion
            static thread_local bool bfi_on = false;
            if (seconds >= 1.0 || dt == 0.0) {
                std::string g;
                {
                    std::scoped_lock lock{game_mutex};
                    g = game_key;
                }
                bfi_on = BfiSetting(g);
            }
            FollowRefreshRate(running.load(), bfi_on, dt);
        }
        if (session_ended.load() || lost.load()) {
            break;
        }
        if (!running.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        XrFrameWaitInfo fwi{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState fs{XR_TYPE_FRAME_STATE};
        const auto wait_call = Clock::now(); // XrFrameTimes
        XrResult r = xr.xrWaitFrame(session, &fwi, &fs);
        if (XR_FAILED(r)) {
            VR_LOG_ERROR("xr: xrWaitFrame: %s", ResultName(r));
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        paced_period_ns = fs.predictedDisplayPeriod;
        const int64_t own_period = display_period.Note(fs.predictedDisplayPeriod);
        period_ns = own_period;
        const auto work_start = Clock::now(); // XrFrameTimes
        XrFrameBeginInfo fbi{XR_TYPE_FRAME_BEGIN_INFO};
        r = queue_lock.With([&] { return runtime_time[0].Of([&] { return xr.xrBeginFrame(session, &fbi); }); });
        if (XR_FAILED(r)) {
            VR_LOG_ERROR("xr: xrBeginFrame: %s", ResultName(r));
            continue;
        }
        s_frames++;
        xr_frame++;

        // The controllers, then the shell (menu, pointer, pad). Before the screen's layers: an
        // overlay's new picture is copied and released outside screens_mutex.
        FrameOverlay overlay;
        int64_t hooks_ns = 0;
        if (options.hooks) {
            FrameInput in;
            in.input = &input_frame;
            in.have_input = actions_ok && state.load() == XR_SESSION_STATE_FOCUSED &&
                            actions.Sync(local_space, view_space, fs.predictedDisplayTime,
                                         input_frame);
            if (in.have_input && profile.empty()) {
                profile = actions.CurrentProfile();
            }
            in.profile = profile;
            in.now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            Clock::now().time_since_epoch())
                            .count();
            in.frame = xr_frame;
            in.passthrough_ok = PassthroughSupported(); // PSXR android; next-picture: alpha blend
            in.display_period_ns = own_period; // PSXR display
            in.screen = screen_shown;
            // PSXR next-rows: Screen Curve's lock (a cylinder layer).
            in.can_curve = HasExtension(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
            in.display_hz = display_hz.load();      // PSXR next-rows: the Stats tab
            in.late_frames = pacing.LatePictures();
            in.anchor = anchor; // PSXR display: the screen grab's frame
            in.eyes_valid = eyes_shown_ok; // PSXR display: the toast's corner (hud.cpp InView)
            in.eyes[0] = eyes_shown[0];
            in.eyes[1] = eyes_shown[1];
            in.immersive_tan = immersive_tan;
            const auto hooks_start = Clock::now();
            options.hooks->OnFrame(in, &overlay);
            overlays.Poll(); // copies that finished are released, queued ones start
            if (overlay.recentre_screen) {
                recentre = true;
            }
            if (overlay.screen_move.clear) { // PSXR display: a game with none saved
                screen_moved = false;
            }
            if (overlay.screen_move.active) { // PSXR display: a grip holds the screen
                screen_moved = true;
                moved_pose = overlay.screen_move.pose;
                moved_height = overlay.screen_move.height_m;
            }
            for (int i = 0; i < kOverlayImages; i++) {
                if (overlay.upload[i].pixels) {
                    overlays.Upload(session, swapchain_format, static_cast<OverlayImage>(i),
                                    overlay.upload[i]);
                } else if (overlay.upload[i].prepare) {
                    overlays.Prepare(session, swapchain_format, static_cast<OverlayImage>(i),
                                     overlay.upload[i].width, overlay.upload[i].height);
                }
            }
            hooks_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() -
                                                                            hooks_start)
                           .count();
        }

        if (recentre.exchange(false)) {
            Recentre(fs.predictedDisplayTime);
        }
        // host3d: the eyes at this frame's display time, for Window Parallax and the screen's
        // limit for the eyes' pictures. imm-polish: the core (GET_VR_FRAME_STATE) gets the eyes at
        // the display time its picture will first show at: this frame's, plus the refreshes its
        // tracked pictures took from the frame that handed their eyes out to their first display
        // (PoseLead). The projection layer then carries the eyes the picture was drawn for, and
        // the runtime's own reprojection corrects only the prediction's error.
        if (pose_lead_reset.exchange(false)) {
            pose_lead.Reset();
        }
        XrView located[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        bool located_ok = false;
        {
            const auto locate = [&](XrTime time, XrView out[2]) {
                XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
                vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                vli.displayTime = time;
                vli.space = local_space;
                XrViewState vs{XR_TYPE_VIEW_STATE};
                uint32_t n = 0;
                const XrResult lr = xr.xrLocateViews(session, &vli, &vs, 2, &n, out);
                constexpr XrViewStateFlags kValid =
                    XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
                return XR_SUCCEEDED(lr) && n == 2 && (vs.viewStateFlags & kValid) == kValid;
            };
            located_ok = locate(fs.predictedDisplayTime, located);
            eyes_shown_ok = located_ok; // PSXR display: for the next frame's hooks
            if (located_ok) {
                eyes_shown[0] = located[0];
                eyes_shown[1] = located[1];
            }
            // In the display's own refreshes: with the runtime's stretched ones the most it looks
            // ahead (kMaxLead) was a third of a second.
            const int64_t lead = pose_lead.LeadRefreshes(own_period);
            const XrTime target = fs.predictedDisplayTime + lead * own_period;
            XrView ahead[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            const bool ahead_ok = located_ok && lead > 0 && locate(target, ahead);
            const XrView* for_core = ahead_ok ? ahead : located;
            if (located_ok) {
                HeadViews hv;
                for (int e = 0; e < 2; e++) {
                    const XrPosef& p = for_core[e].pose;
                    const XrFovf& f = for_core[e].fov;
                    hv.eye[e].position[0] = p.position.x;
                    hv.eye[e].position[1] = p.position.y;
                    hv.eye[e].position[2] = p.position.z;
                    hv.eye[e].orientation[0] = p.orientation.x;
                    hv.eye[e].orientation[1] = p.orientation.y;
                    hv.eye[e].orientation[2] = p.orientation.z;
                    hv.eye[e].orientation[3] = p.orientation.w;
                    hv.eye[e].fov_tan[0] = std::tan(-f.angleLeft);
                    hv.eye[e].fov_tan[1] = std::tan(f.angleRight);
                    hv.eye[e].fov_tan[2] = std::tan(f.angleUp);
                    hv.eye[e].fov_tan[3] = std::tan(-f.angleDown);
                }
                // Canted displays, Immersive's window (Azahar's placement and offset) and 3D Depth: before the
                // core and the pose lead have them, so each picture is shown for the eyes it was drawn for.
                ImmersiveWindow::MakeParallel(hv.eye);
                ImmersiveWindow::Apply(overlay.immersive, hv.eye);
                hv.recentres = recentres.load();
                views.Publish(hv);
                pose_lead.NoteHanded(fs.predictedDisplayTime,
                                     ahead_ok ? target : fs.predictedDisplayTime, hv.eye);
            }
        }
        // The screen's place and shape: the game's own values (Per-Game), else the global ones.
        {
            std::scoped_lock lock{game_mutex};
            game = game_key;
        }
        const auto number = [&](const char* key, double fallback) {
            if (!settings) {
                return fallback;
            }
            return DoubleFor(*settings, game, key, fallback);
        };
        const float distance =
            static_cast<float>(number(Keys::kScreenDistance, Keys::kScreenDistanceDefault));
        const float height =
            static_cast<float>(number(Keys::kScreenHeight, Keys::kScreenHeightDefault));
        const float offset_y =
            static_cast<float>(number(Keys::kScreenOffsetY, Keys::kScreenOffsetYDefault));
        const uint32_t curve_deg = static_cast<uint32_t>(
            std::max(0.0, std::round(number(Keys::kScreenCurve, Keys::kScreenCurveDefault))));
        const bool cylinder_ok = HasExtension(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
        // PSXR display: where a grip left the screen, else the settings' place (after Reset
        // Position too).
        // Aspect Ratio (Azahar's Screen Shape): a shape of the player's own for the screen and the
        // Diorama, whatever the game says its picture is; the picture stretches to it.
        const int shape_choice = static_cast<int>(
            std::lround(number(Keys::kAspectRatio, Keys::kAspectRatioDefault)));
        const float own_shape = shape_choice == Keys::kAspectStandard ? 4.0f / 3.0f
                                : shape_choice == Keys::kAspectWide   ? 16.0f / 9.0f
                                                                      : 0.0f;
        const auto place_screen = [&](float game_shape) {
            const float aspect = own_shape > 0.0f ? own_shape : game_shape;
            if (!screen_moved) {
                return Anchored(anchor, Screen::PlaceScreen(distance, offset_y, height, aspect));
            }
            Screen::Placement p = Screen::PlaceScreen(1.0f, 0.0f, moved_height, aspect);
            p.pose = moved_pose;
            return p;
        };
        screen_shown = {};
        immersive_tan = 0.0f;

        // PSXR diorama: while it shows, its projection layer is the screen (in the layers' own
        // shape), drawn at the screen's place and size; outside screens_mutex (the core's thread
        // takes that lock for each frame).
        diorama_layer = nullptr;
        Screen::Placement diorama_place{}; // PSXR next-visuals: for the controllers' occluder
        float diorama_radius = 0.0f;
        bool diorama_place_ok = false;
        if (diorama && fs.shouldRender && screen_live.load()) {
            float shape = 4.0f / 3.0f;
            if (diorama->Active(game, &shape)) {
                // At the screen's place after Reset Position too (Anchored, as the quad).
                const Screen::Placement place = place_screen(shape);
                const float radius = cylinder_ok ? Screen::CurveRadius(place.size.width, curve_deg)
                                                 : 0.0f;
                diorama_layer = diorama->Frame(session, system, instance, local_space,
                                               fs.predictedDisplayTime, fs.predictedDisplayPeriod,
                                               swapchain_format, {place.pose, place.size, radius}, game,
                                               state.load() == XR_SESSION_STATE_FOCUSED);
                diorama_place = place;
                diorama_radius = radius;
                diorama_place_ok = true;
                // The grip and the beam find the Diorama where the screen would be (owner's Frame
                // test, 2026-12-17: with Layer Separation on, the screen could no longer be held).
                screen_shown.visible = true;
                screen_shown.pose = place.pose;
                screen_shown.width_m = place.size.width;
                screen_shown.height_m = place.size.height;
                screen_shown.curve_radius_m = radius;
                screen_shown.moved = screen_moved;
            }
        }
        // PSXR next-visuals: the controllers' next picture and the one released last (Azahar
        // VR's Visuals::Frame, ControllerModels::Frame), outside screens_mutex as the Diorama.
        // Azahar VR's rule for its immersive top screen (app.cpp, projb): it hides nothing when
        // the choice takes the Primary, else it covers the controllers wherever they are. A
        // tracked frame fills the view, so with Off and Secondary none show.
        ControllerFrame models_frame = overlay.controllers;
        if (tracked_last && !FrameXr::Vis::InFrontOfScreen(
                                FrameXr::Vis::ControllersInFrontFrom(models_frame.choice), true)) {
            models_frame.wanted = false;
        }
        const ControllerFrame& want_models = models_frame;
        if (controllers && fs.shouldRender) {
            Vis::ControllerPass::Views cv;
            cv.valid = located_ok;
            if (located_ok) {
                for (int e = 0; e < 2; e++) {
                    cv.eye[static_cast<std::size_t>(e)] = located[e].pose;
                    cv.fov[static_cast<std::size_t>(e)] = located[e].fov;
                }
                const XrVector3f& l = located[0].pose.position;
                const XrVector3f& r = located[1].pose.position;
                cv.head = {located[0].pose.orientation,
                           {0.5f * (l.x + r.x), 0.5f * (l.y + r.y), 0.5f * (l.z + r.z)}};
            }
            controllers->Frame(session, system, instance, local_space, swapchain_format, cv,
                               want_models, diorama_layer != nullptr || tracked_last,
                               state.load() == XR_SESSION_STATE_FOCUSED);
        }
        // PSXR frame gen: Azahar's runner, each refresh (its swapchain shows instead of the screen's).
        const bool fg_shown = FrameGenRefresh(game, fs.predictedDisplayPeriod, fs.shouldRender);
        uint64_t shown_serial = 0;
        bool shown = false;
        std::size_t screen_eyes_now = 0; // PSXR next-picture: the screens' layers and backings
        {
            std::scoped_lock lock{screens_mutex};
            pacing.NoteLatchTime();
            // The newest chain with a picture; the one before while the new one has none.
            const Chain* c = fg_shown ? &fg_chain // PSXR frame gen
                             : chain.has_image ? &chain
                                               : (old_chain.has_image ? &old_chain : nullptr);
            screen_layers.clear();
            if (c && fs.shouldRender && screen_live.load()) {
                const Screen::Placement place = place_screen(c->aspect);
                const float radius = cylinder_ok ? Screen::CurveRadius(place.size.width, curve_deg)
                                                 : 0.0f;
                UpdateWindowParallax(place, located, located_ok);
                if (!c->tracked && !diorama_layer) { // PSXR display: for the beam and the grip
                    screen_shown.visible = true;
                    screen_shown.pose = place.pose;
                    screen_shown.width_m = place.size.width;
                    screen_shown.height_m = place.size.height;
                    screen_shown.curve_radius_m = radius;
                    screen_shown.moved = screen_moved;
                }
                { // PSXR foveation: where each eye looks in this picture, for the cores
                    Foveation::FramePicture fp;
                    fp.screen = !c->tracked && !diorama_layer;
                    fp.pose = place.pose;
                    fp.size = place.size;
                    fp.stereo = c->stereo;
                    fp.tracked = c->tracked;
                    fp.one_picture = c->one_picture;
                    fp.menu_open = overlay.menu_open;
                    fp.turn = overlay.immersive.turn;
                    if (c->tracked) {
                        immersive_tan = 0.5f * (c->view[0].fov_tan[0] + c->view[0].fov_tan[1]);
                    }
                    for (int e = 0; e < 2; e++) {
                        for (int i = 0; i < 4; i++) {
                            fp.fov_tan[e][i] = c->view[e].fov_tan[i];
                        }
                    }
                    // A tracked picture is drawn looking where the head does (MakeParallel).
                    XrView looking[2] = {located[0], located[1]};
                    if (c->tracked && located_ok) {
                        looking[0].pose.orientation = looking[1].pose.orientation = ImmersiveWindow::HeadTurn(located);
                    }
                    Foveation::XrFrame(session, local_space, fs.predictedDisplayTime,
                                       actions_ok && state.load() == XR_SESSION_STATE_FOCUSED,
                                       looking, located_ok, fp, settings, game.c_str());
                }
                // The one projection layer replaces the screen's quad: a tracked frame's (Immersive) or
                // the Diorama's (a 2D game's layers). Never both: the Diorama is offered only
                // where the core says has_3d false, Immersive only where it says immersive_ok.
                const int eyes = (c->tracked || diorama_layer) ? 0 : c->stereo ? 2 : 1;
                if (c->tracked) {
                    // host3d: a picture drawn for the head's pose: a projection layer with the
                    // eyes it was drawn for (each eye's half of the chain), not the screen.
                    MakeProjection(*c);
                    pose_lead.NoteShown(c->view, fs.predictedDisplayTime, own_period);
                }
                // PSXR next-picture: Black Frame Insertion, as Azahar VR's app.cpp does it for the
                // Off and Wide modes' screen (motion_clarity.h): each game picture on the first
                // refresh it is on view only, at 120 Hz; an opaque black backing of the screen's
                // pose, size and shape under each eye's screen on every refresh while in effect,
                // and on a dark refresh the screen only shrunk to nothing (TopLayersFor). Not with
                // a projection layer (Immersive, the Diorama: Azahar's proj_mode) nor Frame
                // Generation (a picture every refresh).
                namespace MC = FrameXr::MotionClarity;
                MC::TopLayers top_layers;
                {
                    const bool asked = eyes > 0 && !fg_shown && BfiSetting(game);
                    const MC::RateGate::Out rate = clarity_rate.Next(asked, fs.predictedDisplayPeriod);
                    if (rate.say == MC::RateGate::Say::Held) {
                        VR_LOG_INFO("xr: Black Frame Insertion not in effect: the display runs at "
                                    "%.0f Hz, %.2f refreshes a 60 fps picture; it flashes only at "
                                    "a whole number of 2 or more (120 Hz)",
                                    fs.predictedDisplayPeriod > 0
                                        ? 1e9 / static_cast<double>(fs.predictedDisplayPeriod)
                                        : 0.0,
                                    MC::RefreshesPerPicture(fs.predictedDisplayPeriod));
                    } else if (rate.say == MC::RateGate::Say::Again) {
                        VR_LOG_INFO("xr: Black Frame Insertion: the display's rate allows it again");
                    }
                    if (rate.on && !backing_uploaded) {
                        std::array<uint32_t, 16 * 16> px{};
                        px.fill(0xFF000000u); // opaque black
                        OverlayPixels pixels;
                        pixels.pixels = px.data();
                        pixels.width = 16;
                        pixels.height = 16;
                        pixels.fresh = true;
                        backing_uploaded =
                            overlays.Upload(session, swapchain_format, OverlayImage::Backing, pixels);
                    }
                    const XrSwapchain backing_sc = overlays.Swapchain(OverlayImage::Backing);
                    // fixa: the backing only while its layers fit under the runtime's limit (the
                    // last frame's other layers); held while they don't.
                    const bool room =
                        !rate.on || backing_room.Next(MC::BackingRoom::Fits(
                                        max_layers, static_cast<std::size_t>(eyes) + others_last, 2));
                    if (!room && backing_room.TimesOut() != backing_room_logged) {
                        backing_room_logged = backing_room.TimesOut();
                        VR_LOG_INFO("xr: Motion Clarity held: its backing would go over the "
                                    "runtime's %u layers (%d screens, %zu panels and controllers)",
                                    max_layers, eyes, others_last);
                    }
                    MC::Refresh rf;
                    rf.on = rate.on && room;
                    // flash2: played only while nothing is over the game (the menu shut)
                    rf.steady = !overlay.quads[static_cast<std::size_t>(kQuadPanel)].visible;
                    rf.time_ns = fs.predictedDisplayTime;
                    rf.period_ns = fs.predictedDisplayPeriod;
                    rf.picture = MC::PictureId(0, c->serial); // the picture the layer shows now
                    const MC::Decision d = clarity.Next(rf);
                    top_layers = MC::TopLayersFor(rf.on, true, backing_sc != XR_NULL_HANDLE, !d.show);
                    clarity_log.Note(top_layers.omit || top_layers.collapse ? MC::Why::Dark
                                     : d.show                               ? d.why
                                                                            : MC::Why::Off);
                    if (seconds >= 1.0) {
                        const std::string line = clarity_log.Second(
                            clarity.Mean(), fs.predictedDisplayPeriod,
                            backing_sc != XR_NULL_HANDLE, clarity.Hitches());
                        if (!line.empty()) {
                            VR_LOG_INFO("xr: %s", line.c_str());
                        }
                    }
                }
                const XrSwapchain backing_sc =
                    top_layers.backing ? overlays.Swapchain(OverlayImage::Backing) : XR_NULL_HANDLE;
                for (int e = 0; e < eyes; e++) {
                    Quad q;
                    q.swapchain = c->handle;
                    const bool stacked = c->stereo && c->layers == 1;
                    const int32_t h = static_cast<int32_t>(stacked ? c->height / 2 : c->height);
                    q.image_rect = {{0, stacked ? e * h : 0}, {static_cast<int32_t>(c->width), h}};
                    q.array_index = c->stereo && c->layers == 2 ? static_cast<uint32_t>(e) : 0u;
                    q.pose = place.pose;
                    q.size = place.size;
                    q.eye = !c->stereo ? XR_EYE_VISIBILITY_BOTH
                            : e == 0   ? XR_EYE_VISIBILITY_LEFT
                                       : XR_EYE_VISIBILITY_RIGHT;
                    if (backing_sc) { // PSXR next-picture: the backing, the screen's shape
                        Quad b = q;
                        b.swapchain = backing_sc;
                        b.image_rect = {{0, 0}, {16, 16}};
                        b.array_index = 0;
                        b.flags = 0; // opaque
                        if (radius > 0.0f) {
                            screen_layers.emplace_back(MakeCylinder(local_space, b, radius));
                        } else {
                            screen_layers.emplace_back(MakeQuad(local_space, b));
                        }
                    }
                    if (top_layers.omit) {
                        continue;
                    }
                    if (top_layers.collapse) { // a dark refresh: the screen shrunk to nothing
                        q.size = {q.size.width * MC::kCollapse, q.size.height * MC::kCollapse};
                    }
                    if (radius > 0.0f) {
                        screen_layers.emplace_back(MakeCylinder(local_space, q, radius));
                    } else {
                        screen_layers.emplace_back(MakeQuad(local_space, q));
                    }
                }
                screen_eyes_now = screen_layers.size(); // PSXR next-picture: the first layers in it
                shown_serial = fg_shown ? chain.serial : c->serial; // PSXR frame gen: the gate's
                shown = true;
            }
            // PSXR next-visuals: the controllers' eye quads go after the panels and under the
            // beams (Azahar VR's TopLayers), or under the panels (Off over another projection).
            Vis::ControllerPass::EyeQuadSet model_quads;
            const bool model_quads_ready =
                controllers && fs.shouldRender && controllers->EyeQuads(model_quads);
            const bool models_under_panels = controllers && controllers->QuadsUnderPanels();
            std::size_t models_at = screen_layers.size();
            // The menu and the beams, over the screen.
            for (std::size_t slot = 0; slot < overlay.quads.size(); slot++) {
                const OverlayQuad& o = overlay.quads[slot];
                if (slot == static_cast<std::size_t>(kQuadBeam) && !models_under_panels) {
                    models_at = screen_layers.size();
                }
                const XrSwapchain sc =
                    o.visible && fs.shouldRender ? overlays.Swapchain(o.image) : XR_NULL_HANDLE;
                if (!sc) {
                    continue;
                }
                uint32_t w = 0, h = 0;
                overlays.Size(o.image, &w, &h);
                Quad q;
                q.swapchain = sc;
                q.image_rect = o.rect.extent.width > 0
                                   ? o.rect
                                   : XrRect2Di{{0, 0},
                                               {static_cast<int32_t>(w), static_cast<int32_t>(h)}};
                q.pose = o.pose;
                q.size = {o.width_m, o.height_m};
                q.flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT; // premultiplied
                screen_layers.emplace_back(MakeQuad(local_space, q));
            }
            // layer_plan.h: no passthrough and no models' layer yet; one projection layer at most,
            // under the menu's quads: a tracked frame's (host3d) or the Diorama's (PSXR diorama).
            // They never meet (the Diorama is a 2D game's, Immersive a 3D game's); should they,
            // the tracked frame wins, as it is what the core drew for the head.
            const bool tracked_shown = shown && c && c->tracked;
            if (tracked_shown && diorama_layer && !projection_clash_logged) {
                projection_clash_logged = true;
                VR_LOG_WARNING("xr: a tracked frame and the Diorama at once: the tracked frame shows");
            }
            // PSXR next-visuals: the controllers' projection layer (Off) only where neither is.
            const XrCompositionLayerBaseHeader* models_layer =
                controllers && fs.shouldRender && !tracked_shown && !diorama_layer
                    ? controllers->Layer()
                    : nullptr;
            const XrCompositionLayerBaseHeader* projection_layer =
                tracked_shown ? reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection)
                : diorama_layer ? diorama_layer
                                : models_layer;
            tracked_last = tracked_shown;
            // Azahar VR's TopLayers: both canvases' four quads, or, short of room, the pair on
            // view alone (one canvas for a while), or none.
            if (model_quads_ready) {
                const std::size_t used = screen_layers.size() + (projection_layer ? 1 : 0);
                const std::size_t room = max_layers > used ? max_layers - used : 0;
                std::size_t from = 0, n = 0;
                if (room >= model_quads.count) {
                    n = model_quads.count;
                } else if (model_quads.count > 2 && room >= 2) {
                    from = model_quads.keep;
                    n = 2;
                }
                controllers->NoteNoRoom(n > 0 && n < model_quads.count);
                if (n < model_quads.count && !models_room_logged) {
                    models_room_logged = true;
                    VR_LOG_WARNING("xr: %u layers allowed, %zu used: the controllers' quads %zu of %zu",
                                   max_layers, used, n, model_quads.count);
                }
                screen_layers.insert(screen_layers.begin() + static_cast<std::ptrdiff_t>(models_at),
                                     model_quads.quad.begin() + static_cast<std::ptrdiff_t>(from),
                                     model_quads.quad.begin() + static_cast<std::ptrdiff_t>(from + n));
            }
            // Azahar VR's ctrlfront occluders, for the controllers' next picture: the screen (by
            // depth when the choice takes the Primary, PSXR's one screen; else in front of them
            // wherever they are) and every panel but the see-through ring.
            if (controllers && want_models.wanted && located_ok) {
                const XrVector3f& l = located[0].pose.position;
                const XrVector3f& r = located[1].pose.position;
                const XrPosef head{located[0].pose.orientation,
                                   {0.5f * (l.x + r.x), 0.5f * (l.y + r.y), 0.5f * (l.z + r.z)}};
                const auto choice = FrameXr::Vis::ControllersInFrontFrom(want_models.choice);
                const bool always = !FrameXr::Vis::InFrontOfScreen(choice, true);
                std::vector<FrameXr::Vis::Occluder> occ;
                if (screen_shown.visible) {
                    Vis::AddOccluder(occ, screen_shown.pose,
                                     {screen_shown.width_m, screen_shown.height_m},
                                     screen_shown.curve_radius_m, XR_EYE_VISIBILITY_BOTH, always, head);
                } else if (diorama_layer && diorama_place_ok) {
                    Vis::AddOccluder(occ, diorama_place.pose, diorama_place.size, diorama_radius,
                                     XR_EYE_VISIBILITY_BOTH, always, head);
                }
                for (const int slot : {kQuadWindow, kQuadKbKeys, kQuadKbBar, kQuadPanel, kQuadStats}) {
                    const OverlayQuad& o = overlay.quads[static_cast<std::size_t>(slot)];
                    if (o.visible && overlays.Swapchain(o.image)) {
                        Vis::AddOccluder(occ, o.pose, {o.width_m, o.height_m}, 0.0f,
                                         XR_EYE_VISIBILITY_BOTH, false, head);
                    }
                }
                controllers->SetOccluders(std::move(occ));
            }
            // PSXR next-picture: the Background, the game's own or the global one (Azahar VR's
            // per-game vr_background and vr_chroma_key_color).
            const auto whole = [&](const char* key, int fallback) {
                return settings ? static_cast<int>(IntFor(*settings, game, key, fallback)) : fallback;
            };
            const int background = std::clamp(whole(Keys::kBackground, Keys::kBackgroundBlack), 0, 2);
            const int key_color = std::clamp(whole(Keys::kKeyColor, Keys::kKeyColorGreen), 0, 2);
            const bool ext_passthrough = fb_passthrough_supported || htc_passthrough_supported;
            // Azahar VR's hud.cpp PassthroughActive / PassthroughLayer: without an extension, the
            // alpha blend mode and a clear projection layer for this frame's eyes (the 16 x 16
            // Backdrop), sent only on frames without another projection layer (layer_plan.h);
            // the frame is ended with the alpha blend mode either way.
            const bool alpha_wanted = background == Keys::kBackgroundPassthrough &&
                                      !ext_passthrough && alpha_blend_supported;
            const bool key_wanted = background == Keys::kBackgroundChromaKey;
            const int backdrop = alpha_wanted ? 0 : key_wanted ? 1 + key_color : -1;
            if (backdrop >= 0 && backdrop != backdrop_uploaded) {
                std::array<uint32_t, 16 * 16> px{};
                px.fill(backdrop == 0 ? 0u : KeyColorPixel(key_color));
                OverlayPixels pixels;
                pixels.pixels = px.data();
                pixels.width = 16;
                pixels.height = 16;
                pixels.fresh = true;
                if (overlays.Upload(session, swapchain_format, OverlayImage::Backdrop, pixels)) {
                    backdrop_uploaded = backdrop;
                    static const char* const kKeyNames[] = {"green", "blue", "magenta"};
                    VR_LOG_INFO("xr: background image: %s", backdrop == 0 ? "clear (passthrough)"
                                                                       : kKeyNames[key_color]);
                }
            }
            const XrSwapchain backdrop_sc = backdrop >= 0 && backdrop == backdrop_uploaded
                                                ? overlays.Swapchain(OverlayImage::Backdrop)
                                                : XR_NULL_HANDLE;
            XrCompositionLayerProjection square{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
            XrCompositionLayerProjectionView square_views[2]{};
            bool square_filled = false;
            if (alpha_wanted && backdrop_sc && located_ok && fs.shouldRender) {
                for (int e = 0; e < 2; e++) {
                    square_views[e] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
                    square_views[e].pose = located[e].pose;
                    square_views[e].fov = located[e].fov;
                    square_views[e].subImage.swapchain = backdrop_sc;
                    square_views[e].subImage.imageRect = {{0, 0}, {16, 16}};
                    square_views[e].subImage.imageArrayIndex = 0;
                }
                square.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                square.space = local_space;
                square.viewCount = 2;
                square.views = square_views;
                square_filled = true;
            }
            Vis::AssembleLayers<const XrCompositionLayerBaseHeader*>(
                layers,
                square_filled ? reinterpret_cast<const XrCompositionLayerBaseHeader*>(&square)
                              : nullptr,
                projection_layer, 0, screen_layers.size(),
                [&](std::size_t i) { return screen_layers[i].Header(); });
            // Azahar VR's hud.cpp KeyQuad: Chroma Key, one opaque quad of the Key Colour 10 m
            // ahead, 200 m square (past the edge of any headset's view), under every other layer.
            XrCompositionLayerQuad key_layer{XR_TYPE_COMPOSITION_LAYER_QUAD};
            const bool key_shown = key_wanted && backdrop_sc && fs.shouldRender;
            if (key_shown) {
                key_layer.layerFlags = 0; // opaque
                key_layer.space = view_space;
                key_layer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                key_layer.subImage.swapchain = backdrop_sc;
                key_layer.subImage.imageRect = {{0, 0}, {16, 16}};
                key_layer.subImage.imageArrayIndex = 0;
                key_layer.pose = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, -10.0f}};
                key_layer.size = {200.0f, 200.0f};
                layers.insert(layers.begin(),
                              reinterpret_cast<const XrCompositionLayerBaseHeader*>(&key_layer));
            }
            // PSXR android: Background Passthrough, under every other layer (Azahar VR's).
            const bool pt_wanted =
                ext_passthrough && background == Keys::kBackgroundPassthrough;
            const bool pt_on = SyncPassthrough(pt_wanted);
            XrCompositionLayerPassthroughFB fb_pt_layer{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
            XrCompositionLayerPassthroughHTC htc_pt_layer{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_HTC};
            if (pt_on && fb_passthrough_layer) {
                fb_pt_layer.flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                fb_pt_layer.layerHandle = fb_passthrough_layer;
                layers.insert(layers.begin(),
                              reinterpret_cast<const XrCompositionLayerBaseHeader*>(&fb_pt_layer));
            } else if (pt_on && htc_passthrough) {
                // No flags: with the alpha bit the XR Elite's GPU stopped (Azahar VR issue 7).
                htc_pt_layer.layerFlags = 0;
                htc_pt_layer.passthrough = htc_passthrough;
                htc_pt_layer.color = {XR_TYPE_PASSTHROUGH_COLOR_HTC, nullptr, 1.0f};
                layers.insert(layers.begin(),
                              reinterpret_cast<const XrCompositionLayerBaseHeader*>(&htc_pt_layer));
            }
            // PSXR next-picture: Black Frame Insertion's room, for the next frame: every layer
            // but the screens' and their backings'.
            others_last = layers.size() > screen_eyes_now ? layers.size() - screen_eyes_now : 0;
            // VIVE WAVE's compositor runs cleanly up to 8 layers with HTC passthrough (Azahar VR).
            const uint32_t frame_limit =
                pt_on && htc_passthrough && runtime_name.find("VIVE WAVE") != std::string::npos
                    ? std::min<uint32_t>(max_layers, 8)
                    : max_layers;
            if (layers.size() > frame_limit) {
                layers.resize(frame_limit);
            }
            XrFrameEndInfo fei{XR_TYPE_FRAME_END_INFO};
            fei.displayTime = fs.predictedDisplayTime;
            // Azahar VR's frame end: the alpha blend mode while the square is sent (or would be,
            // under another projection layer), else opaque.
            const bool alpha_blend = alpha_wanted && square_filled;
            fei.environmentBlendMode =
                alpha_blend ? XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND : XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            // Azahar VR's background line, once per change.
            if (fs.shouldRender) {
                const int logged = background + (alpha_blend ? 4 : 0) + (pt_on ? 8 : 0) +
                                   (projection_layer ? 16 : 0) + (key_shown ? 32 : 0);
                if (logged != background_logged) {
                    background_logged = logged;
                    VR_LOG_INFO("xr: background: %s, blend mode %s, projection layer: %s%s%s",
                                background == Keys::kBackgroundPassthrough ? "Passthrough"
                                : background == Keys::kBackgroundChromaKey ? "Chroma Key"
                                                                           : "Black",
                                alpha_blend ? "alpha_blend" : "opaque",
                                projection_layer ? "the game's or the controllers'"
                                : square_filled  ? "the clear square"
                                                 : "none",
                                pt_on ? ", the passthrough extension's layer" : "",
                                key_shown ? ", the key colour's quad under the rest" : "");
                }
            }
            fei.layerCount = static_cast<uint32_t>(layers.size());
            fei.layers = layers.empty() ? nullptr : layers.data();
            r = queue_lock.With([&] { return runtime_time[1].Of([&] { return xr.xrEndFrame(session, &fei); }); });
            if (XR_FAILED(r)) {
                VR_LOG_ERROR("xr: xrEndFrame: %s", ResultName(r));
            }
            pacing.NoteLatch(shown_serial, fs.predictedDisplayPeriod, shown);
            // Azahar's DropOldScreens: the one before goes once the new one was on view (on the
            // core's thread, SubmitFrame).
            on_view.Note(diorama_layer  ? diorama->ShownSerial() | (uint64_t{1} << 63)
                         : fg_shown     ? fg_chain.serial | (uint64_t{1} << 62)
                         : shown        ? shown_serial
                                        : 0,
                         DynamicRes::GameFrames(), TestGpu::NowNs());
            if (old_chain.handle && shown && (c == &chain || fg_shown) && r == XR_SUCCESS) {
                old_chain_done = true;
            }
        }
        if (shown) {
            s_shown++;
            s_layers += static_cast<uint32_t>(layers.size());
        }
        const auto work_end = Clock::now();
        frame_times.Add(
            std::chrono::duration_cast<std::chrono::nanoseconds>(work_end - work_start).count(),
            hooks_ns,
            last_work_end.time_since_epoch().count() == 0
                ? 0
                : std::chrono::duration_cast<std::chrono::nanoseconds>(wait_call - last_work_end)
                      .count(),
            fs.predictedDisplayTime, own_period);
        last_work_end = work_end;
    }
    VR_LOG_INFO("xr: session: %s", pose_lead.TotalLine().c_str()); // imm-polish
}

void Runtime::LogSummary(double seconds) {
    uint32_t w = 0, h = 0;
    bool stereo = false, layered = false;
    {
        std::scoped_lock lock{screens_mutex};
        w = chain.width;
        h = chain.height;
        stereo = chain.stereo;
        layered = chain.layers == 2;
    }
    const int64_t p = period_ns.load();
    const uint32_t frames = s_frames.exchange(0);
    const uint32_t timeouts = s_timeouts.exchange(0), unfinished = s_unfinished.exchange(0);
    // PSXR next-rows: the Stats tab's Display, the frames the runtime gave last second.
    display_hz.store(seconds > 0.0 ? frames / seconds : -1.0);
    VR_LOG_INFO("xr: %.1fs %s at %.0f Hz: %u frames (%u with the screen, %u layers), %u drawn, "
                "%u released, %u wait timeouts, %u dropped, %u unfinished; screen %ux%u %s; "
                "queue lock max wait %.2f ms (XR thread)",
                seconds, StateName(state.load()), p > 0 ? 1e9 / p : 0.0, frames,
                s_shown.exchange(0), s_layers.exchange(0), s_draws.exchange(0),
                s_releases.exchange(0), timeouts, s_dropped.exchange(0),
                unfinished, w, h, stereo ? (layered ? "stereo, an eye a layer" : "stereo") : "mono",
                queue_lock.TakeMaxWaitUs() / 1000.0);
    if (const int64_t paced = paced_period_ns.load(); p > 0 && paced > p + p / 20) {
        VR_LOG_INFO("xr: frames are missed: the runtime paces them at %.0f Hz now", 1e9 / static_cast<double>(paced));
    }
    VR_LOG_INFO("xr: XR thread %.1fs: %s", seconds, frame_times.TakeLine().c_str());
    // Time inside the runtime is the frame work's too, and holds the queue: the game waits for it.
    const auto [begin_avg, begin_max] = runtime_time[0].Take();
    const auto [end_avg, end_max] = runtime_time[1].Take();
    if (begin_max > 1.0 || end_max > 1.0) {
        VR_LOG_INFO("xr: %.1fs in the runtime, the queue held: xrBeginFrame %.2f ms on average, %.2f at most; "
                    "xrEndFrame %.2f, %.2f",
                    seconds, begin_avg, begin_max, end_avg, end_max);
    }
    {
        const double longest = on_view.TakeMaxMs();
        if (const uint32_t n = on_view.TakePictures(); n > 0 || longest > 0.0) {
            VR_LOG_INFO("xr: %.1fs on view: %u pictures, one for %.0f ms at the longest", seconds, n, longest);
        }
    }
    if (const std::string line = pose_lead.TakeLine(p); !line.empty()) {
        VR_LOG_INFO("xr: %.1fs %s", seconds, line.c_str()); // imm-polish
    }
    pacing.Second(seconds);
    if (diorama) {
        diorama->LogSecond(seconds); // PSXR diorama
    }
    // PSXR next-rows: Dynamic Resolution judges the second (Azahar's, from Runtime::LogSummary).
    DynamicRes::NoteSecond(seconds, frames, p > 0 ? p / 1e6 : 0.0, screen_live.load(),
                           timeouts + unfinished);
    if (controllers) {
        controllers->LogSecond(seconds); // PSXR next-visuals
    }
}

// PSXR shaders: Super Resolution, then the Shader, for the running game (vr/frame_passes.h).
bool Runtime::ShadeFrame(const CoreFrame& in, CoreFrame* out) {
    std::string game;
    {
        std::scoped_lock lock{game_mutex};
        game = game_key;
    }
    return passes.Shade(in, options.settings, game, out);
}

// PSXR next-picture: VR/motion_clarity_normal, the game's own, else the global one.
bool Runtime::BfiSetting(const std::string& game) const {
    SettingsStore* st = options.settings;
    if (!st) {
        return Keys::kMotionClarityNormalDefault;
    }
    return BoolFor(*st, game, Keys::kMotionClarityNormal, Keys::kMotionClarityNormalDefault);
}

bool PassthroughOffered() {
    return g_passthrough_offered.load(std::memory_order_relaxed);
}

void Runtime::SetGame(const std::string& key) {
    std::scoped_lock lock{game_mutex};
    game_key = key;
    DynamicRes::SetGame(key); // PSXR next-rows: its remembered levels
}

void Runtime::CoreStopped(uint64_t core) {
    {
        std::scoped_lock lock{core_mutex};
        if (core == core_started) {
            core_stopped = true;
        } else {
            // The game was changed: PCSX2's device went after the next core had started. Taken as that
            // one's stop, it kept a PS1 game black for as long as it ran (the Frame, 2026-12-24).
            VR_LOG_INFO("xr: the core before this one is gone: this one's frames go on");
        }
    }
    // No frame is made meanwhile (the next core's, from its own thread); the one under way finishes.
    std::scoped_lock produce{produce_mutex};
    WaitReleased();
    if (core_stopped) {
        screen_live = false; // the last picture of this game goes with it
    }
    presenter.Idle();    // lets go of the views of the core's images
    passes.CoreStopped(); // Z-Buffer 3D eases in again, the screen passes let go of its images
    gaze_probe.Reset();
    {
        // PSXR frame gen: the chains' history is of this game; not while a refresh draws from them.
        std::scoped_lock fg_lock{fg_mutex};
        fg_presenter.Idle();
        frame_gen.Reset();
    }
    passes.ResetHistory(); // PSXR super resolution
    if (diorama) {
        diorama->CoreStopped(); // PSXR diorama
    }
}

bool Runtime::SubmitLayers(const CoreLayers& layers) {
    // PSXR diorama: the core's thread; the XR thread draws them (FrameLoop).
    if (!diorama || !WantsFrames()) {
        return false;
    }
    std::string game;
    {
        std::scoped_lock lock{game_mutex};
        game = game_key;
    }
    std::scoped_lock produce{produce_mutex}; // not while the core before lets go (CoreStopped)
    return diorama->SubmitLayers(layers, game);
}

uint64_t Runtime::CoreStarting() {
    uint64_t core = 0;
    {
        std::scoped_lock produce{produce_mutex};
        WaitReleased();
        std::scoped_lock lock{core_mutex};
        screen_live = false;
        core_stopped = false;
        core = ++core_started;
    }
    pose_lead_reset = true;
    VR_LOG_INFO("xr: a core starts: its frames are shown from its first picture");
    return core;
}

bool Runtime::FrameInFlight() {
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    if (now - last_submit_ns.load(std::memory_order_relaxed) >= kFastForwardGapNs) {
        return false; // too long without a new picture: this one goes (and waits its turn)
    }
    std::scoped_lock lock{handoff_mutex};
    return pending.set;
}

void Runtime::RecentreScreen() {
    recentre = true;
}

// The XR thread: the head's place and its yaw alone (the screen stays upright).
void Runtime::Recentre(XrTime time) {
    XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
    const XrResult r = Xr().xrLocateSpace(view_space, local_space, time, &loc);
    constexpr XrSpaceLocationFlags kValid =
        XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if (XR_FAILED(r) || (loc.locationFlags & kValid) != kValid) {
        VR_LOG_WARNING("xr: Reset Position: the head isn't tracked (%s)", ResultName(r));
        return;
    }
    const XrVector3f f = Screen::Rotate(loc.pose.orientation, XrVector3f{0.0f, 0.0f, -1.0f});
    const float yaw = std::hypot(f.x, f.z) > 0.1f ? std::atan2(-f.x, -f.z) : 0.0f;
    anchor.orientation = {0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
    anchor.position = loc.pose.position;
    screen_moved = false; // PSXR display: back to the settings' place in front of the head
    recentres++; // host3d: RETRO_VR_FRAME_RECENTERED for the core
    VR_LOG_INFO("xr: Reset Position: the screen faces yaw %.1f degrees from %.2f, %.2f, %.2f",
                yaw * 180.0f / 3.14159265f, anchor.position.x, anchor.position.y,
                anchor.position.z);
}

void Runtime::UpdateWindowParallax(const Screen::Placement& place, const XrView located[2],
                                   bool ok) {
    if (!ok) {
        holo_follow.Reset();
        holo = 0.0f;
        WindowParallax::g_head = 0.0f;
        return;
    }
    // Azahar's holo (app.cpp): the head's sideways move against the screen, along its right axis.
    const XrQuaternionf& o = place.pose.orientation;
    const float rx = 1.0f - 2.0f * (o.y * o.y + o.z * o.z);
    const float ry = 2.0f * (o.x * o.y + o.w * o.z);
    const float rz = 2.0f * (o.x * o.z - o.w * o.y);
    const XrVector3f& a = located[0].pose.position;
    const XrVector3f& b = located[1].pose.position;
    const XrVector3f h{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f};
    const XrVector3f& c = place.pose.position;
    const float dx = (h.x - c.x) * rx + (h.y - c.y) * ry + (h.z - c.z) * rz;
    const float ex = b.x - a.x, ey = b.y - a.y, ez = b.z - a.z;
    const float ipd = DepthShift::UsableIpd(std::sqrt(ex * ex + ey * ey + ez * ez));
    holo = holo_follow.Step(dx, 0.5f * ipd);
    WindowParallax::g_head = holo.load();
    max_shift = DepthShift::MaxShift(ipd, place.size.width);
}

void Runtime::MakeProjection(const Chain& c) {
    // A picture both eyes share was drawn for their mean field of view (PS1's centre eye).
    float mean[4];
    for (int i = 0; i < 4; i++) {
        mean[i] = 0.5f * (c.view[0].fov_tan[i] + c.view[1].fov_tan[i]);
    }
    // An eye a layer (a stereo picture), or stacked in one; a mono picture both eyes see whole.
    const bool stacked = c.stereo && c.layers == 1;
    const int32_t h = static_cast<int32_t>(stacked ? c.height / 2 : c.height);
    for (int e = 0; e < 2; e++) {
        const CoreFrame::EyeView& v = c.view[e];
        const float* t = c.one_picture ? mean : v.fov_tan;
        XrCompositionLayerProjectionView& pv = projection_views[e];
        pv = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
        pv.pose.position = {v.position[0], v.position[1], v.position[2]};
        pv.pose.orientation = {v.orientation[0], v.orientation[1], v.orientation[2],
                               v.orientation[3]};
        pv.fov.angleLeft = -std::atan(t[0]);
        pv.fov.angleRight = std::atan(t[1]);
        pv.fov.angleUp = std::atan(t[2]);
        pv.fov.angleDown = -std::atan(t[3]);
        pv.subImage.swapchain = c.handle;
        pv.subImage.imageRect = {{0, stacked ? e * h : 0}, {static_cast<int32_t>(c.width), h}};
        pv.subImage.imageArrayIndex = c.stereo && c.layers == 2 ? static_cast<uint32_t>(e) : 0u;
    }
    projection = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    projection.space = local_space;
    projection.viewCount = 2;
    projection.views = projection_views;
}

void Runtime::RequestExit() {
    if (!session || session_ended.load() || lost.load()) {
        return;
    }
    const XrResult r = Xr().xrRequestExitSession(session);
    VR_LOG_INFO("xr: xrRequestExitSession: %s", ResultName(r));
    if (XR_FAILED(r)) {
        // Not running (READY never came): nothing to end cleanly.
        std::scoped_lock lock{ended_mutex};
        session_ended = true;
        ended_cv.notify_all();
    }
}

bool Runtime::WaitEnded(int timeout_ms) {
    std::unique_lock lock{ended_mutex};
    return ended_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                             [&] { return session_ended.load() || lost.load(); });
}

void Runtime::DestroySession() {
    auto& xr = Xr();
    running = false;
    if (vulkan && vulkan->Device()) {
        presenter.Idle();
        passes.Idle();
        gaze_probe.Reset();
    }
    {
        std::scoped_lock lock{screens_mutex};
        DestroyChain(old_chain);
        DestroyChain(chain);
    }
    DestroyFgChain(); // PSXR frame gen
    overlays.DestroySwapchains();
    backdrop_uploaded = -1; // PSXR next-picture: uploaded again into the next session's
    backing_uploaded = false;
    if (diorama) {
        diorama->DestroySwapchain(); // PSXR diorama
    }
    if (controllers) {
        controllers->DestroySwapchain(); // PSXR next-visuals
    }
    actions.DetachSession();
    DestroyPassthrough(); // PSXR android
    Foveation::XrSessionEnding(); // PSXR foveation
    if (view_space) {
        xr.xrDestroySpace(view_space);
        view_space = XR_NULL_HANDLE;
    }
    if (local_space) {
        xr.xrDestroySpace(local_space);
        local_space = XR_NULL_HANDLE;
    }
    if (session) {
        queue_lock.With([&] { return xr.xrDestroySession(session); });
        session = XR_NULL_HANDLE;
    }
}

bool Runtime::SyncPassthrough(bool want) {
    auto& xr = Xr();
    if (fb_passthrough_supported) {
        if (want) {
            if (!fb_passthrough) {
                XrPassthroughCreateInfoFB ci{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
                XrResult r = xr.xrCreatePassthroughFB(session, &ci, &fb_passthrough);
                if (XR_FAILED(r)) {
                    VR_LOG_ERROR("xr: xrCreatePassthroughFB: %s", ResultName(r));
                    fb_passthrough_supported = false;
                    return false;
                }
                XrPassthroughLayerCreateInfoFB lci{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
                lci.passthrough = fb_passthrough;
                lci.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
                r = xr.xrCreatePassthroughLayerFB(session, &lci, &fb_passthrough_layer);
                if (XR_FAILED(r)) {
                    VR_LOG_ERROR("xr: xrCreatePassthroughLayerFB: %s", ResultName(r));
                    DestroyPassthrough();
                    fb_passthrough_supported = false;
                    return false;
                }
            }
            if (!fb_passthrough_running) {
                const XrResult sr = xr.xrPassthroughStartFB(fb_passthrough);
                const XrResult rr = xr.xrPassthroughLayerResumeFB(fb_passthrough_layer);
                if (XR_FAILED(sr) || XR_FAILED(rr)) {
                    VR_LOG_ERROR("xr: starting FB passthrough: %s / %s", ResultName(sr), ResultName(rr));
                    return false;
                }
                fb_passthrough_running = true;
                VR_LOG_INFO("xr: XR_FB_passthrough started");
            }
            return true;
        }
        if (fb_passthrough_running) {
            if (xr.xrPassthroughLayerPauseFB) {
                xr.xrPassthroughLayerPauseFB(fb_passthrough_layer);
            }
            if (xr.xrPassthroughPauseFB) {
                xr.xrPassthroughPauseFB(fb_passthrough);
            }
            fb_passthrough_running = false;
            VR_LOG_INFO("xr: XR_FB_passthrough paused");
        }
        return false;
    }
    if (htc_passthrough_supported) {
        if (want) {
            if (!htc_passthrough) {
                // Made once the session ran about a second with it wanted, with the queue held:
                // made in the first frames, the XR Elite's queue stopped (Azahar VR issue 9).
                constexpr uint32_t kSettleFrames = 90;
                if (++htc_wanted_frames < kSettleFrames) {
                    return false;
                }
                XrPassthroughCreateInfoHTC ci{XR_TYPE_PASSTHROUGH_CREATE_INFO_HTC};
                ci.form = XR_PASSTHROUGH_FORM_PLANAR_HTC;
                const XrResult r =
                    queue_lock.With([&] { return xr.xrCreatePassthroughHTC(session, &ci, &htc_passthrough); });
                if (XR_FAILED(r)) {
                    VR_LOG_ERROR("xr: xrCreatePassthroughHTC: %s", ResultName(r));
                    htc_passthrough = XR_NULL_HANDLE;
                    htc_passthrough_supported = false;
                    return false;
                }
                VR_LOG_INFO("xr: XR_HTC_passthrough started");
            }
            return true;
        }
        htc_wanted_frames = 0;
        if (htc_passthrough) {
            queue_lock.With([&] { return xr.xrDestroyPassthroughHTC(htc_passthrough); });
            htc_passthrough = XR_NULL_HANDLE;
            VR_LOG_INFO("xr: XR_HTC_passthrough stopped");
        }
    }
    return false;
}

void Runtime::DestroyPassthrough() {
    auto& xr = Xr();
    if (fb_passthrough_layer && xr.xrDestroyPassthroughLayerFB) {
        xr.xrDestroyPassthroughLayerFB(fb_passthrough_layer);
    }
    fb_passthrough_layer = XR_NULL_HANDLE;
    if (fb_passthrough && xr.xrDestroyPassthroughFB) {
        xr.xrDestroyPassthroughFB(fb_passthrough);
    }
    fb_passthrough = XR_NULL_HANDLE;
    fb_passthrough_running = false;
    if (htc_passthrough && xr.xrDestroyPassthroughHTC) {
        queue_lock.With([&] { return xr.xrDestroyPassthroughHTC(htc_passthrough); });
    }
    htc_passthrough = XR_NULL_HANDLE;
    htc_wanted_frames = 0;
}

void Runtime::Shutdown() {
    quit = true;
    {
        std::scoped_lock lock{handoff_mutex};
        handoff_cv.notify_all();
    }
    if (release_thread.joinable()) {
        release_thread.join();
    }
    if (frame_thread.joinable()) {
        frame_thread.join();
    }
    if (session) {
        DestroySession();
    }
    DynamicRes::Stop(); // PSXR next-rows
    passes.Shutdown(); // Z-Buffer 3D, PSXR shaders, PSXR super resolution
    gaze_probe.Shutdown();
    frame_gen.Destroy();  // PSXR frame gen
    fg_presenter.Shutdown();
    presenter.Shutdown();
    diorama.reset(); // PSXR diorama
    controllers.reset(); // PSXR next-visuals
    overlays.Shutdown();
    if (vulkan) {
        vulkan->Destroy(); // after the session, before the XR instance
        vulkan.reset();
    }
    Foveation::XrInstanceEnding(); // PSXR foveation
    actions.Destroy();
    actions_ok = false;
    if (instance) {
        Xr().xrDestroyInstance(instance);
        instance = XR_NULL_HANDLE;
        UnloadInstanceFunctions();
    }
}

} // namespace PSXR::VR
