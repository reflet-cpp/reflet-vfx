#pragma once

#include <reflet_tests/internal/test_font_fixture.h>
#include <reflet_tests/internal/test_framework.h>

#include <reflet_graphics/canvas/canvas.h>
#include <reflet_graphics/compositing/layer.h>
#include <reflet_graphics/image/sprite_atlas.h>
#include <reflet_graphics/rendering/batching/retained_batch.h>
#include <reflet_graphics/rendering/graph/downsample.h>
#include <reflet_graphics/rendering/graph/render_node.h>
#include <reflet_graphics/rendering/resources/shader.h>
#include <reflet_graphics/rendering/resources/texture.h>
#include <reflet_graphics/typography/font/font.h>
#include <reflet_graphics/typography/msdf.h>
#include <reflet_tests/reflet_graphics/rendering/visual_reference_harness.h>
#if defined(REFLET_EMBED_DEFAULT_FONT) && REFLET_EMBED_DEFAULT_FONT
#include <reflet_resources.h>
#endif
#if __has_include(<reflet_images.h>)
#include <reflet_images.h>
#endif
#if __has_include(<reflet_kits/media/gif.h>)
#include <reflet_kits/media/gif.h>
#endif
#include <reflet_kits/vfx/bloom/bloom.h>
#include <reflet_kits/vfx/blur/blur.h>
#include <reflet_kits/vfx/materials/glass_material.h>
#include <reflet_kits/vfx/materials/morph_material.h>
#include <reflet_kits/vfx/sharpen/cas_sharpen.h>
#include <reflet_kits/vfx/temporal/frame_interpolator.h>
#include <reflet_kits/vfx/temporal/upsampler.h>
#include <reflet_kits/vfx/tone_mapping/auto_exposure.h>
#include <reflet_kits/vfx/tone_mapping/tone_mapper.h>
#include <reflet_kits/vfx/vfx_kit.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>
#include <reflet_ui/frame/frame.h>
#include <reflet_ui/frame/frame_cache.h>
#include <reflet_ui/frame/frame_compositor.h>

