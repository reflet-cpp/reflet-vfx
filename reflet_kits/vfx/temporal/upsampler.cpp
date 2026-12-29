#include <reflet_kits/vfx/temporal/upsampler.h>

#include <reflet_graphics/vector/shapes.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>
#include <reflet_shaders.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace reflet {

  Upsampler::Upsampler(Upsampler&& other) noexcept {
    *this = std::move(other);
  }

  Upsampler& Upsampler::operator=(Upsampler&& other) noexcept {
    if (this != &other) {
      shutdown();
      other.device_guard_.detach();
      other.pipeline_.destroy();
      targets_ = std::move(other.targets_);
      widths_ = other.widths_;
      heights_ = other.heights_;
      cache_lease_ = std::move(other.cache_lease_);
      device_generation_ = std::exchange(other.device_generation_, 0u);
      pacer_ = other.pacer_;
      format_ = std::exchange(other.format_, bgfx::TextureFormat::RGBA8);
      blend_mode_ = std::exchange(other.blend_mode_, UpsampleBlend::Replace);
      filter_radius_ = std::exchange(other.filter_radius_, 1.0f);
      blend_weight_ = std::exchange(other.blend_weight_, 1.0f);
      output_width_ = std::exchange(other.output_width_, 0);
      output_height_ = std::exchange(other.output_height_, 0);
      input_width_ = std::exchange(other.input_width_, 0);
      input_height_ = std::exchange(other.input_height_, 0);
      last_source_ = std::exchange(other.last_source_, bgfx::TextureHandle{bgfx::kInvalidHandle});
      last_details_ = other.last_details_;
      other.last_details_.fill(bgfx::TextureHandle{bgfx::kInvalidHandle});
      last_detail_count_ = std::exchange(other.last_detail_count_, 0u);
      last_src_w_ = std::exchange(other.last_src_w_, 0);
      last_src_h_ = std::exchange(other.last_src_h_, 0);
      for (int i = 0; i < 4; ++i) {
        last_roi_[i] = other.last_roi_[i];
        other.last_roi_[i] = 0.0f;
      }
      last_has_roi_ = std::exchange(other.last_has_roi_, false);
      levels_ = std::exchange(other.levels_, 0);
      last_views_consumed_ = std::exchange(other.last_views_consumed_, 0u);
      has_cached_output_ = std::exchange(other.has_cached_output_, false);
      if (levels_ != 0u) {
        if (!kit::vfx::isNoopRenderer()) {
          static_cast<void>(pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::upsample_tent));
        }
        device_guard_.attach<&Upsampler::shutdown>(this);
      }
    }
    return *this;
  }

  bool Upsampler::prepare([[maybe_unused]] const ShaderCache& cache,
                          uint16_t output_width,
                          uint16_t output_height,
                          uint8_t levels,
                          bgfx::TextureFormat::Enum format) noexcept {
    if (output_width == 0 || output_height == 0 || levels == 0 || levels > kMaxLevels ||
        !DeviceResource::canAllocate()) {
      return false;
    }
    if (levels_ != 0u && !DeviceResource::isCurrent(device_generation_)) {
      shutdown();
    }
    if (!kit::vfx::isNoopRenderer() &&
        !pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::upsample_tent)) {
      return false;
    }
    const bgfx::TextureFormat::Enum resolved = kit::vfx::resolveVfxTargetFormat(format);
    if (resolved == bgfx::TextureFormat::Unknown) {
      return false;
    }
    if (levels_ == levels && output_width_ == output_width && output_height_ == output_height && format_ == resolved &&
        targets_[0].isValid()) {
      return true;
    }

    for (uint8_t i = 0; i < levels; ++i) {
      const uint16_t w = std::max<uint16_t>(1u, static_cast<uint16_t>(output_width >> i));
      const uint16_t h = std::max<uint16_t>(1u, static_cast<uint16_t>(output_height >> i));
      if (!targets_[i].ensureValid(w, h, resolved, kit::vfx::kVfxRtFlags)) {
        releaseTargets();
        return false;
      }
      widths_[i] = w;
      heights_[i] = h;
    }
    for (uint8_t i = levels; i < kMaxLevels; ++i) {
      targets_[i].destroy();
      widths_[i] = 0;
      heights_[i] = 0;
    }

    cache_lease_.acquire();
    device_generation_ = DeviceResource::currentGeneration();
    device_guard_.attach<&Upsampler::shutdown>(this);
    format_ = resolved;
    output_width_ = output_width;
    output_height_ = output_height;
    levels_ = levels;
    has_cached_output_ = false;
    last_source_ = BGFX_INVALID_HANDLE;
    last_details_.fill(bgfx::TextureHandle{bgfx::kInvalidHandle});
    last_detail_count_ = 0u;
    last_src_w_ = 0;
    last_src_h_ = 0;
    last_has_roi_ = false;
    last_views_consumed_ = 0u;
    pacer_.reset();
    markDirty();
    return true;
  }

  bgfx::TextureHandle Upsampler::processSingle(bgfx::ViewId view,
                                               bgfx::TextureHandle source,
                                               uint16_t src_w,
                                               uint16_t src_h,
                                               bgfx::TextureHandle detail_tex,
                                               bgfx::FrameBufferHandle target_fb,
                                               const Bounds* roi) noexcept {
    last_views_consumed_ = 0u;
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!isPrepared() || !DeviceResource::canAllocate() || !bgfx::isValid(source) || src_w == 0 || src_h == 0 ||
        !caps || static_cast<uint32_t>(view) >= caps->limits.maxViews) [[unlikely]] {
      return BGFX_INVALID_HANDLE;
    }
    const bool has_roi = (roi != nullptr);
    const bool roi_match =
        (has_roi == last_has_roi_) && (!has_roi || (roi->x == last_roi_[0] && roi->y == last_roi_[1] &&
                                                    roi->width == last_roi_[2] && roi->height == last_roi_[3]));
    const bool has_detail_key = bgfx::isValid(detail_tex);
    const uint8_t cur_detail_count = has_detail_key ? 1u : 0u;
    const bool detail_match =
        (cur_detail_count == last_detail_count_) && (!has_detail_key || last_details_[0].idx == detail_tex.idx);
    const bool key_match =
        (source.idx == last_source_.idx && detail_match && src_w == last_src_w_ && src_h == last_src_h_ && roi_match);
    if (!bgfx::isValid(target_fb) && pacer_.updateIntervalFrames() > 1u) {
      if (has_cached_output_ && key_match) {
        if (!pacer_.step().should_update) {
          return outputTexture();
        }
      } else {
        pacer_.reset();
        static_cast<void>(pacer_.step());
      }
    }

    const bgfx::FrameBufferHandle dst_fb = bgfx::isValid(target_fb) ? target_fb : targets_[0].handle();
    const bool has_detail = bgfx::isValid(detail_tex);
    const bool full_overwrite = !roi && (blend_mode_ == UpsampleBlend::Replace || has_detail);
    if (!kit::vfx::FullscreenPass::setupViewWithRoi(view, dst_fb, output_width_, output_height_, roi,
                                                    full_overwrite ? BGFX_CLEAR_COLOR : BGFX_CLEAR_NONE)) {
      return bgfx::isValid(target_fb) ? bgfx::getTexture(target_fb) : targets_[0].texture();
    }

    if (!kit::vfx::isNoopRenderer()) {
      if (!pipeline_.isValid()) {
        return BGFX_INVALID_HANDLE;
      }
      const kit::vfx::shaders::UpsampleTentParams params{
          .upsample_params = {filter_radius_ / static_cast<float>(src_w), filter_radius_ / static_cast<float>(src_h),
                              blend_weight_, (blend_mode_ == UpsampleBlend::Additive && has_detail) ? 1.0f : 0.0f},
      };
      uint64_t state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A;
      if (blend_mode_ == UpsampleBlend::Additive && !has_detail) {
        state |= BGFX_STATE_BLEND_ADD;
      } else if (blend_mode_ == UpsampleBlend::Alpha) {
        state |= BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA,
                                                BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
      }
      auto enc = pipeline_.encode(view);
      enc.texture(kit::vfx::shaders::UpsampleTentSampler::s_src_tex, source, kit::vfx::kVfxSamplerFlags);
      if (has_detail) {
        enc.texture(kit::vfx::shaders::UpsampleTentSampler::s_detail_tex, detail_tex, kit::vfx::kVfxSamplerFlags);
      }
      enc.params(params).state(state).drawFullscreen();
    }

    last_source_ = source;
    last_details_.fill(bgfx::TextureHandle{bgfx::kInvalidHandle});
    last_detail_count_ = cur_detail_count;
    if (has_detail_key) {
      last_details_[0] = detail_tex;
    }
    last_src_w_ = src_w;
    last_src_h_ = src_h;
    last_has_roi_ = has_roi;
    if (has_roi) {
      last_roi_[0] = roi->x;
      last_roi_[1] = roi->y;
      last_roi_[2] = roi->width;
      last_roi_[3] = roi->height;
    }
    last_views_consumed_ = 1u;
    has_cached_output_ = !bgfx::isValid(target_fb);
    return bgfx::isValid(target_fb) ? bgfx::getTexture(target_fb) : targets_[0].texture();
  }

  bgfx::TextureHandle Upsampler::processPyramid(bgfx::ViewId first_view,
                                                bgfx::TextureHandle coarsest,
                                                uint16_t coarsest_w,
                                                uint16_t coarsest_h,
                                                const bgfx::TextureHandle* detail_levels,
                                                uint8_t detail_count,
                                                const Bounds* roi) noexcept {
    last_views_consumed_ = 0u;
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!isPrepared() || !DeviceResource::canAllocate() || !bgfx::isValid(coarsest) || coarsest_w == 0 ||
        coarsest_h == 0 || !caps || static_cast<uint32_t>(first_view) + levels_ > caps->limits.maxViews) [[unlikely]] {
      return BGFX_INVALID_HANDLE;
    }
    const bool has_roi = (roi != nullptr);
    const bool roi_match =
        (has_roi == last_has_roi_) && (!has_roi || (roi->x == last_roi_[0] && roi->y == last_roi_[1] &&
                                                    roi->width == last_roi_[2] && roi->height == last_roi_[3]));
    const uint8_t cur_detail_count = detail_levels ? std::min<uint8_t>(detail_count, kMaxLevels) : 0u;
    bool details_match = (cur_detail_count == last_detail_count_);
    if (details_match) {
      for (uint8_t i = 0; i < cur_detail_count; ++i) {
        if (detail_levels[i].idx != last_details_[i].idx) {
          details_match = false;
          break;
        }
      }
    }
    const bool key_match = (coarsest.idx == last_source_.idx && details_match && coarsest_w == last_src_w_ &&
                            coarsest_h == last_src_h_ && roi_match);
    if (pacer_.updateIntervalFrames() > 1u) {
      if (has_cached_output_ && key_match) {
        if (!pacer_.step().should_update) {
          return outputTexture();
        }
      } else {
        pacer_.reset();
        static_cast<void>(pacer_.step());
      }
    }

    bgfx::TextureHandle current = coarsest;
    uint16_t cur_w = coarsest_w;
    uint16_t cur_h = coarsest_h;
    for (int i = static_cast<int>(levels_) - 1; i >= 0; --i) {
      const auto view = static_cast<bgfx::ViewId>(first_view + (static_cast<int>(levels_) - 1 - i));
      const uint16_t dst_w = widths_[static_cast<std::size_t>(i)];
      const uint16_t dst_h = heights_[static_cast<std::size_t>(i)];
      const bgfx::TextureHandle detail = (detail_levels && static_cast<uint8_t>(i) < detail_count)
                                             ? detail_levels[i]
                                             : bgfx::TextureHandle{bgfx::kInvalidHandle};

      if (roi != nullptr) {
        const float sx_scale = static_cast<float>(dst_w) / static_cast<float>(output_width_);
        const float sy_scale = static_cast<float>(dst_h) / static_cast<float>(output_height_);
        const Bounds scaled_roi(roi->x * sx_scale, roi->y * sy_scale, roi->width * sx_scale, roi->height * sy_scale);
        if (!kit::vfx::FullscreenPass::setupViewWithRoi(view, targets_[static_cast<std::size_t>(i)].handle(), dst_w,
                                                        dst_h, &scaled_roi)) {
          continue;
        }
      } else {
        kit::vfx::FullscreenPass::setupView(view, targets_[static_cast<std::size_t>(i)].handle(), dst_w, dst_h);
      }

      if (!kit::vfx::isNoopRenderer()) {
        if (!pipeline_.isValid()) {
          return BGFX_INVALID_HANDLE;
        }
        const bool has_detail = bgfx::isValid(detail);
        const kit::vfx::shaders::UpsampleTentParams params{
            .upsample_params = {filter_radius_ / static_cast<float>(cur_w), filter_radius_ / static_cast<float>(cur_h),
                                blend_weight_, (blend_mode_ == UpsampleBlend::Additive && has_detail) ? 1.0f : 0.0f},
        };
        auto enc = pipeline_.encode(view);
        enc.texture(kit::vfx::shaders::UpsampleTentSampler::s_src_tex, current, kit::vfx::kVfxSamplerFlags);
        if (has_detail) {
          enc.texture(kit::vfx::shaders::UpsampleTentSampler::s_detail_tex, detail, kit::vfx::kVfxSamplerFlags);
        }
        enc.params(params).drawFullscreen();
      }

      current = targets_[static_cast<std::size_t>(i)].texture();
      cur_w = dst_w;
      cur_h = dst_h;
    }

    last_source_ = coarsest;
    last_details_.fill(bgfx::TextureHandle{bgfx::kInvalidHandle});
    last_detail_count_ = cur_detail_count;
    for (uint8_t i = 0; i < cur_detail_count; ++i) {
      last_details_[i] = detail_levels[i];
    }
    last_src_w_ = coarsest_w;
    last_src_h_ = coarsest_h;
    last_has_roi_ = has_roi;
    if (has_roi) {
      last_roi_[0] = roi->x;
      last_roi_[1] = roi->y;
      last_roi_[2] = roi->width;
      last_roi_[3] = roi->height;
    }
    last_views_consumed_ = levels_;
    has_cached_output_ = true;
    return current;
  }

  void Upsampler::releaseTargets() noexcept {
    for (auto& t : targets_) {
      t.destroy();
    }
    widths_.fill(0);
    heights_.fill(0);
    output_width_ = 0;
    output_height_ = 0;
    levels_ = 0;
    last_source_ = BGFX_INVALID_HANDLE;
    last_details_.fill(bgfx::TextureHandle{bgfx::kInvalidHandle});
    last_detail_count_ = 0u;
    last_src_w_ = 0;
    last_src_h_ = 0;
    last_has_roi_ = false;
    last_views_consumed_ = 0u;
    has_cached_output_ = false;
    pacer_.reset();
  }

  void Upsampler::shutdown() noexcept {
    device_guard_.detach();
    pipeline_.destroy();
    releaseTargets();
    device_generation_ = 0u;
    cache_lease_.release();
  }

}  // namespace reflet
