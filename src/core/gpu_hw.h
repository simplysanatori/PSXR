// SPDX-FileCopyrightText: 2019-2024 Connor McLaughlin <stenzek@gmail.com>
// SPDX-License-Identifier: (GPL-3.0 OR CC-BY-NC-ND-4.0)

#pragma once

#include "gpu.h"
#include "psxr_hud_spacing.h"
#include "psxr_stereo.h"
#include "texture_replacements.h"

#include "psxr-libretro/picture_3d.h"

#include "util/gpu_device.h"

#include "common/dimensional_array.h"
#include "common/gsvector.h"

#include <array>
#include <functional>
#include <limits>
#include <set>
#include <tuple>
#include <utility>

namespace LayerBuckets {
class Buckets;
}

class Error;

class GPU_SW_Backend;
struct GPUBackendCommand;
struct GPUBackendDrawCommand;

class GPU_HW final : public GPU
{
public:
  enum class BatchRenderMode : u8
  {
    TransparencyDisabled,
    TransparentAndOpaque,
    OnlyOpaque,
    OnlyTransparent,
    ShaderBlend
  };

  enum class BatchTextureMode : u8
  {
    Palette4Bit,
    Palette8Bit,
    Direct16Bit,
    Disabled,

    SpritePalette4Bit,
    SpritePalette8Bit,
    SpriteDirect16Bit,

    MaxCount,

    SpriteStart = SpritePalette4Bit,
  };
  static_assert(static_cast<u8>(BatchTextureMode::Palette4Bit) == static_cast<u8>(GPUTextureMode::Palette4Bit) &&
                static_cast<u8>(BatchTextureMode::Palette8Bit) == static_cast<u8>(GPUTextureMode::Palette8Bit) &&
                static_cast<u8>(BatchTextureMode::Direct16Bit) == static_cast<u8>(GPUTextureMode::Direct16Bit));

  GPU_HW();
  ~GPU_HW() override;

  const Threading::Thread* GetSWThread() const override;
  bool IsHardwareRenderer() const override;

  bool Initialize() override;
  void Reset(bool clear_vram) override;
  bool DoState(StateWrapper& sw, GPUTexture** host_texture, bool update_display) override;

  void RestoreDeviceContext() override;

  void UpdateSettings(const Settings& old_settings) override;
  void UpdateResolutionScale() override final;
  std::tuple<u32, u32> GetEffectiveDisplayResolution(bool scaled = true) override;
  std::tuple<u32, u32> GetFullDisplayResolution(bool scaled = true) override;

  void UpdateDisplay() override;

  // PSXR Geometry 3D and depth hand-over.
  bool PSXRRenderEyes(GPUTexture* color, GPUTexture* depth, bool sbs) override;
  // PSXR layers (core/psxr_stereo.h).
  bool PSXRRenderLayers(GPUTexture* shown, GPUTexture* layers, PSXRStereo::LayerStack* out) override;

private:
  enum : u32
  {
    MAX_BATCH_VERTEX_COUNTER_IDS = 65536 - 2,
    MAX_VERTICES_FOR_RECTANGLE = 6 * (((MAX_PRIMITIVE_WIDTH + (TEXTURE_PAGE_WIDTH - 1)) / TEXTURE_PAGE_WIDTH) + 1u) *
                                 (((MAX_PRIMITIVE_HEIGHT + (TEXTURE_PAGE_HEIGHT - 1)) / TEXTURE_PAGE_HEIGHT) + 1u),
    NUM_TEXTURE_MODES = static_cast<u32>(BatchTextureMode::MaxCount),
  };
  enum : u8
  {
    TEXPAGE_DIRTY_DRAWN_RECT = (1 << 0),
    TEXPAGE_DIRTY_WRITTEN_RECT = (1 << 1),
  };

  static_assert(GPUDevice::MIN_TEXEL_BUFFER_ELEMENTS >= (VRAM_WIDTH * VRAM_HEIGHT));

  struct BatchVertex
  {
    float x;
    float y;
    float z;
    float w;
    u32 color;
    u32 texpage;
    u16 u; // 16-bit texcoords are needed for 256 extent rectangles
    u16 v;
    u32 uv_limits;

