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

  TEST_F(VisualRegressionTest, LayerCompositeAndTintPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    Layer src_layer;
    ASSERT_TRUE(src_layer.initialize(kWidth, kHeight));
    Layer dst_layer;
    ASSERT_TRUE(dst_layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, src_layer.framebuffer());
    canvas.color(Color(255, 255, 255, 255)).rect(Bounds(48.0f, 24.0f, 160.0f, 80.0f));
    canvas.endFrame();

    const Bounds full_dest(0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight));
    const reflet::Mat4 mvp = reflet::buildModelViewProj(full_dest, reflet::Transform3D{}, static_cast<float>(kWidth),
                                                        static_cast<float>(kHeight));
    const bool flip_y = bgfx::getCaps() ? bgfx::getCaps()->originBottomLeft : false;

    bgfx::setViewClear(1, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(1, kWidth, kHeight, dst_layer.framebuffer());
    canvas.compositeTexture(src_layer.texture(), full_dest, mvp, 1.0f, Color(255, 100, 50, 255),
                            reflet::CornerRadii(0.0f), 1.0f, 1.0f, 0.0f, 0.0f, BGFX_INVALID_HANDLE, 0.0f, flip_y);
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(dst_layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    const RgbaPixel tinted = samplePixel(pixels, kWidth, 128, 64);
    EXPECT_GT(tinted.r, 200);
    EXPECT_NEAR(tinted.g, 100, 12);
    EXPECT_NEAR(tinted.b, 50, 12);

    canvas.shutdown();
    dst_layer.shutdown();
    src_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, Frame3DPerspectiveCompositePixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    Layer src_layer;
    ASSERT_TRUE(src_layer.initialize(kWidth, kHeight));
    Layer dst_layer;
    ASSERT_TRUE(dst_layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    const Bounds card_bounds(64.0f, 24.0f, 128.0f, 80.0f);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, src_layer.framebuffer());
    canvas.color(Color(255, 80, 40, 255)).roundedRect(card_bounds, 8.0f);
    canvas.endFrame();

    reflet::Transform3D t{};
    t.rx = 0.16f;
    t.ry = -0.09f;
    t.perspective = 720.0f;
    t.updateIdentityFlag();

    const reflet::Mat4 mvp =
        reflet::buildModelViewProj(card_bounds, t, static_cast<float>(kWidth), static_cast<float>(kHeight));
    const bool flip_y = bgfx::getCaps() ? bgfx::getCaps()->originBottomLeft : false;

    bgfx::setViewClear(1, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(1, kWidth, kHeight, dst_layer.framebuffer());
    canvas.compositeTexture(src_layer.texture(), card_bounds, mvp, 1.0f, Color(255, 255, 255, 255),
                            reflet::CornerRadii(8.0f), 1.0f, 1.0f, 0.0f, 0.0f, BGFX_INVALID_HANDLE, 0.0f, flip_y);
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(dst_layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    const RgbaPixel center = samplePixel(pixels, kWidth, 128, 64);
    EXPECT_GT(center.r, 200);
    EXPECT_LT(center.b, 80);

    const RgbaPixel outside = samplePixel(pixels, kWidth, 10, 10);
    EXPECT_EQ(outside.a, 0);

    canvas.shutdown();
    dst_layer.shutdown();
    src_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, FrameWidget3DRetainedAndBlurPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    class CardFrame final : public reflet::Frame {
     public:
      void draw(reflet::Canvas& canvas) override {
        canvas.color(Color(255, 60, 30, 255)).roundedRect(bounds_, 8.0f);
      }
    };

    Layer out_layer;
    ASSERT_TRUE(out_layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    reflet::Frame root;
    root.bounds(0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight));

    CardFrame card;
    card.bounds(80.0f, 24.0f, 96.0f, 80.0f);
    card.rotateX(0.16f).rotateY(-0.09f).perspective(720.0f).cornerClip(8.0f).renderMode(
        reflet::FrameRenderMode::RetainedVector);
    root.addChild(&card);

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, out_layer.framebuffer());
    root.draw(canvas);
    root.drawChildren(canvas);
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(out_layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    const RgbaPixel center = samplePixel(pixels, kWidth, 128, 64);
    EXPECT_GT(center.r, 200);
    const RgbaPixel outside = samplePixel(pixels, kWidth, 10, 10);
    EXPECT_EQ(outside.a, 0);

    // Now enable Blur post-effect on the same 3D card
    reflet::Blur blur(6.0f);
    card.postEffect(&blur);

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, out_layer.framebuffer());
    root.draw(canvas);
    root.drawChildren(canvas);
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> blur_pixels = readbackTexture(out_layer.texture(), kWidth, kHeight);
    ASSERT_EQ(blur_pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);
    const RgbaPixel blur_center = samplePixel(blur_pixels, kWidth, 128, 64);
    EXPECT_GT(blur_center.r, 100);
    const RgbaPixel blur_outside = samplePixel(blur_pixels, kWidth, 10, 10);
    EXPECT_EQ(blur_outside.a, 0);

    blur.shutdown();
    bgfx::resetView(0);
    canvas.shutdown();
    out_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, RenderGraphNodesPixels) {
    static constexpr uint16_t kW = 128;
    static constexpr uint16_t kH = 128;

    // Upload a bright test texture (orange core + blue border)
    std::vector<uint8_t> src_px(static_cast<std::size_t>(kW) * kH * 4u, 0u);
    for (uint16_t y = 0; y < kH; ++y) {
      for (uint16_t x = 0; x < kW; ++x) {
        const float dx = (static_cast<float>(x) - 64.0f) / 32.0f;
        const float dy = (static_cast<float>(y) - 64.0f) / 32.0f;
        const bool core = (dx * dx + dy * dy) < 1.0f;
        const std::size_t i = (static_cast<std::size_t>(y) * kW + x) * 4u;
        src_px[i + 0u] = core ? 255u : 28u;
        src_px[i + 1u] = core ? 160u : 56u;
        src_px[i + 2u] = core ? 80u : 120u;
        src_px[i + 3u] = 255u;
      }
    }
    Texture src_tex;
    ASSERT_TRUE(src_tex.create2D(kW, kH, false, 1, bgfx::TextureFormat::RGBA8,
                                 BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
                                 bgfx::copy(src_px.data(), static_cast<uint32_t>(src_px.size()))));

    auto verifyNonBlack = [&](const char* label, bgfx::TextureHandle tex, uint16_t tw = 128, uint16_t th = 128) {
      ASSERT_TRUE(bgfx::isValid(tex)) << label << " returned invalid texture";
      const auto px = readbackTexture(tex, tw, th);
      ASSERT_EQ(px.size(), static_cast<std::size_t>(tw) * th * 4u) << label << " readback failed";
      const RgbaPixel c = samplePixel(px, tw, tw / 2u, th / 2u);
      const RgbaPixel corner = samplePixel(px, tw, tw > 16u ? 8u : 0u, th > 16u ? 8u : 0u);
      EXPECT_GT(c.a, 0u) << label << " center alpha=0 (r=" << int(c.r) << " g=" << int(c.g) << " b=" << int(c.b) << ")";
      EXPECT_GT(static_cast<int>(c.r) + static_cast<int>(c.g) + static_cast<int>(c.b), 20)
          << label << " center too dark (r=" << int(c.r) << " g=" << int(c.g) << " b=" << int(c.b) << " a=" << int(c.a)
          << ")";
      EXPECT_GT(corner.a, 0u) << label << " corner alpha=0 (r=" << int(corner.r) << " g=" << int(corner.g)
                              << " b=" << int(corner.b) << ")";
    };

    reflet::Downsampler ds;
    reflet::Upsampler us;
    reflet::Bloom bloom;
    reflet::CasSharpen cas;
    reflet::AutoExposure auto_exp;
    reflet::ToneMapper tone;
    reflet::GlassMaterial glass;
    reflet::FrameInterpolator interp;

    ASSERT_TRUE(ds.prepare(*s_shaders, kW, kH, 2));
    ASSERT_TRUE(us.prepare(*s_shaders, kW, kH, 2));
    ASSERT_TRUE(bloom.prepare(*s_shaders, kW, kH, 3, 0.35f, 0.4f));
    ASSERT_TRUE(cas.prepare(*s_shaders, kW, kH, 0.5f));
    ASSERT_TRUE(auto_exp.prepare(*s_shaders, kW, kH));
    ASSERT_TRUE(tone.prepare(*s_shaders, kW, kH, reflet::ToneMapMode::KhronosPbrNeutral));
    reflet::GlassOptions gopt{};
    gopt.style = reflet::GlassStyle::LiquidGlass;
    ASSERT_TRUE(glass.prepare(*s_shaders, kW, kH, gopt));
    ASSERT_TRUE(interp.prepare(*s_shaders, kW, kH, reflet::FrameGenMode::Blend));

    // Individual nodes on real OpenGL GPU
    bgfx::TextureHandle ds_out = ds.process(0, src_tex.handle());
    bgfx::frame();
    verifyNonBlack("Downsampler", ds_out, ds.width(), ds.height());

    bgfx::TextureHandle us_out = us.processSingle(0, ds_out, ds.width(), ds.height());
    bgfx::frame();
    verifyNonBlack("Upsampler", us_out);

    bgfx::TextureHandle bloom_out = bloom.process(0, src_tex.handle());
    bgfx::frame();
    verifyNonBlack("Bloom", bloom_out);

    bgfx::TextureHandle cas_out = cas.process(0, src_tex.handle());
    bgfx::frame();
    verifyNonBlack("CasSharpen", cas_out);

    bgfx::TextureHandle exp_out = auto_exp.process(0, src_tex.handle(), 1.0f / 60.0f);
    bgfx::frame();
    ASSERT_TRUE(bgfx::isValid(exp_out));

    bgfx::TextureHandle tone_out = tone.process(0, src_tex.handle(), exp_out);
    bgfx::frame();
    verifyNonBlack("ToneMapper(Khronos+AutoExp)", tone_out);

    bgfx::TextureHandle glass_out = glass.process(0, src_tex.handle(), Bounds{0.0f, 0.0f, float(kW), float(kH)});
    bgfx::frame();
    verifyNonBlack("GlassMaterial", glass_out);

    reflet::TemporalPacer pacer;
    pacer.setUpdateIntervalFrames(1);
    interp.setPacer(&pacer);
    bgfx::TextureHandle interp_out = interp.generatePaced(0, src_tex.handle(), pacer);
    bgfx::frame();
    verifyNonBlack("FrameInterpolator", interp_out);

    // Full RenderGraph<10> chain
    reflet::RenderGraph<10> graph;
    const int8_t n_ds = graph.addNode(ds);
    const int8_t n_us = graph.addNode(us, n_ds);
    const int8_t n_bl = graph.addNode(bloom, n_us);
    const int8_t n_cs = graph.addNode(cas, n_bl);
    const int8_t n_ex = graph.addNode(auto_exp, n_cs);
    const int8_t n_tm = graph.addNode(tone, n_cs, n_ex);
    const int8_t n_gl = graph.addNode(glass, n_tm);
    graph.addNode(interp, n_gl);
    graph.compile();

    bgfx::ViewId v = 0;
    const bgfx::TextureHandle rg_out = graph.execute(v, src_tex.handle(), 1.0f / 60.0f);
    bgfx::frame();
    verifyNonBlack("RenderGraph<10>", rg_out);
  }

  TEST_F(VisualRegressionTest, StaleViewScissorResetPixels) {
    constexpr uint16_t kW = 128;
    constexpr uint16_t kH = 128;

    Layer out_layer;
    ASSERT_TRUE(out_layer.initialize(kW, kH));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders, nullptr));

    // Simulate a previous pass leaving a tiny view scissor on view 0.
    bgfx::setViewScissor(0, 0, 0, 16, 16);

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kW, kH, out_layer.framebuffer());
    canvas.color(Color(255, 113, 57, 255)).rect(Bounds{0.0f, 0.0f, float(kW), float(kH)});
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> px = readbackTexture(out_layer.texture(), kW, kH);
    ASSERT_EQ(px.size(), static_cast<std::size_t>(kW) * kH * 4u);
    const RgbaPixel outside_stale_scissor = samplePixel(px, kW, 96, 96);
    EXPECT_GT(outside_stale_scissor.r, 200u);
    EXPECT_EQ(outside_stale_scissor.a, 255u);

    bgfx::resetView(0);
    canvas.shutdown();
    out_layer.shutdown();
  }

  TEST(VisualReferenceHarnessSelfTest, CatchesInjectedDefectsAndToleranceBoundaries) {
    namespace tv = reflet::test_visual;
    constexpr uint16_t kW = 16;
    constexpr uint16_t kH = 12;
    const std::size_t kPixels = static_cast<std::size_t>(kW) * kH;
    std::vector<uint8_t> ref(kPixels * 4u, 0u);
    for (std::size_t i = 0u; i < kPixels; ++i) {
      ref[i * 4u + 0u] = 40u;
      ref[i * 4u + 1u] = 80u;
      ref[i * 4u + 2u] = 120u;
      ref[i * 4u + 3u] = 255u;
    }

    // 1. Exact identical buffers must pass exactZero without writing artifacts.
    const std::filesystem::path pass_root =
        std::filesystem::temp_directory_path() / "reflet_visual_harness_selftest_pass";
    std::error_code ec;
    std::filesystem::remove_all(pass_root, ec);
    tv::DiffReport pass_report = tv::compareRgbaBuffers(ref, ref, kW, kH, tv::ToleranceRule::exactZero());
    EXPECT_TRUE(pass_report.passed);
    EXPECT_EQ(pass_report.failing_pixels, 0u);
    EXPECT_FALSE(tv::writeMismatchArtifacts("ShouldNotExist", ref, ref, pass_report, tv::ToleranceRule::exactZero(),
                                            "synthetic", pass_root));
    EXPECT_FALSE(std::filesystem::exists(pass_root));

    // 2. Single-pixel +3 red defect must fail both shiftedRoi and exactZero at exact (7, 5).
    std::vector<uint8_t> defect_r = ref;
    constexpr uint16_t kDx = 7u;
    constexpr uint16_t kDy = 5u;
    defect_r[(static_cast<std::size_t>(kDy) * kW + kDx) * 4u + 0u] += 3u;
    tv::DiffReport report_r = tv::compareRgbaBuffers(ref, defect_r, kW, kH, tv::ToleranceRule::shiftedRoi());
    EXPECT_FALSE(report_r.passed);
    EXPECT_EQ(report_r.failing_pixels, 1u);
    EXPECT_EQ(report_r.max_x, kDx);
    EXPECT_EQ(report_r.max_y, kDy);
    EXPECT_EQ(report_r.max_r, 3u);
    EXPECT_EQ(report_r.max_g, 0u);
    EXPECT_EQ(report_r.max_b, 0u);
    EXPECT_EQ(report_r.max_a, 0u);

    // 3. Alpha-only +1 error on an exterior mask pixel must fail even when RGB is identical.
    std::vector<uint8_t> defect_ext_a = ref;
    std::vector<uint8_t> masks(kPixels, tv::kRegionNone);
    const std::size_t ext_idx = static_cast<std::size_t>(3u) * kW + 2u;
    masks[ext_idx] = tv::kRegionExterior;
    defect_ext_a[ext_idx * 4u + 3u] -= 1u;
    const tv::DiffReport report_ext =
        tv::compareRgbaBuffers(ref, defect_ext_a, kW, kH, tv::ToleranceRule::shiftedRoi(), masks);
    EXPECT_FALSE(report_ext.passed);
    EXPECT_EQ(report_ext.exterior_failures, 1u);
    EXPECT_EQ(report_ext.max_a, 1u);
    EXPECT_EQ(report_ext.max_x, 2u);
    EXPECT_EQ(report_ext.max_y, 3u);

    // 4. Swapped draw order (translucent red SDF over white glyph vs under white glyph).
    std::vector<uint8_t> order_ref = ref;
    std::vector<uint8_t> order_cand = ref;
    const std::size_t ord_idx = (static_cast<std::size_t>(6u) * kW + 8u) * 4u;
    // Reference: glyph (white) first, translucent red (a=0.5) on top -> pinkish (255, 128, 128, 255).
    order_ref[ord_idx + 0u] = 255u;
    order_ref[ord_idx + 1u] = 128u;
    order_ref[ord_idx + 2u] = 128u;
    // Candidate: translucent red first, white glyph on top -> pure white (255, 255, 255, 255).
    order_cand[ord_idx + 0u] = 255u;
    order_cand[ord_idx + 1u] = 255u;
    order_cand[ord_idx + 2u] = 255u;
    const tv::DiffReport report_order =
        tv::compareRgbaBuffers(order_ref, order_cand, kW, kH, tv::ToleranceRule::shiftedRoi());
    EXPECT_FALSE(report_order.passed);
    EXPECT_EQ(report_order.max_x, 8u);
    EXPECT_EQ(report_order.max_y, 6u);
    EXPECT_EQ(report_order.max_g, 127u);

    // 5. +2/255 interior delta passes shiftedRoi() and fails exactZero().
    std::vector<uint8_t> delta2 = ref;
    delta2[(static_cast<std::size_t>(4u) * kW + 4u) * 4u + 1u] += 2u;
    EXPECT_TRUE(tv::compareRgbaBuffers(ref, delta2, kW, kH, tv::ToleranceRule::shiftedRoi()).passed);
    EXPECT_FALSE(tv::compareRgbaBuffers(ref, delta2, kW, kH, tv::ToleranceRule::exactZero()).passed);

    // 6. Mismatch artifact export must create all 4 files with max-error coordinates.
    const std::filesystem::path fail_root =
        std::filesystem::temp_directory_path() / "reflet_visual_harness_selftest_fail";
    std::filesystem::remove_all(fail_root, ec);
    ASSERT_TRUE(tv::writeMismatchArtifacts("InjectedRedShift", ref, defect_r, report_r, tv::ToleranceRule::shiftedRoi(),
                                           "synthetic", fail_root));
    const std::filesystem::path dir = fail_root / "InjectedRedShift";
    EXPECT_TRUE(std::filesystem::exists(dir / "reference.ppm"));
    EXPECT_TRUE(std::filesystem::exists(dir / "candidate.ppm"));
    EXPECT_TRUE(std::filesystem::exists(dir / "diff_amplified.ppm"));
    EXPECT_TRUE(std::filesystem::exists(dir / "meta.txt"));
    std::ifstream meta_in(dir / "meta.txt");
    const std::string meta_text((std::istreambuf_iterator<char>(meta_in)), std::istreambuf_iterator<char>());
    EXPECT_NE(meta_text.find("max_pos=(7, 5)"), std::string::npos);
    EXPECT_NE(meta_text.find("max_r=3"), std::string::npos);
    std::filesystem::remove_all(fail_root, ec);
  }

  TEST_F(VisualRegressionTest, RenderGraphOutputSwitchPixelsG01) {
    constexpr uint16_t kW = 64;
    constexpr uint16_t kH = 64;
    Layer src_layer;
    Layer red_layer;
    Layer blue_layer;
    ASSERT_TRUE(src_layer.initialize(kW, kH));
    ASSERT_TRUE(red_layer.initialize(kW, kH));
    ASSERT_TRUE(blue_layer.initialize(kW, kH));

    bgfx::setViewFrameBuffer(0, src_layer.framebuffer());
    bgfx::setViewRect(0, 0, 0, kW, kH);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    bgfx::touch(0);

    bgfx::setViewFrameBuffer(1, red_layer.framebuffer());
    bgfx::setViewRect(1, 0, 0, kW, kH);
    bgfx::setViewClear(1, BGFX_CLEAR_COLOR, 0xff0000ffu, 1.0f, 0);
    bgfx::touch(1);

    bgfx::setViewFrameBuffer(2, blue_layer.framebuffer());
    bgfx::setViewRect(2, 0, 0, kW, kH);
    bgfx::setViewClear(2, BGFX_CLEAR_COLOR, 0x0000ffffu, 1.0f, 0);
    bgfx::touch(2);
    bgfx::frame();

    struct FixedTexState {
      bgfx::TextureHandle tex = BGFX_INVALID_HANDLE;
      uint32_t evals{0u};
      bgfx::TextureHandle run(reflet::RenderNodeContext&) noexcept {
        ++evals;
        return tex;
      }
    };
    FixedTexState st_a{red_layer.texture()};
    FixedTexState st_b{blue_layer.texture()};
    reflet::CallbackNode node_a(reflet::CallbackNode::Fn::bind<&FixedTexState::run>(&st_a), "RedA");
    reflet::CallbackNode node_b(reflet::CallbackNode::Fn::bind<&FixedTexState::run>(&st_b), "BlueB");

    reflet::RenderGraph<4> graph;
    graph.setRetained(true);
    const int8_t idx_a = graph.addNode(node_a);
    const int8_t idx_b = graph.addNode(node_b, idx_a);
    ASSERT_GE(idx_a, 0);
    ASSERT_GE(idx_b, 0);
    graph.setOutputNode(idx_b);
    graph.compile();

    bgfx::ViewId v = 3;
    const bgfx::TextureHandle out_b1 = graph.execute(v, src_layer.texture(), 1.0f / 60.0f, 1u);
    ASSERT_TRUE(bgfx::isValid(out_b1));
    EXPECT_EQ(st_a.evals, 1u);
    EXPECT_EQ(st_b.evals, 1u);
    const auto px_b1 = readbackTexture(out_b1, kW, kH, 14);
    ASSERT_EQ(px_b1.size(), static_cast<std::size_t>(kW) * kH * 4u);
    const auto center_b1 = samplePixel(px_b1, kW, kW / 2u, kH / 2u);
    EXPECT_EQ(center_b1.r, 0u);
    EXPECT_EQ(center_b1.b, 255u);

    // Switch output B -> A with unchanged source version: must return red A with 0 re-evals.
    graph.setOutputNode(idx_a);
    v = 3;
    const bgfx::TextureHandle out_a = graph.execute(v, src_layer.texture(), 1.0f / 60.0f, 1u);
    ASSERT_TRUE(bgfx::isValid(out_a));
    EXPECT_EQ(st_a.evals, 1u);
    EXPECT_EQ(st_b.evals, 1u);
    const auto px_a = readbackTexture(out_a, kW, kH, 14);
    ASSERT_EQ(px_a.size(), static_cast<std::size_t>(kW) * kH * 4u);
    const auto center_a = samplePixel(px_a, kW, kW / 2u, kH / 2u);
    EXPECT_EQ(center_a.r, 255u);
    EXPECT_EQ(center_a.b, 0u);

    // Switch back A -> B: must return blue B.
    graph.setOutputNode(idx_b);
    v = 3;
    const bgfx::TextureHandle out_b2 = graph.execute(v, src_layer.texture(), 1.0f / 60.0f, 1u);
    ASSERT_TRUE(bgfx::isValid(out_b2));
    const auto px_b2 = readbackTexture(out_b2, kW, kH, 14);
    ASSERT_EQ(px_b2.size(), static_cast<std::size_t>(kW) * kH * 4u);
    const auto center_b2 = samplePixel(px_b2, kW, kW / 2u, kH / 2u);
    EXPECT_EQ(center_b2.r, 0u);
    EXPECT_EQ(center_b2.b, 255u);

    for (bgfx::ViewId rv = 0; rv <= 15; ++rv) {
      bgfx::resetView(rv);
    }
    blue_layer.shutdown();
    red_layer.shutdown();
    src_layer.shutdown();
  }

  TEST_F(VisualRegressionTest, RenderGraphOutputLifetimePixelsG02) {
    constexpr uint16_t kW = 64;
    constexpr uint16_t kH = 64;
    Layer src_layer;
    ASSERT_TRUE(src_layer.initialize(kW, kH));
    bgfx::setViewFrameBuffer(0, src_layer.framebuffer());
    bgfx::setViewRect(0, 0, 0, kW, kH);
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    bgfx::touch(0);

    class PoolClearNode final : public reflet::RenderNode {
     public:
      explicit PoolClearNode(uint32_t clear_rgba, const char* name) noexcept : clear_rgba_(clear_rgba), name_(name) {
      }
      [[nodiscard]] bgfx::TextureHandle evaluate(reflet::RenderNodeContext& ctx) noexcept override {
        last_slot_ = reflet::TransientTargetPoolBase::kInvalidSlot;
        last_lease_ = 0u;
        last_views_consumed_ = 0u;
        if (ctx.pool == nullptr) {
          return BGFX_INVALID_HANDLE;
        }
        const uint8_t slot = ctx.pool->acquire(kW, kH, bgfx::TextureFormat::RGBA8,
                                               BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, false);
        if (slot == reflet::TransientTargetPoolBase::kInvalidSlot) {
          return BGFX_INVALID_HANDLE;
        }
        reflet::RenderTarget* rt = ctx.pool->get(slot);
        if (rt == nullptr || !rt->isValid()) {
          ctx.pool->release(slot);
          return BGFX_INVALID_HANDLE;
        }
        last_slot_ = slot;
        last_lease_ = ctx.pool->leaseId(slot);
        const bgfx::ViewId v = ctx.next_view++;
        last_views_consumed_ = 1u;
        bgfx::setViewFrameBuffer(v, rt->handle());
        bgfx::setViewRect(v, 0, 0, kW, kH);
        bgfx::setViewClear(v, BGFX_CLEAR_COLOR, clear_rgba_, 1.0f, 0);
        bgfx::touch(v);
        return rt->texture();
      }
      [[nodiscard]] uint8_t leasedPoolSlot() const noexcept override {
        return last_slot_;
      }
      [[nodiscard]] uint64_t leasedPoolLease() const noexcept override {
        return last_lease_;
      }
      [[nodiscard]] uint8_t lastViewsConsumed() const noexcept override {
        return last_views_consumed_;
      }
      [[nodiscard]] const char* nodeName() const noexcept override {
        return name_;
      }

     private:
      uint32_t clear_rgba_{0u};
      const char* name_{"PoolClearNode"};
      uint8_t last_slot_{reflet::TransientTargetPoolBase::kInvalidSlot};
      uint64_t last_lease_{0u};
      uint8_t last_views_consumed_{0u};
    };

    struct ReaderState {
      bgfx::TextureHandle seen = BGFX_INVALID_HANDLE;
      bgfx::TextureHandle run(reflet::RenderNodeContext& ctx) noexcept {
        seen = ctx.input;
        return ctx.input;
      }
    } reader_state;

    PoolClearNode node_a(0x00ff00ffu, "GreenA");    // solid green
    reflet::CallbackNode node_b(reflet::CallbackNode::Fn::bind<&ReaderState::run>(&reader_state), "ReaderB");
    PoolClearNode node_c(0xff00ffffu, "MagentaC");  // solid magenta

    reflet::TransientTargetPool<4> pool;
    reflet::RenderGraph<4> graph;
    graph.setTargetPool(&pool);
    const int8_t idx_a = graph.addNode(node_a);
    const int8_t idx_b = graph.addNode(node_b, idx_a);
    const int8_t idx_c = graph.addNode(node_c, reflet::RenderGraph<4>::kSourceInput);
    ASSERT_GE(idx_a, 0);
    ASSERT_GE(idx_b, 0);
    ASSERT_GE(idx_c, 0);
    graph.setOutputNode(idx_a);
    graph.setNodePinned(static_cast<std::size_t>(idx_b), true);
    graph.setNodePinned(static_cast<std::size_t>(idx_c), true);
    graph.compile();

    bgfx::ViewId v = 1;
    const bgfx::TextureHandle out_a = graph.execute(v, src_layer.texture(), 1.0f / 60.0f, 1u);
    ASSERT_TRUE(bgfx::isValid(out_a));
    EXPECT_EQ(reader_state.seen.idx, out_a.idx);
    EXPECT_GE(pool.activeCount(), 1u);
    bgfx::frame();

    const auto px_a = readbackTexture(out_a, kW, kH, 14);
    ASSERT_EQ(px_a.size(), static_cast<std::size_t>(kW) * kH * 4u);
    const auto center = samplePixel(px_a, kW, kW / 2u, kH / 2u);
    EXPECT_EQ(center.r, 0u);
    EXPECT_EQ(center.g, 255u);
    EXPECT_EQ(center.b, 0u);

    pool.releaseAll();
    pool.shutdown();
    for (bgfx::ViewId rv = 0; rv <= 15; ++rv) {
      bgfx::resetView(rv);
    }
    src_layer.shutdown();
  }

