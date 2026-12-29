#include <reflet_kits/vfx/materials/glass_material.h>

#include <reflet_kits/vfx/vfx_shader_cache.h>
#include <reflet_shaders.h>

#include <utility>

namespace reflet {

  GlassMaterial::GlassMaterial(GlassMaterial&& other) noexcept {
    *this = std::move(other);
  }

  GlassMaterial& GlassMaterial::operator=(GlassMaterial&& other) noexcept {
    if (this != &other) {
      shutdown();
      other.device_guard_.detach();
      other.pipeline_.destroy();
      target_ = std::move(other.target_);
      cache_lease_ = std::move(other.cache_lease_);
      device_generation_ = std::exchange(other.device_generation_, 0u);
      options_ = other.options_;
      format_ = std::exchange(other.format_, bgfx::TextureFormat::RGBA8);
      width_ = std::exchange(other.width_, 0);
      height_ = std::exchange(other.height_, 0);
      prepared_ = std::exchange(other.prepared_, false);
      if (prepared_) {
        if (!kit::vfx::isNoopRenderer()) {
          static_cast<void>(pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::material_glass));
        }
        device_guard_.attach<&GlassMaterial::shutdown>(this);
      }
    }
    return *this;
  }

  bool GlassMaterial::prepare([[maybe_unused]] const ShaderCache& cache,
                              uint16_t width,
                              uint16_t height,
                              GlassOptions options,
                              bgfx::TextureFormat::Enum format) noexcept {
    if (width == 0 || height == 0 || !DeviceResource::canAllocate()) {
      return false;
    }
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!caps) {
      return false;
    }
    if (prepared_ && !DeviceResource::isCurrent(device_generation_)) {
      shutdown();
    }
    if (!kit::vfx::isNoopRenderer() &&
        !pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::material_glass)) {
      return false;
    }

    const bgfx::TextureFormat::Enum resolved = kit::vfx::resolveVfxTargetFormat(format);
    if (resolved == bgfx::TextureFormat::Unknown) {
      return false;
    }
    options_ = options;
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
    device_guard_.attach<&GlassMaterial::shutdown>(this);
    format_ = resolved;
    width_ = width;
    height_ = height;
    prepared_ = true;
    return true;
  }

  bgfx::TextureHandle GlassMaterial::process(bgfx::ViewId view,
                                             bgfx::TextureHandle backdrop_tex,
                                             const Bounds& panel_bounds,
                                             bgfx::FrameBufferHandle target_fb) noexcept {
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!isPrepared() || !DeviceResource::canAllocate() || !bgfx::isValid(backdrop_tex) || !caps ||
        static_cast<uint32_t>(view) >= caps->limits.maxViews) [[unlikely]] {
      return BGFX_INVALID_HANDLE;
    }

    uint16_t sx = 0u;
    uint16_t sy = 0u;
    uint16_t sw = 0u;
    uint16_t sh = 0u;
    if (!kit::vfx::computeVfxRoiScissor(panel_bounds, width_, height_, sx, sy, sw, sh)) {
      return BGFX_INVALID_HANDLE;
    }

    const bgfx::FrameBufferHandle dst_fb = bgfx::isValid(target_fb) ? target_fb : target_.handle();
    kit::vfx::FullscreenPass::setupView(view, dst_fb, width_, height_, BGFX_CLEAR_NONE);

    if (!kit::vfx::isNoopRenderer()) {
      if (!pipeline_.isValid()) {
        return BGFX_INVALID_HANDLE;
      }
      const float fw = static_cast<float>(width_);
      const float fh = static_cast<float>(height_);
      const kit::vfx::shaders::MaterialGlassParams params{
          .glass_params = {static_cast<float>(options_.style), options_.refraction, options_.grain,
                           options_.dispersion},
          .glass_tint = gpu::Vec4f::fromColor(options_.tint),
          .glass_rect = {panel_bounds.x + panel_bounds.width * 0.5f, panel_bounds.y + panel_bounds.height * 0.5f,
                         panel_bounds.width * 0.5f, panel_bounds.height * 0.5f},
          .glass_radii = {options_.radii.top_left, options_.radii.top_right, options_.radii.bottom_right,
                          options_.radii.bottom_left},
          .screen_size = {fw, caps->originBottomLeft ? -fh : fh, 1.0f / fw, 1.0f / fh},
      };
      constexpr uint64_t kGlassState =
          BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
          BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA,
                                         BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
      pipeline_.encode(view)
          .texture(kit::vfx::shaders::MaterialGlassSampler::s_backdrop_tex, backdrop_tex, kit::vfx::kVfxSamplerFlags)
          .params(params)
          .scissor(sx, sy, sw, sh)
          .state(kGlassState)
          .drawFullscreen();
    }

    return bgfx::isValid(target_fb) ? bgfx::getTexture(target_fb) : target_.texture();
  }

  void GlassMaterial::releaseTargets() noexcept {
    target_.destroy();
    width_ = 0;
    height_ = 0;
    prepared_ = false;
  }

  void GlassMaterial::shutdown() noexcept {
    device_guard_.detach();
    pipeline_.destroy();
    releaseTargets();
    device_generation_ = 0u;
    cache_lease_.release();
  }

}  // namespace reflet
