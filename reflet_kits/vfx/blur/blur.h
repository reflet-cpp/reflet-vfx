#pragma once

/// @file blur.h
/// @brief Mobile-optimized Dual Kawase, Gaussian, and Box GPU blur post-effect.
/// @ingroup reflet_graphics_post_effects

#include <reflet_base/base/compiler_features.h>
#include <reflet_graphics/compositing/surface_filter.h>
#include <reflet_graphics/rendering/base/compute_policy.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/graph/downsample.h>
#include <reflet_graphics/rendering/graph/render_node_base.h>
#include <reflet_graphics/rendering/graph/temporal_pacer.h>
#include <reflet_graphics/rendering/graph/transient_pool.h>
#include <reflet_graphics/vector/shapes.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>
#include <algorithm>
#include <array>
#include <cstddef>
#if defined(REFLET_HAS_PHILOX) && REFLET_HAS_PHILOX
#include <random>
#endif

#ifndef REFLET_HAS_COMPUTE_BLUR
#define REFLET_HAS_COMPUTE_BLUR 0
#endif

#ifndef REFLET_HAS_PROGRESSIVE_BLUR
#define REFLET_HAS_PROGRESSIVE_BLUR 1
#endif

#ifndef REFLET_BLUR_FIXED_TYPE
#define REFLET_BLUR_FIXED_TYPE 0
#endif

#ifndef REFLET_HAS_VFX_GAUSSIAN_BLUR
#define REFLET_HAS_VFX_GAUSSIAN_BLUR 1
#endif

#ifndef REFLET_HAS_VFX_BOX_BLUR
#define REFLET_HAS_VFX_BOX_BLUR 1
#endif

#define REFLET_BLUR_HAS_KAWASE (REFLET_BLUR_FIXED_TYPE == 0 || REFLET_BLUR_FIXED_TYPE == 1 || REFLET_BLUR_FIXED_TYPE == 2)
#define REFLET_BLUR_HAS_GAUSSIAN \
  (REFLET_HAS_VFX_GAUSSIAN_BLUR && (REFLET_BLUR_FIXED_TYPE == 0 || REFLET_BLUR_FIXED_TYPE == 3))
#define REFLET_BLUR_HAS_BOX \
  (REFLET_HAS_VFX_BOX_BLUR && (REFLET_BLUR_FIXED_TYPE == 0 || REFLET_BLUR_FIXED_TYPE == 4))

namespace reflet {

  /// @ingroup reflet_graphics_post_effects
  /// @brief Blur algorithm selection for `Blur`.
  enum class BlurType : uint8_t {
    DualKawase = 0,  ///< Mobile-friendly multi-pass Dual Kawase downsample/upsample blur.
    Frosted,         ///< Frosted glass blur profile.
    Gaussian,        ///< Separable Gaussian blur pass.
    Box              ///< Fast box filter blur pass.
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Shader quality/performance tier for `Blur`.
  enum class BlurQuality : uint8_t {
    Auto = 0,  ///< Uses build-time `REFLET_BLUR_QUALITY` / `REFLET_SHADER_TIERS` default.
    Fast,      ///< 5-tap bilinear-paired kernels, max 2 Kawase passes, mobile-friendly.
    Balanced,  ///< 7-tap bilinear-paired kernels, adaptive 2-3 Kawase passes.
    Quality    ///< 9-tap bilinear-paired kernels with fast rational exp(-z) and up to 4 Kawase passes.
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Intermediate render target pixel format selection for `Blur`.
  enum class BlurFormat : uint8_t {
    Auto = 0,    ///< RGBA8 by default, or R5G6B5 when `opaque_backdrop` is true and supported.
    Rgba8,       ///< Standard 8-bit RGBA (`bgfx::TextureFormat::RGBA8`).
    Rgb565,      ///< Packed 16-bit opaque RGB (`bgfx::TextureFormat::R5G6B5`), falls back to RGBA8 if unsupported.
    R11G11B10F,  ///< Packed 32-bit float RGB (`bgfx::TextureFormat::RG11B10F`), falls back to RGBA8 if unsupported.
    Rgba16F      ///< 16-bit half-float HDR RGBA (`bgfx::TextureFormat::RGBA16F`), falls back to RGBA8 if unsupported.
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Shader/target arithmetic precision preference for `Blur`.
  enum class BlurPrecision : uint8_t {
    Auto = 0,  ///< Uses build-time `REFLET_BLUR_HALF_PRECISION_DEFAULT`.
    Half,      ///< Prefers 16-bit half-precision color math and packed targets when `Auto` format is used.
    Full       ///< Prefers full-precision targets (`RGBA8` under `BlurFormat::Auto`).
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Kit-level aliases mapping blur terminology onto generic core backdrop spatial types.
  using BlurGradientDirection = BackdropGradientDirection;
  using BlurStop = BackdropGradientStop;
  using BlurProgressiveConfig = BackdropSpatialSpec;

