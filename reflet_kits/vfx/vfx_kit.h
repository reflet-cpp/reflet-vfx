#pragma once

/// @file vfx_kit.h
/// @brief Umbrella header and kit descriptor for Reflet VFX post-effects and frame graph helpers.

#include <reflet_base/base/kit.h>
#include <reflet_kits/vfx/bloom/bloom.h>
#include <reflet_kits/vfx/blur/blur.h>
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
    [[nodiscard]] static consteval KitInfo info() noexcept {
      return KitInfo{
          .name = "reflet.kit.vfx",
          .version = {1, 0, 0},
          .domain = "vfx",
      };
    }
  };

  static_assert(reflet::RefletKit<VfxKit>);

  namespace vfx {

    /// @brief Registers the VFX kit `events::BackdropFilter` handler with `reflet_graphics`.
    void registerVfxKit() noexcept;

    /// @brief Unregisters the VFX kit hook handler and releases cached effect resources.
    void unregisterVfxKit() noexcept;

    /// @brief Returns true when the VFX kit backdrop effect hook is currently registered.
    [[nodiscard]] bool isVfxKitRegistered() noexcept;

  }  // namespace vfx

}  // namespace reflet::kit
