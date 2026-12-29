#pragma once

/// @file upsampler.h
/// @brief 9-tap 3x3 tent upsampler with additive/alpha blending for HDR Bloom, DoF, and halos.
/// @ingroup reflet_graphics_rendering

#include <reflet_base/base/compiler_features.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/gpu/pipeline.h>
#include <reflet_graphics/rendering/graph/render_node_base.h>
#include <reflet_graphics/rendering/graph/temporal_pacer.h>
#include <reflet_graphics/rendering/resources/render_target.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <bgfx/bgfx.h>

#include <array>
#include <cstdint>

namespace reflet {

  class ShaderCache;
  struct Bounds;

  /// @ingroup reflet_graphics_rendering
  /// @brief Blend mode used when upsampling onto a higher-resolution target or detail level.
  enum class UpsampleBlend : uint8_t {
    Replace = 0,  ///< Overwrites the destination with the 3x3 tent-upsampled source.
    Additive,     ///< Accumulates `detail + upsampled * weight` (or hardware additive blend).
    Alpha         ///< Blends `upsampled * weight` over the destination using source alpha.
  };

  /// @ingroup reflet_graphics_rendering
  /// @brief Mirror counterpart to `Downsampler`: progressive 9-tap 3x3 tent upsampler.
  class Upsampler : public RenderNode {
   public:
    static constexpr uint8_t kMaxLevels = 16;

    Upsampler() noexcept = default;
    ~Upsampler() noexcept override {
      shutdown();
    }
    Upsampler(const Upsampler&) REFLET_DELETE("Upsampler owns GPU render targets");
    Upsampler& operator=(const Upsampler&) REFLET_DELETE("Upsampler owns GPU render targets");
    Upsampler(Upsampler&& other) noexcept;
    Upsampler& operator=(Upsampler&& other) noexcept;

    /// @brief Prepares internal upsample targets for `levels` 2:1 steps up to `(output_width, output_height)`.
    bool prepare(const ShaderCache& cache,
                 uint16_t output_width,
                 uint16_t output_height,
                 uint8_t levels = 1,
                 bgfx::TextureFormat::Enum format = bgfx::TextureFormat::RGBA8) noexcept;

    /// @brief Sets the 3x3 tent filter radius multiplier (default `1.0f`).
    void setFilterRadius(float radius) noexcept {
      const float normalized = radius > 0.0f ? radius : 1.0f;
      if (filter_radius_ == normalized) {
        return;
      }
      filter_radius_ = normalized;
      has_cached_output_ = false;
      pacer_.invalidate();
      markDirty();
    }
    [[nodiscard]] float filterRadius() const noexcept {
      return filter_radius_;
    }

    /// @brief Sets the blend weight applied to the upsampled contribution (default `1.0f`).
    void setBlendWeight(float weight) noexcept {
      if (blend_weight_ == weight) {
        return;
      }
      blend_weight_ = weight;
      has_cached_output_ = false;
      pacer_.invalidate();
      markDirty();
    }
    [[nodiscard]] float blendWeight() const noexcept {
      return blend_weight_;
    }

    /// @brief Sets the upsample blend mode (default `UpsampleBlend::Replace`).
    void setBlendMode(UpsampleBlend mode) noexcept {
      if (blend_mode_ == mode) {
        return;
      }
      blend_mode_ = mode;
      has_cached_output_ = false;
      pacer_.invalidate();
      markDirty();
    }
    [[nodiscard]] UpsampleBlend blendMode() const noexcept {
      return blend_mode_;
    }

    /// @brief Sets the temporal amortization update interval in frames (1 = every frame).
    void setUpdateIntervalFrames(uint8_t frames) noexcept {
      const uint8_t clamped = frames < 1u ? 1u : frames;
      if (pacer_.updateIntervalFrames() == clamped) {
        return;
      }
      pacer_.setUpdateIntervalFrames(clamped);
      has_cached_output_ = false;
    }
    [[nodiscard]] TemporalPacer& temporalPacer() noexcept {
      return pacer_;
    }
    void invalidateTemporalCache() noexcept {
      has_cached_output_ = false;
      pacer_.invalidate();
      markDirty();
    }

    /// @brief Upsamples a single `source` texture `(src_w, src_h)` into `target_fb` (or internal `targets_[0]`),
    /// optionally combining with `detail_tex` when `blend_mode_ == UpsampleBlend::Additive`.
    bgfx::TextureHandle processSingle(bgfx::ViewId view,
                                      bgfx::TextureHandle source,
                                      uint16_t src_w,
                                      uint16_t src_h,
                                      bgfx::TextureHandle detail_tex = BGFX_INVALID_HANDLE,
                                      bgfx::FrameBufferHandle target_fb = BGFX_INVALID_HANDLE,
                                      const Bounds* roi = nullptr) noexcept;