    void Set(float x_, float y_, float z_, float w_, u32 color_, u32 texpage_, u16 packed_texcoord, u32 uv_limits_);
    void Set(float x_, float y_, float z_, float w_, u32 color_, u32 texpage_, u16 u_, u16 v_, u32 uv_limits_);
    static u32 PackUVLimits(u32 min_u, u32 max_u, u32 min_v, u32 max_v);
    void SetUVLimits(u32 min_u, u32 max_u, u32 min_v, u32 max_v);
  };

  struct BatchConfig
  {
    BatchTextureMode texture_mode = BatchTextureMode::Disabled;
    GPUTransparencyMode transparency_mode = GPUTransparencyMode::Disabled;
    bool dithering = false;
    bool interlacing = false;
    bool set_mask_while_drawing = false;
    bool check_mask_before_draw = false;
    bool use_depth_buffer = false;
    bool sprite_mode = false;
    bool psxr_flat_near = false; // PSXR Geometry 3D: a flat PGXP piece past the near limit, kept as HUD
    bool psxr_hud = false;       // PSXR depth: a 2D draw over this frame's 3D, written at depth 0 (near)
    bool psxr_fov_3d = false;    // PSXR foveation: PGXP 3D polygons (a w per vertex, not all the same); only set
                                 // while the foveation pipelines exist

    // Returns the render mode for this batch.
    BatchRenderMode GetRenderMode() const;
  };

  struct BatchUBOData
  {
    u32 u_texture_window[4]; // and_x, and_y, or_x, or_y
    float u_src_alpha_factor;
    float u_dst_alpha_factor;
    u32 u_interlaced_displayed_field;
    u32 u_set_mask_while_drawing;

    // PSXR Geometry 3D (core/psxr_stereo.h): this draw's eye. All zero: nothing moves.
    float u_eye_shift;         // NDC of VRAM, signed by eye
    float u_eye_conv;          // convergence w, 0: everything far
    float u_hud_shift;         // HUD Depth, NDC of VRAM, signed by eye (2D batches only)
    float u_camera_zoom;       // 3D Field of View, 1: off
    float u_eye_view_rect[4];  // the picture in VRAM NDC, pre-flip (left, bottom, right, top), inset a pixel
    float u_eye_view_center[2];
    float u_eye_parallax;      // Immersive: 3D vertices move by this / w, NDC of VRAM, signed by eye
    float u_psxr_hud_z;        // PSXR depth: 1 = write depth 0 (a HUD draw), 0 = as the batch says
  };

  struct RendererStats
  {
    u32 num_batches;
    u32 num_vram_read_texture_updates;
    u32 num_uniform_buffer_updates;
  };

  static constexpr GSVector4i VRAM_SIZE_RECT = GSVector4i::cxpr(0, 0, VRAM_WIDTH, VRAM_HEIGHT);
  static constexpr GSVector4i INVALID_RECT =
    GSVector4i::cxpr(std::numeric_limits<s32>::max(), std::numeric_limits<s32>::max(), std::numeric_limits<s32>::min(),
                     std::numeric_limits<s32>::min());

  /// Returns true if a depth buffer should be created.
  GPUTexture::Format GetDepthBufferFormat() const;

  bool CreateBuffers();
  void ClearFramebuffer();
  void DestroyBuffers();

  bool CompilePipelines(Error* error);
  void DestroyPipelines();

  void LoadVertices();

  void PrintSettingsToLog();
  void CheckSettings();

  void UpdateVRAMReadTexture(bool drawn, bool written);
  void UpdateDepthBufferFromMaskBit();
  void CopyAndClearDepthBuffer();
  void ClearDepthBuffer();
  void SetScissor();
  void SetVRAMRenderTarget();
  GPUPipeline::RenderPassFlag PSXRFovFlags() const; // PSXR foveation: the VRAM pass's bits
  void PSXRFovNotePicture();
  void DeactivateROV();
  void MapGPUBuffer(u32 required_vertices, u32 required_indices);
  void UnmapGPUBuffer(u32 used_vertices, u32 used_indices);
  void DrawBatchVertices(BatchRenderMode render_mode, u32 num_indices, u32 base_index, u32 base_vertex);

