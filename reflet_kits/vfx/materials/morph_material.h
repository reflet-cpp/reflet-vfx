#pragma once

#include <reflet_graphics/morph/surface.h>

#include <bgfx/bgfx.h>

#include <cstdint>
#include <span>

namespace reflet {

  class Canvas;

  struct MorphViewport {
    uint16_t width;
    uint16_t height;
  };

  struct MorphOptions {
    float smoothness_px{20.0f};
    float refraction_px{8.0f};
    float blur_sigma_px{0.0f};
    float rim_strength{0.3f};
    Point backdrop_uv_scale{1.0f, 1.0f};
    Point backdrop_uv_offset{};
  };

  /// Draws an ordered smooth union of rounded rectangles into Canvas's active view.
  /// Shares its shader program, uniforms, quad, and fallback texture via `VfxShaderCache`.
  class MorphMaterial {
   public:
    /// Uniform budget per draw. Groups larger than this are rejected in full.
    static constexpr uint16_t kMaxElements = 8;

    MorphMaterial() noexcept = default;
    ~MorphMaterial() noexcept {
      shutdown();
    }

    /// Ensures shared GPU resources are available for the current device generation.
    [[nodiscard]] bool prepare() noexcept;
    /// No-op for per-instance state; shared resources are released automatically on device shutdown.
    void shutdown() noexcept;

    /// Geometry is in physical pixels relative to the Canvas origin. Viewport must
    /// match the active target size. Call during immediate drawing, between batches.
    /// The optional backdrop is a borrowed opaque texture sampled at mip level
    /// zero. UV from the top-left of the viewport is transformed by
    /// backdrop_uv_scale and backdrop_uv_offset.
    /// It must remain valid for submission and must not be the active target.
    /// Without it, tint alpha is surface opacity. With it, tint alpha mixes tint
    /// over the sampled backdrop. Returns true if a draw was submitted.
    bool draw(Canvas& canvas,
              std::span<const MorphElement> elements,
              MorphViewport viewport,
              MorphOptions options = {},
              bgfx::TextureHandle backdrop = BGFX_INVALID_HANDLE) noexcept;

    /// Convenience helper for drawing a single widget's surface material in logical Canvas coordinates.
    /// Reads `canvas.backdropTexture()`, `backdropUvScale()`, and `backdropUvOffset()` automatically.
    bool drawWidget(Canvas& canvas,
                    Bounds logical_bounds,
                    float corner_radius,
                    Color tint,
                    MorphOptions options = {},
                    float hover = 0.0f,
                    float press = 0.0f) noexcept;
  };

}  // namespace reflet
