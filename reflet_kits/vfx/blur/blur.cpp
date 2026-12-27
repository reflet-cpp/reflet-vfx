#include <reflet_graphics/vector/shapes.h>
#include <reflet_kits/vfx/blur/blur.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

#ifndef REFLET_HAS_VFX_GAUSSIAN_BLUR
#define REFLET_HAS_VFX_GAUSSIAN_BLUR 1
#endif

#ifndef REFLET_HAS_VFX_BOX_BLUR
#define REFLET_HAS_VFX_BOX_BLUR 1
#endif

namespace reflet {

  namespace {

    constexpr uint64_t kClampedRtFlags = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;

    constexpr bool isBlurTypeEnabled(BlurType type) noexcept {
#if REFLET_BLUR_FIXED_TYPE == 1
      return type == BlurType::DualKawase;
#elif REFLET_BLUR_FIXED_TYPE == 2
      return type == BlurType::Frosted;
#elif REFLET_BLUR_FIXED_TYPE == 3
      return type == BlurType::Gaussian;
#elif REFLET_BLUR_FIXED_TYPE == 4
      return type == BlurType::Box;
#else
      static_cast<void>(type);
      return true;
#endif
    }

    constexpr BlurType resolveBlurTypeFallback(BlurType type) noexcept {
#if !REFLET_HAS_VFX_GAUSSIAN_BLUR && REFLET_BLUR_HAS_KAWASE
      if (type == BlurType::Gaussian) {
        return BlurType::DualKawase;
      }
#endif
#if !REFLET_HAS_VFX_BOX_BLUR && REFLET_BLUR_HAS_KAWASE
      if (type == BlurType::Box) {
        return BlurType::DualKawase;
      }
#endif
      return type;
    }

    constexpr bool isSeparable(BlurType type) noexcept {
#if REFLET_BLUR_HAS_GAUSSIAN && REFLET_BLUR_HAS_BOX
      return type == BlurType::Gaussian || type == BlurType::Box;
#elif REFLET_BLUR_HAS_GAUSSIAN
      return type == BlurType::Gaussian;
#elif REFLET_BLUR_HAS_BOX
      return type == BlurType::Box;
#else
      static_cast<void>(type);
      return false;
#endif
    }

    constexpr int resolveBlurTier(BlurQuality quality) noexcept {
      switch (quality) {
        case BlurQuality::Fast:
          return 0;
        case BlurQuality::Balanced:
          return 1;
        case BlurQuality::Quality:
          return 2;
        case BlurQuality::Auto:
        default:
#ifdef REFLET_BLUR_QUALITY_DEFAULT
          return std::clamp(REFLET_BLUR_QUALITY_DEFAULT - 1, 0, 2);
#else
          return 1;
#endif
      }
    }

    int computeKawasePassCount(BlurOptions options) noexcept {
      if (isSeparable(options.type)) {
        return Blur::kPasses;
      }
      // Exact AOSP KawaseBlurDualFilter: 3 pyramid surfaces (w/4, w/8, w/16) with up to 2 extra passes.
      constexpr float kInputScale = 0.25f;
      const float r = std::clamp(options.radius, 0.0f, 250.0f) * 0.57735f;
      const float filter_depth = std::min(2.0f, r * kInputScale / 2.5f);
      const int filter_passes = std::clamp(static_cast<int>(std::ceil(filter_depth)), 0, 2);
      // 1 initial downscale + filter_passes down + filter_passes up (plus optional 1 base copy if partial pass 1).
      return 1 + filter_passes;
    }

    void resolveBlurFormatAndFlags(BlurOptions options,
                                   bool compute_supported,
                                   bgfx::TextureFormat::Enum& out_format,
                                   uint64_t& out_flags) noexcept {
      uint64_t flags =
          (options.use_compute && compute_supported) ? (kClampedRtFlags | BGFX_TEXTURE_COMPUTE_WRITE) : kClampedRtFlags;
      bgfx::TextureFormat::Enum fmt = bgfx::TextureFormat::RGBA8;

      switch (options.format) {
        case BlurFormat::Auto:
        case BlurFormat::Rgba8:
          // Always default to RGBA8 to avoid R5G6B5 green-cast banding on mobile Vulkan/GLES dark blurs.
          fmt = bgfx::TextureFormat::RGBA8;
          break;
        case BlurFormat::Rgb565:
          fmt = bgfx::TextureFormat::R5G6B5;
          break;
        case BlurFormat::R11G11B10F:
          fmt = bgfx::TextureFormat::RG11B10F;
          break;
        case BlurFormat::Rgba16F:
          fmt = bgfx::TextureFormat::RGBA16F;
          break;
      }

      // Compute blur shaders declare `IMAGE2D_WO(s_dst_img, rgba8, 1)`; only RGBA8 supports compute write safely.
      if (fmt != bgfx::TextureFormat::RGBA8) {
        flags = kClampedRtFlags;
        if (!bgfx::isTextureValid(0, false, 1, fmt, flags)) {
          fmt = bgfx::TextureFormat::RGBA8;
          flags = (options.use_compute && compute_supported) ? (kClampedRtFlags | BGFX_TEXTURE_COMPUTE_WRITE)
                                                             : kClampedRtFlags;
        }
      }

      if ((flags & BGFX_TEXTURE_COMPUTE_WRITE) != 0 && !bgfx::isTextureValid(0, false, 1, fmt, flags)) {
        flags = kClampedRtFlags;
      }

      out_format = fmt;
      out_flags = flags;
    }

    bool computeScaledRoi(const Bounds& roi,
                          float padding,
                          uint16_t base_w,
                          uint16_t base_h,
                          uint16_t dst_w,
                          uint16_t dst_h,
                          uint16_t& sx,
                          uint16_t& sy,
                          uint16_t& sw,
                          uint16_t& sh) noexcept {
      if (base_w == 0 || base_h == 0 || dst_w == 0 || dst_h == 0) {
        sx = 0;
        sy = 0;
        sw = std::max<uint16_t>(1, dst_w);
        sh = std::max<uint16_t>(1, dst_h);
        return dst_w > 0 && dst_h > 0;
      }
      if (!std::isfinite(roi.x) || !std::isfinite(roi.y) || !std::isfinite(roi.width) || !std::isfinite(roi.height) ||
          roi.width <= 0.0f || roi.height <= 0.0f) {
        sx = sy = sw = sh = 0;
        return false;
      }
      const Bounds full(0.0f, 0.0f, static_cast<float>(base_w), static_cast<float>(base_h));
      const Bounds clipped = roi.expanded(padding, padding).intersection(full);
      if (clipped.width <= 0.0f || clipped.height <= 0.0f) {
        sx = sy = sw = sh = 0;
        return false;
      }
      const float scale_x = static_cast<float>(dst_w) / static_cast<float>(base_w);
      const float scale_y = static_cast<float>(dst_h) / static_cast<float>(base_h);
      const int x0 = std::clamp(static_cast<int>(std::floor(clipped.x * scale_x)), 0, static_cast<int>(dst_w));
      const int y0 = std::clamp(static_cast<int>(std::floor(clipped.y * scale_y)), 0, static_cast<int>(dst_h));
      const int x1 = std::clamp(static_cast<int>(std::ceil(clipped.right() * scale_x)), 0, static_cast<int>(dst_w));
      const int y1 = std::clamp(static_cast<int>(std::ceil(clipped.bottom() * scale_y)), 0, static_cast<int>(dst_h));
      if (x1 <= x0 || y1 <= y0) {
        sx = sy = sw = sh = 0;
        return false;
      }
      sx = static_cast<uint16_t>(x0);
      sy = static_cast<uint16_t>(y0);
      sw = static_cast<uint16_t>(x1 - x0);
      sh = static_cast<uint16_t>(y1 - y0);
      return true;
    }

    bool blurOptionsEqual(const BlurOptions& a, const BlurOptions& b) noexcept {
      return a.type == b.type && a.radius == b.radius && a.sample_step == b.sample_step &&
             a.downsample_levels == b.downsample_levels && a.use_compute == b.use_compute && a.quality == b.quality &&
             a.format == b.format && a.opaque_backdrop == b.opaque_backdrop && a.precision == b.precision &&
             a.update_interval_frames == b.update_interval_frames && a.progressive == b.progressive;
    }

    void releaseOwnedPoolSlot(TransientTargetPoolBase* pool,
                              uint8_t& slot,
                              uint64_t& lease,
                              bgfx::TextureHandle expected_tex) noexcept {
      constexpr uint8_t kInvalidSlot = TransientTargetPoolBase::kInvalidSlot;
      if (pool != nullptr && slot != kInvalidSlot) {
        const bool lease_ok = (lease != 0u)
                                  ? (pool->leaseId(slot) == lease)
                                  : (pool->get(slot) != nullptr && pool->get(slot)->texture().idx == expected_tex.idx);
        if (lease_ok) {
          pool->release(slot);
        }
      }
      slot = kInvalidSlot;
      lease = 0u;
    }

    [[nodiscard]] bool boundsContains(const Bounds& outer, const Bounds& inner) noexcept {
      return inner.x >= outer.x - 0.5f && inner.y >= outer.y - 0.5f && inner.right() <= outer.right() + 0.5f &&
             inner.bottom() <= outer.bottom() + 0.5f;
    }

    [[nodiscard]] bool isNonEmptyBounds(const Bounds& b) noexcept {
      return std::isfinite(b.x) && std::isfinite(b.y) && std::isfinite(b.width) && std::isfinite(b.height) &&
             b.width > 0.0f && b.height > 0.0f;
    }

  }  // namespace

  void Blur::setTransientPool(TransientTargetPoolBase* pool) noexcept {
    if (pool == transient_pool_) {
      return;
    }
    releaseLeasedOutputSlot();
    if (pool != nullptr && cached_pool_ != nullptr && pool != cached_pool_) {
      releaseCachedPyramidSlots();
      invalidatePyramidCache();
    }
    transient_pool_ = pool;
  }

  void Blur::releaseCachedPyramidSlots() noexcept {
    constexpr uint8_t kInvalidSlot = TransientTargetPoolBase::kInvalidSlot;
    if (cached_pool_ != nullptr) {
      const uint8_t near_slot = cached_near_slot_;
      const uint8_t far_slot = cached_far_slot_;
      if (far_slot != kInvalidSlot && far_slot != near_slot) {
        releaseOwnedPoolSlot(cached_pool_, cached_far_slot_, cached_far_lease_, cached_far_tex_);
      } else {
        cached_far_slot_ = kInvalidSlot;
        cached_far_lease_ = 0u;
      }
      if (near_slot != kInvalidSlot) {
        releaseOwnedPoolSlot(cached_pool_, cached_near_slot_, cached_near_lease_, cached_near_tex_);
      }
    } else {
      cached_near_slot_ = kInvalidSlot;
      cached_far_slot_ = kInvalidSlot;
      cached_near_lease_ = 0u;
      cached_far_lease_ = 0u;
    }
  }

  void Blur::releaseLeasedOutputSlot() noexcept {
    if (leased_output_pool_ != nullptr && leased_output_pool_ == transient_pool_) {
      releaseOwnedPoolSlot(leased_output_pool_, leased_output_slot_, leased_output_lease_, leased_output_tex_);
    } else {
      leased_output_slot_ = TransientTargetPoolBase::kInvalidSlot;
      leased_output_lease_ = 0u;
    }
    leased_output_pool_ = nullptr;
    leased_output_tex_ = BGFX_INVALID_HANDLE;
  }

  bool Blur::initialize(uint16_t width, uint16_t height, const ShaderCache& cache) noexcept {
    return prepare(width, height, cache, options_, texture_output_);
  }