  /// @ingroup reflet_graphics_post_effects
  /// @brief Configuration options for `Blur` passes.
  struct BlurOptions {
#if REFLET_BLUR_FIXED_TYPE == 2
    BlurType type{BlurType::Frosted};  ///< Blur algorithm variant (fixed at compile time).
#elif REFLET_BLUR_FIXED_TYPE == 3
    BlurType type{BlurType::Gaussian};  ///< Blur algorithm variant (fixed at compile time).
#elif REFLET_BLUR_FIXED_TYPE == 4
    BlurType type{BlurType::Box};  ///< Blur algorithm variant (fixed at compile time).
#else
    BlurType type{BlurType::DualKawase};  ///< Blur algorithm variant.
#endif
    float radius{8.0f};                      ///< Blur radius in pixels.
    float sample_step{1.0f};                 ///< Multiplier for tap spacing. 1 uses the default kernel spacing.
    uint8_t downsample_levels{0};            ///< Extra 2× reductions before blur (0 to Downsampler::kMaxLevels).
    bool use_compute{false};                 ///< Opt-in compute shader blur path when supported.
    BlurQuality quality{BlurQuality::Auto};  ///< Shader quality/performance tier.
    BlurFormat format{BlurFormat::Auto};     ///< Intermediate target pixel format.
    bool opaque_backdrop{false};  ///< Hints that the backdrop has no alpha, enabling packed formats under Auto.
    BlurPrecision precision{BlurPrecision::Auto};  ///< Precision preference for Auto target format selection.
#ifdef REFLET_BLUR_UPDATE_INTERVAL_DEFAULT
    uint8_t update_interval_frames{static_cast<uint8_t>(
        std::clamp(REFLET_BLUR_UPDATE_INTERVAL_DEFAULT,
                   1,
                   16))};  ///< Temporal amortization interval (1 = every frame, N > 1 = every Nth frame).
#else
    uint8_t update_interval_frames{1};  ///< Temporal amortization interval (1 = every frame, N > 1 = every Nth frame).
#endif
    BlurProgressiveConfig progressive{};  ///< Optional Android 18-style progressive blur modulation.
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Mobile-optimized Dual Kawase and fallback GPU blur post-effect.
  class Blur : public PostEffect, public RenderNode {
   public:
    /// @brief Maximum supported blur pass depth.
    static constexpr int kMaxPasses = 4;
    /// @brief Default number of downsample/upsample pyramid passes.
    static constexpr int kPasses = 2;

    /// @brief Constructs a blur effect with the specified initial radius.
    explicit Blur(float radius = 8.0f) noexcept : options_{.radius = radius} {
    }
    /// @brief Destructor releasing GPU blur targets and uniforms.
    ~Blur() override {
      shutdown();
    }

