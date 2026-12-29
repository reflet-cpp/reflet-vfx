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

  TEST_F(VisualRegressionTest, RetainedBatchSubmitAndPatchPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    Layer layer1;
    ASSERT_TRUE(layer1.initialize(kWidth, kHeight));
    Layer layer2;
    ASSERT_TRUE(layer2.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    reflet::RetainedBatch batch;
    ASSERT_TRUE(batch.initialize(4u, 0u, s_shaders));

    reflet::SdfInstance shape{};
    shape.rect[0] = 20.0f;
    shape.rect[1] = 20.0f;
    shape.rect[2] = 60.0f;
    shape.rect[3] = 40.0f;
    shape.fill_color = Color(255, 0, 0, 255).value;
    ASSERT_TRUE(batch.upload(std::span<const reflet::SdfInstance>{&shape, 1u}));

    const Bounds full_clip(0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer1.framebuffer());
    ASSERT_TRUE(batch.submit(canvas, full_clip, 0.0f, 0.0f));
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels1 = readbackTexture(layer1.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels1.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);
    const RgbaPixel before_patch = samplePixel(pixels1, kWidth, 50, 40);
    EXPECT_NEAR(before_patch.r, 255, 2);
    EXPECT_NEAR(before_patch.g, 0, 2);
    EXPECT_NEAR(before_patch.b, 0, 2);

    ASSERT_TRUE(batch.patchShapeColor(0u, Color(0, 255, 0, 255)));
    ASSERT_TRUE(batch.patchShapeBorder(0u, 4.0f, Color(255, 255, 0, 255)));
    ASSERT_TRUE(batch.patchShapeRect(0u, Bounds(120.0f, 30.0f, 80.0f, 50.0f)));
    ASSERT_TRUE(batch.syncDirtySubrange());

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer2.framebuffer());
    ASSERT_TRUE(batch.submit(canvas, full_clip, 0.0f, 0.0f));
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels2 = readbackTexture(layer2.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels2.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    const RgbaPixel old_pos = samplePixel(pixels2, kWidth, 50, 40);
    EXPECT_EQ(old_pos.a, 0);

    const RgbaPixel new_pos = samplePixel(pixels2, kWidth, 160, 55);
    EXPECT_NEAR(new_pos.r, 0, 2);
    EXPECT_NEAR(new_pos.g, 255, 2);
    EXPECT_NEAR(new_pos.b, 0, 2);

    batch.shutdown();
    canvas.shutdown();
    layer2.shutdown();
    layer1.shutdown();
  }

  TEST_F(VisualRegressionTest, AtomicRetainedCapturePreservesPriorBatchAndFlagsC02C03) {
    constexpr uint16_t kW = 128;
    constexpr uint16_t kH = 128;
    Layer layer;
    ASSERT_TRUE(layer.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));

    reflet::RetainedBatch batch;
    ASSERT_TRUE(batch.initialize(16u, 16u, s_shaders));

    // Initial valid capture: 1 solid red rect.
    canvas.beginFrame(0, kW, kH, layer.framebuffer());
    ASSERT_TRUE(canvas.beginRetainedCapture(batch));
    canvas.color(Color(255, 0, 0, 255)).rect(Bounds(8.0f, 8.0f, 32.0f, 32.0f));
    ASSERT_TRUE(canvas.endRetainedCapture(true));
    EXPECT_FALSE(canvas.lastRetainedCaptureUsedClips());
    ASSERT_EQ(batch.shapeCount(), 1u);

    // Unsupported capture with discard_on_unsupported=true must preserve prior valid batch
    // and avoid issuing any live GPU submit from drawTextureRegion / saveLayer / image / backdrop.
    reflet::ImageRegion sprite_reg{};
    sprite_reg.width = 16.0f;
    sprite_reg.height = 16.0f;
    sprite_reg.u1 = 1.0f;
    sprite_reg.v1 = 1.0f;

    auto verifyFlaggedAndPreserved = [&](const char* label, auto&& draw_fn) {
      SCOPED_TRACE(label);
      ASSERT_TRUE(canvas.beginRetainedCapture(batch));
      draw_fn(canvas);
      ASSERT_TRUE(canvas.endRetainedCapture(true));
      EXPECT_TRUE(canvas.lastRetainedCaptureUsedClips());
      EXPECT_EQ(batch.shapeCount(), 1u);
    };

    verifyFlaggedAndPreserved("saveLayer", [](Canvas& c) {
      c.saveLayer(Bounds(0.0f, 0.0f, 64.0f, 64.0f), 0.5f).rect(Bounds(4.0f, 4.0f, 24.0f, 24.0f)).restore();
    });
    verifyFlaggedAndPreserved("image", [&](Canvas& c) { c.image(sprite_reg, Bounds(0.0f, 0.0f, 16.0f, 16.0f)); });
    verifyFlaggedAndPreserved("roundedImage",
                              [&](Canvas& c) { c.roundedImage(sprite_reg, Bounds(0.0f, 0.0f, 16.0f, 16.0f), 4.0f); });
    verifyFlaggedAndPreserved("drawTexture", [&](Canvas& c) {
      c.drawTexture(layer.texture(), Bounds(0.0f, 0.0f, 32.0f, 32.0f));
    });
    verifyFlaggedAndPreserved("drawStretchedTexture", [&](Canvas& c) {
      c.drawStretchedTexture(layer.texture(), Bounds(0.0f, 0.0f, 32.0f, 32.0f), 0.1f, 0.1f, 0.5f, false);
    });
    verifyFlaggedAndPreserved("drawBackdropSurface", [](Canvas& c) {
      c.drawBackdropSurface(Bounds(0.0f, 0.0f, 32.0f, 32.0f), {.intensity = 8.0f});
    });
    verifyFlaggedAndPreserved("applyBackdropEffect", [](Canvas& c) {
      c.applyBackdropEffect(Bounds(0.0f, 0.0f, 32.0f, 32.0f), reflet::PostEffectParams{8.0f});
    });

    // Nested FrameVisualExt with offscreen surface requirements must flag capture.
    struct ExtChild final : reflet::Frame {
      void draw(Canvas& c) override {
        c.color(Color(0, 255, 0, 255)).rect(bounds_);
      }
    };
    ExtChild child;
    child.bounds(0.0f, 0.0f, 32.0f, 32.0f).opacity(0.5f);
    verifyFlaggedAndPreserved("nestedFrameVisualExt", [&](Canvas& c) { child.renderNode(c); });

    canvas.endFrame();
    bgfx::resetView(0);
    batch.shutdown();
    canvas.shutdown();
    layer.shutdown();
  }

  TEST_F(VisualRegressionTest, CanvasViewBudgetEnforcedC05) {
    constexpr uint16_t kW = 64;
    constexpr uint16_t kH = 64;
    Layer layer;
    ASSERT_TRUE(layer.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));

    canvas.setViewBudget(4u, 8u);
    canvas.beginFrame(4u, kW, kH, layer.framebuffer());
    EXPECT_EQ(canvas.viewBudgetEnd(), 8u);
    EXPECT_EQ(canvas.remainingViewIds(), 3u);  // views 5, 6, 7 available inside [4, 8)
    EXPECT_FALSE(canvas.hasViewIdOverflowed());

    // Out-of-budget switches must be rejected without mutating ui_view_id_.
    EXPECT_FALSE(canvas.switchCompositorTarget(3u, layer.framebuffer()));
    EXPECT_FALSE(canvas.switchCompositorTarget(8u, layer.framebuffer()));
    EXPECT_FALSE(canvas.pushRenderTarget(8u, layer.framebuffer(), kW, kH));
    EXPECT_TRUE(canvas.hasViewIdOverflowed());
    EXPECT_EQ(canvas.uiViewId(), 4u);

    // Exhaust [5, 8) strictly within budget.
    const bgfx::ViewId v5 = canvas.allocateViewId(1u);
    const bgfx::ViewId v6 = canvas.allocateViewId(1u);
    const bgfx::ViewId v7 = canvas.allocateViewId(1u);
    EXPECT_EQ(v5, 5u);
    EXPECT_EQ(v6, 6u);
    EXPECT_EQ(v7, 7u);
    EXPECT_EQ(canvas.remainingViewIds(), 0u);
    EXPECT_FALSE(canvas.pushRenderTarget(7u, layer.framebuffer(), kW, kH));

    // Empty/inverted budget must fail closed (0 remaining) rather than opening to [0, maxViews).
    canvas.setViewBudget(16u, 16u);
    EXPECT_TRUE(canvas.hasViewIdOverflowed());
    EXPECT_EQ(canvas.viewBudgetEnd(), 16u);
    EXPECT_EQ(canvas.remainingViewIds(), 0u);
    EXPECT_EQ(canvas.allocateViewId(1u), 16u);

    canvas.endFrame();
    for (bgfx::ViewId v = 0; v < 10; ++v) {
      bgfx::resetView(v);
    }
    canvas.shutdown();
    layer.shutdown();
  }

