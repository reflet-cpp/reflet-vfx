#pragma once

/// @file vfx_shader_cache.h
/// @brief Shared fallback-white texture cache, lease tracking, and view/format helpers for Reflet::Kit::Vfx.

#include <vfx_kit_shaders.h>

#include <reflet_base/base/build_config.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/vector/shapes.h>

#include <bgfx/bgfx.h>

#include <cstdint>

namespace reflet::kit::vfx {

  /// @brief Shared sampler flags for clamped fullscreen post-effect lookups.
  inline constexpr uint32_t kVfxSamplerFlags = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;

  /// @brief Shared render-target creation flags for VFX post-effect intermediates.
  inline constexpr uint64_t kVfxRtFlags = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;

  /// @brief Uniform array element budget for morph material buffers (matches `MorphMaterial::kMaxElements`).
  inline constexpr uint16_t kVfxMaxMorphElements = 8u;

  /// @brief Returns true when the active bgfx renderer is `Noop` (skipping shader pipeline creation/submit).
  [[nodiscard]] inline bool isNoopRenderer() noexcept {
    return bgfx::getRendererType() == bgfx::RendererType::Noop;
  }

  /// @brief Shared device-scoped cache owning the 1x1 white fallback texture for unused sampler slots.
  /// Shader programs, uniforms, and fullscreen quads are owned directly by each VFX effect via typed
  /// `gpu::RenderPipeline` / `gpu::ComputePipeline` instances.
  /// Automatically released via `DeviceResourceGuard` before `bgfx::shutdown()`.
  class VfxShaderCache {
   public:
    /// @brief Returns the process-wide device-scoped VFX cache singleton.
    [[nodiscard]] static VfxShaderCache& instance() noexcept;

    VfxShaderCache(const VfxShaderCache&) = delete;
    VfxShaderCache& operator=(const VfxShaderCache&) = delete;
    VfxShaderCache(VfxShaderCache&&) = delete;
    VfxShaderCache& operator=(VfxShaderCache&&) = delete;

    /// @brief Lazily creates and returns a 1x1 white RGBA8 fallback texture for unused sampler slots.
    [[nodiscard]] bgfx::TextureHandle ensureFallbackWhiteTexture() noexcept;

    /// @brief Increments the active node lease count for raw-bgfx lifetime tracking.
    void acquireLease() noexcept;

    /// @brief Decrements the active node lease count; releases cached GPU resources cleanly when it reaches zero.
    void releaseLease() noexcept;

    /// @brief Returns the device generation for which cached handles were allocated.
    [[nodiscard]] uint64_t deviceGeneration() const noexcept {
      return device_generation_;
    }

    /// @brief Releases the cached fallback texture.
    /// When `destroy_gpu` is false (or the stored device generation is no longer current), handles are
    /// simply cleared without calling `bgfx::destroy()`, preventing crashes after `bgfx::shutdown()`.
    void shutdown(bool destroy_gpu = true) noexcept;

    /// @brief Returns true if the process-wide cache singleton has already been destroyed during exit.
    [[nodiscard]] static bool isDestroyed() noexcept;

   private:
    VfxShaderCache() noexcept = default;
    ~VfxShaderCache() noexcept;

    void onDeviceShutdown() noexcept;
    void syncDeviceGeneration() noexcept;

    bgfx::TextureHandle fallback_white_ = BGFX_INVALID_HANDLE;
    DeviceResourceGuard device_guard_{};
    uint64_t device_generation_{0u};
    uint32_t lease_count_{0u};
    bool initialized_{false};
  };

  /// @brief Zero-allocation movable RAII lease keeping `VfxShaderCache` warm while VFX nodes exist,
  /// and destroying cached handles before raw `bgfx::shutdown()` when the last node shuts down.
  class VfxCacheLease {
   public:
    constexpr VfxCacheLease() noexcept = default;
    ~VfxCacheLease() noexcept {
      release();
    }
    VfxCacheLease(const VfxCacheLease&) = delete;
    VfxCacheLease& operator=(const VfxCacheLease&) = delete;
    VfxCacheLease(VfxCacheLease&& other) noexcept : active_(other.active_) {
      other.active_ = false;
    }
    VfxCacheLease& operator=(VfxCacheLease&& other) noexcept {
      if (this != &other) {
        release();
        active_ = other.active_;
        other.active_ = false;
      }
      return *this;
    }

    void acquire() noexcept {
      if (!active_ && !VfxShaderCache::isDestroyed()) {
        VfxShaderCache::instance().acquireLease();
        active_ = true;
      }
    }

    void release() noexcept {
      if (active_) {
        active_ = false;
        if (!VfxShaderCache::isDestroyed()) {
          VfxShaderCache::instance().releaseLease();
        }
      }
    }

    [[nodiscard]] bool isActive() const noexcept {
      return active_;
    }

   private:
    bool active_{false};
  };

  /// @brief Resolves a requested render target format with automatic fallback when unsupported.
  [[nodiscard]] bgfx::TextureFormat::Enum resolveVfxTargetFormat(
      bgfx::TextureFormat::Enum requested,
      uint64_t flags = kVfxRtFlags,
      bgfx::TextureFormat::Enum fallback = bgfx::TextureFormat::RGBA8) noexcept;

  /// @brief Computes clamped integer scissor bounds for `roi` within `width x height`.
  [[nodiscard]] bool computeVfxRoiScissor(const Bounds& roi,
                                          uint16_t width,
                                          uint16_t height,
                                          uint16_t& out_x,
                                          uint16_t& out_y,
                                          uint16_t& out_w,
                                          uint16_t& out_h) noexcept;

  /// @brief Applies `roi` as the view scissor (or clears the view scissor when `roi == nullptr`).
  /// Returns false when `roi` is empty/invalid and the caller should skip submission.
  [[nodiscard]] bool applyVfxRoiScissor(bgfx::ViewId view, const Bounds* roi, uint16_t width, uint16_t height) noexcept;

  /// @brief Minimal view-setup helper shared across decentralized VFX effect pipelines.
  struct FullscreenPass {
    /// @brief Configures view framebuffer, rect, clear, and sequential mode.
    static void setupView(bgfx::ViewId view,
                          bgfx::FrameBufferHandle target_fb,
                          uint16_t width,
                          uint16_t height,
                          uint16_t clear_flags = BGFX_CLEAR_COLOR,
                          uint32_t clear_rgba = 0x00000000u) noexcept;

    /// @brief Configures view scissor from `roi`, framebuffer, rect, clear, and sequential mode.
    /// Returns false if `roi` is non-null and invalid/empty.
    static bool setupViewWithRoi(bgfx::ViewId view,
                                 bgfx::FrameBufferHandle target_fb,
                                 uint16_t width,
                                 uint16_t height,
                                 const Bounds* roi,
                                 uint16_t clear_if_full = BGFX_CLEAR_COLOR,
                                 uint32_t clear_rgba = 0x00000000u) noexcept;
  };

}  // namespace reflet::kit::vfx