  bool Blur::prepare(uint16_t width,
                     uint16_t height,
                     const ShaderCache& cache,
                     BlurOptions options,
                     bool texture_output) noexcept {
    options.type = resolveBlurTypeFallback(options.type);
    if (width == 0 || height == 0 || options.downsample_levels > Downsampler::kMaxLevels ||
        options.type > BlurType::Box || !isBlurTypeEnabled(options.type) || options.format > BlurFormat::Rgba16F ||
        options.precision > BlurPrecision::Full || !std::isfinite(options.radius) || options.radius < 0.0f ||
        !std::isfinite(options.sample_step) || options.sample_step <= 0.0f || !DeviceResource::canAllocate()) {
      return false;
    }
    if (options.update_interval_frames == 0) {
      options.update_interval_frames = 1;
    }
    if (initialized_ && !DeviceResource::isCurrent(device_generation_)) {
      shutdown();
    }
    auto modeComputeSupported = [&](BlurType type) noexcept -> bool {
#if REFLET_HAS_COMPUTE_BLUR
#if REFLET_BLUR_HAS_GAUSSIAN
      if (type == BlurType::Gaussian) {
        return compute_gaussian_supported_;
      }
#endif
#if REFLET_BLUR_HAS_BOX
      if (type == BlurType::Box) {
        return compute_box_supported_;
      }
#endif
#if REFLET_BLUR_HAS_KAWASE
      static_cast<void>(type);
      return compute_kawase_supported_;
#else
      static_cast<void>(type);
      return false;
#endif
#else
      static_cast<void>(type);
      return false;
#endif
    };
    if (initialized_) {
      if (cache_ != &cache) {
        return false;
      }
      if (!ensureProgramsForOptions(options)) {
        return false;
      }
      bgfx::TextureFormat::Enum desired_format = bgfx::TextureFormat::RGBA8;
      uint64_t desired_flags = kClampedRtFlags;
      const bool mode_compute_supported = modeComputeSupported(options.type);
      resolveBlurFormatAndFlags(options, mode_compute_supported, desired_format, desired_flags);
      const int desired_passes = computeKawasePassCount(options);
      const bool use_pool = (transient_pool_ != nullptr && !isSeparable(options.type));
#if REFLET_HAS_PROGRESSIVE_BLUR
      const bool needs_prog_targets =
          !isSeparable(options.type) && !texture_output &&
          (options.progressive.uniform_mode || (options.progressive.enabled && options.progressive.stop_count > 0u) ||
           options.progressive.corner_radii_px.fastSdfMode() != CornerSymmetry::kZero);
      const bool needs_half_target = needs_prog_targets && !options.progressive.uniform_mode;
      const bool missing_prog_target = !use_pool && ((needs_prog_targets && !cached_far_target_.surface.isValid()) ||
                                                     (needs_half_target && !half_target_.surface.isValid()));
#else
      const bool missing_prog_target = false;
#endif
      const int clamped_desired = std::min(desired_passes, 3);
      const bool missing_pass_target = !use_pool && !isSeparable(options.type) && clamped_desired > 0 &&
                                       !targets_[clamped_desired - 1].surface.isValid();
      const bool options_changed = !blurOptionsEqual(options, options_) || width != width_ || height != height_ ||
                                   texture_output != texture_output_;
      const bool targets_changed =
          (width != width_ || height != height_ || texture_output != texture_output_ || use_pool != using_pool_ ||
           isSeparable(options.type) != isSeparable(options_.type) ||
           (isSeparable(options.type) && desired_passes != active_passes_) || missing_pass_target ||
           missing_prog_target || options.downsample_levels != options_.downsample_levels ||
           options.use_compute != options_.use_compute || desired_format != target_format_ ||
           desired_flags != target_flags_);
      if (targets_changed && !createTargets(width, height, cache, options, texture_output)) {
        return false;
      }
      active_passes_ = desired_passes;
      if (options_changed) {
        cached_output_ = BGFX_INVALID_HANDLE;
        pacer_.setUpdateIntervalFrames(options.update_interval_frames);
        if (targets_changed || options.update_interval_frames != options_.update_interval_frames) {
          pacer_.reset();
        }
      }
      options_ = options;
      texture_output_ = texture_output;
#if REFLET_HAS_COMPUTE_BLUR
      use_compute_active_ =
          options.use_compute && mode_compute_supported && ((target_flags_ & BGFX_TEXTURE_COMPUTE_WRITE) != 0);
#endif
      return true;
    }

    auto& vfx_cache = kit::vfx::VfxShaderCache::instance();
    blit_program_ = cache.ensureProgram<ProgramId::kBlit>();
    const bool uniforms_ok = bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kBlurOffset)) &&
                             bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kSrcTex)) &&
                             bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kBlitTex));

    if (!uniforms_ok || !bgfx::isValid(blit_program_) || !ensureProgramsForOptions(options)) [[unlikely]] {
      shutdown();
      return false;
    }

    const bgfx::Caps* caps = bgfx::getCaps();
    if (!caps || !vfx_cache.ensureQuad() || !createTargets(width, height, cache, options, texture_output))
        [[unlikely]] {
      shutdown();
      return false;
    }

    cache_lease_.acquire();
    device_generation_ = DeviceResource::currentGeneration();
    device_guard_.attach<&Blur::shutdown>(this);
    options_ = options;
    texture_output_ = texture_output;
#if REFLET_HAS_COMPUTE_BLUR
    const bool mode_compute_supported = modeComputeSupported(options.type);
    use_compute_active_ =
        options.use_compute && mode_compute_supported && ((target_flags_ & BGFX_TEXTURE_COMPUTE_WRITE) != 0);
#endif
    cache_ = &cache;
    initialized_ = true;
    return true;
  }

  bool Blur::ensureProgramsForOptions(BlurOptions options) noexcept {
    auto& vfx_cache = kit::vfx::VfxShaderCache::instance();
#if REFLET_BLUR_HAS_GAUSSIAN
    if (options.type == BlurType::Gaussian) {
      gaussian_program_ = vfx_cache.ensureProgram<kit::vfx::VfxProgramId::kBlurGaussian>();
      if (!bgfx::isValid(gaussian_program_)) {
        return false;
      }
    } else
#endif
#if REFLET_BLUR_HAS_BOX
    if (options.type == BlurType::Box) {
      box_program_ = vfx_cache.ensureProgram<kit::vfx::VfxProgramId::kBlurBox>();
      if (!bgfx::isValid(box_program_)) {
        return false;
      }
    } else
#endif
    {
#if REFLET_BLUR_HAS_KAWASE
      down_program_ = vfx_cache.ensureProgram<kit::vfx::VfxProgramId::kDualKawaseDown>();
      up_program_ = vfx_cache.ensureProgram<kit::vfx::VfxProgramId::kDualKawaseUp>();
      if (!bgfx::isValid(down_program_) || !bgfx::isValid(up_program_)) {
        return false;
      }
#else
      return false;
#endif
    }

#if REFLET_HAS_PROGRESSIVE_BLUR
    // Optional single-pass progressive/rounded composite shader (graceful fallback if unavailable).
    progressive_program_ = vfx_cache.ensureProgram<kit::vfx::VfxProgramId::kBlurProgressive>();
    if (bgfx::isValid(progressive_program_)) {
      static_cast<void>(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgRect));
      static_cast<void>(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgRadii));
      static_cast<void>(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgStops0));
      static_cast<void>(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgStops1));
      static_cast<void>(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgParams));
      static_cast<void>(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgStyle));
      static_cast<void>(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kSharpTex));
      static_cast<void>(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kBlurNearTex));
      static_cast<void>(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kBlurFarTex));
    }
#endif

#if REFLET_HAS_COMPUTE_BLUR
    if (options.use_compute && ComputeCapabilities::query().canDispatchCompute()) {
      const bool uniforms_ok = bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kComputeDstSize)) &&
                               bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kBlurRoi));
      if (uniforms_ok) {
        if (!isSeparable(options.type)) {
#if REFLET_BLUR_HAS_KAWASE
          compute_down_program_ = vfx_cache.ensureComputeProgram<kit::vfx::VfxComputeProgramId::kKawaseDown>();
          compute_up_program_ = vfx_cache.ensureComputeProgram<kit::vfx::VfxComputeProgramId::kKawaseUp>();
          compute_kawase_supported_ = bgfx::isValid(compute_down_program_) && bgfx::isValid(compute_up_program_);
#endif
        } else if (options.type == BlurType::Gaussian) {
#if REFLET_BLUR_HAS_GAUSSIAN
          compute_gaussian_program_ = vfx_cache.ensureComputeProgram<kit::vfx::VfxComputeProgramId::kBlurGaussian>();
          compute_gaussian_supported_ = bgfx::isValid(compute_gaussian_program_) &&
                                        bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kBlurSigma));
#endif
        } else {
#if REFLET_BLUR_HAS_BOX
          compute_box_program_ = vfx_cache.ensureComputeProgram<kit::vfx::VfxComputeProgramId::kBlurBox>();
          compute_box_supported_ = bgfx::isValid(compute_box_program_);
#endif
        }
      }
    }
#else
    static_cast<void>(options);
