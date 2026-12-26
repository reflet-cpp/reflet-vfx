#include <reflet_kits/vfx/temporal/frame_interpolator.h>

#include <reflet_graphics/vector/shapes.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <algorithm>
#include <utility>

namespace reflet {

  FrameInterpolator::FrameInterpolator(FrameInterpolator&& other) noexcept {
    *this = std::move(other);
  }

  FrameInterpolator& FrameInterpolator::operator=(FrameInterpolator&& other) noexcept {
    if (this != &other) {
      shutdown();
      other.device_guard_.detach();
      output_target_ = std::move(other.output_target_);
      flow_target_ = std::move(other.flow_target_);
      key_targets_ = std::move(other.key_targets_);
      cache_lease_ = std::move(other.cache_lease_);
      device_generation_ = std::exchange(other.device_generation_, 0u);
      pacer_ = std::exchange(other.pacer_, nullptr);
      blit_program_ = std::exchange(other.blit_program_, bgfx::ProgramHandle{bgfx::kInvalidHandle});
      prev_tex_ = std::exchange(other.prev_tex_, bgfx::TextureHandle{bgfx::kInvalidHandle});
      curr_tex_ = std::exchange(other.curr_tex_, bgfx::TextureHandle{bgfx::kInvalidHandle});
      last_flow_prev_ = std::exchange(other.last_flow_prev_, bgfx::TextureHandle{bgfx::kInvalidHandle});
      last_flow_curr_ = std::exchange(other.last_flow_curr_, bgfx::TextureHandle{bgfx::kInvalidHandle});
      width_ = std::exchange(other.width_, 0);
      height_ = std::exchange(other.height_, 0);
      format_ = std::exchange(other.format_, bgfx::TextureFormat::RGBA8);
      mode_ = std::exchange(other.mode_, FrameGenMode::Blend);
      last_flow_mode_ = std::exchange(other.last_flow_mode_, FrameGenMode::Blend);
      flow_downsample_levels_ = std::exchange(other.flow_downsample_levels_, 2);
      key_write_index_ = std::exchange(other.key_write_index_, 0);
      last_views_consumed_ = std::exchange(other.last_views_consumed_, 0);
      prepared_ = std::exchange(other.prepared_, false);
      if (prepared_) {
        device_guard_.attach<&FrameInterpolator::shutdown>(this);
      }
    }
    return *this;
  }

  bool FrameInterpolator::prepare(const ShaderCache& cache,
                                  uint16_t width,
                                  uint16_t height,
                                  FrameGenMode mode,
                                  bgfx::TextureFormat::Enum format,
                                  uint8_t flow_downsample_levels) noexcept {
    if (width == 0 || height == 0 || !DeviceResource::canAllocate()) {
      return false;
    }
    if (prepared_ && !DeviceResource::isCurrent(device_generation_)) {
      shutdown();
    }

    const bgfx::TextureFormat::Enum resolved_format = kit::vfx::resolveVfxTargetFormat(format);
    if (resolved_format == bgfx::TextureFormat::Unknown) {
      return false;
    }

    auto& vfx_cache = kit::vfx::VfxShaderCache::instance();
    if (!bgfx::isValid(vfx_cache.ensureProgram<kit::vfx::VfxProgramId::kFrameInterp>()) || !vfx_cache.ensureQuad()) {
      return false;
    }

    const bool needs_flow = (mode != FrameGenMode::Blend);
    if (needs_flow && !bgfx::isValid(vfx_cache.ensureProgram<kit::vfx::VfxProgramId::kMotionFlow>())) {
      return false;
    }

    if (format_ != resolved_format) {
      output_target_.destroy();
      key_targets_[0].destroy();
      key_targets_[1].destroy();
      prev_tex_ = BGFX_INVALID_HANDLE;
      curr_tex_ = BGFX_INVALID_HANDLE;
    }

    output_target_.ensure(width, height, resolved_format, kit::vfx::kVfxRtFlags);
    if (!output_target_.isValid()) {
      releaseTargets();
      return false;
    }

    const uint8_t clamped_levels = std::min(flow_downsample_levels, kMaxFlowDownsampleLevels);
    if (needs_flow) {
      const uint16_t flow_w = std::max<uint16_t>(1, static_cast<uint16_t>(width >> clamped_levels));
      const uint16_t flow_h = std::max<uint16_t>(1, static_cast<uint16_t>(height >> clamped_levels));
      flow_target_.ensure(flow_w, flow_h, bgfx::TextureFormat::RGBA8, kit::vfx::kVfxRtFlags);
      if (!flow_target_.isValid()) {
        releaseTargets();
        return false;
      }
    } else {
      flow_target_.destroy();
    }

    if (width_ != width || height_ != height) {
      key_targets_[0].destroy();
      key_targets_[1].destroy();
      prev_tex_ = BGFX_INVALID_HANDLE;
      curr_tex_ = BGFX_INVALID_HANDLE;
      key_write_index_ = 0;
    }

    blit_program_ = cache.ensureProgram<ProgramId::kBlit>();
    cache_lease_.acquire();
    device_generation_ = DeviceResource::currentGeneration();
    device_guard_.attach<&FrameInterpolator::shutdown>(this);
    width_ = width;
    height_ = height;
    format_ = resolved_format;
    mode_ = mode;
    flow_downsample_levels_ = clamped_levels;
    last_flow_prev_ = BGFX_INVALID_HANDLE;
    last_flow_curr_ = BGFX_INVALID_HANDLE;
    last_flow_mode_ = FrameGenMode::Blend;
    prepared_ = true;
    return true;
  }

