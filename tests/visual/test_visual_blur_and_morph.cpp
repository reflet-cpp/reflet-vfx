#include "visual_test_common.h"

namespace reflet::test {

  using reflet::BlendMode;
  using reflet::Blur;
  using reflet::BlurOptions;
  using reflet::BlurType;
  using reflet::Bounds;
  using reflet::Canvas;
  using reflet::Color;
  using reflet::Font;
  using reflet::FontAtlas;
  using reflet::FontBackend;
  using reflet::FontConfig;
  using reflet::Layer;
  using reflet::ShaderCache;
  using reflet::Texture;

  TEST_F(VisualRegressionTest, MorphMaterialBackdropFusionAndStencilPixels) {
    constexpr uint16_t kSize = 128;
    constexpr reflet::MorphViewport kViewport{kSize, kSize};
    Texture color, stencil, backdrop;
    ASSERT_TRUE(color.create2D(kSize, kSize, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT));
    ASSERT_TRUE(stencil.create2D(kSize, kSize, false, 1, bgfx::TextureFormat::D24S8, BGFX_TEXTURE_RT));
    constexpr std::array<uint8_t, 4> kBlue{20, 40, 240, 255};
    ASSERT_TRUE(backdrop.create2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0, bgfx::copy(kBlue.data(), 4)));
    const std::array attachments{color.handle(), stencil.handle()};
    const auto fb = bgfx::createFrameBuffer(2, attachments.data(), false);
    ASSERT_TRUE(bgfx::isValid(fb));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kSize, kSize, s_shaders));
    reflet::MorphMaterial material;
    ASSERT_TRUE(material.prepare());
    constexpr std::array<reflet::MorphElement, 2> kRows{{
        {{16, 24, 96, 38}, 19, Color(220, 40, 40, 128)},
        {{16, 66, 96, 38}, 19, Color(220, 40, 40, 128)},
    }};
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_STENCIL, 0x000000ffu, 1, 0);
    canvas.beginFrame(0, kSize, kSize, fb);
    EXPECT_FALSE(material.draw(canvas, kRows, kViewport, {}, color.handle()));
    EXPECT_FALSE(material.draw(canvas, kRows, kViewport, {}, stencil.handle()));
    canvas.beginMask(false).color(Color(255, 255, 255)).rect({0, 0, 80, 128}).beginMaskedContent();
    EXPECT_TRUE(material.draw(canvas, kRows, kViewport, {.smoothness_px = 24, .blur_sigma_px = 3}, backdrop.handle()));
    canvas.endMask();
    canvas.color(Color(0, 255, 0)).rect({25, 37, 14, 14});
    canvas.endFrame();
    bgfx::frame();
    const auto pixels = readbackTexture(color.handle(), kSize, kSize);
    ASSERT_EQ(pixels.size(), kSize * kSize * 4u);
    const auto body = samplePixel(pixels, kSize, 50, 42);
    EXPECT_NEAR(body.r, 120, 3);
    EXPECT_NEAR(body.b, 140, 3);
    EXPECT_GT(samplePixel(pixels, kSize, 54, 64).b, 110);
    EXPECT_EQ(samplePixel(pixels, kSize, 94, 42).b, 0);
    EXPECT_EQ(samplePixel(pixels, kSize, 31, 44).g, 255);

    canvas.beginFrame(0, kSize, kSize, fb);
    EXPECT_TRUE(material.draw(canvas, kRows, kViewport, {.smoothness_px = 0}));
    canvas.endFrame();
    bgfx::frame();
    const auto flat = readbackTexture(color.handle(), kSize, kSize);
    ASSERT_EQ(flat.size(), kSize * kSize * 4u);
    EXPECT_NEAR(samplePixel(flat, kSize, 50, 42).r, 110, 3);
    EXPECT_EQ(samplePixel(flat, kSize, 54, 64).r, 0);
    material.shutdown();
    canvas.shutdown();
    bgfx::destroy(fb);
  }

  TEST_F(VisualRegressionTest, DualKawaseBlurSpreadsPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    Layer layer;
    ASSERT_TRUE(layer.initialize(kWidth, kHeight));
    Layer dst;
    ASSERT_TRUE(dst.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    Blur blur(12.0f);
    ASSERT_TRUE(
        blur.prepare(kWidth, kHeight, *s_shaders, BlurOptions{.type = BlurType::DualKawase, .radius = 12.0f}, false));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer.framebuffer());
    canvas.color(Color(255, 255, 255, 255)).rect(Bounds(88.0f, 40.0f, 80.0f, 48.0f));
    canvas.endFrame();

    static_cast<void>(blur.process(1, layer.texture(), kWidth, kHeight, dst.framebuffer()));
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(dst.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    // Center of blurred rect remains bright.
    const RgbaPixel center = samplePixel(pixels, kWidth, 128, 64);
    EXPECT_GT(center.r, 180);
    EXPECT_GT(center.a, 180);

    // Pixels just outside the original rect [88, 168) x [40, 88) receive spread alpha/color.
    const RgbaPixel left_halo = samplePixel(pixels, kWidth, 82, 64);
    const RgbaPixel right_halo = samplePixel(pixels, kWidth, 173, 64);
    EXPECT_GT(left_halo.r, 5);
    EXPECT_GT(left_halo.a, 5);
    EXPECT_GT(right_halo.r, 5);
    EXPECT_GT(right_halo.a, 5);

    // Far corner remains near zero.
    const RgbaPixel far_corner = samplePixel(pixels, kWidth, 2, 2);
    EXPECT_LT(far_corner.a, 10);

    blur.shutdown();
    canvas.shutdown();
    dst.shutdown();
    layer.shutdown();
  }

  TEST_F(VisualRegressionTest, BlurModesFrostedGaussianBoxPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    const std::array<BlurType, 3> modes{
        BlurType::Frosted,
        BlurType::Gaussian,
        BlurType::Box,
    };

    for (const BlurType mode : modes) {
      SCOPED_TRACE(static_cast<int>(mode));
      Layer layer;
      ASSERT_TRUE(layer.initialize(kWidth, kHeight));
      Layer dst;
      ASSERT_TRUE(dst.initialize(kWidth, kHeight));

      Canvas canvas;
      ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

      Blur blur(10.0f);
      ASSERT_TRUE(blur.prepare(kWidth, kHeight, *s_shaders, BlurOptions{.type = mode, .radius = 10.0f}, false));

      bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
      canvas.beginFrame(0, kWidth, kHeight, layer.framebuffer());
      canvas.color(Color(255, 255, 255, 255)).rect(Bounds(88.0f, 40.0f, 80.0f, 48.0f));
      canvas.endFrame();

      static_cast<void>(blur.process(1, layer.texture(), kWidth, kHeight, dst.framebuffer()));
      bgfx::frame();

      const std::vector<uint8_t> pixels = readbackTexture(dst.texture(), kWidth, kHeight);
      ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

      const RgbaPixel center = samplePixel(pixels, kWidth, 128, 64);
      EXPECT_GT(center.r, 150);

      // Check the adjacent halo for every kernel. Box and Gaussian kernels
      // have different support at the same tap spacing.
      const RgbaPixel left_halo = samplePixel(pixels, kWidth, 87, 64);
      const RgbaPixel right_halo = samplePixel(pixels, kWidth, 168, 64);
      EXPECT_GT(left_halo.a, 5);
      EXPECT_GT(right_halo.a, 5);

      blur.shutdown();
      canvas.shutdown();
      dst.shutdown();
      layer.shutdown();
    }
  }

#if REFLET_HAS_BLIT

  TEST_F(VisualRegressionTest, BlurPlanChangingBackgroundReusesPlanB01B02) {
    namespace tv = reflet::test_visual;
    constexpr uint16_t kW = 128;
    constexpr uint16_t kH = 128;
    const Bounds panel(16.0f, 16.0f, 96.0f, 96.0f);

    std::array<Layer, 3> bg_layers;
    constexpr std::array<uint32_t, 3> kClearHex{{0xdc2828ffu, 0x28c83cffu, 0x2850e6ffu}};  // red, green, blue
    for (std::size_t i = 0u; i < bg_layers.size(); ++i) {
      ASSERT_TRUE(bg_layers[i].initialize(kW, kH));
      bgfx::setViewFrameBuffer(static_cast<bgfx::ViewId>(i), bg_layers[i].framebuffer());
      bgfx::setViewRect(static_cast<bgfx::ViewId>(i), 0, 0, kW, kH);
      bgfx::setViewClear(static_cast<bgfx::ViewId>(i), BGFX_CLEAR_COLOR, kClearHex[i], 1.0f, 0);
      bgfx::touch(static_cast<bgfx::ViewId>(i));
    }
    bgfx::frame();

    Layer out_layer;
    Layer ref_layer;
    Layer ref_snap;
    ASSERT_TRUE(out_layer.initialize(kW, kH));
    ASSERT_TRUE(ref_layer.initialize(kW, kH));
    ASSERT_TRUE(ref_snap.initialize(kW, kH));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));

    // Local observer mirroring VfxKit::onBackdropFilter so we inspect Blur plan/sort counters directly.
    struct HookCtx {
      reflet::Blur blur{};
      bool handled_any{false};
      void onFilter(reflet::BackdropFilterRequest& req) noexcept {
        if (req.handled || !bgfx::isValid(req.source) || req.width == 0u || req.height == 0u ||
            req.shader_cache == nullptr || req.max_views == 0u) {
          return;
        }
        BlurOptions opts{};
        opts.type = BlurType::DualKawase;
        opts.quality = reflet::BlurQuality::Balanced;
        opts.format = reflet::BlurFormat::Rgba8;
        opts.precision = reflet::BlurPrecision::Full;
        opts.radius = std::max(0.0f, req.params.p[0]);
        opts.opaque_backdrop = true;
        if (req.params.user_data != nullptr && req.params.p[2] > 0.5f) {
          opts.progressive = *static_cast<const reflet::BlurProgressiveConfig*>(req.params.user_data);
        }
        blur.setTransientPool(req.target_pool);
        if (!blur.canReusePrepared(req.width, req.height, *req.shader_cache, opts, false)) {
          if (!blur.prepare(req.width, req.height, *req.shader_cache, opts, false)) {
            blur.setTransientPool(nullptr);
            return;
          }
        }
        blur.applyPreparedBackdrop(req, opts);
        blur.setTransientPool(nullptr);
        handled_any = handled_any || req.handled;
      }
    } hook_ctx;

    reflet::ScopedObserver<reflet::events::BackdropFilter> observer;
    observer.bind<&HookCtx::onFilter>(&hook_ctx);

    const reflet::BackdropSpatialSpec prog = reflet::BackdropSpatialSpec::bottomChrome(14.0f, 0.25f);
    for (std::size_t frame = 0u; frame < 5u; ++frame) {
      const std::size_t idx = frame % bg_layers.size();
      hook_ctx.handled_any = false;
      bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
      canvas.beginFrame(0, kW, kH, out_layer.framebuffer());
      bgfx::touch(0);  // Execute view 0 clear before progressive backdrop blends over out_layer.
      canvas.bindLiveBackdrop(bg_layers[idx].texture(), kW, kH, Bounds(0.0f, 0.0f, kW, kH));
      canvas.drawBackdropSurface(panel, {.intensity = 14.0f, .tint = Color(0, 0, 0, 0), .spatial = &prog});
      canvas.unbindLiveBackdrop();
      canvas.endFrame();
      EXPECT_TRUE(hook_ctx.handled_any);
      const auto cand_view = canvas.nextViewId();
      const auto cand_px = readbackTexture(out_layer.texture(), kW, kH, cand_view);
      for (bgfx::ViewId rv = 0; rv <= cand_view; ++rv) {
        bgfx::resetView(rv);
      }

      // T01 independent sequential reference using a fresh Blur and full-scene snapshot.
      bgfx::setViewFrameBuffer(0, ref_layer.framebuffer());
      bgfx::setViewRect(0, 0, 0, kW, kH);
      bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
      bgfx::touch(0);
      ASSERT_TRUE(tv::captureFullSnapshot(1, ref_snap.texture(), bg_layers[idx].texture(), kW, kH));
      Blur ref_blur;
      BlurOptions ref_opts{};
      ref_opts.type = BlurType::DualKawase;
      ref_opts.quality = reflet::BlurQuality::Balanced;
      ref_opts.format = reflet::BlurFormat::Rgba8;
      ref_opts.precision = reflet::BlurPrecision::Full;
      ref_opts.radius = 14.0f;
      ref_opts.opaque_backdrop = true;
      ref_opts.progressive = prog;
      ref_opts.progressive.frame_seq = frame + 1u;
      ASSERT_TRUE(ref_blur.prepare(kW, kH, *s_shaders, ref_opts, false));
      ASSERT_TRUE(ref_blur.applyPreparedToTarget(2, ref_snap.texture(), kW, kH, ref_layer.framebuffer(), &panel));
      const bgfx::ViewId ref_read_view =
          static_cast<bgfx::ViewId>(2u + std::max<uint8_t>(1u, ref_blur.lastViewsConsumed()));
      const auto ref_px = readbackTexture(ref_layer.texture(), kW, kH, ref_read_view);
      for (bgfx::ViewId rv = 0; rv <= ref_read_view; ++rv) {
        bgfx::resetView(rv);
      }
      ref_blur.shutdown();

      ASSERT_EQ(cand_px.size(), static_cast<std::size_t>(kW) * kH * 4u);
      ASSERT_EQ(ref_px.size(), cand_px.size());

      // Bottom interior must reflect the current frame's dominant color (no stale background reuse).
      const RgbaPixel sample = samplePixel(cand_px, kW, 64, 96);
      if (idx == 0u) {
        EXPECT_GT(static_cast<int>(sample.r), static_cast<int>(sample.g) + 60);
        EXPECT_GT(static_cast<int>(sample.r), static_cast<int>(sample.b) + 60);
      } else if (idx == 1u) {
        EXPECT_GT(static_cast<int>(sample.g), static_cast<int>(sample.r) + 60);
        EXPECT_GT(static_cast<int>(sample.g), static_cast<int>(sample.b) + 60);
      } else {
        EXPECT_GT(static_cast<int>(sample.b), static_cast<int>(sample.r) + 60);
        EXPECT_GT(static_cast<int>(sample.b), static_cast<int>(sample.g) + 20);
      }

      const std::string id = "B01B02_frame" + std::to_string(frame);
      const auto diff = tv::compareAndSaveOnMismatch(id, ref_px, cand_px, kW, kH,
                                                     tv::ToleranceRule::shiftedRoi(), {}, "vulkan");
      EXPECT_TRUE(diff.passed) << id << ": " << diff.failure_summary;

      if (frame == 0u) {
        hook_ctx.blur.resetPlanStats();
      } else {
        EXPECT_EQ(hook_ctx.blur.planCompileCount(), 0u) << "frame=" << frame;
        EXPECT_EQ(hook_ctx.blur.stopSortCount(), 0u) << "frame=" << frame;
        EXPECT_GE(hook_ctx.blur.planCacheHits(), static_cast<uint64_t>(frame));
      }
    }

    hook_ctx.blur.shutdown();
    canvas.shutdown();
    ref_snap.shutdown();
    ref_layer.shutdown();
    out_layer.shutdown();
    for (auto& l : bg_layers) {
      l.shutdown();
    }
  }

  TEST_F(VisualRegressionTest, BlurPlanAntiThrashAndFloatSweepB03) {
    namespace tv = reflet::test_visual;
    constexpr uint16_t kW = 96;
    constexpr uint16_t kH = 96;

    Layer src_layer;
    ASSERT_TRUE(src_layer.initialize(kW, kH));
    Layer out_layer;
    ASSERT_TRUE(out_layer.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));
    canvas.beginFrame(0, kW, kH, src_layer.framebuffer());
    canvas.color(Color(0, 0, 0, 255)).rect(Bounds(0.0f, 0.0f, kW, kH));
    canvas.color(Color(255, 255, 255, 255));
    for (int x = 0; x < kW; x += 8) {
      canvas.rect(Bounds(static_cast<float>(x), 0.0f, 4.0f, kH));
    }
    canvas.endFrame();
    bgfx::frame();
    bgfx::resetView(0);

    auto runFresh = [&](float radius, uint64_t seq) {
      Blur fresh;
      BlurOptions opts{};
      opts.type = BlurType::DualKawase;
      opts.radius = radius;
      opts.progressive.uniform_mode = true;
      opts.progressive.frame_seq = seq;
      EXPECT_TRUE(fresh.prepare(kW, kH, *s_shaders, opts, false));
      const bgfx::TextureHandle tex = fresh.process(0, src_layer.texture(), kW, kH, out_layer.framebuffer());
      EXPECT_TRUE(bgfx::isValid(tex));
      EXPECT_GT(fresh.lastViewsConsumed(), 0u);
      const bgfx::ViewId read_view = std::max<bgfx::ViewId>(1u, fresh.lastViewsConsumed());
      auto px = readbackTexture(out_layer.texture(), kW, kH, read_view);
      for (bgfx::ViewId rv = 0; rv <= read_view; ++rv) {
        bgfx::resetView(rv);
      }
      fresh.shutdown();
      return px;
    };

    Blur blur;
    uint64_t seq = 1u;
    auto runCached = [&](float radius) {
      BlurOptions opts{};
      opts.type = BlurType::DualKawase;
      opts.radius = radius;
      opts.progressive.uniform_mode = true;
      opts.progressive.frame_seq = ++seq;
      EXPECT_TRUE(blur.prepare(kW, kH, *s_shaders, opts, false));
      const bgfx::TextureHandle tex = blur.process(0, src_layer.texture(), kW, kH, out_layer.framebuffer());
      EXPECT_TRUE(bgfx::isValid(tex));
      EXPECT_GT(blur.lastViewsConsumed(), 0u);
      const bgfx::ViewId read_view = std::max<bgfx::ViewId>(1u, blur.lastViewsConsumed());
      auto px = readbackTexture(out_layer.texture(), kW, kH, read_view);
      for (bgfx::ViewId rv = 0; rv <= read_view; ++rv) {
        bgfx::resetView(rv);
      }
      return px;
    };

    // Warm up and verify A-B-A / A-B-C patterns do not thrash structural plan cache.
    ASSERT_TRUE(blur.prepare(kW, kH, *s_shaders, BlurOptions{.radius = 8.0f}, false));
    blur.resetPlanStats();
    for (const float r : std::array<float, 6>{8.0f, 18.0f, 8.0f, 18.0f, 64.0f, 8.0f}) {
      const auto px = runCached(r);
      ASSERT_EQ(px.size(), static_cast<std::size_t>(kW) * kH * 4u);
    }
    EXPECT_LE(blur.planCompileCount(), 3u);
    EXPECT_GE(blur.planCacheHits(), 3u);

    // Smooth float radius sweep must compile at most 3 structural Kawase plans while preserving exact float output.
    const uint64_t compiles_before_sweep = blur.planCompileCount();
    std::vector<uint8_t> cached_12_0;
    std::vector<uint8_t> cached_12_1;
    const std::array<float, 10> sweep{6.0f, 9.5f, 12.0f, 12.1f, 15.0f, 20.5f, 26.0f, 32.25f, 38.0f, 44.0f};
    for (const float r : sweep) {
      auto px = runCached(r);
      ASSERT_EQ(px.size(), static_cast<std::size_t>(kW) * kH * 4u);
      if (r == 12.0f) {
        cached_12_0 = std::move(px);
      } else if (r == 12.1f) {
        cached_12_1 = std::move(px);
      }
    }
    EXPECT_LE(blur.planCompileCount() - compiles_before_sweep, 3u);

    const char* renderer_tag = (bgfx::getRendererType() == bgfx::RendererType::OpenGL) ? "opengl" : "vulkan";
    const auto fresh_12_0 = runFresh(12.0f, 9001u);
    const auto fresh_12_1 = runFresh(12.1f, 9002u);
    const auto diff_12_0 = tv::compareAndSaveOnMismatch("B03_radius_12_0", fresh_12_0, cached_12_0, kW, kH,
                                                        tv::ToleranceRule::exactZero(), {}, renderer_tag);
    const auto diff_12_1 = tv::compareAndSaveOnMismatch("B03_radius_12_1", fresh_12_1, cached_12_1, kW, kH,
                                                        tv::ToleranceRule::exactZero(), {}, renderer_tag);
    EXPECT_TRUE(diff_12_0.passed) << diff_12_0.failure_summary;
    EXPECT_TRUE(diff_12_1.passed) << diff_12_1.failure_summary;

    blur.shutdown();
    canvas.shutdown();
    out_layer.shutdown();
    src_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, BlurStylingReusesPyramidB07) {
    namespace tv = reflet::test_visual;
    constexpr uint16_t kW = 128;
    constexpr uint16_t kH = 128;
    const Bounds roi(0.0f, 0.0f, kW, kH);

    Layer src_layer;
    ASSERT_TRUE(src_layer.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));
    canvas.beginFrame(0, kW, kH, src_layer.framebuffer());
    canvas.color(Color(16, 24, 40, 255)).rect(Bounds(0.0f, 0.0f, kW, kH));
    for (int x = 0; x < kW; x += 16) {
      canvas.color(Color(240, 90, 40, 255)).rect(Bounds(static_cast<float>(x), 0.0f, 8.0f, kH));
    }
    canvas.endFrame();
    bgfx::frame();
    bgfx::resetView(0);

    Layer cand_layer;
    Layer ref_layer;
    ASSERT_TRUE(cand_layer.initialize(kW, kH));
    ASSERT_TRUE(ref_layer.initialize(kW, kH));

    Blur blur;
    BlurOptions opts{};
    opts.type = BlurType::DualKawase;
    opts.radius = 12.0f;
    opts.progressive = reflet::BackdropSpatialSpec::bottomChrome(12.0f, 0.25f);
    opts.progressive.frame_seq = 1u;
    opts.progressive.pyramid_roi = roi;
    // Warm up with texture_output=false matching applyPreparedToTarget() below so the
    // structural BlurPlan key stays identical across the composite-only styling edit.
    ASSERT_TRUE(blur.prepare(kW, kH, *s_shaders, opts, false));
    bgfx::setViewFrameBuffer(0, cand_layer.framebuffer());
    bgfx::setViewRect(0, 0, 0, kW, kH);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    bgfx::touch(0);
    ASSERT_TRUE(blur.applyPreparedToTarget(1, src_layer.texture(), kW, kH, cand_layer.framebuffer(), &roi));
    bgfx::frame();
    for (bgfx::ViewId rv = 0; rv <= std::max<bgfx::ViewId>(1u, static_cast<bgfx::ViewId>(1u + blur.lastViewsConsumed()));
         ++rv) {
      bgfx::resetView(rv);
    }

    // Mutate only composite-only styling (vibrancy, brightness, dither, corner radii).
    const uint64_t rev_before = blur.filterRevision();
    blur.resetPlanStats();
    opts.progressive.vibrancy = 1.35f;
    opts.progressive.brightness = 1.12f;
    opts.progressive.dither = 0.0f;
    opts.progressive.corner_radii_px = reflet::CornerRadii(12.0f);
    blur.setProgressive(opts.progressive);
    EXPECT_GT(blur.filterRevision(), rev_before);

    bgfx::setViewFrameBuffer(0, cand_layer.framebuffer());
    bgfx::setViewRect(0, 0, 0, kW, kH);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    bgfx::touch(0);
    ASSERT_TRUE(blur.applyPreparedToTarget(1, src_layer.texture(), kW, kH, cand_layer.framebuffer(), &roi));
    const bgfx::ViewId cand_read = static_cast<bgfx::ViewId>(1u + std::max<uint8_t>(1u, blur.lastViewsConsumed()));
    const auto cand_px = readbackTexture(cand_layer.texture(), kW, kH, cand_read);
    for (bgfx::ViewId rv = 0; rv <= cand_read; ++rv) {
      bgfx::resetView(rv);
    }
    EXPECT_EQ(blur.blurPassCount(), 0u);
    EXPECT_EQ(blur.planCompileCount(), 0u);

    // Compare against a fresh uncached Blur with identical styling.
    Blur fresh;
    opts.progressive.frame_seq = 2u;
    ASSERT_TRUE(fresh.prepare(kW, kH, *s_shaders, opts, false));
    bgfx::setViewFrameBuffer(0, ref_layer.framebuffer());
    bgfx::setViewRect(0, 0, 0, kW, kH);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    bgfx::touch(0);
    ASSERT_TRUE(fresh.applyPreparedToTarget(1, src_layer.texture(), kW, kH, ref_layer.framebuffer(), &roi));
    const bgfx::ViewId ref_read = static_cast<bgfx::ViewId>(1u + std::max<uint8_t>(1u, fresh.lastViewsConsumed()));
    const auto ref_px = readbackTexture(ref_layer.texture(), kW, kH, ref_read);
    for (bgfx::ViewId rv = 0; rv <= ref_read; ++rv) {
      bgfx::resetView(rv);
    }
    const auto diff = tv::compareAndSaveOnMismatch("B07_StylingReusesPyramid", ref_px, cand_px, kW, kH,
                                                   tv::ToleranceRule::shiftedRoi(), {}, "vulkan");
    EXPECT_TRUE(diff.passed) << diff.failure_summary;

    fresh.shutdown();
    blur.shutdown();
    ref_layer.shutdown();
    cand_layer.shutdown();
    canvas.shutdown();
    src_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, CachedSurfaceSharedPostEffectCleanHitB08) {
    namespace tv = reflet::test_visual;
    constexpr uint16_t kW = 160;
    constexpr uint16_t kH = 96;

    class CountingBlurFilter final : public reflet::SurfaceFilter {
     public:
      CountingBlurFilter() noexcept {
        blur_.setRadius(6.0f);
      }
      void setRadius(float r) noexcept {
        blur_.setRadius(r);
      }
      [[nodiscard]] uint64_t filterRevision() const noexcept override {
        return blur_.filterRevision();
      }
      [[nodiscard]] uint8_t effectPassCount() const noexcept override {
        return blur_.effectPassCount();
      }
      bgfx::TextureHandle applyEffect(bgfx::ViewId& next_view,
                                      bgfx::TextureHandle src,
                                      uint16_t w,
                                      uint16_t h,
                                      const ShaderCache& cache) noexcept override {
        ++apply_calls;
        return blur_.applyEffect(next_view, src, w, h, cache);
      }
      void shutdown() noexcept {
        blur_.shutdown();
      }
      int apply_calls{0};

     private:
      Blur blur_{};
    };

    struct SolidCard final : reflet::Frame {
      Color fill{};
      int draws{0};
      void draw(Canvas& c) override {
        ++draws;
        c.noBorder().noShadow().color(fill).rect(bounds_);
      }
    };

    Layer out_layer;
    ASSERT_TRUE(out_layer.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));

    CountingBlurFilter shared_filter;
    SolidCard card_red;
    SolidCard card_blue;
    card_red.fill = Color(230, 30, 30, 255);
    card_blue.fill = Color(30, 60, 240, 255);
    card_red.bounds(8.0f, 16.0f, 64.0f, 64.0f)
        .renderMode(reflet::FrameRenderMode::CachedSurface)
        .postEffect(&shared_filter);
    card_blue.bounds(88.0f, 16.0f, 64.0f, 64.0f)
        .renderMode(reflet::FrameRenderMode::CachedSurface)
        .postEffect(&shared_filter);

    auto renderOnce = [&]() {
      bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
      canvas.beginFrame(0, kW, kH, out_layer.framebuffer());
      bgfx::touch(0);
      card_red.renderNode(canvas);
      card_blue.renderNode(canvas);
      canvas.endFrame();
      const bgfx::ViewId rv = canvas.nextViewId();
      auto px = readbackTexture(out_layer.texture(), kW, kH, rv);
      for (bgfx::ViewId v = 0; v <= rv; ++v) {
        bgfx::resetView(v);
      }
      return px;
    };

    // Frame 1 (cold): both cards paint & filter into their own durable post_effect_layer.
    const auto f1 = renderOnce();
    ASSERT_EQ(f1.size(), static_cast<std::size_t>(kW) * kH * 4u);
    EXPECT_EQ(shared_filter.apply_calls, 2);
    EXPECT_EQ(card_red.draws, 1);
    EXPECT_EQ(card_blue.draws, 1);
    EXPECT_GT(samplePixel(f1, kW, 40, 48).r, 180u);
    EXPECT_LT(samplePixel(f1, kW, 40, 48).b, 60u);
    EXPECT_GT(samplePixel(f1, kW, 120, 48).b, 180u);
    EXPECT_LT(samplePixel(f1, kW, 120, 48).r, 60u);

    // Frame 2 (clean hit): 0 repaints, 0 filter passes, exact bit-for-bit match.
    const auto f2 = renderOnce();
    EXPECT_EQ(shared_filter.apply_calls, 2);
    EXPECT_EQ(card_red.draws, 1);
    EXPECT_EQ(card_blue.draws, 1);
    const auto diff_clean = tv::compareAndSaveOnMismatch("B08_CleanHit", f1, f2, kW, kH,
                                                         tv::ToleranceRule::exactZero(), {}, "vulkan");
    EXPECT_TRUE(diff_clean.passed) << diff_clean.failure_summary;

    // Frame 3: dirty only card_red -> only card_red repaints & filters; card_blue stays cached.
    card_red.fill = Color(40, 220, 80, 255);
    card_red.redraw();
    const auto f3 = renderOnce();
    EXPECT_EQ(shared_filter.apply_calls, 3);
    EXPECT_EQ(card_red.draws, 2);
    EXPECT_EQ(card_blue.draws, 1);
    EXPECT_GT(samplePixel(f3, kW, 40, 48).g, 160u);
    EXPECT_GT(samplePixel(f3, kW, 120, 48).b, 180u);

    // Frame 4: bump shared filter revision -> both re-run filter (0 content repaints).
    shared_filter.setRadius(12.0f);
    static_cast<void>(renderOnce());
    EXPECT_EQ(shared_filter.apply_calls, 5);
    EXPECT_EQ(card_red.draws, 2);
    EXPECT_EQ(card_blue.draws, 1);

    shared_filter.shutdown();
    canvas.shutdown();
    out_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, BackdropStaticSiblingsIsolatedParityU01) {
    namespace tv = reflet::test_visual;
    constexpr uint16_t kW = 192;
    constexpr uint16_t kH = 128;

    struct BgAndCard final : reflet::Frame {
      Color fill{};
      int draws{0};
      void draw(Canvas& c) override {
        ++draws;
        c.noBorder().noShadow().color(fill).rect(bounds_);
      }
    };
    struct HeaderGlass final : reflet::Frame {
      int draws{0};
      void draw(Canvas& c) override {
        ++draws;
        c.drawBackdropSurface(bounds_, {.intensity = 8.0f, .tint = Color(255, 255, 255, 24)});
      }
    };

    Layer cand_layer;
    Layer ref_layer;
    ASSERT_TRUE(cand_layer.initialize(kW, kH));
    ASSERT_TRUE(ref_layer.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));
    ScopedVfxHook hook;

    reflet::Frame cand_root;
    reflet::Frame ref_root;
    cand_root.bounds(0.0f, 0.0f, kW, kH).autoRenderMode(true).autoIsolateChildren(true);
    ref_root.bounds(0.0f, 0.0f, kW, kH).renderMode(reflet::FrameRenderMode::Immediate);

    std::array<BgAndCard, 4> cand_cards;
    std::array<BgAndCard, 4> ref_cards;
    constexpr std::array<Color, 4> kCardColors{{
        Color(200, 40, 40, 255),
        Color(40, 180, 60, 255),
        Color(40, 80, 220, 255),
        Color(220, 180, 40, 255),
    }};
    for (std::size_t i = 0u; i < 4u; ++i) {
      const Bounds b(8.0f + static_cast<float>(i) * 44.0f, 44.0f, 36.0f, 64.0f);
      cand_cards[i].fill = kCardColors[i];
      cand_cards[i].bounds(b);
      cand_root.addChild(&cand_cards[i]);
      ref_cards[i].fill = kCardColors[i];
      ref_cards[i].bounds(b);
      ref_root.addChild(&ref_cards[i]);
    }
    HeaderGlass cand_header;
    HeaderGlass ref_header;
    cand_header.bounds(8.0f, 8.0f, 120.0f, 28.0f).usesBackdrop(true);
    ref_header.bounds(8.0f, 8.0f, 120.0f, 28.0f).usesBackdrop(true);
    BgAndCard cand_counter;
    BgAndCard ref_counter;
    cand_counter.fill = Color(0, 220, 255, 255);
    cand_counter.bounds(140.0f, 8.0f, 44.0f, 28.0f);
    ref_counter.fill = Color(0, 220, 255, 255);
    ref_counter.bounds(140.0f, 8.0f, 44.0f, 28.0f);
    cand_root.addChild(&cand_header).addChild(&cand_counter);
    ref_root.addChild(&ref_header).addChild(&ref_counter);

    reflet::FrameCompositor compositor;
    std::vector<uint8_t> cand_px;
    std::vector<uint8_t> ref_px;
    for (int frame = 1; frame <= 12; ++frame) {
      const float hx = 8.0f + static_cast<float>(frame % 6) * 2.0f;
      cand_header.bounds(hx, 8.0f, 120.0f, 28.0f);
      ref_header.bounds(hx, 8.0f, 120.0f, 28.0f);
      cand_counter.redraw();
      ref_counter.redraw();

      bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x10141cffu, 1.0f, 0);
      cand_px = renderBackdropTree(canvas, cand_layer, compositor, cand_root);
      bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x10141cffu, 1.0f, 0);
      ref_px = renderBackdropTree(canvas, ref_layer, compositor, ref_root);
    }

    for (std::size_t i = 0u; i < 4u; ++i) {
      EXPECT_LE(cand_cards[i].draws, 4) << "static card " << i << " was not isolated";
    }
    EXPECT_EQ(cand_header.draws, 12);
    EXPECT_EQ(cand_counter.draws, 12);

    const auto diff = tv::compareAndSaveOnMismatch("U01_StaticSiblingsParity", ref_px, cand_px, kW, kH,
                                                   tv::ToleranceRule::exactZero(), {}, "vulkan");
    EXPECT_TRUE(diff.passed) << diff.failure_summary;

    canvas.shutdown();
    ref_layer.shutdown();
    cand_layer.shutdown();
  }

#endif
}  // namespace reflet::test
