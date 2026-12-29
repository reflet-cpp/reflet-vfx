#pragma once

/// @file blur.h
/// @brief Mobile-optimized Dual Kawase, Gaussian, and Box GPU blur post-effect.
/// @ingroup reflet_graphics_post_effects
///
/// For standalone spatially varying progressive blur ramps, see `progressive_blur.h`
/// (`ProgressiveBlur`). Ordinary alpha crossfades, fade scrims, and animated opacity without GPU
/// blur sampling belong in `reflet-standard` (`AlphaCrossfade`, `AlphaFadeOverlay`,
/// `AnimatedOpacity`).

#include <reflet_base/base/build_config.h>
#include <reflet_base/base/compiler_features.h>
#include <reflet_graphics/compositing/backdrop_write_log.h>
#include <reflet_graphics/compositing/surface_filter.h>
#include <reflet_graphics/rendering/base/compute_policy.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/gpu/pipeline.h>
#include <reflet_graphics/rendering/graph/downsample.h>
#include <reflet_graphics/rendering/graph/render_node_base.h>
#include <reflet_graphics/rendering/graph/temporal_pacer.h>
#include <reflet_graphics/rendering/graph/transient_pool.h>
#include <reflet_graphics/vector/shapes.h>
#include <reflet_kits/vfx/blur/blur_plan.h>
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

#ifndef REFLET_HAS_PIXEL_CACHE
#define REFLET_HAS_PIXEL_CACHE 1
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

#ifndef REFLET_HAS_PIXEL_CACHE
#define REFLET_HAS_PIXEL_CACHE 1
#endif

#define REFLET_BLUR_HAS_KAWASE \
  (REFLET_BLUR_FIXED_TYPE == 0 || REFLET_BLUR_FIXED_TYPE == 1 || REFLET_BLUR_FIXED_TYPE == 2)
#define REFLET_BLUR_HAS_GAUSSIAN \
  (REFLET_HAS_VFX_GAUSSIAN_BLUR && (REFLET_BLUR_FIXED_TYPE == 0 || REFLET_BLUR_FIXED_TYPE == 3))
