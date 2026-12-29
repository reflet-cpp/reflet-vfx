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

  TEST_F(VisualRegressionTest, MixedDrawOrderMatchesImmediateC01) {
    namespace tv = reflet::test_visual;
    constexpr uint16_t kW = 160;
    constexpr uint16_t kH = 112;

    FontAtlas font_atlas;
    ASSERT_TRUE(font_atlas.initialize(reflet::test::testLatoTtf(), true, 512));
    Font font(&font_atlas, 28.0f);

    constexpr uint16_t kAtlasSz = 16;
    std::vector<uint8_t> cyan_px(static_cast<std::size_t>(kAtlasSz) * kAtlasSz * 4u, 0u);
    for (std::size_t i = 0u; i < static_cast<std::size_t>(kAtlasSz) * kAtlasSz; ++i) {
      cyan_px[i * 4u + 0u] = 0u;
      cyan_px[i * 4u + 1u] = 255u;
      cyan_px[i * 4u + 2u] = 255u;
      cyan_px[i * 4u + 3u] = 255u;
    }
    reflet::SpriteAtlas sprite_atlas;
    ASSERT_TRUE(sprite_atlas.createFromRgba(cyan_px.data(), kAtlasSz, kAtlasSz));

    reflet::ImageRegion sprite_region{};
    sprite_region.width = static_cast<float>(kAtlasSz);
    sprite_region.height = static_cast<float>(kAtlasSz);
    sprite_region.u0 = 0.0f;
    sprite_region.v0 = 0.0f;
    sprite_region.u1 = 1.0f;
    sprite_region.v1 = 1.0f;

    struct MixedState {
      Font* font{nullptr};
      reflet::ImageRegion sprite{};
      uint8_t sdf_alpha{140u};
      Color glyph_a_color{255, 255, 255, 255};
    };

    struct MixedLayerFrame final : reflet::Frame {
      int step{0};
      const MixedState* state{nullptr};

      void draw(Canvas& canvas) override {
        if (state == nullptr || state->font == nullptr) {
          return;
        }
        switch (step) {
          case 0:
            // Step 1: opaque background + glyph A.
            canvas.noBorder()
                .noShadow()
                .color(Color(20, 24, 32, 255))
                .rect(Bounds(8.0f, 8.0f, 144.0f, 96.0f));
            canvas.color(state->glyph_a_color)
                .text("H", *state->font, Bounds(18.0f, 22.0f, 44.0f, 52.0f));
            break;
          case 1:
            // Step 2: translucent SDF overlapping right across glyph A.
            canvas.noBorder()
                .noShadow()
                .color(Color(255, 40, 40, state->sdf_alpha))
                .rect(Bounds(16.0f, 18.0f, 64.0f, 64.0f));
            break;
          case 2:
            // Step 3: glyph B overlapping the translucent SDF.
            canvas.color(Color(255, 240, 0, 255))
                .text("O", *state->font, Bounds(52.0f, 22.0f, 44.0f, 52.0f));
            break;
          case 3:
            // Step 4: sprite from distinct SpriteAtlas + overlapping border rect.
            canvas.color(Color(255, 255, 255, 255))
                .image(state->sprite, Bounds(96.0f, 30.0f, 36.0f, 36.0f));
            canvas.color(Color(0, 0, 0, 0))
                .borderColor(Color(0, 255, 80, 255), 4.0f)
                .rect(Bounds(92.0f, 26.0f, 44.0f, 44.0f))
                .noBorder();
            break;
          default:
            break;
        }
      }
    };

    auto renderOneFrame = [&](Canvas& canvas, Layer& out, reflet::Frame& node, float scale) {
      const uint16_t pw = static_cast<uint16_t>(std::ceil(static_cast<float>(kW) * scale));
      const uint16_t ph = static_cast<uint16_t>(std::ceil(static_cast<float>(kH) * scale));
      EXPECT_TRUE(out.resize(pw, ph));
      bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
      canvas.beginFrame(0, pw, ph, out.framebuffer());
      canvas.setUiScale(scale);
      canvas.spriteAtlas(&sprite_atlas);
      node.renderNode(canvas);
      canvas.endFrame();
      const auto read_view = canvas.nextViewId();
      auto px = readbackTexture(out.texture(), pw, ph, read_view);
      for (bgfx::ViewId v = 0; v <= read_view; ++v) {
        bgfx::resetView(v);
      }
      return px;
    };

    auto buildTree = [](reflet::Frame& root, std::array<MixedLayerFrame, 4>& kids, const MixedState& st,
                        reflet::FrameRenderMode mode) {
      root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH)).renderMode(mode);
      for (std::size_t i = 0u; i < kids.size(); ++i) {
        kids[i].step = static_cast<int>(i);
        kids[i].state = &st;
        kids[i].bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
        root.addChild(&kids[i]);
      }
    };

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));
    Layer ref_layer;
    Layer cand_layer;
    ASSERT_TRUE(ref_layer.initialize(kW, kH));
    ASSERT_TRUE(cand_layer.initialize(kW, kH));

    MixedState state{};
    state.font = &font;
    state.sprite = sprite_region;

    reflet::Frame imm_root;
    std::array<MixedLayerFrame, 4> imm_kids;
    buildTree(imm_root, imm_kids, state, reflet::FrameRenderMode::Immediate);

    // Reference Immediate frames (initial and post-change).
    const auto ref_px_1x = renderOneFrame(canvas, ref_layer, imm_root, 1.0f);
    ASSERT_EQ(ref_px_1x.size(), static_cast<std::size_t>(kW) * kH * 4u);

    const std::array<std::pair<const char*, reflet::FrameRenderMode>, 3> modes{{
        {"RetainedVector", reflet::FrameRenderMode::RetainedVector},
        {"CachedSurface", reflet::FrameRenderMode::CachedSurface},
        {"Auto", reflet::FrameRenderMode::Auto},
    }};
    const tv::ToleranceRule exact = tv::ToleranceRule::exactZero();

    for (const auto& [label, mode] : modes) {
      SCOPED_TRACE(label);
      state.sdf_alpha = 140u;
      state.glyph_a_color = Color(255, 255, 255, 255);
      reflet::Frame cand_root;
      std::array<MixedLayerFrame, 4> cand_kids;
      buildTree(cand_root, cand_kids, state, mode);

      for (int frame = 1; frame <= 10; ++frame) {
        const auto cand_px = renderOneFrame(canvas, cand_layer, cand_root, 1.0f);
        ASSERT_EQ(cand_px.size(), ref_px_1x.size());
        if (frame == 1 || frame == 4 || frame == 10) {
          const std::string id = std::string("C01_") + label + "_frame" + std::to_string(frame);
          const auto diff = tv::compareAndSaveOnMismatch(id, ref_px_1x, cand_px, kW, kH, exact, {}, "vulkan");
          EXPECT_TRUE(diff.passed) << id << ": " << diff.failure_summary;
        }
      }

      // Post-change mutation.
      state.sdf_alpha = 210u;
      state.glyph_a_color = Color(120, 220, 255, 255);
      cand_root.redraw();
      const auto ref_post = renderOneFrame(canvas, ref_layer, imm_root, 1.0f);
      const auto cand_post = renderOneFrame(canvas, cand_layer, cand_root, 1.0f);
      const std::string post_id = std::string("C01_") + label + "_postchange";
      const auto diff_post = tv::compareAndSaveOnMismatch(post_id, ref_post, cand_post, kW, kH, exact, {}, "vulkan");
      EXPECT_TRUE(diff_post.passed) << post_id << ": " << diff_post.failure_summary;
    }

    canvas.spriteAtlas(nullptr);
    canvas.shutdown();
    cand_layer.shutdown();
    ref_layer.shutdown();
    sprite_atlas.shutdown();
    font_atlas.shutdown();
  }

  TEST_F(VisualRegressionTest, GifTextureSelectionWithContrastingAtlasC04) {
#if !__has_include(<reflet_kits/media/gif.h>) || !__has_include(<reflet_images.h>)
    GTEST_SKIP() << "Requires Reflet::Kit::Media and embedded image registry";
#else
    if constexpr (reflet::images::ImageRegistry::count() == 0u) {
      GTEST_SKIP() << "Requires embedded image assets (REFLET_EMBED_DEFAULT_IMAGES=ON)";
    } else {
      namespace tv = reflet::test_visual;
      const auto spinner = reflet::images::ImageRegistry::find("animated/spinner");
      ASSERT_NE(spinner, nullptr);
      ASSERT_NE(spinner->file, nullptr);

      reflet::GifAnimation<16> gif1;
      reflet::GifAnimation<16> gif2;
      ASSERT_TRUE(gif1.loadFromEmbedded(*spinner->file));
      ASSERT_TRUE(gif2.loadFromEmbedded(*spinner->file));
      ASSERT_GE(gif1.frameCount(), 3u);
      // Advance gif2 to frame 1 so gif1 (red) and gif2 (green) have distinct decoded pixels.
      gif2.update(gif2.currentFrame().delay_ms);
      ASSERT_TRUE(gif1.syncGpuTexture());
      ASSERT_TRUE(gif2.syncGpuTexture());
      ASSERT_TRUE(gif1.hasGpuTexture());
      ASSERT_TRUE(gif2.hasGpuTexture());

      // Contrasting global SpriteAtlas (solid magenta) must NOT hijack GIF draws.
      constexpr uint16_t kAtlasSz = 16;
      std::vector<uint8_t> magenta_px(static_cast<std::size_t>(kAtlasSz) * kAtlasSz * 4u, 0u);
      for (std::size_t i = 0u; i < static_cast<std::size_t>(kAtlasSz) * kAtlasSz; ++i) {
        magenta_px[i * 4u + 0u] = 255u;
        magenta_px[i * 4u + 1u] = 0u;
        magenta_px[i * 4u + 2u] = 255u;
        magenta_px[i * 4u + 3u] = 255u;
      }
      reflet::SpriteAtlas atlas;
      ASSERT_TRUE(atlas.createFromRgba(magenta_px.data(), kAtlasSz, kAtlasSz));

      reflet::ImageRegion sprite_reg{};
      sprite_reg.width = static_cast<float>(kAtlasSz);
      sprite_reg.height = static_cast<float>(kAtlasSz);
      sprite_reg.u0 = 0.0f;
      sprite_reg.v0 = 0.0f;
      sprite_reg.u1 = 1.0f;
      sprite_reg.v1 = 1.0f;

      constexpr uint16_t kW = 256;
      constexpr uint16_t kH = 96;
      Layer out_layer;
      ASSERT_TRUE(out_layer.initialize(kW, kH));
      Canvas canvas;
      ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));

      auto renderScene = [&]() {
        bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
        canvas.beginFrame(0, kW, kH, out_layer.framebuffer());
        canvas.spriteAtlas(&atlas);
        canvas.color(Color(255, 255, 255, 255));
        canvas.image(gif1, Bounds(16.0f, 24.0f, 48.0f, 48.0f));
        canvas.roundedImage(gif2, Bounds(76.0f, 24.0f, 48.0f, 48.0f), 10.0f);
        canvas.image(sprite_reg, Bounds(136.0f, 24.0f, 48.0f, 48.0f));
        canvas.drawTexture(gif1.texture(), Bounds(196.0f, 24.0f, 48.0f, 48.0f), false, false);
        canvas.endFrame();
        const auto read_view = canvas.nextViewId();
        auto px = readbackTexture(out_layer.texture(), kW, kH, read_view);
        for (bgfx::ViewId v = 0; v <= read_view; ++v) {
          bgfx::resetView(v);
        }
        return px;
      };

      const auto pixels = renderScene();
      ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kW) * kH * 4u);

      const auto extractPatch = [&](uint16_t ox, uint16_t oy, uint16_t pw, uint16_t ph) {
        std::vector<uint8_t> out(static_cast<std::size_t>(pw) * ph * 4u, 0u);
        for (uint16_t y = 0u; y < ph; ++y) {
          for (uint16_t x = 0u; x < pw; ++x) {
            const std::size_t src_i = (static_cast<std::size_t>(oy + y) * kW + (ox + x)) * 4u;
            const std::size_t dst_i = (static_cast<std::size_t>(y) * pw + x) * 4u;
            std::memcpy(&out[dst_i], &pixels[src_i], 4u);
          }
        }
        return out;
      };

      // Regular sprite must come from the global magenta SpriteAtlas.
      const RgbaPixel sprite_px = samplePixel(pixels, kW, 160, 48);
      EXPECT_EQ(sprite_px.r, 255u);
      EXPECT_EQ(sprite_px.g, 0u);
      EXPECT_EQ(sprite_px.b, 255u);

      // Explicit drawTexture reference must show gif1 frame 0 (red center).
      const RgbaPixel explicit_ref = samplePixel(pixels, kW, 220, 48);
      EXPECT_EQ(explicit_ref.r, 255u);
      EXPECT_EQ(explicit_ref.g, 0u);
      EXPECT_EQ(explicit_ref.b, 0u);

      // Canvas::image(gif1) center must match gif1 decoded frame 0 AND explicit drawTexture patch.
      const auto gif1_decoded = gif1.currentFrame().rgba;
      const std::size_t center_off = (12u * 24u + 12u) * 4u;
      const RgbaPixel gif1_px = samplePixel(pixels, kW, 40, 48);
      EXPECT_EQ(gif1_px.r, gif1_decoded[center_off + 0u]);
      EXPECT_EQ(gif1_px.g, gif1_decoded[center_off + 1u]);
      EXPECT_EQ(gif1_px.b, gif1_decoded[center_off + 2u]);

      const auto gif1_patch = extractPatch(28u, 36u, 24u, 24u);
      const auto ref_patch = extractPatch(208u, 36u, 24u, 24u);
      const auto diff_gif1 = tv::compareAndSaveOnMismatch("C04_Gif1_vs_DrawTexture", ref_patch, gif1_patch, 24u, 24u,
                                                          tv::ToleranceRule::alphaEdge(), {}, "vulkan");
      EXPECT_TRUE(diff_gif1.passed) << diff_gif1.failure_summary;

      // Canvas::roundedImage(gif2) center must match gif2 decoded frame 1 (green), NOT magenta atlas.
      const auto gif2_decoded = gif2.currentFrame().rgba;
      const RgbaPixel gif2_px = samplePixel(pixels, kW, 100, 48);
      EXPECT_EQ(gif2_px.r, gif2_decoded[center_off + 0u]);
      EXPECT_EQ(gif2_px.g, gif2_decoded[center_off + 1u]);
      EXPECT_EQ(gif2_px.b, gif2_decoded[center_off + 2u]);

      // Advance gif1 to frame 2 (blue) and verify updated GPU texture selection.
      gif1.update(gif1.currentFrame().delay_ms);
      gif1.update(gif1.currentFrame().delay_ms);
      ASSERT_TRUE(gif1.syncGpuTexture());
      const auto pixels_f2 = renderScene();
      ASSERT_EQ(pixels_f2.size(), static_cast<std::size_t>(kW) * kH * 4u);
      const auto gif1_f2_decoded = gif1.currentFrame().rgba;
      const RgbaPixel gif1_f2_px = samplePixel(pixels_f2, kW, 40, 48);
      EXPECT_EQ(gif1_f2_px.r, gif1_f2_decoded[center_off + 0u]);
      EXPECT_EQ(gif1_f2_px.g, gif1_f2_decoded[center_off + 1u]);
      EXPECT_EQ(gif1_f2_px.b, gif1_f2_decoded[center_off + 2u]);

      canvas.spriteAtlas(nullptr);
      canvas.shutdown();
      out_layer.shutdown();
      atlas.shutdown();
      gif2.clear();
      gif1.clear();
    }
