#include <reflet_kits/vfx/materials/glass_material.h>

#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <utility>

namespace reflet {

  GlassMaterial::GlassMaterial(GlassMaterial&& other) noexcept {
    *this = std::move(other);
  }

  GlassMaterial& GlassMaterial::operator=(GlassMaterial&& other) noexcept {
    if (this != &other) {
      shutdown();
      other.device_guard_.detach();
      target_ = std::move(other.target_);
      cache_lease_ = std::move(other.cache_lease_);
      device_generation_ = std::exchange(other.device_generation_, 0u);
      options_ = other.options_;
      format_ = std::exchange(other.format_, bgfx::TextureFormat::RGBA8);
      width_ = std::exchange(other.width_, 0);
      height_ = std::exchange(other.height_, 0);
      prepared_ = std::exchange(other.prepared_, false);
      if (prepared_) {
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
    if (!bgfx::isValid(kit::vfx::VfxShaderCache::instance().ensureProgram<kit::vfx::VfxProgramId::kMaterialGlass>()) ||
        !kit::vfx::VfxShaderCache::instance().ensureQuad()) {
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

    kit::vfx::FullscreenPass::setTexture(0u, kit::vfx::VfxUniformId::kBackdropTex, backdrop_tex);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kGlassParams, static_cast<float>(options_.style),
                                      options_.refraction, options_.grain, options_.dispersion);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kGlassTint, options_.tint.rFloat(),
                                      options_.tint.gFloat(), options_.tint.bFloat(), options_.tint.aFloat());
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kGlassRect, panel_bounds.x + panel_bounds.width * 0.5f,
                                      panel_bounds.y + panel_bounds.height * 0.5f, panel_bounds.width * 0.5f,
                                      panel_bounds.height * 0.5f);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kGlassRadii, options_.radii.top_left,
                                      options_.radii.top_right, options_.radii.bottom_right,
                                      options_.radii.bottom_left);
    const float fw = static_cast<float>(width_);
    const float fh = static_cast<float>(height_);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kScreenSize, fw, caps->originBottomLeft ? -fh : fh,
                                      1.0f / fw, 1.0f / fh);

    bgfx::setScissor(sx, sy, sw, sh);
    if (!kit::vfx::FullscreenPass::submit(
            view, kit::vfx::VfxProgramId::kMaterialGlass,
            BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA,
                                               BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA))) {
      return BGFX_INVALID_HANDLE;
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
    releaseTargets();
    device_generation_ = 0u;
    cache_lease_.release();
  }

}  // namespace reflet
