#pragma once

/// @file vfx_shader_cache.h
/// @brief Shared device-scoped shader/uniform cache and FullscreenPass helper for Reflet::Kit::Vfx.

#include <vfx_kit_shaders.h>

#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/resources/fullscreen_quad.h>
#include <reflet_graphics/rendering/resources/shader.h>
#include <reflet_graphics/rendering/resources/shader_program.h>
#include <reflet_graphics/vector/shapes.h>

#include <bgfx/bgfx.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace reflet::kit::vfx {

  /// @brief Shared sampler flags for clamped fullscreen post-effect lookups.
  inline constexpr uint32_t kVfxSamplerFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;

  /// @brief Shared render-target creation flags for VFX post-effect intermediates.
  inline constexpr uint64_t kVfxRtFlags = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;

  /// @brief Uniform array element budget for morph material buffers (matches `MorphMaterial::kMaxElements`).
  inline constexpr uint16_t kVfxMaxMorphElements = 8u;

  /// @brief Shared fullscreen quad vertex shader base name inside `reflet::kit::vfx_shaders`.
  inline constexpr std::string_view kVfxQuadVertexShader = "vs_vfx_quad";

  /// @brief Identifiers for precompiled fragment programs owned by `VfxShaderCache`.
  enum class VfxProgramId : uint8_t {
    kFrameInterp = 0,
    kMotionFlow,
    kUpsampleTent,
    kLuminanceInit,
    kExposureAdapt,
    kToneMap,
    kCasSharpen,
    kMaterialGlass,
    kMorphMaterial,
    kDualKawaseDown,
    kDualKawaseUp,
    kBlurGaussian,
    kBlurBox,
    kBlurProgressive,
    kCount
  };

  /// @brief Identifiers for precompiled compute programs owned by `VfxShaderCache`.
  enum class VfxComputeProgramId : uint8_t { kKawaseDown = 0, kKawaseUp, kBlurGaussian, kBlurBox, kCount };

  /// @brief Identifiers for shared uniforms/samplers owned by `VfxShaderCache`.
  enum class VfxUniformId : uint8_t {
    kSrcTex = 0,
    kBlitTex,
    kDetailTex,
    kExposureTex,
    kPrevExpTex,
    kPrevTex,
    kCurrTex,
    kFlowTex,
    kBackdropTex,
    kMorphBackdrop,
    kSharpTex,
    kBlurNearTex,
    kBlurFarTex,
    kBlurOffset,
    kBlurSigma,
    kComputeDstSize,
    kBlurRoi,
    kProgRect,
    kProgRadii,
    kProgStops0,
    kProgStops1,
    kProgParams,
    kProgStyle,
    kCasParams,
    kTonemapParams,
    kExposureParams,
    kExposureAdapt,
    kUpsampleParams,
    kBlitParams,
    kFlowParams,
    kInterpParams,
    kGlassParams,
    kGlassTint,
    kGlassRect,
    kGlassRadii,
    kScreenSize,
    kMorphRects,
    kMorphRadii,
    kMorphTints,
    kMorphViewport,
    kMorphParams,
    kMorphBackdropUv,
    kCount
  };

  /// @brief Returns the embedded fragment shader base name for `id`.
  [[nodiscard]] constexpr std::string_view vfxFragmentShaderName(VfxProgramId id) noexcept {
    switch (id) {
      case VfxProgramId::kFrameInterp:
        return "fs_frame_interp";
      case VfxProgramId::kMotionFlow:
        return "fs_motion_flow";
      case VfxProgramId::kUpsampleTent:
        return "fs_upsample_tent";
      case VfxProgramId::kLuminanceInit:
        return "fs_luminance_init";
      case VfxProgramId::kExposureAdapt:
        return "fs_exposure_adapt";
      case VfxProgramId::kToneMap:
        return "fs_tone_map";
      case VfxProgramId::kCasSharpen:
        return "fs_cas_sharpen";
      case VfxProgramId::kMaterialGlass:
        return "fs_material_glass";
      case VfxProgramId::kMorphMaterial:
        return "fs_morph_material";
      case VfxProgramId::kDualKawaseDown:
        return "fs_kawase_down";
      case VfxProgramId::kDualKawaseUp:
        return "fs_kawase_up";
      case VfxProgramId::kBlurGaussian:
        return "fs_blur_gaussian";
      case VfxProgramId::kBlurBox:
        return "fs_blur_box";
      case VfxProgramId::kBlurProgressive:
        return "fs_blur_progressive";
      case VfxProgramId::kCount:
        return {};
    }
    return {};
  }

  /// @brief Returns the embedded compute shader base name for `id`.
  [[nodiscard]] constexpr std::string_view vfxComputeShaderName(VfxComputeProgramId id) noexcept {
    switch (id) {
      case VfxComputeProgramId::kKawaseDown:
        return "cs_kawase_down";
      case VfxComputeProgramId::kKawaseUp:
        return "cs_kawase_up";
      case VfxComputeProgramId::kBlurGaussian:
        return "cs_blur_gaussian";
      case VfxComputeProgramId::kBlurBox:
        return "cs_blur_box";
      case VfxComputeProgramId::kCount:
        return {};
    }
    return {};
  }

  /// @brief Descriptor for a shared VFX uniform handle.
  struct VfxUniformDesc {
    const char* name;
    bgfx::UniformType::Enum type;
    uint16_t count;
  };

  /// @brief Returns the metadata descriptor for `id`.
  [[nodiscard]] constexpr VfxUniformDesc vfxUniformDesc(VfxUniformId id) noexcept {
    switch (id) {
      case VfxUniformId::kSrcTex:
        return {"s_src_tex", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kBlitTex:
        return {"s_texture", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kDetailTex:
        return {"s_detail_tex", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kExposureTex:
        return {"s_exposure_tex", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kPrevExpTex:
        return {"s_prev_exp_tex", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kPrevTex:
        return {"s_prev_tex", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kCurrTex:
        return {"s_curr_tex", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kFlowTex:
        return {"s_flow_tex", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kBackdropTex:
        return {"s_backdrop_tex", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kMorphBackdrop:
        return {"s_morph_backdrop", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kSharpTex:
        return {"s_sharp", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kBlurNearTex:
        return {"s_blur_near", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kBlurFarTex:
        return {"s_blur_far", bgfx::UniformType::Sampler, 1u};
      case VfxUniformId::kBlurOffset:
        return {"u_blur_offset", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kBlurSigma:
        return {"u_blur_sigma", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kComputeDstSize:
        return {"u_compute_dst_size", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kBlurRoi:
        return {"u_blur_roi", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kProgRect:
        return {"u_prog_rect", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kProgRadii:
        return {"u_prog_radii", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kProgStops0:
        return {"u_prog_stops0", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kProgStops1:
        return {"u_prog_stops1", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kProgParams:
        return {"u_prog_params", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kProgStyle:
        return {"u_prog_style", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kCasParams:
        return {"u_cas_params", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kTonemapParams:
        return {"u_tonemap_params", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kExposureParams:
        return {"u_exposure_params", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kExposureAdapt:
        return {"u_exposure_adapt", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kUpsampleParams:
        return {"u_upsample_params", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kBlitParams:
        return {"u_blit_params", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kFlowParams:
        return {"u_flow_params", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kInterpParams:
        return {"u_interp_params", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kGlassParams:
        return {"u_glass_params", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kGlassTint:
        return {"u_glass_tint", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kGlassRect:
        return {"u_glass_rect", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kGlassRadii:
        return {"u_glass_radii", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kScreenSize:
        return {"u_screen_size", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kMorphRects:
        return {"u_morph_rects", bgfx::UniformType::Vec4, kVfxMaxMorphElements};
      case VfxUniformId::kMorphRadii:
        return {"u_morph_radii", bgfx::UniformType::Vec4, kVfxMaxMorphElements};
      case VfxUniformId::kMorphTints:
        return {"u_morph_tints", bgfx::UniformType::Vec4, kVfxMaxMorphElements};
      case VfxUniformId::kMorphViewport:
        return {"u_morph_viewport", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kMorphParams:
        return {"u_morph_params", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kMorphBackdropUv:
        return {"u_morph_backdrop_uv", bgfx::UniformType::Vec4, 1u};
      case VfxUniformId::kCount:
        return {nullptr, bgfx::UniformType::Count, 0u};
    }
    return {nullptr, bgfx::UniformType::Count, 0u};
  }

  /// @brief Shared device-scoped cache owning VFX shader programs, uniforms, fullscreen quad, and fallback texture.
  /// Automatically released via `DeviceResourceGuard` before `bgfx::shutdown()`.
  class VfxShaderCache {
   public:
    static constexpr std::size_t kProgramCount = static_cast<std::size_t>(VfxProgramId::kCount);
    static constexpr std::size_t kComputeProgramCount = static_cast<std::size_t>(VfxComputeProgramId::kCount);
    static constexpr std::size_t kUniformCount = static_cast<std::size_t>(VfxUniformId::kCount);

    /// @brief Returns the process-wide device-scoped VFX shader cache singleton.
    [[nodiscard]] static VfxShaderCache& instance() noexcept;

    VfxShaderCache(const VfxShaderCache&) = delete;
    VfxShaderCache& operator=(const VfxShaderCache&) = delete;
    VfxShaderCache(VfxShaderCache&&) = delete;
    VfxShaderCache& operator=(VfxShaderCache&&) = delete;

    /// @brief Lazily builds and returns the fragment shader program for `id`.
    [[nodiscard]] bgfx::ProgramHandle ensureProgram(VfxProgramId id) noexcept;

    /// @brief Compile-time specialized overload of `ensureProgram()`.
    template <VfxProgramId Id>
    [[nodiscard]] bgfx::ProgramHandle ensureProgram() noexcept {
      static_assert(Id != VfxProgramId::kCount, "Invalid VfxProgramId");
      return ensureProgram(Id);
    }

    /// @brief Lazily builds and returns the compute shader program for `id`.
    [[nodiscard]] bgfx::ProgramHandle ensureComputeProgram(VfxComputeProgramId id) noexcept;

    /// @brief Lazily creates and returns the shared uniform handle for `id`.
    [[nodiscard]] bgfx::UniformHandle ensureUniform(VfxUniformId id) noexcept;

    /// @brief Lazily creates and returns the shared fullscreen quad oriented for `caps->originBottomLeft`.
    [[nodiscard]] bool ensureQuad() noexcept;

    /// @brief Binds the shared fullscreen quad vertex/index buffers if valid.
    [[nodiscard]] bool bindQuad() noexcept;

    /// @brief Lazily creates and returns a 1x1 white RGBA8 fallback texture for unused sampler slots.
    [[nodiscard]] bgfx::TextureHandle ensureFallbackWhiteTexture() noexcept;

    /// @brief Increments the active node lease count for raw-bgfx lifetime tracking.
    void acquireLease() noexcept;

    /// @brief Decrements the active node lease count; releases cached GPU resources cleanly when it reaches zero.
    void releaseLease() noexcept;

    /// @brief Returns the device generation for which cached handles were allocated.
    [[nodiscard]] uint64_t deviceGeneration() const noexcept {
      return device_generation_;
    }

    /// @brief Releases all cached GPU resources.
    /// When `destroy_gpu` is false (or the stored device generation is no longer current), handles are
    /// simply cleared without calling `bgfx::destroy()`, preventing crashes after `bgfx::shutdown()`.
    void shutdown(bool destroy_gpu = true) noexcept;

    /// @brief Returns true if the process-wide cache singleton has already been destroyed during exit.
    [[nodiscard]] static bool isDestroyed() noexcept;

   private:
    VfxShaderCache() noexcept;
    ~VfxShaderCache() noexcept;

    void onDeviceShutdown() noexcept;
    void syncDeviceGeneration() noexcept;

    std::array<bgfx::ProgramHandle, kProgramCount> programs_{};
    std::array<bgfx::ProgramHandle, kComputeProgramCount> compute_programs_{};
    std::array<bgfx::UniformHandle, kUniformCount> uniforms_{};
    bgfx::VertexBufferHandle quad_vb_ = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle quad_ib_ = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle fallback_white_ = BGFX_INVALID_HANDLE;
    DeviceResourceGuard device_guard_{};
    uint64_t device_generation_{0u};
    uint32_t lease_count_{0u};
    bool origin_bottom_left_{false};
    bool initialized_{false};
  };

  /// @brief Zero-allocation movable RAII lease keeping `VfxShaderCache` warm while VFX nodes exist,
  /// and destroying cached handles before raw `bgfx::shutdown()` when the last node shuts down.
  class VfxCacheLease {
   public:
    constexpr VfxCacheLease() noexcept = default;
    ~VfxCacheLease() noexcept {
      release();
    }
    VfxCacheLease(const VfxCacheLease&) = delete;
    VfxCacheLease& operator=(const VfxCacheLease&) = delete;
    VfxCacheLease(VfxCacheLease&& other) noexcept : active_(other.active_) {
      other.active_ = false;
    }
    VfxCacheLease& operator=(VfxCacheLease&& other) noexcept {
      if (this != &other) {
        release();
        active_ = other.active_;
        other.active_ = false;
      }
      return *this;
    }

    void acquire() noexcept {
      if (!active_ && !VfxShaderCache::isDestroyed()) {
        VfxShaderCache::instance().acquireLease();
        active_ = true;
      }
    }

    void release() noexcept {
      if (active_) {
        active_ = false;
        if (!VfxShaderCache::isDestroyed()) {
          VfxShaderCache::instance().releaseLease();
        }
      }
    }

    [[nodiscard]] bool isActive() const noexcept {
      return active_;
    }

   private:
    bool active_{false};
  };

  /// @brief Resolves a requested render target format with automatic fallback when unsupported.
  [[nodiscard]] bgfx::TextureFormat::Enum resolveVfxTargetFormat(
      bgfx::TextureFormat::Enum requested,
      uint64_t flags = kVfxRtFlags,
      bgfx::TextureFormat::Enum fallback = bgfx::TextureFormat::RGBA8) noexcept;

  /// @brief Computes clamped integer scissor bounds for `roi` within `width x height`.
  [[nodiscard]] bool computeVfxRoiScissor(const Bounds& roi,
                                          uint16_t width,
                                          uint16_t height,
                                          uint16_t& out_x,
                                          uint16_t& out_y,
                                          uint16_t& out_w,
                                          uint16_t& out_h) noexcept;

  /// @brief Applies `roi` as the view scissor (or clears the view scissor when `roi == nullptr`).
  /// Returns false when `roi` is empty/invalid and the caller should skip submission.
  [[nodiscard]] bool applyVfxRoiScissor(bgfx::ViewId view, const Bounds* roi, uint16_t width, uint16_t height) noexcept;

  /// @brief Shared zero-allocation fullscreen pass submission helper used across VFX nodes.
  struct FullscreenPass {
    /// @brief Configures view framebuffer, rect, clear, and sequential mode.
    static void setupView(bgfx::ViewId view,
                          bgfx::FrameBufferHandle target_fb,
                          uint16_t width,
                          uint16_t height,
                          uint16_t clear_flags = BGFX_CLEAR_COLOR,
                          uint32_t clear_rgba = 0x00000000u) noexcept;

    /// @brief Configures view scissor from `roi`, framebuffer, rect, clear, and sequential mode.
    /// Returns false if `roi` is non-null and invalid/empty.
    static bool setupViewWithRoi(bgfx::ViewId view,
                                 bgfx::FrameBufferHandle target_fb,
                                 uint16_t width,
                                 uint16_t height,
                                 const Bounds* roi,
                                 uint16_t clear_if_full = BGFX_CLEAR_COLOR,
                                 uint32_t clear_rgba = 0x00000000u) noexcept;

    /// @brief Sets a shared Vec4 uniform value.
    static void setVec4(VfxUniformId id, float x, float y = 0.0f, float z = 0.0f, float w = 0.0f) noexcept;

    /// @brief Sets a shared Vec4 uniform array value.
    static void setVec4Array(VfxUniformId id, const void* data, uint16_t count) noexcept;

    /// @brief Binds `tex` to `stage` via the shared sampler uniform `sampler_id`.
    static void setTexture(uint8_t stage,
                           VfxUniformId sampler_id,
                           bgfx::TextureHandle tex,
                           uint32_t flags = kVfxSamplerFlags) noexcept;

    /// @brief Binds the shared fullscreen quad and submits `program_id`.
    static bool submit(bgfx::ViewId view,
                       VfxProgramId program_id,
                       uint64_t state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A) noexcept;

    /// @brief Binds the shared fullscreen quad and submits an external `bgfx::ProgramHandle`.
    static bool submitProgram(bgfx::ViewId view,
                              bgfx::ProgramHandle program,
                              uint64_t state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A) noexcept;
  };

}  // namespace reflet::kit::vfx
