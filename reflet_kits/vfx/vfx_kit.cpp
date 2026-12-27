#include <reflet_kits/vfx/vfx_kit.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <reflet_graphics/rendering/base/graphics_events.h>
#include <reflet_graphics/compositing/surface_filter.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/base/renderer.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace reflet::kit::vfx {

  // ---------------------------------------------------------------------------
  // VfxShaderCache
  // ---------------------------------------------------------------------------

  namespace {

    bool& vfxCacheDestroyedFlag() noexcept {
      static bool destroyed = false;
      return destroyed;
    }

  }  // namespace

  VfxShaderCache::VfxShaderCache() noexcept {
    programs_.fill(BGFX_INVALID_HANDLE);
    compute_programs_.fill(BGFX_INVALID_HANDLE);
    uniforms_.fill(BGFX_INVALID_HANDLE);
  }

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
      programs_.fill(BGFX_INVALID_HANDLE);
      compute_programs_.fill(BGFX_INVALID_HANDLE);
      uniforms_.fill(BGFX_INVALID_HANDLE);
      quad_vb_ = BGFX_INVALID_HANDLE;
      quad_ib_ = BGFX_INVALID_HANDLE;
      fallback_white_ = BGFX_INVALID_HANDLE;
      device_generation_ = cur;
      initialized_ = true;
      device_guard_.attach<&VfxShaderCache::onDeviceShutdown>(this);
    }
  }

  bgfx::ProgramHandle VfxShaderCache::createProgramFromEmbedded(std::size_t idx,
                                                                const EmbeddedFile& vs_file,
                                                                const EmbeddedFile& fs_file) noexcept {
    if (idx >= kProgramCount || !DeviceResource::canAllocate() || vfxCacheDestroyedFlag()) {
      return BGFX_INVALID_HANDLE;
    }
    syncDeviceGeneration();
    if (bgfx::isValid(programs_[idx])) {
      return programs_[idx];
    }
    if (vs_file.data == nullptr || vs_file.size <= 0 || fs_file.data == nullptr || fs_file.size <= 0) {
      return BGFX_INVALID_HANDLE;
    }
    const bgfx::ShaderHandle vsh = bgfx::createShader(bgfx::makeRef(vs_file.data, static_cast<uint32_t>(vs_file.size)));
    const bgfx::ShaderHandle fsh = bgfx::createShader(bgfx::makeRef(fs_file.data, static_cast<uint32_t>(fs_file.size)));
    if (!bgfx::isValid(vsh) || !bgfx::isValid(fsh)) {
      if (bgfx::isValid(vsh)) {
        bgfx::destroy(vsh);
      }
      if (bgfx::isValid(fsh)) {
        bgfx::destroy(fsh);
      }
      return BGFX_INVALID_HANDLE;
    }
    programs_[idx] = bgfx::createProgram(vsh, fsh, true);
    return programs_[idx];
  }

  bgfx::ProgramHandle VfxShaderCache::createComputeProgramFromEmbedded(std::size_t idx,
                                                                       const EmbeddedFile& cs_file) noexcept {
    if (idx >= kComputeProgramCount || !DeviceResource::canAllocate() || vfxCacheDestroyedFlag()) {
      return BGFX_INVALID_HANDLE;
    }
    syncDeviceGeneration();
    if (bgfx::isValid(compute_programs_[idx])) {
      return compute_programs_[idx];
    }
    if (cs_file.data == nullptr || cs_file.size <= 0) {
      return BGFX_INVALID_HANDLE;
    }
    const bgfx::ShaderHandle cs = bgfx::createShader(bgfx::makeRef(cs_file.data, static_cast<uint32_t>(cs_file.size)));
    if (!bgfx::isValid(cs)) {
      return BGFX_INVALID_HANDLE;
    }
    compute_programs_[idx] = bgfx::createProgram(cs, true);
    return compute_programs_[idx];
  }

  bgfx::ProgramHandle VfxShaderCache::ensureProgram(VfxProgramId id) noexcept {
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= kProgramCount || !DeviceResource::canAllocate() || vfxCacheDestroyedFlag()) {
      return BGFX_INVALID_HANDLE;
    }
    syncDeviceGeneration();
    if (bgfx::isValid(programs_[idx])) {
      return programs_[idx];
    }