#include <bgfx/bgfx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace reflet::test {

  struct RgbaPixel {
    uint8_t r{0};
    uint8_t g{0};
    uint8_t b{0};
    uint8_t a{0};
  };

  class VisualRegressionTest : public ::testing::Test {
   protected:
    static void SetUpTestSuite() {
      bgfx::Init init;
#if defined(REFLET_EMBED_OPENGL) && REFLET_EMBED_OPENGL
      if (std::getenv("REFLET_TEST_OPENGL") != nullptr) {
        init.type = bgfx::RendererType::OpenGL;
      } else
#endif
#if defined(REFLET_EMBED_VULKAN) && REFLET_EMBED_VULKAN
        init.type = bgfx::RendererType::Vulkan;
#elif defined(REFLET_EMBED_OPENGL) && REFLET_EMBED_OPENGL
      init.type = bgfx::RendererType::OpenGL;
#else
      init.type = bgfx::RendererType::Count;
#endif
      init.resolution.width = 0;
      init.resolution.height = 0;
      init.resolution.reset = BGFX_RESET_NONE;

      s_bgfx_initialized = bgfx::init(init);
#if defined(REFLET_EMBED_OPENGL) && REFLET_EMBED_OPENGL
      if (!s_bgfx_initialized && init.type != bgfx::RendererType::OpenGL) {
        init.type = bgfx::RendererType::OpenGL;
        s_bgfx_initialized = bgfx::init(init);
      }
#endif
      if (!s_bgfx_initialized) {
        return;
      }

      const bgfx::Caps* caps = bgfx::getCaps();
      constexpr uint64_t kReadbackCaps = BGFX_CAPS_TEXTURE_BLIT | BGFX_CAPS_TEXTURE_READ_BACK;
      if (!caps || (caps->supported & kReadbackCaps) != kReadbackCaps) {
        bgfx::shutdown();
        s_bgfx_initialized = false;
        return;
      }

      s_shaders = new ShaderCache();
      if (!s_shaders->initialize() || !s_shaders->allValid()) {
        s_shaders->shutdown();
        delete s_shaders;
        s_shaders = nullptr;
        bgfx::shutdown();
        s_bgfx_initialized = false;
        return;
      }

      s_gpu_ready = true;
    }

    static void TearDownTestSuite() {
      if (s_bgfx_initialized) {
        // Raw bgfx teardown bypasses the Renderer device-shutdown event.
        reflet::kit::vfx::unregisterVfxKit();
        reflet::kit::vfx::VfxShaderCache::instance().shutdown(true);
      }
      if (s_shaders != nullptr) {
        s_shaders->shutdown();
        delete s_shaders;
        s_shaders = nullptr;
      }
      if (s_bgfx_initialized) {
        for (bgfx::ViewId v = 0; v < 241; ++v) {
          bgfx::resetView(v);
        }
        bgfx::frame();
        bgfx::shutdown();
        s_bgfx_initialized = false;
      }
      s_gpu_ready = false;
    }

    void SetUp() override {
      if (!s_gpu_ready) {
        GTEST_SKIP() << "Headless GPU renderer or texture readback unavailable";
      }
    }

    static std::vector<uint8_t> readbackTexture(bgfx::TextureHandle src,
                                                uint16_t width,
                                                uint16_t height,
                                                bgfx::ViewId read_view = 15) {
      std::vector<uint8_t> pixels(static_cast<std::size_t>(width) * height * 4u, 0u);
      Texture staging;
      if (!staging.create2D(width, height, false, 1, bgfx::TextureFormat::RGBA8,
                            BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK)) {
        return {};
      }

      bgfx::setViewFrameBuffer(read_view, BGFX_INVALID_HANDLE);
      bgfx::blit(read_view, staging.handle(), 0, 0, src);
      bgfx::frame();
      const uint32_t ready = bgfx::readTexture(staging.handle(), pixels.data());
      uint32_t frame = bgfx::frame();
      for (int i = 0; frame < ready && i < 16; ++i) {
        frame = bgfx::frame();
      }
      if (frame < ready) {
        return {};
      }
      const bgfx::Caps* caps = bgfx::getCaps();
      if (caps != nullptr && caps->originBottomLeft && height > 1u) {
        const std::size_t row_bytes = static_cast<std::size_t>(width) * 4u;
        std::vector<uint8_t> row_tmp(row_bytes);
        for (uint16_t y = 0; y < height / 2u; ++y) {
          uint8_t* top_row = pixels.data() + static_cast<std::size_t>(y) * row_bytes;
          uint8_t* bot_row = pixels.data() + static_cast<std::size_t>(height - 1u - y) * row_bytes;
          std::memcpy(row_tmp.data(), top_row, row_bytes);
          std::memcpy(top_row, bot_row, row_bytes);
          std::memcpy(bot_row, row_tmp.data(), row_bytes);
        }
      }
      return pixels;
    }

    static RgbaPixel samplePixel(const std::vector<uint8_t>& pixels, uint16_t width, uint16_t x, uint16_t y) {
      const std::size_t idx = (static_cast<std::size_t>(y) * width + x) * 4u;
      return RgbaPixel{pixels[idx + 0u], pixels[idx + 1u], pixels[idx + 2u], pixels[idx + 3u]};
    }

#if REFLET_HAS_BLIT
    static std::vector<uint8_t> renderBackdropTree(Canvas& canvas,
                                                   Layer& output,
                                                   reflet::FrameCompositor& compositor,
                                                   reflet::Frame& root,
                                                   bgfx::TextureHandle host_color = BGFX_INVALID_HANDLE,
                                                   bool sampleable_target = false) {
      canvas.beginFrame(0, output.width(), output.height(), output.framebuffer());
      if (bgfx::isValid(host_color)) {
        compositor.renderOverlay(canvas, root, host_color, sampleable_target);
      } else {
        compositor.renderTree(canvas, root);
      }
      canvas.endFrame();
      EXPECT_FALSE(canvas.hasViewIdOverflowed());
      EXPECT_EQ(compositor.compositor().targetPool()->activeCount(), 0u);
      const auto read_view = canvas.nextViewId();
      auto pixels = readbackTexture(output.texture(), output.width(), output.height(), read_view);
      for (bgfx::ViewId view = 0; view <= read_view; ++view) {
        bgfx::resetView(view);
      }
      return pixels;
    }
#endif

    static inline bool s_bgfx_initialized{false};
    static inline bool s_gpu_ready{false};
    static inline ShaderCache* s_shaders{nullptr};
  };

#if REFLET_HAS_BLIT
  struct ScopedVfxHook {
    ScopedVfxHook() {
      reflet::kit::vfx::registerVfxKit();
    }
    ~ScopedVfxHook() {
      reflet::kit::vfx::unregisterVfxKit();
    }
  };

  struct StripedBackground final : reflet::Frame {
    void draw(Canvas& canvas) override {
      canvas.color(Color(0, 0, 0, 255)).rect(bounds_);
      canvas.color(Color(255, 255, 255, 255));
      for (float x = 0.0f; x < bounds_.width; x += 16.0f) {
        canvas.rect(Bounds(x, 0.0f, 8.0f, bounds_.height));
      }
    }
  };

  struct BackdropPanel final : reflet::Frame {
    float intensity{12.0f};
    bool full_pyramid{false};
    bool full_copy{false};
    bool legacy{false};
    Bounds marker{};
    int views{0};
    std::size_t active_targets{0};

    void draw(Canvas& canvas) override {
      if (full_copy) {
        // Raw texture and view access require unrestricted reads and writes.
        static_cast<void>(canvas.backdropTexture());
        static_cast<void>(canvas.uiViewId());
      }
      if (full_pyramid) {
        canvas.setBackdropConsumerBounds({});
      }
      const auto before = canvas.nextViewId();
      if (legacy) {
        canvas.backdropSurface(bounds_, 0, intensity, Color(0, 0, 0, 0), Color(0, 0, 0, 0), 0, 0);
      } else {
        canvas.drawBackdropSurface(bounds_, {.intensity = intensity, .tint = Color(0, 0, 0, 0)});
      }
      views = canvas.nextViewId() - before;
      active_targets = canvas.targetPool() ? canvas.targetPool()->activeCount() : 0u;
      if (marker.width > 0.0f) {
        canvas.color(Color(255, 0, 0, 255)).rect(marker);
      }
    }
  };
#endif

}  // namespace reflet::test
