#define REFLET_TEST_DEFINE_ALLOC_HOOKS
#include <reflet_tests/internal/mock_bgfx_backend.h>
#include <reflet_tests/internal/test_font_fixture.h>
#include <reflet_tests/internal/test_framework.h>

#include <reflet_graphics/canvas/canvas.h>
#include <reflet_graphics/compositing/layer.h>
#include <reflet_graphics/compositing/render_cache.h>
#include <reflet_graphics/rendering/base/renderer.h>
#include <reflet_graphics/rendering/resources/shader.h>
#include <reflet_graphics/typography/font/font.h>
#include <reflet_kits/vfx/blur/blur.h>

#include <reflet_resources.h>

#include <cstdio>

TEST(MockBackendRender, CompleteHeadlessPipeline) {
  ::testing::NiceMock<reflet::test::MockBgfxCallback> mock_cb;
  ::testing::NiceMock<reflet::test::TrackingBgfxAllocator> bgfx_alloc;

  // Never expect any fatal errors during normal execution
  EXPECT_CALL(mock_cb, onFatal(::testing::_, ::testing::_, ::testing::_, ::testing::_)).Times(0);

  // Initialize headless BGFX session using the Noop renderer backend
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.callback = &mock_cb;
  init.allocator = &bgfx_alloc;
  init.resolution.width = 1280;
  init.resolution.height = 720;
  init.resolution.reset = BGFX_RESET_NONE;

  const bool init_ok = bgfx::init(init);
  ASSERT_TRUE(init_ok);

  // 1. Precompiled ShaderCache initialization
  reflet::ShaderCache cache;
  ASSERT_TRUE(cache.initialize());
  EXPECT_TRUE(cache.allValid());
  EXPECT_TRUE(bgfx::isValid(cache.getProgram(reflet::ProgramId::kSdfShapes)));
  EXPECT_TRUE(bgfx::isValid(cache.getProgram(reflet::ProgramId::kTextAtlas)));
  EXPECT_TRUE(bgfx::isValid(cache.getProgram(reflet::ProgramId::kBlit)));
  EXPECT_TRUE(bgfx::isValid(cache.getProgram(reflet::ProgramId::kBlit)));

  // 2. FreeType FontAtlas with real GPU texture upload
  reflet::FontAtlas atlas;
  ASSERT_TRUE(reflet::test::initTestFont(atlas, true));
  EXPECT_TRUE(atlas.hasTexture());
  EXPECT_TRUE(bgfx::isValid(atlas.texture()));

  const reflet::Glyph* g = atlas.glyph(16.0f, 'A');
  ASSERT_TRUE(g != nullptr);
  EXPECT_TRUE(g->valid);

  // 3. Offscreen Framebuffer Layer and CachedLayer compositing
  reflet::Layer layer;
  ASSERT_TRUE(layer.initialize(1280, 720));
  EXPECT_TRUE(layer.isValid());
  EXPECT_TRUE(bgfx::isValid(layer.framebuffer()));
  ASSERT_TRUE(layer.resize(800, 600));
  EXPECT_EQ(layer.width(), 800u);
  EXPECT_EQ(layer.height(), 600u);

  reflet::CachedLayer cached;
  ASSERT_TRUE(cached.initialize(800, 600, cache));
  EXPECT_TRUE(cached.isValid());
  EXPECT_TRUE(cached.begin(1, 800, 600));
  cached.end(2, 800, 600);
  EXPECT_FALSE(cached.isDirty());

  // 4. Mobile-Optimized Dual Kawase Blur Post-Effect
  reflet::Blur blur(8.0f);
  ASSERT_TRUE(blur.initialize(1280, 720, cache));
  const bgfx::TextureHandle blurred = blur.process(10, layer.texture(), 800, 600);
  EXPECT_TRUE(bgfx::isValid(blurred));
  EXPECT_EQ(mock_cb.fatal_count.load(), 0u);

  // 5. Fluent Canvas full multi-frame render loop
  reflet::Canvas canvas;
  ASSERT_TRUE(canvas.initialize(1280, 720, &cache, &atlas));

  for (int frame = 0; frame < 3; ++frame) {
    canvas.beginFrame(0, 1280, 720);

    // Analytical SDF rounded rectangle with corner radii
    canvas.color(reflet::Color(255, 100, 50, 255)).roundedRect(reflet::Bounds(20.0f, 20.0f, 100.0f, 80.0f), 8.0f);

    // Angled line (capsule SDF)
    canvas.color(reflet::Color(0, 200, 100, 255)).line(10.0f, 10.0f, 200.0f, 150.0f, 2.0f);

    // Analytical circle
    canvas.color(reflet::Color(50, 150, 255, 255)).circle(reflet::Point(300.0f, 200.0f), 40.0f);

    // Scissor clipping and text rendering
    canvas.pushClip(reflet::Bounds(50.0f, 50.0f, 200.0f, 200.0f));
    reflet::Font font(&atlas, 16.0f);
    canvas.color(reflet::Color(255, 255, 255, 255))
        .text("Reflet Headless Text", font, reflet::Bounds(60.0f, 60.0f, 150.0f, 30.0f));
    canvas.popClip();

    // Dual Kawase backdrop blur
    canvas.applyBackdropEffect(reflet::Bounds(100.0f, 100.0f, 300.0f, 200.0f), reflet::PostEffectParams{12.0f});

    // Submit 10,000 rectangles in a single frame to verify auto-flush across draw batches
    for (int i = 0; i < 10000; ++i) {
      const float x = static_cast<float>(i % 100) * 12.0f;
      const float y = static_cast<float>(i / 100) * 7.0f;
      canvas.color(reflet::Color(static_cast<uint8_t>(i & 0xFF), 120, 220, 255))
          .roundedRect(reflet::Bounds(x, y, 10.0f, 5.0f), 1.0f);
    }

    canvas.endFrame();
    bgfx::frame();

    const bgfx::Stats* stats = bgfx::getStats();
    if (stats) {
      std::printf(
          "  [FRAME %d TELEMETRY] Textures: %u, FBOs: %u, Programs: %u, Shaders: %u, "
          "CurrentBytes: %zu, PeakBytes: %zu\n",
          frame, stats->numTextures, stats->numFrameBuffers, stats->numPrograms, stats->numShaders,
          bgfx_alloc.currentBytes(), bgfx_alloc.peakBytes());
    }
  }

  // 6. Clean shutdown of all subsystems
  canvas.shutdown();
  blur.shutdown();
  cached.shutdown();
  layer.shutdown();
  atlas.shutdown();
  cache.shutdown();

  bgfx::shutdown();

  // Validate zero BGFX fatal errors and zero memory leaks post-shutdown
  EXPECT_EQ(mock_cb.fatal_count.load(), 0u);
  EXPECT_EQ(bgfx_alloc.current_bytes, 0u);
  EXPECT_EQ(bgfx_alloc.currentBytes(), 0u);
}