#if REFLET_ENABLE_DYNAMIC_SHADER_LOOKUP
    const std::string_view fs_name = vfxFragmentShaderName(id);
    if (fs_name.empty()) {
      return BGFX_INVALID_HANDLE;
    }
    auto findEmbedded = [](std::string_view base, std::string_view suffix) noexcept -> EmbeddedFile {
      char key[96]{};
      if (suffix.empty() || base.size() + suffix.size() >= sizeof(key)) {
        return {};
      }
      std::size_t pos = 0;
      for (const char ch : base) {
        key[pos++] = ch;
      }
      for (const char ch : suffix) {
        key[pos++] = ch;
      }
      key[pos] = '\0';
      return reflet::kit::vfx_shaders::getFileByName(std::string_view(key, pos));
    };
    EmbeddedFile vs_file{};
    EmbeddedFile fs_file{};
    for (const std::string_view suffix : backendShaderSuffixes()) {
      char suf[24]{};
      if (suffix.empty() || suffix.size() >= sizeof(suf)) {
        continue;
      }
      for (std::size_t i = 0; i < suffix.size(); ++i) {
        suf[i] = suffix[i];
      }
      const EmbeddedFile v = detail::vfxSharedQuadVs(suf);
      const EmbeddedFile f = findEmbedded(fs_name, suffix);
      if (v.data != nullptr && v.size > 0 && f.data != nullptr && f.size > 0) {
        vs_file = v;
        fs_file = f;
        break;
      }
    }
    return createProgramFromEmbedded(idx, vs_file, fs_file);
#else
    return BGFX_INVALID_HANDLE;
#endif
  }

  bgfx::ProgramHandle VfxShaderCache::ensureComputeProgram(VfxComputeProgramId id) noexcept {
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= kComputeProgramCount || !DeviceResource::canAllocate() || vfxCacheDestroyedFlag()) {
      return BGFX_INVALID_HANDLE;
    }
    syncDeviceGeneration();
    if (bgfx::isValid(compute_programs_[idx])) {
      return compute_programs_[idx];
    }
#if REFLET_ENABLE_DYNAMIC_SHADER_LOOKUP
    const std::string_view cs_name = vfxComputeShaderName(id);
    if (cs_name.empty()) {
      return BGFX_INVALID_HANDLE;
    }
    const auto suffixes = backendShaderSuffixes();
    EmbeddedFile cs_file{};
    for (const std::string_view suffix : suffixes) {
      char key[96]{};
      if (cs_name.size() + suffix.size() >= sizeof(key)) {
        continue;
      }
      std::size_t pos = 0;
      for (const char ch : cs_name) {
        key[pos++] = ch;
      }
      for (const char ch : suffix) {
        key[pos++] = ch;
      }
      key[pos] = '\0';
      const EmbeddedFile f = reflet::kit::vfx_shaders::getFileByName(std::string_view(key, pos));
      if (f.data != nullptr && f.size > 0) {
        cs_file = f;
        break;
      }
    }
    return createComputeProgramFromEmbedded(idx, cs_file);
#else
    return BGFX_INVALID_HANDLE;