    /// @brief Initializes blur uniforms, shader programs, and intermediate targets for `width` x `height`.
    bool initialize(uint16_t width, uint16_t height, const ShaderCache& cache) noexcept;
    /// @brief Prepares targets and shaders for the given dimensions and blur options.
    /// Call on setup or when dimensions or quality settings change.
    /// `texture_output` reserves the scratch needed by `processToTexture()`.
    bool prepare(uint16_t width,
                 uint16_t height,
                 const ShaderCache& cache,
                 BlurOptions options,
                 bool texture_output = false) noexcept;
    /// @brief Releases all owned GPU framebuffers, textures, and uniforms.
    void shutdown() noexcept;
    /// @brief Resizes intermediate blur targets if dimensions changed.
    bool resize(uint16_t width, uint16_t height) noexcept;
    /// @brief Releases intermediate blur framebuffers without initializing or compiling shaders.
    void releaseTargets() noexcept;
    /// @brief Hook invoked by LazySlot<Blur> on viewport resize.
    void onViewportResize(uint16_t, uint16_t) noexcept {
      releaseTargets();
    }
    /// @brief Samples an external source and returns the last intermediate texture.
    /// The returned scratch texture is overwritten during the next process() call.
    bgfx::TextureHandle process(bgfx::ViewId first_view,
                                bgfx::TextureHandle source,
                                uint16_t source_width,
                                uint16_t source_height,
                                bgfx::FrameBufferHandle target_fb = BGFX_INVALID_HANDLE,
                                const Bounds* roi = nullptr) noexcept;
    /// @brief Blurs `source` into an owned texture consumed in a later view before the next scratch write.
    /// A successful prepare() that changes the targets invalidates earlier handles.
    [[nodiscard]] bgfx::TextureHandle processToTexture(bgfx::ViewId first_view,
                                                       bgfx::TextureHandle source,
                                                       const Bounds* roi = nullptr) noexcept;
    /// @brief Returns the number of bgfx views consumed by `process()` or `processToTexture()`.
    [[nodiscard]] uint8_t passCount(bool texture_output = false) const noexcept;
    /// @brief Blits `texture` to `target_fb` (or the backbuffer) at `width` x `height`.
    void blit(bgfx::ViewId view,
              bgfx::TextureHandle texture,
              uint16_t width,
              uint16_t height,
              bgfx::FrameBufferHandle target_fb = BGFX_INVALID_HANDLE,
              const Bounds* roi = nullptr) noexcept;
    /// @brief Preprocesses `region` before submitting blur passes.
    int preprocess(Region* region, int submit_pass) override;
    /// @brief Returns extra pixel padding required around blurred subtrees to avoid clipping halos.
    [[nodiscard]] float padding() const noexcept override;
    /// @brief Applies the configured blur effect to `input_tex`, advancing `next_view`.
    bgfx::TextureHandle applyEffect(bgfx::ViewId& next_view,
                                    bgfx::TextureHandle input_tex,
                                    uint16_t w,
                                    uint16_t h,
                                    const ShaderCache& cache) noexcept override;

    [[nodiscard]] bgfx::TextureHandle evaluate(RenderNodeContext& ctx) noexcept override {
      const uint8_t views = passCount(true);
      const bgfx::TextureHandle out = processToTexture(ctx.next_view, ctx.input, ctx.roi);
      if (bgfx::isValid(out)) {
        ctx.next_view = static_cast<bgfx::ViewId>(ctx.next_view + views);
      }
      return out;
    }
    [[nodiscard]] uint8_t viewCount() const noexcept override {
      return passCount(true);
    }
    [[nodiscard]] const char* nodeName() const noexcept override {
      return "Blur";
    }

