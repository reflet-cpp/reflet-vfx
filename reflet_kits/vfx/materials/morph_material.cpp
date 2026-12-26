#include <reflet_kits/vfx/materials/morph_material.h>

#include <reflet_graphics/canvas/canvas.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/batching/shape_batcher.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace reflet {

  static_assert(MorphMaterial::kMaxElements == kit::vfx::kVfxMaxMorphElements);

  namespace {

    [[nodiscard]] bool validOptions(const MorphOptions& options) noexcept {
      return options.smoothness_px >= 0.0f && std::isfinite(options.smoothness_px) && options.refraction_px >= 0.0f &&
             std::isfinite(options.refraction_px) && options.blur_sigma_px >= 0.0f &&
             std::isfinite(options.blur_sigma_px) && options.rim_strength >= 0.0f && options.rim_strength <= 1.0f &&
             std::isfinite(options.backdrop_uv_scale.x) && std::isfinite(options.backdrop_uv_scale.y) &&
             std::isfinite(options.backdrop_uv_offset.x) && std::isfinite(options.backdrop_uv_offset.y);
    }

  }  // namespace

  bool MorphMaterial::prepare() noexcept {
    if (!DeviceResource::canAllocate() || !bgfx::getCaps() || bgfx::getRendererType() == bgfx::RendererType::Noop) {
      return false;
    }
    auto& cache = kit::vfx::VfxShaderCache::instance();
    return bgfx::isValid(cache.ensureProgram<kit::vfx::VfxProgramId::kMorphMaterial>()) &&
           bgfx::isValid(cache.ensureUniform(kit::vfx::VfxUniformId::kMorphBackdrop)) &&
           bgfx::isValid(cache.ensureUniform(kit::vfx::VfxUniformId::kMorphRects)) &&
           bgfx::isValid(cache.ensureUniform(kit::vfx::VfxUniformId::kMorphRadii)) &&
           bgfx::isValid(cache.ensureUniform(kit::vfx::VfxUniformId::kMorphTints)) &&
           bgfx::isValid(cache.ensureUniform(kit::vfx::VfxUniformId::kMorphViewport)) &&
           bgfx::isValid(cache.ensureUniform(kit::vfx::VfxUniformId::kMorphParams)) &&
           bgfx::isValid(cache.ensureUniform(kit::vfx::VfxUniformId::kMorphBackdropUv)) && cache.ensureQuad() &&
           bgfx::isValid(cache.ensureFallbackWhiteTexture());
  }

  void MorphMaterial::shutdown() noexcept {
    // Shared resources are owned by VfxShaderCache and released on graphics device shutdown.
  }

  bool MorphMaterial::draw(Canvas& canvas,
                           std::span<const MorphElement> elements,
                           MorphViewport viewport,
                           MorphOptions options,
                           bgfx::TextureHandle backdrop) noexcept {
    if (!DeviceResource::canAllocate() || !canvas.gpu().canSubmit() || elements.empty() ||
        elements.size() > kMaxElements || viewport.width == 0 || viewport.height == 0 ||
        canvas.width() != viewport.width || canvas.height() != viewport.height || !validOptions(options)) {
      return false;
    }
    if (!prepare()) {
      return false;
    }

    const bgfx::Caps* caps = bgfx::getCaps();
    const bool has_backdrop = bgfx::isValid(backdrop);
    const bgfx::FrameBufferHandle target = canvas.targetFramebuffer();
    if (has_backdrop && bgfx::isValid(target)) {
      // bgfx stores attachments contiguously, followed by invalid handles.
      const auto count = caps->limits.maxFBAttachments;
      for (uint8_t i = 0; i < count; ++i) {
        const auto attachment = bgfx::getTexture(target, i);
        if (!bgfx::isValid(attachment)) {
          break;
        }
        if (attachment.idx == backdrop.idx) {
          return false;
        }
      }
    }

    using UniformData = std::array<std::array<float, 4>, kMaxElements>;
    UniformData rects{};
    UniformData radii{};
    UniformData tints{};
    Bounds dirty{};
    for (std::size_t index = 0; index < elements.size(); ++index) {
      const MorphElement& element = elements[index];
      if (!element.isValid()) {
        return false;
      }
      const Bounds bounds = element.bounds;
      const Point center = bounds.center();
      rects[index] = {center.x, center.y, bounds.width * 0.5f, bounds.height * 0.5f};
      radii[index][0] = element.clampedRadius();
      tints[index] = {element.tint.rFloat(), element.tint.gFloat(), element.tint.bFloat(), element.tint.aFloat()};
      dirty = dirty.unionWith(bounds);
    }

    const float width = static_cast<float>(viewport.width);
    const float height = static_cast<float>(viewport.height);
    const Point origin = canvas.originOffset();
    const float scale = canvas.uiScale();
    const Bounds clip = canvas.currentClip();
    // Each smooth-min operation can extend the silhouette by at most k/4.
    const float pad = 1.0f + (options.smoothness_px * 0.25f) * static_cast<float>(elements.size() - 1);
    const float left =
        std::clamp(std::floor(std::max(dirty.left() - pad, (clip.left() - origin.x) * scale)), 0.0f, width);
    const float top =
        std::clamp(std::floor(std::max(dirty.top() - pad, (clip.top() - origin.y) * scale)), 0.0f, height);
    const float right =
        std::clamp(std::ceil(std::min(dirty.right() + pad, (clip.right() - origin.x) * scale)), 0.0f, width);
    const float bottom =
        std::clamp(std::ceil(std::min(dirty.bottom() + pad, (clip.bottom() - origin.y) * scale)), 0.0f, height);
    if (!(right > left && bottom > top) || clip.width <= 0.0f || clip.height <= 0.0f) {
      return false;
    }

    canvas.markDynamicContent();
    canvas.flushPendingBatches();
    auto& cache = kit::vfx::VfxShaderCache::instance();
    const auto count = static_cast<uint16_t>(elements.size());
    kit::vfx::FullscreenPass::setVec4Array(kit::vfx::VfxUniformId::kMorphRects, rects.data(), count);
    kit::vfx::FullscreenPass::setVec4Array(kit::vfx::VfxUniformId::kMorphRadii, radii.data(), count);
    kit::vfx::FullscreenPass::setVec4Array(kit::vfx::VfxUniformId::kMorphTints, tints.data(), count);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kMorphViewport, width,
                                      caps->originBottomLeft ? -height : height, static_cast<float>(count),
                                      has_backdrop ? 1.0f : 0.0f);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kMorphParams, options.smoothness_px,
                                      options.refraction_px, options.blur_sigma_px, options.rim_strength);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kMorphBackdropUv, options.backdrop_uv_scale.x,
                                      options.backdrop_uv_scale.y, options.backdrop_uv_offset.x,
                                      options.backdrop_uv_offset.y);
    kit::vfx::FullscreenPass::setTexture(0u, kit::vfx::VfxUniformId::kMorphBackdrop,
                                         has_backdrop ? backdrop : cache.ensureFallbackWhiteTexture());
    bgfx::setScissor(static_cast<uint16_t>(left), static_cast<uint16_t>(top), static_cast<uint16_t>(right - left),
                     static_cast<uint16_t>(bottom - top));
    const auto mask = canvas.activeMaskMode();
    bgfx::setStencil(makeStencilState(mask, canvas.activeMaskRef()));
    return kit::vfx::FullscreenPass::submit(canvas.uiViewId(), kit::vfx::VfxProgramId::kMorphMaterial,
                                            makeDrawState(BlendMode::Premultiplied, mask));
  }

  bool MorphMaterial::drawWidget(Canvas& canvas,
                                 Bounds logical_bounds,
                                 float corner_radius,
                                 Color tint,
                                 MorphOptions options,
                                 float hover,
                                 float press) noexcept {
    const float scale = canvas.uiScale();
    if (!(scale > 0.0f) || logical_bounds.width <= 0.0f || logical_bounds.height <= 0.0f) {
      return false;
    }
    const Point origin = canvas.originOffset();
    const Bounds phys((logical_bounds.x - origin.x) * scale, (logical_bounds.y - origin.y) * scale,
                      logical_bounds.width * scale, logical_bounds.height * scale);
    const float hover_clamped = std::clamp(hover, 0.0f, 1.0f);
    const float press_clamped = std::clamp(press, 0.0f, 1.0f);
    const float alpha_boost = 0.06f * hover_clamped + 0.12f * press_clamped;
    const Color adjusted_tint = tint.withAlpha(std::clamp(tint.aFloat() + alpha_boost, 0.0f, 1.0f));
    options.smoothness_px = 0.0f;
    options.refraction_px *= scale;
    options.blur_sigma_px *= scale;
    options.rim_strength = std::clamp(options.rim_strength + 0.12f * hover_clamped + 0.18f * press_clamped, 0.0f, 1.0f);
    options.backdrop_uv_scale = canvas.backdropUvScale();
    options.backdrop_uv_offset = canvas.backdropUvOffset();
    const MorphElement elem{phys, std::max(0.0f, corner_radius) * scale, adjusted_tint};
    const MorphViewport vp{canvas.width(), canvas.height()};
    return draw(canvas, std::span<const MorphElement>(&elem, 1u), vp, options, canvas.backdropTexture());
  }

}  // namespace reflet
