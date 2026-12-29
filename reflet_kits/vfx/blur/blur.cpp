#include <reflet_graphics/vector/shapes.h>
#include <reflet_kits/vfx/blur/blur.h>
#include <reflet_kits/vfx/vfx_kit.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>
#include <reflet_shaders.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <type_traits>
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

    constexpr bool needsNearBridge(const BlurProgressiveConfig& config) noexcept {
      return !config.uniform_mode && config.enabled && config.stop_count > 0u;
    }

    constexpr float kawaseDepth(float radius) noexcept {
      return std::min(2.0f, std::clamp(radius, 0.0f, 250.0f) * 0.57735f * 0.25f / 2.5f);
    }

    int computeKawasePassCount(const BlurOptions& options) noexcept {
      if (isSeparable(options.type)) {
        return Blur::kPasses;
      }
      return 1 + static_cast<int>(std::ceil(kawaseDepth(options.radius)));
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

    bool progressiveFilterEqual(const BlurProgressiveConfig& a, const BlurProgressiveConfig& b) noexcept {
      if (a.enabled != b.enabled || a.direction != b.direction || a.stop_count != b.stop_count ||
          a.edge_falloff != b.edge_falloff || a.uniform_mode != b.uniform_mode) {
        return false;
      }
      const size_t n = std::min(a.stop_count, BlurProgressiveConfig::kMaxStops);
      for (size_t i = 0u; i < n; ++i) {
        if (a.stops[i] != b.stops[i]) {
          return false;
        }
      }
      return true;
    }

    bool progressiveCanonicalEqual(const BlurProgressiveConfig& a, const BlurProgressiveConfig& b) noexcept {
      if (!progressiveFilterEqual(a, b)) {
        return false;
      }
      return a.corner_radii_px.top_left == b.corner_radii_px.top_left &&
             a.corner_radii_px.top_right == b.corner_radii_px.top_right &&
             a.corner_radii_px.bottom_right == b.corner_radii_px.bottom_right &&
             a.corner_radii_px.bottom_left == b.corner_radii_px.bottom_left && a.vibrancy == b.vibrancy &&
             a.brightness == b.brightness && a.dither == b.dither;
    }

    bool blurOptionsEqual(const BlurOptions& a, const BlurOptions& b) noexcept {
      return a.type == b.type && a.radius == b.radius && a.sample_step == b.sample_step &&
             a.downsample_levels == b.downsample_levels && a.fuse_pre_downsample == b.fuse_pre_downsample &&
             a.use_compute == b.use_compute && a.quality == b.quality && a.format == b.format &&
             a.opaque_backdrop == b.opaque_backdrop && a.precision == b.precision &&
             a.update_interval_frames == b.update_interval_frames &&
             progressiveCanonicalEqual(a.progressive, b.progressive);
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
      return inner.x >= outer.x && inner.y >= outer.y && inner.right() <= outer.right() &&
             inner.bottom() <= outer.bottom();
    }

    [[nodiscard]] bool isNonEmptyBounds(const Bounds& b) noexcept {
      return std::isfinite(b.x) && std::isfinite(b.y) && std::isfinite(b.width) && std::isfinite(b.height) &&
             b.width > 0.0f && b.height > 0.0f;
    }

  }  // namespace

  void Blur::setTransientPool(TransientTargetPoolBase* pool) noexcept {
    const uint64_t next_id = (pool != nullptr) ? pool->poolId() : 0u;
    if (pool == transient_pool_ && next_id == transient_pool_id_) {
      return;
    }
    releaseLeasedOutputSlot();
    if constexpr (kHasPixelCache) {
      const bool mismatch = withPyramidCacheOr(
          *this,
          [&](const auto& pc) noexcept {
            return pool != nullptr && pc.cached_pool_id != 0u && next_id != pc.cached_pool_id;
          },
          false);
      if (mismatch) {
        releaseCachedPyramidSlots();
        invalidatePyramidCache();
      }
    }
    transient_pool_ = pool;
    transient_pool_id_ = next_id;
  }

  void Blur::releaseCachedPyramidSlots() noexcept {
    if constexpr (kHasPixelCache) {
      withPyramidCache(*this, [&](auto& pc) noexcept {
        constexpr uint8_t kInvalidSlot = TransientTargetPoolBase::kInvalidSlot;
        // A detached pool reclaims all leases at endPass. Only touch a currently borrowed pool.
        if (transient_pool_ != nullptr && transient_pool_->poolId() == pc.cached_pool_id) {
          if (pc.cached_far_slot != pc.cached_near_slot) {
            releaseOwnedPoolSlot(transient_pool_, pc.cached_far_slot, pc.cached_far_lease, pc.cached_far_tex);
          }
          releaseOwnedPoolSlot(transient_pool_, pc.cached_near_slot, pc.cached_near_lease, pc.cached_near_tex);
        }
        pc.cached_near_slot = pc.cached_far_slot = kInvalidSlot;
        pc.cached_near_lease = pc.cached_far_lease = 0u;
        pc.cached_pool_id = 0u;
      });
    }
  }

  void Blur::releaseLeasedOutputSlot() noexcept {
    if (leased_output_pool_id_ != 0u && transient_pool_ != nullptr &&
        transient_pool_->poolId() == leased_output_pool_id_) {
      releaseOwnedPoolSlot(transient_pool_, leased_output_slot_, leased_output_lease_, leased_output_tex_);
    } else {
      leased_output_slot_ = TransientTargetPoolBase::kInvalidSlot;
      leased_output_lease_ = 0u;
    }
    leased_output_pool_id_ = 0u;
    leased_output_tex_ = BGFX_INVALID_HANDLE;
  }

  bool Blur::modeComputeSupported(BlurType type) const noexcept {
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
  }

  bool Blur::canReusePrepared(uint16_t width,
                              uint16_t height,
                              const ShaderCache& cache,
                              const BlurOptions& options,
                              bool texture_output) const noexcept {
    if (!initialized_ || !DeviceResource::isCurrent(device_generation_) || cache_ != &cache || width != width_ ||
        height != height_ || texture_output != texture_output_) {
      return false;
    }
    const BlurType eff_type = resolveBlurTypeFallback(options.type);
    if (eff_type > BlurType::Box || !isBlurTypeEnabled(eff_type) ||
        options.downsample_levels > Downsampler::kMaxLevels || options.format > BlurFormat::Rgba16F ||
        options.precision > BlurPrecision::Full || !std::isfinite(options.radius) || options.radius < 0.0f ||
        !std::isfinite(options.sample_step) || options.sample_step <= 0.0f) {
      return false;
    }
    const bool use_pool = (transient_pool_ != nullptr && !isSeparable(eff_type));
    if (use_pool != using_pool_ || isSeparable(eff_type) != isSeparable(options_.type) ||
        options.downsample_levels != options_.downsample_levels ||
        options.fuse_pre_downsample != options_.fuse_pre_downsample || options.use_compute != options_.use_compute) {
      return false;
    }
    if (eff_type != options_.type) {
      if (!kit::vfx::isNoopRenderer()) {
#if REFLET_BLUR_HAS_GAUSSIAN
        if (eff_type == BlurType::Gaussian && !gaussian_pipeline_.isValid()) {
          return false;
        }
#endif
#if REFLET_BLUR_HAS_BOX
        if (eff_type == BlurType::Box && !box_pipeline_.isValid()) {
          return false;
        }
#endif
#if REFLET_BLUR_HAS_KAWASE
        if (!isSeparable(eff_type) && (!down_pipeline_.isValid() || !up_pipeline_.isValid())) {
          return false;
        }
#endif
      }
    }
    bgfx::TextureFormat::Enum desired_format = bgfx::TextureFormat::RGBA8;
    uint64_t desired_flags = kClampedRtFlags;
    resolveBlurFormatAndFlags(options, modeComputeSupported(eff_type), desired_format, desired_flags);
    if (desired_format != target_format_ || desired_flags != target_flags_) {
      return false;
    }
    if (isSeparable(eff_type) && computeKawasePassCount(options) != active_passes_) {
      return false;
    }
    const int desired_passes = computeKawasePassCount(options);
    const int clamped_desired = std::min(desired_passes, 3);
    if (!use_pool && !isSeparable(eff_type) && clamped_desired > 0 &&
        !targets_[clamped_desired - 1].surface.isValid()) {
      return false;
    }
#if REFLET_HAS_PROGRESSIVE_BLUR
    const bool needs_prog_targets = !isSeparable(eff_type) && !texture_output && needsNearBridge(options.progressive);
    if (!use_pool && needs_prog_targets && (!cached_far_target_.surface.isValid() || !half_target_.surface.isValid())) {
      return false;
    }
#endif
    return true;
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
          !isSeparable(options.type) && !texture_output && needsNearBridge(options.progressive);
      const bool missing_prog_target = !use_pool && ((needs_prog_targets && !cached_far_target_.surface.isValid()) ||
                                                     (needs_prog_targets && !half_target_.surface.isValid()));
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
      const bool effective_format_changed = (desired_format != target_format_ || desired_flags != target_flags_);
      const bool type_changed = (options.type != options_.type);
      const bool quality_changed = (options.quality != options_.quality);
      const bool radius_changed = (options.radius != options_.radius);
      const bool step_changed = (options.sample_step != options_.sample_step);
      const bool ds_changed = (options.downsample_levels != options_.downsample_levels);
      const bool fused_changed = (options.fuse_pre_downsample != options_.fuse_pre_downsample);
      const bool compute_changed = (options.use_compute != options_.use_compute);
      const bool prog_changed = !progressiveCanonicalEqual(options.progressive, options_.progressive);
      const bool prog_filter_changed = !progressiveFilterEqual(options.progressive, options_.progressive);
      const bool render_params_changed = type_changed || quality_changed || radius_changed || step_changed ||
                                         ds_changed || fused_changed || compute_changed || prog_changed ||
                                         effective_format_changed || width != width_ || height != height_ ||
                                         texture_output != texture_output_;
      // Composite-only progressive styling changes (vibrancy/brightness/dither/radii) keep pyramid valid (B07).
      if (type_changed || quality_changed || prog_filter_changed || ds_changed || fused_changed || radius_changed ||
          step_changed) {
        invalidatePyramidCache();
      }
      if (options_changed) {
        if (render_params_changed || targets_changed) {
          cached_output_ = BGFX_INVALID_HANDLE;
          markDirty();
        }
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

    kit::vfx::ensureVfxKitAutoRegistered();

    if (!ensureProgramsForOptions(options)) [[unlikely]] {
      shutdown();
      return false;
    }

    const bgfx::Caps* caps = bgfx::getCaps();
    if (!caps || !createTargets(width, height, cache, options, texture_output)) [[unlikely]] {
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
    if (kit::vfx::isNoopRenderer()) {
#if REFLET_HAS_COMPUTE_BLUR
      if (options.use_compute && ComputeCapabilities::query().canDispatchCompute()) {
#if REFLET_BLUR_HAS_KAWASE
        compute_kawase_supported_ = false;
#endif
#if REFLET_BLUR_HAS_GAUSSIAN
        compute_gaussian_supported_ = false;
#endif
#if REFLET_BLUR_HAS_BOX
        compute_box_supported_ = false;
#endif
      }
#else
      static_cast<void>(options);
#endif
      return true;
    }

#if REFLET_BLUR_HAS_GAUSSIAN
    if (options.type == BlurType::Gaussian) {
      if (!gaussian_pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::blur_gaussian)) {
        return false;
      }
    } else
#endif
#if REFLET_BLUR_HAS_BOX
        if (options.type == BlurType::Box) {
      if (!box_pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::blur_box)) {
        return false;
      }
    } else
#endif
    {
#if REFLET_BLUR_HAS_KAWASE
      if (!down_pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::kawase_down) ||
          !up_pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::kawase_up)) {
        return false;
      }
#else
      return false;
#endif
    }

#if REFLET_HAS_PROGRESSIVE_BLUR
    // Optional single-pass progressive/rounded composite shader (graceful fallback if unavailable).
    static_cast<void>(
        progressive_pipeline_.ensure(::reflet::shaders::vs::post_quad, kit::vfx::shaders::fs::blur_progressive));
    // Optional far-only uniform no-sharp composite shader (D07/Z05/Z06).
    static_cast<void>(uniform_nosharp_pipeline_.ensure(::reflet::shaders::vs::post_quad,
                                                       kit::vfx::shaders::fs::blur_uniform_nosharp));
    // Optional instanced far-only uniform composite shader (D04).
    static_cast<void>(uniform_nosharp_inst_pipeline_.ensure(kit::vfx::shaders::vs::blur_uniform_nosharp_inst,
                                                            kit::vfx::shaders::fs::blur_uniform_nosharp_inst));
#endif