TEST(MockBackendRender, MultiTierShaderProfilesAndBackendCapabilities) {
  // Verify that ONLY the enabled backend shader families and tiers are embedded
  // into the binary, and that disabled backends/tiers are stripped out.
  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_dx10"),
            static_cast<bool>(REFLET_EMBED_DIRECTX && REFLET_EMBED_TIER_BASELINE));
  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_dx"),
            static_cast<bool>(REFLET_EMBED_DIRECTX && (REFLET_EMBED_TIER_STANDARD || REFLET_EMBED_TIER_MODERN)));

  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_glsl130"),
            static_cast<bool>(REFLET_EMBED_OPENGL && REFLET_EMBED_TIER_BASELINE));
  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_glsl"),
            static_cast<bool>(REFLET_EMBED_OPENGL && REFLET_EMBED_TIER_STANDARD));
  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_glsl430"),
            static_cast<bool>(REFLET_EMBED_OPENGL && REFLET_EMBED_TIER_MODERN));

  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_essl"),
            static_cast<bool>(REFLET_EMBED_OPENGLES && REFLET_EMBED_TIER_BASELINE));
  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_essl310"),
            static_cast<bool>(REFLET_EMBED_OPENGLES && REFLET_EMBED_TIER_STANDARD));
  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_essl320"),
            static_cast<bool>(REFLET_EMBED_OPENGLES && REFLET_EMBED_TIER_MODERN));

  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_spv"),
            static_cast<bool>(REFLET_EMBED_VULKAN && REFLET_EMBED_TIER_BASELINE));
  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_spv11"),
            static_cast<bool>(REFLET_EMBED_VULKAN && REFLET_EMBED_TIER_STANDARD));
  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_spv12"),
            static_cast<bool>(REFLET_EMBED_VULKAN && REFLET_EMBED_TIER_MODERN));

  EXPECT_EQ(reflet::ShaderCache::hasTierBytecode("_mtl"), static_cast<bool>(REFLET_EMBED_METAL));

  reflet::Renderer renderer;
  reflet::RendererConfig cfg;
  cfg.width = 1280;
  cfg.height = 720;
  cfg.headless = true;
  cfg.msaa_samples = 4;
  cfg.low_latency_flip = true;
  cfg.srgb_backbuffer = true;
  cfg.hidpi = true;

  ASSERT_TRUE(renderer.initialize(cfg));
  EXPECT_EQ(renderer.activeBackend(), reflet::GpuBackend::Noop);
  EXPECT_NE(renderer.resetFlags() & BGFX_RESET_FLIP_AFTER_RENDER, 0u);
  EXPECT_NE(renderer.resetFlags() & BGFX_RESET_MSAA_X4, 0u);
  EXPECT_NE(renderer.resetFlags() & BGFX_RESET_SRGB_BACKBUFFER, 0u);
  EXPECT_NE(renderer.resetFlags() & BGFX_RESET_HIDPI, 0u);
  EXPECT_GT(renderer.capabilities().max_views, 0u);

  // Verify Baseline, Standard, and Modern ShaderTiers all initialize cleanly.
  // When built with a single compiled tier (REFLET_SINGLE_SHADER_TIER == 1),
  // ShaderCache collapses activeTier() to REFLET_COMPILED_SHADER_TIER at compile time.
  for (reflet::ShaderTier tier :
       {reflet::ShaderTier::Baseline, reflet::ShaderTier::Standard, reflet::ShaderTier::Modern}) {
    reflet::ShaderCache cache;
    ASSERT_TRUE(cache.initialize(tier));
    EXPECT_TRUE(cache.allValid());
#if defined(REFLET_SINGLE_SHADER_TIER) && REFLET_SINGLE_SHADER_TIER
    EXPECT_EQ(cache.activeTier(), static_cast<reflet::ShaderTier>(REFLET_COMPILED_SHADER_TIER));
#else
    EXPECT_EQ(cache.activeTier(), tier);
#endif
    EXPECT_NE(cache.activeSuffix()[0], '\0');
    cache.shutdown();
  }

  renderer.shutdown();
}

