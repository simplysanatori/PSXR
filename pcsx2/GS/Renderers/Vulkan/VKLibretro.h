// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

// Libretro Vulkan context sharing (the lrps2-libretro pattern).
//
// When a libretro frontend drives the GS, the VkInstance (and optionally the
// VkPhysicalDevice) come from the frontend's context-negotiation interface,
// and the VkDevice we create must (a) enable every extension/layer/feature
// the frontend requires and (b) serialise vkQueueSubmit against the
// frontend's own use of the shared graphics queue. Rather than teach
// GSDeviceVK about any of this, the loader's global vkGetInstanceProcAddr is
// swapped for a wrapper that transparently intercepts vkCreateDevice (to
// merge the frontend requirements) and vkQueueSubmit (to lock the queue via
// the retro_hw_render_interface_vulkan). GSDeviceVK only needs two explicit
// branches: adopt the provided instance/gpu instead of creating its own, and
// skip surface/swapchain creation (presentation is handed off through
// set_image from the frontend side).

#pragma once

#include "VKLoader.h"

#include "common/Pcsx2Types.h"
#include "common/WindowInfo.h"

namespace VKLibretro
{
	// True when the libretro frontend owns the display; checked by
	// GSDeviceVK during init/present.
	extern bool Active;

	// Largest output canvas the core will produce: 4x-upscaled PAL expanded
	// to 4:3. Advertised to the frontend as retro_game_geometry
	// max_width/max_height and enforced when the present path sizes the
	// canvas to the merged frame.
	static constexpr u32 kMaxCanvasWidth = 2732;
	static constexpr u32 kMaxCanvasHeight = 2048;
	// PSXR: stereo 3D (Full SBS) puts two such canvases side by side, one per eye.
	static constexpr u32 kMaxStereoCanvasWidth = 2 * kMaxCanvasWidth;

	struct InitInfo
	{
		VkInstance instance = VK_NULL_HANDLE;
		VkPhysicalDevice gpu = VK_NULL_HANDLE;
		VkDevice device = VK_NULL_HANDLE; // filled by the wrapped vkCreateDevice
		PFN_vkGetInstanceProcAddr get_instance_proc_addr = nullptr;
		const char** required_device_extensions = nullptr;
		unsigned num_required_device_extensions = 0;
		const char** required_device_layers = nullptr;
		unsigned num_required_device_layers = 0;
		const VkPhysicalDeviceFeatures* required_features = nullptr;

		// Negotiation v2: the frontend makes the device from our create info
		// (and may hand back one it already owns). Null under v1.
		VkDevice (*create_device_wrapper)(VkPhysicalDevice gpu, void* opaque, const VkDeviceCreateInfo* create_info) = nullptr;
		void* create_device_wrapper_opaque = nullptr;
	};
	extern InitInfo Init;

	// Swap the loader's global vkGetInstanceProcAddr for the intercepting
	// wrapper. Call after Vulkan::LoadVulkanLibrary(), before GS opens.
	void InstallWraps();

	// The retro_hw_render_interface_vulkan acquired after context_reset
	// (stored as void* so this header stays free of libretro headers).
	void SetHWRenderInterface(void* iface);
	void* GetHWRenderInterface();

	// GS-thread -> retro_run frame handoff. The GS present path publishes the
	// current display texture; retro_run consumes it (at most one per call)
	// and forwards it to the frontend via set_image + video_cb.
	struct Frame
	{
		VkImage image = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		VkFormat format = VK_FORMAT_UNDEFINED;
		u32 width = 0;
		u32 height = 0;
		// PSXR: stereo 3D drew each eye into its own part of the image (Full SBS: the left
		// and right halves). eye[0] is the left eye's rectangle, eye[1] the right eye's, in
		// pixels (x, y, width, height); swapped eyes are already swapped here.
		bool stereo = false;
		u32 eye[2][4] = {};
		// PSXR depth: the frame's depth canvas (GSPsxrDepth.h; R32F, the frame's size and
		// rectangles, 0 far, 1 near), shader-readable. Null: none for this frame.
		VkImage depth_image = VK_NULL_HANDLE;
		VkImageView depth_view = VK_NULL_HANDLE;
		VkFormat depth_format = VK_FORMAT_UNDEFINED;
		// PSXR Immersive: the camera take of the vsync this frame was presented at (VR::CameraDriver::GsTag).
		u32 take = 0;
	};
	void PublishFrame(const Frame& frame);
	// PSXR desktop: pcsx2-qt's VR host takes each frame on the GS thread as it is published (after
	// its submit), with no libretro frontend in between. Null: none.
	using FrameSink = void (*)(const Frame& frame, void* opaque);
	void SetFrameSink(FrameSink sink, void* opaque);
	// PSXR desktop: VKLibretro is on for pcsx2-qt's VR host (a sink is set), not for a libretro
	// frontend; only then does GSDeviceVK do the host's parts (wraps, no surface, no window updates).
	bool ForPsxrHost();
	// PSXR desktop: the window pcsx2-qt made for the game while the GS draws swapchain-less for the
	// VR host (its Flat presenter draws into it), and each new size. GS thread. Null: none wanted.
	using HostWindowSink = void (*)(const WindowInfo& window);
	void SetHostWindowSink(HostWindowSink sink);
	void NoteHostWindow(const WindowInfo& window);
	// The window's new size (GSResizeDisplayWindow: pcsx2-qt's display widget). The GS's own
	// ResizeWindow is the canvas the frame is drawn at, not the window.
	void NoteHostWindowSize(u32 width, u32 height, float scale);
	// PSXR desktop: the device is about to go (GS thread): the sink gets an empty frame and lets go
	// of the published images before they are freed.
	void NotifyClosing();
	bool ConsumeFrame(Frame* out_frame); // true if a new frame arrived since the last consume

	// Frame pacing: when enabled, PublishFrame blocks the GS thread until
	// retro_run consumes the frame — the frontend's retro_run cadence becomes
	// the emulation's vsync. Abort before shutdown so the GS thread can't be
	// left parked.
	void SetPacing(bool enabled);
	void AbortPacing();

	void Shutdown();
} // namespace VKLibretro