  u32 CalculateResolutionScale() const;
  GPUDownsampleMode GetDownsampleMode(u32 resolution_scale) const;

  bool IsUsingMultisampling() const;
  bool IsUsingDownsampling() const;

  void SetFullVRAMDirtyRectangle();
  void ClearVRAMDirtyRectangle();

  void AddWrittenRectangle(const GSVector4i rect);
  void AddDrawnRectangle(const GSVector4i rect);
  void AddUnclampedDrawnRectangle(const GSVector4i rect);
  void SetTexPageChangedOnOverlap(const GSVector4i update_rect);

  void CheckForTexPageOverlap(GSVector4i uv_rect);

  bool IsFlushed() const;
  void EnsureVertexBufferSpace(u32 required_vertices, u32 required_indices);
  void EnsureVertexBufferSpaceForCurrentCommand();
  void ResetBatchVertexDepth();

  /// Returns the value to be written to the depth buffer for the current operation for mask bit emulation.
  float GetCurrentNormalizedVertexDepth() const;

  /// Returns if the draw needs to be broken into opaque/transparent passes.
  bool NeedsTwoPassRendering() const;

  /// Returns true if the draw is going to use shader blending/framebuffer fetch.
  bool NeedsShaderBlending(GPUTransparencyMode transparency, BatchTextureMode texture, bool check_mask) const;

  void FillBackendCommandParameters(GPUBackendCommand* cmd) const;
  void FillDrawCommand(GPUBackendDrawCommand* cmd, GPURenderCommand rc) const;
  void UpdateSoftwareRenderer(bool copy_vram_from_hw);

  void FillVRAM(u32 x, u32 y, u32 width, u32 height, u32 color) override;
  void ReadVRAM(u32 x, u32 y, u32 width, u32 height) override;
  void UpdateVRAM(u32 x, u32 y, u32 width, u32 height, const void* data, bool set_mask, bool check_mask) override;
  void CopyVRAM(u32 src_x, u32 src_y, u32 dst_x, u32 dst_y, u32 width, u32 height) override;
  void DispatchRenderCommand() override;
  void UpdateCLUT(GPUTexturePaletteReg reg, bool clut_is_8bit) override;
  void FlushRender() override;
  void DrawRendererStats() override;
  void OnBufferSwapped() override;

  void UpdateVRAMOnGPU(u32 x, u32 y, u32 width, u32 height, const void* data, u32 data_pitch, bool set_mask,
                       bool check_mask, const GSVector4i bounds);
  bool BlitVRAMReplacementTexture(const TextureReplacements::ReplacementImage* tex, u32 dst_x, u32 dst_y, u32 width,
                                  u32 height);

  /// Expands a line into two triangles.
  void DrawLine(const GSVector4 bounds, u32 col0, u32 col1, float depth);

  /// Handles quads with flipped texture coordinate directions.
  void HandleFlippedQuadTextureCoordinates(BatchVertex* vertices);
  bool IsPossibleSpritePolygon(const BatchVertex* vertices) const;
  bool ExpandLineTriangles(BatchVertex* vertices);

  /// Computes polygon U/V boundaries, and for overlap with the current texture page.
  void ComputePolygonUVLimits(BatchVertex* vertices, u32 num_vertices);

  /// PSXR Immersive: draws a polygon with vertices behind the moved camera (GTE::RTPS) up to a near plane. `at` is x and
  /// y times z, and z, of each vertex.
  void ClipNearPolygon(const BatchVertex* vertices, const std::array<std::array<float, 3>, 4>& at, u32 num_vertices);

  /// Sets the depth test flag for PGXP depth buffering.
  void SetBatchDepthBuffer(bool enabled);
  void CheckForDepthClear(const BatchVertex* vertices, u32 num_vertices);
  void SetBatchSpriteMode(bool enabled);

  void UpdateDownsamplingLevels();

