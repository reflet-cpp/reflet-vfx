#include <reflet_kits/vfx/materials/morph_material.h>

#include <reflet_graphics/canvas/canvas.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/batching/shape_batcher.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>
#include <reflet_shaders.h>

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

    [[nodiscard]] bool sameOptions(const MorphOptions& a, const MorphOptions& b) noexcept {
      return a.smoothness_px == b.smoothness_px && a.refraction_px == b.refraction_px &&
             a.blur_sigma_px == b.blur_sigma_px && a.rim_strength == b.rim_strength &&
             a.backdrop_uv_scale.x == b.backdrop_uv_scale.x && a.backdrop_uv_scale.y == b.backdrop_uv_scale.y &&
             a.backdrop_uv_offset.x == b.backdrop_uv_offset.x && a.backdrop_uv_offset.y == b.backdrop_uv_offset.y;
    }

    [[nodiscard]] bool sameElements(std::span<const MorphElement> a,
                                    const std::array<MorphElement, MorphMaterial::kMaxElements>& b,
                                    std::size_t b_count) noexcept {
      if (a.size() != b_count) {
        return false;
      }
      for (std::size_t i = 0u; i < a.size(); ++i) {
        if (a[i].bounds.x != b[i].bounds.x || a[i].bounds.y != b[i].bounds.y ||
            a[i].bounds.width != b[i].bounds.width || a[i].bounds.height != b[i].bounds.height ||
            a[i].radius_px != b[i].radius_px || a[i].tint.value != b[i].tint.value) {
          return false;
        }
      }
      return true;
    }

  }  // namespace

  bool MorphMaterial::prepare() noexcept {
    if (!DeviceResource::canAllocate() || !bgfx::getCaps() || kit::vfx::isNoopRenderer()) {
      prepared_ = false;
      prepared_gen_ = 0u;
      return false;
    }
    const uint64_t gen = DeviceResource::currentGeneration();
    if (prepared_ && prepared_gen_ == gen && pipeline_.isValid()) {
      return true;
    }
    ++prepare_lookup_count_;
    auto& cache = kit::vfx::VfxShaderCache::instance();
    const bool ok = pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::morph_material) &&
                    bgfx::isValid(cache.ensureFallbackWhiteTexture());
    prepared_ = ok;
    prepared_gen_ = ok ? gen : 0u;
    return ok;
  }

  void MorphMaterial::shutdown() noexcept {
    pipeline_.destroy();
    prepared_ = false;
    prepared_gen_ = 0u;
    has_last_draw_ = false;
    last_count_ = 0u;
    last_backdrop_ = BGFX_INVALID_HANDLE;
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
    if (has_backdrop && canvas.isTargetAttachment(backdrop)) {
      return false;
    }

    kit::vfx::shaders::MorphMaterialParams params{};
    Bounds dirty{};
    for (std::size_t index = 0; index < elements.size(); ++index) {
      const MorphElement& element = elements[index];
      if (!element.isValid()) {
        return false;
      }
      const Bounds bounds = element.bounds;
      const Point center = bounds.center();
      params.morph_rects[index] = {center.x, center.y, bounds.width * 0.5f, bounds.height * 0.5f};
      params.morph_radii[index] = {element.clampedRadius(), 0.0f, 0.0f, 0.0f};
      params.morph_tints[index] = gpu::Vec4f::fromColor(element.tint);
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

    const bool unchanged = has_last_draw_ && last_viewport_.width == viewport.width &&
                           last_viewport_.height == viewport.height && last_backdrop_.idx == backdrop.idx &&
                           sameOptions(last_options_, options) && sameElements(elements, last_elements_, last_count_);
    if (!unchanged) {
      // Only mark the parent Auto subtree dynamic when morph inputs actually change (U08).
      canvas.markDynamicContent();
    }
    canvas.flushPendingBatches();
    auto& cache = kit::vfx::VfxShaderCache::instance();
    const auto count = static_cast<float>(elements.size());
    params.morph_viewport = {width, caps->originBottomLeft ? -height : height, count, has_backdrop ? 1.0f : 0.0f};
    params.morph_params = {options.smoothness_px, options.refraction_px, options.blur_sigma_px, options.rim_strength};
    params.morph_backdrop_uv = {options.backdrop_uv_scale.x, options.backdrop_uv_scale.y, options.backdrop_uv_offset.x,
                                options.backdrop_uv_offset.y};

    const auto view = canvas.scissoredView(static_cast<uint16_t>(left), static_cast<uint16_t>(top),
                                           static_cast<uint16_t>(right - left), static_cast<uint16_t>(bottom - top));
    const auto mask = canvas.activeMaskMode();
    const bool can_submit = pipeline_.isValid() && pipeline_.fullscreenQuad().isValid();
    if (can_submit) {
      pipeline_.encode(view)
          .texture(kit::vfx::shaders::MorphMaterialSampler::s_morph_backdrop,
                   has_backdrop ? backdrop : cache.ensureFallbackWhiteTexture(), kit::vfx::kVfxSamplerFlags)
          .params(params)
          .stencil(makeStencilState(mask, canvas.activeMaskRef()))
          .state(makeDrawState(BlendMode::Premultiplied, mask))
          .drawFullscreen();
      ++draw_submit_count_;
      last_count_ = elements.size();
      for (std::size_t i = 0u; i < elements.size(); ++i) {
        last_elements_[i] = elements[i];
      }
      last_options_ = options;
      last_viewport_ = viewport;
      last_backdrop_ = backdrop;
      has_last_draw_ = true;
    }
    return can_submit;
  }

  bool MorphMaterial::drawBatch(Canvas& canvas,
                                std::span<const MorphElement> elements,
                                MorphViewport viewport,
                                MorphOptions options,
                                bgfx::TextureHandle backdrop) noexcept {
    if (elements.empty()) {
      return false;
    }
    if (options.smoothness_px > 0.0f) {
      // Smooth-min SDF silhouette union cannot be split across draws without changing the shape.
      return draw(canvas, elements, viewport, options, backdrop);
    }
    bool all_ok = true;
    for (std::size_t offset = 0u; offset < elements.size(); offset += kMaxElements) {
      const std::size_t chunk_n = std::min<std::size_t>(kMaxElements, elements.size() - offset);
      if (!draw(canvas, elements.subspan(offset, chunk_n), viewport, options, backdrop)) {
        all_ok = false;
      }
    }
    return all_ok;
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
    // Bound the outer ring in fs_morph_material, refraction, UV clamping and bilinear taps.
    const float pad = std::abs(options.refraction_px) + 1.93f * std::abs(options.blur_sigma_px) +
                      0.001f * std::max(vp.width, vp.height) + 2.0f;
    const bool identity = options.backdrop_uv_scale.x == 1 && options.backdrop_uv_scale.y == 1 &&
                          options.backdrop_uv_offset.x == 0 && options.backdrop_uv_offset.y == 0;
    const auto backdrop = canvas.backdropTexture(identity ? phys.expanded(pad, pad) : Bounds{});
    return draw(canvas, std::span<const MorphElement>(&elem, 1u), vp, options, backdrop);
  }

}  // namespace reflet