    /// @brief Sets the blur radius in pixels (clamped to >= 0).
    void setRadius(float radius) noexcept {
      options_.radius = std::max(0.0f, radius);
    }
    /// @brief Returns the current blur radius in pixels.
    [[nodiscard]] float radius() const noexcept {
      return options_.radius;
    }
    /// @brief Switches the active blur algorithm variant.
    void setType(BlurType type) noexcept;
    /// @brief Returns the active blur algorithm variant.
    [[nodiscard]] BlurType type() const noexcept {
      return options_.type;
    }
    /// @brief Sets extra 2x downsample reduction levels (0 to Downsampler::kMaxLevels) before blur.
    void setDownsampleLevels(uint8_t levels) noexcept {
      options_.downsample_levels = std::min<uint8_t>(levels, Downsampler::kMaxLevels);
    }
    /// @brief Returns the extra 2x downsample reduction levels before blur.
    [[nodiscard]] uint8_t downsampleLevels() const noexcept {
      return options_.downsample_levels;
    }
    /// @brief Sets the blur quality/performance tier.
    void setQuality(BlurQuality quality) noexcept {
      options_.quality = quality;
    }
    /// @brief Returns the blur quality/performance tier.
    [[nodiscard]] BlurQuality quality() const noexcept {
      return options_.quality;
    }
    /// @brief Sets the Android 18 progressive blur gradient configuration.
    void setProgressive(const BlurProgressiveConfig& config) noexcept {
      if (options_.progressive == config) {
        return;
      }
      options_.progressive = config;
      cached_output_ = BGFX_INVALID_HANDLE;
      pacer_.invalidate();
    }
    /// @brief Returns the active progressive blur configuration.
    [[nodiscard]] const BlurProgressiveConfig& progressive() const noexcept {
      return options_.progressive;
    }
    /// @brief Applies Android 18 progressive blur blending unblurred `source` with the blurred pyramid
    /// result into `target_fb` using zero-alloc feathered gradient strips (no uncompiled shader dependency).
    bool applyProgressive(bgfx::ViewId first_view,
                          bgfx::TextureHandle source,
                          uint16_t source_width,
                          uint16_t source_height,
                          const BlurProgressiveConfig& config,
                          bgfx::FrameBufferHandle target_fb = BGFX_INVALID_HANDLE,
                          const Bounds* roi = nullptr) noexcept;
    /// @brief Sets the precision preference for `Blur`.
    void setPrecision(BlurPrecision precision) noexcept;
    /// @brief Returns the configured precision preference for `Blur`.
    [[nodiscard]] BlurPrecision precision() const noexcept {
      return options_.precision;
    }
    /// @brief Sets the temporal amortization update interval in frames (clamped to >= 1).
    void setUpdateIntervalFrames(uint8_t frames) noexcept {
      const uint8_t clamped = std::max<uint8_t>(1, frames);
      if (options_.update_interval_frames == clamped) {
        return;
      }
      options_.update_interval_frames = clamped;
      cached_output_ = BGFX_INVALID_HANDLE;
      pacer_.setUpdateIntervalFrames(clamped);
      pacer_.reset();
    }
    /// @brief Returns the temporal amortization update interval in frames.
    [[nodiscard]] uint8_t updateIntervalFrames() const noexcept {
      return options_.update_interval_frames;
    }
    /// @brief Returns the build-time default temporal update interval in frames.
    [[nodiscard]] static constexpr uint8_t defaultUpdateInterval() noexcept {
#ifdef REFLET_BLUR_UPDATE_INTERVAL_DEFAULT
      return static_cast<uint8_t>(std::clamp(REFLET_BLUR_UPDATE_INTERVAL_DEFAULT, 1, 16));
#else
      return 1;
#endif
    }
    /// @brief Resolves `BlurPrecision::Auto` to `Half` or `Full` using build-time configuration.
    [[nodiscard]] static constexpr BlurPrecision resolvePrecision(BlurPrecision precision) noexcept {
      if (precision != BlurPrecision::Auto) {
        return precision;
      }
#if defined(REFLET_BLUR_HALF_PRECISION_DEFAULT) && (REFLET_BLUR_HALF_PRECISION_DEFAULT == 1)
      return BlurPrecision::Half;
#else
      return BlurPrecision::Full;
#endif
    }
    /// @brief Returns the configured number of bgfx views for `applyEffect()` / `applyToTarget()`.
    [[nodiscard]] uint8_t effectPassCount() const noexcept override {
      return passCount(texture_output_);
    }

    /// @brief Generates a deterministic temporal dither seed in `[0, 1)` using C++26 `std::philox4x32`
    /// when `REFLET_HAS_PHILOX` is enabled (with a portable SplitMix32 fallback on C++20/23).
    [[nodiscard]] static float nextDitherSeed(uint32_t frame_index) noexcept {
#if defined(REFLET_HAS_PHILOX) && REFLET_HAS_PHILOX
      std::philox4x32 eng(frame_index ^ 0x9E3779B9u);
      const uint32_t r = eng();
#else
      uint32_t z = frame_index + 0x9E3779B9u;
      z = (z ^ (z >> 16u)) * 0x85EBCA6Bu;
      z = (z ^ (z >> 13u)) * 0xC2B2AE35u;
      const uint32_t r = z ^ (z >> 16u);
#endif
      return static_cast<float>(r & 0x00FFFFFFu) * (1.0f / 16777216.0f);
    }

