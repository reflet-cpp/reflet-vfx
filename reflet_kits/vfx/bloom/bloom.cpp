#include <reflet_kits/vfx/bloom/bloom.h>

#include <reflet_graphics/vector/shapes.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <array>
#include <utility>

namespace reflet {

  Bloom::Bloom(Bloom&& other) noexcept {
    *this = std::move(other);
  }

  Bloom& Bloom::operator=(Bloom&& other) noexcept {
    if (this != &other) {
      shutdown();
      other.device_guard_.detach();
      downsampler_ = std::move(other.downsampler_);
      upsampler_ = std::move(other.upsampler_);
      device_generation_ = std::exchange(other.device_generation_, 0u);
      pacer_ = other.pacer_;
      last_source_ = std::exchange(other.last_source_, bgfx::TextureHandle{bgfx::kInvalidHandle});
      format_ = std::exchange(other.format_, bgfx::TextureFormat::RGBA8);
      threshold_ = std::exchange(other.threshold_, 1.0f);
      intensity_ = std::exchange(other.intensity_, 0.35f);
      width_ = std::exchange(other.width_, 0);
      height_ = std::exchange(other.height_, 0);
      mip_levels_ = std::exchange(other.mip_levels_, 0);
      prepared_ = std::exchange(other.prepared_, false);
      has_cached_output_ = std::exchange(other.has_cached_output_, false);
      if (prepared_) {
        device_guard_.attach<&Bloom::shutdown>(this);
      }
    }
    return *this;
  }

  bool Bloom::prepare(const ShaderCache& cache,
                      uint16_t width,
                      uint16_t height,
                      uint8_t mip_levels,
                      float threshold,
                      float intensity,
                      bgfx::TextureFormat::Enum format) noexcept {
    if (width == 0 || height == 0 || mip_levels == 0 || mip_levels > kMaxMipLevels || !DeviceResource::canAllocate()) {
      return false;
    }
    if (prepared_ && !DeviceResource::isCurrent(device_generation_)) {
      shutdown();
    }

    threshold_ = threshold;
    intensity_ = intensity;

    const bgfx::TextureFormat::Enum resolved_format = kit::vfx::resolveVfxTargetFormat(format);
    if (resolved_format == bgfx::TextureFormat::Unknown) {
      return false;
    }
    if (prepared_ && width_ == width && height_ == height && mip_levels_ == mip_levels && format_ == resolved_format &&
        downsampler_.isPrepared() && upsampler_.isPrepared()) {
      downsampler_.setKarisThreshold(threshold_);
      upsampler_.setBlendMode(UpsampleBlend::Additive);
      upsampler_.setBlendWeight(intensity_);
      return true;
    }

    downsampler_.setFilter(DownsampleFilter::KarisAverage);
    downsampler_.setKarisThreshold(threshold_);
    if (!downsampler_.prepare(cache, width, height, mip_levels, format)) {
      releaseTargets();
      return false;
    }

    upsampler_.setBlendMode(UpsampleBlend::Additive);
    upsampler_.setBlendWeight(intensity_);
    if (!upsampler_.prepare(cache, width, height, mip_levels, downsampler_.format())) {
      releaseTargets();
      return false;
    }

    device_generation_ = DeviceResource::currentGeneration();
    device_guard_.attach<&Bloom::shutdown>(this);
    format_ = downsampler_.format();
    width_ = width;
    height_ = height;
    mip_levels_ = mip_levels;
    prepared_ = true;
    has_cached_output_ = false;
    last_source_ = BGFX_INVALID_HANDLE;
    pacer_.reset();
    return true;
  }

  bgfx::TextureHandle Bloom::process(bgfx::ViewId first_view, bgfx::TextureHandle source, const Bounds* roi) noexcept {
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!isPrepared() || !DeviceResource::canAllocate() || !bgfx::isValid(source) || !caps ||
        static_cast<uint32_t>(first_view) + viewCount() > caps->limits.maxViews) [[unlikely]] {
      return BGFX_INVALID_HANDLE;
    }

    if (pacer_.updateIntervalFrames() > 1u && has_cached_output_ && source.idx == last_source_.idx &&
        !pacer_.step().should_update) {
      return outputTexture();
    }

    const bgfx::TextureHandle coarsest = downsampler_.process(first_view, source);
    if (!bgfx::isValid(coarsest)) {
      return BGFX_INVALID_HANDLE;
    }

    const auto up_view = static_cast<bgfx::ViewId>(first_view + downsampler_.levels());
    std::array<bgfx::TextureHandle, kMaxMipLevels> detail_levels{};
    const uint8_t levels = downsampler_.levels();
    detail_levels[0] = source;
    for (uint8_t i = 1; i < levels; ++i) {
      detail_levels[i] = downsampler_.levelTexture(static_cast<uint8_t>(i - 1u));
    }
    const bgfx::TextureHandle out = upsampler_.processPyramid(up_view, coarsest, downsampler_.width(),
                                                              downsampler_.height(), detail_levels.data(), levels, roi);
    if (bgfx::isValid(out)) {
      last_source_ = source;
      has_cached_output_ = true;
    }
    return out;
  }

  void Bloom::releaseTargets() noexcept {
    downsampler_.releaseTargets();
    upsampler_.releaseTargets();
    width_ = 0;
    height_ = 0;
    mip_levels_ = 0;
    prepared_ = false;
    has_cached_output_ = false;
    last_source_ = BGFX_INVALID_HANDLE;
    pacer_.reset();
  }

  void Bloom::shutdown() noexcept {
    device_guard_.detach();
    releaseTargets();
    downsampler_.shutdown();
    upsampler_.shutdown();
    device_generation_ = 0u;
  }

}  // namespace reflet