#define REFLET_BLUR_HAS_BOX (REFLET_HAS_VFX_BOX_BLUR && (REFLET_BLUR_FIXED_TYPE == 0 || REFLET_BLUR_FIXED_TYPE == 4))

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
    bool fuse_pre_downsample{false};         ///< Opt-in fused 1-level pre-downsample in separable H pass (D09/Z04).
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
  /// @brief Per-panel instance record for `Blur::renderUniformNoSharpBatch()` (D04).
  struct BlurCompositeInstance {
    Bounds rect_px{};
    CornerRadii radii_px{0.0f};
    float vibrancy{1.08f};
    float brightness{1.0f};
    float dither{1.0f};
    float crossfade{1.0f};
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
      const bgfx::TextureHandle out = processToTexture(ctx.next_view, ctx.input, ctx.roi);
      if (bgfx::isValid(out)) {
        ctx.next_view = static_cast<bgfx::ViewId>(ctx.next_view + last_views_consumed_);
      }
      return out;
    }
    [[nodiscard]] uint8_t viewCount() const noexcept override {
      return passCount(true);
    }
    [[nodiscard]] uint8_t leasedPoolSlot() const noexcept override {
      return leased_output_slot_;
    }
    [[nodiscard]] uint64_t leasedPoolLease() const noexcept override {
      return leased_output_lease_;
    }
    [[nodiscard]] const char* nodeName() const noexcept override {
      return "Blur";
    }

    /// @brief Sets the blur radius in pixels (clamped to >= 0).
    void setRadius(float radius) noexcept;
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
    void setDownsampleLevels(uint8_t levels) noexcept;
    /// @brief Returns the extra 2x downsample reduction levels before blur.
    [[nodiscard]] uint8_t downsampleLevels() const noexcept {
      return options_.downsample_levels;
    }
    /// @brief Sets the blur quality/performance tier.
    void setQuality(BlurQuality quality) noexcept;
    /// @brief Returns the blur quality/performance tier.
    [[nodiscard]] BlurQuality quality() const noexcept {
      return options_.quality;
    }
    /// @brief Sets the Android 18 progressive blur gradient configuration.
    void setProgressive(const BlurProgressiveConfig& config) noexcept;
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

    /// @brief Returns the monotonic node revision so `CachedSurface` tracks parameter changes (B08).
    [[nodiscard]] uint64_t filterRevision() const noexcept override {
      return RenderNode::revision();
    }

    /// @brief Returns true when uniform far-only no-sharp final composition is algebraically exact (D07/Z05/Z06).
    [[nodiscard]] static constexpr bool canUseUniformNoSharp(const BlurOptions& opts,
                                                             float crossfade,
                                                             bool opaque_dest) noexcept {
      return opts.progressive.uniform_mode &&
             (crossfade >= 0.999f || (opaque_dest && opts.progressive.vibrancy == 1.0f &&
                                      opts.progressive.brightness == 1.0f && opts.progressive.dither <= 0.001f));
    }

    /// @brief Computes worst-case physical sampling halo radius in pixels for `opts` (R02/F02).
    [[nodiscard]] static uint16_t computeTotalSampleHaloPx(const BlurOptions& opts) noexcept;

    /// @brief Declarative pre-submit contract evaluated for an opaque or transparent destination (F02/Z08).
    [[nodiscard]] EffectRequirements requirementsForTarget(bool opaque_dest) const noexcept;

    /// @brief Declarative pre-submit contract for routing/optimization (F02/Z08).
    [[nodiscard]] EffectRequirements requirements() const noexcept override {
      return requirementsForTarget(true);
    }

    /// @brief Draws a batch of uniform far-only rounded-rect panels using 1 instanced draw when supported (D04).
    /// Falls back cleanly to sequential `renderProgressivePass` no-sharp draws otherwise.
    bool renderUniformNoSharpBatch(bgfx::ViewId view,
                                   bgfx::FrameBufferHandle target_fb,
                                   uint16_t width,
                                   uint16_t height,
                                   bgfx::TextureHandle far_source,
                                   const BlurCompositeInstance* instances,
                                   std::size_t count,
                                   const Bounds* clip_px = nullptr) noexcept;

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
                       const ShaderCache& cache) noexcept override;

    /// Records a prepared backdrop within the caller's view budget. A cache hit needs one view.
    [[nodiscard]] bool applyPreparedToTarget(bgfx::ViewId first_view,
                                             bgfx::TextureHandle source,
                                             uint16_t src_w,
                                             uint16_t src_h,
                                             bgfx::FrameBufferHandle target_fb,
                                             const Bounds* roi,
                                             uint16_t max_views = UINT16_MAX) noexcept {
      record(first_view, source, src_w, src_h, target_fb, false, roi, options_.progressive.frame_seq, max_views);
      // A successful direct pass into the swapchain has no texture handle.
      return last_views_consumed_ != 0u;
    }

    /// Reports physical read and write bounds only when the prepared filter handles the request.
    void applyPreparedBackdrop(BackdropFilterRequest& request) noexcept;

    /// Non-mutating overload reusing cached plans across per-call `BlurOptions` without full `prepare()`.
    void applyPreparedBackdrop(BackdropFilterRequest& request, const BlurOptions& options) noexcept;

    /// @brief Returns true if already initialized targets and programs satisfy `(width, height, cache, options,
    /// texture_output)`.
    [[nodiscard]] bool canReusePrepared(uint16_t width,
                                        uint16_t height,
                                        const ShaderCache& cache,
                                        const BlurOptions& options,
                                        bool texture_output) const noexcept;

    /// @brief Returns the number of `BlurPlan` compilations performed since construction or `resetPlanStats()`.
    [[nodiscard]] uint64_t planCompileCount() const noexcept {
      return plan_cache_.compileCount();
    }
    /// @brief Returns the number of `BlurPlan` cache hits since construction or `resetPlanStats()`.
    [[nodiscard]] uint64_t planCacheHits() const noexcept {
      return plan_cache_.hitCount();
    }
    /// @brief Returns the number of progressive stop insertion sorts performed since construction or
    /// `resetPlanStats()`.
    [[nodiscard]] uint64_t stopSortCount() const noexcept {
      return stop_sort_count_;
    }
    /// @brief Returns the number of intermediate blur passes submitted since construction or `resetPlanStats()`.
    [[nodiscard]] uint64_t blurPassCount() const noexcept {
      return blur_pass_count_;
    }
    /// @brief Returns the number of final draws submitted with the far-only no-sharp shader (D07/Z05).
    [[nodiscard]] uint64_t noSharpFinalCount() const noexcept {
      return no_sharp_final_count_;
    }
    /// @brief Returns the number of shared pyramid cache hits since construction or `resetPlanStats()` (D01-D03).
    [[nodiscard]] uint64_t sharedPyramidHitCount() const noexcept {
      return shared_pyramid_hit_count_;
    }
    /// @brief Resets plan compilation, cache hit, stop-sort, blur-pass, no-sharp, and shared-hit diagnostic counters.
    void resetPlanStats() noexcept {
      plan_cache_.resetStats();
      stop_sort_count_ = 0u;
      blur_pass_count_ = 0u;
      no_sharp_final_count_ = 0u;
      shared_pyramid_hit_count_ = 0u;
    }

    /// @brief Configures adaptive pixel-cache hysteresis mode (B09). Never alters blur quality or frequency.
    inline void setPixelCacheMode(PixelCacheMode mode) noexcept;
    /// @brief Returns the active pixel-cache policy mode (B09).
    [[nodiscard]] inline PixelCacheMode pixelCacheMode() const noexcept;
    /// @brief Returns true if pixel/pyramid retention is currently enabled under hysteresis policy (B09).
    [[nodiscard]] inline bool pixelCacheRetentionEnabled() const noexcept;
    /// @brief Returns consecutive pixel-cache miss count (B09).
    [[nodiscard]] inline uint8_t pixelCacheMissStreak() const noexcept;
    /// @brief Returns consecutive unchanged-frame hit count (B09).
    [[nodiscard]] inline uint8_t pixelCacheHitStreak() const noexcept;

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
    [[nodiscard]] uint8_t lastViewsConsumed() const noexcept override {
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
    /// Detach before destroying the pool. The pool reclaims detached pyramid leases at releaseAll().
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
      markDirty();
    }

   public:
    /// @brief Tag type for `ConditionalField` when `REFLET_ENABLE_PIXEL_CACHE=OFF` (F04/Z10).
    struct BlurPyramidCacheFieldTag {};
    /// @brief Grouped pyramid cache & hysteresis state stripped completely when `kHasPixelCache == false`.
    struct BlurPyramidCacheState {
      uint64_t cached_pool_id{0u};
      PixelCacheHysteresis pixel_cache_hysteresis{};
      uint32_t obs_frame_reuse_hits{0u};
      bgfx::TextureHandle obs_source = BGFX_INVALID_HANDLE;
      uint64_t obs_frame_seq{0u};
      uint16_t obs_src_w{0u};
      uint16_t obs_src_h{0u};
      float obs_radius{-1.0f};
      float obs_sample_step{1.0f};
      BlurType obs_type{BlurType::DualKawase};
      BlurQuality obs_quality{BlurQuality::Auto};
      uint8_t obs_downsample_levels{0u};
      bool obs_is_progressive{false};
      bool obs_valid{false};
      uint8_t cached_near_slot{TransientTargetPoolBase::kInvalidSlot};
      uint8_t cached_far_slot{TransientTargetPoolBase::kInvalidSlot};
      uint64_t cached_near_lease{0u};
      uint64_t cached_far_lease{0u};
      Bounds cached_pyramid_roi{};
      bgfx::TextureHandle cached_source = BGFX_INVALID_HANDLE;
      bgfx::TextureHandle cached_near_tex = BGFX_INVALID_HANDLE;
      bgfx::TextureHandle cached_far_tex = BGFX_INVALID_HANDLE;
      uint64_t cached_frame_seq{0u};
      uint16_t cached_src_w{0u};
      uint16_t cached_src_h{0u};
      float cached_radius{-1.0f};
      BlurType cached_type{BlurType::DualKawase};
      BlurQuality cached_quality{BlurQuality::Auto};
      float cached_sample_step{1.0f};
      float cached_uv_scale[2]{1.0f, 1.0f};
      float cached_uv_offset[2]{0.0f, 0.0f};
      uint8_t cached_downsample_levels{0u};
      bool cached_fuse_pre_downsample{false};
      bool cached_use_compute{false};
#if REFLET_HAS_PROGRESSIVE_BLUR
      bool cached_is_progressive{false};
#endif
      bool cached_has_pyramid{false};
    };
    static constexpr bool kHasPixelCache = (REFLET_HAS_PIXEL_CACHE != 0);

   private:
    template <typename Self, typename Fn>
    static constexpr void withPyramidCache(Self&& self, Fn&& fn) noexcept {
      if constexpr (std::remove_cvref_t<Self>::kHasPixelCache) {
        fn(self.pyramid_cache_);
      } else {
        static_cast<void>(self);
        static_cast<void>(fn);
      }
    }

    template <typename Self, typename Fn, typename Ret>
    static constexpr Ret withPyramidCacheOr(Self&& self, Fn&& fn, Ret fallback) noexcept {
      if constexpr (std::remove_cvref_t<Self>::kHasPixelCache) {
        return static_cast<Ret>(fn(self.pyramid_cache_));
      } else {
        static_cast<void>(self);
        static_cast<void>(fn);
        return fallback;
      }
    }

    struct PassTarget {
      RenderTarget surface;
      bgfx::TextureHandle texture = BGFX_INVALID_HANDLE;
    };
    enum class BlurRasterPass : uint8_t {
      Down = 0,
      Up,
      Gaussian,
      Box,
      Blit,
    };
    void renderPass(bgfx::ViewId view,
                    bgfx::FrameBufferHandle framebuffer,
                    uint16_t width,
                    uint16_t height,
                    bgfx::TextureHandle source,
                    BlurRasterPass pass_kind,
                    float step_x,
                    float step_y,
                    float scale,
                    float extra_w = 0.0f,
                    const Bounds* roi = nullptr,
                    bool blend_src_over = false,
                    const float* uv_remap = nullptr) noexcept;
    void renderComputePass(bgfx::ViewId view,
                           uint16_t dst_width,
                           uint16_t dst_height,
                           bgfx::TextureHandle source,
                           bgfx::TextureHandle dst_texture,
                           bool upsample,
                           float step_x,
                           float step_y,
                           float scale,
                           const Bounds* roi = nullptr) noexcept;
    void renderComputeSeparablePass(bgfx::ViewId view,
                                    uint16_t dst_width,
                                    uint16_t dst_height,
                                    bgfx::TextureHandle source,
                                    bgfx::TextureHandle dst_texture,
                                    bool is_gaussian,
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
                               const Bounds* roi,
                               float crossfade,
                               bool use_uniform_nosharp = false,
                               const float* uv_remap = nullptr) noexcept;
    [[nodiscard]] bool hasProgressivePipeline() const noexcept;
    [[nodiscard]] bool hasUniformNoSharpPipeline() const noexcept;
    [[nodiscard]] bool hasUniformNoSharpInstPipeline() const noexcept;
    [[nodiscard]] bool canHitPyramidCache(bgfx::TextureHandle source,
                                          uint16_t src_w,
                                          uint16_t src_h,
                                          uint64_t frame_seq,
                                          const BlurOptions& options,
                                          bool texture_output,
                                          const Bounds* roi = nullptr,
                                          const float* uv_remap = nullptr) const noexcept;
    [[nodiscard]] const BlurPlan* getOrCompilePlan(const BlurOptions& options,
                                                   bool texture_output,
                                                   bool use_progressive_shader,
                                                   bool is_non_uniform_progressive,
                                                   bool use_uniform_nosharp = false) noexcept;
    void compilePlan(const BlurPlanKey& key, const BlurOptions& options, BlurPlan& out_plan) const noexcept;
    [[nodiscard]] bool modeComputeSupported(BlurType type) const noexcept;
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
    struct BackdropAccess {
      Bounds source{};
      Bounds write{};
    };
    struct BackdropSourceHints {
      float uv_scale[2]{1.0f, 1.0f};
      float uv_offset[2]{0.0f, 0.0f};
      bool opaque_dest{true};
      bool source_is_active_target{false};
    };

    bgfx::TextureHandle record(bgfx::ViewId first_view,
                               bgfx::TextureHandle source,
                               uint16_t source_width,
                               uint16_t source_height,
                               bgfx::FrameBufferHandle target_fb,
                               bool texture_output,
                               const Bounds* roi = nullptr,
                               uint64_t frame_seq = 0u,
                               uint16_t max_views = UINT16_MAX,
                               BackdropAccess* access = nullptr,
                               const BlurOptions* override_options = nullptr,
                               const BackdropSourceHints* hints = nullptr) noexcept;

    PassTarget targets_[kMaxPasses]{};
    int active_passes_{kPasses};
    Downsampler downsample_;
    const ShaderCache* cache_{nullptr};