TEST(MockBackendRender, MockBackendDynamicDeviceLossAndRecovery) {
  // Real mock backend test simulating GPU context loss, hot device detachment,
  // viewport resizing, and full pipeline recovery using GoogleMock callbacks.
  ::testing::NiceMock<reflet::test::MockBgfxCallback> mock_cb;
  ::testing::NiceMock<reflet::test::TrackingBgfxAllocator> bgfx_alloc;

  EXPECT_CALL(mock_cb, onFatal(::testing::_, ::testing::_, ::testing::_, ::testing::_)).Times(0);

  reflet::Renderer renderer;
  reflet::RendererConfig cfg;
  cfg.width = 800;
  cfg.height = 600;
  cfg.headless = true;
  cfg.low_latency_flip = true;

  ASSERT_TRUE(renderer.initialize(cfg));
  EXPECT_TRUE(renderer.isInitialized());
  EXPECT_EQ(renderer.activeBackend(), reflet::GpuBackend::Noop);

  reflet::ShaderCache cache;
  ASSERT_TRUE(cache.initialize(reflet::ShaderTier::Standard));
  EXPECT_TRUE(cache.allValid());

  reflet::FontAtlas atlas;
  ASSERT_TRUE(reflet::test::initTestFont(atlas, true));

  reflet::Canvas canvas;
  ASSERT_TRUE(canvas.initialize(800, 600, &cache, &atlas));

  // Frame 1: Standard rendering
  canvas.beginFrame(0, 800, 600);
  canvas.color(reflet::Color(255, 0, 0)).rect(reflet::Bounds(10, 10, 100, 50));
  canvas.endFrame();
  bgfx::frame();

  // Simulate dynamic viewport resolution reset (e.g. window resize)
  renderer.resetResolution(1920, 1080);
  EXPECT_EQ(renderer.width(), 1920);
  EXPECT_EQ(renderer.height(), 1080);

  // Frame 2: Render after resolution reset
  canvas.beginFrame(0, 1920, 1080);
  canvas.color(reflet::Color(0, 255, 0)).roundedRect(reflet::Bounds(50, 50, 400, 200), 12.0f);
  canvas.endFrame();
  bgfx::frame();

  // Simulate simulated GPU device loss / detachment
  canvas.shutdown();
  cache.shutdown();
  atlas.shutdown();
  renderer.shutdown();

  EXPECT_FALSE(renderer.isInitialized());
  EXPECT_FALSE(cache.isInitialized());
  EXPECT_EQ(cache.validCount(), 0u);

  // Simulate recovery / re-attachment (new graphics device)
  cfg.width = 1280;
  cfg.height = 720;
  ASSERT_TRUE(renderer.initialize(cfg));
  EXPECT_TRUE(renderer.isInitialized());

  ASSERT_TRUE(cache.initialize(reflet::ShaderTier::Standard));
  EXPECT_TRUE(cache.allValid());

  ASSERT_TRUE(reflet::test::initTestFont(atlas, true));
  ASSERT_TRUE(canvas.initialize(1280, 720, &cache, &atlas));

  // Frame 3: Render on recovered device
  canvas.beginFrame(0, 1280, 720);
  canvas.color(reflet::Color(0, 120, 255)).circle(reflet::Point(200, 200), 50.0f);
  canvas.endFrame();
  bgfx::frame();

  canvas.shutdown();
  cache.shutdown();
  atlas.shutdown();
  renderer.shutdown();
}

