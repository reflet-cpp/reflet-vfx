#pragma once

#include <gtest/gtest.h>

#include <bgfx/bgfx.h>

#include <reflet_graphics/canvas/canvas.h>
#include <reflet_graphics/compositing/compact_roi.h>
#include <reflet_graphics/compositing/surface_filter.h>
#include <reflet_graphics/rendering/base/graphics_events.h>
#include <reflet_graphics/rendering/resources/shader.h>
#include <reflet_graphics/rendering/resources/texture.h>
#include <reflet_kits/vfx/vfx_kit.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace reflet::kit::vfx::test {

  // Compile-time kit verification and Blur constexpr helpers.
  static_assert(reflet::RefletKit<VfxKit>);
  static_assert(Blur::resolvePrecision(BlurPrecision::Half) == BlurPrecision::Half);
  static_assert(Blur::resolvePrecision(BlurPrecision::Full) == BlurPrecision::Full);
  static_assert(Blur::constantPassCount<2>() == 2u);
  static_assert(Blur::defaultUpdateInterval() >= 1u);

  constexpr BlurProgressiveConfig kConstProg = BlurProgressiveConfig::verticalGradient(0.0f, 16.0f);
  static_assert(kConstProg.enabled);
  static_assert(kConstProg.stop_count == 2u);
  static_assert(kConstProg.maxIntensity() == 16.0f);
  static_assert(kConstProg.sampleIntensity(0.0f) == 0.0f);
  static_assert(kConstProg.sampleIntensity(1.0f) == 16.0f);

  class VfxGpuFixture : public ::testing::Test {
   protected:
    void SetUp() override {
      unregisterVfxKit();
      bgfx::Init init;
      init.type = bgfx::RendererType::Noop;
      init.resolution.width = 128;
      init.resolution.height = 128;
      init.resolution.reset = BGFX_RESET_NONE;
      bgfx_initialized_ = bgfx::init(init);
      if (bgfx_initialized_) {
        shaders_ready_ = shaders_.initialize();
        if (shaders_ready_) {
          source_ready_ = source_.create2D(64, 64);
        }
      }
    }

    void TearDown() override {
      unregisterVfxKit();
      source_.destroy();
      if (shaders_ready_) {
        shaders_.shutdown();
        shaders_ready_ = false;
      }
      if (bgfx_initialized_) {
        VfxShaderCache::instance().shutdown(true);
        bgfx::shutdown();
        bgfx_initialized_ = false;
      }
    }

    ShaderCache shaders_{};
    Texture source_{};
    bool bgfx_initialized_{false};
    bool shaders_ready_{false};
    bool source_ready_{false};
  };

  class VfxVulkanFixture : public ::testing::Test {
   protected:
    void SetUp() override {
      unregisterVfxKit();
#if defined(REFLET_EMBED_VULKAN) && REFLET_EMBED_VULKAN
      bgfx::Init init;
      init.type = bgfx::RendererType::Vulkan;
      init.resolution.width = 0;
      init.resolution.height = 0;
      init.resolution.reset = BGFX_RESET_NONE;
      if (!bgfx::init(init)) {
        GTEST_SKIP() << "Vulkan renderer init failed";
      }
      bgfx_initialized_ = true;
      if (bgfx::getRendererType() != bgfx::RendererType::Vulkan) {
        GTEST_SKIP() << "Vulkan renderer not active";
      }
      shaders_ready_ = shaders_.initialize();
      if (!shaders_ready_) {
        GTEST_SKIP() << "ShaderCache init failed on Vulkan";
      }
#else
      GTEST_SKIP() << "Vulkan shader embedding disabled";
#endif
    }

    void TearDown() override {
      unregisterVfxKit();
      if (shaders_ready_) {
        shaders_.shutdown();
        shaders_ready_ = false;
      }
      if (bgfx_initialized_) {
        VfxShaderCache::instance().shutdown(true);
        bgfx::shutdown();
        bgfx_initialized_ = false;
      }
    }

    [[nodiscard]] static Texture createPatternTexture(uint16_t w, uint16_t h) noexcept {
      std::vector<uint8_t> rgba(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u, 255u);
      for (uint16_t y = 0u; y < h; ++y) {
        for (uint16_t x = 0u; x < w; ++x) {
          const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4u;
          const bool checker = ((x / 8u) + (y / 8u)) % 2u == 0u;
          uint8_t r = static_cast<uint8_t>((static_cast<uint32_t>(x) * 255u) / std::max<uint16_t>(1u, w - 1u));
          uint8_t g = static_cast<uint8_t>((static_cast<uint32_t>(y) * 255u) / std::max<uint16_t>(1u, h - 1u));
          uint8_t b = checker ? 210u : 45u;
          // Crisp 1 px crosshairs and center impulse to expose filtering or phase artifacts.
          if (x == w / 2u || y == h / 2u) {
            r = 255u;
            g = 240u;
            b = 20u;
          }
          if (x == w / 2u && y == h / 2u) {
            r = 255u;
            g = 255u;
            b = 255u;
          }
          rgba[idx + 0u] = r;
          rgba[idx + 1u] = g;
          rgba[idx + 2u] = b;
          rgba[idx + 3u] = 255u;
        }
      }
      Texture tex;
      const bgfx::Memory* mem = bgfx::copy(rgba.data(), static_cast<uint32_t>(rgba.size()));
      static_cast<void>(
          tex.create2D(w, h, false, 1u, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, mem));
      return tex;
    }

    [[nodiscard]] static std::vector<uint8_t> readTexture(bgfx::TextureHandle tex, uint16_t w, uint16_t h) {
      Texture staging;
      EXPECT_TRUE(staging.create2D(w, h, false, 1u, bgfx::TextureFormat::RGBA8,
                                   BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK));
      bgfx::blit(240, staging.handle(), 0, 0, tex);
      bgfx::frame();
      std::vector<uint8_t> pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u, 0u);
      const uint32_t ready = bgfx::readTexture(staging.handle(), pixels.data());
      for (int i = 0; i < 16; ++i) {
        if (bgfx::frame() >= ready) {
          break;
        }
      }
      staging.destroy();
      return pixels;
    }

    [[nodiscard]] static int maxChannelDiff(const std::vector<uint8_t>& a,
                                            const std::vector<uint8_t>& b,
                                            uint16_t w,
                                            uint16_t h,
                                            int x0,
                                            int y0,
                                            int x1,
                                            int y1) noexcept {
      int max_diff = 0;
      const int cx0 = std::clamp(x0, 0, static_cast<int>(w));
      const int cy0 = std::clamp(y0, 0, static_cast<int>(h));
      const int cx1 = std::clamp(x1, cx0, static_cast<int>(w));
      const int cy1 = std::clamp(y1, cy0, static_cast<int>(h));
      for (int y = cy0; y < cy1; ++y) {
        for (int x = cx0; x < cx1; ++x) {
          const std::size_t base = (static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)) * 4u;
          for (std::size_t c = 0u; c < 4u; ++c) {
            const int diff = std::abs(static_cast<int>(a[base + c]) - static_cast<int>(b[base + c]));
            max_diff = std::max(max_diff, diff);
          }
        }
      }
      return max_diff;
    }

    ShaderCache shaders_{};
    bool bgfx_initialized_{false};
    bool shaders_ready_{false};
  };

}  // namespace reflet::kit::vfx::test