  // PSXR Geometry 3D (core/psxr_stereo.h).
  void UpdateDisplayForCurrentEye();
  bool CreateRightEyeBuffers();
  void DestroyRightEyeBuffers();
  void SwapEyes();
  void SetEyeLeft();
  void SyncRightEyeFromLeft();
  void PSXRBeginFrame();
  void PSXRTagDraw(u8 primitive, bool textured, bool semi_transparent, bool has_depth);
  void PSXRProbeConvergence(const BatchVertex* vertices, u32 num_vertices);
  void PSXRSetEyeUniforms(int eye);
  void SetBatchPSXRFlatNear(bool enabled);
  void SetBatchPSXRFov3D(bool enabled);
  // PSXR HUD Spacing (core/psxr_hud_spacing.h).
  struct PSXRHudPlace // where a 2D draw goes: x and y about the picture's middle
  {
    float middle[2] = {};
    float scale[2] = {1.0f, 1.0f};
    bool moves = false;

    float X(float x) const { return moves ? middle[0] + (x - middle[0]) * scale[0] : x; }
    float Y(float y) const { return moves ? middle[1] + (y - middle[1]) * scale[1] : y; }
    GSVector4i Of(const GSVector4i& r) const; // a rectangle, rounded out
  };
  void PSXRHudVBlank();
  void PSXRHudEndFrame();
  void PSXRHudReset();
  PSXRHudPlace PSXRHudDraw(u8 primitive, bool textured, u32 texpage, bool in_world, bool upright,
                           const GSVector4i rect);
  void PSXRHudClip(const PSXRHudPlace& place);
  void PSXRHudWipeSoon();
  void PSXRHudWipe();
  void SetBatchPSXR2D(); // a 2D draw: HUD (depth 0) when it is over this frame's 3D and the host wants depth
  template<typename F>
  void ForEachEye(const F& f);

  // PSXR layers (core/psxr_stereo.h).
  enum class PSXRLayerKind : u8
  {
    Polygon,
    Sprite,
    Line,
    Fill,
    Upload,
  };
  void PSXRLayersUpdate();
  void PSXRLayersDestroy();
  bool PSXRLayersEnsure();
  u32 PSXRLayerDraw(PSXRLayerKind kind, bool textured, bool semi_transparent, bool perspective, GSVector4i rect,
                    bool solid = true);
  void PSXRLayerWrite(PSXRLayerKind kind, GSVector4i vram_rect);
  void PSXRLayerCopy(u32 src_x, u32 src_y, u32 dst_x, u32 dst_y, u32 width, u32 height);
  void PSXRTagBatch(u32 index_count, u32 base_index, u32 base_vertex);
  void PSXRLayersEndFrame();
  void PSXRLayersBuffer(const GSVector4i vram_rect);
  void PSXRSetBuffer(const GSVector4i vram_rect);
  bool PSXRDrawnOnScreen(GSVector4i* origin) const;
  bool PSXRReadsPicture() const;
  void PSXRShareEndFrame();
  GSVector4i PSXRDisplayRect() const;
  GPUPipeline* PSXRTagPipeline(u8 texture_mode, bool interlacing, bool check_mask, bool depth_test);

  void DownsampleFramebuffer();
  void DownsampleFramebufferAdaptive(GPUTexture* source, u32 left, u32 top, u32 width, u32 height);
  void DownsampleFramebufferBoxFilter(GPUTexture* source, u32 left, u32 top, u32 width, u32 height);

  std::unique_ptr<GPUTexture> m_vram_texture;
  std::unique_ptr<GPUTexture> m_vram_depth_texture;
  std::unique_ptr<GPUTexture> m_vram_depth_copy_texture;
  std::unique_ptr<GPUTexture> m_vram_read_texture;
  std::unique_ptr<GPUTexture> m_vram_readback_texture;
  std::unique_ptr<GPUDownloadTexture> m_vram_readback_download_texture;
  std::unique_ptr<GPUTexture> m_vram_replacement_texture;

  std::unique_ptr<GPUTextureBuffer> m_vram_upload_buffer;
  std::unique_ptr<GPUTexture> m_vram_write_texture;

  std::unique_ptr<GPU_SW_Backend> m_sw_renderer;