#if REFLET_BLUR_HAS_KAWASE
    gpu::RenderPipeline<kit::vfx::shaders::KawaseDownParams, kit::vfx::shaders::KawaseDownSampler> down_pipeline_{};
    gpu::RenderPipeline<kit::vfx::shaders::KawaseUpParams, kit::vfx::shaders::KawaseUpSampler> up_pipeline_{};
#endif
#if REFLET_BLUR_HAS_GAUSSIAN
    gpu::RenderPipeline<kit::vfx::shaders::BlurGaussianParams, kit::vfx::shaders::BlurGaussianSampler>
        gaussian_pipeline_{};
#endif
#if REFLET_BLUR_HAS_BOX
    gpu::RenderPipeline<kit::vfx::shaders::BlurBoxParams, kit::vfx::shaders::BlurBoxSampler> box_pipeline_{};
#endif
#if REFLET_HAS_PROGRESSIVE_BLUR
    gpu::RenderPipeline<kit::vfx::shaders::BlurProgressiveParams, kit::vfx::shaders::BlurProgressiveSampler>
        progressive_pipeline_{};
    gpu::RenderPipeline<kit::vfx::shaders::BlurUniformNoSharpParams, kit::vfx::shaders::BlurUniformNosharpSampler>
        uniform_nosharp_pipeline_{};
    gpu::RenderPipeline<kit::vfx::shaders::BlurUniformNoSharpInstParams,
                        kit::vfx::shaders::BlurUniformNosharpInstSampler,
                        true,
                        kit::vfx::shaders::BlurUniformNoSharpInstVsParams>
        uniform_nosharp_inst_pipeline_{};