#if REFLET_HAS_BLIT

  TEST_F(VisualRegressionTest, FrameCacheCleanResizeDpiNoBlankU02) {
    constexpr uint16_t kOutW = 320;
    constexpr uint16_t kOutH = 240;

    struct GreenPanel final : reflet::Frame {
      void draw(Canvas& c) override {
        c.noBorder().noShadow().color(Color(0, 220, 60, 255)).rect(bounds_);
      }
    };

    Layer out_layer;
    ASSERT_TRUE(out_layer.initialize(kOutW, kOutH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kOutW, kOutH, s_shaders));
    reflet::FrameCache cache;
    ASSERT_TRUE(cache.initialize(128u, 96u, *s_shaders));

    GreenPanel root;
    root.bounds(0.0f, 0.0f, 128.0f, 96.0f);

    auto drawAndRead = [&](float dpi) {
      bgfx::setViewFrameBuffer(1u, out_layer.framebuffer());
      bgfx::setViewRect(1u, 0, 0, kOutW, kOutH);
      bgfx::setViewClear(1u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
      bgfx::touch(1u);
      canvas.beginFrame(1u, kOutW, kOutH, out_layer.framebuffer());
      canvas.setUiScale(dpi);
      cache.draw(root, canvas, 0u, 1u);
      canvas.setUiScale(1.0f);
      auto px = readbackTexture(out_layer.texture(), kOutW, kOutH, 2u);
      for (bgfx::ViewId v = 0; v <= 2u; ++v) {
        bgfx::resetView(v);
      }
      return px;
    };

    // Frame 1: initial fill at 1.0x.
    const auto p1 = drawAndRead(1.0f);
    ASSERT_EQ(p1.size(), static_cast<std::size_t>(kOutW) * kOutH * 4u);
    EXPECT_GT(samplePixel(p1, kOutW, 64, 48).g, 200u);

    // Frame 2: DPI change 1.0x -> 1.5x with clean root (must repaint, NOT show blank resized layer).
    root.clearDamage();
    const auto p2 = drawAndRead(1.5f);
    ASSERT_EQ(p2.size(), p1.size());
    EXPECT_GE(cache.width(), 192u);
    EXPECT_GT(samplePixel(p2, kOutW, 64, 48).g, 200u);

    // Frame 3: bounds grow 128x96 -> 160x128 with clean root (newly grown region must be filled green).
    root.bounds(0.0f, 0.0f, 160.0f, 128.0f);
    root.clearDamage();
    const auto p3 = drawAndRead(1.0f);
    ASSERT_EQ(p3.size(), p1.size());
    EXPECT_GT(samplePixel(p3, kOutW, 64, 48).g, 200u);
    EXPECT_GT(samplePixel(p3, kOutW, 144, 112).g, 200u);

    cache.shutdown();
    canvas.shutdown();
    out_layer.shutdown();
  }

#endif
}  // namespace reflet::test