#if REFLET_HAS_COMPUTE_BLUR
    if (options.use_compute && ComputeCapabilities::query().canDispatchCompute()) {
      if (!isSeparable(options.type)) {
#if REFLET_BLUR_HAS_KAWASE
        compute_kawase_supported_ = compute_down_pipeline_.ensure(kit::vfx::shaders::cs::kawase_down) &&
                                    compute_up_pipeline_.ensure(kit::vfx::shaders::cs::kawase_up);
#endif
      } else if (options.type == BlurType::Gaussian) {
#if REFLET_BLUR_HAS_GAUSSIAN
        compute_gaussian_supported_ = compute_gaussian_pipeline_.ensure(kit::vfx::shaders::cs::blur_gaussian);
#endif
      } else {
#if REFLET_BLUR_HAS_BOX
        compute_box_supported_ = compute_box_pipeline_.ensure(kit::vfx::shaders::cs::blur_box);
#endif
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
    releaseCachedPyramidSlots();
    if (transient_pool_ != nullptr && !separable) {
      if (options.downsample_levels != 0) {
        downsample_.setUseCompute(options.use_compute);
        if (!downsample_.prepare(cache, width, height, options.downsample_levels, desired_format)) {
          return false;
        }
      } else {
        downsample_.releaseTargets();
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
    const bool needs_prog_targets = !separable && !texture_output && needsNearBridge(options.progressive);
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
      } else if (needs_prog_targets) {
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
    if constexpr (kHasPixelCache) {
      withPyramidCache(*this, [](auto& pc) noexcept {
        pc.cached_has_pyramid = false;
#if REFLET_HAS_PROGRESSIVE_BLUR
        pc.cached_is_progressive = false;
#endif
        pc.cached_pool_id = 0u;
        pc.cached_near_slot = TransientTargetPoolBase::kInvalidSlot;
        pc.cached_far_slot = TransientTargetPoolBase::kInvalidSlot;
        pc.cached_near_lease = 0u;
        pc.cached_far_lease = 0u;
        pc.cached_pyramid_roi = {};
        pc.cached_source = BGFX_INVALID_HANDLE;
        pc.cached_near_tex = BGFX_INVALID_HANDLE;
        pc.cached_far_tex = BGFX_INVALID_HANDLE;
        pc.cached_frame_seq = 0u;
        pc.cached_src_w = 0u;
        pc.cached_src_h = 0u;
        pc.cached_radius = -1.0f;
        pc.cached_type = BlurType::DualKawase;
        pc.cached_quality = BlurQuality::Auto;
        pc.cached_sample_step = 1.0f;
        pc.cached_uv_scale[0] = 1.0f;
        pc.cached_uv_scale[1] = 1.0f;
        pc.cached_uv_offset[0] = 0.0f;
        pc.cached_uv_offset[1] = 0.0f;
        pc.cached_downsample_levels = 0u;
        pc.cached_fuse_pre_downsample = false;
        pc.cached_use_compute = false;
      });
    }
  }

  bool Blur::hasProgressivePipeline() const noexcept {
#if REFLET_HAS_PROGRESSIVE_BLUR
    return kit::vfx::isNoopRenderer() || progressive_pipeline_.isValid();
#else
    return false;
#endif
  }

  bool Blur::hasUniformNoSharpPipeline() const noexcept {
#if REFLET_HAS_PROGRESSIVE_BLUR
    return kit::vfx::isNoopRenderer() || uniform_nosharp_pipeline_.isValid();
#else
    return false;
#endif
  }

  bool Blur::hasUniformNoSharpInstPipeline() const noexcept {
#if REFLET_HAS_PROGRESSIVE_BLUR
    return kit::vfx::isNoopRenderer() || uniform_nosharp_inst_pipeline_.isValid();
#else
    return false;
#endif
  }

  uint16_t Blur::computeTotalSampleHaloPx(const BlurOptions& opts) noexcept {
    if (!std::isfinite(opts.radius) || opts.radius <= 0.0f) {
      return 0u;
    }
    if (!std::isfinite(opts.sample_step) || opts.sample_step <= 0.0f) {
      return EffectRequirements::kUnboundedRadius;
    }
    float total = 0.0f;
    if (isSeparable(opts.type)) {
      const float downsample_scale = static_cast<float>(1u << std::min<uint8_t>(opts.downsample_levels, 4u));
      const float working_radius = opts.radius / downsample_scale;
      const float max_spacing = (opts.type == BlurType::Box) ? 1.0f : 1.05f;
      const float spacing = std::clamp(working_radius * 0.16f * opts.sample_step, 0.0f, max_spacing);
      total = std::ceil((8.0f * spacing + 2.0f) * downsample_scale + 2.0f);
    } else {
      constexpr float kInputScale = 0.25f;
      constexpr float kWeights[5] = {1.0f, 1.0f, 1.0f, 0.0f, 1.0f};
      constexpr float kNearOffset = 0.75f;
      const float clamped_px_radius = std::clamp(opts.radius, 0.0f, 250.0f);
      const float aosp_radius = clamped_px_radius * 0.57735f;
      const float filter_depth = kawaseDepth(clamped_px_radius);
      const int filter_passes = std::clamp(computeKawasePassCount(opts) - 1, 0, 2);
      float sum_sq_r = kWeights[0] * kWeights[0];
      for (int i = 0; i < filter_passes; ++i) {
        const float alpha = std::min(1.0f, filter_depth - static_cast<float>(i));
        const float down_w = std::pow(2.0f, static_cast<float>(i)) * alpha * kWeights[1 + i] / kInputScale;
        const float up_w = std::pow(2.0f, static_cast<float>(i + 1)) * alpha * kWeights[4 - i] / kInputScale;
        sum_sq_r += down_w * down_w + up_w * up_w;
      }
      const float step = (sum_sq_r > 1e-6f) ? (aosp_radius * std::sqrt(1.0f / sum_sq_r)) : 0.0f;
      const float pitch = static_cast<float>(1u << (opts.downsample_levels + 2u));
      const float stride = step * opts.sample_step;
      const float jitter = (opts.type == BlurType::Frosted) ? 0.175f : 0.0f;
      float margin = 1.5f + pitch;
      for (int i = 0; i < filter_passes; ++i) {
        const float level = pitch * static_cast<float>(1u << i);
        margin += level * (stride * kWeights[4 - i] + 1.0f);
        margin += 2.0f * level * (stride * kWeights[1 + i] + jitter + 1.0f);
      }
      const float far_pad = pitch * (1.0f + kWeights[0] * stride) + 1.0f;
      const float near_pad =
          needsNearBridge(opts.progressive) ? (2.0f * (1.0f + kNearOffset * opts.sample_step) + 1.0f) : 0.0f;
      total = std::ceil(margin) + std::ceil(std::max(far_pad, near_pad)) + 2.0f;
    }
    if (!std::isfinite(total) || total >= static_cast<float>(EffectRequirements::kUnboundedRadius)) {
      return EffectRequirements::kUnboundedRadius;
    }
    return static_cast<uint16_t>(std::max(0.0f, total));
  }

  EffectRequirements Blur::requirementsForTarget(bool opaque_dest) const noexcept {
    const float cf = (options_.radius < 10.0f) ? std::clamp(std::max(0.0f, options_.radius) / 10.0f, 0.0f, 1.0f) : 1.0f;
    const bool allows_remap = (options_.type == BlurType::DualKawase || options_.type == BlurType::Frosted) &&
                              options_.downsample_levels == 0u && !isComputeActive();
    return EffectRequirements::backdropBlur(computeTotalSampleHaloPx(options_),
                                            !canUseUniformNoSharp(options_, cf, opaque_dest),
                                            passCount(texture_output_), allows_remap);
  }

  bool Blur::canHitPyramidCache(bgfx::TextureHandle source,
                                uint16_t src_w,
                                uint16_t src_h,
                                uint64_t frame_seq,
                                const BlurOptions& options,
                                bool texture_output,
                                const Bounds* roi,
                                const float* uv_remap) const noexcept {
    if constexpr (!REFLET_HAS_PROGRESSIVE_BLUR || !kHasPixelCache) {
      static_cast<void>(source);
      static_cast<void>(src_w);
      static_cast<void>(src_h);
      static_cast<void>(frame_seq);
      static_cast<void>(options);
      static_cast<void>(texture_output);
      static_cast<void>(roi);
      static_cast<void>(uv_remap);
      return false;
    } else {
      return withPyramidCacheOr(
          *this,
          [&](const auto& pc) noexcept {
            const auto& progressive = options.progressive;
            if (!initialized_ || !pc.cached_has_pyramid || pc.pixel_cache_hysteresis.mode == PixelCacheMode::ForceOff ||
                texture_output || frame_seq == 0u || !bgfx::isValid(source) ||
                !DeviceResource::isCurrent(device_generation_)) {
              return false;
            }
            const bool use_progressive = progressive.uniform_mode ||
                                         (progressive.enabled && progressive.stop_count > 0u) ||
                                         progressive.corner_radii_px.fastSdfMode() != CornerSymmetry::kZero;
            if (!use_progressive) {
              return false;
            }
            const float sx = (uv_remap != nullptr) ? uv_remap[0] : 1.0f;
            const float sy = (uv_remap != nullptr) ? uv_remap[1] : 1.0f;
            const float ox = (uv_remap != nullptr) ? uv_remap[2] : 0.0f;
            const float oy = (uv_remap != nullptr) ? uv_remap[3] : 0.0f;
            const bool is_non_uniform_progressive = needsNearBridge(progressive);
            // Check cheap scalar keys before touching pool leases or textures.
            bool match = pc.cached_frame_seq == frame_seq && pc.cached_source.idx == source.idx &&
                         pc.cached_src_w == src_w && pc.cached_src_h == src_h && pc.cached_radius == options.radius &&
                         pc.cached_type == options.type && pc.cached_quality == options.quality &&
                         pc.cached_sample_step == options.sample_step &&
                         pc.cached_downsample_levels == options.downsample_levels &&
                         pc.cached_fuse_pre_downsample == options.fuse_pre_downsample &&
                         pc.cached_use_compute == isComputeActive() && pc.cached_uv_scale[0] == sx &&
                         pc.cached_uv_scale[1] == sy && pc.cached_uv_offset[0] == ox && pc.cached_uv_offset[1] == oy &&
                         bgfx::isValid(pc.cached_near_tex) && bgfx::isValid(pc.cached_far_tex);
#if REFLET_HAS_PROGRESSIVE_BLUR
            match = match && (pc.cached_is_progressive == is_non_uniform_progressive);
#endif
            if (!match) {
              return false;
            }
            if (isNonEmptyBounds(pc.cached_pyramid_roi)) {
              if (roi == nullptr || !isNonEmptyBounds(*roi) || !boundsContains(pc.cached_pyramid_roi, *roi) ||
                  (isNonEmptyBounds(progressive.pyramid_roi) &&
                   !boundsContains(pc.cached_pyramid_roi, progressive.pyramid_roi))) {
                return false;
              }
            }
            const bool use_pool = (transient_pool_ != nullptr && !isSeparable(options.type));
            constexpr uint8_t kInvalidSlot = TransientTargetPoolBase::kInvalidSlot;
            if (!use_pool) {
              return pc.cached_pool_id == 0u;
            }
            if (pc.cached_pool_id != transient_pool_->poolId() || pc.cached_near_slot == kInvalidSlot ||
                pc.cached_far_slot == kInvalidSlot) {
              return false;
            }
            if (pc.cached_near_lease != 0u && transient_pool_->leaseId(pc.cached_near_slot) != pc.cached_near_lease) {
              return false;
            }
            if (pc.cached_far_slot != pc.cached_near_slot &&
                transient_pool_->leaseId(pc.cached_far_slot) != pc.cached_far_lease) {
              return false;
            }
            RenderTarget* near_rt = transient_pool_->get(pc.cached_near_slot);
            RenderTarget* far_rt =
                pc.cached_near_slot == pc.cached_far_slot ? near_rt : transient_pool_->get(pc.cached_far_slot);
            return near_rt != nullptr && far_rt != nullptr && near_rt->texture().idx == pc.cached_near_tex.idx &&
                   far_rt->texture().idx == pc.cached_far_tex.idx;
          },
          false);
    }
  }

  void Blur::compilePlan(const BlurPlanKey& key, const BlurOptions& options, BlurPlan& out_plan) const noexcept {
    constexpr uint8_t kSrc = static_cast<uint8_t>(BlurSlot::kSource);
    constexpr uint8_t kReduced = static_cast<uint8_t>(BlurSlot::kReduced);
    constexpr uint8_t kHalf = static_cast<uint8_t>(BlurSlot::kHalf);
    constexpr uint8_t kL0 = static_cast<uint8_t>(BlurSlot::kLevel0);
    constexpr uint8_t kL1 = static_cast<uint8_t>(BlurSlot::kLevel1);
    constexpr uint8_t kL2 = static_cast<uint8_t>(BlurSlot::kLevel2);
    constexpr uint8_t kFarScratch = static_cast<uint8_t>(BlurSlot::kFarScratch);
    constexpr uint8_t kTargetFb = static_cast<uint8_t>(BlurSlot::kTargetFb);

    const BlurType type = static_cast<BlurType>(key.type);
    const bool separable = isSeparable(type);
    const int active_passes = static_cast<int>(key.active_passes);
    out_plan.tier_f = static_cast<float>(resolveBlurTier(static_cast<BlurQuality>(key.quality)));
    out_plan.downsample_scale = static_cast<float>(1u << std::min<uint8_t>(key.downsample_levels, 4u));
    out_plan.max_spacing = (type == BlurType::Box) ? 1.0f : 1.05f;
    out_plan.pitch = static_cast<float>(1u << (key.downsample_levels + 2u));
    out_plan.filter_passes = separable ? 0u : static_cast<uint8_t>(std::clamp(active_passes - 1, 0, 2));

    auto addTarget = [&](uint8_t slot, uint16_t tw, uint16_t th, bool required) noexcept {
      if (out_plan.target_count < BlurPlan::kMaxLogicalTargets) {
        out_plan.targets[out_plan.target_count++] = BlurLogicalTarget{
            .width = tw,
            .height = th,
            .slot = slot,
            .required = required,
        };
      }
    };
    auto addStep = [&](BlurStepKind kind, uint8_t src, uint8_t dst, uint8_t aux, uint8_t weight_idx, uint8_t lvl_idx,
                       uint16_t tw, uint16_t th, bgfx::ProgramHandle prog, bool blend_over, bool is_last_up) noexcept {
      if (out_plan.step_count < BlurPlan::kMaxSteps) {
        out_plan.steps[out_plan.step_count++] = BlurPlanStep{
            .kind = kind,
            .src_slot = src,
            .dst_slot = dst,
            .aux_slot = aux,
            .weight_index = weight_idx,
            .level_index = lvl_idx,
            .width = tw,
            .height = th,
            .inv_w = (tw > 0u) ? (1.0f / static_cast<float>(tw)) : 0.0f,
            .inv_h = (th > 0u) ? (1.0f / static_cast<float>(th)) : 0.0f,
            .program = prog,
            .blend_over = blend_over,
            .is_last_upsample = is_last_up,
        };
      }
    };

    const bool fused = separable && key.fuse_pre_downsample && key.downsample_levels == 1u && !key.use_compute;
    const uint8_t input_slot = (key.downsample_levels != 0u && !fused) ? kReduced : kSrc;
    if (separable) {
      const uint8_t ds_views = fused ? 0u : key.downsample_levels;
      out_plan.max_view_budget =
          static_cast<uint8_t>(ds_views + 2u + (!key.texture_output && key.downsample_levels > 0u ? 1u : 0u));
      const int shift = static_cast<int>(key.downsample_levels);
      const uint16_t tw = std::max<uint16_t>(1u, static_cast<uint16_t>((key.width + ((1u << shift) - 1u)) >> shift));
      const uint16_t th = std::max<uint16_t>(1u, static_cast<uint16_t>((key.height + ((1u << shift) - 1u)) >> shift));
      addTarget(kL0, tw, th, true);
      if (key.texture_output && key.downsample_levels == 0u) {
        addTarget(kL1, tw, th, true);
      }
#if REFLET_BLUR_HAS_GAUSSIAN && REFLET_BLUR_HAS_BOX
      const bgfx::ProgramHandle frag_prog =
          (type == BlurType::Gaussian) ? gaussian_pipeline_.program().handle() : box_pipeline_.program().handle();
#elif REFLET_BLUR_HAS_GAUSSIAN
      const bgfx::ProgramHandle frag_prog = gaussian_pipeline_.program().handle();
#elif REFLET_BLUR_HAS_BOX
      const bgfx::ProgramHandle frag_prog = box_pipeline_.program().handle();
#else
      const bgfx::ProgramHandle frag_prog = BGFX_INVALID_HANDLE;
#endif
      addStep(key.use_compute ? BlurStepKind::ComputeSeparableH : BlurStepKind::SeparableH, input_slot, kL0, kSrc, 0u,
              0u, tw, th, frag_prog, false, false);
      const uint8_t v_dst = (key.downsample_levels != 0u) ? kReduced : (key.texture_output ? kL1 : kTargetFb);
      addStep(key.use_compute ? BlurStepKind::ComputeSeparableV : BlurStepKind::SeparableV, kL0, v_dst, kSrc, 0u, 0u,
              tw, th, frag_prog, false, true);
      if (!key.texture_output && key.downsample_levels != 0u) {
        const BlurStepKind final_kind =
            key.has_progressive_pipeline
                ? BlurStepKind::ProgressiveComposite
                : ((options.progressive.enabled && options.progressive.stop_count > 0u) ? BlurStepKind::ProgressiveBands
                                                                                        : BlurStepKind::Blit);
        addStep(final_kind, kSrc, kTargetFb, v_dst, 0u, 0u, key.width, key.height, frag_prog, false, false);
      }
      out_plan.valid = true;
      return;
    }

#if REFLET_BLUR_HAS_KAWASE
    const bool bridge = !key.texture_output && key.is_non_uniform_progressive;
    const bool seed = bridge && active_passes > 1 && kawaseDepth(options.radius) < 0.999f;
    const int extra = static_cast<int>(bridge) + static_cast<int>(seed);
    out_plan.max_view_budget =
        static_cast<uint8_t>(key.downsample_levels + 2 * active_passes - (key.texture_output ? 1 : 0) + extra);

    const uint8_t level_slots[3] = {kL0, kL1, kL2};
    uint16_t lw[3]{};
    uint16_t lh[3]{};
    const int clamped_levels = std::clamp(static_cast<int>(out_plan.filter_passes) + 1, 1, 3);
    for (int i = 0; i < clamped_levels; ++i) {
      const int shift = static_cast<int>(key.downsample_levels) + i + 2;
      lw[i] = std::max<uint16_t>(1u, static_cast<uint16_t>((key.width + ((1u << shift) - 1u)) >> shift));
      lh[i] = std::max<uint16_t>(1u, static_cast<uint16_t>((key.height + ((1u << shift) - 1u)) >> shift));
      addTarget(level_slots[i], lw[i], lh[i], true);
    }
    if (key.is_non_uniform_progressive) {
      const uint16_t half_w = std::max<uint16_t>(1u, static_cast<uint16_t>((key.width + 1u) >> 1));
      const uint16_t half_h = std::max<uint16_t>(1u, static_cast<uint16_t>((key.height + 1u) >> 1));
      addTarget(kHalf, half_w, half_h, false);
      if (out_plan.filter_passes > 0u) {
        addTarget(kFarScratch, lw[0], lh[0], false);
      }
      addStep(key.use_compute ? BlurStepKind::ComputeDown : BlurStepKind::Down, input_slot, kHalf, kSrc, 0u, 0u, half_w,
              half_h, down_pipeline_.program().handle(), false, false);
    }
    addStep(key.use_compute ? BlurStepKind::ComputeDown : BlurStepKind::Down, input_slot, kL0, kSrc, 0u, 0u, lw[0],
            lh[0], down_pipeline_.program().handle(), false, false);
    for (int i = 0; i < static_cast<int>(out_plan.filter_passes); ++i) {
      addStep(key.use_compute ? BlurStepKind::ComputeDown : BlurStepKind::Down, level_slots[i], level_slots[i + 1],
              kSrc, static_cast<uint8_t>(1 + i), static_cast<uint8_t>(i), lw[i + 1], lh[i + 1],
              down_pipeline_.program().handle(), false, false);
    }
    for (int i = static_cast<int>(out_plan.filter_passes) - 1; i >= 0; --i) {
      const bool is_last = (i == 0);
      const uint8_t dst = (is_last && key.is_non_uniform_progressive) ? kFarScratch : level_slots[i];
      addStep(key.use_compute ? BlurStepKind::ComputeUp : BlurStepKind::Up, level_slots[i + 1], dst, kSrc,
              static_cast<uint8_t>(4 - i), static_cast<uint8_t>(i), lw[i], lh[i], up_pipeline_.program().handle(),
              false, is_last);
    }
    if (!key.texture_output) {
      const BlurStepKind final_kind =
          key.has_progressive_pipeline
              ? BlurStepKind::ProgressiveComposite
              : ((options.progressive.enabled && options.progressive.stop_count > 0u) ? BlurStepKind::ProgressiveBands
                                                                                      : BlurStepKind::FinalUp);
#if REFLET_HAS_PROGRESSIVE_BLUR
      const bgfx::ProgramHandle final_prog =
          key.has_progressive_pipeline ? (key.use_uniform_nosharp ? uniform_nosharp_pipeline_.program().handle()
                                                                  : progressive_pipeline_.program().handle())
                                       : up_pipeline_.program().handle();
#else
      const bgfx::ProgramHandle final_prog = up_pipeline_.program().handle();
#endif
      addStep(final_kind, kSrc, kTargetFb, key.is_non_uniform_progressive ? kHalf : kL0, 0u, 0u, key.width, key.height,
              final_prog, false, false);
    }
    out_plan.valid = true;
#else
    static_cast<void>(options);
    out_plan.valid = false;
#endif
  }

  const BlurPlan* Blur::getOrCompilePlan(const BlurOptions& options,
                                         bool texture_output,
                                         bool use_progressive_shader,
                                         bool is_non_uniform_progressive,
                                         bool use_uniform_nosharp) noexcept {
    if (!DeviceResource::isCurrent(device_generation_)) {
      plan_cache_.clear();
      sorted_stops_.valid = false;
      return nullptr;
    }
    const bgfx::Caps* caps = bgfx::getCaps();
    const bool origin_bl = (caps != nullptr) ? caps->originBottomLeft : false;
    const int eff_active_passes = computeKawasePassCount(options);
    const BlurPlanKey key{
        .width = width_,
        .height = height_,
        .format = target_format_,
        .flags = target_flags_,
        .type = static_cast<uint8_t>(options.type),
        .quality = static_cast<uint8_t>(options.quality),
        .downsample_levels = options.downsample_levels,
        .active_passes = static_cast<uint8_t>(std::clamp(eff_active_passes, 1, kMaxPasses)),
        .fuse_pre_downsample = options.fuse_pre_downsample,
        .use_compute = isComputeActive(),
        .texture_output = texture_output,
        .has_progressive_pipeline = use_progressive_shader,
        .is_non_uniform_progressive = is_non_uniform_progressive,
        .use_uniform_nosharp = use_uniform_nosharp,
        .origin_bottom_left = origin_bl,
    };
    if (const BlurPlan* cached = plan_cache_.find(key)) {
      return cached;
    }
    BlurPlan& compiled = plan_cache_.insert(key);
    compilePlan(key, options, compiled);
    return compiled.valid ? &compiled : nullptr;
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
    BlurOptions opts = options_;
    opts.radius = params.p[0];
    opts.progressive = *cfg;
    return canHitPyramidCache(source, src_w, src_h, cfg->frame_seq, opts, false, roi);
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
    down_pipeline_.destroy();
    up_pipeline_.destroy();
#endif
#if REFLET_BLUR_HAS_GAUSSIAN
    gaussian_pipeline_.destroy();
#endif
#if REFLET_BLUR_HAS_BOX
    box_pipeline_.destroy();
#endif
#if REFLET_HAS_PROGRESSIVE_BLUR
    progressive_pipeline_.destroy();
    uniform_nosharp_pipeline_.destroy();
    uniform_nosharp_inst_pipeline_.destroy();
#endif
#if REFLET_HAS_COMPUTE_BLUR
#if REFLET_BLUR_HAS_KAWASE
    compute_down_pipeline_.destroy();
    compute_up_pipeline_.destroy();
    compute_kawase_supported_ = false;
#endif
#if REFLET_BLUR_HAS_GAUSSIAN
    compute_gaussian_pipeline_.destroy();
    compute_gaussian_supported_ = false;
#endif
#if REFLET_BLUR_HAS_BOX
    compute_box_pipeline_.destroy();
    compute_box_supported_ = false;
#endif
    use_compute_active_ = false;
#endif
    width_ = 0;
    height_ = 0;
    device_generation_ = 0u;
    plan_cache_.clear();
    sorted_stops_.valid = false;
    if constexpr (kHasPixelCache) {
      withPyramidCache(*this, [](auto& pc) noexcept {
        pc.pixel_cache_hysteresis.reset();
        pc.obs_frame_reuse_hits = 0u;
        pc.obs_valid = false;
      });
    }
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

  void Blur::setRadius(float radius) noexcept {
    const float clamped = std::max(0.0f, radius);
    if (options_.radius == clamped) {
      return;
    }
    cached_output_ = BGFX_INVALID_HANDLE;
    invalidatePyramidCache();
    pacer_.invalidate();
    markDirty();
    if (!initialized_) {
      options_.radius = clamped;
      return;
    }
    auto options = options_;
    options.radius = clamped;
    static_cast<void>(prepare(width_, height_, *cache_, options, texture_output_));
  }

  void Blur::setType(BlurType type) noexcept {
    type = resolveBlurTypeFallback(type);
    if (options_.type == type) {
      return;
    }
    cached_output_ = BGFX_INVALID_HANDLE;
    invalidatePyramidCache();
    pacer_.invalidate();
    markDirty();
    if (!initialized_) {
      options_.type = type;
      return;
    }
    auto options = options_;
    options.type = type;
    static_cast<void>(prepare(width_, height_, *cache_, options, texture_output_));
  }

  void Blur::setDownsampleLevels(uint8_t levels) noexcept {
    const uint8_t clamped = std::min<uint8_t>(levels, Downsampler::kMaxLevels);
    if (options_.downsample_levels == clamped) {
      return;
    }
    cached_output_ = BGFX_INVALID_HANDLE;
    invalidatePyramidCache();
    pacer_.reset();
    markDirty();
    if (!initialized_) {
      options_.downsample_levels = clamped;
      return;
    }
    auto options = options_;
    options.downsample_levels = clamped;
    static_cast<void>(prepare(width_, height_, *cache_, options, texture_output_));
  }

  void Blur::setQuality(BlurQuality quality) noexcept {
    if (options_.quality == quality) {
      return;
    }
    options_.quality = quality;
    cached_output_ = BGFX_INVALID_HANDLE;
    invalidatePyramidCache();
    pacer_.invalidate();
    markDirty();
  }

  void Blur::setProgressive(const BlurProgressiveConfig& config) noexcept {
    if (progressiveCanonicalEqual(options_.progressive, config)) {
      return;
    }
    const bool filter_changed = !progressiveFilterEqual(options_.progressive, config);
    const bool bridge_changed = (needsNearBridge(options_.progressive) != needsNearBridge(config));
    cached_output_ = BGFX_INVALID_HANDLE;
    // Composite-only styling edits (vibrancy, brightness, dither, corner radii) keep the pyramid cache valid (B07).
    if (filter_changed) {
      invalidatePyramidCache();
    }
    pacer_.invalidate();
    markDirty();
    if (!initialized_ || !bridge_changed) {
      options_.progressive = config;
      return;
    }
    auto options = options_;
    options.progressive = config;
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
      const bool fused = options_.fuse_pre_downsample && options_.downsample_levels == 1u && !isComputeActive();
      const uint8_t ds_views = fused ? 0u : options_.downsample_levels;
      return static_cast<uint8_t>(ds_views + 2 + (!texture_output && options_.downsample_levels > 0 ? 1 : 0));
    }
    // A spatial ramp can additionally need a half-size bridge and a seed for the partial upsample.
    const bool bridge = !texture_output && needsNearBridge(options_.progressive);
    const bool seed = bridge && active_passes_ > 1 && kawaseDepth(options_.radius) < 0.999f;
    const int extra = static_cast<int>(bridge) + static_cast<int>(seed);
    return static_cast<uint8_t>(options_.downsample_levels + 2 * active_passes_ - (texture_output ? 1 : 0) + extra);
  }

  void Blur::renderPass(bgfx::ViewId view,
                        bgfx::FrameBufferHandle framebuffer,
                        uint16_t width,
                        uint16_t height,
                        bgfx::TextureHandle source,
                        BlurRasterPass pass_kind,
                        float step_x,
                        float step_y,
                        float scale,
                        float extra_w,
                        const Bounds* roi,
                        bool blend_src_over,
                        const float* uv_remap) noexcept {
    if (!bgfx::isValid(source)) [[unlikely]] {
      return;
    }

    bgfx::setViewRect(view, 0, 0, width, height);
    uint16_t clear_flags = blend_src_over ? BGFX_CLEAR_NONE : BGFX_CLEAR_COLOR;
    if (roi != nullptr && width_ > 0 && height_ > 0) {
      uint16_t sx = 0;
      uint16_t sy = 0;
      uint16_t sw = width;
      uint16_t sh = height;
      if (!computeScaledRoi(*roi, 0.0f, width_, height_, width, height, sx, sy, sw, sh)) {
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

    if (kit::vfx::isNoopRenderer()) {
      return;
    }

    constexpr uint32_t kSamplerFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    const uint64_t state = blend_src_over
                               ? (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                                  BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA))
                               : (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);

    switch (pass_kind) {
      case BlurRasterPass::Down: {
#if REFLET_BLUR_HAS_KAWASE
        if (!down_pipeline_.isValid()) {
          return;
        }
        const kit::vfx::shaders::KawaseDownParams params{
            .blur_offset = {step_x, step_y, scale, extra_w},
            .source_uv_remap = uv_remap != nullptr ? gpu::Vec4f{uv_remap[0], uv_remap[1], uv_remap[2], uv_remap[3]}
                                                   : gpu::Vec4f{1.0f, 1.0f, 0.0f, 0.0f},
        };
        down_pipeline_.encode(view)
            .texture(kit::vfx::shaders::KawaseDownSampler::s_src_tex, source, kSamplerFlags)
            .params(params)
            .state(state)
            .drawFullscreen();
#else
        static_cast<void>(uv_remap);
#endif
        break;
      }
      case BlurRasterPass::Up: {
#if REFLET_BLUR_HAS_KAWASE
        if (!up_pipeline_.isValid()) {
          return;
        }
        const kit::vfx::shaders::KawaseUpParams params{
            .blur_offset = {step_x, step_y, scale, extra_w},
        };
        up_pipeline_.encode(view)
            .texture(kit::vfx::shaders::KawaseUpSampler::s_src_tex, source, kSamplerFlags)
            .params(params)
            .state(state)
            .drawFullscreen();
#endif
        break;
      }
      case BlurRasterPass::Gaussian: {
#if REFLET_BLUR_HAS_GAUSSIAN
        if (!gaussian_pipeline_.isValid()) {
          return;
        }
        const kit::vfx::shaders::BlurGaussianParams params{
            .blur_offset = {step_x, step_y, scale, extra_w},
        };
        gaussian_pipeline_.encode(view)
            .texture(kit::vfx::shaders::BlurGaussianSampler::s_src_tex, source, kSamplerFlags)
            .params(params)
            .state(state)
            .drawFullscreen();
#endif
        break;
      }
      case BlurRasterPass::Box: {
#if REFLET_BLUR_HAS_BOX
        if (!box_pipeline_.isValid()) {
          return;
        }
        const kit::vfx::shaders::BlurBoxParams params{
            .blur_offset = {step_x, step_y, scale, extra_w},
        };
        box_pipeline_.encode(view)
            .texture(kit::vfx::shaders::BlurBoxSampler::s_src_tex, source, kSamplerFlags)
            .params(params)
            .state(state)
            .drawFullscreen();
#endif
        break;
      }
      case BlurRasterPass::Blit: {
#if REFLET_BLUR_HAS_KAWASE
        if (up_pipeline_.isValid()) {
          const kit::vfx::shaders::KawaseUpParams params{
              .blur_offset = {0.0f, 0.0f, 0.0f, 1.0f},
          };
          up_pipeline_.encode(view)
              .texture(kit::vfx::shaders::KawaseUpSampler::s_src_tex, source, kSamplerFlags)
              .params(params)
              .state(state)
              .drawFullscreen();
          break;
        }
#endif
#if REFLET_BLUR_HAS_GAUSSIAN
        if (gaussian_pipeline_.isValid()) {
          const kit::vfx::shaders::BlurGaussianParams params{
              .blur_offset = {0.0f, 0.0f, 0.0f, 0.0f},
          };
          gaussian_pipeline_.encode(view)
              .texture(kit::vfx::shaders::BlurGaussianSampler::s_src_tex, source, kSamplerFlags)
              .params(params)
              .state(state)
              .drawFullscreen();
          break;
        }
#endif
#if REFLET_BLUR_HAS_BOX
        if (box_pipeline_.isValid()) {
          const kit::vfx::shaders::BlurBoxParams params{
              .blur_offset = {0.0f, 0.0f, 0.0f, 0.0f},
          };
          box_pipeline_.encode(view)
              .texture(kit::vfx::shaders::BlurBoxSampler::s_src_tex, source, kSamplerFlags)
              .params(params)
              .state(state)
              .drawFullscreen();
          break;
        }
#endif
        break;
      }
    }
  }

  void Blur::renderProgressiveBands(bgfx::ViewId view,
                                    bgfx::FrameBufferHandle framebuffer,
                                    uint16_t width,
                                    uint16_t height,
                                    bgfx::TextureHandle sharp_source,
                                    bgfx::TextureHandle blurred_source,
                                    const BlurProgressiveConfig& config,
                                    const Bounds* roi) noexcept {
    if (!bgfx::isValid(sharp_source) || !bgfx::isValid(blurred_source) || width == 0 || height == 0) [[unlikely]] {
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

    if (kit::vfx::isNoopRenderer()) {
      return;
    }

    constexpr uint32_t kSamplerFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    constexpr uint64_t kOpaqueState = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A;
    constexpr uint64_t kFactorBlendState = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                                           BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_FACTOR, BGFX_STATE_BLEND_INV_FACTOR);

    auto submitBlitQuad = [&](bgfx::TextureHandle tex, uint64_t state, uint32_t rgba) noexcept -> bool {
#if REFLET_BLUR_HAS_KAWASE
      if (!up_pipeline_.isValid() || !up_pipeline_.fullscreenQuad().isValid()) {
        return false;
      }
      const kit::vfx::shaders::KawaseUpParams params{.blur_offset = {0.0f, 0.0f, 0.0f, 1.0f}};
      up_pipeline_.encode(view)
          .texture(kit::vfx::shaders::KawaseUpSampler::s_src_tex, tex, kSamplerFlags)
          .params(params);
      up_pipeline_.fullscreenQuad().bind();
      bgfx::setState(state, rgba);
      bgfx::submit(view, up_pipeline_.program().handle());
      return true;
#elif REFLET_BLUR_HAS_GAUSSIAN
      if (!gaussian_pipeline_.isValid() || !gaussian_pipeline_.fullscreenQuad().isValid()) {
        return false;
      }
      const kit::vfx::shaders::BlurGaussianParams params{.blur_offset = {0.0f, 0.0f, 0.0f, 0.0f}};
      gaussian_pipeline_.encode(view)
          .texture(kit::vfx::shaders::BlurGaussianSampler::s_src_tex, tex, kSamplerFlags)
          .params(params);
      gaussian_pipeline_.fullscreenQuad().bind();
      bgfx::setState(state, rgba);
      bgfx::submit(view, gaussian_pipeline_.program().handle());
      return true;
#elif REFLET_BLUR_HAS_BOX
      if (!box_pipeline_.isValid() || !box_pipeline_.fullscreenQuad().isValid()) {
        return false;
      }
      const kit::vfx::shaders::BlurBoxParams params{.blur_offset = {0.0f, 0.0f, 0.0f, 0.0f}};
      box_pipeline_.encode(view)
          .texture(kit::vfx::shaders::BlurBoxSampler::s_src_tex, tex, kSamplerFlags)
          .params(params);
      box_pipeline_.fullscreenQuad().bind();
      bgfx::setState(state, rgba);
      bgfx::submit(view, box_pipeline_.program().handle());
      return true;
#else
      static_cast<void>(tex);
      static_cast<void>(state);
      static_cast<void>(rgba);
      return false;
#endif
    };

    auto submitBlitTransient = [&](bgfx::TextureHandle tex, const bgfx::TransientVertexBuffer& tvb,
                                   const bgfx::TransientIndexBuffer& tib, uint64_t state, uint32_t rgba) noexcept {
#if REFLET_BLUR_HAS_KAWASE
      if (!up_pipeline_.isValid()) {
        return;
      }
      const kit::vfx::shaders::KawaseUpParams params{.blur_offset = {0.0f, 0.0f, 0.0f, 1.0f}};
      up_pipeline_.encode(view)
          .texture(kit::vfx::shaders::KawaseUpSampler::s_src_tex, tex, kSamplerFlags)
          .params(params);
      bgfx::setVertexBuffer(0, &tvb);
      bgfx::setIndexBuffer(&tib);
      bgfx::setState(state, rgba);
      bgfx::submit(view, up_pipeline_.program().handle());
#elif REFLET_BLUR_HAS_GAUSSIAN
      if (!gaussian_pipeline_.isValid()) {
        return;
      }
      const kit::vfx::shaders::BlurGaussianParams params{.blur_offset = {0.0f, 0.0f, 0.0f, 0.0f}};
      gaussian_pipeline_.encode(view)
          .texture(kit::vfx::shaders::BlurGaussianSampler::s_src_tex, tex, kSamplerFlags)
          .params(params);
      bgfx::setVertexBuffer(0, &tvb);
      bgfx::setIndexBuffer(&tib);
      bgfx::setState(state, rgba);
      bgfx::submit(view, gaussian_pipeline_.program().handle());
#elif REFLET_BLUR_HAS_BOX
      if (!box_pipeline_.isValid()) {
        return;
      }
      const kit::vfx::shaders::BlurBoxParams params{.blur_offset = {0.0f, 0.0f, 0.0f, 0.0f}};
      box_pipeline_.encode(view)
          .texture(kit::vfx::shaders::BlurBoxSampler::s_src_tex, tex, kSamplerFlags)
          .params(params);
      bgfx::setVertexBuffer(0, &tvb);
      bgfx::setIndexBuffer(&tib);
      bgfx::setState(state, rgba);
      bgfx::submit(view, box_pipeline_.program().handle());
#else
      static_cast<void>(tex);
      static_cast<void>(tvb);
      static_cast<void>(tib);
      static_cast<void>(state);
      static_cast<void>(rgba);
#endif
    };

    // Base pass: crisp unblurred backdrop across the active ROI.
    if (!submitBlitQuad(sharp_source, kOpaqueState, 0u)) {
      return;
    }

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
          if (strength >= 0.998f) {
            submitBlitTransient(blurred_source, tvb, tib, kOpaqueState, 0u);
          } else {
            submitBlitTransient(blurred_source, tvb, tib, kFactorBlendState, makeBlendRgba(strength));
          }
          radial_submitted = true;
        }
      }
      if (!radial_submitted) {
        const float avg = config.sampleStrength(0.5f);
        if (avg > 0.002f) {
          bgfx::setScissor(rx, ry, rw, rh);
          if (avg >= 0.998f) {
            static_cast<void>(submitBlitQuad(blurred_source, kOpaqueState, 0u));
          } else {
            static_cast<void>(submitBlitQuad(blurred_source, kFactorBlendState, makeBlendRgba(avg)));
          }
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
      if (strength >= 0.998f) {
        static_cast<void>(submitBlitQuad(blurred_source, kOpaqueState, 0u));
      } else {
        static_cast<void>(submitBlitQuad(blurred_source, kFactorBlendState, makeBlendRgba(strength)));
      }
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
                                   const Bounds* roi,
                                   float crossfade,
                                   bool use_uniform_nosharp,
                                   const float* uv_remap) noexcept {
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
    static_cast<void>(crossfade);
    static_cast<void>(use_uniform_nosharp);
    static_cast<void>(uv_remap);
    return;
#else
    const bool nosharp_active = use_uniform_nosharp && hasUniformNoSharpPipeline();
    if (nosharp_active) {
      if (!bgfx::isValid(far_source) || width == 0 || height == 0) [[unlikely]] {
        return;
      }
    } else if (!bgfx::isValid(sharp_source) || !bgfx::isValid(near_source) || !bgfx::isValid(far_source) ||
               width == 0 || height == 0) [[unlikely]] {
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

    const bgfx::Caps* caps = bgfx::getCaps();
    const bool origin_bl = (caps != nullptr) ? caps->originBottomLeft : false;
    const float falloff = (config.edge_falloff > 0.0f) ? config.edge_falloff : 1.0f;

    // Preserve dst alpha (1.0) on Wayland/RGBA swapchains so progressive seams never punch holes to desktop.
    constexpr uint64_t kAlphaBlendState =
        BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
        BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA, BGFX_STATE_BLEND_ONE,
                                       BGFX_STATE_BLEND_INV_SRC_ALPHA);

    if (nosharp_active) {
      if (kit::vfx::isNoopRenderer()) {
        ++no_sharp_final_count_;
        return;
      }
      if (!uniform_nosharp_pipeline_.isValid()) {
        return;
      }
      // Far-only uniform path (D07/Z05/Z06): bind ONLY s_blur_far at slot 0.
      const kit::vfx::shaders::BlurUniformNoSharpParams params{
          .prog_rect = {rect_vec[0], rect_vec[1], rect_vec[2], rect_vec[3]},
          .prog_radii = {radii_vec[0], radii_vec[1], radii_vec[2], radii_vec[3]},
          .prog_params = {3.0f, falloff, fw, origin_bl ? -fh : fh},
          .prog_style = {std::max(0.0f, config.vibrancy), std::max(0.0f, config.brightness),
                         std::max(0.0f, config.dither), std::clamp(crossfade, 0.0f, 1.0f)},
      };
      uniform_nosharp_pipeline_.encode(view)
          .texture(kit::vfx::shaders::BlurUniformNosharpSampler::s_blur_far, far_source, kit::vfx::kVfxSamplerFlags)
          .params(params)
          .state(kAlphaBlendState)
          .drawFullscreen();
      ++no_sharp_final_count_;
      return;
    }

    const bool is_uniform = !needsNearBridge(config);
    if (!sorted_stops_.matches(config, is_uniform)) {
      sorted_stops_.compute(config, is_uniform);
      if (!is_uniform && config.stop_count > 1u && config.maxIntensity() > 1e-6f) {
        ++stop_sort_count_;
      }
    }
    if (kit::vfx::isNoopRenderer() || !progressive_pipeline_.isValid()) {
      return;
    }
    const auto& sorted_stops = sorted_stops_.sorted_stops;
    const float mode_val = is_uniform ? 3.0f : static_cast<float>(config.direction);
    const kit::vfx::shaders::BlurProgressiveParams params{
        .prog_rect = {rect_vec[0], rect_vec[1], rect_vec[2], rect_vec[3]},
        .prog_radii = {radii_vec[0], radii_vec[1], radii_vec[2], radii_vec[3]},
        .prog_stops0 = {sorted_stops[0].position, sorted_stops[0].intensity, sorted_stops[1].position,
                        sorted_stops[1].intensity},
        .prog_stops1 = {sorted_stops[2].position, sorted_stops[2].intensity, sorted_stops[3].position,
                        sorted_stops[3].intensity},
        .prog_params = {mode_val, falloff, fw, origin_bl ? -fh : fh},
        .prog_style = {std::max(0.0f, config.vibrancy), std::max(0.0f, config.brightness),
                       std::max(0.0f, config.dither), std::clamp(crossfade, 0.0f, 1.0f)},
        .source_uv_remap = uv_remap != nullptr ? gpu::Vec4f{uv_remap[0], uv_remap[1], uv_remap[2], uv_remap[3]}
                                               : gpu::Vec4f{1.0f, 1.0f, 0.0f, 0.0f},
    };
    progressive_pipeline_.encode(view)
        .texture(kit::vfx::shaders::BlurProgressiveSampler::s_sharp, sharp_source, kit::vfx::kVfxSamplerFlags)
        .texture(kit::vfx::shaders::BlurProgressiveSampler::s_blur_near, near_source, kit::vfx::kVfxSamplerFlags)
        .texture(kit::vfx::shaders::BlurProgressiveSampler::s_blur_far, far_source, kit::vfx::kVfxSamplerFlags)
        .params(params)
        .state(kAlphaBlendState)
        .drawFullscreen();
#endif
  }

  bool Blur::renderUniformNoSharpBatch(bgfx::ViewId view,
                                       bgfx::FrameBufferHandle target_fb,
                                       uint16_t width,
                                       uint16_t height,
                                       bgfx::TextureHandle far_source,
                                       const BlurCompositeInstance* instances,
                                       std::size_t count,
                                       const Bounds* clip_px) noexcept {
#if !REFLET_HAS_PROGRESSIVE_BLUR
    static_cast<void>(view);
    static_cast<void>(target_fb);
    static_cast<void>(width);
    static_cast<void>(height);
    static_cast<void>(far_source);
    static_cast<void>(instances);
    static_cast<void>(count);
    static_cast<void>(clip_px);
    return false;
#else
    if (count == 0u) {
      return true;
    }
    if (!initialized_ || !DeviceResource::canAllocate() || !DeviceResource::isCurrent(device_generation_) ||
        !bgfx::isValid(far_source) || width == 0u || height == 0u || instances == nullptr) [[unlikely]] {
      return false;
    }
    const bgfx::Caps* caps = bgfx::getCaps();
    if (caps == nullptr) {
      return false;
    }

    uint16_t clip_x = 0u;
    uint16_t clip_y = 0u;
    uint16_t clip_w = width;
    uint16_t clip_h = height;
    if (clip_px != nullptr) {
      if (!computeScaledRoi(*clip_px, 0.0f, width, height, width, height, clip_x, clip_y, clip_w, clip_h)) {
        return false;
      }
    }

    constexpr uint64_t kAlphaBlendState =
        BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
        BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA, BGFX_STATE_BLEND_ONE,
                                       BGFX_STATE_BLEND_INV_SRC_ALPHA);
    constexpr uint16_t kInstanceStride = 48u;
    const float fw = static_cast<float>(width);
    const float fh = static_cast<float>(height);
    const bool can_instance = hasUniformNoSharpInstPipeline() && ((caps->supported & BGFX_CAPS_INSTANCING) != 0u) &&
                              (count <= static_cast<std::size_t>(UINT32_MAX)) &&
                              (bgfx::getAvailInstanceDataBuffer(static_cast<uint32_t>(count), kInstanceStride) >=
                               static_cast<uint32_t>(count));

    if (kit::vfx::isNoopRenderer()) {
      ++no_sharp_final_count_;
      return true;
    }

    if (can_instance && uniform_nosharp_inst_pipeline_.isValid() &&
        uniform_nosharp_inst_pipeline_.fullscreenQuad().isValid()) {
      bgfx::InstanceDataBuffer idb{};
      bgfx::allocInstanceDataBuffer(&idb, static_cast<uint32_t>(count), kInstanceStride);
      auto* dst = reinterpret_cast<float*>(idb.data);
      for (std::size_t i = 0u; i < count; ++i) {
        const BlurCompositeInstance& inst = instances[i];
        float* row = dst + i * 12u;
        row[0] = inst.rect_px.x;
        row[1] = inst.rect_px.y;
        row[2] = std::max(0.0f, inst.rect_px.width);
        row[3] = std::max(0.0f, inst.rect_px.height);
        row[4] = std::max(0.0f, inst.radii_px.top_left);
        row[5] = std::max(0.0f, inst.radii_px.top_right);
        row[6] = std::max(0.0f, inst.radii_px.bottom_right);
        row[7] = std::max(0.0f, inst.radii_px.bottom_left);
        row[8] = std::max(0.0f, inst.vibrancy);
        row[9] = std::max(0.0f, inst.brightness);
        row[10] = std::max(0.0f, inst.dither);
        row[11] = std::clamp(inst.crossfade, 0.0f, 1.0f);
      }
      bgfx::setViewRect(view, 0, 0, width, height);
      if (clip_px != nullptr) {
        bgfx::setViewScissor(view, clip_x, clip_y, clip_w, clip_h);
      } else {
        bgfx::setViewScissor(view, 0, 0, 0, 0);
      }
      bgfx::setViewFrameBuffer(view, target_fb);
      bgfx::setViewClear(view, BGFX_CLEAR_NONE);
      bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
      const float signed_fh = caps->originBottomLeft ? -fh : fh;
      const kit::vfx::shaders::BlurUniformNoSharpInstParams fs_params{
          .prog_params = {3.0f, 1.0f, fw, signed_fh},
      };
      const kit::vfx::shaders::BlurUniformNoSharpInstVsParams vs_params{
          .prog_params = {3.0f, 1.0f, fw, signed_fh},
      };
      uniform_nosharp_inst_pipeline_.encode(view)
          .texture(kit::vfx::shaders::BlurUniformNosharpInstSampler::s_blur_far, far_source, kit::vfx::kVfxSamplerFlags)
          .params(fs_params)
          .vertexParams(vs_params);
      uniform_nosharp_inst_pipeline_.fullscreenQuad().bind();
      bgfx::setInstanceDataBuffer(&idb);
      bgfx::setState(kAlphaBlendState);
      bgfx::submit(view, uniform_nosharp_inst_pipeline_.program().handle());
      ++no_sharp_final_count_;
      return true;
    }

    if (!uniform_nosharp_pipeline_.isValid()) {
      return false;
    }
    const Bounds full_bounds(0.0f, 0.0f, fw, fh);
    const Bounds active_clip = (clip_px != nullptr) ? clip_px->intersection(full_bounds) : full_bounds;
    bgfx::setViewRect(view, 0, 0, width, height);
    if (clip_px != nullptr) {
      bgfx::setViewScissor(view, clip_x, clip_y, clip_w, clip_h);
    } else {
      bgfx::setViewScissor(view, 0, 0, 0, 0);
    }
    bgfx::setViewFrameBuffer(view, target_fb);
    bgfx::setViewClear(view, BGFX_CLEAR_NONE);
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
    for (std::size_t i = 0u; i < count; ++i) {
      const BlurCompositeInstance& inst = instances[i];
      uint16_t sx = 0u;
      uint16_t sy = 0u;
      uint16_t sw = width;
      uint16_t sh = height;
      const Bounds draw_roi = inst.rect_px.expanded(1.0f, 1.0f).intersection(active_clip);
      if (!computeScaledRoi(draw_roi, 0.0f, width, height, width, height, sx, sy, sw, sh)) {
        continue;
      }
      const kit::vfx::shaders::BlurUniformNoSharpParams params{
          .prog_rect = {inst.rect_px.x, inst.rect_px.y, std::max(0.0f, inst.rect_px.width),
                        std::max(0.0f, inst.rect_px.height)},
          .prog_radii = {std::max(0.0f, inst.radii_px.top_left), std::max(0.0f, inst.radii_px.top_right),
                         std::max(0.0f, inst.radii_px.bottom_right), std::max(0.0f, inst.radii_px.bottom_left)},
          .prog_params = {3.0f, 1.0f, fw, caps->originBottomLeft ? -fh : fh},
          .prog_style = {std::max(0.0f, inst.vibrancy), std::max(0.0f, inst.brightness), std::max(0.0f, inst.dither),
                         std::clamp(inst.crossfade, 0.0f, 1.0f)},
      };
      uniform_nosharp_pipeline_.encode(view)
          .texture(kit::vfx::shaders::BlurUniformNosharpSampler::s_blur_far, far_source, kit::vfx::kVfxSamplerFlags)
          .params(params)
          .scissor(sx, sy, sw, sh)
          .state(kAlphaBlendState)
          .drawFullscreen();
      ++no_sharp_final_count_;
    }
    return true;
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
    BlurOptions opts = options_;
    opts.progressive = config;
    opts.radius = std::max(options_.radius, config.maxIntensity());
    const bgfx::TextureHandle out = record(first_view, source, source_width, source_height, target_fb, false, roi,
                                           config.frame_seq, UINT16_MAX, nullptr, &opts);
    return bgfx::isValid(out);
  }

#if REFLET_HAS_COMPUTE_BLUR
  namespace {

    template <typename PipelineT>
    void dispatchBlurComputePipeline(const PipelineT& pipeline,
                                     bgfx::ViewId view,
                                     uint16_t base_width,
                                     uint16_t base_height,
                                     float blur_padding,
                                     uint16_t dst_width,
                                     uint16_t dst_height,
                                     bgfx::TextureHandle source,
                                     bgfx::TextureHandle dst_texture,
                                     bgfx::TextureFormat::Enum dst_format,
                                     const float (&offset)[4],
                                     uint32_t group_size,
                                     const Bounds* roi,
                                     float sigma_inv_2s2 = 0.0f) noexcept {
      if (!bgfx::isValid(source) || !bgfx::isValid(dst_texture) || !pipeline.isValid() || dst_width == 0 ||
          dst_height == 0) [[unlikely]] {
        return;
      }

      uint32_t dispatch_w = dst_width;
      uint32_t dispatch_h = dst_height;
      gpu::Vec4f roi_vec{0.0f, 0.0f, 0.0f, 0.0f};
      if (roi != nullptr && base_width > 0 && base_height > 0) {
        uint16_t sx = 0;
        uint16_t sy = 0;
        uint16_t sw = dst_width;
        uint16_t sh = dst_height;
        if (!computeScaledRoi(*roi, blur_padding, base_width, base_height, dst_width, dst_height, sx, sy, sw, sh)) {
          return;
        }
        roi_vec = {static_cast<float>(sx), static_cast<float>(sy), static_cast<float>(sw), static_cast<float>(sh)};
        dispatch_w = sw;
        dispatch_h = sh;
      }

      const gpu::Vec4f dst_size{
          static_cast<float>(dst_width),
          static_cast<float>(dst_height),
          1.0f / static_cast<float>(dst_width),
          1.0f / static_cast<float>(dst_height),
      };

      // Compute views can reuse a previous raster pass ID with a clear and an old framebuffer.
      bgfx::resetView(view);
      auto enc = pipeline.encode(view);
      enc.texture(0u, source, kit::vfx::kVfxSamplerFlags);
      enc.image(1u, dst_texture, gpu::Access::Write, dst_format, 0u);
      if constexpr (std::is_same_v<PipelineT, gpu::ComputePipeline<kit::vfx::shaders::ComputeBlurGaussianParams,
                                                                   kit::vfx::shaders::BlurGaussianSampler>>) {
        const kit::vfx::shaders::ComputeBlurGaussianParams params{
            .blur_offset = {offset[0], offset[1], offset[2], offset[3]},
            .compute_dst_size = dst_size,
            .blur_roi = roi_vec,
            .blur_sigma = {sigma_inv_2s2 > 0.0f ? sigma_inv_2s2 : 0.0f, 0.0f, 0.0f, 0.0f},
        };
        enc.params(params);
      } else {
        static_cast<void>(sigma_inv_2s2);
        using ParamsT =
            std::conditional_t<std::is_same_v<PipelineT, gpu::ComputePipeline<kit::vfx::shaders::ComputeBlurBoxParams,
                                                                              kit::vfx::shaders::BlurBoxSampler>>,
                               kit::vfx::shaders::ComputeBlurBoxParams, kit::vfx::shaders::ComputeKawaseParams>;
        const ParamsT params{
            .blur_offset = {offset[0], offset[1], offset[2], offset[3]},
            .compute_dst_size = dst_size,
            .blur_roi = roi_vec,
        };
        enc.params(params);
      }
      enc.dispatchThreads(dispatch_w, group_size, dispatch_h, group_size);
    }

  }  // namespace
#endif

  void Blur::renderComputePass(bgfx::ViewId view,
                               uint16_t dst_width,
                               uint16_t dst_height,
                               bgfx::TextureHandle source,
                               bgfx::TextureHandle dst_texture,
                               bool upsample,
                               float step_x,
                               float step_y,
                               float scale,
                               const Bounds* roi) noexcept {
#if REFLET_HAS_COMPUTE_BLUR && REFLET_BLUR_HAS_KAWASE
    // `scale` carries in_blurOffset (dst px) and `step_x, step_y` carry inv_dst_texel_size.
    const bool frosted_down = (options_.type == BlurType::Frosted && !upsample);
    const float offset[4] = {step_x, step_y, scale, frosted_down ? -1.0f : 1.0f};
    if (upsample) {
      dispatchBlurComputePipeline(compute_up_pipeline_, view, width_, height_, 0.0f, dst_width, dst_height, source,
                                  dst_texture, target_format_, offset, 8u, roi);
    } else {
      dispatchBlurComputePipeline(compute_down_pipeline_, view, width_, height_, 0.0f, dst_width, dst_height, source,
                                  dst_texture, target_format_, offset, 8u, roi);
    }
#else
    static_cast<void>(view);
    static_cast<void>(dst_width);
    static_cast<void>(dst_height);
    static_cast<void>(source);
    static_cast<void>(dst_texture);
    static_cast<void>(upsample);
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
                                        bool is_gaussian,
                                        float stride_x,
                                        float stride_y,
                                        bool vertical,
                                        float step_px,
                                        float inv_2s2,
                                        const Bounds* roi) noexcept {
#if REFLET_HAS_COMPUTE_BLUR
    const float z_packed = (vertical ? 1.0f : 0.0f) + static_cast<float>(resolveBlurTier(options_.quality)) * 2.0f;
    const float offset[4] = {stride_x, stride_y, z_packed, step_px};
#if REFLET_BLUR_HAS_GAUSSIAN
    if (is_gaussian) {
      dispatchBlurComputePipeline(compute_gaussian_pipeline_, view, width_, height_, 0.0f, dst_width, dst_height,
                                  source, dst_texture, target_format_, offset, 16u, roi, inv_2s2);
      return;
    }
#endif
#if REFLET_BLUR_HAS_BOX
    if (!is_gaussian) {
      dispatchBlurComputePipeline(compute_box_pipeline_, view, width_, height_, 0.0f, dst_width, dst_height, source,
                                  dst_texture, target_format_, offset, 16u, roi, inv_2s2);
      return;
    }
#endif
    static_cast<void>(offset);
#else
    static_cast<void>(view);
    static_cast<void>(dst_width);
    static_cast<void>(dst_height);
    static_cast<void>(source);
    static_cast<void>(dst_texture);
    static_cast<void>(is_gaussian);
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

  bool Blur::applyToTarget(bgfx::ViewId first_view,
                           bgfx::TextureHandle input_tex,
                           uint16_t w,
                           uint16_t h,
                           uint16_t src_w,
                           uint16_t src_h,
                           bgfx::FrameBufferHandle target_fb,
                           const Bounds* roi,
                           const PostEffectParams& params,
                           const ShaderCache& cache) noexcept {
    const uint16_t eff_src_w = src_w > 0 ? src_w : w;
    const uint16_t eff_src_h = src_h > 0 ? src_h : h;
    BlurOptions opts = options_;
    opts.type = resolveBlurTypeFallback(opts.type);
    opts.radius = params.p[0];
    if (eff_src_w != w || eff_src_h != h) {
      // Source is already pre-scaled; skip extra downsample levels whose guard requires source == target.
      opts.downsample_levels = 0;
    }
    if (params.user_data != nullptr && params.p[2] > 0.5f) {
      const auto* cfg = static_cast<const BlurProgressiveConfig*>(params.user_data);
      opts.progressive = *cfg;
    } else {
      opts.progressive.frame_seq = 0u;
      opts.progressive.pyramid_roi = {};
    }
    if (!std::isfinite(opts.radius) || opts.radius < 0.0f) {
      last_views_consumed_ = 0u;
      return false;
    }
    // Reuse already-prepared targets/programs without mutating `this->options_` (G08 / B02).
    // On a cold `prepare()` that succeeds, keep `options_` aligned with the prepared GPU state.
    if (!canReusePrepared(w, h, cache, opts, false)) {
      const BlurOptions saved_options = options_;
      if (!prepare(w, h, cache, opts, false)) {
        options_ = saved_options;
        last_views_consumed_ = 0u;
        return false;
      }
    }
    record(first_view, input_tex, eff_src_w, eff_src_h, target_fb, false, roi, opts.progressive.frame_seq, UINT16_MAX,
           nullptr, &opts);
    return last_views_consumed_ != 0u;
  }

  void Blur::applyPreparedBackdrop(BackdropFilterRequest& request) noexcept {
    applyPreparedBackdrop(request, options_);
  }

  void Blur::applyPreparedBackdrop(BackdropFilterRequest& request, const BlurOptions& options) noexcept {
    if (request.handled || request.width != width_ || request.height != height_) {
      return;
    }
    const auto src_w = request.source_width != 0u ? request.source_width : width_;
    const auto src_h = request.source_height != 0u ? request.source_height : height_;
    BackdropAccess access{};
    const BackdropSourceHints hints{
        .uv_scale = {request.uv_scale[0], request.uv_scale[1]},
        .uv_offset = {request.uv_offset[0], request.uv_offset[1]},
        .opaque_dest = request.opaque_dest,
        .source_is_active_target = request.source_is_active_target,
    };
    record(request.view_id, request.source, src_w, src_h, request.target_fb, false, request.roi,
           options.progressive.frame_seq, request.max_views, &access, &options, &hints);
    if (last_views_consumed_ != 0u) {
      request.views_consumed = last_views_consumed_;
      request.source_bounds = access.source;
      request.write_bounds = access.write;
      request.handled = true;
    }
  }

  bgfx::TextureHandle Blur::record(bgfx::ViewId first_view,
                                   bgfx::TextureHandle source,
                                   uint16_t source_width,
                                   uint16_t source_height,
                                   bgfx::FrameBufferHandle target_fb,
                                   bool texture_output,
                                   const Bounds* roi,
                                   uint64_t frame_seq,
                                   uint16_t max_views,
                                   BackdropAccess* access,
                                   const BlurOptions* override_options,
                                   const BackdropSourceHints* hints) noexcept {
    last_views_consumed_ = 0u;
    const BlurOptions& eff = override_options ? *override_options : options_;
    const bool use_pool = transient_pool_ != nullptr && !isSeparable(eff.type);
    if (!initialized_ || !DeviceResource::canAllocate() || !DeviceResource::isCurrent(device_generation_) ||
        !bgfx::isValid(source) || source_width == 0 || source_height == 0 || (texture_output && !texture_output_) ||
        width_ == 0u || height_ == 0u || use_pool != using_pool_) {
      return BGFX_INVALID_HANDLE;
    }
    const Bounds full_target(0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_));
    if (max_views == 0u ||
        (roi != nullptr && (!isNonEmptyBounds(*roi) || !isNonEmptyBounds(roi->intersection(full_target))))) {
      return BGFX_INVALID_HANDLE;
    }
    const bgfx::ViewId orig_first_view = first_view;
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

    const bool opaque_dest = (hints != nullptr) ? hints->opaque_dest : true;
    const bool source_is_active_target = (hints != nullptr) ? hints->source_is_active_target : false;
    if (hints != nullptr &&
        (!std::isfinite(hints->uv_scale[0]) || !std::isfinite(hints->uv_scale[1]) || hints->uv_scale[0] <= 0.0f ||
         hints->uv_scale[1] <= 0.0f || !std::isfinite(hints->uv_offset[0]) || !std::isfinite(hints->uv_offset[1]))) {
      return BGFX_INVALID_HANDLE;
    }
    const float src_uv_remap[4] = {
        (hints != nullptr) ? hints->uv_scale[0] : 1.0f,
        (hints != nullptr) ? hints->uv_scale[1] : 1.0f,
        (hints != nullptr) ? hints->uv_offset[0] : 0.0f,
        (hints != nullptr) ? hints->uv_offset[1] : 0.0f,
    };
    const bool has_uv_remap =
        (src_uv_remap[0] != 1.0f || src_uv_remap[1] != 1.0f || src_uv_remap[2] != 0.0f || src_uv_remap[3] != 0.0f);
    const float* pass0_uv_remap = has_uv_remap ? src_uv_remap : nullptr;
    const float eff_crossfade =
        (eff.radius < 10.0f) ? std::clamp(std::max(0.0f, eff.radius) / 10.0f, 0.0f, 1.0f) : 1.0f;
    const bool prog_requested =
        !texture_output &&
        (eff.progressive.uniform_mode || (eff.progressive.enabled && eff.progressive.stop_count > 0u) ||
         eff.progressive.corner_radii_px.fastSdfMode() != CornerSymmetry::kZero);
    const bool want_uniform_nosharp =
        prog_requested && hasUniformNoSharpPipeline() && canUseUniformNoSharp(eff, eff_crossfade, opaque_dest);
    const bool use_progressive_shader = prog_requested && (want_uniform_nosharp || hasProgressivePipeline());
    // Never bind the active render target as a sampled sharp source on the final composite pass (Z03/Z05).
    if (source_is_active_target && !want_uniform_nosharp) {
      return BGFX_INVALID_HANDLE;
    }
    // Compact snapshot UV remapping is wired only for raster DualKawase/Frosted progressive passes (R02).
    if (has_uv_remap &&
        (isComputeActive() || isSeparable(eff.type) || eff.downsample_levels != 0u || !use_progressive_shader)) {
      return BGFX_INVALID_HANDLE;
    }
    const bool is_non_uniform_progressive = use_progressive_shader && needsNearBridge(eff.progressive);
    constexpr uint8_t kInvalidSlot = TransientTargetPoolBase::kInvalidSlot;
    const BlurPlan* plan =
        getOrCompilePlan(eff, texture_output, use_progressive_shader, is_non_uniform_progressive, want_uniform_nosharp);
    if (plan == nullptr) {
      return BGFX_INVALID_HANDLE;
    }
    const bool pyramid_eligible = kHasPixelCache && use_progressive_shader && frame_seq != 0u;
    const bool pyramid_cache_hit =
        kHasPixelCache && use_progressive_shader &&
        canHitPyramidCache(source, source_width, source_height, frame_seq, eff, texture_output, roi, pass0_uv_remap);
    static_cast<void>(pyramid_eligible);
    const uint32_t view_limit =
        std::min<uint32_t>(bgfx::getCaps()->limits.maxViews, static_cast<uint32_t>(first_view) + max_views);
    if (access && roi && eff.type == BlurType::DualKawase) {
      uint16_t x, y, w, h;
      if (computeScaledRoi(*roi, use_progressive_shader ? 1.0f : 0.0f, width_, height_, width_, height_, x, y, w, h)) {
        access->write =
            Bounds(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h));
      }
    }
    const bool track_source = access && isNonEmptyBounds(access->write) && source_width == width_ &&
                              source_height == height_ && !isComputeActive() && eff.downsample_levels == 0;
    // fs_blur_progressive samples sharp even on a cache hit. The outer disc reaches
    // 1.2 * 1.8 pixels per axis, plus a source texel for bilinear reconstruction.
    // The far-only no-sharp shader never samples sharp.
    const float sharp_pad = is_non_uniform_progressive ? 4.0f : (want_uniform_nosharp ? 0.0f : 1.0f);
    if constexpr (kHasPixelCache) {
      if (pyramid_cache_hit) {
        if (track_source && !want_uniform_nosharp) {
          access->source = access->write.expanded(sharp_pad, sharp_pad).intersection(full_target);
        }
        if (static_cast<uint32_t>(first_view) + 1u > view_limit) {
          return BGFX_INVALID_HANDLE;
        }
        return withPyramidCacheOr(
            *this,
            [&](auto& pc) noexcept {
              renderProgressivePass(first_view, target_fb, width_, height_, source, pc.cached_near_tex,
                                    pc.cached_far_tex, eff.progressive, roi, eff_crossfade, want_uniform_nosharp,
                                    pass0_uv_remap);
              ++shared_pyramid_hit_count_;
              ++pc.obs_frame_reuse_hits;
              pc.pixel_cache_hysteresis.recordHit();
              last_views_consumed_ = 1u;
              return pc.cached_far_tex;
            },
            bgfx::TextureHandle(BGFX_INVALID_HANDLE));
      }
    } else {
      static_cast<void>(pyramid_cache_hit);
    }
    if (static_cast<uint32_t>(first_view) + plan->max_view_budget > view_limit) {
      return BGFX_INVALID_HANDLE;
    }
    bool allow_pyramid_retention = false;
    if constexpr (kHasPixelCache) {
      const bool planned_shared_epoch = isNonEmptyBounds(eff.progressive.pyramid_roi) && roi != nullptr &&
                                        !boundsContains(*roi, eff.progressive.pyramid_roi);
      allow_pyramid_retention = withPyramidCacheOr(
          *this,
          [&](auto& pc) noexcept {
            const bool retain = (pc.pixel_cache_hysteresis.mode != PixelCacheMode::ForceOff) &&
                                (pc.pixel_cache_hysteresis.shouldRetain() || planned_shared_epoch);
            if (pyramid_eligible) {
              const bool obs_match = pc.obs_valid && pc.obs_frame_seq == frame_seq && pc.obs_source.idx == source.idx &&
                                     pc.obs_src_w == source_width && pc.obs_src_h == source_height &&
                                     pc.obs_radius == eff.radius && pc.obs_sample_step == eff.sample_step &&
                                     pc.obs_type == eff.type && pc.obs_quality == eff.quality &&
                                     pc.obs_downsample_levels == eff.downsample_levels &&
                                     pc.obs_is_progressive == is_non_uniform_progressive;
              if (obs_match && !pc.cached_has_pyramid) {
                // Stable repeat while retention is paused or re-warming: advance hysteresis toward retention (B09).
                ++pc.obs_frame_reuse_hits;
                pc.pixel_cache_hysteresis.recordHit();
              } else {
                // Skip penalizing a new epoch/frame when the previous frame actually reused the pyramid (disjoint
                // panels).
                if (pc.obs_frame_reuse_hits == 0u) {
                  pc.pixel_cache_hysteresis.recordMiss();
                }
                pc.obs_frame_reuse_hits = 0u;
              }
              pc.obs_source = source;
              pc.obs_frame_seq = frame_seq;
              pc.obs_src_w = source_width;
              pc.obs_src_h = source_height;
              pc.obs_radius = eff.radius;
              pc.obs_sample_step = eff.sample_step;
              pc.obs_type = eff.type;
              pc.obs_quality = eff.quality;
              pc.obs_downsample_levels = eff.downsample_levels;
              pc.obs_is_progressive = is_non_uniform_progressive;
              pc.obs_valid = true;
            }
            return retain;
          },
          false);
    } else {
      static_cast<void>(allow_pyramid_retention);
    }

    const Bounds* coverage_roi = roi;
    if (use_progressive_shader && frame_seq != 0u) {
      const auto& planned = eff.progressive.pyramid_roi;
      coverage_roi = roi && isNonEmptyBounds(planned) && boundsContains(planned, *roi) ? &planned : nullptr;
    }
    // A temporal output may be sampled at a different location on the next frame.
    if (!use_pool && eff.update_interval_frames > 1) {
      coverage_roi = nullptr;
    }
    Bounds expanded_pyramid_roi{};
    const Bounds* pyramid_roi = nullptr;
    auto restrictPyramid = [&](float margin) noexcept {
      if (!coverage_roi || !std::isfinite(margin) || margin >= std::max(width_, height_)) {
        return;
      }
      margin = std::ceil(margin);
      expanded_pyramid_roi = coverage_roi->expanded(margin, margin).intersection(full_target);
      if (isNonEmptyBounds(expanded_pyramid_roi) && !boundsContains(expanded_pyramid_roi, full_target)) {
        pyramid_roi = &expanded_pyramid_roi;
      }
    };

    if (!use_pool && eff.update_interval_frames > 1) {
      pacer_.setUpdateIntervalFrames(eff.update_interval_frames);
      const TemporalDecision decision = pacer_.step();
      if (!decision.should_update && bgfx::isValid(cached_output_)) {
        if (!texture_output) {
          blit(first_view, cached_output_, width_, height_, target_fb, roi);
          last_views_consumed_ = 1u;
        }
        return cached_output_;
      }
    }

    if (!use_pool) {
      // Non-pooled writes overwrite the texture behind any earlier pyramid key.
      invalidatePyramidCache();
    }
    bgfx::TextureHandle current = source;
    uint16_t current_width = source_width;
    uint16_t current_height = source_height;
    const bool fused_separable_ds = isSeparable(eff.type) && eff.fuse_pre_downsample && eff.downsample_levels == 1u &&
                                    !isComputeActive() && !has_uv_remap;
    if (eff.downsample_levels != 0) {
      if (source_width != width_ || source_height != height_ ||
          (!fused_separable_ds && target_fb.idx == downsample_.framebuffer().idx)) {
        return BGFX_INVALID_HANDLE;
      }
      if (!fused_separable_ds) {
        current = downsample_.process(first_view, source);
        if (!bgfx::isValid(current)) {
          return BGFX_INVALID_HANDLE;
        }
        current_width = downsample_.width();
        current_height = downsample_.height();
        first_view = static_cast<bgfx::ViewId>(first_view + eff.downsample_levels);
      }
    }

    const float tier_f = plan->tier_f;

#if REFLET_BLUR_HAS_GAUSSIAN || REFLET_BLUR_HAS_BOX
    if (isSeparable(eff.type)) {
      const bool is_gaussian = (eff.type == BlurType::Gaussian);
#if REFLET_BLUR_HAS_GAUSSIAN && REFLET_BLUR_HAS_BOX
      const BlurRasterPass frag_pass = is_gaussian ? BlurRasterPass::Gaussian : BlurRasterPass::Box;
#elif REFLET_BLUR_HAS_GAUSSIAN
      const BlurRasterPass frag_pass = BlurRasterPass::Gaussian;
#else
      const BlurRasterPass frag_pass = BlurRasterPass::Box;
#endif
      const PassTarget& work = targets_[0];
      // Keep tap spacing <= 1.05 working texels so bilinear-paired taps never skip texels or ghost.
      const float downsample_scale = plan->downsample_scale;
      const float working_radius = eff.radius / downsample_scale;
      const float max_spacing = plan->max_spacing;
      const float spacing = std::clamp(working_radius * 0.16f * eff.sample_step, 0.0f, max_spacing);
      // Eight taps on each side at the highest tier, plus bilinear reconstruction.
      restrictPyramid((8.0f * spacing + 2.0f) * downsample_scale + 1.5f);
      const float sigma = std::clamp(working_radius * 0.45f, 0.75f, 5.0f);
      const float inv_2s2 = is_gaussian ? (1.0f / (2.0f * sigma * sigma)) : 0.0f;
      const auto horizontal = work.texture;
      const bool reduced = eff.downsample_levels != 0;
      const Bounds* vertical_roi = !reduced && !texture_output ? roi : pyramid_roi;
      const bgfx::FrameBufferHandle vertical_target = reduced          ? downsample_.framebuffer()
                                                      : texture_output ? targets_[1].surface.handle()
                                                                       : target_fb;
#if REFLET_HAS_COMPUTE_BLUR
      if (use_compute_active_) {
        const float step_px = spacing * static_cast<float>(work.surface.width()) / static_cast<float>(current_width);
        renderComputeSeparablePass(first_view, work.surface.width(), work.surface.height(), current, work.texture,
                                   is_gaussian, spacing / static_cast<float>(current_width), 0.0f, false, step_px,
                                   inv_2s2, pyramid_roi);
        if (reduced && downsample_.isComputeActive()) {
          renderComputeSeparablePass(static_cast<bgfx::ViewId>(first_view + 1), work.surface.width(),
                                     work.surface.height(), horizontal, downsample_.texture(), is_gaussian, 0.0f,
                                     spacing / static_cast<float>(current_height), true, step_px, inv_2s2,
                                     vertical_roi);
        } else if (!reduced && texture_output) {
          renderComputeSeparablePass(static_cast<bgfx::ViewId>(first_view + 1), work.surface.width(),
                                     work.surface.height(), horizontal, targets_[1].texture, is_gaussian, 0.0f,
                                     spacing / static_cast<float>(current_height), true, step_px, inv_2s2,
                                     vertical_roi);
        } else {
          renderPass(static_cast<bgfx::ViewId>(first_view + 1), vertical_target, work.surface.width(),
                     work.surface.height(), horizontal, frag_pass, 0.0f, spacing / static_cast<float>(current_height),
                     tier_f, inv_2s2, vertical_roi);
        }
      } else
#endif
      {
        const float h_src_w = static_cast<float>(fused_separable_ds ? work.surface.width() : current_width);
        const float v_src_h = static_cast<float>(fused_separable_ds ? work.surface.height() : current_height);
        renderPass(first_view, work.surface.handle(), work.surface.width(), work.surface.height(), current, frag_pass,
                   spacing / h_src_w, 0.0f, tier_f, inv_2s2, pyramid_roi);
        renderPass(static_cast<bgfx::ViewId>(first_view + 1), vertical_target, work.surface.width(),
                   work.surface.height(), horizontal, frag_pass, 0.0f, spacing / v_src_h, tier_f, inv_2s2,
                   vertical_roi);
      }
      bgfx::ViewId end_view = static_cast<bgfx::ViewId>(first_view + 2);
      blur_pass_count_ += 2u;
      if (!reduced && !texture_output) {
        last_views_consumed_ = static_cast<uint8_t>(end_view - orig_first_view);
        return bgfx::isValid(target_fb) ? bgfx::getTexture(target_fb) : bgfx::TextureHandle{bgfx::kInvalidHandle};
      }
      const auto result = reduced ? downsample_.texture() : targets_[1].texture;
      if (eff.update_interval_frames > 1) {
        cached_output_ = result;
      }
      if (!texture_output) {
        if (use_progressive_shader) {
          if constexpr (kHasPixelCache) {
            if (frame_seq != 0u && allow_pyramid_retention) {
              withPyramidCache(*this, [&](auto& pc) noexcept {
                pc.cached_pyramid_roi = coverage_roi != nullptr ? *coverage_roi : Bounds{};
                pc.cached_source = source;
                pc.cached_near_tex = result;
                pc.cached_far_tex = result;
                pc.cached_frame_seq = frame_seq;
                pc.cached_src_w = source_width;
                pc.cached_src_h = source_height;
                pc.cached_radius = eff.radius;
                pc.cached_type = eff.type;
                pc.cached_quality = eff.quality;
                pc.cached_sample_step = eff.sample_step;
                pc.cached_uv_scale[0] = src_uv_remap[0];
                pc.cached_uv_scale[1] = src_uv_remap[1];
                pc.cached_uv_offset[0] = src_uv_remap[2];
                pc.cached_uv_offset[1] = src_uv_remap[3];
                pc.cached_downsample_levels = eff.downsample_levels;
                pc.cached_fuse_pre_downsample = eff.fuse_pre_downsample;
                pc.cached_use_compute = isComputeActive();
#if REFLET_HAS_PROGRESSIVE_BLUR
                pc.cached_is_progressive = is_non_uniform_progressive;
#endif
                pc.cached_has_pyramid = true;
              });
            }
          }
          renderProgressivePass(end_view, target_fb, width_, height_, source, result, result, eff.progressive, roi,
                                eff_crossfade, want_uniform_nosharp, pass0_uv_remap);
        } else if (eff.progressive.enabled && eff.progressive.stop_count > 0u) {
          renderProgressiveBands(end_view, target_fb, width_, height_, source, result, eff.progressive, roi);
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

    const float clamped_px_radius = std::clamp(eff.radius, 0.0f, 250.0f);
    const float local_crossfade = (clamped_px_radius < kMaxCrossFadeRadius)
                                      ? std::clamp(clamped_px_radius / kMaxCrossFadeRadius, 0.0f, 1.0f)
                                      : 1.0f;
    active_crossfade_ = local_crossfade;
    const float aosp_radius = clamped_px_radius * 0.57735f;
    const float filter_depth = kawaseDepth(clamped_px_radius);
    const int filter_passes = static_cast<int>(plan->filter_passes);

    float sum_sq_r = kWeights[0] * kWeights[0];
    for (int i = 0; i < filter_passes; ++i) {
      const float alpha = std::min(1.0f, filter_depth - static_cast<float>(i));
      const float down_w = std::pow(2.0f, static_cast<float>(i)) * alpha * kWeights[1 + i] / kInputScale;
      const float up_w = std::pow(2.0f, static_cast<float>(i + 1)) * alpha * kWeights[4 - i] / kInputScale;
      sum_sq_r += down_w * down_w + up_w * up_w;
    }
    const float step = (sum_sq_r > 1e-6f) ? (aosp_radius * std::sqrt(1.0f / sum_sq_r)) : 0.0f;

    constexpr float kNearOffset = 0.75f;
    if (coverage_roi) {
      // Walk the sampling footprint back from the final bilinear composite. Each tap offset is
      // measured in destination texels and each bilinear read can reach one source texel farther.
      const float pitch = plan->pitch;
      const float stride = step * eff.sample_step;
      const float jitter = eff.type == BlurType::Frosted ? 0.175f : 0.0f;
      float margin = 1.5f + pitch;
      for (int i = 0; i < filter_passes; ++i) {
        const float level = pitch * static_cast<float>(1u << i);
        margin += level * (stride * kWeights[4 - i] + 1.0f);
        margin += 2.0f * level * (stride * kWeights[1 + i] + jitter + 1.0f);
      }
      restrictPyramid(margin);
      if (track_source && pyramid_roi) {
        // Both first passes read the original texture over the entire planned pyramid.
        // Ceil-divided targets bound each pitch from above. Allow a destination texel
        // for scissor rounding and a source texel for bilinear filtering.
        const float far_pad = pitch * (1.0f + kWeights[0] * stride) + 1.0f;
        const float near_pad = is_non_uniform_progressive ? 2.0f * (1.0f + kNearOffset * eff.sample_step) + 1.0f : 0.0f;
        const float pad = std::ceil(std::max(far_pad, near_pad));
        if (std::isfinite(pad) && pad < std::max(width_, height_)) {
          access->source = pyramid_roi->expanded(pad, pad)
                               .unionWith(access->write.expanded(sharp_pad, sharp_pad))
                               .intersection(full_target);
        }
      }
    }

    bgfx::ViewId view_cursor = first_view;
    if (use_pool) {
      // Release any previously leased output or cached pyramid slots belonging to this pool before acquiring fresh
      // ones.
      releaseLeasedOutputSlot();
      releaseCachedPyramidSlots();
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
        const int shift = eff.downsample_levels + i + 2;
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

      if (filter_passes > 0 && is_non_uniform_progressive) {
        const int shift = eff.downsample_levels + 2;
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
                                  bool upsample, bool blend_over, const float* step_uv_remap = nullptr) noexcept {
        ++blur_pass_count_;
        const uint16_t tw = rt.width();
        const uint16_t th = rt.height();
        const float inv_w = (tw > 0u) ? (1.0f / static_cast<float>(tw)) : 0.0f;
        const float inv_h = (th > 0u) ? (1.0f / static_cast<float>(th)) : 0.0f;
        const float scaled_offset = offset_px * eff.sample_step;
        const float signed_cf = (eff.type == BlurType::Frosted && !upsample) ? -cross_fade : cross_fade;
#if REFLET_HAS_COMPUTE_BLUR
        if (use_compute_active_ && !blend_over) {
          renderComputePass(view_cursor++, tw, th, src, rt.texture(), upsample, inv_w, inv_h, scaled_offset,
                            pyramid_roi);
          return;
        }
#endif
        renderPass(view_cursor++, rt.handle(), tw, th, src, upsample ? BlurRasterPass::Up : BlurRasterPass::Down, inv_w,
                   inv_h, scaled_offset, signed_cf, pyramid_roi, blend_over, step_uv_remap);
      };

      uint8_t near_slot = pyramid_slots[0];
      bgfx::TextureHandle near_tex = pyramid_rts[0]->texture();
      if (is_non_uniform_progressive && half_rt != nullptr) {
        submitAospStepRt(*half_rt, current, kNearOffset, 1.0f, false, false, pass0_uv_remap);
        near_slot = half_slot;
        near_tex = half_rt->texture();
      }

      submitAospStepRt(*pyramid_rts[0], current, kWeights[0] * step, 1.0f, false, false, pass0_uv_remap);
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
          renderProgressivePass(final_view, target_fb, width_, height_, source, near_tex, far_tex, eff.progressive, roi,
                                local_crossfade, want_uniform_nosharp, pass0_uv_remap);
          if constexpr (kHasPixelCache) {
            const uint64_t near_lease = transient_pool_->leaseId(near_slot);
            const uint64_t far_lease = far_slot == near_slot ? near_lease : transient_pool_->leaseId(far_slot);
            if (frame_seq != 0u && allow_pyramid_retention && near_lease != 0u && far_lease != 0u) {
              withPyramidCache(*this, [&](auto& pc) noexcept {
                pc.cached_pool_id = transient_pool_->poolId();
                pc.cached_near_slot = near_slot;
                pc.cached_far_slot = far_slot;
                pc.cached_near_lease = near_lease;
                pc.cached_far_lease = far_lease;
                pc.cached_pyramid_roi =
                    (coverage_roi != nullptr && isNonEmptyBounds(*coverage_roi)) ? *coverage_roi : Bounds{};
                pc.cached_source = source;
                pc.cached_near_tex = near_tex;
                pc.cached_far_tex = far_tex;
                pc.cached_frame_seq = frame_seq;
                pc.cached_src_w = source_width;
                pc.cached_src_h = source_height;
                pc.cached_radius = eff.radius;
                pc.cached_type = eff.type;
                pc.cached_quality = eff.quality;
                pc.cached_sample_step = eff.sample_step;
                pc.cached_uv_scale[0] = src_uv_remap[0];
                pc.cached_uv_scale[1] = src_uv_remap[1];
                pc.cached_uv_offset[0] = src_uv_remap[2];
                pc.cached_uv_offset[1] = src_uv_remap[3];
                pc.cached_downsample_levels = eff.downsample_levels;
                pc.cached_fuse_pre_downsample = eff.fuse_pre_downsample;
                pc.cached_use_compute = isComputeActive();
#if REFLET_HAS_PROGRESSIVE_BLUR
                pc.cached_is_progressive = is_non_uniform_progressive;
#endif
                pc.cached_has_pyramid = true;
              });
            } else {
              if (near_slot != kInvalidSlot) {
                transient_pool_->release(near_slot);
              }
              if (far_slot != kInvalidSlot && far_slot != near_slot) {
                transient_pool_->release(far_slot);
              }
            }
          } else {
            if (near_slot != kInvalidSlot) {
              transient_pool_->release(near_slot);
            }
            if (far_slot != kInvalidSlot && far_slot != near_slot) {
              transient_pool_->release(far_slot);
            }
          }
        } else if (eff.progressive.enabled && eff.progressive.stop_count > 0u) {
          renderProgressiveBands(final_view, target_fb, width_, height_, source, current, eff.progressive, roi);
          if (near_slot != kInvalidSlot) {
            transient_pool_->release(near_slot);
          }
          if (far_slot != kInvalidSlot && far_slot != near_slot) {
            transient_pool_->release(far_slot);
          }
        } else {
          renderPass(final_view, target_fb, width_, height_, current, BlurRasterPass::Up,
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
          leased_output_pool_id_ = transient_pool_->poolId();
          leased_output_slot_ = far_slot;
          leased_output_lease_ = transient_pool_->leaseId(far_slot);
          leased_output_tex_ = far_tex;
        }
      }
      last_views_consumed_ = static_cast<uint8_t>(view_cursor - orig_first_view);
      return current;
    }

    auto submitAospStep = [&](const PassTarget& target, bgfx::TextureHandle src, float offset_px, float cross_fade,
                              bool upsample, bool blend_over, const float* step_uv_remap = nullptr) noexcept {
      ++blur_pass_count_;
      const uint16_t tw = target.surface.width();
      const uint16_t th = target.surface.height();
      const float inv_w = (tw > 0u) ? (1.0f / static_cast<float>(tw)) : 0.0f;
      const float inv_h = (th > 0u) ? (1.0f / static_cast<float>(th)) : 0.0f;
      const float scaled_offset = offset_px * eff.sample_step;
      const float signed_cf = (eff.type == BlurType::Frosted && !upsample) ? -cross_fade : cross_fade;
#if REFLET_HAS_COMPUTE_BLUR
      if (use_compute_active_ && !blend_over) {
        renderComputePass(view_cursor++, tw, th, src, target.texture, upsample, inv_w, inv_h, scaled_offset,
                          pyramid_roi);
        return;
      }
#endif
      renderPass(view_cursor++, target.surface.handle(), tw, th, src,
                 upsample ? BlurRasterPass::Up : BlurRasterPass::Down, inv_w, inv_h, scaled_offset, signed_cf,
                 pyramid_roi, blend_over, step_uv_remap);
    };

    // Optional 1/2x gentle bridge pass for non-uniform progressive blur (eliminates 1/1 -> 1/4 frequency jump).
    bgfx::TextureHandle near_tex = targets_[0].texture;
#if REFLET_HAS_PROGRESSIVE_BLUR
    if (is_non_uniform_progressive && half_target_.surface.isValid()) {
      submitAospStep(half_target_, current, kNearOffset, 1.0f, false, false, pass0_uv_remap);
      near_tex = half_target_.texture;
    }
#endif

    // Pass 0: downscale full-res source -> targets_[0] (1/4x) with exact heptagon blur.
    submitAospStep(targets_[0], current, kWeights[0] * step, 1.0f, false, false, pass0_uv_remap);
    bgfx::TextureHandle far_tex = targets_[0].texture;

    // Downscale passes 1..filter_passes (1/8x, 1/16x).
    for (int i = 0; i < filter_passes; ++i) {
      submitAospStep(targets_[i + 1], targets_[i].texture, kWeights[1 + i] * step, 1.0f, false, false);
    }

    // Upscale passes filter_passes-1..0.
    // Uniform composition samples only sharp and far. Blend directly over the first downsample.
    if (filter_passes > 0) {
#if REFLET_HAS_PROGRESSIVE_BLUR
      const bool has_far_scratch = is_non_uniform_progressive && cached_far_target_.surface.isValid();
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
          // The progressive bridge supplies the base color for partial upsampling.
          blit(view_cursor++, near_tex, dst.surface.width(), dst.surface.height(), dst.surface.handle(), pyramid_roi);
        }
        submitAospStep(dst, targets_[i + 1].texture, kWeights[4 - i] * step, alpha, true, partial);
        far_tex = dst.texture;
      }
    }

    current = far_tex;
    if (eff.update_interval_frames > 1) {
      cached_output_ = current;
    }
    if (!texture_output) {
      const bgfx::ViewId final_view = view_cursor++;
      if (use_progressive_shader) {
        if constexpr (kHasPixelCache) {
          if (frame_seq != 0u && allow_pyramid_retention && bgfx::isValid(near_tex) && bgfx::isValid(far_tex)) {
            withPyramidCache(*this, [&](auto& pc) noexcept {
              pc.cached_pyramid_roi =
                  (coverage_roi != nullptr && isNonEmptyBounds(*coverage_roi)) ? *coverage_roi : Bounds{};
              pc.cached_source = source;
              pc.cached_near_tex = near_tex;
              pc.cached_far_tex = far_tex;
              pc.cached_frame_seq = frame_seq;
              pc.cached_src_w = source_width;
              pc.cached_src_h = source_height;
              pc.cached_radius = eff.radius;
              pc.cached_type = eff.type;
              pc.cached_quality = eff.quality;
              pc.cached_sample_step = eff.sample_step;
              pc.cached_uv_scale[0] = src_uv_remap[0];
              pc.cached_uv_scale[1] = src_uv_remap[1];
              pc.cached_uv_offset[0] = src_uv_remap[2];
              pc.cached_uv_offset[1] = src_uv_remap[3];
              pc.cached_downsample_levels = eff.downsample_levels;
              pc.cached_fuse_pre_downsample = eff.fuse_pre_downsample;
              pc.cached_use_compute = isComputeActive();
#if REFLET_HAS_PROGRESSIVE_BLUR
              pc.cached_is_progressive = is_non_uniform_progressive;
#endif
              pc.cached_has_pyramid = true;
            });
          }
        }
        renderProgressivePass(final_view, target_fb, width_, height_, source, near_tex, far_tex, eff.progressive, roi,
                              local_crossfade, want_uniform_nosharp, pass0_uv_remap);
      } else if (eff.progressive.enabled && eff.progressive.stop_count > 0u) {
        renderProgressiveBands(final_view, target_fb, width_, height_, source, current, eff.progressive, roi);
      } else {
        renderPass(final_view, target_fb, width_, height_, current, BlurRasterPass::Up,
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
    renderPass(view, target_fb, width, height, texture, BlurRasterPass::Blit, 0.0f, 0.0f, 1.0f, 0.0f, roi);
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
    const bgfx::TextureHandle out = processToTexture(next_view, input_tex);
    if (!bgfx::isValid(out)) {
      return input_tex;
    }
    next_view = static_cast<bgfx::ViewId>(next_view + last_views_consumed_);
    return out;
  }

  int Blur::preprocess(Region* /*region*/, int submit_pass) {
    if (!initialized_) {
      return submit_pass;
    }
    return submit_pass + passCount();
  }

}  // namespace reflet
