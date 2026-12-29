#include <reflet_kits/vfx/sharpen/cas_sharpen.h>

#include <reflet_graphics/vector/shapes.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>
#include <reflet_shaders.h>

#include <utility>

namespace reflet {

  CasSharpen::CasSharpen(CasSharpen&& other) noexcept {
    *this = std::move(other);
  }

  CasSharpen& CasSharpen::operator=(CasSharpen&& other) noexcept {
    if (this != &other) {
      shutdown();
      other.device_guard_.detach();
      other.pipeline_.destroy();
      target_ = std::move(other.target_);
      cache_lease_ = std::move(other.cache_lease_);
      device_generation_ = std::exchange(other.device_generation_, 0u);
      format_ = std::exchange(other.format_, bgfx::TextureFormat::RGBA8);
      sharpness_ = std::exchange(other.sharpness_, 0.5f);
      width_ = std::exchange(other.width_, 0);
      height_ = std::exchange(other.height_, 0);
      prepared_ = std::exchange(other.prepared_, false);
      if (prepared_) {
        if (!kit::vfx::isNoopRenderer()) {
          static_cast<void>(pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::cas_sharpen));
        }
        device_guard_.attach<&CasSharpen::shutdown>(this);
      }
    }
    return *this;
  }

  bool CasSharpen::prepare([[maybe_unused]] const ShaderCache& cache,
                           uint16_t width,
                           uint16_t height,
                           float sharpness,
                           bgfx::TextureFormat::Enum format) noexcept {
    if (width == 0 || height == 0 || !DeviceResource::canAllocate()) {
      return false;
    }
    if (prepared_ && !DeviceResource::isCurrent(device_generation_)) {
      shutdown();
    }
    if (!kit::vfx::isNoopRenderer() &&
        !pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::cas_sharpen)) {
      return false;
    }

    const bgfx::TextureFormat::Enum resolved = kit::vfx::resolveVfxTargetFormat(format);
    if (resolved == bgfx::TextureFormat::Unknown) {
      return false;
    }
    setSharpness(sharpness);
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
    device_guard_.attach<&CasSharpen::shutdown>(this);
    format_ = resolved;
    width_ = width;
    height_ = height;
    prepared_ = true;
    return true;
  }

  bgfx::TextureHandle CasSharpen::process(bgfx::ViewId view,
                                          bgfx::TextureHandle source,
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

    if (!kit::vfx::isNoopRenderer()) {
      if (!pipeline_.isValid()) {
        return BGFX_INVALID_HANDLE;
      }
      const kit::vfx::shaders::CasSharpenParams params{
          .cas_params = {1.0f / static_cast<float>(width_), 1.0f / static_cast<float>(height_), sharpness_, 0.0f},
      };
      pipeline_.encode(view)
          .texture(kit::vfx::shaders::CasSharpenSampler::s_src_tex, source, kit::vfx::kVfxSamplerFlags)
          .params(params)
          .drawFullscreen();
    }

    return bgfx::isValid(target_fb) ? bgfx::getTexture(target_fb) : target_.texture();
  }

  void CasSharpen::releaseTargets() noexcept {
    target_.destroy();
    width_ = 0;
    height_ = 0;
    prepared_ = false;
  }

  void CasSharpen::shutdown() noexcept {
    device_guard_.detach();
    pipeline_.destroy();
    releaseTargets();
    device_generation_ = 0u;
    cache_lease_.release();
  }

}  // namespace reflet