  BatchVertex* m_batch_vertex_ptr = nullptr;
  u16* m_batch_index_ptr = nullptr;
  u32 m_batch_base_vertex = 0;
  u32 m_batch_base_index = 0;
  u16 m_batch_vertex_count = 0;
  u16 m_batch_index_count = 0;
  u16 m_batch_vertex_space = 0;
  u16 m_batch_index_space = 0;
  s32 m_current_depth = 0;
  float m_last_depth_z = 1.0f;

  u8 m_resolution_scale = 1;
  u8 m_multisamples = 1;

  GPUTextureFilter m_texture_filtering = GPUTextureFilter::Nearest;
  GPUTextureFilter m_sprite_texture_filtering = GPUTextureFilter::Nearest;
  GPULineDetectMode m_line_detect_mode = GPULineDetectMode::Disabled;
  GPUDownsampleMode m_downsample_mode = GPUDownsampleMode::Disabled;
  GPUWireframeMode m_wireframe_mode = GPUWireframeMode::Disabled;

  bool m_supports_dual_source_blend : 1 = false;
  bool m_supports_framebuffer_fetch : 1 = false;
  bool m_true_color : 1 = true;
  bool m_pgxp_depth_buffer : 1 = false;
  bool m_clamp_uvs : 1 = false;
  bool m_compute_uv_range : 1 = false;
  bool m_allow_sprite_mode : 1 = false;
  bool m_allow_shader_blend : 1 = false;
  bool m_prefer_shader_blend : 1 = false;
  bool m_use_rov_for_shader_blend : 1 = false;
  bool m_write_mask_as_depth : 1 = false;
  bool m_depth_was_copied : 1 = false;
  bool m_texture_window_active : 1 = false;
  bool m_rov_active : 1 = false;

  u8 m_texpage_dirty = 0;

  BatchConfig m_batch;

  // Changed state
  bool m_batch_ubo_dirty = true;
  BatchUBOData m_batch_ubo_data = {};

  // Bounding box of VRAM area that the GPU has drawn into.
  GSVector4i m_vram_dirty_draw_rect = INVALID_RECT;
  GSVector4i m_vram_dirty_write_rect = INVALID_RECT;
  GSVector4i m_current_uv_rect = INVALID_RECT;
  s32 m_current_texture_page_offset[2] = {};

  std::unique_ptr<GPUPipeline> m_wireframe_pipeline;

  // [wrapped][interlaced]
  DimensionalArray<std::unique_ptr<GPUPipeline>, 2, 2> m_vram_fill_pipelines{};

  // [depth_test]
  std::array<std::unique_ptr<GPUPipeline>, 2> m_vram_write_pipelines{};
  std::array<std::unique_ptr<GPUPipeline>, 2> m_vram_copy_pipelines{};

  std::unique_ptr<GPUPipeline> m_vram_readback_pipeline;
  std::unique_ptr<GPUPipeline> m_vram_update_depth_pipeline;
  std::unique_ptr<GPUPipeline> m_vram_write_replacement_pipeline;

  std::array<std::unique_ptr<GPUPipeline>, 3> m_vram_extract_pipeline; // [24bit, 2=depth]
  std::unique_ptr<GPUTexture> m_vram_extract_texture;
  std::unique_ptr<GPUTexture> m_vram_extract_depth_texture;
  std::unique_ptr<GPUPipeline> m_copy_depth_pipeline;

  std::unique_ptr<GPUTexture> m_downsample_texture;
  std::unique_ptr<GPUPipeline> m_downsample_first_pass_pipeline;
  std::unique_ptr<GPUPipeline> m_downsample_mid_pass_pipeline;
  std::unique_ptr<GPUPipeline> m_downsample_blur_pass_pipeline;
  std::unique_ptr<GPUPipeline> m_downsample_composite_pass_pipeline;
  std::unique_ptr<GPUSampler> m_downsample_lod_sampler;
  std::unique_ptr<GPUSampler> m_downsample_composite_sampler;
  u32 m_downsample_scale_or_levels = 0;

  // [depth_test][transparency_mode][render_mode][texture_mode][dithering][interlacing][check_mask]
  DimensionalArray<std::unique_ptr<GPUPipeline>, 2, 2, 2, NUM_TEXTURE_MODES, 5, 5, 2> m_batch_pipelines{};