#endif
    return true;
  }

  bool Blur::createTargets(uint16_t width,
                           uint16_t height,
                           const ShaderCache& cache,
                           BlurOptions options,
                           bool texture_output) noexcept {
    bool mode_compute_supported = false;
#if REFLET_HAS_COMPUTE_BLUR
#if REFLET_BLUR_HAS_GAUSSIAN
    if (options.type == BlurType::Gaussian) {
      mode_compute_supported = compute_gaussian_supported_;
    } else
#endif
#if REFLET_BLUR_HAS_BOX
    if (options.type == BlurType::Box) {
      mode_compute_supported = compute_box_supported_;
    } else
#endif
    {
#if REFLET_BLUR_HAS_KAWASE
      mode_compute_supported = compute_kawase_supported_;
#endif
    }
#endif
    bgfx::TextureFormat::Enum desired_format = bgfx::TextureFormat::RGBA8;
    uint64_t desired_flags = kClampedRtFlags;
    resolveBlurFormatAndFlags(options, mode_compute_supported, desired_format, desired_flags);

    PassTarget pending[kMaxPasses]{};
    bool reused[kMaxPasses]{};
    const bool separable = isSeparable(options.type);
    const int desired_passes = computeKawasePassCount(options);
    releaseLeasedOutputSlot();
    if (transient_pool_ != nullptr && !separable) {
      if (options.downsample_levels != 0) {
        downsample_.setUseCompute(options.use_compute);
        if (!downsample_.prepare(cache, width, height, options.downsample_levels, desired_format)) {
          return false;
        }
      } else {
        downsample_.releaseTargets();
      }
      if (cached_pool_ == transient_pool_) {
        releaseCachedPyramidSlots();
      }
      for (auto& target : targets_) {
        target = PassTarget{};
      }
#if REFLET_HAS_PROGRESSIVE_BLUR
      half_target_ = PassTarget{};
      cached_far_target_ = PassTarget{};
#endif
      using_pool_ = true;
      active_passes_ = desired_passes;
      target_flags_ = desired_flags;
      target_format_ = desired_format;
      width_ = width;
      height_ = height;
      cached_output_ = BGFX_INVALID_HANDLE;
      invalidatePyramidCache();
      pacer_.setUpdateIntervalFrames(options.update_interval_frames);
      pacer_.reset();
      return true;
    }
    using_pool_ = false;
    const int clamped_desired = std::min(desired_passes, 3);
    const int count = separable && (!texture_output || options.downsample_levels != 0) ? 1 : clamped_desired;
#if REFLET_HAS_PROGRESSIVE_BLUR
    const bool needs_prog_targets =
        !separable && !texture_output &&
        (options.progressive.uniform_mode || (options.progressive.enabled && options.progressive.stop_count > 0u) ||
         options.progressive.corner_radii_px.fastSdfMode() != CornerSymmetry::kZero);
    const bool needs_half_target = needs_prog_targets && !options.progressive.uniform_mode;
#endif
    const bool same_config = (width == width_ && height == height_ && target_flags_ == desired_flags &&
                              target_format_ == desired_format && !separable);
    for (int i = 0; i < kMaxPasses; ++i) {
      if (i < count) {
        // AOSP KawaseBlurDualFilter: initial 1/4x scale (shift = 2), then 1/8x (shift = 3), 1/16x (shift = 4).
        const int shift = options.downsample_levels + (separable ? 0 : (i + 2));
        const auto target_width = std::max<uint16_t>(1, static_cast<uint16_t>((width + ((1u << shift) - 1u)) >> shift));
        const auto target_height =
            std::max<uint16_t>(1, static_cast<uint16_t>((height + ((1u << shift) - 1u)) >> shift));
        if (targets_[i].surface.isValid() && targets_[i].surface.width() == target_width &&
            targets_[i].surface.height() == target_height && target_flags_ == desired_flags &&
            target_format_ == desired_format) {
          reused[i] = true;
        } else {
          PassTarget& target = pending[i];
          if (!target.surface.ensure(target_width, target_height, desired_format, desired_flags)) {
            return false;
          }
          target.texture = target.surface.texture();
        }
      } else if (same_config && i < 3 && targets_[i].surface.isValid()) {
        // Monotonically keep already-allocated pyramid levels to avoid destroying in-flight FBs mid-frame.
        reused[i] = true;
      }
    }
    if (options.downsample_levels != 0) {
      downsample_.setUseCompute(options.use_compute);
      if (!downsample_.prepare(cache, width, height, options.downsample_levels, desired_format)) {
        return false;
      }
    }
    if (options.downsample_levels == 0) {
      downsample_.releaseTargets();
    }
#if REFLET_HAS_PROGRESSIVE_BLUR
    PassTarget pending_half{};
    bool reused_half = false;
    PassTarget pending_far{};
    bool reused_far = false;
    if (!separable) {
      const auto half_w = std::max<uint16_t>(1, static_cast<uint16_t>((width + 1u) >> 1));
      const auto half_h = std::max<uint16_t>(1, static_cast<uint16_t>((height + 1u) >> 1));
      if (same_config && half_target_.surface.isValid() && half_target_.surface.width() == half_w &&
          half_target_.surface.height() == half_h) {
        reused_half = true;
      } else if (needs_half_target) {
        if (half_target_.surface.isValid() && half_target_.surface.width() == half_w &&
            half_target_.surface.height() == half_h && target_flags_ == desired_flags &&
            target_format_ == desired_format) {
          reused_half = true;
        } else if (pending_half.surface.ensure(half_w, half_h, desired_format, desired_flags)) {
          pending_half.texture = pending_half.surface.texture();
        }
      }
      const int shift = options.downsample_levels + 2;
      const auto far_w = std::max<uint16_t>(1, static_cast<uint16_t>((width + ((1u << shift) - 1u)) >> shift));
      const auto far_h = std::max<uint16_t>(1, static_cast<uint16_t>((height + ((1u << shift) - 1u)) >> shift));
      if (same_config && cached_far_target_.surface.isValid() && cached_far_target_.surface.width() == far_w &&
          cached_far_target_.surface.height() == far_h) {
        reused_far = true;
      } else if (needs_prog_targets) {
        if (cached_far_target_.surface.isValid() && cached_far_target_.surface.width() == far_w &&
            cached_far_target_.surface.height() == far_h && target_flags_ == desired_flags &&
            target_format_ == desired_format) {
          reused_far = true;
        } else if (pending_far.surface.ensure(far_w, far_h, desired_format, desired_flags)) {
          pending_far.texture = pending_far.surface.texture();
        }
      }
    }
    for (int i = 0; i < kMaxPasses; ++i) {
      if (!reused[i]) {
        targets_[i] = std::move(pending[i]);
      }
    }
    if (!reused_half) {
      half_target_ = std::move(pending_half);
    }
    if (!reused_far) {
      cached_far_target_ = std::move(pending_far);
    }
#else
    static_cast<void>(same_config);
    for (int i = 0; i < kMaxPasses; ++i) {
      if (!reused[i]) {
        targets_[i] = std::move(pending[i]);
      }
    }
#endif
    active_passes_ = desired_passes;
    target_flags_ = desired_flags;
    target_format_ = desired_format;
    width_ = width;
    height_ = height;
    cached_output_ = BGFX_INVALID_HANDLE;
    invalidatePyramidCache();
    pacer_.setUpdateIntervalFrames(options.update_interval_frames);
    pacer_.reset();
    return true;
  }

  void Blur::invalidatePyramidCache() noexcept {
    cached_has_pyramid_ = false;
#if REFLET_HAS_PROGRESSIVE_BLUR
    cached_is_progressive_ = false;
#endif
    cached_pool_ = nullptr;
    cached_near_slot_ = TransientTargetPoolBase::kInvalidSlot;
    cached_far_slot_ = TransientTargetPoolBase::kInvalidSlot;
    cached_near_lease_ = 0u;
    cached_far_lease_ = 0u;
    cached_pyramid_roi_ = {};
    cached_source_ = BGFX_INVALID_HANDLE;
    cached_near_tex_ = BGFX_INVALID_HANDLE;
    cached_far_tex_ = BGFX_INVALID_HANDLE;
    cached_frame_seq_ = 0u;
    cached_src_w_ = 0u;
    cached_src_h_ = 0u;
    cached_quantized_radius_ = -1;
    cached_type_ = BlurType::DualKawase;
    cached_sample_step_ = 1.0f;
    cached_downsample_levels_ = 0u;
    cached_use_compute_ = false;
  }

  bool Blur::hasProgressivePipeline() const noexcept {
#if REFLET_HAS_PROGRESSIVE_BLUR
    auto& vfx_cache = kit::vfx::VfxShaderCache::instance();
    return bgfx::isValid(progressive_program_) &&
           bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgRect)) &&
           bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgRadii)) &&
           bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgStops0)) &&
           bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgStops1)) &&
           bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgParams)) &&
           bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kProgStyle)) &&
           bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kSharpTex)) &&
           bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kBlurNearTex)) &&
           bgfx::isValid(vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kBlurFarTex));
#else
    return false;
