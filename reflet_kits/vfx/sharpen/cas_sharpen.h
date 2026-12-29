#pragma once

/// @file cas_sharpen.h
/// @brief Contrast-Adaptive Sharpening (CAS) post-processing RenderNode.
/// @ingroup reflet_graphics_rendering

#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/gpu/pipeline.h>
#include <reflet_graphics/rendering/graph/render_node_base.h>
#include <reflet_graphics/rendering/resources/render_target.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <bgfx/bgfx.h>

#include <algorithm>
#include <cstdint>

namespace reflet {

  class ShaderCache;
  struct Bounds;

  /// @ingroup reflet_graphics_rendering
  /// @brief Single-pass Contrast-Adaptive Sharpening node.
  class CasSharpen : public RenderNode {
   public:
    CasSharpen() noexcept = default;
    ~CasSharpen() noexcept override {
      shutdown();
    }
    CasSharpen(const CasSharpen&) = delete;
    CasSharpen& operator=(const CasSharpen&) = delete;
    CasSharpen(CasSharpen&& other) noexcept;
    CasSharpen& operator=(CasSharpen&& other) noexcept;

    /// @brief Prepares internal render target and shared CAS shader pipeline.
    bool prepare(const ShaderCache& cache,
                 uint16_t width,
                 uint16_t height,
                 float sharpness = 0.5f,
                 bgfx::TextureFormat::Enum format = bgfx::TextureFormat::RGBA8) noexcept;

    /// @brief Sets the sharpening strength clamped to `[0.0f, 1.0f]`.
    void setSharpness(float s) noexcept {
      const float clamped = std::clamp(s, 0.0f, 1.0f);
      if (sharpness_ == clamped) {
        return;
      }
      sharpness_ = clamped;
      markDirty();
    }
    [[nodiscard]] float sharpness() const noexcept {
      return sharpness_;
    }

    /// @brief Executes CAS sharpening on `source` into `target_fb` (or internal target if invalid).
    bgfx::TextureHandle process(bgfx::ViewId view,
                                bgfx::TextureHandle source,
                                bgfx::FrameBufferHandle target_fb = BGFX_INVALID_HANDLE,
                                const Bounds* roi = nullptr) noexcept;

    [[nodiscard]] bgfx::TextureHandle evaluate(RenderNodeContext& ctx) noexcept override {
      const bgfx::TextureHandle out = process(ctx.next_view, ctx.input, BGFX_INVALID_HANDLE, ctx.roi);
      if (bgfx::isValid(out)) {
        ctx.next_view = static_cast<bgfx::ViewId>(ctx.next_view + 1u);
      }
      return out;
    }
    [[nodiscard]] uint8_t viewCount() const noexcept override {
      return 1u;
    }
    /// @brief Returns the monotonic node revision for parameter change tracking (U09).
    [[nodiscard]] uint64_t filterRevision() const noexcept {
      return RenderNode::revision();
    }
    [[nodiscard]] const char* nodeName() const noexcept override {
      return "CasSharpen";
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
    gpu::RenderPipeline<kit::vfx::shaders::CasSharpenParams, kit::vfx::shaders::CasSharpenSampler> pipeline_{};
    DeviceResourceGuard device_guard_{};
    kit::vfx::VfxCacheLease cache_lease_{};
    uint64_t device_generation_{0u};
    bgfx::TextureFormat::Enum format_{bgfx::TextureFormat::RGBA8};
    float sharpness_{0.5f};
    uint16_t width_{0};
    uint16_t height_{0};
    bool prepared_{false};
  };

}  // namespace reflet