  // PSXR: the batch pipelines and their shaders are made by the first draw that wants them (CompilePipelines).
  using BatchPipelineKey = std::array<u8, 7>; // the indices above
  GPUPipeline* GetBatchPipeline(const BatchPipelineKey& key);
  DimensionalArray<std::unique_ptr<GPUShader>, 2, 2, 2> m_batch_vertex_shaders{};
  DimensionalArray<std::unique_ptr<GPUShader>, 2, 2, 2, NUM_TEXTURE_MODES, 5, 5, 2> m_batch_fragment_shaders{};
  std::function<bool(const BatchPipelineKey&, Error*)> m_make_batch_pipeline;
  std::set<BatchPipelineKey> m_used_batch_pipelines;

  // PSXR Geometry 3D: the other eye's VRAM (the right eye's while m_eye_swapped is false). Swapped with the
  // members above by SwapEyes().
  std::unique_ptr<GPUTexture> m_eye_vram_texture;
  std::unique_ptr<GPUTexture> m_eye_vram_depth_texture;
  std::unique_ptr<GPUTexture> m_eye_vram_depth_copy_texture;
  std::unique_ptr<GPUTexture> m_eye_vram_read_texture;
  std::unique_ptr<GPUTexture> m_eye_vram_extract_texture;
  std::unique_ptr<GPUTexture> m_eye_vram_extract_depth_texture;
  bool m_eye_swapped = false;        // the members hold the right eye's textures
  bool m_stereo_active = false;      // both eyes drawn this frame
  bool m_stereo_wanted = false;      // Geometry 3D asked for and possible
  bool m_right_eye_stale = true;     // the right VRAM must be copied from the left before it is drawn
  bool m_psxr_want_depth = false;    // keep the shown frame's depth for the host
  bool m_right_display_valid = false;
  float m_eye_shift_ndc = 0.0f;      // per eye, VRAM NDC
  float m_head_frame = 0.0f;         // Window Parallax: the head's move for the picture being drawn
  u32 m_head_shown_at = 0;           // the display area's place in VRAM then: another one is a new picture
  u32 m_head_frames = 0;
  float m_hud_shift_ndc = 0.0f;
  PSXRStereo::DominantEye m_dominant_eye = PSXRStereo::DominantEye::Both;
  float m_camera_zoom = 1.0f;
  float m_eye_view_rect[4] = {};
  float m_eye_view_center[2] = {};
  PSXRStereo::ConvergenceEase m_convergence;
  float m_probe_w[25] = {};          // nearest w at each of the 5x5 probe points this frame (0: none)
  float m_frame_probe_w = 0.0f;      // this frame's convergence depth from them
  bool m_frame_probe_found = false;
  u32 m_frame_draws = 0;
  u32 m_frame_draws_3d = 0;
  u32 m_frame_flushes = 0;           // batches drawn this frame (each a target change in stereo)
  Picture3D::Share m_psxr_share;     // how much of this frame's picture is 3D
  Picture3D::Rule m_psxr_rule;       // has_3d from it
  int m_psxr_share_last = 0;         // the last frame's, permille
  u32 m_psxr_share_vblanks = 0;      // since the last frame ended
  u32 m_psxr_share_idle = 0;         // frames in a row that drew nothing
  u32 m_psxr_share_flips = 0;        // above 0: the game flipped its buffers in the last second
  GSVector4i m_psxr_buffer = {};     // where in VRAM the frame is drawn, the size of the picture
  bool m_psxr_mark_hud = false;      // this frame: 2D over 3D is written at depth 0
  bool m_psxr_hud_off = false;       // the game drew 3D after a HUD draw in one frame: marking off this session
  bool m_frame_hud_drawn = false;
  u32 m_frame_3d_after_hud = 0;
  u32 m_frame_last_3d_draw = 0;      // draw number after this frame's last depth-tested draw (0: none yet)
  u32 m_hud_from_draw = 0;           // 2D draws from this number on are HUD (the last 3D frame's last 3D + 1)
  u32 m_hud_bad_frames = 0;          // frames where 3D came after a HUD draw
  PSXRStereo::DrawTag m_last_draw_tag = {};