#endif
  }

  bool Blur::canHitPyramidCache(bgfx::TextureHandle source,
                                uint16_t src_w,
                                uint16_t src_h,
                                uint64_t frame_seq,
                                float radius,
                                const BlurProgressiveConfig& progressive,
                                bool texture_output,
                                const Bounds* roi) const noexcept {
#if !REFLET_HAS_PROGRESSIVE_BLUR
    static_cast<void>(source);
    static_cast<void>(src_w);
    static_cast<void>(src_h);
    static_cast<void>(frame_seq);
    static_cast<void>(radius);
    static_cast<void>(progressive);
    static_cast<void>(texture_output);
    static_cast<void>(roi);
    return false;
#else
    if (!initialized_ || !cached_has_pyramid_ || texture_output || frame_seq == 0u || !bgfx::isValid(source) ||
        !hasProgressivePipeline() || !DeviceResource::isCurrent(device_generation_)) {
      return false;
    }
    const bool use_progressive = progressive.uniform_mode || (progressive.enabled && progressive.stop_count > 0u) ||
                                 progressive.corner_radii_px.fastSdfMode() != CornerSymmetry::kZero;
    if (!use_progressive) {
      return false;
    }
    const bool is_non_uniform_progressive = !progressive.uniform_mode;
    const int32_t quantized_radius = static_cast<int32_t>(std::lround(radius * 2.0f));
    // Check cheap scalar keys before touching pool leases or textures.
    if (cached_is_progressive_ != is_non_uniform_progressive || cached_frame_seq_ != frame_seq ||
        cached_source_.idx != source.idx || cached_src_w_ != src_w || cached_src_h_ != src_h ||
        cached_quantized_radius_ != quantized_radius || cached_type_ != options_.type ||
        cached_sample_step_ != options_.sample_step || cached_downsample_levels_ != options_.downsample_levels ||
        cached_use_compute_ != isComputeActive() || !bgfx::isValid(cached_near_tex_) ||
        !bgfx::isValid(cached_far_tex_)) {
      return false;
    }
    if (isNonEmptyBounds(cached_pyramid_roi_)) {
      const Bounds* consumer_roi = isNonEmptyBounds(progressive.pyramid_roi) ? &progressive.pyramid_roi : roi;
      if (consumer_roi == nullptr || !isNonEmptyBounds(*consumer_roi) ||
          !boundsContains(cached_pyramid_roi_, *consumer_roi)) {
        return false;
      }
    }
    const bool use_pool = (transient_pool_ != nullptr && !isSeparable(options_.type));
    constexpr uint8_t kInvalidSlot = TransientTargetPoolBase::kInvalidSlot;
    if (!use_pool) {
      return cached_pool_ == nullptr;
    }
    if (cached_pool_ != transient_pool_ || cached_near_slot_ == kInvalidSlot || cached_far_slot_ == kInvalidSlot) {
      return false;
    }
    if (cached_near_lease_ != 0u && transient_pool_->leaseId(cached_near_slot_) != cached_near_lease_) {
      return false;
    }
    if (cached_far_lease_ != 0u && transient_pool_->leaseId(cached_far_slot_) != cached_far_lease_) {
      return false;
    }
    RenderTarget* near_rt = transient_pool_->get(cached_near_slot_);
    RenderTarget* far_rt = transient_pool_->get(cached_far_slot_);
    return near_rt != nullptr && far_rt != nullptr && near_rt->texture().idx == cached_near_tex_.idx &&
           far_rt->texture().idx == cached_far_tex_.idx;
#endif
  }

  bool Blur::willHitPyramidCache(bgfx::TextureHandle source,
                                 uint16_t src_w,
                                 uint16_t src_h,
                                 const PostEffectParams& params,
                                 const Bounds* roi) const noexcept {
    if (params.user_data == nullptr || params.p[2] <= 0.5f) {
      return false;
    }
    const auto* cfg = static_cast<const BlurProgressiveConfig*>(params.user_data);
    return canHitPyramidCache(source, src_w, src_h, cfg->frame_seq, params.p[0], *cfg, false, roi);
  }

  void Blur::destroyTargets() noexcept {
    releaseLeasedOutputSlot();
    releaseCachedPyramidSlots();
    for (auto& target : targets_) {
      target = PassTarget{};
    }
#if REFLET_HAS_PROGRESSIVE_BLUR
    half_target_ = PassTarget{};
    cached_far_target_ = PassTarget{};
#endif
    using_pool_ = false;
    target_flags_ = 0;
    target_format_ = bgfx::TextureFormat::RGBA8;
    cached_output_ = BGFX_INVALID_HANDLE;
    last_views_consumed_ = 0u;
    invalidatePyramidCache();
    pacer_.reset();
  }

  void Blur::shutdown() noexcept {
    device_guard_.detach();
    downsample_.shutdown();
    destroyTargets();
    cache_ = nullptr;
#if REFLET_BLUR_HAS_KAWASE
    down_program_ = BGFX_INVALID_HANDLE;
    up_program_ = BGFX_INVALID_HANDLE;
#endif
    blit_program_ = BGFX_INVALID_HANDLE;
#if REFLET_BLUR_HAS_GAUSSIAN
    gaussian_program_ = BGFX_INVALID_HANDLE;
#endif
#if REFLET_BLUR_HAS_BOX
    box_program_ = BGFX_INVALID_HANDLE;
#endif
#if REFLET_HAS_PROGRESSIVE_BLUR
    progressive_program_ = BGFX_INVALID_HANDLE;
#endif
#if REFLET_HAS_COMPUTE_BLUR
#if REFLET_BLUR_HAS_KAWASE
    compute_down_program_ = BGFX_INVALID_HANDLE;
    compute_up_program_ = BGFX_INVALID_HANDLE;
    compute_kawase_supported_ = false;
#endif
#if REFLET_BLUR_HAS_GAUSSIAN
    compute_gaussian_program_ = BGFX_INVALID_HANDLE;
    compute_gaussian_supported_ = false;
#endif
#if REFLET_BLUR_HAS_BOX
    compute_box_program_ = BGFX_INVALID_HANDLE;
    compute_box_supported_ = false;
#endif
    use_compute_active_ = false;
#endif
    width_ = 0;
    height_ = 0;
    device_generation_ = 0u;
    initialized_ = false;
    cache_lease_.release();
  }

  void Blur::releaseTargets() noexcept {
    if (!initialized_) {
      return;
    }
    downsample_.releaseTargets();
    destroyTargets();
    width_ = 0;
    height_ = 0;
    cached_output_ = BGFX_INVALID_HANDLE;
    pacer_.reset();
  }

  bool Blur::resize(uint16_t width, uint16_t height) noexcept {
    return initialized_ && prepare(width, height, *cache_, options_, texture_output_);
  }

  void Blur::setType(BlurType type) noexcept {
    type = resolveBlurTypeFallback(type);
    if (!initialized_) {
      options_.type = type;
      return;
    }
    auto options = options_;
    options.type = type;
    static_cast<void>(prepare(width_, height_, *cache_, options, texture_output_));
  }

  void Blur::setPrecision(BlurPrecision precision) noexcept {
    if (!initialized_) {
      options_.precision = precision;
      return;
    }
    if (options_.precision == precision) {
      return;
    }
    auto options = options_;
    options.precision = precision;
    static_cast<void>(prepare(width_, height_, *cache_, options, texture_output_));
  }

  uint8_t Blur::passCount(bool texture_output) const noexcept {
    if (isSeparable(options_.type)) {
      return static_cast<uint8_t>(options_.downsample_levels + 2 +
                                  (!texture_output && options_.downsample_levels > 0 ? 1 : 0));
    }
    // 1 initial downscale + filter_passes down + filter_passes up + optional 1/2x progressive bridge + composite.
    // active_passes_ == 1 + filter_passes, so 2 * active_passes_ - 1 == 1 + 2 * filter_passes.
    return static_cast<uint8_t>(options_.downsample_levels + 2 * active_passes_ + (texture_output ? 0 : 2));
  }

  void Blur::renderPass(bgfx::ViewId view,
                        bgfx::FrameBufferHandle framebuffer,
                        uint16_t width,
                        uint16_t height,
                        bgfx::TextureHandle source,
                        bgfx::ProgramHandle program,
                        bgfx::UniformHandle sampler,
                        float step_x,
                        float step_y,
                        float scale,
                        float extra_w,
                        const Bounds* roi,
                        bool blend_src_over) noexcept {
    if (!bgfx::isValid(source) || !bgfx::isValid(program)) [[unlikely]] {
      return;
    }

    bgfx::setViewRect(view, 0, 0, width, height);
    uint16_t clear_flags = blend_src_over ? BGFX_CLEAR_NONE : BGFX_CLEAR_COLOR;
    if (roi != nullptr && width_ > 0 && height_ > 0) {
      uint16_t sx = 0;
      uint16_t sy = 0;
      uint16_t sw = width;
      uint16_t sh = height;
      if (!computeScaledRoi(*roi, padding(), width_, height_, width, height, sx, sy, sw, sh)) {
        return;
      }
      bgfx::setViewScissor(view, sx, sy, sw, sh);
      clear_flags = BGFX_CLEAR_NONE;
    } else {
      bgfx::setViewScissor(view, 0, 0, 0, 0);
    }
    bgfx::setViewFrameBuffer(view, framebuffer);
    // Fullscreen overwrite: LOAD_OP_CLEAR avoids stale DRAM tile reads on mobile TBDR.
    bgfx::setViewClear(view, clear_flags, 0x00000000u);
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);

    constexpr uint32_t kSamplerFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    bgfx::setTexture(0, sampler, source, kSamplerFlags);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kBlurOffset, step_x, step_y, scale, extra_w);

    const uint64_t state = blend_src_over
                               ? (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                                  BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA))
                               : (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
    static_cast<void>(kit::vfx::FullscreenPass::submitProgram(view, program, state));
  }

  void Blur::renderProgressiveBands(bgfx::ViewId view,
                                    bgfx::FrameBufferHandle framebuffer,
                                    uint16_t width,
                                    uint16_t height,
                                    bgfx::TextureHandle sharp_source,
                                    bgfx::TextureHandle blurred_source,
                                    const BlurProgressiveConfig& config,
                                    const Bounds* roi) noexcept {
    const bgfx::UniformHandle u_blit_tex =
        kit::vfx::VfxShaderCache::instance().ensureUniform(kit::vfx::VfxUniformId::kBlitTex);
    if (!bgfx::isValid(sharp_source) || !bgfx::isValid(blurred_source) || !bgfx::isValid(blit_program_) ||
        !bgfx::isValid(u_blit_tex) || !kit::vfx::VfxShaderCache::instance().ensureQuad() || width == 0 || height == 0)
        [[unlikely]] {
      return;
    }

    uint16_t rx = 0;
    uint16_t ry = 0;
    uint16_t rw = width;
    uint16_t rh = height;
    uint16_t clear_flags = BGFX_CLEAR_COLOR;
    if (roi != nullptr) {
      if (!computeScaledRoi(*roi, 0.0f, width, height, width, height, rx, ry, rw, rh)) {
        return;
      }
      clear_flags = BGFX_CLEAR_NONE;
    }

    bgfx::setViewRect(view, 0, 0, width, height);
    bgfx::setViewScissor(view, rx, ry, rw, rh);
    bgfx::setViewFrameBuffer(view, framebuffer);
    bgfx::setViewClear(view, clear_flags, 0x00000000u);
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);

    constexpr uint32_t kSamplerFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    constexpr uint64_t kOpaqueState = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A;
    constexpr uint64_t kFactorBlendState = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                                           BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_FACTOR, BGFX_STATE_BLEND_INV_FACTOR);

    // Base pass: crisp unblurred backdrop across the active ROI.
    bgfx::setTexture(0, u_blit_tex, sharp_source, kSamplerFlags);
    if (!kit::vfx::VfxShaderCache::instance().bindQuad()) {
      return;
    }
    bgfx::setState(kOpaqueState);
    bgfx::submit(view, blit_program_);

    auto makeBlendRgba = [](float strength) noexcept -> uint32_t {
      const uint32_t a = static_cast<uint32_t>(std::lround(std::clamp(strength, 0.0f, 1.0f) * 255.0f));
      return (a << 24u) | (a << 16u) | (a << 8u) | a;
    };

    if (config.direction == BlurGradientDirection::Radial) {
      constexpr uint32_t kRings = 10u;
      constexpr uint32_t kSegs = 24u;
      const bgfx::Caps* caps = bgfx::getCaps();
      const bool origin_bl = (caps != nullptr) ? caps->originBottomLeft : false;
      const bgfx::VertexLayout& layout = FullscreenQuad::posTexLayout();
      const float fw = static_cast<float>(width);
      const float fh = static_cast<float>(height);
      const float cx_px = static_cast<float>(rx) + static_cast<float>(rw) * 0.5f;
      const float cy_px = static_cast<float>(ry) + static_cast<float>(rh) * 0.5f;
      const float half_w = std::max(1.0f, static_cast<float>(rw) * 0.5f);
      const float half_h = std::max(1.0f, static_cast<float>(rh) * 0.5f);
      const float max_rx = half_w * 1.41421356f;
      const float max_ry = half_h * 1.41421356f;

      bool radial_submitted = false;
      const uint32_t ring_verts = (kSegs + 1u) * 2u;
      const uint32_t ring_indices = kSegs * 6u;

      if (bgfx::getAvailTransientVertexBuffer(ring_verts, layout) >= ring_verts &&
          bgfx::getAvailTransientIndexBuffer(ring_indices) >= ring_indices) {
        for (uint32_t r_idx = 0u; r_idx < kRings; ++r_idx) {
          const float t0 = static_cast<float>(r_idx) / static_cast<float>(kRings);
          const float t1 = static_cast<float>(r_idx + 1u) / static_cast<float>(kRings);
          const float strength = config.sampleStrength((t0 + t1) * 0.5f);
          if (strength <= 0.002f) {
            continue;
          }
          if (bgfx::getAvailTransientVertexBuffer(ring_verts, layout) < ring_verts ||
              bgfx::getAvailTransientIndexBuffer(ring_indices) < ring_indices) {
            break;
          }
          bgfx::TransientVertexBuffer tvb{};
          bgfx::TransientIndexBuffer tib{};
          bgfx::allocTransientVertexBuffer(&tvb, ring_verts, layout);
          bgfx::allocTransientIndexBuffer(&tib, ring_indices);
          auto* verts = reinterpret_cast<ScreenQuadVertex*>(tvb.data);
          auto* indices = reinterpret_cast<uint16_t*>(tib.data);

          const float in_rx = max_rx * t0;
          const float in_ry = max_ry * t0;
          const float out_rx = max_rx * t1;
          const float out_ry = max_ry * t1;
          constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
          for (uint32_t s = 0u; s <= kSegs; ++s) {
            const float angle = kTwoPi * (static_cast<float>(s) / static_cast<float>(kSegs));
            const float ca = std::cos(angle);
            const float sa = std::sin(angle);
            const float p0x = cx_px + ca * in_rx;
            const float p0y = cy_px + sa * in_ry;
            const float p1x = cx_px + ca * out_rx;
            const float p1y = cy_px + sa * out_ry;
            const float u0 = p0x / fw;
            const float u1 = p1x / fw;
            const float v0 = origin_bl ? (1.0f - p0y / fh) : (p0y / fh);
            const float v1 = origin_bl ? (1.0f - p1y / fh) : (p1y / fh);
            verts[s * 2u] = {u0 * 2.0f - 1.0f, 1.0f - (p0y / fh) * 2.0f, u0, v0};
            verts[s * 2u + 1u] = {u1 * 2.0f - 1.0f, 1.0f - (p1y / fh) * 2.0f, u1, v1};
          }
          uint32_t idx_pos = 0u;
          for (uint32_t s = 0u; s < kSegs; ++s) {
            const auto i0 = static_cast<uint16_t>(s * 2u);
            const auto i1 = static_cast<uint16_t>(i0 + 1u);
            const auto i2 = static_cast<uint16_t>(i0 + 2u);
            const auto i3 = static_cast<uint16_t>(i0 + 3u);
            indices[idx_pos++] = i0;
            indices[idx_pos++] = i1;
            indices[idx_pos++] = i3;
            indices[idx_pos++] = i0;
            indices[idx_pos++] = i3;
            indices[idx_pos++] = i2;
          }

          bgfx::setScissor(rx, ry, rw, rh);
          bgfx::setTexture(0, u_blit_tex, blurred_source, kSamplerFlags);
          bgfx::setVertexBuffer(0, &tvb);
          bgfx::setIndexBuffer(&tib);
          if (strength >= 0.998f) {
            bgfx::setState(kOpaqueState);
          } else {
            bgfx::setState(kFactorBlendState, makeBlendRgba(strength));
          }
          bgfx::submit(view, blit_program_);
          radial_submitted = true;
        }
      }
      if (!radial_submitted) {
        const float avg = config.sampleStrength(0.5f);
        if (avg > 0.002f) {
          bgfx::setScissor(rx, ry, rw, rh);
          bgfx::setTexture(0, u_blit_tex, blurred_source, kSamplerFlags);
          if (!kit::vfx::VfxShaderCache::instance().bindQuad()) {
            return;
          }
          if (avg >= 0.998f) {
            bgfx::setState(kOpaqueState);
          } else {
            bgfx::setState(kFactorBlendState, makeBlendRgba(avg));
          }
          bgfx::submit(view, blit_program_);
        }
      }
      return;
    }

    // Vertical / Horizontal: non-overlapping scissor strips blended via hardware constant blend factor.
    const bool vertical = (config.direction == BlurGradientDirection::Vertical);
    const uint16_t extent = vertical ? rh : rw;
    const uint16_t kBands = static_cast<uint16_t>(std::clamp<int>(extent / 4, 1, 16));
    for (uint16_t i = 0u; i < kBands; ++i) {
      const float t0 = static_cast<float>(i) / static_cast<float>(kBands);
      const float t1 = static_cast<float>(i + 1u) / static_cast<float>(kBands);
      const float strength = config.sampleStrength((t0 + t1) * 0.5f);
      if (strength <= 0.002f) {
        continue;
      }
      const uint16_t b0 = static_cast<uint16_t>(static_cast<uint32_t>(extent) * i / kBands);
      const uint16_t b1 =
          (i + 1u == kBands) ? extent : static_cast<uint16_t>(static_cast<uint32_t>(extent) * (i + 1u) / kBands);
      if (b1 <= b0) {
        continue;
      }
      const uint16_t sx = vertical ? rx : static_cast<uint16_t>(rx + b0);
      const uint16_t sy = vertical ? static_cast<uint16_t>(ry + b0) : ry;
      const uint16_t sw = vertical ? rw : static_cast<uint16_t>(b1 - b0);
      const uint16_t sh = vertical ? static_cast<uint16_t>(b1 - b0) : rh;
      bgfx::setScissor(sx, sy, sw, sh);
      bgfx::setTexture(0, u_blit_tex, blurred_source, kSamplerFlags);
      if (!kit::vfx::VfxShaderCache::instance().bindQuad()) {
        return;
      }
      if (strength >= 0.998f) {
        bgfx::setState(kOpaqueState);
      } else {
        bgfx::setState(kFactorBlendState, makeBlendRgba(strength));
      }
      bgfx::submit(view, blit_program_);
    }
  }

  void Blur::renderProgressivePass(bgfx::ViewId view,
                                   bgfx::FrameBufferHandle framebuffer,
                                   uint16_t width,
                                   uint16_t height,
                                   bgfx::TextureHandle sharp_source,
                                   bgfx::TextureHandle near_source,
                                   bgfx::TextureHandle far_source,
                                   const BlurProgressiveConfig& config,
                                   const Bounds* roi) noexcept {
#if !REFLET_HAS_PROGRESSIVE_BLUR
    static_cast<void>(view);
    static_cast<void>(framebuffer);
    static_cast<void>(width);
    static_cast<void>(height);
    static_cast<void>(sharp_source);
    static_cast<void>(near_source);
    static_cast<void>(far_source);
    static_cast<void>(config);
    static_cast<void>(roi);
    return;
#else
    if (!hasProgressivePipeline() || !bgfx::isValid(sharp_source) || !bgfx::isValid(near_source) ||
        !bgfx::isValid(far_source) || width == 0 || height == 0) [[unlikely]] {
      return;
    }

    const float fw = static_cast<float>(width);
    const float fh = static_cast<float>(height);
    float rect_vec[4] = {0.0f, 0.0f, fw, fh};

    bgfx::setViewRect(view, 0, 0, width, height);
    if (roi != nullptr) {
      uint16_t sx = 0;
      uint16_t sy = 0;
      uint16_t sw = width;
      uint16_t sh = height;
      // Expand scissor by 1 px so subpixel SDF antialiasing fringes are never clipped.
      if (!computeScaledRoi(*roi, 1.0f, width, height, width, height, sx, sy, sw, sh)) {
        return;
      }
      bgfx::setViewScissor(view, sx, sy, sw, sh);
      rect_vec[0] = roi->x;
      rect_vec[1] = roi->y;
      rect_vec[2] = std::max(0.0f, roi->width);
      rect_vec[3] = std::max(0.0f, roi->height);
    } else {
      bgfx::setViewScissor(view, 0, 0, 0, 0);
    }
    bgfx::setViewFrameBuffer(view, framebuffer);
    bgfx::setViewClear(view, BGFX_CLEAR_NONE);
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);

    const float radii_vec[4] = {
        std::max(0.0f, config.corner_radii_px.top_left),
        std::max(0.0f, config.corner_radii_px.top_right),
        std::max(0.0f, config.corner_radii_px.bottom_right),
        std::max(0.0f, config.corner_radii_px.bottom_left),
    };

    // Forward all 4 stops of BackdropSpatialSpec in sorted position order (zero allocation).
    std::array<BlurStop, BlurProgressiveConfig::kMaxStops> sorted_stops = {
        BlurStop{0.0f, 1.0f},
        BlurStop{1.0f, 1.0f},
        BlurStop{1.0f, 1.0f},
        BlurStop{1.0f, 1.0f},
    };
    const bool is_uniform = config.uniform_mode || !config.enabled || config.stop_count == 0u;
    if (!is_uniform) {
      const float max_r = config.maxIntensity();
      const size_t n = std::min(config.stop_count, BlurProgressiveConfig::kMaxStops);
      if (max_r <= 1e-6f) {
        sorted_stops = {BlurStop{0.0f, 0.0f}, BlurStop{1.0f, 0.0f}, BlurStop{1.0f, 0.0f}, BlurStop{1.0f, 0.0f}};
      } else if (n == 1u) {
        const float v = std::clamp(config.stops[0].intensity / max_r, 0.0f, 1.0f);
        sorted_stops = {BlurStop{0.0f, v}, BlurStop{1.0f, v}, BlurStop{1.0f, v}, BlurStop{1.0f, v}};
      } else {
        for (size_t i = 0u; i < n; ++i) {
          sorted_stops[i] =
              BlurStop{config.stops[i].position, std::clamp(config.stops[i].intensity / max_r, 0.0f, 1.0f)};
        }
        // Stable insertion sort on at most 4 elements.
        for (size_t i = 1u; i < n; ++i) {
          const BlurStop key = sorted_stops[i];
          size_t j = i;
          while (j > 0u && sorted_stops[j - 1u].position > key.position) {
            sorted_stops[j] = sorted_stops[j - 1u];
            --j;
          }
          sorted_stops[j] = key;
        }
        for (size_t i = n; i < BlurProgressiveConfig::kMaxStops; ++i) {
          sorted_stops[i] = sorted_stops[n - 1u];
        }
      }
    }

    const bgfx::Caps* caps = bgfx::getCaps();
    const bool origin_bl = (caps != nullptr) ? caps->originBottomLeft : false;
    const float mode_val = is_uniform ? 3.0f : static_cast<float>(config.direction);
    const float falloff = (config.edge_falloff > 0.0f) ? config.edge_falloff : 1.0f;

    kit::vfx::FullscreenPass::setTexture(0u, kit::vfx::VfxUniformId::kSharpTex, sharp_source);
    kit::vfx::FullscreenPass::setTexture(1u, kit::vfx::VfxUniformId::kBlurNearTex, near_source);
    kit::vfx::FullscreenPass::setTexture(2u, kit::vfx::VfxUniformId::kBlurFarTex, far_source);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kProgRect, rect_vec[0], rect_vec[1], rect_vec[2],
                                      rect_vec[3]);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kProgRadii, radii_vec[0], radii_vec[1], radii_vec[2],
                                      radii_vec[3]);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kProgStops0, sorted_stops[0].position,
                                      sorted_stops[0].intensity, sorted_stops[1].position, sorted_stops[1].intensity);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kProgStops1, sorted_stops[2].position,
                                      sorted_stops[2].intensity, sorted_stops[3].position, sorted_stops[3].intensity);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kProgParams, mode_val, falloff, fw, origin_bl ? -fh : fh);
    kit::vfx::FullscreenPass::setVec4(kit::vfx::VfxUniformId::kProgStyle, std::max(0.0f, config.vibrancy),
                                      std::max(0.0f, config.brightness), std::max(0.0f, config.dither),
                                      std::clamp(active_crossfade_, 0.0f, 1.0f));

    // Preserve dst alpha (1.0) on Wayland/RGBA swapchains so progressive seams never punch holes to desktop.
    constexpr uint64_t kAlphaBlendState =
        BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
        BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA, BGFX_STATE_BLEND_ONE,
                                       BGFX_STATE_BLEND_INV_SRC_ALPHA);
    static_cast<void>(kit::vfx::FullscreenPass::submitProgram(view, progressive_program_, kAlphaBlendState));