#endif
#if REFLET_HAS_COMPUTE_BLUR
#if REFLET_BLUR_HAS_KAWASE
    gpu::ComputePipeline<kit::vfx::shaders::ComputeKawaseParams, kit::vfx::shaders::KawaseDownSampler>
        compute_down_pipeline_{};
    gpu::ComputePipeline<kit::vfx::shaders::ComputeKawaseParams, kit::vfx::shaders::KawaseUpSampler>
        compute_up_pipeline_{};
#endif
#if REFLET_BLUR_HAS_GAUSSIAN
    gpu::ComputePipeline<kit::vfx::shaders::ComputeBlurGaussianParams, kit::vfx::shaders::BlurGaussianSampler>
        compute_gaussian_pipeline_{};
#endif
#if REFLET_BLUR_HAS_BOX
    gpu::ComputePipeline<kit::vfx::shaders::ComputeBlurBoxParams, kit::vfx::shaders::BlurBoxSampler>
        compute_box_pipeline_{};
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
    uint64_t transient_pool_id_{0u};
    uint64_t leased_output_pool_id_{0u};
    BlurPlanCache<8u> plan_cache_{};
    BlurSortedStops sorted_stops_{};
    uint64_t stop_sort_count_{0u};
    uint64_t blur_pass_count_{0u};
    uint64_t no_sharp_final_count_{0u};
    uint64_t shared_pyramid_hit_count_{0u};
    REFLET_NO_UNIQUE_ADDRESS ConditionalField<kHasPixelCache, BlurPyramidCacheState, BlurPyramidCacheFieldTag>
        pyramid_cache_{};
    uint8_t leased_output_slot_{TransientTargetPoolBase::kInvalidSlot};
    uint64_t leased_output_lease_{0u};
    bgfx::TextureHandle leased_output_tex_ = BGFX_INVALID_HANDLE;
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

  inline void Blur::setPixelCacheMode(PixelCacheMode mode) noexcept {
    withPyramidCache(*this, [mode](auto& pc) noexcept { pc.pixel_cache_hysteresis.setMode(mode); });
  }

  inline PixelCacheMode Blur::pixelCacheMode() const noexcept {
    return withPyramidCacheOr(
        *this, [](const auto& pc) noexcept { return pc.pixel_cache_hysteresis.mode; }, PixelCacheMode::ForceOff);
  }

  inline bool Blur::pixelCacheRetentionEnabled() const noexcept {
    return withPyramidCacheOr(
        *this, [](const auto& pc) noexcept { return pc.pixel_cache_hysteresis.shouldRetain(); }, false);
  }

  inline uint8_t Blur::pixelCacheMissStreak() const noexcept {
    return withPyramidCacheOr(
        *this, [](const auto& pc) noexcept { return pc.pixel_cache_hysteresis.miss_streak; }, uint8_t{0u});
  }

  inline uint8_t Blur::pixelCacheHitStreak() const noexcept {
    return withPyramidCacheOr(
        *this, [](const auto& pc) noexcept { return pc.pixel_cache_hysteresis.hit_streak; }, uint8_t{0u});
  }
}  // namespace reflet
