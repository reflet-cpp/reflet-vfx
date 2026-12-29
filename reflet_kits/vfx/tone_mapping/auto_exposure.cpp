#include <reflet_kits/vfx/tone_mapping/auto_exposure.h>

#include <reflet_kits/vfx/vfx_shader_cache.h>
#include <reflet_shaders.h>

#include <algorithm>
#include <cmath>

namespace reflet {

  bool AutoExposure::prepare(const ShaderCache& cache,
                             uint16_t source_width,
                             uint16_t source_height,
                             AutoExposureConfig config) noexcept {
    if (source_width == 0 || source_height == 0 || !DeviceResource::canAllocate()) {
      return false;
    }
    if (prepared_ && !DeviceResource::isCurrent(device_generation_)) {
      shutdown();
    }
    if (!kit::vfx::isNoopRenderer()) {
      if (!lum_init_pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::luminance_init) ||
          !exposure_adapt_pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::exposure_adapt)) {
        return false;
      }
    }

    config_ = config;
    if (prepared_ && source_width_ == source_width && source_height_ == source_height && lum_init_target_.isValid() &&
        exposure_ping_pong_.isValid()) {
      return true;
    }

    // Cap luminance init target to <= 64x64 (preserving aspect) for 16-64x lower mobile VRAM & bandwidth.
    constexpr uint16_t kMaxInitDim = 64u;
    const uint16_t half_w = std::max<uint16_t>(1u, static_cast<uint16_t>(source_width / 2u));
    const uint16_t half_h = std::max<uint16_t>(1u, static_cast<uint16_t>(source_height / 2u));
    uint16_t init_w = half_w;
    uint16_t init_h = half_h;
    const uint16_t max_half = std::max(half_w, half_h);
    if (max_half > kMaxInitDim) {
      const float s = static_cast<float>(kMaxInitDim) / static_cast<float>(max_half);
      init_w = std::max<uint16_t>(1u, static_cast<uint16_t>(std::round(static_cast<float>(half_w) * s)));
      init_h = std::max<uint16_t>(1u, static_cast<uint16_t>(std::round(static_cast<float>(half_h) * s)));
    }
    if (!lum_init_target_.ensureValid(init_w, init_h, bgfx::TextureFormat::RGBA8, kit::vfx::kVfxRtFlags) ||
        !exposure_ping_pong_.ensure(1, 1, bgfx::TextureFormat::RGBA8, kit::vfx::kVfxRtFlags)) {
      releaseTargets();
      return false;
    }

    downsampler_.setFilter(DownsampleFilter::Bilinear);
    if (init_w > 1u || init_h > 1u) {
      if (!downsampler_.prepare(cache, init_w, init_h, 1, 1, bgfx::TextureFormat::RGBA8)) {
        releaseTargets();
        return false;
      }
    } else {
      downsampler_.releaseTargets();
    }

    cache_lease_.acquire();
    device_generation_ = DeviceResource::currentGeneration();
    device_guard_.attach<&AutoExposure::shutdown>(this);
    source_width_ = source_width;
    source_height_ = source_height;
    prepared_ = true;
    has_history_ = false;
    pacer_.reset();
    return true;
  }

  bgfx::TextureHandle AutoExposure::process(bgfx::ViewId first_view,
                                            bgfx::TextureHandle source,
                                            float dt_seconds) noexcept {
    last_skipped_ = false;
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!isPrepared() || !DeviceResource::canAllocate() || !bgfx::isValid(source) || !caps ||
        static_cast<uint32_t>(first_view) + passCount() > caps->limits.maxViews) [[unlikely]] {
      return BGFX_INVALID_HANDLE;
    }
    if (pacer_.updateIntervalFrames() > 1u && !pacer_.step().should_update && has_history_) {
      last_skipped_ = true;
      return exposureTexture();
    }

    const float range = std::max(0.25f, config_.max_log_luminance - config_.min_log_luminance);

    // 1. Convert RGB -> normalized log2 luminance at capped <= 64x64 resolution.
    kit::vfx::FullscreenPass::setupView(first_view, lum_init_target_.handle(), lum_init_target_.width(),
                                        lum_init_target_.height());
    if (!kit::vfx::isNoopRenderer()) {
      if (!lum_init_pipeline_.isValid()) {
        return BGFX_INVALID_HANDLE;
      }
      const kit::vfx::shaders::LuminanceInitParams lum_params{
          .exposure_params = {config_.min_log_luminance, 1.0f / range, 0.0f, 0.0f},
      };
      lum_init_pipeline_.encode(first_view)
          .texture(kit::vfx::shaders::LuminanceInitSampler::s_src_tex, source, kit::vfx::kVfxSamplerFlags)
          .params(lum_params)
          .drawFullscreen();
    }

    // 2. Downsample log-luminance down to 1x1.
    bgfx::TextureHandle avg_lum_1x1 = lum_init_target_.texture();
    const bgfx::ViewId ds_view = static_cast<bgfx::ViewId>(first_view + 1u);
    if (downsampler_.isPrepared()) {
      avg_lum_1x1 = downsampler_.process(ds_view, avg_lum_1x1);
      if (!bgfx::isValid(avg_lum_1x1)) {
        return BGFX_INVALID_HANDLE;
      }
    }

    // 3. Temporal exponential adaptation into 1x1 ping-pong target.
    const bgfx::ViewId adapt_view = static_cast<bgfx::ViewId>(ds_view + downsampler_.levels());
    const float adapt_factor =
        has_history_ ? std::clamp(1.0f - std::exp(-std::max(0.0f, dt_seconds) * config_.adaptation_speed), 0.0f, 1.0f)
                     : 1.0f;

    kit::vfx::FullscreenPass::setupView(adapt_view, exposure_ping_pong_.writeFramebuffer(), 1u, 1u);
    if (!kit::vfx::isNoopRenderer()) {
      if (!exposure_adapt_pipeline_.isValid()) {
        return BGFX_INVALID_HANDLE;
      }
      const kit::vfx::shaders::ExposureAdaptParams adapt_params{
          .exposure_adapt = {config_.min_log_luminance, range, adapt_factor, config_.key_value},
      };
      exposure_adapt_pipeline_.encode(adapt_view)
          .texture(kit::vfx::shaders::ExposureAdaptSampler::s_lum_tex, avg_lum_1x1, kit::vfx::kVfxSamplerFlags)
          .texture(kit::vfx::shaders::ExposureAdaptSampler::s_prev_exp_tex, exposure_ping_pong_.readTexture(),
                   kit::vfx::kVfxSamplerFlags)
          .params(adapt_params)
          .drawFullscreen();
    }

    exposure_ping_pong_.swap();
    has_history_ = true;
    return exposure_ping_pong_.readTexture();
  }

  void AutoExposure::releaseTargets() noexcept {
    lum_init_target_.destroy();
    downsampler_.releaseTargets();
    exposure_ping_pong_.destroy();
    source_width_ = 0;
    source_height_ = 0;
    prepared_ = false;
    has_history_ = false;
    pacer_.reset();
  }

  void AutoExposure::shutdown() noexcept {
    device_guard_.detach();
    lum_init_pipeline_.destroy();
    exposure_adapt_pipeline_.destroy();
    releaseTargets();
    downsampler_.shutdown();
    device_generation_ = 0u;
    cache_lease_.release();
  }

}  // namespace reflet