#endif
  }

  bool Blur::applyProgressive(bgfx::ViewId first_view,
                              bgfx::TextureHandle source,
                              uint16_t source_width,
                              uint16_t source_height,
                              const BlurProgressiveConfig& config,
                              bgfx::FrameBufferHandle target_fb,
                              const Bounds* roi) noexcept {
    if (!initialized_ || !bgfx::isValid(source) || source_width == 0 || source_height == 0) {
      return false;
    }
    if (!config.enabled || config.stop_count == 0u || config.maxIntensity() <= 0.01f) {
      blit(first_view, source, width_, height_, target_fb, roi);
      return true;
    }
    const BlurProgressiveConfig prev_prog = options_.progressive;
    const float prev_radius = options_.radius;
    options_.progressive = config;
    options_.radius = std::max(options_.radius, config.maxIntensity());
    const bgfx::TextureHandle out = record(first_view, source, source_width, source_height, target_fb, false, roi);
    options_.progressive = prev_prog;
    options_.radius = prev_radius;
    return bgfx::isValid(out);
  }

#if REFLET_HAS_COMPUTE_BLUR
  namespace {

    void dispatchBlurComputeKernel(bgfx::ViewId view,
                                   uint16_t base_width,
                                   uint16_t base_height,
                                   float blur_padding,
                                   uint16_t dst_width,
                                   uint16_t dst_height,
                                   bgfx::TextureHandle source,
                                   bgfx::TextureHandle dst_texture,
                                   bgfx::TextureFormat::Enum dst_format,
                                   bgfx::ProgramHandle program,
                                   const float (&offset)[4],
                                   uint32_t group_size,
                                   const Bounds* roi,
                                   float sigma_inv_2s2 = 0.0f) noexcept {
      if (!bgfx::isValid(source) || !bgfx::isValid(dst_texture) || !bgfx::isValid(program) || dst_width == 0 ||
          dst_height == 0) [[unlikely]] {
        return;
      }

      auto& vfx_cache = kit::vfx::VfxShaderCache::instance();
      const bgfx::UniformHandle u_src_tex = vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kSrcTex);
      const bgfx::UniformHandle u_blur_offset = vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kBlurOffset);
      const bgfx::UniformHandle u_compute_dst_size = vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kComputeDstSize);
      const bgfx::UniformHandle u_blur_roi = vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kBlurRoi);
      if (!bgfx::isValid(u_src_tex)) [[unlikely]] {
        return;
      }

      constexpr uint32_t kSamplerFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
      bgfx::setTexture(0, u_src_tex, source, kSamplerFlags);
      bgfx::setImage(1, dst_texture, 0, bgfx::Access::Write, dst_format);

      if (bgfx::isValid(u_blur_offset)) [[likely]] {
        bgfx::setUniform(u_blur_offset, offset);
      }
      if (bgfx::isValid(u_compute_dst_size)) [[likely]] {
        const float dst_size[4] = {
            static_cast<float>(dst_width),
            static_cast<float>(dst_height),
            1.0f / static_cast<float>(dst_width),
            1.0f / static_cast<float>(dst_height),
        };
        bgfx::setUniform(u_compute_dst_size, dst_size);
      }

      uint32_t dispatch_w = dst_width;
      uint32_t dispatch_h = dst_height;
      float roi_vec[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      if (roi != nullptr && base_width > 0 && base_height > 0) {
        uint16_t sx = 0;
        uint16_t sy = 0;
        uint16_t sw = dst_width;
        uint16_t sh = dst_height;
        if (!computeScaledRoi(*roi, blur_padding, base_width, base_height, dst_width, dst_height, sx, sy, sw, sh)) {
          return;
        }
        roi_vec[0] = static_cast<float>(sx);
        roi_vec[1] = static_cast<float>(sy);
        roi_vec[2] = static_cast<float>(sw);
        roi_vec[3] = static_cast<float>(sh);
        dispatch_w = sw;
        dispatch_h = sh;
      }
      if (bgfx::isValid(u_blur_roi)) [[likely]] {
        bgfx::setUniform(u_blur_roi, roi_vec);
      }
      if (sigma_inv_2s2 > 0.0f) {
        const bgfx::UniformHandle u_sigma = vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kBlurSigma);
        if (bgfx::isValid(u_sigma)) [[likely]] {
          const float sigma_vec[4] = {sigma_inv_2s2, 0.0f, 0.0f, 0.0f};
          bgfx::setUniform(u_sigma, sigma_vec);
        }
      }

      const uint32_t groups_x = (dispatch_w + group_size - 1u) / group_size;
      const uint32_t groups_y = (dispatch_h + group_size - 1u) / group_size;
      bgfx::dispatch(view, program, groups_x, groups_y, 1u);
    }

  }  // namespace
