#include <reflet_kits/vfx/vfx_kit.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <reflet_graphics/compositing/surface_filter.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/base/graphics_events.h>
#include <reflet_graphics/rendering/base/renderer.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace reflet::kit::vfx {

  // ---------------------------------------------------------------------------
  // VfxShaderCache (fallback-white texture only)
  // ---------------------------------------------------------------------------

  namespace {

    bool& vfxCacheDestroyedFlag() noexcept {
      static bool destroyed = false;
      return destroyed;
    }

  }  // namespace

  VfxShaderCache::~VfxShaderCache() noexcept {
    // Never call bgfx::destroy() during static exit teardown; bgfx may already be shut down.
    shutdown(false);
    vfxCacheDestroyedFlag() = true;
  }

  bool VfxShaderCache::isDestroyed() noexcept {
    return vfxCacheDestroyedFlag();
  }

  VfxShaderCache& VfxShaderCache::instance() noexcept {
    static VfxShaderCache cache{};
    return cache;
  }

  void VfxShaderCache::onDeviceShutdown() noexcept {
    shutdown(true);
  }

  void VfxShaderCache::acquireLease() noexcept {
    ++lease_count_;
  }

  void VfxShaderCache::releaseLease() noexcept {
    if (lease_count_ > 0u) {
      --lease_count_;
    }
    if (lease_count_ == 0u && initialized_) {
      shutdown(DeviceResource::isCurrent(device_generation_));
    }
  }

  void VfxShaderCache::syncDeviceGeneration() noexcept {
    if (!DeviceResource::canAllocate()) {
      return;
    }
    const uint64_t cur = DeviceResource::currentGeneration();
    if (initialized_ && !DeviceResource::isCurrent(device_generation_)) {
      shutdown(false);
    }
    if (!initialized_) {
      fallback_white_ = BGFX_INVALID_HANDLE;
      device_generation_ = cur;
      initialized_ = true;
      device_guard_.attach<&VfxShaderCache::onDeviceShutdown>(this);
    }
  }

  bgfx::TextureHandle VfxShaderCache::ensureFallbackWhiteTexture() noexcept {
    if (!DeviceResource::canAllocate() || vfxCacheDestroyedFlag()) {
      return BGFX_INVALID_HANDLE;
    }
    syncDeviceGeneration();
    if (!bgfx::isValid(fallback_white_)) {
      static constexpr uint32_t kWhite = 0xffffffffu;
      fallback_white_ = bgfx::createTexture2D(1u, 1u, false, 1u, bgfx::TextureFormat::RGBA8, kVfxSamplerFlags,
                                              bgfx::makeRef(&kWhite, sizeof(kWhite)));
    }
    return fallback_white_;
  }

  void VfxShaderCache::shutdown(bool destroy_gpu) noexcept {
    device_guard_.detach();
    const bool can_destroy = destroy_gpu && initialized_ && DeviceResource::isCurrent(device_generation_);
    if (can_destroy && bgfx::isValid(fallback_white_)) {
      bgfx::destroy(fallback_white_);
    }
    fallback_white_ = BGFX_INVALID_HANDLE;
    device_generation_ = 0u;
    initialized_ = false;
  }

  // ---------------------------------------------------------------------------
  // Shared VFX geometry / format / FullscreenPass view helpers
  // ---------------------------------------------------------------------------

  bgfx::TextureFormat::Enum resolveVfxTargetFormat(bgfx::TextureFormat::Enum requested,
                                                   uint64_t flags,
                                                   bgfx::TextureFormat::Enum fallback) noexcept {
    if (requested < bgfx::TextureFormat::Count && requested != bgfx::TextureFormat::Unknown &&
        requested < bgfx::TextureFormat::UnknownDepth && bgfx::isTextureValid(0, false, 1, requested, flags)) {
      return requested;
    }
    if (fallback != bgfx::TextureFormat::Unknown && requested != fallback &&
        bgfx::isTextureValid(0, false, 1, fallback, flags)) {
      return fallback;
    }
    return bgfx::TextureFormat::Unknown;
  }

  bool computeVfxRoiScissor(const Bounds& roi,
                            uint16_t width,
                            uint16_t height,
                            uint16_t& out_x,
                            uint16_t& out_y,
                            uint16_t& out_w,
                            uint16_t& out_h) noexcept {
    if (!std::isfinite(roi.x) || !std::isfinite(roi.y) || !std::isfinite(roi.width) || !std::isfinite(roi.height) ||
        roi.width <= 0.0f || roi.height <= 0.0f || width == 0u || height == 0u) {
      return false;
    }
    const float fw = static_cast<float>(width);
    const float fh = static_cast<float>(height);
    const uint16_t x0 = static_cast<uint16_t>(std::clamp(std::floor(roi.x), 0.0f, fw));
    const uint16_t y0 = static_cast<uint16_t>(std::clamp(std::floor(roi.y), 0.0f, fh));
    const uint16_t x1 = static_cast<uint16_t>(std::clamp(std::ceil(roi.right()), 0.0f, fw));
    const uint16_t y1 = static_cast<uint16_t>(std::clamp(std::ceil(roi.bottom()), 0.0f, fh));
    if (x1 <= x0 || y1 <= y0) {
      return false;
    }
    out_x = x0;
    out_y = y0;
    out_w = static_cast<uint16_t>(x1 - x0);
    out_h = static_cast<uint16_t>(y1 - y0);
    return true;
  }

  bool applyVfxRoiScissor(bgfx::ViewId view, const Bounds* roi, uint16_t width, uint16_t height) noexcept {
    if (roi == nullptr) {
      bgfx::setViewScissor(view, 0, 0, 0, 0);
      return true;
    }
    uint16_t sx = 0u;
    uint16_t sy = 0u;
    uint16_t sw = 0u;
    uint16_t sh = 0u;
    if (!computeVfxRoiScissor(*roi, width, height, sx, sy, sw, sh)) {
      return false;
    }
    bgfx::setViewScissor(view, sx, sy, sw, sh);
    return true;
  }

  void FullscreenPass::setupView(bgfx::ViewId view,
                                 bgfx::FrameBufferHandle target_fb,
                                 uint16_t width,
                                 uint16_t height,
                                 uint16_t clear_flags,
                                 uint32_t clear_rgba) noexcept {
    bgfx::setViewFrameBuffer(view, target_fb);
    bgfx::setViewRect(view, 0, 0, width, height);
    bgfx::setViewScissor(view, 0, 0, 0, 0);
    bgfx::setViewClear(view, clear_flags, clear_rgba);
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
  }

  bool FullscreenPass::setupViewWithRoi(bgfx::ViewId view,
                                        bgfx::FrameBufferHandle target_fb,
                                        uint16_t width,
                                        uint16_t height,
                                        const Bounds* roi,
                                        uint16_t clear_if_full,
                                        uint32_t clear_rgba) noexcept {
    if (!applyVfxRoiScissor(view, roi, width, height)) {
      return false;
    }
    bgfx::setViewFrameBuffer(view, target_fb);
    bgfx::setViewRect(view, 0, 0, width, height);
    bgfx::setViewClear(view, roi != nullptr ? BGFX_CLEAR_NONE : clear_if_full, clear_rgba);
    bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
    return true;
  }

  // ---------------------------------------------------------------------------
  // Backdrop filter hook registration
  // ---------------------------------------------------------------------------

  namespace {

    struct VfxHookState {
      ScopedObserver<events::BackdropFilter> backdrop_observer{};
      DeviceResourceGuard device_guard{};
      Blur backdrop_blur{};
      ProgressiveBlur progressive_blur{};
      uint64_t device_gen{0u};
      uint16_t blur_w{0u};
      uint16_t blur_h{0u};
      bool registered{false};
      bool explicitly_unregistered{false};

      void onShutdown() noexcept {
        backdrop_blur.setTransientPool(nullptr);
        if (backdrop_blur.isInitialized()) {
          backdrop_blur.shutdown();
        }
        progressive_blur.setTransientPool(nullptr);
        if (progressive_blur.isInitialized()) {
          progressive_blur.shutdown();
        }
        device_gen = 0u;
        blur_w = 0u;
        blur_h = 0u;
      }
    };

    VfxHookState& hookState() noexcept {
      static VfxHookState state{};
      return state;
    }

    void onBackdropFilter(BackdropFilterRequest& req) noexcept {
      if (req.handled || !bgfx::isValid(req.source) || req.width == 0u || req.height == 0u ||
          req.shader_cache == nullptr || req.max_views == 0u || !DeviceResource::canAllocate()) {
        return;
      }

      const float req_radius = std::isfinite(req.params.p[0]) ? std::max(0.0f, req.params.p[0]) : 0.0f;
      const bool has_spatial = (req.params.user_data != nullptr && req.params.p[2] > 0.5f);
      const auto* spatial = has_spatial ? static_cast<const BackdropSpatialSpec*>(req.params.user_data) : nullptr;
      const bool is_spatial_progressive =
          has_spatial && spatial->enabled && !spatial->uniform_mode && spatial->stop_count > 0u;

      // Hard boundary: zero-radius requests belong to ordinary alpha/tint composition, not VFX blur.
      if (is_spatial_progressive) {
        const float stop_max = spatial->maxIntensity();
        const float effective_radius = std::isfinite(stop_max) ? std::max(req_radius, stop_max) : 0.0f;
        if (!std::isfinite(stop_max) || stop_max <= ProgressiveBlur::kMinEffectiveRadiusPx ||
            effective_radius <= ProgressiveBlur::kMinEffectiveRadiusPx) {
          return;
        }
      } else if (req_radius <= ProgressiveBlur::kMinEffectiveRadiusPx) {
        return;
      }

      VfxHookState& state = hookState();
      const uint64_t gen = DeviceResource::currentGeneration();
      if ((state.backdrop_blur.isInitialized() || state.progressive_blur.isInitialized()) &&
          !DeviceResource::isCurrent(state.device_gen)) {
        state.onShutdown();
      }

      if (is_spatial_progressive) {
        ProgressiveBlurOptions popts{};
        popts.type = BlurType::DualKawase;
        popts.quality = BlurQuality::Balanced;
        popts.format = BlurFormat::Rgba8;
        popts.precision = BlurPrecision::Full;
        popts.max_radius = std::max(req_radius, spatial->maxIntensity());
        popts.opaque_backdrop = req.opaque_dest;
        popts.config = *spatial;
        popts.config.enabled = true;
        popts.config.uniform_mode = false;

        state.progressive_blur.setTransientPool(req.target_pool);
        if (!state.progressive_blur.canReusePrepared(req.width, req.height, *req.shader_cache, popts, false)) {
          if (!state.progressive_blur.prepare(req.width, req.height, *req.shader_cache, popts, false)) {
            state.progressive_blur.setTransientPool(nullptr);
            return;
          }
        }
        state.device_gen = gen;
        state.blur_w = req.width;
        state.blur_h = req.height;

        state.progressive_blur.applyPreparedBackdrop(req, popts);
        state.progressive_blur.setTransientPool(nullptr);
        return;
      }

      BlurOptions opts{};
      opts.type = BlurType::DualKawase;
      opts.quality = BlurQuality::Balanced;
      opts.format = BlurFormat::Rgba8;
      opts.precision = BlurPrecision::Full;
      opts.radius = req_radius;
      opts.opaque_backdrop = req.opaque_dest;
      if (has_spatial) {
        opts.progressive = *spatial;
      }
      opts.progressive.uniform_mode = true;

      state.backdrop_blur.setTransientPool(req.target_pool);
      if (!state.backdrop_blur.canReusePrepared(req.width, req.height, *req.shader_cache, opts, false)) {
        if (!state.backdrop_blur.prepare(req.width, req.height, *req.shader_cache, opts, false)) {
          state.backdrop_blur.setTransientPool(nullptr);
          return;
        }
      }
      state.device_gen = gen;
      state.blur_w = req.width;
      state.blur_h = req.height;

      state.backdrop_blur.applyPreparedBackdrop(req, opts);
      state.backdrop_blur.setTransientPool(nullptr);
    }

  }  // namespace

  void registerVfxKit() noexcept {
    VfxHookState& state = hookState();
    state.explicitly_unregistered = false;
    if (!state.registered) {
      state.device_guard.attach<&VfxHookState::onShutdown>(&state);
      state.backdrop_observer.bind<&onBackdropFilter>();
      state.registered = true;
    }
  }

  void ensureVfxKitAutoRegistered() noexcept {
    VfxHookState& state = hookState();
    if (!state.registered && !state.explicitly_unregistered) {
      registerVfxKit();
    }
  }

  void unregisterVfxKit() noexcept {
    VfxHookState& state = hookState();
    state.backdrop_observer.detach();
    state.device_guard.detach();
    // The hook's Blur releases its own cache lease. Other VFX nodes can outlive this hook.
    state.onShutdown();
    state.registered = false;
    state.explicitly_unregistered = true;
  }

  bool isVfxKitRegistered() noexcept {
    return hookState().registered;
  }

  namespace {

    void dispatchBackdropStatic(BackdropFilterRequest& request) noexcept {
      onBackdropFilter(request);
    }

    void shutdownHookStatic() noexcept {
      hookState().onShutdown();
      VfxShaderCache::instance().shutdown(true);
    }

  }  // namespace

}  // namespace reflet::kit::vfx

namespace reflet::kit {

  void VfxKit::onEvent(events::BackdropFilter, BackdropFilterRequest& request) noexcept {
    vfx::dispatchBackdropStatic(request);
  }

  void VfxKit::onEvent(events::DeviceShutdown) noexcept {
    vfx::shutdownHookStatic();
  }

  bool VfxKit::onIntercept(events::BackdropFilter, BackdropFilterRequest& request) noexcept {
    const bool was_handled = request.handled;
    vfx::dispatchBackdropStatic(request);
    return !was_handled && request.handled;
  }

}  // namespace reflet::kit
