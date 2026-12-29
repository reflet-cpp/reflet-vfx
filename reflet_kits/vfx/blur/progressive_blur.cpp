#include <reflet_kits/vfx/blur/progressive_blur.h>
#include <reflet_kits/vfx/vfx_kit.h>

#include <algorithm>
#include <cmath>

namespace reflet {

  namespace {

    [[nodiscard]] ProgressiveBlurConfig normalizeProgressiveConfig(ProgressiveBlurConfig cfg) noexcept {
      cfg.uniform_mode = false;
      cfg.enabled = true;
      return cfg;
    }

  }  // namespace

  ProgressiveBlur::ProgressiveBlur(float max_radius) noexcept
      : blur_engine_(std::isfinite(max_radius) ? std::max(0.0f, max_radius) : 0.0f) {
    options_.max_radius = std::isfinite(max_radius) ? std::max(0.0f, max_radius) : 0.0f;
    options_.config.enabled = true;
    options_.config.uniform_mode = false;
  }

  float ProgressiveBlur::effectiveMaxRadius(const ProgressiveBlurOptions& options) noexcept {
    if (!std::isfinite(options.max_radius) || options.max_radius <= kMinEffectiveRadiusPx) {
      return 0.0f;
    }
    if (options.config.stop_count > 0u) {
      const float stop_max = options.config.maxIntensity();
      if (!std::isfinite(stop_max) || stop_max <= kMinEffectiveRadiusPx) {
        return 0.0f;
      }
      return std::max(options.max_radius, stop_max);
    }
    return options.max_radius;
  }

  BlurOptions ProgressiveBlur::toBlurOptions(const ProgressiveBlurOptions& options) noexcept {
    BlurOptions out{};
    out.type = options.type;
    out.radius = std::isfinite(options.max_radius) ? std::max(0.0f, options.max_radius) : 0.0f;
    out.sample_step = options.sample_step;
    out.downsample_levels = options.downsample_levels;
    out.use_compute = options.use_compute;
    out.quality = options.quality;
    out.format = options.format;
    out.opaque_backdrop = options.opaque_backdrop;
    out.precision = options.precision;
    out.update_interval_frames = std::max<uint8_t>(1u, options.update_interval_frames);
    out.progressive = normalizeProgressiveConfig(options.config);
    return out;
  }

  bool ProgressiveBlur::prepare(uint16_t width,
                                uint16_t height,
                                const ShaderCache& cache,
                                const ProgressiveBlurOptions& options,
                                bool texture_output) noexcept {
    if (effectiveMaxRadius(options) <= kMinEffectiveRadiusPx) {
      last_rejected_ = true;
      return false;
    }
    kit::vfx::ensureVfxKitAutoRegistered();
    ProgressiveBlurOptions normalized = options;
    normalized.max_radius = std::max(0.0f, normalized.max_radius);
    normalized.config = normalizeProgressiveConfig(normalized.config);
    const BlurOptions blur_opts = toBlurOptions(normalized);
    if (!blur_engine_.prepare(width, height, cache, blur_opts, texture_output)) {
      last_rejected_ = true;
      return false;
    }
    options_ = normalized;
    texture_output_ = texture_output;
    last_rejected_ = false;
    markDirty();
    return true;
  }

  void ProgressiveBlur::shutdown() noexcept {
    blur_engine_.shutdown();
    texture_output_ = false;
    last_rejected_ = false;
    markDirty();
  }

  bool ProgressiveBlur::resize(uint16_t width, uint16_t height) noexcept {
    const bool ok = blur_engine_.resize(width, height);
    if (ok) {
      markDirty();
    }
    return ok;
  }

  void ProgressiveBlur::releaseTargets() noexcept {
    blur_engine_.releaseTargets();
    markDirty();
  }

  void ProgressiveBlur::setConfig(const ProgressiveBlurConfig& config) noexcept {
    const ProgressiveBlurConfig normalized = normalizeProgressiveConfig(config);
    if (options_.config == normalized) {
      return;
    }
    options_.config = normalized;
    blur_engine_.setProgressive(normalized);
    markDirty();
  }