#endif

  void Blur::renderComputePass(bgfx::ViewId view,
                               uint16_t dst_width,
                               uint16_t dst_height,
                               bgfx::TextureHandle source,
                               bgfx::TextureHandle dst_texture,
                               bgfx::ProgramHandle program,
                               float step_x,
                               float step_y,
                               float scale,
                               const Bounds* roi) noexcept {
#if REFLET_HAS_COMPUTE_BLUR && REFLET_BLUR_HAS_KAWASE
    // `scale` carries in_blurOffset (dst px) and `step_x, step_y` carry inv_dst_texel_size.
    // Callers using the AOSP heptagon compute path encode frosted mode as negative cross-fade via `renderComputePass`.
    const bool frosted_down = (options_.type == BlurType::Frosted && program.idx == compute_down_program_.idx);
    const float offset[4] = {step_x, step_y, scale, frosted_down ? -1.0f : 1.0f};
    dispatchBlurComputeKernel(view, width_, height_, padding(), dst_width, dst_height, source, dst_texture,
                              target_format_, program, offset, 8u, roi);
#else
    static_cast<void>(view);
    static_cast<void>(dst_width);
    static_cast<void>(dst_height);
    static_cast<void>(source);
    static_cast<void>(dst_texture);
    static_cast<void>(program);
    static_cast<void>(step_x);
    static_cast<void>(step_y);
    static_cast<void>(scale);
    static_cast<void>(roi);
#endif
  }

  void Blur::renderComputeSeparablePass(bgfx::ViewId view,
                                        uint16_t dst_width,
                                        uint16_t dst_height,
                                        bgfx::TextureHandle source,
                                        bgfx::TextureHandle dst_texture,
                                        bgfx::ProgramHandle program,
                                        float stride_x,
                                        float stride_y,
                                        bool vertical,
                                        float step_px,
                                        float inv_2s2,
                                        const Bounds* roi) noexcept {
#if REFLET_HAS_COMPUTE_BLUR
    const float z_packed = (vertical ? 1.0f : 0.0f) + static_cast<float>(resolveBlurTier(options_.quality)) * 2.0f;
    const float offset[4] = {stride_x, stride_y, z_packed, step_px};
    dispatchBlurComputeKernel(view, width_, height_, padding(), dst_width, dst_height, source, dst_texture,
                              target_format_, program, offset, 16u, roi, inv_2s2);
#else
    static_cast<void>(view);
    static_cast<void>(dst_width);
    static_cast<void>(dst_height);
    static_cast<void>(source);
    static_cast<void>(dst_texture);
    static_cast<void>(program);
    static_cast<void>(stride_x);
    static_cast<void>(stride_y);
    static_cast<void>(vertical);
    static_cast<void>(step_px);
    static_cast<void>(inv_2s2);
    static_cast<void>(roi);
#endif
  }

  bgfx::TextureHandle Blur::process(bgfx::ViewId first_view,
                                    bgfx::TextureHandle source,
                                    uint16_t source_width,
                                    uint16_t source_height,
                                    bgfx::FrameBufferHandle target_fb,
                                    const Bounds* roi) noexcept {
    return record(first_view, source, source_width, source_height, target_fb, false, roi);
  }

  bgfx::TextureHandle Blur::processToTexture(bgfx::ViewId first_view,
                                             bgfx::TextureHandle source,
                                             const Bounds* roi) noexcept {
    return record(first_view, source, width_, height_, BGFX_INVALID_HANDLE, true, roi);
  }

  bgfx::TextureHandle Blur::record(bgfx::ViewId first_view,
                                   bgfx::TextureHandle source,
                                   uint16_t source_width,
                                   uint16_t source_height,
                                   bgfx::FrameBufferHandle target_fb,
                                   bool texture_output,
                                   const Bounds* roi) noexcept {
    last_views_consumed_ = 0u;
    if (!initialized_ || !DeviceResource::canAllocate() || !DeviceResource::isCurrent(device_generation_) ||
        !bgfx::isValid(source) || source_width == 0 || source_height == 0 || (texture_output && !texture_output_)) {
      return BGFX_INVALID_HANDLE;
    }
    const bgfx::ViewId orig_first_view = first_view;
    auto& vfx_cache = kit::vfx::VfxShaderCache::instance();
    const bgfx::UniformHandle u_src_tex = vfx_cache.ensureUniform(kit::vfx::VfxUniformId::kSrcTex);
    if (!bgfx::isValid(u_src_tex)) {
      return BGFX_INVALID_HANDLE;
    }
    for (const PassTarget& target : targets_) {
      if (bgfx::isValid(target.surface.handle()) &&
          (source.idx == target.texture.idx || target_fb.idx == target.surface.handle().idx)) {
        return BGFX_INVALID_HANDLE;
      }
    }
#if REFLET_HAS_PROGRESSIVE_BLUR
    if (bgfx::isValid(half_target_.surface.handle()) &&
        (source.idx == half_target_.texture.idx || target_fb.idx == half_target_.surface.handle().idx)) {
      return BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(cached_far_target_.surface.handle()) &&
        (source.idx == cached_far_target_.texture.idx || target_fb.idx == cached_far_target_.surface.handle().idx)) {
      return BGFX_INVALID_HANDLE;
    }
#endif

    const bool use_pool = (transient_pool_ != nullptr && !isSeparable(options_.type));
    const bool use_progressive_shader =
        !texture_output && hasProgressivePipeline() &&
        (options_.progressive.uniform_mode || (options_.progressive.enabled && options_.progressive.stop_count > 0u) ||
         options_.progressive.corner_radii_px.fastSdfMode() != CornerSymmetry::kZero);
    const bool is_non_uniform_progressive = use_progressive_shader && !options_.progressive.uniform_mode;
    const int32_t quantized_radius = static_cast<int32_t>(std::lround(options_.radius * 2.0f));
    constexpr uint8_t kInvalidSlot = TransientTargetPoolBase::kInvalidSlot;
    const bool pyramid_cache_hit = canHitPyramidCache(source, source_width, source_height, active_frame_seq_,
                                                      options_.radius, options_.progressive, texture_output, roi);
    const uint32_t max_views = bgfx::getCaps()->limits.maxViews;
    if (pyramid_cache_hit) {
      if (static_cast<uint32_t>(first_view) + 1u > max_views) {
        return BGFX_INVALID_HANDLE;
      }
      renderProgressivePass(first_view, target_fb, width_, height_, source, cached_near_tex_, cached_far_tex_,
                            options_.progressive, roi);
      last_views_consumed_ = 1u;
      return cached_far_tex_;
    }
    if (static_cast<uint32_t>(first_view) + passCount(texture_output) > max_views) {
      return BGFX_INVALID_HANDLE;
    }

    const Bounds* coverage_roi = nullptr;
    if (use_progressive_shader && active_frame_seq_ != 0u) {
      if (isNonEmptyBounds(options_.progressive.pyramid_roi)) {
        coverage_roi = &options_.progressive.pyramid_roi;
      }
    } else {
      coverage_roi = roi;
    }
    Bounds expanded_pyramid_roi{};
    const Bounds* pyramid_roi = nullptr;
    if (coverage_roi != nullptr && isNonEmptyBounds(*coverage_roi)) {
      const float clamped_r = std::clamp(options_.radius, 0.0f, 250.0f);
      const float margin = std::ceil(clamped_r * 3.0f) + 16.0f;
      const Bounds full_target(0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_));
      expanded_pyramid_roi = coverage_roi->expanded(margin, margin).intersection(full_target);
      const bool covers_full = expanded_pyramid_roi.x <= 0.0f && expanded_pyramid_roi.y <= 0.0f &&
                               expanded_pyramid_roi.right() >= static_cast<float>(width_) &&
                               expanded_pyramid_roi.bottom() >= static_cast<float>(height_);
      if (!covers_full && isNonEmptyBounds(expanded_pyramid_roi)) {
        pyramid_roi = &expanded_pyramid_roi;
      }
    }

    if (!use_pool && options_.update_interval_frames > 1) {
      pacer_.setUpdateIntervalFrames(options_.update_interval_frames);
      const TemporalDecision decision = pacer_.step();
      if (!decision.should_update && bgfx::isValid(cached_output_)) {
        if (!texture_output) {
          blit(first_view, cached_output_, width_, height_, target_fb, roi);
          last_views_consumed_ = 1u;
        }
        return cached_output_;
      }
    }

    bgfx::TextureHandle current = source;
    uint16_t current_width = source_width;
    uint16_t current_height = source_height;
    if (options_.downsample_levels != 0) {
      if (source_width != width_ || source_height != height_ || target_fb.idx == downsample_.framebuffer().idx) {
        return BGFX_INVALID_HANDLE;
      }
      current = downsample_.process(first_view, source);
      if (!bgfx::isValid(current)) {
        return BGFX_INVALID_HANDLE;
      }
      current_width = downsample_.width();
      current_height = downsample_.height();
      first_view = static_cast<bgfx::ViewId>(first_view + options_.downsample_levels);
    }

    const int tier = resolveBlurTier(options_.quality);
    const float tier_f = static_cast<float>(tier);

#if REFLET_BLUR_HAS_GAUSSIAN || REFLET_BLUR_HAS_BOX
    if (isSeparable(options_.type)) {
#if REFLET_BLUR_HAS_GAUSSIAN && REFLET_BLUR_HAS_BOX
      const auto frag_prog = options_.type == BlurType::Gaussian ? gaussian_program_ : box_program_;
#elif REFLET_BLUR_HAS_GAUSSIAN
      const auto frag_prog = gaussian_program_;
#else
      const auto frag_prog = box_program_;
#endif
      const PassTarget& work = targets_[0];
      // Keep tap spacing <= 1.05 working texels so bilinear-paired taps never skip texels or ghost.
      const float downsample_scale = static_cast<float>(1u << std::min<uint8_t>(options_.downsample_levels, 4u));
      const float working_radius = options_.radius / downsample_scale;
      const float max_spacing = (options_.type == BlurType::Box) ? 1.0f : 1.05f;
      const float spacing = std::clamp(working_radius * 0.16f * options_.sample_step, 0.0f, max_spacing);
      const float sigma = std::clamp(working_radius * 0.45f, 0.75f, 5.0f);
      const float inv_2s2 = (options_.type == BlurType::Gaussian) ? (1.0f / (2.0f * sigma * sigma)) : 0.0f;
      const auto horizontal = work.texture;
      const bool reduced = options_.downsample_levels != 0;
      const bgfx::FrameBufferHandle vertical_target = reduced          ? downsample_.framebuffer()
                                                      : texture_output ? targets_[1].surface.handle()
                                                                       : target_fb;
#if REFLET_HAS_COMPUTE_BLUR
      if (use_compute_active_) {
#if REFLET_BLUR_HAS_GAUSSIAN && REFLET_BLUR_HAS_BOX
        const auto compute_prog =
            (options_.type == BlurType::Gaussian) ? compute_gaussian_program_ : compute_box_program_;
#elif REFLET_BLUR_HAS_GAUSSIAN
        const auto compute_prog = compute_gaussian_program_;
#else
        const auto compute_prog = compute_box_program_;
#endif
        const float step_px = spacing * static_cast<float>(work.surface.width()) / static_cast<float>(current_width);
        renderComputeSeparablePass(first_view, work.surface.width(), work.surface.height(), current, work.texture,
                                   compute_prog, spacing / static_cast<float>(current_width), 0.0f, false, step_px,
                                   inv_2s2, pyramid_roi);
        if (reduced && downsample_.isComputeActive()) {
          renderComputeSeparablePass(static_cast<bgfx::ViewId>(first_view + 1), work.surface.width(),
                                     work.surface.height(), horizontal, downsample_.texture(), compute_prog, 0.0f,
                                     spacing / static_cast<float>(current_height), true, step_px, inv_2s2, pyramid_roi);
        } else if (!reduced && texture_output) {
          renderComputeSeparablePass(static_cast<bgfx::ViewId>(first_view + 1), work.surface.width(),
                                     work.surface.height(), horizontal, targets_[1].texture, compute_prog, 0.0f,
                                     spacing / static_cast<float>(current_height), true, step_px, inv_2s2, pyramid_roi);
        } else {
          renderPass(static_cast<bgfx::ViewId>(first_view + 1), vertical_target, work.surface.width(),
                     work.surface.height(), horizontal, frag_prog, u_src_tex, 0.0f,
                     spacing / static_cast<float>(current_height), tier_f, inv_2s2, pyramid_roi);
        }
      } else
#endif
      {
        renderPass(first_view, work.surface.handle(), work.surface.width(), work.surface.height(), current, frag_prog,
                   u_src_tex, spacing / static_cast<float>(current_width), 0.0f, tier_f, inv_2s2, pyramid_roi);
        renderPass(static_cast<bgfx::ViewId>(first_view + 1), vertical_target, work.surface.width(),
                   work.surface.height(), horizontal, frag_prog, u_src_tex, 0.0f,
                   spacing / static_cast<float>(current_height), tier_f, inv_2s2, pyramid_roi);
      }
      bgfx::ViewId end_view = static_cast<bgfx::ViewId>(first_view + 2);
      if (!reduced && !texture_output) {
        last_views_consumed_ = static_cast<uint8_t>(end_view - orig_first_view);
        return bgfx::isValid(target_fb) ? bgfx::getTexture(target_fb) : bgfx::TextureHandle{bgfx::kInvalidHandle};
      }
      const auto result = reduced ? downsample_.texture() : targets_[1].texture;
      if (options_.update_interval_frames > 1) {
        cached_output_ = result;
      }
      if (!texture_output) {
        if (use_progressive_shader) {
          if (active_frame_seq_ != 0u) {
            cached_source_ = source;
            cached_near_tex_ = result;
            cached_far_tex_ = result;
            cached_frame_seq_ = active_frame_seq_;
            cached_src_w_ = source_width;
            cached_src_h_ = source_height;
            cached_quantized_radius_ = quantized_radius;
            cached_type_ = options_.type;
            cached_sample_step_ = options_.sample_step;
            cached_downsample_levels_ = options_.downsample_levels;
            cached_use_compute_ = isComputeActive();
#if REFLET_HAS_PROGRESSIVE_BLUR
            cached_is_progressive_ = is_non_uniform_progressive;
#endif
            cached_has_pyramid_ = true;
          }
          renderProgressivePass(end_view, target_fb, width_, height_, source, result, result, options_.progressive,
                                roi);
        } else if (options_.progressive.enabled && options_.progressive.stop_count > 0u) {
          renderProgressiveBands(end_view, target_fb, width_, height_, source, result, options_.progressive, roi);
        } else {
          blit(end_view, result, width_, height_, target_fb, roi);
        }
        ++end_view;
      }
      last_views_consumed_ = static_cast<uint8_t>(end_view - orig_first_view);
      return result;
    }
