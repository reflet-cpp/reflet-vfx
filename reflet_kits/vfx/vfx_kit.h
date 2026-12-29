#pragma once

/// @file vfx_kit.h
/// @brief Umbrella header and kit descriptor for Reflet VFX post-effects and frame graph helpers.

#include <reflet_base/base/engine_events.h>
#include <reflet_base/base/kit.h>
#include <reflet_graphics/rendering/base/graphics_events.h>
#include <reflet_kits/vfx/bloom/bloom.h>
#include <reflet_kits/vfx/blur/blur.h>
#include <reflet_kits/vfx/blur/progressive_blur.h>
#include <reflet_kits/vfx/materials/glass_material.h>
#include <reflet_kits/vfx/materials/morph_material.h>
#include <reflet_kits/vfx/sharpen/cas_sharpen.h>
#include <reflet_kits/vfx/temporal/frame_interpolator.h>
#include <reflet_kits/vfx/temporal/upsampler.h>
#include <reflet_kits/vfx/tone_mapping/auto_exposure.h>
#include <reflet_kits/vfx/tone_mapping/tone_mapper.h>

namespace reflet::kit {

  /// @brief Kit marker for Reflet's bloom, tone mapping, sharpening, glass, upsampling, and interpolation utilities.
  struct VfxKit {
    using Blur = reflet::Blur;
    using ProgressiveBlur = reflet::ProgressiveBlur;

    [[nodiscard]] static consteval KitInfo info() noexcept {
      return KitInfo{
          .name = "reflet.kit.vfx",
          .version = {1, 0, 0},
          .domain = "vfx",
      };
    }

    /// @brief Static `KitSet<Kits...>` adapter handling `events::BackdropFilter`.
    static void onEvent(events::BackdropFilter, BackdropFilterRequest& request) noexcept;

    /// @brief Static `KitSet<Kits...>` adapter handling `events::DeviceShutdown`.
    static void onEvent(events::DeviceShutdown) noexcept;

    /// @brief Static `KitSet<Kits...>` interceptor adapter returning true when VFX claims @p request.
    [[nodiscard]] static bool onIntercept(events::BackdropFilter, BackdropFilterRequest& request) noexcept;
  };

  static_assert(reflet::RefletKit<VfxKit>);
  static_assert(reflet::KitHandlesEvent<VfxKit, reflet::events::BackdropFilter, reflet::BackdropFilterRequest&>);
  static_assert(reflet::KitHandlesEvent<VfxKit, reflet::events::DeviceShutdown>);
  static_assert(reflet::KitInterceptsEvent<VfxKit, reflet::events::BackdropFilter, reflet::BackdropFilterRequest&>);

  namespace vfx {

    /// @brief Registers the VFX kit `events::BackdropFilter` handler with `reflet_graphics`.
    void registerVfxKit() noexcept;

    /// @brief Lazily auto-registers the VFX kit hook on first `Blur` / `ProgressiveBlur` use.
    /// Does not override an explicit `unregisterVfxKit()` call.
    void ensureVfxKitAutoRegistered() noexcept;

    /// @brief Unregisters the VFX kit hook handler and releases cached effect resources.
    void unregisterVfxKit() noexcept;

    /// @brief Returns true when the VFX kit backdrop effect hook is currently registered.
    [[nodiscard]] bool isVfxKitRegistered() noexcept;

  }  // namespace vfx

}  // namespace reflet::kit
