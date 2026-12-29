#pragma once

/// @file progressive_blur.h
/// @brief Standalone spatially varying progressive blur effect composed over `Blur`.
/// @ingroup reflet_graphics_post_effects
///
/// Use `ProgressiveBlur` when blur radius varies across a spatial gradient (e.g. bottom/top chrome
/// bars or radial focus masks). For uniform backdrop blur use `Blur`. For ordinary alpha crossfades,
/// fade scrims, or animated opacity without GPU blur sampling, use `reflet-standard`'s
/// `AlphaCrossfade`, `AlphaFadeOverlay`, or `AnimatedOpacity`.

#include <reflet_graphics/compositing/surface_filter.h>
#include <reflet_graphics/rendering/graph/render_node_base.h>
#include <reflet_kits/vfx/blur/blur.h>

#include <cstdint>

namespace reflet {

  /// @ingroup reflet_graphics_post_effects
  /// @brief Spatial ramp configuration for `ProgressiveBlur` (aliases core `BackdropSpatialSpec`).
  using ProgressiveBlurConfig = BackdropSpatialSpec;

  /// @ingroup reflet_graphics_post_effects
  /// @brief Configuration options for `ProgressiveBlur` passes.
  struct ProgressiveBlurOptions {
#if REFLET_BLUR_FIXED_TYPE == 2
    BlurType type{BlurType::Frosted};  ///< Blur algorithm variant (fixed at compile time).
#elif REFLET_BLUR_FIXED_TYPE == 3
    BlurType type{BlurType::Gaussian};  ///< Blur algorithm variant (fixed at compile time).
#elif REFLET_BLUR_FIXED_TYPE == 4
    BlurType type{BlurType::Box};  ///< Blur algorithm variant (fixed at compile time).
#else
    BlurType type{BlurType::DualKawase};  ///< Blur algorithm variant.
#endif
    float max_radius{16.0f};                       ///< Peak blur radius in logical pixels.
    float sample_step{1.0f};                       ///< Multiplier for tap spacing. 1 uses the default kernel spacing.
    uint8_t downsample_levels{0u};                 ///< Extra 2x reductions before blur (0 to Downsampler::kMaxLevels).
    bool use_compute{false};                       ///< Opt-in compute shader blur path when supported.
    BlurQuality quality{BlurQuality::Auto};        ///< Shader quality/performance tier.
    BlurFormat format{BlurFormat::Auto};           ///< Intermediate target pixel format.
    bool opaque_backdrop{false};                   ///< Hints that the backdrop has no alpha.
    BlurPrecision precision{BlurPrecision::Auto};  ///< Precision preference for Auto target format selection.
    uint8_t update_interval_frames{Blur::defaultUpdateInterval()};  ///< Temporal amortization interval in frames.
    ProgressiveBlurConfig config{};  ///< Spatial gradient stops and compositing parameters.
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Standalone spatially varying progressive blur post-effect composed over an internal `Blur`.
  ///
  /// Enforces non-uniform spatial mode (`uniform_mode = false`, `enabled = true`) and rejects
  /// zero-radius requests (`effective max radius <= 0.01f`) without claiming or modifying the target
  /// framebuffer, keeping ordinary alpha crossfades decoupled from the VFX blur pipeline.
  class ProgressiveBlur : public PostEffect, public RenderNode {
   public:
    /// @brief Minimum effective max radius (px) required to invoke GPU progressive blur.
    static constexpr float kMinEffectiveRadiusPx = 0.01f;

    /// @brief Constructs a standalone progressive blur effect with the specified peak radius.
    explicit ProgressiveBlur(float max_radius = 16.0f) noexcept;
    /// @brief Destructor releasing owned GPU blur resources.
    ~ProgressiveBlur() override {
      shutdown();
    }

    /// @brief Returns the effective peak radius (px), or 0 when disabled/zero/non-finite.
    [[nodiscard]] static float effectiveMaxRadius(const ProgressiveBlurOptions& options) noexcept;
    /// @brief Converts `ProgressiveBlurOptions` into normalized non-uniform `BlurOptions`.
    [[nodiscard]] static BlurOptions toBlurOptions(const ProgressiveBlurOptions& options) noexcept;

    /// @brief Prepares internal blur targets and shader programs for `width` x `height`.
    bool prepare(uint16_t width,
                 uint16_t height,
                 const ShaderCache& cache,
                 const ProgressiveBlurOptions& options,
                 bool texture_output = false) noexcept;
    /// @brief Releases all owned GPU framebuffers, textures, and uniforms.
    void shutdown() noexcept;
    /// @brief Resizes intermediate blur targets if dimensions changed.
    bool resize(uint16_t width, uint16_t height) noexcept;
    /// @brief Releases intermediate blur framebuffers without compiling shaders.
    void releaseTargets() noexcept;
    /// @brief Hook invoked by `LazySlot<ProgressiveBlur>` on viewport resize.
    void onViewportResize(uint16_t, uint16_t) noexcept {
      releaseTargets();
    }