#endif

#if !REFLET_BLUR_HAS_GAUSSIAN && !REFLET_BLUR_HAS_BOX
    static_cast<void>(tier_f);
    static_cast<void>(current_width);
    static_cast<void>(current_height);
#endif
#if !REFLET_BLUR_HAS_KAWASE
    static_cast<void>(tier_f);
    static_cast<void>(current_width);
    static_cast<void>(current_height);
    static_cast<void>(is_non_uniform_progressive);
    static_cast<void>(quantized_radius);
    static_cast<void>(kInvalidSlot);
    static_cast<void>(coverage_roi);
    static_cast<void>(pyramid_roi);
    static_cast<void>(orig_first_view);
    static_cast<void>(current);
    return BGFX_INVALID_HANDLE;
#else

    // Exact AOSP RenderEngine KawaseBlurDualFilter::generate() pyramid math (Apache 2.0):
    // kInputScale = 0.25, radius = blurRadius / sqrt(3), RMS step solver, continuous level crossfade.
    constexpr float kInputScale = 0.25f;
    constexpr float kMaxCrossFadeRadius = 10.0f;
    constexpr float kWeights[5] = {1.0f, 1.0f, 1.0f, 0.0f, 1.0f};

    const float clamped_px_radius = std::clamp(options_.radius, 0.0f, 250.0f);
    active_crossfade_ = (clamped_px_radius < kMaxCrossFadeRadius)
                            ? std::clamp(clamped_px_radius / kMaxCrossFadeRadius, 0.0f, 1.0f)
                            : 1.0f;
    const float aosp_radius = clamped_px_radius * 0.57735f;
    const float filter_depth = std::min(2.0f, aosp_radius * kInputScale / 2.5f);
    const int filter_passes = std::clamp(static_cast<int>(std::ceil(filter_depth)), 0, active_passes_ - 1);

    float sum_sq_r = kWeights[0] * kWeights[0];
    for (int i = 0; i < filter_passes; ++i) {
      const float alpha = std::min(1.0f, filter_depth - static_cast<float>(i));
      const float down_w = std::pow(2.0f, static_cast<float>(i)) * alpha * kWeights[1 + i] / kInputScale;
      const float up_w = std::pow(2.0f, static_cast<float>(i + 1)) * alpha * kWeights[4 - i] / kInputScale;
      sum_sq_r += down_w * down_w + up_w * up_w;
    }
    const float step = (sum_sq_r > 1e-6f) ? (aosp_radius * std::sqrt(1.0f / sum_sq_r)) : 0.0f;

    bgfx::ViewId view_cursor = first_view;
    if (use_pool) {
      // Release any previously leased output or cached pyramid slots belonging to this pool before acquiring fresh ones.
      releaseLeasedOutputSlot();
      if (cached_pool_ == transient_pool_) {
        releaseCachedPyramidSlots();
      }
      invalidatePyramidCache();

      uint8_t pyramid_slots[3]{kInvalidSlot, kInvalidSlot, kInvalidSlot};
      RenderTarget* pyramid_rts[3]{nullptr, nullptr, nullptr};
      uint8_t half_slot = kInvalidSlot;
      RenderTarget* half_rt = nullptr;
      uint8_t far_scratch_slot = kInvalidSlot;
      RenderTarget* far_scratch_rt = nullptr;

      auto releaseAllLeased = [&]() noexcept {
        for (int i = 0; i < 3; ++i) {
          if (pyramid_slots[i] != kInvalidSlot) {
            transient_pool_->release(pyramid_slots[i]);
            pyramid_slots[i] = kInvalidSlot;
          }
        }
        if (half_slot != kInvalidSlot) {
          transient_pool_->release(half_slot);
          half_slot = kInvalidSlot;
        }
        if (far_scratch_slot != kInvalidSlot) {
          transient_pool_->release(far_scratch_slot);
          far_scratch_slot = kInvalidSlot;
        }
      };

      const int clamped_passes = std::clamp(filter_passes + 1, 1, 3);
      for (int i = 0; i < clamped_passes; ++i) {
        const int shift = options_.downsample_levels + i + 2;
        const auto tw = std::max<uint16_t>(1, static_cast<uint16_t>((width_ + ((1u << shift) - 1u)) >> shift));
        const auto th = std::max<uint16_t>(1, static_cast<uint16_t>((height_ + ((1u << shift) - 1u)) >> shift));
        const uint8_t slot = transient_pool_->acquire(tw, th, target_format_, target_flags_);
        RenderTarget* rt = (slot != kInvalidSlot) ? transient_pool_->get(slot) : nullptr;
        if (rt == nullptr || !rt->isValid() || source.idx == rt->texture().idx || target_fb.idx == rt->handle().idx) {
          if (slot != kInvalidSlot) {
            transient_pool_->release(slot);
          }
          releaseAllLeased();
          return BGFX_INVALID_HANDLE;
        }
        pyramid_slots[i] = slot;
        pyramid_rts[i] = rt;
      }

      if (is_non_uniform_progressive) {
        const auto half_w = std::max<uint16_t>(1, static_cast<uint16_t>((width_ + 1u) >> 1));
        const auto half_h = std::max<uint16_t>(1, static_cast<uint16_t>((height_ + 1u) >> 1));
        half_slot = transient_pool_->acquire(half_w, half_h, target_format_, target_flags_);
        half_rt = (half_slot != kInvalidSlot) ? transient_pool_->get(half_slot) : nullptr;
        if (half_rt == nullptr || !half_rt->isValid() || source.idx == half_rt->texture().idx ||
            target_fb.idx == half_rt->handle().idx) {
          if (half_slot != kInvalidSlot) {
            transient_pool_->release(half_slot);
            half_slot = kInvalidSlot;
          }
          half_rt = nullptr;
        }
      }

      if (filter_passes > 0 && !texture_output && use_progressive_shader) {
        const int shift = options_.downsample_levels + 2;
        const auto far_w = std::max<uint16_t>(1, static_cast<uint16_t>((width_ + ((1u << shift) - 1u)) >> shift));
        const auto far_h = std::max<uint16_t>(1, static_cast<uint16_t>((height_ + ((1u << shift) - 1u)) >> shift));
        far_scratch_slot = transient_pool_->acquire(far_w, far_h, target_format_, target_flags_);
        far_scratch_rt = (far_scratch_slot != kInvalidSlot) ? transient_pool_->get(far_scratch_slot) : nullptr;
        if (far_scratch_rt == nullptr || !far_scratch_rt->isValid() || source.idx == far_scratch_rt->texture().idx ||
            target_fb.idx == far_scratch_rt->handle().idx) {
          if (far_scratch_slot != kInvalidSlot) {
            transient_pool_->release(far_scratch_slot);
            far_scratch_slot = kInvalidSlot;
          }
          far_scratch_rt = nullptr;
        }
      }

      auto submitAospStepRt = [&](const RenderTarget& rt, bgfx::TextureHandle src, float offset_px, float cross_fade,
                                  bool upsample, bool blend_over) noexcept {
        const uint16_t tw = rt.width();
        const uint16_t th = rt.height();
        const float inv_w = (tw > 0u) ? (1.0f / static_cast<float>(tw)) : 0.0f;
        const float inv_h = (th > 0u) ? (1.0f / static_cast<float>(th)) : 0.0f;
        const float scaled_offset = offset_px * options_.sample_step;
        const float signed_cf = (options_.type == BlurType::Frosted && !upsample) ? -cross_fade : cross_fade;
#if REFLET_HAS_COMPUTE_BLUR
        if (use_compute_active_ && !blend_over) {
          renderComputePass(view_cursor++, tw, th, src, rt.texture(),
                            upsample ? compute_up_program_ : compute_down_program_, inv_w, inv_h, scaled_offset,
                            pyramid_roi);
          return;
        }
#endif
        renderPass(view_cursor++, rt.handle(), tw, th, src, upsample ? up_program_ : down_program_, u_src_tex, inv_w,
                   inv_h, scaled_offset, signed_cf, pyramid_roi, blend_over);
      };

      uint8_t near_slot = pyramid_slots[0];
      bgfx::TextureHandle near_tex = pyramid_rts[0]->texture();
      if (is_non_uniform_progressive && half_rt != nullptr) {
        submitAospStepRt(*half_rt, current, 0.75f, 1.0f, false, false);
        near_slot = half_slot;
        near_tex = half_rt->texture();
      }

      submitAospStepRt(*pyramid_rts[0], current, kWeights[0] * step, 1.0f, false, false);
      uint8_t far_slot = pyramid_slots[0];
      bgfx::TextureHandle far_tex = pyramid_rts[0]->texture();

      for (int i = 0; i < filter_passes; ++i) {
        submitAospStepRt(*pyramid_rts[i + 1], pyramid_rts[i]->texture(), kWeights[1 + i] * step, 1.0f, false, false);
      }

      if (filter_passes > 0) {
        const bool has_far_scratch = (far_scratch_rt != nullptr);
        for (int i = filter_passes - 1; i >= 0; --i) {
          const float alpha = std::clamp(filter_depth - static_cast<float>(i), 0.0f, 1.0f);
          const bool is_last = (i == 0);
          RenderTarget* dst_rt = (is_last && has_far_scratch) ? far_scratch_rt : pyramid_rts[i];
          const uint8_t dst_slot = (is_last && has_far_scratch) ? far_scratch_slot : pyramid_slots[i];
          const bool partial = (alpha < 0.999f);
          if (is_last && has_far_scratch && partial) {
            blit(view_cursor++, near_tex, dst_rt->width(), dst_rt->height(), dst_rt->handle(), pyramid_roi);
          }
          submitAospStepRt(*dst_rt, pyramid_rts[i + 1]->texture(), kWeights[4 - i] * step, alpha, true, partial);
          far_slot = dst_slot;
          far_tex = dst_rt->texture();
        }
      }

      // Release intermediate pyramid slots immediately after upsample finishes so they alias cleanly in the pool.
      for (int i = 1; i <= filter_passes; ++i) {
        if (pyramid_slots[i] != kInvalidSlot) {
          transient_pool_->release(pyramid_slots[i]);
          pyramid_slots[i] = kInvalidSlot;
        }
      }
      if (pyramid_slots[0] != kInvalidSlot && pyramid_slots[0] != near_slot && pyramid_slots[0] != far_slot) {
        transient_pool_->release(pyramid_slots[0]);
        pyramid_slots[0] = kInvalidSlot;
      }

      current = far_tex;
      if (!texture_output) {
        const bgfx::ViewId final_view = view_cursor++;
        if (use_progressive_shader) {
          renderProgressivePass(final_view, target_fb, width_, height_, source, near_tex, far_tex, options_.progressive,
                                roi);
          if (active_frame_seq_ != 0u && bgfx::isValid(near_tex) && bgfx::isValid(far_tex)) {
            cached_pool_ = transient_pool_;
            cached_near_slot_ = near_slot;
            cached_far_slot_ = far_slot;
            cached_near_lease_ = (near_slot != kInvalidSlot) ? transient_pool_->leaseId(near_slot) : 0u;
            cached_far_lease_ = (far_slot != kInvalidSlot) ? transient_pool_->leaseId(far_slot) : 0u;
            cached_pyramid_roi_ = (coverage_roi != nullptr && isNonEmptyBounds(*coverage_roi)) ? *coverage_roi : Bounds{};
            cached_source_ = source;
            cached_near_tex_ = near_tex;
            cached_far_tex_ = far_tex;
            cached_frame_seq_ = active_frame_seq_;
            cached_src_w_ = source_width;
            cached_src_h_ = source_height;
            cached_quantized_radius_ = quantized_radius;
            cached_type_ = options_.type;
            cached_sample_step_ = options_.sample_step;
            cached_downsample_levels_ = options_.downsample_levels;
            cached_use_compute_ = isComputeActive();
#if REFLET_HAS_PROGRESSIVE_BLUR
            cached_is_progressive_ = is_non_uniform_progressive;
#endif
            cached_has_pyramid_ = true;
          } else {
            if (near_slot != kInvalidSlot) {
              transient_pool_->release(near_slot);
            }
            if (far_slot != kInvalidSlot && far_slot != near_slot) {
              transient_pool_->release(far_slot);
            }
          }
        } else if (options_.progressive.enabled && options_.progressive.stop_count > 0u) {
          renderProgressiveBands(final_view, target_fb, width_, height_, source, current, options_.progressive, roi);
          if (near_slot != kInvalidSlot) {
            transient_pool_->release(near_slot);
          }
          if (far_slot != kInvalidSlot && far_slot != near_slot) {
            transient_pool_->release(far_slot);
          }
        } else {
          renderPass(final_view, target_fb, width_, height_, current, up_program_, u_src_tex,
                     1.0f / static_cast<float>(width_), 1.0f / static_cast<float>(height_), 0.0f, 1.0f, roi, false);
          if (near_slot != kInvalidSlot) {
            transient_pool_->release(near_slot);
          }
          if (far_slot != kInvalidSlot && far_slot != near_slot) {
            transient_pool_->release(far_slot);
          }
        }
      } else {
        if (near_slot != kInvalidSlot && near_slot != far_slot) {
          transient_pool_->release(near_slot);
        }
        // Track leased output slot so subsequent calls / pool detach / shutdown release it cleanly.
        if (far_slot != kInvalidSlot && bgfx::isValid(far_tex)) {
          leased_output_pool_ = transient_pool_;
          leased_output_slot_ = far_slot;
          leased_output_lease_ = transient_pool_->leaseId(far_slot);
          leased_output_tex_ = far_tex;
        }
      }
      last_views_consumed_ = static_cast<uint8_t>(view_cursor - orig_first_view);
      return current;
    }

    auto submitAospStep = [&](const PassTarget& target, bgfx::TextureHandle src, float offset_px, float cross_fade,
                              bool upsample, bool blend_over) noexcept {
      const uint16_t tw = target.surface.width();
      const uint16_t th = target.surface.height();
      const float inv_w = (tw > 0u) ? (1.0f / static_cast<float>(tw)) : 0.0f;
      const float inv_h = (th > 0u) ? (1.0f / static_cast<float>(th)) : 0.0f;
      const float scaled_offset = offset_px * options_.sample_step;
      const float signed_cf = (options_.type == BlurType::Frosted && !upsample) ? -cross_fade : cross_fade;
#if REFLET_HAS_COMPUTE_BLUR
      if (use_compute_active_ && !blend_over) {
        renderComputePass(view_cursor++, tw, th, src, target.texture,
                          upsample ? compute_up_program_ : compute_down_program_, inv_w, inv_h, scaled_offset,
                          pyramid_roi);
        return;
      }
#endif
      renderPass(view_cursor++, target.surface.handle(), tw, th, src, upsample ? up_program_ : down_program_, u_src_tex,
                 inv_w, inv_h, scaled_offset, signed_cf, pyramid_roi, blend_over);
    };

    // Optional 1/2x gentle bridge pass for non-uniform progressive blur (eliminates 1/1 -> 1/4 frequency jump).
    bgfx::TextureHandle near_tex = targets_[0].texture;