    /// @brief Compile-time validated pass-count helper utilizing C++26 `std::cw` when available.
    template <uint8_t N>
    [[nodiscard]] static constexpr uint8_t constantPassCount() noexcept {
#if defined(REFLET_HAS_CONSTANT_WRAPPER) && REFLET_HAS_CONSTANT_WRAPPER
      return static_cast<uint8_t>(std::cw<N>.value);
#else
      return N;
#endif
    }

    /// @brief Applies blur from `input_tex` into `target_fb`, optionally clipped by `roi`.
    bool applyToTarget(bgfx::ViewId first_view,
                       bgfx::TextureHandle input_tex,
                       uint16_t w,
                       uint16_t h,
                       bgfx::FrameBufferHandle target_fb,
                       const Bounds* roi,
                       const PostEffectParams& params,
                       const ShaderCache& cache) noexcept override {
      return applyToTarget(first_view, input_tex, w, h, w, h, target_fb, roi, params, cache);
    }

    /// @brief Applies blur from a possibly scaled `input_tex` (`src_w` x `src_h`) into `target_fb` (`w` x `h`).
    bool applyToTarget(bgfx::ViewId first_view,
                       bgfx::TextureHandle input_tex,
                       uint16_t w,
                       uint16_t h,
                       uint16_t src_w,
                       uint16_t src_h,
                       bgfx::FrameBufferHandle target_fb,
                       const Bounds* roi,
                       const PostEffectParams& params,
                       const ShaderCache& cache) noexcept override {
      const uint16_t eff_src_w = src_w > 0 ? src_w : w;
      const uint16_t eff_src_h = src_h > 0 ? src_h : h;
      auto opts = options_;
      opts.radius = params.p[0];
      if (eff_src_w != w || eff_src_h != h) {
        // Source is already pre-scaled; skip extra downsample levels whose guard requires source == target.
        opts.downsample_levels = 0;
      }
      if (params.user_data != nullptr && params.p[2] > 0.5f) {
        const auto* cfg = static_cast<const BlurProgressiveConfig*>(params.user_data);
        opts.progressive = *cfg;
        active_frame_seq_ = cfg->frame_seq;
      } else {
        active_frame_seq_ = 0u;
      }
      if (!prepare(w, h, cache, opts, false)) {
        active_frame_seq_ = 0u;
        return false;
      }
      process(first_view, input_tex, eff_src_w, eff_src_h, target_fb, roi);
      active_frame_seq_ = 0u;
      return true;
    }

    /// @brief Returns true if GPU targets and programs have been initialized.
    [[nodiscard]] bool isInitialized() const noexcept {
      return initialized_;
    }
    /// @brief Returns true if the compute shader blur path is currently active.
    [[nodiscard]] bool isComputeActive() const noexcept {
#if REFLET_HAS_COMPUTE_BLUR
      return use_compute_active_;
#else
      return false;
#endif
    }
    /// @brief Returns the number of bgfx views actually consumed by the most recent `process()` / `processToTexture()`.
    [[nodiscard]] uint8_t lastViewsConsumed() const noexcept {
      return last_views_consumed_;
    }
    /// @brief Returns true if calling `applyToTarget()` with `source`, `src_w`, `src_h`, and `params` will hit the
    /// cached pyramid.
    [[nodiscard]] bool willHitPyramidCache(bgfx::TextureHandle source,
                                           uint16_t src_w,
                                           uint16_t src_h,
                                           const PostEffectParams& params,
                                           const Bounds* roi = nullptr) const noexcept;
    /// @brief Sets an optional transient target pool for non-separable DualKawase/Frosted passes.
    /// When null, `Blur` uses its own internal render targets.
    void setTransientPool(TransientTargetPoolBase* pool) noexcept;
    /// @brief Returns the currently attached transient target pool, if any.
    [[nodiscard]] TransientTargetPoolBase* transientPool() const noexcept {
      return transient_pool_;
    }