    /// @brief Sets the spatial gradient configuration (enforcing `uniform_mode = false`).
    void setConfig(const ProgressiveBlurConfig& config) noexcept;
    /// @brief Returns the active spatial gradient configuration.
    [[nodiscard]] const ProgressiveBlurConfig& config() const noexcept {
      return options_.config;
    }
    /// @brief Sets the peak blur radius in logical pixels (clamped to >= 0).
    void setMaxRadius(float radius) noexcept;
    /// @brief Returns the configured peak blur radius in logical pixels.
    [[nodiscard]] float maxRadius() const noexcept {
      return options_.max_radius;
    }
    /// @brief Sets the blur quality/performance tier.
    void setQuality(BlurQuality quality) noexcept;
    /// @brief Returns the active blur quality/performance tier.
    [[nodiscard]] BlurQuality quality() const noexcept {
      return options_.quality;
    }
    /// @brief Sets an optional transient target pool forwarded to the internal `Blur` engine.
    void setTransientPool(TransientTargetPoolBase* pool) noexcept;
    /// @brief Returns the currently attached transient target pool, if any.
    [[nodiscard]] TransientTargetPoolBase* transientPool() const noexcept {
      return blur_engine_.transientPool();
    }
    /// @brief Returns true when already-prepared targets/programs satisfy the given configuration.
    [[nodiscard]] bool canReusePrepared(uint16_t width,
                                        uint16_t height,
                                        const ShaderCache& cache,
                                        const ProgressiveBlurOptions& options,
                                        bool texture_output = false) const noexcept;

    /// @brief Applies the prepared progressive blur from `source` into `target_fb`.
    /// Returns `false` without modifying `target_fb` if effective max radius <= 0.01f.
    [[nodiscard]] bool apply(bgfx::ViewId first_view,
                             bgfx::TextureHandle source,
                             uint16_t src_w,
                             uint16_t src_h,
                             bgfx::FrameBufferHandle target_fb = BGFX_INVALID_HANDLE,
                             const Bounds* roi = nullptr) noexcept;

    /// @brief Applies progressive blur into `target_fb`, optionally clipped by `roi`.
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

    /// @brief Applies progressive blur from a possibly scaled `input_tex` (`src_w` x `src_h`) into `target_fb`.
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

    /// @brief Applies a prepared progressive backdrop request using `this->options_`.
    void applyPreparedBackdrop(BackdropFilterRequest& request) noexcept;
    /// @brief Non-mutating overload reusing cached plans across per-call `ProgressiveBlurOptions`.
    void applyPreparedBackdrop(BackdropFilterRequest& request, const ProgressiveBlurOptions& options) noexcept;

    // -- PostEffect interface ------------------------------------------------

    int preprocess(Region* region, int submit_pass) override;
    [[nodiscard]] float padding() const noexcept override;
    bgfx::TextureHandle applyEffect(bgfx::ViewId& next_view,
                                    bgfx::TextureHandle input_tex,
                                    uint16_t w,
                                    uint16_t h,
                                    const ShaderCache& cache) noexcept override;
    [[nodiscard]] uint8_t effectPassCount() const noexcept override;
    [[nodiscard]] uint64_t filterRevision() const noexcept override;
    [[nodiscard]] EffectRequirements requirementsForTarget(bool opaque_dest) const noexcept;
    [[nodiscard]] EffectRequirements requirements() const noexcept override {
      return requirementsForTarget(true);
    }

    // -- RenderNode interface ------------------------------------------------

    [[nodiscard]] bgfx::TextureHandle evaluate(RenderNodeContext& ctx) noexcept override;
    [[nodiscard]] uint8_t viewCount() const noexcept override;
    [[nodiscard]] uint8_t lastViewsConsumed() const noexcept override;
    [[nodiscard]] uint8_t leasedPoolSlot() const noexcept override {
      return blur_engine_.leasedPoolSlot();
    }
    [[nodiscard]] uint64_t leasedPoolLease() const noexcept override {
      return blur_engine_.leasedPoolLease();
    }
    [[nodiscard]] const char* nodeName() const noexcept override {
      return "ProgressiveBlur";
    }

    // -- Diagnostics & state -------------------------------------------------

    [[nodiscard]] uint64_t stopSortCount() const noexcept {
      return blur_engine_.stopSortCount();
    }
    [[nodiscard]] uint64_t blurPassCount() const noexcept {
      return blur_engine_.blurPassCount();
    }
    [[nodiscard]] bool isInitialized() const noexcept {
      return blur_engine_.isInitialized();
    }
    [[nodiscard]] uint16_t width() const noexcept {
      return blur_engine_.width();
    }
    [[nodiscard]] uint16_t height() const noexcept {
      return blur_engine_.height();
    }

   private:
    Blur blur_engine_{};
    ProgressiveBlurOptions options_{};
    bool texture_output_{false};
    bool last_rejected_{false};
  };

}  // namespace reflet
