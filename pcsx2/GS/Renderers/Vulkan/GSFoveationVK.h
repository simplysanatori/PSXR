// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0+

// PSXR foveation, the PS2 side: Foveated Rendering on the GS's own render targets with a
// VK_KHR_fragment_shading_rate attachment, as Azahar VR does on the 3DS's (its
// vk_render_manager.cpp GetRenderpassFsr and GetShadingRateView). The host says what to do through
// RETRO_ENVIRONMENT_PSXR_GET_FOVEATION (src/vr/libretro/psxr_libretro_vr.h); the libretro core
// asks it (pcsx2-libretro/Main.cpp) and hands it here.
//
// Off is the GS as it was: nothing here runs unless the frontend can foveate, and then only draws
// to the displayed picture's targets while the level is above Off use passes with the attachment
// (an fsr bit in GSDeviceVK's render pass key, pipeline key and framebuffer). Pipelines that read
// the target they draw (feedback loops, ROV, the target as a texture) or write depth from the
// shader where the device doesn't allow coarse shading with it stay at full rate.

#pragma once

#include "GS/GSVector.h"
#include "GS/Renderers/Vulkan/VKLoader.h"

#include "common/Pcsx2Types.h"

#include <vector>


namespace GSFoveation
{
	/// One answer of the frontend (the GET_FOVEATION call's fields).
	struct Frame
	{
		u32 level = 0; ///< 0 Off, 1 Low, 2 Medium, 3 High
		float inner = 0.4f; ///< full rate inside this ellipse (1 = half the picture's size)
		float middle = 0.7f;
		u8 middle_rate = 0; ///< a rate texel: log2(width) << 2 | log2(height)
		u8 outer_rate = 0;
		float u[2] = {0.5f, 0.5f}; ///< each eye's centre in its picture, v down
		float v[2] = {0.5f, 0.5f};
		bool gaze = false;
		u64 serial = 0;
	};

	/// The frontend answered GET_FOVEATION at context_reset (it can foveate): the device is made
	/// with the shading rate attachment. Before the GS opens.
	void SetFrontendCan(bool can);
	bool FrontendCan();
	/// Each retro_run's answer (any thread).
	void SetFrame(const Frame& frame);
	Frame GetFrame();

	/// The GS's displayed picture this frame (GSRendererHW::GetOutput): its target's size, the
	/// picture's rectangle in it (target pixels), and whether the target packs both eyes side by
	/// side (stereo). The GS thread.
	void NoteDisplayTarget(int width, int height, const GSVector4i& rect, bool packed);
	/// A target of the displayed picture's size (the GS thread).
	bool IsDisplaySize(int width, int height);

	/// The rate of one rate-image texel at distance `d` (Azahar's RateForDistance).
	u8 RateForDistance(const Frame& f, float d);
	/// The rate image of a `width` x `height` target in `texel`-pixel texels, for this frame's
	/// picture: the rings around each eye's centre where the target is the displayed picture's size,
	/// else all full rate. `key` gets a value that changes when the content does.
	void MakeRateImage(const Frame& f, u32 width, u32 height, u32 texel, std::vector<u8>* out, u64* key);
	/// A value that changes when anything MakeRateImage reads for this target does (the GS thread).
	u64 InputsKey(const Frame& f, u32 width, u32 height);
} // namespace GSFoveation

namespace GSFoveationVK
{
	/// SelectDeviceExtensions: wanted (the frontend can foveate) and the device lists it.
	bool WantExtension();
	/// SelectDeviceFeatures: the feature struct to chain (pipeline and attachment rates).
	void* DeviceFeatures();
	/// After the device and its functions: the properties, the texel size, the entry points. False:
	/// no foveation on this device (the GS stays as it was).
	bool Init(VkInstance instance, VkPhysicalDevice gpu, VkDevice device, VmaAllocator allocator);
	/// GSDeviceVK::Destroy, before the allocator goes (the GPU is idle).
	void Shutdown();
	bool Enabled();

	/// The draw can be foveated now: the level is above Off and the target is the displayed
	/// picture's size (upscaled at least 2x, as Azahar's).
	bool WantTarget(int width, int height, float upscale);
	/// Whether a TFX pipeline may take the attachment's rate (else it shades every pixel).
	bool PipelineMayCoarsen(bool reads_target, bool writes_depth, bool interlock);
	/// The pipeline state that takes the attachment's rate (combiner REPLACE), to chain.
	const void* PipelineState();

	/// GSDeviceVK::CreateCachedRenderPass with the fsr bit: the v1 pass description made with
	/// vkCreateRenderPass2 and a shading rate attachment after the others.
	VkResult CreateRenderPass(VkDevice device, const VkRenderPassCreateInfo& info, VkRenderPass* pass);
	/// The rate image's view for a framebuffer of this size (made on first use).
	VkImageView RateView(u32 width, u32 height);
	/// Outside a render pass, before a pass on a framebuffer of this size: its rate image for this
	/// frame (uploaded only when it changes).
	void Refresh(VkCommandBuffer cmd, u32 width, u32 height);
	/// A line for the log every few seconds (passes, uploads).
	void NotePass();
} // namespace GSFoveationVK
