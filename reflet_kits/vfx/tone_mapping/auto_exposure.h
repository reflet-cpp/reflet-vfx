#pragma once

/// @file auto_exposure.h
/// @brief GPU log-luminance reduction via Downsampler to 1x1 and temporal eye adaptation.
/// @ingroup reflet_graphics_rendering

#include <reflet_base/base/compiler_features.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/graph/downsample.h>
#include <reflet_graphics/rendering/graph/render_node_base.h>
#include <reflet_graphics/rendering/graph/temporal_pacer.h>
#include <reflet_graphics/rendering/graph/transient_pool.h>
#include <reflet_graphics/rendering/resources/render_target.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <bgfx/bgfx.h>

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
      config_ = config;
    }
    [[nodiscard]] const AutoExposureConfig& config() const noexcept {
      return config_;
    }

    /// @brief Sets the temporal amortization update interval in frames (1 = every frame).
    void setUpdateIntervalFrames(uint8_t frames) noexcept {
      pacer_.setUpdateIntervalFrames(frames);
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
      const bgfx::TextureHandle out = process(ctx.next_view, ctx.input, ctx.dt_seconds);
      if (bgfx::isValid(out) && !last_skipped_) {
        ctx.next_view = static_cast<bgfx::ViewId>(ctx.next_view + passCount());
      }
      return out;
    }
    [[nodiscard]] uint8_t viewCount() const noexcept override {
      return passCount();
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
    DeviceResourceGuard device_guard_{};
    kit::vfx::VfxCacheLease cache_lease_{};
    uint64_t device_generation_{0u};
    TemporalPacer pacer_{};
    AutoExposureConfig config_{};
    uint16_t source_width_{0};
    uint16_t source_height_{0};
    bool prepared_{false};
    bool has_history_{false};
    bool last_skipped_{false};
  };

}  // namespace reflet