#if REFLET_HAS_PROGRESSIVE_BLUR
    if (is_non_uniform_progressive && half_target_.surface.isValid()) {
      submitAospStep(half_target_, current, 0.75f, 1.0f, false, false);
      near_tex = half_target_.texture;
    }
#endif

    // Pass 0: downscale full-res source -> targets_[0] (1/4x) with exact heptagon blur.
    // Preserves targets_[0] intact as the gentle near-blur texture for uniform mode & fallback.
    submitAospStep(targets_[0], current, kWeights[0] * step, 1.0f, false, false);
    bgfx::TextureHandle far_tex = targets_[0].texture;

    // Downscale passes 1..filter_passes (1/8x, 1/16x).
    for (int i = 0; i < filter_passes; ++i) {
      submitAospStep(targets_[i + 1], targets_[i].texture, kWeights[1 + i] * step, 1.0f, false, false);
    }

    // Upscale passes filter_passes-1..0.
    // Write final level 0 into cached_far_target_ so targets_[0] stays intact as near_tex.
    if (filter_passes > 0) {
#if REFLET_HAS_PROGRESSIVE_BLUR
      const bool has_far_scratch = cached_far_target_.surface.isValid();
#else
      const bool has_far_scratch = false;
#endif
      for (int i = filter_passes - 1; i >= 0; --i) {
        const float alpha = std::clamp(filter_depth - static_cast<float>(i), 0.0f, 1.0f);
        const bool is_last = (i == 0);
#if REFLET_HAS_PROGRESSIVE_BLUR
        const PassTarget& dst = (is_last && has_far_scratch) ? cached_far_target_ : targets_[i];
#else
        const PassTarget& dst = targets_[i];
#endif
        const bool partial = (alpha < 0.999f);
        if (is_last && has_far_scratch && partial) {
          // Seed cached_far_target_ with near_tex (targets_[0]) before blending the partial upsample over it.
          blit(view_cursor++, near_tex, dst.surface.width(), dst.surface.height(), dst.surface.handle(), pyramid_roi);
        }
        submitAospStep(dst, targets_[i + 1].texture, kWeights[4 - i] * step, alpha, true, partial);
        far_tex = dst.texture;
      }
    }

    current = far_tex;
#if REFLET_HAS_PROGRESSIVE_BLUR
    current_width = (filter_passes > 0 && cached_far_target_.surface.isValid()) ? cached_far_target_.surface.width()
                                                                                : targets_[0].surface.width();
    current_height = (filter_passes > 0 && cached_far_target_.surface.isValid()) ? cached_far_target_.surface.height()
                                                                                 : targets_[0].surface.height();
#else
    current_width = targets_[0].surface.width();
    current_height = targets_[0].surface.height();
#endif

    if (options_.update_interval_frames > 1) {
      cached_output_ = current;
    }
    if (!texture_output) {
      const bgfx::ViewId final_view = view_cursor++;
      if (use_progressive_shader) {
        if (active_frame_seq_ != 0u && bgfx::isValid(near_tex) && bgfx::isValid(far_tex)) {
          cached_pyramid_roi_ = (coverage_roi != nullptr && isNonEmptyBounds(*coverage_roi)) ? *coverage_roi : Bounds{};
          cached_source_ = source;
          cached_near_tex_ = near_tex;
          cached_far_tex_ = far_tex;
          cached_frame_seq_ = active_frame_seq_;
          cached_src_w_ = source_width;
          cached_src_h_ = source_height;
          cached_quantized_radius_ = quantized_radius;
          cached_type_ = options_.type;
          cached_sample_step_ = options_.sample_step;
          cached_downsample_levels_ = options_.downsample_levels;
          cached_use_compute_ = isComputeActive();
#if REFLET_HAS_PROGRESSIVE_BLUR
          cached_is_progressive_ = is_non_uniform_progressive;
#endif
          cached_has_pyramid_ = true;
        }
        renderProgressivePass(final_view, target_fb, width_, height_, source, near_tex, far_tex, options_.progressive,
                              roi);
      } else if (options_.progressive.enabled && options_.progressive.stop_count > 0u) {
        renderProgressiveBands(final_view, target_fb, width_, height_, source, current, options_.progressive, roi);
      } else {
        renderPass(final_view, target_fb, width_, height_, current, up_program_, u_src_tex,
                   1.0f / static_cast<float>(width_), 1.0f / static_cast<float>(height_), 0.0f, 1.0f, roi, false);
      }
    }
    last_views_consumed_ = static_cast<uint8_t>(view_cursor - orig_first_view);
    return current;
#endif
  }

  void Blur::blit(bgfx::ViewId view,
                  bgfx::TextureHandle texture,
                  uint16_t width,
                  uint16_t height,
                  bgfx::FrameBufferHandle target_fb,
                  const Bounds* roi) noexcept {
    if (!initialized_ || !bgfx::isValid(texture) || width == 0 || height == 0) {
      return;
    }
    const bgfx::UniformHandle u_blit_tex =
        kit::vfx::VfxShaderCache::instance().ensureUniform(kit::vfx::VfxUniformId::kBlitTex);
    if (!bgfx::isValid(u_blit_tex)) {
      return;
    }
    renderPass(view, target_fb, width, height, texture, blit_program_, u_blit_tex, 0.0f, 0.0f, 1.0f, 0.0f, roi);
  }

  float Blur::padding() const noexcept {
    return std::ceil(options_.radius * 2.0f);
  }

  bgfx::TextureHandle Blur::applyEffect(bgfx::ViewId& next_view,
                                        bgfx::TextureHandle input_tex,
                                        uint16_t w,
                                        uint16_t h,
                                        const ShaderCache& cache) noexcept {
    if (!bgfx::isValid(input_tex) || w == 0 || h == 0 || options_.radius <= 0.0f) {
      return input_tex;
    }
    if (!prepare(w, h, cache, options_, true)) {
      return input_tex;
    }
    const uint8_t passes = passCount(true);
    const bgfx::TextureHandle out = processToTexture(next_view, input_tex);
    if (!bgfx::isValid(out)) {
      return input_tex;
    }
    next_view = static_cast<bgfx::ViewId>(next_view + passes);
    return out;
  }

  int Blur::preprocess(Region* /*region*/, int submit_pass) {
    if (!initialized_) {
      return submit_pass;
    }
    return submit_pass + passCount();
  }

}  // namespace reflet
