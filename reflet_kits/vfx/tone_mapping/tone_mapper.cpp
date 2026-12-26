#include <reflet_kits/vfx/tone_mapping/tone_mapper.h>

#include <reflet_graphics/vector/shapes.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <cmath>
#include <utility>

namespace reflet {

  ToneMapper::ToneMapper(ToneMapper&& other) noexcept {
    *this = std::move(other);
  }

  ToneMapper& ToneMapper::operator=(ToneMapper&& other) noexcept {
    if (this != &other) {
      shutdown();
      other.device_guard_.detach();
      target_ = std::move(other.target_);
      cache_lease_ = std::move(other.cache_lease_);
      device_generation_ = std::exchange(other.device_generation_, 0u);
      format_ = std::exchange(other.format_, bgfx::TextureFormat::RGBA8);
      mode_ = std::exchange(other.mode_, ToneMapMode::KhronosPbrNeutral);
      exposure_bias_ = std::exchange(other.exposure_bias_, 0.0f);
      width_ = std::exchange(other.width_, 0);
      height_ = std::exchange(other.height_, 0);
      gamma_encode_ = std::exchange(other.gamma_encode_, true);
      prepared_ = std::exchange(other.prepared_, false);
      if (prepared_) {
        device_guard_.attach<&ToneMapper::shutdown>(this);
      }
    }
    return *this;
  }

  bool ToneMapper::prepare([[maybe_unused]] const ShaderCache& cache,
                           uint16_t width,
                           uint16_t height,
                           ToneMapMode mode,
                           bgfx::TextureFormat::Enum format) noexcept {
    if (width == 0 || height == 0 || !DeviceResource::canAllocate()) {
      return false;
    }
    if (prepared_ && !DeviceResource::isCurrent(device_generation_)) {
      shutdown();
    }
    if (!bgfx::isValid(kit::vfx::VfxShaderCache::instance().ensureProgram<kit::vfx::VfxProgramId::kToneMap>()) ||
        !kit::vfx::VfxShaderCache::instance().ensureQuad()) {
      return false;
    }

    const bgfx::TextureFormat::Enum resolved = kit::vfx::resolveVfxTargetFormat(format);
    if (resolved == bgfx::TextureFormat::Unknown) {
      return false;
    }
    mode_ = mode;
    if (prepared_ && width_ == width && height_ == height && format_ == resolved && target_.isValid()) {
      return true;
    }

    if (target_.width() != width || target_.height() != height || format_ != resolved || !target_.isValid()) {
      target_.destroy();
      if (!target_.ensure(width, height, resolved, kit::vfx::kVfxRtFlags) && !target_.isValid()) {
        releaseTargets();
        return false;
      }
    }

    cache_lease_.acquire();
    device_generation_ = DeviceResource::currentGeneration();
    device_guard_.attach<&ToneMapper::shutdown>(this);
    format_ = resolved;
    width_ = width;
    height_ = height;
    prepared_ = true;
    return true;
  }

  bgfx::TextureHandle ToneMapper::process(bgfx::ViewId view,
                                          bgfx::TextureHandle source,
                                          bgfx::TextureHandle exposure_tex,
                                          bgfx::FrameBufferHandle target_fb,
                                          const Bounds* roi) noexcept {
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!isPrepared() || !DeviceResource::canAllocate() || !bgfx::isValid(source) || !caps ||
        static_cast<uint32_t>(view) >= caps->limits.maxViews) [[unlikely]] {
      return BGFX_INVALID_HANDLE;
    }

    const bgfx::FrameBufferHandle dst_fb = bgfx::isValid(target_fb) ? target_fb : target_.handle();
    if (!kit::vfx::FullscreenPass::setupViewWithRoi(view, dst_fb, width_, height_, roi)) {
      return bgfx::isValid(target_fb) ? bgfx::getTexture(target_fb) : target_.texture();
    }

    const bool has_exposure = bgfx::isValid(exposure_tex);
    kit::vfx::FullscreenPass::setTexture(0u, kit::vfx::VfxUniformId::kSrcTex, source);
    if (has_exposure) {
      kit::vfx::FullscreenPass::setTexture(1u, kit::vfx::VfxUniformId::kExposureTex, exposure_tex);
    }
    const float exposure_linear = std::pow(2.0f, exposure_bias_);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kTonemapParams, static_cast<float>(mode_),
                                      exposure_linear, has_exposure ? 1.0f : 0.0f, gamma_encode_ ? 1.0f : 0.0f);
    if (!kit::vfx::FullscreenPass::submit<kit::vfx::VfxProgramId::kToneMap>(view)) {
      return BGFX_INVALID_HANDLE;
    }

    return bgfx::isValid(target_fb) ? bgfx::getTexture(target_fb) : target_.texture();
  }

  void ToneMapper::releaseTargets() noexcept {
    target_.destroy();
    width_ = 0;
    height_ = 0;
    prepared_ = false;
  }

  void ToneMapper::shutdown() noexcept {
    device_guard_.detach();
    releaseTargets();
    device_generation_ = 0u;
    cache_lease_.release();
  }

}  // namespace reflet
