#pragma once

/// @file bloom.h
/// @brief Multi-mip HDR Bloom RenderNode composing Downsampler and additive tent Upsampler.
/// @ingroup reflet_graphics_rendering

#include <reflet_base/base/compiler_features.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/graph/downsample.h>
#include <reflet_graphics/rendering/graph/render_node_base.h>
#include <reflet_graphics/rendering/graph/temporal_pacer.h>
#include <reflet_kits/vfx/temporal/upsampler.h>

#include <bgfx/bgfx.h>

#include <cstdint>

namespace reflet {

  class ShaderCache;
  struct Bounds;

  /// @ingroup reflet_graphics_rendering
  /// @brief Composable HDR bloom pass built from `Downsampler` + `Upsampler`.
  class Bloom : public RenderNode {
   public:
    static constexpr uint8_t kMaxMipLevels = Upsampler::kMaxLevels;

    Bloom() noexcept = default;
    ~Bloom() noexcept override {
      shutdown();
    }
    Bloom(const Bloom&) REFLET_DELETE("Bloom owns GPU render targets");
    Bloom& operator=(const Bloom&) REFLET_DELETE("Bloom owns GPU render targets");
    Bloom(Bloom&& other) noexcept;
    Bloom& operator=(Bloom&& other) noexcept;

    /// @brief Prepares downsample and additive tent-upsample mip chains for `(width, height)`.
    bool prepare(const ShaderCache& cache,
                 uint16_t width,
                 uint16_t height,
                 uint8_t mip_levels = 4,
                 float threshold = 1.0f,
                 float intensity = 0.35f,
                 bgfx::TextureFormat::Enum format = bgfx::TextureFormat::RGBA8) noexcept;

    /// @brief Sets the bloom luminance threshold.
    void setThreshold(float threshold) noexcept {
      threshold_ = threshold;
    }
    [[nodiscard]] float threshold() const noexcept {
      return threshold_;
    }

    /// @brief Sets the bloom reconstruction intensity (forwarded to `Upsampler::setBlendWeight()`).
    void setIntensity(float intensity) noexcept {
      intensity_ = intensity;
      upsampler_.setBlendWeight(intensity_);
    }
    [[nodiscard]] float intensity() const noexcept {
      return intensity_;
    }

    /// @brief Sets the temporal amortization update interval in frames (1 = every frame).
    void setUpdateIntervalFrames(uint8_t frames) noexcept {
      pacer_.setUpdateIntervalFrames(frames);
      has_cached_output_ = false;
    }
    [[nodiscard]] TemporalPacer& temporalPacer() noexcept {
      return pacer_;
    }
    /// @brief Invalidates cached temporal bloom output so the next `process()` re-runs GPU passes.
    void invalidateTemporalCache() noexcept {
      has_cached_output_ = false;
      pacer_.invalidate();
    }

    /// @brief Executes downsample -> additive tent-upsample bloom on `source`.
    bgfx::TextureHandle process(bgfx::ViewId first_view,
                                bgfx::TextureHandle source,
                                const Bounds* roi = nullptr) noexcept;

    [[nodiscard]] bgfx::TextureHandle evaluate(RenderNodeContext& ctx) noexcept override {
      const bgfx::TextureHandle out = process(ctx.next_view, ctx.input, ctx.roi);
      if (bgfx::isValid(out)) {
        ctx.next_view = static_cast<bgfx::ViewId>(ctx.next_view + viewCount());
      }
      return out;
    }
    [[nodiscard]] uint8_t viewCount() const noexcept override {
      return isPrepared() ? static_cast<uint8_t>(downsampler_.levels() + upsampler_.levels()) : 0u;
    }
    [[nodiscard]] const char* nodeName() const noexcept override {
      return "Bloom";
    }

    [[nodiscard]] bool isPrepared() const noexcept {
      return prepared_ && downsampler_.isPrepared() && upsampler_.isPrepared() &&
             DeviceResource::isCurrent(device_generation_);
    }
    [[nodiscard]] uint8_t mipLevels() const noexcept {
      return mip_levels_;
    }
    [[nodiscard]] uint16_t width() const noexcept {
      return width_;
    }
    [[nodiscard]] uint16_t height() const noexcept {
      return height_;
    }
    [[nodiscard]] bgfx::TextureHandle outputTexture() const noexcept {
      return isPrepared() ? upsampler_.outputTexture() : bgfx::TextureHandle{bgfx::kInvalidHandle};
    }

    void releaseTargets() noexcept;
    void shutdown() noexcept;

   private:
    Downsampler downsampler_{};
    Upsampler upsampler_{};
    DeviceResourceGuard device_guard_{};
    uint64_t device_generation_{0u};
    TemporalPacer pacer_{};
    bgfx::TextureHandle last_source_ = BGFX_INVALID_HANDLE;
    bgfx::TextureFormat::Enum format_{bgfx::TextureFormat::RGBA8};
    float threshold_{1.0f};
    float intensity_{0.35f};
    uint16_t width_{0};
    uint16_t height_{0};
    uint8_t mip_levels_{0};
    bool prepared_{false};
    bool has_cached_output_{false};
  };

}  // namespace reflet