    /// @brief Returns the configured blur target width in pixels.
    [[nodiscard]] uint16_t width() const noexcept {
      return width_;
    }
    /// @brief Returns the configured blur target height in pixels.
    [[nodiscard]] uint16_t height() const noexcept {
      return height_;
    }
    /// @brief Returns the resolved intermediate target pixel format.
    [[nodiscard]] bgfx::TextureFormat::Enum targetFormat() const noexcept {
      return target_format_;
    }
    /// @brief Returns the standalone temporal pacer controlling update cadence.
    [[nodiscard]] TemporalPacer& temporalPacer() noexcept {
      return pacer_;
    }
    /// @brief Returns the standalone temporal pacer controlling update cadence.
    [[nodiscard]] const TemporalPacer& temporalPacer() const noexcept {
      return pacer_;
    }
    /// @brief Invalidates the cached temporal output so the next `process()` re-runs GPU blur.
    void invalidateTemporalCache() noexcept {
      cached_output_ = BGFX_INVALID_HANDLE;
      pacer_.invalidate();
    }

   private:
    struct PassTarget {
      RenderTarget surface;
      bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
    };
    void renderPass(bgfx::ViewId view,
                    bgfx::FrameBufferHandle framebuffer,
                    uint16_t width,
                    uint16_t height,
                    bgfx::TextureHandle source,
                    bgfx::ProgramHandle program,
                    bgfx::UniformHandle sampler,
                    float step_x,
                    float step_y,
                    float scale,
                    float extra_w = 0.0f,
                    const Bounds* roi = nullptr,
                    bool blend_src_over = false) noexcept;
    void renderComputePass(bgfx::ViewId view,
                           uint16_t dst_width,
                           uint16_t dst_height,
                           bgfx::TextureHandle source,
                           bgfx::TextureHandle dst_texture,
                           bgfx::ProgramHandle program,
                           float step_x,
                           float step_y,
                           float scale,
                           const Bounds* roi = nullptr) noexcept;
    void renderComputeSeparablePass(bgfx::ViewId view,
                                    uint16_t dst_width,
                                    uint16_t dst_height,
                                    bgfx::TextureHandle source,
                                    bgfx::TextureHandle dst_texture,
                                    bgfx::ProgramHandle program,
                                    float stride_x,
                                    float stride_y,
                                    bool vertical,
                                    float step_px,
                                    float inv_2s2,
                                    const Bounds* roi = nullptr) noexcept;
    void renderProgressiveBands(bgfx::ViewId view,
                                bgfx::FrameBufferHandle framebuffer,
                                uint16_t width,
                                uint16_t height,
                                bgfx::TextureHandle sharp_source,
                                bgfx::TextureHandle blurred_source,
                                const BlurProgressiveConfig& config,
                                const Bounds* roi) noexcept;
    void renderProgressivePass(bgfx::ViewId view,
                               bgfx::FrameBufferHandle framebuffer,
                               uint16_t width,
                               uint16_t height,
                               bgfx::TextureHandle sharp_source,
                               bgfx::TextureHandle near_source,
                               bgfx::TextureHandle far_source,
                               const BlurProgressiveConfig& config,
                               const Bounds* roi) noexcept;
    [[nodiscard]] bool hasProgressivePipeline() const noexcept;
    [[nodiscard]] bool canHitPyramidCache(bgfx::TextureHandle source,
                                          uint16_t src_w,
                                          uint16_t src_h,
                                          uint64_t frame_seq,
                                          float radius,
                                          const BlurProgressiveConfig& progressive,
                                          bool texture_output,
                                          const Bounds* roi = nullptr) const noexcept;
    void invalidatePyramidCache() noexcept;
    void releaseCachedPyramidSlots() noexcept;
    void releaseLeasedOutputSlot() noexcept;
    bool createTargets(uint16_t width,
                       uint16_t height,
                       const ShaderCache& cache,
                       BlurOptions options,
                       bool texture_output) noexcept;
    bool ensureProgramsForOptions(BlurOptions options) noexcept;
    void destroyTargets() noexcept;
    bgfx::TextureHandle record(bgfx::ViewId first_view,
                               bgfx::TextureHandle source,
                               uint16_t source_width,
                               uint16_t source_height,
                               bgfx::FrameBufferHandle target_fb,
                               bool texture_output,
                               const Bounds* roi = nullptr) noexcept;