TEST(MockBackendRender, PendingOverlayBoundsScopedGuardsAndBackdropView) {
  ::testing::NiceMock<reflet::test::MockBgfxCallback> mock_cb;
  EXPECT_CALL(mock_cb, onFatal(::testing::_, ::testing::_, ::testing::_, ::testing::_)).Times(0);

  reflet::Renderer renderer;
  reflet::RendererConfig cfg{};
  cfg.width = 640;
  cfg.height = 480;
  cfg.api = reflet::GpuBackend::Noop;
  cfg.headless = true;
  cfg.callback = &mock_cb;
  ASSERT_TRUE(renderer.initialize(cfg));

  reflet::ShaderCache cache;
  ASSERT_TRUE(cache.initialize());
  reflet::FontAtlas atlas;
  ASSERT_TRUE(reflet::test::initTestFont(atlas, true));
  reflet::Canvas canvas;
  ASSERT_TRUE(canvas.initialize(640, 480, &cache, &atlas));

  struct DuckBackdropEffect {
    uint8_t passes{1};
    bool called{false};
    uint16_t seen_src_w{0};
    uint16_t seen_src_h{0};

    [[nodiscard]] uint8_t effectPassCount() const noexcept {
      return passes;
    }
    bool applyToTarget(bgfx::ViewId,
                       bgfx::TextureHandle,
                       uint16_t,
                       uint16_t,
                       uint16_t src_w,
                       uint16_t src_h,
                       bgfx::FrameBufferHandle,
                       const reflet::Bounds*,
                       const reflet::PostEffectParams&,
                       const reflet::ShaderCache&) noexcept {
      called = true;
      seen_src_w = src_w;
      seen_src_h = src_h;
      return true;
    }
  };

  DuckBackdropEffect duck{};
  canvas.setBackdropEffectView(reflet::PostEffectView{duck}, 6.0f);

  reflet::RenderTarget offscreen;
  ASSERT_TRUE(offscreen.ensureValid(320, 240));
  EXPECT_TRUE(offscreen.ensureValid(320, 240));
  EXPECT_FALSE(offscreen.ensure(320, 240));  // already valid at identical descriptor
  EXPECT_TRUE(offscreen.ensure(320, 240, bgfx::TextureFormat::RGBA8,
                               BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_POINT));

  // Verify PendingOverlayBounds handles >16 non-overlapping items + sprite tracking with zero alloc.
  reflet::CanvasStorage::PendingOverlayBounds overlay{};
  {
    SCOPED_ZERO_ALLOC_GUARD();
    for (int i = 0; i < 20; ++i) {
      const float x = static_cast<float>(i % 5) * 100.0f;
      const float y = static_cast<float>(i / 5) * 80.0f;
      overlay.record(reflet::Bounds(x, y, 40.0f, 30.0f), i == 3);
    }
    EXPECT_TRUE(overlay.hasPendingSprites());
    EXPECT_TRUE(overlay.intersectsSprite(reflet::Bounds(310.0f, 5.0f, 20.0f, 20.0f)));
    EXPECT_FALSE(overlay.intersectsSprite(reflet::Bounds(10.0f, 10.0f, 20.0f, 20.0f)));
    overlay.reset();
    EXPECT_FALSE(overlay.hasPendingSprites());
  }

  // Verify RAII ScopedClip and ScopedRenderTarget restore state automatically.
  canvas.beginFrame(0, 640, 480);
  const std::size_t base_depth = canvas.clipDepth();
  {
    reflet::Canvas::ScopedClip clip(canvas, reflet::Bounds(10.0f, 10.0f, 200.0f, 150.0f));
    EXPECT_EQ(canvas.clipDepth(), base_depth + 1u);
    {
      reflet::Canvas::ScopedRenderTarget rt(canvas, 5, offscreen.handle(), 320, 240);
      EXPECT_TRUE(rt.active());
      canvas.color(reflet::Color(255, 255, 255, 255)).rect(reflet::Bounds(0.0f, 0.0f, 40.0f, 40.0f));
    }
    EXPECT_EQ(canvas.width(), 640u);
    EXPECT_EQ(canvas.height(), 480u);
  }
  EXPECT_EQ(canvas.clipDepth(), base_depth);
  canvas.applyBackdropEffect(reflet::Bounds(0.0f, 0.0f, 120.0f, 90.0f), reflet::PostEffectParams{4.0f});
  EXPECT_TRUE(duck.called);
  EXPECT_EQ(duck.seen_src_w, 640u);
  EXPECT_EQ(duck.seen_src_h, 480u);
  canvas.endFrame();

  bgfx::frame();
  offscreen.destroy();
  canvas.shutdown();
  atlas.shutdown();
  cache.shutdown();
  renderer.shutdown();
}