  // The right eye's display (UpdateDisplay), shown in the right half.
  GPUTexture* m_right_display_texture = nullptr;
  GPUTexture* m_right_display_depth = nullptr;
  s32 m_right_display_view[4] = {};
  GPUTexture* m_left_display_depth = nullptr;

  // PSXR layers (core/psxr_stereo.h): the id image (each VRAM pixel's LayerBuckets group / 255), its pipelines,
  // made the first time the layers are on, and the buckets.
  std::unique_ptr<GPUTexture> m_psxr_tag_texture;
  std::unique_ptr<GPUTexture> m_psxr_layer_scratch;
  u32 m_psxr_layer_area[2] = {}; // the size of the last picture in the layer image
  DimensionalArray<std::unique_ptr<GPUPipeline>, 2, 2, 2, NUM_TEXTURE_MODES> m_psxr_tag_pipelines{};
  std::unique_ptr<GPUPipeline> m_psxr_tag_fill_pipeline;
  std::unique_ptr<GPUPipeline> m_psxr_split_pipeline;
  std::unique_ptr<LayerBuckets::Buckets> m_psxr_buckets;
  bool m_psxr_layers_on = false;     // tagging this frame
  u32 m_psxr_layer_hold[8] = {};     // shown frames each layer is still sent for
  u32 m_psxr_layer_draws = 0;        // draws handed to the buckets this frame
  bool m_psxr_frame_in_back = false;  // this frame has drawn into a buffer that isn't shown
  bool m_psxr_frame_in_shown = false; // ... into the shown one
  bool m_psxr_frame_early = false;    // this frame began before the flip that ends the last one
  u32 m_psxr_vblanks_since_swap = 0; // a game that never flips: a frame a v-blank
  PSXRStereo::LayerStack m_psxr_layer_stats;

  // PSXR HUD Spacing (core/psxr_hud_spacing.h): Immersive only, and only away from 100 %.
  PSXRHudSpacing::Pieces m_hud_pieces;
  bool m_hud_spacing_on = false;
  float m_hud_scale[2] = {1.0f, 1.0f}; // this game frame's
  float m_hud_menu_weight = 1.0f;
  u32 m_hud_vblanks = 0; // since the game's last frame
  u32 m_hud_frames = 0;
  GSVector4i m_hud_pictures[2] = {GSVector4i::zero(), GSVector4i::zero()}; // the shown picture in VRAM, the one before
  bool m_hud_clip_on = false; // the batch draws in a window of the picture (text in a box), scaled like its pieces
  GSVector4i m_hud_clip = GSVector4i::zero();
  // A game that never clears its picture (Tekken 3) would keep the HUD where it was, wherever no 3D covers it: after a
  // change of the scale the old places get what is under or over them, once in each buffer. From the picture's top left,
  // native pixels.
  std::vector<GSVector4i> m_hud_drawn[2]; // where this frame's pieces went, and the last one's
  std::vector<GSVector4i> m_hud_loaded;   // and where a loaded state's picture has them, for the first two buffers
  u32 m_hud_loaded_buffers = 0;
  std::vector<GSVector4i> m_hud_wipe_rects;
  bool m_hud_wipe = false; // before the next draw into the picture
  u32 m_hud_wipe_frames = 0;

  // PSXR foveation (util/psxr_foveation.h): the VRAM pipelines are made for a pass with the shading rate attachment,
  // and the 3D batches have pipelines that take its rate:
  // [depth_test][transparency_mode][render_mode, not ShaderBlend][texture_mode][dithering][check_mask], not
  // interlaced.
  bool m_psxr_fov = false;
  float m_psxr_fov_kx = 0.0f; // VRAM target pixels a picture pixel
  DimensionalArray<std::unique_ptr<GPUPipeline>, 2, 2, NUM_TEXTURE_MODES, 4, 5, 2> m_psxr_fov_pipelines{}; // sizes last index first
  u32 m_psxr_fov_draws = 0;   // coarse draws this frame (log)
  u32 m_psxr_fov_frames = 0;
};