#if REFLET_HAS_BLIT

  TEST_F(VisualRegressionTest, MultiWindowViewBudgetIsolationC05) {
    constexpr uint16_t kW0 = 128;
    constexpr uint16_t kH0 = 128;
    constexpr uint16_t kW1 = 64;
    constexpr uint16_t kH1 = 64;

    Layer win0_layer;
    Layer win1_layer;
    ASSERT_TRUE(win0_layer.initialize(kW0, kH0));
    ASSERT_TRUE(win1_layer.initialize(kW1, kH1));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW0, kH0, s_shaders));
    reflet::FrameCompositor compositor;
    ScopedVfxHook hook;

    std::array<BackdropPanel, 3> panels;
    StripedBackground root0;
    root0.bounds(0.0f, 0.0f, kW0, kH0);
    for (std::size_t i = 0u; i < panels.size(); ++i) {
      const float off = 12.0f + static_cast<float>(i) * 16.0f;
      panels[i].bounds(off, off, 72.0f, 72.0f).usesBackdrop(true);
      panels[i].intensity = 8.0f;
      root0.addChild(&panels[i]);
    }

    // Window 0 restricted strictly to [0, 16).
    canvas.setViewBudget(0u, 16u);
    bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0u, kW0, kH0, win0_layer.framebuffer());
    compositor.renderTree(canvas, root0);
    canvas.endFrame();
    EXPECT_LE(canvas.nextViewId(), 16u);

    // Window 1 isolated strictly to [16, 32) with solid cyan control fill.
    canvas.setViewBudget(16u, 32u);
    bgfx::setViewClear(16u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(16u, kW1, kH1, win1_layer.framebuffer());
    canvas.color(Color(0, 220, 255, 255)).rect(Bounds(0.0f, 0.0f, kW1, kH1));
    canvas.endFrame();
    EXPECT_FALSE(canvas.hasViewIdOverflowed());
    EXPECT_LE(canvas.nextViewId(), 32u);

    const auto win1_px = readbackTexture(win1_layer.texture(), kW1, kH1, 32u);
    ASSERT_EQ(win1_px.size(), static_cast<std::size_t>(kW1) * kH1 * 4u);
    const auto center = samplePixel(win1_px, kW1, kW1 / 2u, kH1 / 2u);
    EXPECT_EQ(center.r, 0u);
    EXPECT_EQ(center.g, 220u);
    EXPECT_EQ(center.b, 255u);
    EXPECT_EQ(center.a, 255u);

    for (bgfx::ViewId rv = 0; rv <= 32; ++rv) {
      bgfx::resetView(rv);
    }
    canvas.shutdown();
    win1_layer.shutdown();
    win0_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, EpochHaloSeesNarrowLineMatchesReferenceC06) {
    namespace tv = reflet::test_visual;
    constexpr uint16_t kW = 192;
    constexpr uint16_t kH = 128;
    constexpr float kBlurRadius = 10.0f;
    const Bounds p1_bounds(16.0f, 24.0f, 64.0f, 80.0f);
    const Bounds line_bounds(86.0f, 24.0f, 4.0f, 80.0f);  // 6 px outside panel 2 (inside 12 px halo)
    const Bounds p2_bounds(96.0f, 24.0f, 64.0f, 80.0f);

    Layer cand_layer;
    Layer ref_scene;
    Layer ref_snap1;
    Layer ref_snap2;
    ASSERT_TRUE(cand_layer.initialize(kW, kH));
    ASSERT_TRUE(ref_scene.initialize(kW, kH));
    ASSERT_TRUE(ref_snap1.initialize(kW, kH));
    ASSERT_TRUE(ref_snap2.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));

    struct SolidBgFrame final : reflet::Frame {
      void draw(Canvas& c) override {
        // Extend slightly past viewport so sharp kZero corner AA never leaves alpha < 255 at bottom-right.
        c.color(Color(0, 0, 0, 255)).rect(Bounds(bounds_.x, bounds_.y, bounds_.width + 2.0f, bounds_.height + 2.0f));
      }
    };
    struct LineFrame final : reflet::Frame {
      void draw(Canvas& c) override {
        c.color(Color(255, 0, 0, 255)).rect(bounds_);
      }
    };

    SolidBgFrame root;
    BackdropPanel panel1;
    LineFrame line;
    BackdropPanel panel2;
    panel1.bounds(p1_bounds).usesBackdrop(true);
    panel1.intensity = kBlurRadius;
    line.bounds(line_bounds);
    panel2.bounds(p2_bounds).usesBackdrop(true);
    panel2.intensity = kBlurRadius;
    root.bounds(0.0f, 0.0f, kW, kH).addChild(&panel1).addChild(&line).addChild(&panel2);

    reflet::FrameCompositor compositor;
    ScopedVfxHook hook;
    compositor.setBackdropHaloPx(12.0f);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    const auto cand_px = renderBackdropTree(canvas, cand_layer, compositor, root);
    ASSERT_EQ(cand_px.size(), static_cast<std::size_t>(kW) * kH * 4u);
    EXPECT_EQ(compositor.lastEpochCount(), 2u);

    // T01 independent sequential full-copy ground truth: full snapshot before each reader.
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0, kW, kH, ref_scene.framebuffer());
    canvas.color(Color(0, 0, 0, 255)).rect(Bounds(0.0f, 0.0f, kW + 2.0f, kH + 2.0f));
    canvas.endFrame();

    bgfx::ViewId v = canvas.nextViewId();
    ASSERT_TRUE(tv::captureFullSnapshot(v++, ref_snap1.texture(), ref_scene.texture(), kW, kH));
    Blur blur1;
    BlurOptions opts{};
    opts.radius = kBlurRadius;
    opts.progressive.uniform_mode = true;
    opts.progressive.frame_seq = 1u;
    ASSERT_TRUE(blur1.prepare(kW, kH, *s_shaders, opts));
    ASSERT_TRUE(blur1.applyPreparedToTarget(v, ref_snap1.texture(), kW, kH, ref_scene.framebuffer(), &p1_bounds));
    v = static_cast<bgfx::ViewId>(v + std::max<uint8_t>(1u, blur1.lastViewsConsumed()));

    canvas.beginFrame(v, kW, kH, ref_scene.framebuffer());
    canvas.color(Color(255, 0, 0, 255)).rect(line_bounds);
    canvas.endFrame();
    v = canvas.nextViewId();

    ASSERT_TRUE(tv::captureFullSnapshot(v++, ref_snap2.texture(), ref_scene.texture(), kW, kH));
    Blur blur2;
    opts.progressive.frame_seq = 2u;
    ASSERT_TRUE(blur2.prepare(kW, kH, *s_shaders, opts));
    ASSERT_TRUE(blur2.applyPreparedToTarget(v, ref_snap2.texture(), kW, kH, ref_scene.framebuffer(), &p2_bounds));
    v = static_cast<bgfx::ViewId>(v + std::max<uint8_t>(1u, blur2.lastViewsConsumed()));

    const auto ref_px = readbackTexture(ref_scene.texture(), kW, kH, v);
    ASSERT_EQ(ref_px.size(), cand_px.size());
    for (bgfx::ViewId rv = 0; rv <= v; ++rv) {
      bgfx::resetView(rv);
    }

    // Panel 2's left interior must show red bleed from the narrow line inside its halo
    // and match the sequential full-copy reference.
    EXPECT_GE(samplePixel(cand_px, kW, 97, 64).r, 8u);
    EXPECT_GE(samplePixel(cand_px, kW, 100, 64).r, 4u);
    EXPECT_NEAR(samplePixel(cand_px, kW, 100, 64).r, samplePixel(ref_px, kW, 100, 64).r, 2);

    const auto diff = tv::compareAndSaveOnMismatch("C06_EpochHaloNarrowLine", ref_px, cand_px, kW, kH,
                                                   tv::ToleranceRule::shiftedRoi(), {}, "vulkan");
    EXPECT_TRUE(diff.passed) << diff.failure_summary;

    blur2.shutdown();
    blur1.shutdown();
    canvas.shutdown();
    ref_snap2.shutdown();
    ref_snap1.shutdown();
    ref_scene.shutdown();
    cand_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, EpochPlanPersistentHitAndInvalidationB04) {
    namespace tv = reflet::test_visual;
    constexpr uint16_t kW = 192;
    constexpr uint16_t kH = 128;
    constexpr float kBlurRadius = 10.0f;

    struct SolidBgFrame final : reflet::Frame {
      void draw(Canvas& c) override {
        c.color(Color(0, 0, 0, 255)).rect(Bounds(bounds_.x, bounds_.y, bounds_.width + 2.0f, bounds_.height + 2.0f));
      }
    };
    struct ScrollContainerFrame final : reflet::Frame {
      reflet::Point offset{0.0f, 0.0f};
      [[nodiscard]] reflet::Point childDrawOffset() const noexcept override {
        return offset;
      }
    };
    struct MarkerFrame final : reflet::Frame {
      const ScrollContainerFrame* scroll{nullptr};
      void draw(Canvas& c) override {
        const reflet::Point off = scroll ? scroll->offset : reflet::Point{};
        c.color(Color(255, 0, 0, 255))
            .rect(Bounds(bounds_.x - off.x, bounds_.y - off.y, bounds_.width, bounds_.height));
      }
    };
    struct ScrolledBackdropPanel final : reflet::Frame {
      const ScrollContainerFrame* scroll{nullptr};
      float intensity{10.0f};
      void draw(Canvas& c) override {
        const reflet::Point off = scroll ? scroll->offset : reflet::Point{};
        const Bounds b(bounds_.x - off.x, bounds_.y - off.y, bounds_.width, bounds_.height);
        c.drawBackdropSurface(b, {.intensity = intensity, .tint = Color(0, 0, 0, 0)});
      }
    };

    Layer cand_layer;
    Layer ref_scene;
    Layer ref_snap1;
    Layer ref_snap2;
    ASSERT_TRUE(cand_layer.initialize(kW, kH));
    ASSERT_TRUE(ref_scene.initialize(kW, kH));
    ASSERT_TRUE(ref_snap1.initialize(kW, kH));
    ASSERT_TRUE(ref_snap2.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));

    SolidBgFrame root;
    ScrollContainerFrame scroll;
    ScrolledBackdropPanel panel1;
    MarkerFrame marker;
    ScrolledBackdropPanel panel2;

    const Bounds p1_bounds(16.0f, 24.0f, 56.0f, 80.0f);
    const Bounds marker_bounds(78.0f, 24.0f, 10.0f, 80.0f);
    Bounds p2_bounds(112.0f, 24.0f, 56.0f, 80.0f);

    root.bounds(0.0f, 0.0f, kW, kH);
    scroll.bounds(0.0f, 0.0f, kW, kH);
    panel1.scroll = &scroll;
    panel1.bounds(p1_bounds).usesBackdrop(true);
    panel1.intensity = kBlurRadius;
    marker.scroll = &scroll;
    marker.bounds(marker_bounds);
    panel2.scroll = &scroll;
    panel2.bounds(p2_bounds).usesBackdrop(true);
    panel2.intensity = kBlurRadius;

    scroll.addChild(&panel1).addChild(&marker).addChild(&panel2);
    root.addChild(&scroll);

    reflet::FrameCompositor compositor;
    ScopedVfxHook hook;
    compositor.resetPlanStats();

    auto renderRef = [&](const Bounds& p1, const Bounds& mk, const Bounds& p2, bool p2_visible) {
      bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
      canvas.beginFrame(0, kW, kH, ref_scene.framebuffer());
      canvas.color(Color(0, 0, 0, 255)).rect(Bounds(0.0f, 0.0f, kW + 2.0f, kH + 2.0f));
      canvas.endFrame();

      bgfx::ViewId v = canvas.nextViewId();
      EXPECT_TRUE(tv::captureFullSnapshot(v++, ref_snap1.texture(), ref_scene.texture(), kW, kH));
      Blur b1;
      BlurOptions opts{};
      opts.radius = kBlurRadius;
      opts.progressive.uniform_mode = true;
      opts.progressive.frame_seq = 1u;
      EXPECT_TRUE(b1.prepare(kW, kH, *s_shaders, opts));
      EXPECT_TRUE(b1.applyPreparedToTarget(v, ref_snap1.texture(), kW, kH, ref_scene.framebuffer(), &p1));
      v = static_cast<bgfx::ViewId>(v + std::max<uint8_t>(1u, b1.lastViewsConsumed()));

      canvas.beginFrame(v, kW, kH, ref_scene.framebuffer());
      canvas.color(Color(255, 0, 0, 255)).rect(mk);
      canvas.endFrame();
      v = canvas.nextViewId();

      if (p2_visible) {
        EXPECT_TRUE(tv::captureFullSnapshot(v++, ref_snap2.texture(), ref_scene.texture(), kW, kH));
        Blur b2;
        opts.progressive.frame_seq = 2u;
        EXPECT_TRUE(b2.prepare(kW, kH, *s_shaders, opts));
        EXPECT_TRUE(b2.applyPreparedToTarget(v, ref_snap2.texture(), kW, kH, ref_scene.framebuffer(), &p2));
        v = static_cast<bgfx::ViewId>(v + std::max<uint8_t>(1u, b2.lastViewsConsumed()));
        b2.shutdown();
      }
      auto px = readbackTexture(ref_scene.texture(), kW, kH, v);
      for (bgfx::ViewId rv = 0; rv <= v; ++rv) {
        bgfx::resetView(rv);
      }
      b1.shutdown();
      return px;
    };

    // Frame 1 (cold) + frames 2..3 (warm hits).
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    auto px = renderBackdropTree(canvas, cand_layer, compositor, root);
    EXPECT_EQ(compositor.planRebuildCount(), 1u);
    EXPECT_EQ(compositor.planCacheHits(), 0u);
    px = renderBackdropTree(canvas, cand_layer, compositor, root);
    px = renderBackdropTree(canvas, cand_layer, compositor, root);
    EXPECT_EQ(compositor.planRebuildCount(), 1u);
    EXPECT_EQ(compositor.planCacheHits(), 2u);

    // Mutation 1: move panel 2 into marker halo -> plan invalidates and matches T01 reference.
    p2_bounds = Bounds(92.0f, 24.0f, 56.0f, 80.0f);
    panel2.bounds(p2_bounds);
    const uint64_t rb_before_move = compositor.planRebuildCount();
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    const auto cand_move = renderBackdropTree(canvas, cand_layer, compositor, root);
    const auto ref_move = renderRef(p1_bounds, marker_bounds, p2_bounds, true);
    EXPECT_GT(compositor.planRebuildCount(), rb_before_move);
    const auto diff_move = tv::compareAndSaveOnMismatch("B04_MovePanel2", ref_move, cand_move, kW, kH,
                                                        tv::ToleranceRule::shiftedRoi(), {}, "vulkan");
    EXPECT_TRUE(diff_move.passed) << diff_move.failure_summary;

    // Mutation 2: hide panel 2 -> plan invalidates and drops to 1 epoch.
    const uint64_t rb_before_hide = compositor.planRebuildCount();
    panel2.visible(false);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    const auto cand_hide = renderBackdropTree(canvas, cand_layer, compositor, root);
    const auto ref_hide = renderRef(p1_bounds, marker_bounds, p2_bounds, false);
    EXPECT_GT(compositor.planRebuildCount(), rb_before_hide);
    EXPECT_EQ(compositor.lastEpochCount(), 1u);
    const auto diff_hide = tv::compareAndSaveOnMismatch("B04_HidePanel2", ref_hide, cand_hide, kW, kH,
                                                        tv::ToleranceRule::shiftedRoi(), {}, "vulkan");
    EXPECT_TRUE(diff_hide.passed) << diff_hide.failure_summary;

    // Mutation 3: restore visibility and shift scroll offset (+8 -> screen_y -8) -> plan invalidates cleanly.
    panel2.visible(true);
    const uint64_t rb_before_scroll = compositor.planRebuildCount();
    scroll.offset = reflet::Point(0.0f, 8.0f);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    const auto cand_scroll = renderBackdropTree(canvas, cand_layer, compositor, root);
    const Bounds sp1(p1_bounds.x, p1_bounds.y - 8.0f, p1_bounds.width, p1_bounds.height);
    const Bounds smk(marker_bounds.x, marker_bounds.y - 8.0f, marker_bounds.width, marker_bounds.height);
    const Bounds sp2(p2_bounds.x, p2_bounds.y - 8.0f, p2_bounds.width, p2_bounds.height);
    const auto ref_scroll = renderRef(sp1, smk, sp2, true);
    EXPECT_GT(compositor.planRebuildCount(), rb_before_scroll);
    const auto diff_scroll = tv::compareAndSaveOnMismatch("B04_ScrollOffset", ref_scroll, cand_scroll, kW, kH,
                                                          tv::ToleranceRule::shiftedRoi(), {}, "vulkan");
    EXPECT_TRUE(diff_scroll.passed) << diff_scroll.failure_summary;

    canvas.shutdown();
    ref_snap2.shutdown();
    ref_snap1.shutdown();
    ref_scene.shutdown();
    cand_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, RetainedOrderedSegmentsParityC07) {
    namespace tv = reflet::test_visual;
    constexpr uint16_t kW = 160;
    constexpr uint16_t kH = 112;

    FontAtlas font_atlas;
    ASSERT_TRUE(font_atlas.initialize(reflet::test::testLatoTtf(), true, 512));
    Font font(&font_atlas, 28.0f);

    auto drawInterleaved = [&](Canvas& c) {
      // 1. Opaque background SDF.
      c.noBorder().noShadow().color(Color(18, 22, 30, 255)).rect(Bounds(8.0f, 8.0f, 144.0f, 96.0f));
      // 2. Glyph A.
      c.color(Color(255, 240, 80, 255)).text("H", font, Bounds(20.0f, 20.0f, 44.0f, 52.0f));
      // 3. Translucent SDF overlapping glyph A.
      c.noBorder().noShadow().color(Color(220, 40, 80, 145)).rect(Bounds(16.0f, 18.0f, 64.0f, 60.0f));
      // 4. Glyph B overlapping translucent SDF.
      c.color(Color(80, 240, 255, 255)).text("M", font, Bounds(34.0f, 26.0f, 48.0f, 52.0f));
      // 5. Border SDF overlapping glyph B.
      c.noShadow().color(Color(0, 0, 0, 0)).borderColor(Color(255, 160, 40, 200), 3.0f).rect(Bounds(26.0f, 24.0f, 68.0f, 56.0f));
    };

    Layer ref_layer;
    ASSERT_TRUE(ref_layer.initialize(kW, kH));
    Layer cand_layer;
    ASSERT_TRUE(cand_layer.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));

    reflet::RetainedBatch batch;
    ASSERT_TRUE(batch.initialize(16u, 64u, s_shaders));
    batch.setComputePolicy(reflet::ComputePolicy::Auto);

    const Bounds full_clip(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));

    // Reference: Immediate draw.
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0, kW, kH, ref_layer.framebuffer());
    drawInterleaved(canvas);
    canvas.endFrame();
    const auto ref_px = readbackTexture(ref_layer.texture(), kW, kH, 1u);
    bgfx::resetView(0);
    bgfx::resetView(1);

    // Candidate: Retained capture + ordered segment replay.
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0, kW, kH, cand_layer.framebuffer());
    ASSERT_TRUE(canvas.beginRetainedCapture(batch));
    drawInterleaved(canvas);
    ASSERT_TRUE(canvas.endRetainedCapture(true));
    EXPECT_FALSE(canvas.lastRetainedCaptureUsedClips());
    EXPECT_GE(batch.segmentCount(), 3u);
    ASSERT_TRUE(batch.submit(canvas, full_clip, 0.0f, 0.0f));
    canvas.endFrame();
    const auto cand_px = readbackTexture(cand_layer.texture(), kW, kH, 1u);
    bgfx::resetView(0);
    bgfx::resetView(1);

    const auto diff = tv::compareAndSaveOnMismatch("C07_RetainedOrderedSegmentsParity", ref_px, cand_px, kW, kH,
                                                   tv::ToleranceRule::exactZero(), {}, "vulkan");
    EXPECT_TRUE(diff.passed) << diff.failure_summary;

    batch.shutdown();
    canvas.shutdown();
    cand_layer.shutdown();
    ref_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, RetainedDirtyRangePatchAndOverflowC09) {
    constexpr uint16_t kW = 256;
    constexpr uint16_t kH = 128;

    Layer layer;
    ASSERT_TRUE(layer.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));

    reflet::RetainedBatch batch;
    ASSERT_TRUE(batch.initialize(1024u, 0u, s_shaders));

    std::vector<reflet::SdfInstance> shapes(1000u);
    for (std::size_t i = 0u; i < shapes.size(); ++i) {
      shapes[i].rect[0] = (i == 0u) ? 16.0f : (i == 999u) ? 160.0f : 300.0f;
      shapes[i].rect[1] = 24.0f;
      shapes[i].rect[2] = 48.0f;
      shapes[i].rect[3] = 48.0f;
      shapes[i].fill_color = Color(255, 0, 0, 255).value;
    }
    ASSERT_TRUE(batch.upload(shapes));

    // Disjoint patches at 0 and 999 keep 2 dirty ranges; index 3 coalesces into range 0 (gap <= 4).
    ASSERT_TRUE(batch.patchShapeColor(0u, Color(0, 255, 0, 255)));
    ASSERT_TRUE(batch.patchShapeColor(999u, Color(0, 0, 255, 255)));
    EXPECT_EQ(batch.dirtyShapeRangeCount(), 2u);
    ASSERT_TRUE(batch.patchShapeColor(3u, Color(255, 255, 0, 255)));
    EXPECT_EQ(batch.dirtyShapeRangeCount(), 2u);

    const Bounds full_clip(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0, kW, kH, layer.framebuffer());
    ASSERT_TRUE(batch.submit(canvas, full_clip, 0.0f, 0.0f));
    canvas.endFrame();
    EXPECT_EQ(batch.dirtyShapeRangeCount(), 0u);
    EXPECT_FALSE(batch.lastSyncUsedFullUpload());
    const auto px = readbackTexture(layer.texture(), kW, kH, 1u);
    bgfx::resetView(0);
    bgfx::resetView(1);
    EXPECT_NEAR(samplePixel(px, kW, 40, 48).g, 255, 2);
    EXPECT_NEAR(samplePixel(px, kW, 184, 48).b, 255, 2);

    // >50% dirty promotes to full upload.
    for (std::size_t i = 0u; i <= 500u; ++i) {
      ASSERT_TRUE(batch.patchShapeColor(i, Color(255, 128, 0, 255)));
    }
    ASSERT_TRUE(batch.syncDirtySubrange());
    EXPECT_TRUE(batch.lastSyncUsedFullUpload());
    batch.shutdown();

    // Capacity overflow (4 shapes into max_shapes=2) falls back cleanly with valid pixels for all 4 shapes.
    reflet::RetainedBatch small_batch;
    ASSERT_TRUE(small_batch.initialize(2u, 0u, s_shaders));
    std::array<reflet::SdfInstance, 4> overflow_shapes{};
    for (std::size_t i = 0u; i < overflow_shapes.size(); ++i) {
      overflow_shapes[i].rect[0] = 16.0f + static_cast<float>(i) * 56.0f;
      overflow_shapes[i].rect[1] = 24.0f;
      overflow_shapes[i].rect[2] = 40.0f;
      overflow_shapes[i].rect[3] = 40.0f;
      overflow_shapes[i].fill_color = Color(0, 200, 255, 255).value;
    }
    ASSERT_TRUE(small_batch.upload(overflow_shapes));
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0, kW, kH, layer.framebuffer());
    ASSERT_TRUE(small_batch.submit(canvas, full_clip, 0.0f, 0.0f));
    canvas.endFrame();
    const auto ov_px = readbackTexture(layer.texture(), kW, kH, 1u);
    bgfx::resetView(0);
    bgfx::resetView(1);
    for (int i = 0; i < 4; ++i) {
      const auto p = samplePixel(ov_px, kW, 36 + i * 56, 44);
      EXPECT_NEAR(p.g, 200, 2) << "overflow shape " << i << " missing";
      EXPECT_NEAR(p.b, 255, 2) << "overflow shape " << i << " missing";
    }
    small_batch.shutdown();
    canvas.shutdown();
    layer.shutdown();
  }

#endif
}  // namespace reflet::test