    PassTarget targets_[kMaxPasses]{};
    int active_passes_{kPasses};
    Downsampler downsample_;
    const ShaderCache* cache_{nullptr};
#if REFLET_BLUR_HAS_KAWASE
    bgfx::ProgramHandle down_program_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle up_program_ = BGFX_INVALID_HANDLE;
#endif
    bgfx::ProgramHandle blit_program_ = BGFX_INVALID_HANDLE;
#if REFLET_BLUR_HAS_GAUSSIAN
    bgfx::ProgramHandle gaussian_program_ = BGFX_INVALID_HANDLE;
#endif
#if REFLET_BLUR_HAS_BOX
    bgfx::ProgramHandle box_program_ = BGFX_INVALID_HANDLE;
#endif
#if REFLET_HAS_PROGRESSIVE_BLUR
    bgfx::ProgramHandle progressive_program_ = BGFX_INVALID_HANDLE;
#endif
#if REFLET_HAS_COMPUTE_BLUR
#if REFLET_BLUR_HAS_KAWASE
    bgfx::ProgramHandle compute_down_program_ = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle compute_up_program_ = BGFX_INVALID_HANDLE;
#endif
#if REFLET_BLUR_HAS_GAUSSIAN
    bgfx::ProgramHandle compute_gaussian_program_ = BGFX_INVALID_HANDLE;
#endif
#if REFLET_BLUR_HAS_BOX
    bgfx::ProgramHandle compute_box_program_ = BGFX_INVALID_HANDLE;
#endif
#endif
    DeviceResourceGuard device_guard_{};
    kit::vfx::VfxCacheLease cache_lease_{};
    uint64_t device_generation_{0u};
#if REFLET_HAS_PROGRESSIVE_BLUR
    PassTarget half_target_{};
    PassTarget cached_far_target_{};
#endif
    TransientTargetPoolBase* transient_pool_{nullptr};
    TransientTargetPoolBase* cached_pool_{nullptr};
    TransientTargetPoolBase* leased_output_pool_{nullptr};
    uint8_t cached_near_slot_{TransientTargetPoolBase::kInvalidSlot};
    uint8_t cached_far_slot_{TransientTargetPoolBase::kInvalidSlot};
    uint8_t leased_output_slot_{TransientTargetPoolBase::kInvalidSlot};
    uint64_t cached_near_lease_{0u};
    uint64_t cached_far_lease_{0u};
    uint64_t leased_output_lease_{0u};
    Bounds cached_pyramid_roi_{};
    bgfx::TextureHandle leased_output_tex_ = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle cached_source_ = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle cached_near_tex_ = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle cached_far_tex_ = BGFX_INVALID_HANDLE;
    uint64_t cached_frame_seq_{0u};
    uint64_t active_frame_seq_{0u};
    uint16_t cached_src_w_{0u};
    uint16_t cached_src_h_{0u};
    int32_t cached_quantized_radius_{-1};
    BlurType cached_type_{BlurType::DualKawase};
    float cached_sample_step_{1.0f};
    uint8_t cached_downsample_levels_{0u};
    bool cached_use_compute_{false};
#if REFLET_HAS_PROGRESSIVE_BLUR
    bool cached_is_progressive_{false};
#endif
    bool cached_has_pyramid_{false};
    bool using_pool_{false};
    float active_crossfade_{1.0f};
    uint64_t target_flags_{0};
    bgfx::TextureFormat::Enum target_format_{bgfx::TextureFormat::RGBA8};
    TemporalPacer pacer_{defaultUpdateInterval()};
    bgfx::TextureHandle cached_output_ = BGFX_INVALID_HANDLE;
    uint16_t width_{0};
    uint16_t height_{0};
    BlurOptions options_{};
    uint8_t last_views_consumed_{0u};
    bool texture_output_{false};
#if REFLET_HAS_COMPUTE_BLUR
#if REFLET_BLUR_HAS_KAWASE
    bool compute_kawase_supported_{false};
#endif
#if REFLET_BLUR_HAS_GAUSSIAN
    bool compute_gaussian_supported_{false};
#endif
#if REFLET_BLUR_HAS_BOX
    bool compute_box_supported_{false};
#endif
    bool use_compute_active_{false};
#endif
    bool initialized_{false};
  };
}  // namespace reflet