  void ProgressiveBlur::setMaxRadius(float radius) noexcept {
    const float clamped = std::isfinite(radius) ? std::max(0.0f, radius) : 0.0f;
    if (options_.max_radius == clamped) {
      return;
    }
    options_.max_radius = clamped;
    blur_engine_.setRadius(clamped);
    markDirty();
  }

  void ProgressiveBlur::setQuality(BlurQuality quality) noexcept {
    if (options_.quality == quality) {
      return;
    }
    options_.quality = quality;
    blur_engine_.setQuality(quality);
    markDirty();
  }

  void ProgressiveBlur::setTransientPool(TransientTargetPoolBase* pool) noexcept {
    blur_engine_.setTransientPool(pool);
  }

  bool ProgressiveBlur::canReusePrepared(uint16_t width,
                                         uint16_t height,
                                         const ShaderCache& cache,
                                         const ProgressiveBlurOptions& options,
                                         bool texture_output) const noexcept {
    if (effectiveMaxRadius(options) <= kMinEffectiveRadiusPx) {
      return false;
    }
    return blur_engine_.canReusePrepared(width, height, cache, toBlurOptions(options), texture_output);
  }

  bool ProgressiveBlur::apply(bgfx::ViewId first_view,
                              bgfx::TextureHandle source,
                              uint16_t src_w,
                              uint16_t src_h,
                              bgfx::FrameBufferHandle target_fb,
                              const Bounds* roi) noexcept {
    if (effectiveMaxRadius(options_) <= kMinEffectiveRadiusPx) {
      last_rejected_ = true;
      return false;
    }
    const bool ok = blur_engine_.applyPreparedToTarget(first_view, source, src_w, src_h, target_fb, roi);
    last_rejected_ = !ok;
    return ok;
  }

  bool ProgressiveBlur::applyToTarget(bgfx::ViewId first_view,
                                      bgfx::TextureHandle input_tex,
                                      uint16_t w,
                                      uint16_t h,
                                      uint16_t src_w,
                                      uint16_t src_h,
                                      bgfx::FrameBufferHandle target_fb,
                                      const Bounds* roi,
                                      const PostEffectParams& params,
                                      const ShaderCache& cache) noexcept {
    ProgressiveBlurOptions eff = options_;
    eff.max_radius = std::isfinite(params.p[0]) ? std::max(0.0f, params.p[0]) : 0.0f;
    if (params.user_data != nullptr && params.p[2] > 0.5f) {
      eff.config = *static_cast<const ProgressiveBlurConfig*>(params.user_data);
    }
    eff.config = normalizeProgressiveConfig(eff.config);
    if (effectiveMaxRadius(eff) <= kMinEffectiveRadiusPx) {
      last_rejected_ = true;
      return false;
    }
    const uint16_t eff_src_w = src_w > 0u ? src_w : w;
    const uint16_t eff_src_h = src_h > 0u ? src_h : h;
    if (eff_src_w != w || eff_src_h != h) {
      eff.downsample_levels = 0u;
    }
    const BlurOptions blur_opts = toBlurOptions(eff);
    if (!blur_engine_.canReusePrepared(w, h, cache, blur_opts, false)) {
      if (!blur_engine_.prepare(w, h, cache, blur_opts, false)) {
        last_rejected_ = true;
        return false;
      }
      options_ = eff;
      texture_output_ = false;
      markDirty();
    }
    PostEffectParams forwarded = params;
    forwarded.p[0] = eff.max_radius;
    forwarded.p[2] = 1.0f;
    forwarded.user_data = &eff.config;
    const bool ok =
        blur_engine_.applyToTarget(first_view, input_tex, w, h, eff_src_w, eff_src_h, target_fb, roi, forwarded, cache);
    last_rejected_ = !ok;
    return ok;
  }

  void ProgressiveBlur::applyPreparedBackdrop(BackdropFilterRequest& request) noexcept {
    applyPreparedBackdrop(request, options_);
  }