#endif
  }

  bgfx::UniformHandle VfxShaderCache::ensureUniform(VfxUniformId id) noexcept {
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= kUniformCount || !DeviceResource::canAllocate() || vfxCacheDestroyedFlag()) {
      return BGFX_INVALID_HANDLE;
    }
    syncDeviceGeneration();
    if (!bgfx::isValid(uniforms_[idx])) {
      const VfxUniformDesc desc = vfxUniformDesc(id);
      if (desc.name == nullptr || desc.count == 0u) {
        return BGFX_INVALID_HANDLE;
      }
      uniforms_[idx] = bgfx::createUniform(desc.name, desc.type, desc.count);
    }
    return uniforms_[idx];
  }

  bool VfxShaderCache::ensureQuad() noexcept {
    if (!DeviceResource::canAllocate() || vfxCacheDestroyedFlag()) {
      return false;
    }
    const bgfx::Caps* caps = bgfx::getCaps();
    if (caps == nullptr) {
      return false;
    }
    syncDeviceGeneration();
    if (!bgfx::isValid(quad_vb_) || !bgfx::isValid(quad_ib_) || origin_bottom_left_ != caps->originBottomLeft) {
      if (bgfx::isValid(quad_vb_)) {
        bgfx::destroy(quad_vb_);
        quad_vb_ = BGFX_INVALID_HANDLE;
      }
      if (bgfx::isValid(quad_ib_)) {
        bgfx::destroy(quad_ib_);
        quad_ib_ = BGFX_INVALID_HANDLE;
      }
      const auto& vertices =
          caps->originBottomLeft ? FullscreenQuad::kVerticesBottomLeft : FullscreenQuad::kVerticesTopLeft;
      quad_vb_ =
          bgfx::createVertexBuffer(bgfx::makeRef(vertices.data(), sizeof(vertices)), FullscreenQuad::posTexLayout());
      quad_ib_ =
          bgfx::createIndexBuffer(bgfx::makeRef(FullscreenQuad::kIndices.data(), sizeof(FullscreenQuad::kIndices)));
      if (!bgfx::isValid(quad_vb_) || !bgfx::isValid(quad_ib_)) {
        if (bgfx::isValid(quad_vb_)) {
          bgfx::destroy(quad_vb_);
          quad_vb_ = BGFX_INVALID_HANDLE;
        }
        if (bgfx::isValid(quad_ib_)) {
          bgfx::destroy(quad_ib_);
          quad_ib_ = BGFX_INVALID_HANDLE;
        }
        return false;
      }
      origin_bottom_left_ = caps->originBottomLeft;
    }
    return true;
  }

  bool VfxShaderCache::bindQuad() noexcept {
    if (!ensureQuad()) {
      return false;
    }
    bgfx::setVertexBuffer(0, quad_vb_);
    bgfx::setIndexBuffer(quad_ib_);
    return true;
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
    if (can_destroy) {
      if (bgfx::isValid(fallback_white_)) {
        bgfx::destroy(fallback_white_);
      }
      if (bgfx::isValid(quad_vb_)) {
        bgfx::destroy(quad_vb_);
      }
      if (bgfx::isValid(quad_ib_)) {
        bgfx::destroy(quad_ib_);
      }
      for (bgfx::UniformHandle& u : uniforms_) {
        if (bgfx::isValid(u)) {
          bgfx::destroy(u);
        }
      }
      for (bgfx::ProgramHandle& p : programs_) {
        if (bgfx::isValid(p)) {
          bgfx::destroy(p);
        }
      }
      for (bgfx::ProgramHandle& cp : compute_programs_) {
        if (bgfx::isValid(cp)) {
          bgfx::destroy(cp);
        }
      }
    }
    fallback_white_ = BGFX_INVALID_HANDLE;
    quad_vb_ = BGFX_INVALID_HANDLE;
    quad_ib_ = BGFX_INVALID_HANDLE;
    uniforms_.fill(BGFX_INVALID_HANDLE);
    programs_.fill(BGFX_INVALID_HANDLE);
    compute_programs_.fill(BGFX_INVALID_HANDLE);
    device_generation_ = 0u;
    origin_bottom_left_ = false;
    initialized_ = false;
  }

  // ---------------------------------------------------------------------------
  // Shared VFX geometry / format / FullscreenPass helpers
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

  void FullscreenPass::setVec4(VfxUniformId id, float x, float y, float z, float w) noexcept {
    const bgfx::UniformHandle u = VfxShaderCache::instance().ensureUniform(id);
    if (bgfx::isValid(u)) {
      const float vec[4] = {x, y, z, w};
      bgfx::setUniform(u, vec, 1u);
    }
  }

  void FullscreenPass::setVec4Array(VfxUniformId id, const void* data, uint16_t count) noexcept {
    const bgfx::UniformHandle u = VfxShaderCache::instance().ensureUniform(id);
    if (bgfx::isValid(u) && data != nullptr && count > 0u) {
      bgfx::setUniform(u, data, count);
    }
  }

  void FullscreenPass::setTexture(uint8_t stage,
                                  VfxUniformId sampler_id,
                                  bgfx::TextureHandle tex,
                                  uint32_t flags) noexcept {
    const bgfx::UniformHandle s = VfxShaderCache::instance().ensureUniform(sampler_id);
    if (bgfx::isValid(s) && bgfx::isValid(tex)) {
      bgfx::setTexture(stage, s, tex, flags);
    }
  }

  bool FullscreenPass::submit(bgfx::ViewId view, VfxProgramId program_id, uint64_t state) noexcept {
    const bgfx::ProgramHandle prog = VfxShaderCache::instance().ensureProgram(program_id);
    return submitProgram(view, prog, state);
  }

  bool FullscreenPass::submitProgram(bgfx::ViewId view, bgfx::ProgramHandle program, uint64_t state) noexcept {
    if (!bgfx::isValid(program)) {
      return false;
    }
    if (!VfxShaderCache::instance().bindQuad()) {
      return false;
    }
    bgfx::setState(state);
    bgfx::submit(view, program);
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
      uint64_t device_gen{0u};
      uint16_t blur_w{0u};
      uint16_t blur_h{0u};
      bool registered{false};

      void onShutdown() noexcept {
        backdrop_blur.setTransientPool(nullptr);
        if (backdrop_blur.isInitialized()) {
          backdrop_blur.shutdown();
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

      if (req.max_views == 0u || !bgfx::isValid(req.source) || req.width == 0u || req.height == 0u ||
          req.shader_cache == nullptr) {
        return;
      }

      VfxHookState& state = hookState();
      const uint64_t gen = DeviceResource::currentGeneration();
      if (state.backdrop_blur.isInitialized() && !DeviceResource::isCurrent(state.device_gen)) {
        state.onShutdown();
      }

      const uint16_t eff_src_w = (req.source_width > 0u) ? req.source_width : req.width;
      const uint16_t eff_src_h = (req.source_height > 0u) ? req.source_height : req.height;

      BlurOptions opts{};
      opts.type = BlurType::DualKawase;
      opts.quality = BlurQuality::Balanced;
      opts.format = BlurFormat::Rgba8;
      opts.precision = BlurPrecision::Full;
      opts.radius = std::max(0.0f, req.params.p[0]);
      opts.opaque_backdrop = true;
      if (req.params.user_data != nullptr && req.params.p[2] > 0.5f) {
        opts.progressive = *static_cast<const BlurProgressiveConfig*>(req.params.user_data);
      }

      state.backdrop_blur.setTransientPool(req.target_pool);
      if (!state.backdrop_blur.prepare(req.width, req.height, *req.shader_cache, opts, false)) {
        state.backdrop_blur.setTransientPool(nullptr);
        return;
      }
      state.device_gen = gen;
      state.blur_w = req.width;
      state.blur_h = req.height;

      const bool cache_hit =
          state.backdrop_blur.willHitPyramidCache(req.source, eff_src_w, eff_src_h, req.params, req.roi);
      const uint8_t required_views = cache_hit ? uint8_t{1u} : state.backdrop_blur.effectPassCount();
      if (req.max_views < required_views) {
        state.backdrop_blur.setTransientPool(nullptr);
        return;
      }

      const bool ok =
          state.backdrop_blur.applyToTarget(req.view_id, req.source, req.width, req.height, eff_src_w, eff_src_h,
                                            req.target_fb, req.roi, req.params, *req.shader_cache);
      state.backdrop_blur.setTransientPool(nullptr);
      if (ok) {
        const uint8_t consumed = state.backdrop_blur.lastViewsConsumed();
        if (consumed > 0u) {
          req.views_consumed = consumed;
          req.handled = true;
        }
      }
    }

  }  // namespace

  void registerVfxKit() noexcept {
    VfxHookState& state = hookState();
    if (!state.registered) {
      state.device_guard.attach<&VfxHookState::onShutdown>(&state);
      state.backdrop_observer.bind<&onBackdropFilter>();
      state.registered = true;
    }
  }

  void unregisterVfxKit() noexcept {
    VfxHookState& state = hookState();
    state.backdrop_observer.detach();
    state.device_guard.detach();
    state.onShutdown();
    if (!VfxShaderCache::isDestroyed()) {
      VfxShaderCache::instance().shutdown(Renderer::isDeviceActive());
    }
    state.registered = false;
  }

  bool isVfxKitRegistered() noexcept {
    return hookState().registered;
  }

}  // namespace reflet::kit::vfx