    /// @brief Progressively upsamples a pyramid of `level_textures[0 .. levels-1]` (ordered coarsest -> finest)
    /// or `levels` 2x steps from `coarsest`, returning the final upsampled texture.
    bgfx::TextureHandle processPyramid(bgfx::ViewId first_view,
                                       bgfx::TextureHandle coarsest,
                                       uint16_t coarsest_w,
                                       uint16_t coarsest_h,
                                       const bgfx::TextureHandle* detail_levels = nullptr,
                                       uint8_t detail_count = 0,
                                       const Bounds* roi = nullptr) noexcept;

    [[nodiscard]] bool isPrepared() const noexcept {
      return levels_ != 0 && targets_[0].isValid() && DeviceResource::isCurrent(device_generation_);
    }
    [[nodiscard]] uint8_t levels() const noexcept {
      return levels_;
    }
    [[nodiscard]] uint16_t width() const noexcept {
      return output_width_;
    }
    [[nodiscard]] uint16_t height() const noexcept {
      return output_height_;
    }
    [[nodiscard]] bgfx::TextureHandle outputTexture() const noexcept {
      return isPrepared() ? targets_[0].texture() : bgfx::TextureHandle{bgfx::kInvalidHandle};
    }

    /// @brief Sets the input dimensions used when invoked polymorphically via `RenderNode::evaluate()`.
    void setInputSize(uint16_t src_w, uint16_t src_h) noexcept {
      if (input_width_ == src_w && input_height_ == src_h) {
        return;
      }
      input_width_ = src_w;
      input_height_ = src_h;
      has_cached_output_ = false;
      pacer_.invalidate();
      markDirty();
    }

    [[nodiscard]] bgfx::TextureHandle evaluate(RenderNodeContext& ctx) noexcept override {
      const uint16_t sw = input_width_ != 0 ? input_width_ : std::max<uint16_t>(1u, output_width_ / 2u);
      const uint16_t sh = input_height_ != 0 ? input_height_ : std::max<uint16_t>(1u, output_height_ / 2u);
      const bgfx::TextureHandle out =
          processSingle(ctx.next_view, ctx.input, sw, sh, ctx.aux_input, BGFX_INVALID_HANDLE, ctx.roi);
      if (bgfx::isValid(out)) {
        ctx.next_view = static_cast<bgfx::ViewId>(ctx.next_view + last_views_consumed_);
      }
      return out;
    }
    [[nodiscard]] uint8_t viewCount() const noexcept override {
      return 1u;
    }
    [[nodiscard]] uint8_t lastViewsConsumed() const noexcept override {
      return last_views_consumed_;
    }
    [[nodiscard]] const char* nodeName() const noexcept override {
      return "Upsampler";
    }

    void releaseTargets() noexcept;
    void shutdown() noexcept;

   private:
    std::array<RenderTarget, kMaxLevels> targets_{};
    std::array<uint16_t, kMaxLevels> widths_{};
    std::array<uint16_t, kMaxLevels> heights_{};
    gpu::RenderPipeline<kit::vfx::shaders::UpsampleTentParams, kit::vfx::shaders::UpsampleTentSampler> pipeline_{};
    DeviceResourceGuard device_guard_{};
    kit::vfx::VfxCacheLease cache_lease_{};
    uint64_t device_generation_{0u};
    TemporalPacer pacer_{};
    bgfx::TextureFormat::Enum format_{bgfx::TextureFormat::RGBA8};
    UpsampleBlend blend_mode_{UpsampleBlend::Replace};
    float filter_radius_{1.0f};
    float blend_weight_{1.0f};
    uint16_t output_width_{0};
    uint16_t output_height_{0};
    uint16_t input_width_{0};
    uint16_t input_height_{0};
    bgfx::TextureHandle last_source_ = BGFX_INVALID_HANDLE;
    std::array<bgfx::TextureHandle, kMaxLevels> last_details_{};
    uint8_t last_detail_count_{0u};
    uint16_t last_src_w_{0};
    uint16_t last_src_h_{0};
    float last_roi_[4]{};
    bool last_has_roi_{false};
    uint8_t levels_{0};
    uint8_t last_views_consumed_{0u};
    bool has_cached_output_{false};
  };

}  // namespace reflet
