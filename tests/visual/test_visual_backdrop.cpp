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

#if REFLET_HAS_BLIT

  TEST_F(VisualRegressionTest, OverlappingBackdropsKeepPyramidLeasesBounded) {
    constexpr uint16_t kSize = 128;
    Layer output;
    ASSERT_TRUE(output.initialize(kSize, kSize));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kSize, kSize, s_shaders));
    reflet::FrameCompositor compositor;
    ScopedVfxHook hook;
    std::array<BackdropPanel, 12> panels;
    StripedBackground root;
    root.bounds(0.0f, 0.0f, kSize, kSize);
    for (auto& panel : panels) {
      panel.bounds(16.0f, 16.0f, 96.0f, 96.0f).usesBackdrop(true);
      root.addChild(&panel);
    }

    canvas.beginFrame(0, kSize, kSize, output.framebuffer());
    compositor.renderTree(canvas, root);
    canvas.endFrame();
    bgfx::frame();

    EXPECT_EQ(compositor.lastEpochCount(), panels.size());
    EXPECT_FALSE(canvas.hasViewIdOverflowed());
    for (std::size_t i = 0; i < panels.size(); ++i) {
      SCOPED_TRACE(i);
      EXPECT_GT(panels[i].views, 1) << "Expected blur and resumed UI views";
      EXPECT_GE(panels[i].active_targets, 2u);
      EXPECT_LE(panels[i].active_targets, 3u) << "Scene, snapshot and uniform blur output";
    }
    EXPECT_EQ(compositor.compositor().targetPool()->activeCount(), 0u);
    for (bgfx::ViewId view = 0; view < canvas.nextViewId(); ++view) {
      bgfx::resetView(view);
    }
  }

  TEST_F(VisualRegressionTest, DisjointFractionalBackdropEdgesMatchFullPyramid) {
    constexpr uint16_t kWidth = 384;
    constexpr uint16_t kHeight = 256;
    Layer output;
    ASSERT_TRUE(output.initialize(kWidth, kHeight));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));
    reflet::FrameCompositor compositor;
    ScopedVfxHook hook;
    std::array<BackdropPanel, 2> panels;
    StripedBackground root;
    root.bounds(0.0f, 0.0f, kWidth, kHeight);
    panels[0].bounds(80.25f, 72.75f, 80.5f, 80.5f);
    panels[1].bounds(208.75f, 96.25f, 80.5f, 80.5f);
    for (auto& panel : panels) {
      panel.usesBackdrop(true);
      root.addChild(&panel);
    }

    auto render = [&](float intensity, bool full_pyramid) {
      for (auto& panel : panels) {
        panel.intensity = intensity;
        panel.full_pyramid = full_pyramid;
      }
      auto pixels = renderBackdropTree(canvas, output, compositor, root);
      EXPECT_EQ(compositor.lastEpochCount(), 1u);
      if (intensity > 0.0f) {
        EXPECT_EQ(panels[0].views, 5);
        EXPECT_EQ(panels[1].views, 2) << "Expected shared pyramid composite and resumed UI view";
      }
      return pixels;
    };

    const auto sharp = render(0.0f, false);
    const auto planned = render(12.0f, false);
    const auto full = render(12.0f, true);
    ASSERT_EQ(sharp.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);
    ASSERT_EQ(planned.size(), sharp.size());
    ASSERT_EQ(full.size(), sharp.size());
    for (const uint16_t x : std::array<uint16_t, 4>{82, 158, 210, 286}) {
      SCOPED_TRACE(x);
      const auto original = samplePixel(sharp, kWidth, x, 120).r;
      const auto blurred = samplePixel(planned, kWidth, x, 120).r;
      EXPECT_GT(std::abs(blurred - original), 24);
    }
    int max_error = 0;
    for (std::size_t i = 0; i < full.size(); ++i) {
      max_error = std::max(max_error, std::abs(planned[i] - full[i]));
    }
    EXPECT_LE(max_error, 2) << "Maximum per-channel error including panel edges";
  }

  TEST_F(VisualRegressionTest, WideKawaseStepsMatchFullPyramidAtRoiEdges) {
    constexpr uint16_t kWidth = 769;
    constexpr uint16_t kHeight = 513;
    Layer source, output;
    ASSERT_TRUE(source.initialize(kWidth, kHeight));
    ASSERT_TRUE(output.initialize(kWidth, kHeight));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));
    canvas.beginFrame(0, kWidth, kHeight, source.framebuffer());
    canvas.color(Color(24, 80, 200, 255)).rect(Bounds(0, 0, kWidth, kHeight));
    for (int x = 0; x < kWidth; x += 53) {
      canvas.color(Color(240, 32, 16, 255)).rect(Bounds(static_cast<float>(x), 0, 27, kHeight));
    }
    canvas.endFrame();
    bgfx::frame();

    const Bounds roi{315.25f, 230.5f, 129.5f, 69.25f};
    for (const bool reduced : {false, true}) {
      SCOPED_TRACE(reduced);
      auto render = [&](bool restrict_roi) {
        Blur blur;
        BlurOptions opts{};
        opts.radius = 32.0f;
        opts.sample_step = reduced ? 2.0f : 4.0f;
        opts.downsample_levels = reduced ? 1 : 0;
        opts.use_compute = reduced;
        opts.progressive.uniform_mode = true;
        opts.progressive.frame_seq = 1u;
        opts.progressive.pyramid_roi = restrict_roi ? roi : Bounds{};
        EXPECT_TRUE(blur.prepare(kWidth, kHeight, *s_shaders, opts));
        bgfx::setViewFrameBuffer(0, output.framebuffer());
        bgfx::setViewRect(0, 0, 0, kWidth, kHeight);
        bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ff);
        bgfx::touch(0);
        EXPECT_TRUE(blur.applyPreparedToTarget(1, source.texture(), kWidth, kHeight, output.framebuffer(), &roi));
        return readbackTexture(output.texture(), kWidth, kHeight);
      };
      const auto planned = render(true);
      const auto full = render(false);
      ASSERT_EQ(planned.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);
      ASSERT_EQ(full.size(), planned.size());
      EXPECT_GT(samplePixel(planned, kWidth, 320, 256).r, 48);
      EXPECT_EQ(samplePixel(planned, kWidth, 310, 256).r, 0);
      int max_error = 0;
      for (std::size_t i = 0; i < full.size(); ++i) {
        max_error = std::max(max_error, std::abs(planned[i] - full[i]));
      }
      EXPECT_LE(max_error, 2);
    }
    for (bgfx::ViewId view = 0; view <= 15; ++view) {
      bgfx::resetView(view);
    }
  }

  TEST_F(VisualRegressionTest, OverlappingBackdropsBlurLowerPanelPixels) {
    constexpr uint16_t kSize = 256;
    Layer output;
    ASSERT_TRUE(output.initialize(kSize, kSize));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kSize, kSize, s_shaders));
    reflet::FrameCompositor compositor;
    ScopedVfxHook hook;
    BackdropPanel lower, upper;
    lower.bounds(16, 16, 224, 224).usesBackdrop(true);
    lower.marker = Bounds(96, 32, 64, 192);
    upper.bounds(64, 80, 128, 96).usesBackdrop(true);
    StripedBackground root;
    root.bounds(0, 0, kSize, kSize).addChild(&lower).addChild(&upper);

    const auto pixels = renderBackdropTree(canvas, output, compositor, root);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4u);
    EXPECT_EQ(compositor.lastEpochCount(), 2u);
    EXPECT_EQ(lower.views, 5);
    EXPECT_EQ(upper.views, 5);

    // At x=94 the original stripe is black. Only the upper panel can spread
    // red beyond the marker painted after the lower panel's blur.
    const auto lower_only = samplePixel(pixels, kSize, 94, 48);
    const auto overlap = samplePixel(pixels, kSize, 94, 128);
    const auto center = samplePixel(pixels, kSize, 128, 128);
    EXPECT_GT(lower_only.g, 24);
    EXPECT_NEAR(lower_only.r, lower_only.g, 2);
    EXPECT_GT(overlap.r - overlap.g, 24);
    EXPECT_GT(center.r - center.g, 200);
  }

  TEST_F(VisualRegressionTest, ShiftedOverlappingBackdropsMatchFullCopies) {
    constexpr uint16_t kWidth = 800;
    constexpr uint16_t kHeight = 512;
    Layer output;
    ASSERT_TRUE(output.initialize(kWidth, kHeight));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));
    reflet::FrameCompositor compositor;
    ScopedVfxHook hook;
    std::array<BackdropPanel, 4> panels;
    StripedBackground root;
    root.bounds(0, 0, kWidth, kHeight);
    for (std::size_t i = 0; i < panels.size(); ++i) {
      const float x = 88.25f + 120.0f * static_cast<float>(i);
      const float y = 48.75f + 72.0f * static_cast<float>(i);
      panels[i].bounds(x, y, 192, 144).usesBackdrop(true);
      if (i + 1 < panels.size()) {
        panels[i].marker = Bounds(x + 152, y + 84, 32, 48);
      }
      root.addChild(&panels[i]);
    }

    const auto partial = renderBackdropTree(canvas, output, compositor, root);
    ASSERT_EQ(partial.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);
    EXPECT_EQ(compositor.lastEpochCount(), panels.size());
    const uint64_t copied = compositor.compositor().lastCopyPixels();
    for (auto& panel : panels) {
      panel.full_copy = true;
    }
    const auto full = renderBackdropTree(canvas, output, compositor, root);
    ASSERT_EQ(full.size(), partial.size());
    EXPECT_EQ(compositor.lastEpochCount(), panels.size());
    EXPECT_GT(copied, 0u);
    EXPECT_LT(copied, compositor.compositor().lastCopyPixels());
    EXPECT_GE(compositor.compositor().lastCopyPixels(), (panels.size() - 1) * kWidth * kHeight);

    for (const uint16_t i : std::array<uint16_t, 3>{0, 1, 2}) {
      SCOPED_TRACE(i);
      const auto spread = samplePixel(partial, kWidth, 238 + 120 * i, 156 + 72 * i);
      EXPECT_GT(spread.r - spread.g, 24);
    }
    int max_error = 0;
    for (std::size_t i = 0; i < full.size(); ++i) {
      max_error = std::max(max_error, std::abs(partial[i] - full[i]));
    }
    EXPECT_LE(max_error, 2) << "Maximum per-channel error including panel edges";
  }

  TEST_F(VisualRegressionTest, MorphMaterialRefreshesOnlyWrittenTexels) {
    constexpr uint16_t kWidth = 448;
    constexpr uint16_t kHeight = 256;
    Layer output;
    ASSERT_TRUE(output.initialize(kWidth, kHeight));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));
    reflet::FrameCompositor compositor;
    struct Glass final : reflet::Frame {
      reflet::MorphMaterial material;
      bool unbounded{false};
      void draw(Canvas& c) override {
        if (unbounded) {
          static_cast<void>(c.backdropTexture());
          static_cast<void>(c.uiViewId());
        }
        EXPECT_TRUE(
            material.drawWidget(c, bounds_, 12, Color(255, 0, 0, 80), {.refraction_px = 8, .blur_sigma_px = 4}));
      }
    };
    std::array<Glass, 3> panels;
    StripedBackground root;
    root.bounds(0, 0, kWidth, kHeight);
    for (auto& panel : panels) {
      panel.bounds(120.25f, 60.5f, 160, 96).usesBackdrop(true);
      root.addChild(&panel);
    }
    const auto pixels = renderBackdropTree(canvas, output, compositor, root);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4);
    EXPECT_EQ(compositor.lastEpochCount(), 3);
    const auto copied = compositor.compositor().lastCopyPixels();
    // Two snapshots. The first includes the sampling halo, the second is
    // restricted to the previous glass quad's outward-rounded scissor.
    constexpr uint64_t kScissor = 163u * 99u;
    EXPECT_GT(copied, 2 * kScissor);
    EXPECT_LT(copied, 200u * 136u + kScissor);
    for (auto& panel : panels)
      panel.unbounded = true;
    const auto full = renderBackdropTree(canvas, output, compositor, root);
    EXPECT_EQ(compositor.compositor().lastCopyPixels(), 2u * kWidth * kHeight);
    ASSERT_EQ(full.size(), pixels.size());
    EXPECT_TRUE(pixels == full);
    const auto center = samplePixel(pixels, kWidth, 200, 104);
    EXPECT_GT(center.r - center.g, 100);
  }

  TEST_F(VisualRegressionTest, UnchangedSnapshotSkipsCopyAndRawViewInvalidatesIt) {
    constexpr uint16_t kSize = 128;
    Layer output;
    ASSERT_TRUE(output.initialize(kSize, kSize));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kSize, kSize, s_shaders));
    reflet::FrameCompositor compositor;
    struct Reader final : reflet::Frame {
      bool raw_write{false};
      bool unknown_read{false};
      void draw(Canvas& c) override {
        if (!usesBackdrop())
          return;
        const auto tex = c.backdropTexture(unknown_read ? Bounds{} : Bounds{12.25f, 15.75f, 48, 48});
        EXPECT_TRUE(bgfx::isValid(tex));
        if (raw_write)
          static_cast<void>(c.uiViewId());
      }
    };
    std::array<Reader, 3> readers;
    StripedBackground root;
    root.bounds(0, 0, kSize, kSize);
    for (auto& reader : readers) {
      reader.bounds(12, 15, 50, 50).usesBackdrop(true);
      root.addChild(&reader);
    }
    auto copyCount = [&]() {
      const auto pixels = renderBackdropTree(canvas, output, compositor, root);
      EXPECT_FALSE(pixels.empty());
      return compositor.compositor().lastCopyPixels();
    };
    EXPECT_EQ(copyCount(), 49u * 49u);
    readers[0].raw_write = true;
    EXPECT_EQ(copyCount(), 2u * 49u * 49u);
    readers[1].unknown_read = true;
    EXPECT_EQ(copyCount(), 49u * 49u + kSize * kSize);
    for (auto& reader : readers)
      reader.usesBackdrop(false);
    EXPECT_EQ(copyCount(), 0u);
  }

  TEST_F(VisualRegressionTest, SnapshotSeesLayerAndStretchWritesInSceneCoordinates) {
    constexpr uint16_t kSize = 256;
    Layer output;
    Layer source;
    ASSERT_TRUE(output.initialize(kSize, kSize));
    ASSERT_TRUE(source.initialize(32, 32));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kSize, kSize, s_shaders));
    canvas.beginFrame(0, 32, 32, source.framebuffer());
    canvas.color(Color(0, 255, 0, 255)).rect({0, 0, 32, 32});
    canvas.endFrame();
    bgfx::frame();
    bgfx::resetView(0);

    struct Panel final : reflet::Frame {
      bgfx::TextureHandle stretch = BGFX_INVALID_HANDLE;
      bool sample{false};
      void draw(Canvas& c) override {
        const auto tex = c.backdropTexture(bounds_);
        if (sample) {
          c.pushClip(bounds_);
          c.drawFramebufferTexture(tex, {0, 0, 256, 256});
          c.popClip();
        } else if (bgfx::isValid(stretch)) {
          c.saveLayer({160, 160, 32, 32}).color(Color(255, 0, 0, 255)).rect({160, 160, 32, 32}).restore();
          c.drawStretchedTexture(stretch, {192, 160, 32, 32}, 0, 0.3f);
        }
      }
    };
    std::array<Panel, 3> panels;
    StripedBackground root;
    root.bounds(0, 0, kSize, kSize);
    for (auto& panel : panels) {
      panel.bounds(144, 144, 96, 64).usesBackdrop(true);
      root.addChild(&panel);
    }
    panels[0].stretch = source.texture();
    panels[1].sample = true;
    reflet::FrameCompositor compositor;
    const auto pixels = renderBackdropTree(canvas, output, compositor, root);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    EXPECT_EQ(compositor.compositor().lastCopyPixels(), 96u * 64u + 64u * 32u);
    EXPECT_GT(samplePixel(pixels, kSize, 172, 176).r, 245);
    EXPECT_GT(samplePixel(pixels, kSize, 204, 176).g, 245);
  }

  TEST_F(VisualRegressionTest, NestedTargetPreservesLastReturnView) {
    Layer output;
    Layer child;
    ASSERT_TRUE(output.initialize(128, 128));
    ASSERT_TRUE(child.initialize(32, 32));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(128, 128, s_shaders));
    const auto limit = bgfx::getCaps()->limits.maxViews;
    const auto start = static_cast<bgfx::ViewId>(limit - 4u);
    canvas.beginFrame(start, 128, 128, output.framebuffer());
    ASSERT_EQ(canvas.remainingViewIds(), 2u);
    const auto view = canvas.allocateViewId();
    ASSERT_TRUE(canvas.pushRenderTarget(view, child.framebuffer(), 32, 32, {}));
    EXPECT_EQ(canvas.remainingViewIds(), 0u);
    canvas.bindLiveBackdrop(output.texture(), 128, 128, {0, 0, 128, 128});
    canvas.drawBackdropSurface({0, 0, 16, 16}, {.intensity = 8.0f});
    canvas.unbindLiveBackdrop();
    EXPECT_EQ(canvas.uiViewId(), view);
    ASSERT_TRUE(canvas.popRenderTarget());
    EXPECT_EQ(canvas.uiViewId(), view + 1);
    EXPECT_FALSE(canvas.hasViewIdOverflowed());
    canvas.endFrame();
    bgfx::frame();
    for (auto v = start; v < limit; ++v)
      bgfx::resetView(v);
  }

  TEST_F(VisualRegressionTest, BorrowedBackdropDoesNotResizeOwnedCaptureMetadata) {
    Layer output;
    ASSERT_TRUE(output.initialize(160, 160));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(160, 160, s_shaders));
    canvas.beginFrame(0, 160, 160, output.framebuffer());
    canvas.beginLiveBackdropCapture({0, 0, 32, 32}, 1).endLiveBackdropCapture();
    canvas.bindLiveBackdrop(output.texture(), 160, 160, {0, 0, 160, 160});
    canvas.unbindLiveBackdrop();
    canvas.beginLiveBackdropCapture({0, 0, 160, 160}, 1);
    canvas.color(Color(0, 255, 0, 255)).rect({0, 0, 160, 160});
    canvas.endLiveBackdropCapture();
    canvas.endFrame();
    const auto pixels = readbackTexture(canvas.liveBackdropTexture(), 160, 160, canvas.nextViewId());
    ASSERT_EQ(pixels.size(), 160u * 160u * 4);
    EXPECT_GT(samplePixel(pixels, 160, 144, 144).g, 245);
    for (bgfx::ViewId v = 0; v <= canvas.nextViewId(); ++v)
      bgfx::resetView(v);
  }

  TEST_F(VisualRegressionTest, OverlayBlursHostAndPreservesExteriorPixels) {
    constexpr uint16_t kWidth = 320;
    constexpr uint16_t kHeight = 192;
    Layer host, separate;
    ASSERT_TRUE(host.initialize(kWidth, kHeight));
    ASSERT_TRUE(separate.initialize(kWidth, kHeight));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));
    reflet::FrameCompositor compositor;
    ScopedVfxHook hook;
    struct ClippedMarker final : reflet::Frame {
      void draw(Canvas& canvas) override {
        const auto viewport = canvas.currentClip();
        canvas.pushClip(bounds_).color(Color(0, 255, 0, 255)).rect(viewport).popClip();
      }
    } marker;
    marker.bounds(80, 48, 32, 48);
    BackdropPanel panel;
    panel.bounds(64, 32, 192, 128).usesBackdrop(true);
    reflet::Frame root;
    root.bounds(0, 0, kWidth, kHeight).addChild(&marker).addChild(&panel);

    for (int mode = 0; mode < 4; ++mode) {
      SCOPED_TRACE(mode);
      const bool sampleable = (mode & 1) != 0;
      panel.legacy = (mode & 2) != 0;
      canvas.beginFrame(0, kWidth, kHeight, host.framebuffer());
      canvas.color(Color(0, 0, 255, 255)).rect(Bounds(0, 0, kWidth, kHeight));
      canvas.color(Color(255, 0, 0, 255)).rect(Bounds(0, 0, kWidth, 80));
      canvas.endFrame();
      bgfx::frame();
      bgfx::resetView(0);

      Layer& output = sampleable ? host : separate;
      const auto pixels = renderBackdropTree(canvas, output, compositor, root, host.texture(), sampleable);
      ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);
      EXPECT_EQ(compositor.lastEpochCount(), 1u);
      const auto above = samplePixel(pixels, kWidth, 160, 16);
      const auto below = samplePixel(pixels, kWidth, 160, 176);
      EXPECT_NEAR(above.r, 255, 2);
      EXPECT_NEAR(above.b, 0, 2);
      EXPECT_NEAR(below.r, 0, 2);
      EXPECT_NEAR(below.b, 255, 2);
      const auto edge = samplePixel(pixels, kWidth, 208, 80);
      EXPECT_GT(edge.r, 24);
      EXPECT_GT(edge.b, 24);
      EXPECT_NEAR(edge.g, 0, 2);
      EXPECT_GT(samplePixel(pixels, kWidth, 114, 72).g, 24);
    }
  }

  TEST_F(VisualRegressionTest, BackdropHookOutlivesCompositors) {
    constexpr uint16_t kSize = 128;
    Layer output;
    ASSERT_TRUE(output.initialize(kSize, kSize));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kSize, kSize, s_shaders));
    ScopedVfxHook hook;
    BackdropPanel panel;
    panel.bounds(16, 16, 96, 96).usesBackdrop(true);
    StripedBackground root;
    root.bounds(0, 0, kSize, kSize).addChild(&panel);

    // Use distinct pool addresses even when the allocator reuses freed memory.
    auto first = std::make_unique<reflet::FrameCompositor>();
    const auto before = renderBackdropTree(canvas, output, *first, root);
    first.reset();
    reflet::FrameCompositor second;
    const auto after = renderBackdropTree(canvas, output, second, root);
    ASSERT_EQ(before.size(), static_cast<std::size_t>(kSize) * kSize * 4u);
    ASSERT_EQ(after.size(), before.size());
    EXPECT_GT(samplePixel(before, kSize, 60, 64).r, 24);
    EXPECT_GT(samplePixel(after, kSize, 60, 64).r, 24);
    EXPECT_EQ(panel.views, 5);
  }

  TEST_F(VisualRegressionTest, DisjointBackdropsRebuildPyramidForDifferentRadii) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;
    Layer output;
    ASSERT_TRUE(output.initialize(kWidth, kHeight));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));
    reflet::FrameCompositor compositor;
    ScopedVfxHook hook;
    BackdropPanel left, right;
    left.bounds(16, 16, 96, 96).usesBackdrop(true);
    right.bounds(144, 16, 96, 96).usesBackdrop(true);
    // Both radii round to 17.5 px, but straddle a Kawase depth transition.
    left.intensity = 17.26f;
    right.intensity = 17.74f;
    StripedBackground root;
    root.bounds(0, 0, kWidth, kHeight).addChild(&left).addChild(&right);

    const auto pixels = renderBackdropTree(canvas, output, compositor, root);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);
    EXPECT_EQ(compositor.lastEpochCount(), 1u);
    EXPECT_GT(left.views, 2);
    EXPECT_GT(right.views, 2) << "The second radius must build its own pyramid";
    EXPECT_GT(samplePixel(pixels, kWidth, 60, 64).r, 24);
    EXPECT_GT(samplePixel(pixels, kWidth, 188, 64).r, 24);
  }

#endif
}  // namespace reflet::test