  void ProgressiveBlur::applyPreparedBackdrop(BackdropFilterRequest& request,
                                              const ProgressiveBlurOptions& options) noexcept {
    if (request.handled || effectiveMaxRadius(options) <= kMinEffectiveRadiusPx) {
      last_rejected_ = true;
      return;
    }
    const BlurOptions blur_opts = toBlurOptions(options);
    blur_engine_.applyPreparedBackdrop(request, blur_opts);
    last_rejected_ = !request.handled;
  }

  int ProgressiveBlur::preprocess(Region* region, int submit_pass) {
    if (effectiveMaxRadius(options_) <= kMinEffectiveRadiusPx) {
      return submit_pass;
    }
    return blur_engine_.preprocess(region, submit_pass);
  }

  float ProgressiveBlur::padding() const noexcept {
    if (effectiveMaxRadius(options_) <= kMinEffectiveRadiusPx) {
      return 0.0f;
    }
    return blur_engine_.padding();
  }

  bgfx::TextureHandle ProgressiveBlur::applyEffect(bgfx::ViewId& next_view,
                                                   bgfx::TextureHandle input_tex,
                                                   uint16_t w,
                                                   uint16_t h,
                                                   const ShaderCache& cache) noexcept {
    if (effectiveMaxRadius(options_) <= kMinEffectiveRadiusPx) {
      last_rejected_ = true;
      return BGFX_INVALID_HANDLE;
    }
    const BlurOptions blur_opts = toBlurOptions(options_);
    if (!blur_engine_.canReusePrepared(w, h, cache, blur_opts, true)) {
      if (!blur_engine_.prepare(w, h, cache, blur_opts, true)) {
        last_rejected_ = true;
        return BGFX_INVALID_HANDLE;
      }
      texture_output_ = true;
    }
    const bgfx::TextureHandle out = blur_engine_.applyEffect(next_view, input_tex, w, h, cache);
    last_rejected_ = !bgfx::isValid(out);
    return out;
  }

  uint8_t ProgressiveBlur::effectPassCount() const noexcept {
    if (effectiveMaxRadius(options_) <= kMinEffectiveRadiusPx) {
      return 0u;
    }
    return blur_engine_.effectPassCount();
  }

  uint64_t ProgressiveBlur::filterRevision() const noexcept {
    return RenderNode::revision() + blur_engine_.filterRevision();
  }

  EffectRequirements ProgressiveBlur::requirementsForTarget(bool opaque_dest) const noexcept {
    static_cast<void>(opaque_dest);
    if (effectiveMaxRadius(options_) <= kMinEffectiveRadiusPx) {
      return EffectRequirements::localColorOp();
    }
    const BlurOptions eff = toBlurOptions(options_);
    const bool allows_remap = (eff.type == BlurType::DualKawase || eff.type == BlurType::Frosted) &&
                              eff.downsample_levels == 0u && !blur_engine_.isComputeActive();
    return EffectRequirements::backdropBlur(Blur::computeTotalSampleHaloPx(eff), /*needs_sharp_at_final=*/true,
                                            blur_engine_.passCount(texture_output_), allows_remap);
  }

  bgfx::TextureHandle ProgressiveBlur::evaluate(RenderNodeContext& ctx) noexcept {
    if (effectiveMaxRadius(options_) <= kMinEffectiveRadiusPx) {
      last_rejected_ = true;
      return BGFX_INVALID_HANDLE;
    }
    const bgfx::TextureHandle out = blur_engine_.evaluate(ctx);
    last_rejected_ = !bgfx::isValid(out);
    return out;
  }

  uint8_t ProgressiveBlur::viewCount() const noexcept {
    if (effectiveMaxRadius(options_) <= kMinEffectiveRadiusPx) {
      return 0u;
    }
    return blur_engine_.viewCount();
  }

  uint8_t ProgressiveBlur::lastViewsConsumed() const noexcept {
    return last_rejected_ ? 0u : blur_engine_.lastViewsConsumed();
  }

}  // namespace reflet
