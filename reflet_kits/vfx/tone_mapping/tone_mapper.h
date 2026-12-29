#pragma once

/// @file tone_mapper.h
/// @brief HDR-to-SDR tone mapping RenderNode supporting Khronos PBR Neutral, AgX, ACES, and Reinhard.
/// @ingroup reflet_graphics_rendering

#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/gpu/pipeline.h>
#include <reflet_graphics/rendering/graph/render_node_base.h>
#include <reflet_graphics/rendering/resources/render_target.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <bgfx/bgfx.h>

#include <cstdint>

namespace reflet {

  class ShaderCache;
  struct Bounds;

  /// @ingroup reflet_graphics_rendering
  /// @brief Tone-mapping curve operator applied by `ToneMapper`.
  enum class ToneMapMode : uint8_t {
    KhronosPbrNeutral = 0,  ///< Khronos PBR Neutral hue-preserving tone mapper
    AgX,                    ///< AgX filmic tone mapper with highlight desaturation
    Aces,                   ///< ACES filmic approximation
    Reinhard                ///< Extended Reinhard luminance tone mapper
  };

  /// @ingroup reflet_graphics_rendering
  /// @brief Post-processing `RenderNode` that maps HDR color buffers to displayable SDR.
  class ToneMapper : public RenderNode {
   public:
    ToneMapper() noexcept = default;
    ~ToneMapper() noexcept override {
      shutdown();
    }
    ToneMapper(const ToneMapper&) = delete;
    ToneMapper& operator=(const ToneMapper&) = delete;
    ToneMapper(ToneMapper&& other) noexcept;
    ToneMapper& operator=(ToneMapper&& other) noexcept;

    /// @brief Prepares internal render target and shared tone-map shader pipeline.
    bool prepare(const ShaderCache& cache,
                 uint16_t width,
                 uint16_t height,
                 ToneMapMode mode = ToneMapMode::KhronosPbrNeutral,
                 bgfx::TextureFormat::Enum format = bgfx::TextureFormat::RGBA8) noexcept;

    /// @brief Sets the active tone-mapping operator.
    void setMode(ToneMapMode mode) noexcept {
      if (mode_ == mode) {
        return;
      }
      mode_ = mode;
      markDirty();
    }
    [[nodiscard]] ToneMapMode mode() const noexcept {
      return mode_;
    }

    /// @brief Sets the exposure bias in EV stops (0.0 = neutral).
    void setExposureBias(float bias) noexcept {
      if (exposure_bias_ == bias) {
        return;
      }
      exposure_bias_ = bias;
      markDirty();
    }
    [[nodiscard]] float exposureBias() const noexcept {
      return exposure_bias_;
    }

    /// @brief Enables or disables linear-to-sRGB gamma encoding in the output pass.
    void setGammaEncode(bool encode) noexcept {
      if (gamma_encode_ == encode) {
        return;
      }
      gamma_encode_ = encode;
      markDirty();
    }
    [[nodiscard]] bool gammaEncode() const noexcept {
      return gamma_encode_;
    }

    /// @brief Executes tone mapping on `source` into `target_fb` (or internal target if invalid).
    bgfx::TextureHandle process(bgfx::ViewId view,
                                bgfx::TextureHandle source,
                                bgfx::TextureHandle exposure_tex = BGFX_INVALID_HANDLE,
                                bgfx::FrameBufferHandle target_fb = BGFX_INVALID_HANDLE,
                                const Bounds* roi = nullptr) noexcept;

    [[nodiscard]] bgfx::TextureHandle evaluate(RenderNodeContext& ctx) noexcept override {
      const bgfx::TextureHandle out = process(ctx.next_view, ctx.input, ctx.aux_input, BGFX_INVALID_HANDLE, ctx.roi);
      if (bgfx::isValid(out)) {
        ctx.next_view = static_cast<bgfx::ViewId>(ctx.next_view + 1u);
      }
      return out;
    }
    [[nodiscard]] uint8_t viewCount() const noexcept override {
      return 1u;
    }
    [[nodiscard]] const char* nodeName() const noexcept override {
      return "ToneMapper";
    }

    [[nodiscard]] bool isPrepared() const noexcept {
      return prepared_ && target_.isValid() && DeviceResource::isCurrent(device_generation_);
    }
    [[nodiscard]] uint16_t width() const noexcept {
      return width_;
    }
    [[nodiscard]] uint16_t height() const noexcept {
      return height_;
    }
    [[nodiscard]] bgfx::TextureHandle outputTexture() const noexcept {
      return isPrepared() ? target_.texture() : bgfx::TextureHandle{bgfx::kInvalidHandle};
    }

    void releaseTargets() noexcept;
    void shutdown() noexcept;

   private:
    RenderTarget target_{};
    gpu::RenderPipeline<kit::vfx::shaders::ToneMapParams, kit::vfx::shaders::ToneMapSampler> pipeline_{};
    DeviceResourceGuard device_guard_{};
    kit::vfx::VfxCacheLease cache_lease_{};
    uint64_t device_generation_{0u};
    bgfx::TextureFormat::Enum format_{bgfx::TextureFormat::RGBA8};
    ToneMapMode mode_{ToneMapMode::KhronosPbrNeutral};
    float exposure_bias_{0.0f};
    uint16_t width_{0};
    uint16_t height_{0};
    bool gamma_encode_{true};
    bool prepared_{false};
  };

}  // namespace reflet
