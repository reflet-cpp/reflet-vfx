#pragma once

/// @file auto_exposure.h
/// @brief GPU log-luminance reduction via Downsampler to 1x1 and temporal eye adaptation.
/// @ingroup reflet_graphics_rendering

#include <reflet_base/base/compiler_features.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/gpu/pipeline.h>
#include <reflet_graphics/rendering/graph/downsample.h>
#include <reflet_graphics/rendering/graph/render_node_base.h>
#include <reflet_graphics/rendering/graph/temporal_pacer.h>
#include <reflet_graphics/rendering/graph/transient_pool.h>
#include <reflet_graphics/rendering/resources/render_target.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <bgfx/bgfx.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace reflet {

  class ShaderCache;

  /// @ingroup reflet_graphics_rendering
  /// @brief Configuration parameters for `AutoExposure`.
  struct AutoExposureConfig {
    float min_log_luminance{-8.0f};  ///< Minimum log2 luminance mapped to 0.0.
    float max_log_luminance{4.0f};   ///< Maximum log2 luminance mapped to 1.0.
    float key_value{0.18f};          ///< Middle-grey target key value.
    float adaptation_speed{3.0f};    ///< Temporal adaptation rate (higher = faster).
  };

  /// @ingroup reflet_graphics_rendering
  /// @brief Measures average scene log-luminance using `Downsampler` down to 1x1 and adapts exposure over time.
  class AutoExposure : public RenderNode {
   public:
    AutoExposure() noexcept = default;
    ~AutoExposure() noexcept override {
      shutdown();
    }
    AutoExposure(const AutoExposure&) REFLET_DELETE("AutoExposure owns GPU render targets");
    AutoExposure& operator=(const AutoExposure&) REFLET_DELETE("AutoExposure owns GPU render targets");

    /// @brief Prepares luminance init target, `Downsampler` chain down to 1x1, and 1x1 adaptation `PingPongTarget`.
    bool prepare(const ShaderCache& cache,
                 uint16_t source_width,
                 uint16_t source_height,
                 AutoExposureConfig config = {}) noexcept;

    /// @brief Updates `config_` without reallocating targets.
    void setConfig(AutoExposureConfig config) noexcept {
      if (config_.min_log_luminance == config.min_log_luminance &&
          config_.max_log_luminance == config.max_log_luminance && config_.key_value == config.key_value &&
          config_.adaptation_speed == config.adaptation_speed) {
        return;
      }
      config_ = config;
      markDirty();
    }
    [[nodiscard]] const AutoExposureConfig& config() const noexcept {
      return config_;
    }

    /// @brief Resets temporal exposure history (call on cut, seek, or source discontinuity).
    void resetHistory() noexcept {
      has_history_ = false;
      last_source_ = BGFX_INVALID_HANDLE;
      pacer_.reset();
    }

    /// @brief Sets the temporal amortization update interval in frames (1 = every frame).
    void setUpdateIntervalFrames(uint8_t frames) noexcept {
      const uint8_t clamped = frames < 1u ? 1u : frames;
      if (pacer_.updateIntervalFrames() == clamped) {
        return;
      }
      pacer_.setUpdateIntervalFrames(clamped);
    }
    [[nodiscard]] TemporalPacer& temporalPacer() noexcept {
      return pacer_;
    }

    /// @brief Records log-luminance init -> `Downsampler` to 1x1 -> temporal adaptation.
    /// Returns the 1x1 exposure texture (`r = adapted_exposure / 8.0`, `g = avg_luminance / 8.0`).
    bgfx::TextureHandle process(bgfx::ViewId first_view, bgfx::TextureHandle source, float dt_seconds) noexcept;

    /// @brief Returns the number of bgfx views consumed by `process()`.
    [[nodiscard]] uint8_t passCount() const noexcept {
      return isPrepared() ? static_cast<uint8_t>(2u + downsampler_.levels()) : 0u;
    }

    [[nodiscard]] bool isPrepared() const noexcept {
      return prepared_ && lum_init_target_.isValid() && exposure_ping_pong_.isValid() &&
             DeviceResource::isCurrent(device_generation_);
    }

    /// @brief Returns the latest 1x1 adapted exposure texture handle.
    [[nodiscard]] bgfx::TextureHandle exposureTexture() const noexcept {
      return exposure_ping_pong_.readTexture();
    }

    [[nodiscard]] bgfx::TextureHandle evaluate(RenderNodeContext& ctx) noexcept override {
      last_views_consumed_ = 0u;
      const bool dt_invalid = !std::isfinite(ctx.dt_seconds) || ctx.dt_seconds < 0.0f || ctx.dt_seconds > 1.0f;
      if ((bgfx::isValid(last_source_) && ctx.input.idx != last_source_.idx) || dt_invalid) {
        has_history_ = false;
        pacer_.invalidate();
      }
      const float safe_dt = std::isfinite(ctx.dt_seconds) ? std::max(0.0f, ctx.dt_seconds) : 0.0f;
      const bgfx::TextureHandle out = process(ctx.next_view, ctx.input, safe_dt);
      if (bgfx::isValid(out)) {
        last_source_ = ctx.input;
        if (!last_skipped_) {
          last_views_consumed_ = passCount();
          ctx.next_view = static_cast<bgfx::ViewId>(ctx.next_view + last_views_consumed_);
        }
      }
      return out;
    }
    [[nodiscard]] uint8_t viewCount() const noexcept override {
      return passCount();
    }
    [[nodiscard]] uint8_t lastViewsConsumed() const noexcept override {
      return last_views_consumed_;
    }
    [[nodiscard]] NodeExecutionPolicy executionPolicy() const noexcept override {
      return NodeExecutionPolicy::HasHistory;
    }
    [[nodiscard]] const char* nodeName() const noexcept override {
      return "AutoExposure";
    }

    void releaseTargets() noexcept;
    void shutdown() noexcept;

   private:
    RenderTarget lum_init_target_{};
    Downsampler downsampler_{};
    PingPongTarget exposure_ping_pong_{};
    gpu::RenderPipeline<kit::vfx::shaders::LuminanceInitParams, kit::vfx::shaders::LuminanceInitSampler>
        lum_init_pipeline_{};
    gpu::RenderPipeline<kit::vfx::shaders::ExposureAdaptParams, kit::vfx::shaders::ExposureAdaptSampler>
        exposure_adapt_pipeline_{};
    DeviceResourceGuard device_guard_{};
    kit::vfx::VfxCacheLease cache_lease_{};
    uint64_t device_generation_{0u};
    TemporalPacer pacer_{};
    AutoExposureConfig config_{};
    bgfx::TextureHandle last_source_ = BGFX_INVALID_HANDLE;
    uint16_t source_width_{0};
    uint16_t source_height_{0};
    uint8_t last_views_consumed_{0u};
    bool prepared_{false};
    bool has_history_{false};
    bool last_skipped_{false};
  };

}  // namespace reflet
