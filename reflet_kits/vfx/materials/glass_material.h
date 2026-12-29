#pragma once

/// @file glass_material.h
/// @brief Procedural Acrylic, Mica, and LiquidGlass backdrop-refraction RenderNode.
/// @ingroup reflet_graphics_rendering

#include <reflet_graphics/color/color.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/gpu/pipeline.h>
#include <reflet_graphics/rendering/graph/render_node_base.h>
#include <reflet_graphics/rendering/resources/render_target.h>
#include <reflet_graphics/vector/shapes.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <bgfx/bgfx.h>

#include <cstdint>

namespace reflet {

  class ShaderCache;

  /// @ingroup reflet_graphics_rendering
  /// @brief Surface glass style preset rendered by `GlassMaterial`.
  enum class GlassStyle : uint8_t {
    Acrylic = 0,  ///< Frosted acrylic noise + soft tint
    Mica,         ///< Subtle wallpaper-tinted mica surface
    LiquidGlass   ///< Edge-refractive, chromatic-dispersed liquid glass
  };

  /// @ingroup reflet_graphics_rendering
  /// @brief Visual parameters controlling `GlassMaterial` refraction, dispersion, tint, and corners.
  struct GlassOptions {
    GlassStyle style{GlassStyle::LiquidGlass};
    float refraction{12.0f};
    float grain{0.03f};
    float dispersion{1.5f};
    Color tint{Color(255, 255, 255, 36)};
    CornerRadii radii{CornerRadii{16.0f}};
  };

  /// @ingroup reflet_graphics_rendering
  /// @brief Post-processing `RenderNode` rendering the glass material shader over a backdrop texture.
  class GlassMaterial : public RenderNode {
   public:
    GlassMaterial() noexcept = default;
    ~GlassMaterial() noexcept override {
      shutdown();
    }
    GlassMaterial(const GlassMaterial&) = delete;
    GlassMaterial& operator=(const GlassMaterial&) = delete;
    GlassMaterial(GlassMaterial&& other) noexcept;
    GlassMaterial& operator=(GlassMaterial&& other) noexcept;

    /// @brief Prepares internal render target and shared glass shader pipeline.
    bool prepare(const ShaderCache& cache,
                 uint16_t width,
                 uint16_t height,
                 GlassOptions options = {},
                 bgfx::TextureFormat::Enum format = bgfx::TextureFormat::RGBA8) noexcept;

    /// @brief Updates glass material options without reallocating targets.
    void setOptions(const GlassOptions& options) noexcept {
      if (options_.style == options.style && options_.refraction == options.refraction &&
          options_.grain == options.grain && options_.dispersion == options.dispersion &&
          options_.tint.r() == options.tint.r() && options_.tint.g() == options.tint.g() &&
          options_.tint.b() == options.tint.b() && options_.tint.a() == options.tint.a() &&
          options_.radii.top_left == options.radii.top_left && options_.radii.top_right == options.radii.top_right &&
          options_.radii.bottom_right == options.radii.bottom_right &&
          options_.radii.bottom_left == options.radii.bottom_left) {
        return;
      }
      options_ = options;
      markDirty();
    }
    [[nodiscard]] const GlassOptions& options() const noexcept {
      return options_;
    }

    /// @brief Renders the glass panel at `panel_bounds` sampling `backdrop_tex` into `target_fb` (or internal target).
    bgfx::TextureHandle process(bgfx::ViewId view,
                                bgfx::TextureHandle backdrop_tex,
                                const Bounds& panel_bounds,
                                bgfx::FrameBufferHandle target_fb = BGFX_INVALID_HANDLE) noexcept;

    /// @brief Explicit caller-owned framebuffer overload for multi-panel reuse over one backdrop snapshot (U08).
    bgfx::TextureHandle processToTarget(bgfx::ViewId view,
                                        bgfx::TextureHandle backdrop_tex,
                                        const Bounds& panel_bounds,
                                        bgfx::FrameBufferHandle target_fb) noexcept {
      return process(view, backdrop_tex, panel_bounds, target_fb);
    }

    /// @brief Returns the monotonic node revision so callers can track option changes (U08).
    [[nodiscard]] uint64_t filterRevision() const noexcept {
      return RenderNode::revision();
    }

    [[nodiscard]] bgfx::TextureHandle evaluate(RenderNodeContext& ctx) noexcept override {
      const Bounds panel_bounds =
          ctx.roi ? *ctx.roi : Bounds{0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_)};
      const bgfx::TextureHandle out = process(ctx.next_view, ctx.input, panel_bounds, BGFX_INVALID_HANDLE);
      if (bgfx::isValid(out)) {
        ctx.next_view = static_cast<bgfx::ViewId>(ctx.next_view + 1u);
      }
      return out;
    }
    [[nodiscard]] uint8_t viewCount() const noexcept override {
      return 1u;
    }
    [[nodiscard]] const char* nodeName() const noexcept override {
      return "GlassMaterial";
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
    gpu::RenderPipeline<kit::vfx::shaders::MaterialGlassParams, kit::vfx::shaders::MaterialGlassSampler> pipeline_{};
    DeviceResourceGuard device_guard_{};
    kit::vfx::VfxCacheLease cache_lease_{};
    uint64_t device_generation_{0u};
    GlassOptions options_{};
    bgfx::TextureFormat::Enum format_{bgfx::TextureFormat::RGBA8};
    uint16_t width_{0};
    uint16_t height_{0};
    bool prepared_{false};
  };

}  // namespace reflet