  void FrameInterpolator::setKeyFrames(bgfx::TextureHandle prev_tex, bgfx::TextureHandle curr_tex) noexcept {
    prev_tex_ = prev_tex;
    curr_tex_ = curr_tex;
    last_flow_prev_ = BGFX_INVALID_HANDLE;
    last_flow_curr_ = BGFX_INVALID_HANDLE;
  }

  bool FrameInterpolator::pushKeyFrame(bgfx::ViewId copy_view, bgfx::TextureHandle source) noexcept {
    if (!isPrepared() || !DeviceResource::canAllocate() || !bgfx::isValid(source) || !bgfx::isValid(blit_program_)) {
      return false;
    }

    // Lazily allocated on first push so zero-copy setKeyFrames() callers never pay for unused key buffers.
    RenderTarget& dst = key_targets_[key_write_index_];
    if (!dst.ensureValid(width_, height_, format_, kit::vfx::kVfxRtFlags)) {
      return false;
    }

    kit::vfx::FullscreenPass::setupView(copy_view, dst.handle(), width_, height_);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kBlitParams, 0.0f, 0.0f, 0.0f, 0.0f);
    kit::vfx::FullscreenPass::setTexture(0u, kit::vfx::VfxUniformId::kBlitTex, source);
    if (!kit::vfx::FullscreenPass::submitProgram(copy_view, blit_program_)) {
      return false;
    }