#endif
  }

#if REFLET_HAS_BLIT

  TEST_F(VisualRegressionTest, RetainedReplayNarrowWriteBoundsC08) {
    namespace tv = reflet::test_visual;
    constexpr uint16_t kW = 320;
    constexpr uint16_t kH = 160;

    struct RetainedPanel final : reflet::Frame {
      reflet::RetainedBatch* batch{nullptr};
      Color fill{240, 80, 60, 255};
      float shadow_spread{6.0f};
      float border_w{2.0f};
      void draw(Canvas& c) override {
        if (batch == nullptr || !batch->isUploaded()) {
          return;
        }
        (void)batch->submit(c, Bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH)), 0.0f, 0.0f);
      }
    };

    struct BgFrame final : reflet::Frame {
      void draw(Canvas& c) override {
        c.noBorder().noShadow().color(Color(16, 20, 28, 255)).rect(bounds_);
      }
    };

    struct BackdropPanel final : reflet::Frame {
      void draw(Canvas& c) override {
        c.noBorder().noShadow().color(Color(255, 255, 255, 24)).rect(bounds_);
      }
    };

    Layer cand_layer;
    ASSERT_TRUE(cand_layer.initialize(kW, kH));
    Layer ref_layer;
    ASSERT_TRUE(ref_layer.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));

    // Far-left retained widget (well outside right-half backdrop panel ROI).
    reflet::RetainedBatch far_batch;
    ASSERT_TRUE(far_batch.initialize(4u, 0u, s_shaders));
    reflet::SdfInstance far_shape{};
    far_shape.rect[0] = 16.0f;
    far_shape.rect[1] = 24.0f;
    far_shape.rect[2] = 32.0f;
    far_shape.rect[3] = 32.0f;
    far_shape.fill_color = Color(240, 80, 60, 255).value;
    far_shape.border_width = 2.0f;
    far_shape.border_color = Color(255, 220, 80, 255).value;
    far_shape.shadow_spread = 6.0f;
    far_shape.shadow_color = Color(0, 0, 0, 128).value;
    ASSERT_TRUE(far_batch.upload(std::span<const reflet::SdfInstance>{&far_shape, 1u}));

    reflet::Frame root;
    root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    BgFrame bg;
    bg.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    RetainedPanel far_widget;
    far_widget.batch = &far_batch;
    far_widget.bounds(8.0f, 16.0f, 48.0f, 48.0f);
    BackdropPanel panel;
    panel.bounds(180.0f, 20.0f, 100.0f, 80.0f).usesBackdrop(true);
    root.addChild(&bg).addChild(&far_widget).addChild(&panel);

    reflet::FrameCompositor compositor;
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x10141cffu, 1.0f, 0);
    (void)renderBackdropTree(canvas, cand_layer, compositor, root);
    const Bounds narrow_write = far_batch.lastRecordedWriteBounds();
    EXPECT_GT(narrow_write.width, 0.0f);
    EXPECT_LT(narrow_write.width, static_cast<float>(kW));
    EXPECT_LT(narrow_write.height, static_cast<float>(kH));
    EXPECT_LT(narrow_write.right(), 180.0f);

    // Frame 2: only the far-left retained widget repaints -> backdrop panel must copy 0 pixels.
    ASSERT_TRUE(far_batch.patchShapeColor(0u, Color(40, 220, 120, 255)));
    far_widget.redraw();
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x10141cffu, 1.0f, 0);
    (void)renderBackdropTree(canvas, cand_layer, compositor, root);
    EXPECT_EQ(compositor.compositor().lastStats().snapshot_copy_pixels, 0u);

    // Overlapping case: retained widget overlapping backdrop panel matches immediate full-copy ground truth.
    reflet::RetainedBatch overlap_batch;
    ASSERT_TRUE(overlap_batch.initialize(4u, 0u, s_shaders));
    reflet::SdfInstance ov_shape = far_shape;
    ov_shape.rect[0] = 168.0f;
    ov_shape.rect[1] = 36.0f;
    ov_shape.rect[2] = 48.0f;
    ov_shape.rect[3] = 48.0f;
    ASSERT_TRUE(overlap_batch.upload(std::span<const reflet::SdfInstance>{&ov_shape, 1u}));

    struct ImmediatePanel final : reflet::Frame {
      reflet::SdfInstance shape{};
      void draw(Canvas& c) override {
        c.color(Color(shape.fill_color))
            .borderColor(Color(shape.border_color), shape.border_width)
            .shadow(shape.shadow_spread, Color(shape.shadow_color))
            .rect(Bounds(shape.rect[0], shape.rect[1], shape.rect[2], shape.rect[3]));
      }
    };

    reflet::Frame cand_root;
    cand_root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    BgFrame cand_bg;
    cand_bg.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    RetainedPanel ov_ret;
    ov_ret.batch = &overlap_batch;
    ov_ret.bounds(156.0f, 24.0f, 72.0f, 72.0f);
    BackdropPanel cand_panel;
    cand_panel.bounds(180.0f, 20.0f, 100.0f, 80.0f).usesBackdrop(true);
    cand_root.addChild(&cand_bg).addChild(&ov_ret).addChild(&cand_panel);

    reflet::Frame ref_root;
    ref_root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    BgFrame ref_bg;
    ref_bg.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    ImmediatePanel ov_imm;
    ov_imm.shape = ov_shape;
    ov_imm.bounds(156.0f, 24.0f, 72.0f, 72.0f);
    BackdropPanel ref_panel;
    ref_panel.bounds(180.0f, 20.0f, 100.0f, 80.0f).usesBackdrop(true);
    ref_root.addChild(&ref_bg).addChild(&ov_imm).addChild(&ref_panel);

    reflet::FrameCompositor ref_comp;
    reflet::FrameCompositor cand_comp;
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x10141cffu, 1.0f, 0);
    const auto cand_px = renderBackdropTree(canvas, cand_layer, cand_comp, cand_root);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x10141cffu, 1.0f, 0);
    const auto ref_px = renderBackdropTree(canvas, ref_layer, ref_comp, ref_root);

    const auto diff = tv::compareAndSaveOnMismatch("C08_RetainedOverlapWriteBounds", ref_px, cand_px, kW, kH,
                                                   tv::ToleranceRule::exactZero(), {}, "vulkan");
    EXPECT_TRUE(diff.passed) << diff.failure_summary;

    overlap_batch.shutdown();
    far_batch.shutdown();
    canvas.shutdown();
    ref_layer.shutdown();
    cand_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, SoakResizeScrollReregisterDetachResetT05) {
    struct SolidBg final : reflet::Frame {
      void draw(reflet::Canvas& c) override {
        c.color(Color(24, 32, 48, 255)).rect(bounds());
        c.color(Color(220, 120, 40, 255)).rect(Bounds(bounds().x + 20.0f, bounds().y + 20.0f, 80.0f, 80.0f));
      }
    };
    struct GlassCard final : reflet::Frame {
      void draw(reflet::Canvas& c) override {
        c.drawBackdropSurface(bounds(), reflet::BackdropSurfaceOptions{.radii = reflet::CornerRadii(8.0f),
                                                                       .intensity = 10.0f,
                                                                       .tint = Color(255, 255, 255, 24)});
      }
    };

    reflet::Canvas canvas;
    ASSERT_TRUE(canvas.initialize(512u, 320u, s_shaders));
    reflet::FrameCompositor fc;
    constexpr std::array<std::pair<uint16_t, uint16_t>, 4> kSizes{{
        {320u, 192u}, {512u, 320u}, {333u, 197u}, {320u, 192u},
    }};
    std::size_t max_peak = 0u;
    const bool was_vfx_registered = reflet::kit::vfx::isVfxKitRegistered();
    if (!was_vfx_registered) {
      reflet::kit::vfx::registerVfxKit();
    }

    for (std::size_t step = 0u; step < kSizes.size(); ++step) {
      const auto [w, h] = kSizes[step];
      reflet::Layer out;
      ASSERT_TRUE(out.initialize(w, h));
      SolidBg bg;
      GlassCard card;
      reflet::Frame root;
      bg.bounds(0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h));
      const float sx = static_cast<float>((step * 17u) % 40u);
      card.bounds(32.0f + sx, 28.0f, 120.0f, 90.0f).usesBackdrop(true);
      root.bounds(0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h)).addChild(&bg).addChild(&card);

      if (step == 1u) {
        reflet::kit::vfx::unregisterVfxKit();
        reflet::kit::vfx::registerVfxKit();
      }
      if (step == 2u) {
        fc.compositor().shutdown();
      }

      // Warm up resources for the current viewport size before zero-alloc steady-state frames.
      canvas.beginFrame(0u, w, h, out.framebuffer());
      fc.renderTree(canvas, root);
      canvas.endFrame();
      bgfx::frame();
      for (bgfx::ViewId rv = 0u; rv < 16u; ++rv) {
        bgfx::resetView(rv);
      }
      ASSERT_EQ(fc.compositor().targetPool()->activeCount(), 0u);

      {
        SCOPED_ZERO_ALLOC_GUARD();
        for (int f = 0; f < 3; ++f) {
          canvas.beginFrame(0u, w, h, out.framebuffer());
          fc.renderTree(canvas, root);
          canvas.endFrame();
          bgfx::frame();
          for (bgfx::ViewId rv = 0u; rv < 16u; ++rv) {
            bgfx::resetView(rv);
          }
          EXPECT_EQ(fc.compositor().targetPool()->activeCount(), 0u);
        }
      }
      max_peak = std::max(max_peak, fc.compositor().targetPool()->peakActiveCount());
      bgfx::frame();
      out.shutdown();
    }

    EXPECT_LE(max_peak, fc.compositor().targetPool()->capacity());
    fc.compositor().shutdown();
    canvas.shutdown();
    if (!was_vfx_registered) {
      reflet::kit::vfx::unregisterVfxKit();
    }
  }

  TEST_F(VisualRegressionTest, ViewportMatrixAndOverflowT03) {
    struct SceneBg final : reflet::Frame {
      void draw(reflet::Canvas& c) override {
        c.color(Color(16, 28, 52, 255)).rect(bounds());
        c.color(Color(240, 80, 40, 255)).rect(Bounds(bounds().x, bounds().y, bounds().width * 0.5f, bounds().height));
      }
    };
    struct BlurBox final : reflet::Frame {
      void draw(reflet::Canvas& c) override {
        c.drawBackdropSurface(bounds(), reflet::BackdropSurfaceOptions{.radii = reflet::CornerRadii(6.0f),
                                                                       .intensity = 8.0f,
                                                                       .tint = Color(255, 255, 255, 16)});
      }
    };

    struct CaseSpec {
      uint16_t w;
      uint16_t h;
      float dpi;
      int panels;
    };
    constexpr std::array<CaseSpec, 5> kCases{{
        {128u, 128u, 1.0f, 2},
        {333u, 197u, 1.0f, 2},
        {320u, 192u, 1.25f, 2},
        {320u, 192u, 2.0f, 2},
        {320u, 192u, 1.0f, 17},
    }};

    reflet::Canvas canvas;
    ASSERT_TRUE(canvas.initialize(333u, 197u, s_shaders));
    reflet::FrameCompositor fc;

    for (const CaseSpec& tc : kCases) {
      reflet::Layer out;
      ASSERT_TRUE(out.initialize(tc.w, tc.h));
      const float lw = static_cast<float>(tc.w) / tc.dpi;
      const float lh = static_cast<float>(tc.h) / tc.dpi;

      SceneBg bg;
      bg.bounds(0.0f, 0.0f, lw, lh);
      std::vector<BlurBox> boxes(static_cast<std::size_t>(tc.panels));
      reflet::Frame root;
      root.bounds(0.0f, 0.0f, lw, lh).addChild(&bg);
      for (int i = 0; i < tc.panels; ++i) {
        auto& box = boxes[static_cast<std::size_t>(i)];
        const float bw = std::max(24.0f, lw * 0.35f);
        const float bh = std::max(24.0f, lh * 0.35f);
        const float bx = (tc.panels > 16) ? (10.0f + static_cast<float>(i) * 4.0f)
                         : (i == 0)       ? 0.0f
                         : (i == 1)       ? std::max(0.0f, lw - bw)
                                          : static_cast<float>((i * 7) % std::max(1, static_cast<int>(lw - bw)));
        const float by = (tc.panels > 16) ? (10.0f + static_cast<float>(i) * 3.0f)
                         : (i == 0)       ? 0.0f
                         : (i == 1)       ? std::max(0.0f, lh - bh)
                                          : static_cast<float>((i * 5) % std::max(1, static_cast<int>(lh - bh)));
        box.bounds(bx, by, bw, bh).usesBackdrop(true);
        root.addChild(&box);
      }

      bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
      canvas.setUiScale(tc.dpi);
      canvas.beginFrame(0u, tc.w, tc.h, out.framebuffer());
      fc.renderTree(canvas, root);
      canvas.endFrame();
      const auto px = readbackTexture(out.texture(), tc.w, tc.h, 240u);
      for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
        bgfx::resetView(rv);
      }

      if (tc.panels > 16) {
        EXPECT_TRUE(fc.lastOverflowed());
      }
      // Verify output contains real rendered pixels (neither blank nor cleared black).
      const auto left = samplePixel(px, tc.w, tc.w / 6, tc.h / 2);
      const auto right = samplePixel(px, tc.w, (tc.w * 5) / 6, tc.h / 2);
      EXPECT_GT(static_cast<int>(left.r) + left.g + left.b, 20)
          << "w=" << tc.w << " h=" << tc.h << " dpi=" << tc.dpi << " panels=" << tc.panels
          << " epochs=" << static_cast<int>(fc.lastEpochCount()) << " ovf=" << fc.lastOverflowed()
          << " view_ovf=" << canvas.hasViewIdOverflowed() << " rgba=(" << int(left.r) << "," << int(left.g) << ","
          << int(left.b) << "," << int(left.a) << ")";
      EXPECT_GT(static_cast<int>(right.r) + right.g + right.b, 20)
          << "w=" << tc.w << " h=" << tc.h << " dpi=" << tc.dpi << " panels=" << tc.panels
          << " epochs=" << static_cast<int>(fc.lastEpochCount()) << " ovf=" << fc.lastOverflowed()
          << " view_ovf=" << canvas.hasViewIdOverflowed() << " rgba=(" << int(right.r) << "," << int(right.g) << ","
          << int(right.b) << "," << int(right.a) << ")";
      EXPECT_EQ(fc.compositor().targetPool()->activeCount(), 0u);
      out.shutdown();
    }

    canvas.setUiScale(1.0f);
    fc.compositor().shutdown();
    canvas.shutdown();
  }

#endif
}  // namespace reflet::test