    const bgfx::TextureHandle new_tex = dst.texture();
    prev_tex_ = bgfx::isValid(curr_tex_) ? curr_tex_ : new_tex;
    curr_tex_ = new_tex;
    last_flow_prev_ = BGFX_INVALID_HANDLE;
    last_flow_curr_ = BGFX_INVALID_HANDLE;
    key_write_index_ ^= 1u;
    return true;
  }

  bgfx::TextureHandle FrameInterpolator::generate(bgfx::ViewId first_view,
                                                  float alpha_t,
                                                  bgfx::FrameBufferHandle target_fb,
                                                  const Bounds* roi) noexcept {
    last_views_consumed_ = 0u;
    if (!isPrepared() || !DeviceResource::canAllocate() || !bgfx::isValid(prev_tex_) || !bgfx::isValid(curr_tex_)) {
      return BGFX_INVALID_HANDLE;
    }

    if (roi != nullptr) {
      uint16_t sx = 0u;
      uint16_t sy = 0u;
      uint16_t sw = 0u;
      uint16_t sh = 0u;
      if (!kit::vfx::computeVfxRoiScissor(*roi, width_, height_, sx, sy, sw, sh)) {
        return bgfx::isValid(target_fb) ? bgfx::getTexture(target_fb) : output_target_.texture();
      }
    }

    const bgfx::Caps* caps = bgfx::getCaps();
    const bool use_external_fb = bgfx::isValid(target_fb);
    const bgfx::FrameBufferHandle dst_fb = use_external_fb ? target_fb : output_target_.handle();
    if (!bgfx::isValid(dst_fb) || !caps) {
      return BGFX_INVALID_HANDLE;
    }

    const float t = std::clamp(alpha_t, 0.0f, 1.0f);
    const bool use_motion =
        (mode_ != FrameGenMode::Blend) && (prev_tex_.idx != curr_tex_.idx) && flow_target_.isValid();
    const bool need_flow = use_motion && (prev_tex_.idx != last_flow_prev_.idx ||
                                          curr_tex_.idx != last_flow_curr_.idx || mode_ != last_flow_mode_);
    if (static_cast<uint32_t>(first_view) + (need_flow ? 2u : 1u) > caps->limits.maxViews) {
      return BGFX_INVALID_HANDLE;
    }

    bgfx::ViewId view = first_view;
    if (need_flow) {
      kit::vfx::FullscreenPass::setupView(view, flow_target_.handle(), flow_target_.width(), flow_target_.height());
      const float inv_w = 1.0f / static_cast<float>(width_);
      const float inv_h = 1.0f / static_cast<float>(height_);
      const float flow_eps = (mode_ == FrameGenMode::BlockMatch) ? -1.0f : kDefaultConfidenceEps;
      kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kFlowParams, inv_w, inv_h, kDefaultMaxShiftUv,
                                        flow_eps);
      kit::vfx::FullscreenPass::setTexture(0u, kit::vfx::VfxUniformId::kPrevTex, prev_tex_);
      kit::vfx::FullscreenPass::setTexture(1u, kit::vfx::VfxUniformId::kCurrTex, curr_tex_);
      if (!kit::vfx::FullscreenPass::submit(view, kit::vfx::VfxProgramId::kMotionFlow)) {
        return BGFX_INVALID_HANDLE;
      }
      last_flow_prev_ = prev_tex_;
      last_flow_curr_ = curr_tex_;
      last_flow_mode_ = mode_;
      ++view;
    }

    if (!kit::vfx::FullscreenPass::setupViewWithRoi(view, dst_fb, width_, height_, roi)) {
      return use_external_fb ? bgfx::getTexture(target_fb) : output_target_.texture();
    }

    const float interp_mode = !use_motion ? 0.0f : (mode_ == FrameGenMode::Extrapolate ? 2.0f : 1.0f);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kInterpParams, t, interp_mode, kDefaultMaxShiftUv, 0.0f);
    kit::vfx::FullscreenPass::setTexture(0u, kit::vfx::VfxUniformId::kPrevTex, prev_tex_);
    kit::vfx::FullscreenPass::setTexture(1u, kit::vfx::VfxUniformId::kCurrTex, curr_tex_);
    kit::vfx::FullscreenPass::setTexture(2u, kit::vfx::VfxUniformId::kFlowTex,
                                         use_motion ? flow_target_.texture() : prev_tex_);
    if (!kit::vfx::FullscreenPass::submit(view, kit::vfx::VfxProgramId::kFrameInterp)) {
      return BGFX_INVALID_HANDLE;
    }

    last_views_consumed_ = static_cast<uint8_t>((view - first_view) + 1u);
    return use_external_fb ? bgfx::getTexture(target_fb) : output_target_.texture();
  }

  void FrameInterpolator::releaseTargets() noexcept {
    output_target_.destroy();
    flow_target_.destroy();
    key_targets_[0].destroy();
    key_targets_[1].destroy();
    prev_tex_ = BGFX_INVALID_HANDLE;
    curr_tex_ = BGFX_INVALID_HANDLE;
    last_flow_prev_ = BGFX_INVALID_HANDLE;
    last_flow_curr_ = BGFX_INVALID_HANDLE;
    last_flow_mode_ = FrameGenMode::Blend;
    key_write_index_ = 0;
    last_views_consumed_ = 0;
    prepared_ = false;
  }

  void FrameInterpolator::shutdown() noexcept {
    device_guard_.detach();
    releaseTargets();
    blit_program_ = BGFX_INVALID_HANDLE;
    width_ = 0;
    height_ = 0;
    format_ = bgfx::TextureFormat::RGBA8;
    mode_ = FrameGenMode::Blend;
    flow_downsample_levels_ = 2;
    device_generation_ = 0u;
    cache_lease_.release();
  }

}  // namespace reflet
