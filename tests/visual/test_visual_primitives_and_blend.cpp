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

  TEST_F(VisualRegressionTest, RoundedRectAndCornerSymmetryPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    Layer layer;
    ASSERT_TRUE(layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer.framebuffer());
    canvas.color(Color(220, 60, 40, 255))
        .rect(Bounds(16.0f, 16.0f, 64.0f, 64.0f))
        .roundedRect(Bounds(112.0f, 16.0f, 64.0f, 64.0f), 20.0f);
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    // Sharp rect interior and sharp corner.
    const RgbaPixel sharp_center = samplePixel(pixels, kWidth, 48, 48);
    EXPECT_NEAR(sharp_center.r, 220, 2);
    EXPECT_NEAR(sharp_center.g, 60, 2);
    EXPECT_NEAR(sharp_center.b, 40, 2);
    EXPECT_EQ(sharp_center.a, 255);

    const RgbaPixel sharp_corner = samplePixel(pixels, kWidth, 17, 17);
    EXPECT_NEAR(sharp_corner.r, 220, 2);
    EXPECT_NEAR(sharp_corner.g, 60, 2);
    EXPECT_NEAR(sharp_corner.b, 40, 2);
    EXPECT_EQ(sharp_corner.a, 255);

    // Rounded rect interior and flat edge.
    const RgbaPixel rounded_center = samplePixel(pixels, kWidth, 144, 48);
    EXPECT_NEAR(rounded_center.r, 220, 2);
    EXPECT_NEAR(rounded_center.g, 60, 2);
    EXPECT_NEAR(rounded_center.b, 40, 2);
    EXPECT_EQ(rounded_center.a, 255);

    const RgbaPixel rounded_top_mid = samplePixel(pixels, kWidth, 144, 20);
    EXPECT_NEAR(rounded_top_mid.r, 220, 2);
    EXPECT_EQ(rounded_top_mid.a, 255);

    // Outer corners of rounded rect must be cut off (transparent).
    for (const auto [cx, cy] : std::array<std::pair<uint16_t, uint16_t>, 4>{{
             {113, 17},
             {174, 17},
             {113, 78},
             {174, 78},
         }}) {
      const RgbaPixel corner = samplePixel(pixels, kWidth, cx, cy);
      EXPECT_EQ(corner.a, 0) << "corner (" << cx << ", " << cy << ") should be outside rounded radius";
    }

    canvas.shutdown();
    layer.shutdown();
  }

  TEST_F(VisualRegressionTest, MultiLayerGradientStrokesPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    Layer layer;
    ASSERT_TRUE(layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer.framebuffer());
    canvas.color(Color(20, 30, 40, 255))
        .clearStrokes()
        .addStroke(4.0f, Color(255, 255, 255, 255), 2.0f)
        .addGradientStroke(6.0f, Color(255, 0, 0, 255), Color(0, 0, 255, 255), 1u, 6.0f)
        .roundedRect(Bounds(64.0f, 32.0f, 96.0f, 64.0f), 8.0f);
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    // Shape fill interior.
    const RgbaPixel interior = samplePixel(pixels, kWidth, 112, 64);
    EXPECT_NEAR(interior.r, 20, 2);
    EXPECT_NEAR(interior.g, 30, 2);
    EXPECT_NEAR(interior.b, 40, 2);
    EXPECT_EQ(interior.a, 255);

    // Left outer stroke ring (outside x=64: stroke1=2+4=6px, stroke2=6+6=12px -> [46, 52]).
    bool found_left_stroke = false;
    RgbaPixel left_grad{};
    for (uint16_t x = 46; x < 55; ++x) {
      const RgbaPixel p = samplePixel(pixels, kWidth, x, 64);
      if (p.a > 128 && p.r > 150 && p.b < 100) {
        found_left_stroke = true;
        left_grad = p;
        break;
      }
    }
    EXPECT_TRUE(found_left_stroke);

    // Right outer stroke ring (outside x=160 -> [168, 174]).
    bool found_right_stroke = false;
    RgbaPixel right_grad{};
    for (uint16_t x = 166; x < 176; ++x) {
      const RgbaPixel p = samplePixel(pixels, kWidth, x, 64);
      if (p.a > 128 && p.b > 150 && p.r < 100) {
        found_right_stroke = true;
        right_grad = p;
        break;
      }
    }
    EXPECT_TRUE(found_right_stroke);
    EXPECT_GT(left_grad.r, right_grad.r);
    EXPECT_GT(right_grad.b, left_grad.b);

    canvas.shutdown();
    layer.shutdown();
  }

  TEST_F(VisualRegressionTest, BlendModeAdditiveMultiplyScreenPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    Layer layer;
    ASSERT_TRUE(layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer.framebuffer());

    // 1. Additive: Red + Green -> Yellow (R > 200, G > 200).
    canvas.blendMode(BlendMode::Alpha)
        .color(Color(255, 0, 0, 255))
        .rect(Bounds(16.0f, 16.0f, 48.0f, 48.0f))
        .blendMode(BlendMode::Additive)
        .color(Color(0, 255, 0, 255))
        .rect(Bounds(32.0f, 32.0f, 48.0f, 48.0f));

    // 2. Multiply: (200, 160, 100) * (128, 255, 0) -> (~100, ~160, 0).
    canvas.blendMode(BlendMode::Alpha)
        .color(Color(200, 160, 100, 255))
        .rect(Bounds(96.0f, 16.0f, 48.0f, 48.0f))
        .blendMode(BlendMode::Multiply)
        .color(Color(128, 255, 0, 255))
        .rect(Bounds(112.0f, 32.0f, 48.0f, 48.0f));

    // 3. Screen: Red(200, 0, 0) screen Green(0, 200, 0) -> (200, 200, 0).
    canvas.blendMode(BlendMode::Alpha)
        .color(Color(200, 0, 0, 255))
        .rect(Bounds(176.0f, 16.0f, 48.0f, 48.0f))
        .blendMode(BlendMode::Screen)
        .color(Color(0, 200, 0, 255))
        .rect(Bounds(192.0f, 32.0f, 48.0f, 48.0f))
        .blendMode(BlendMode::Alpha);

    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    const RgbaPixel additive_px = samplePixel(pixels, kWidth, 48, 48);
    EXPECT_GT(additive_px.r, 200);
    EXPECT_GT(additive_px.g, 200);
    EXPECT_LT(additive_px.b, 20);

    const RgbaPixel multiply_px = samplePixel(pixels, kWidth, 128, 48);
    EXPECT_NEAR(multiply_px.r, 100, 6);
    EXPECT_NEAR(multiply_px.g, 160, 6);
    EXPECT_LT(multiply_px.b, 10);

    const RgbaPixel screen_px = samplePixel(pixels, kWidth, 208, 48);
    EXPECT_NEAR(screen_px.r, 200, 6);
    EXPECT_NEAR(screen_px.g, 200, 6);
    EXPECT_LT(screen_px.b, 10);

    canvas.shutdown();
    layer.shutdown();
  }

  TEST_F(VisualRegressionTest, StencilMaskAndInvertedMaskPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    constexpr uint64_t kRtFlags = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    const bgfx::TextureHandle color_tex =
        bgfx::createTexture2D(kWidth, kHeight, false, 1, bgfx::TextureFormat::RGBA8, kRtFlags);
    const bgfx::TextureHandle depth_stencil_tex =
        bgfx::createTexture2D(kWidth, kHeight, false, 1, bgfx::TextureFormat::D24S8, BGFX_TEXTURE_RT);
    ASSERT_TRUE(bgfx::isValid(color_tex));
    ASSERT_TRUE(bgfx::isValid(depth_stencil_tex));

    bgfx::Attachment attachments[2]{};
    attachments[0].init(color_tex);
    attachments[1].init(depth_stencil_tex);
    const bgfx::FrameBufferHandle fb = bgfx::createFrameBuffer(2, attachments, true);
    ASSERT_TRUE(bgfx::isValid(fb));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_STENCIL, 0x0a141effu, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, fb);

    // Normal mask on left half.
    canvas.beginMask(false)
        .color(Color(255, 255, 255, 255))
        .roundedRect(Bounds(24.0f, 24.0f, 80.0f, 80.0f), 12.0f)
        .beginMaskedContent()
        .color(Color(0, 220, 255, 255))
        .rect(Bounds(0.0f, 0.0f, 128.0f, 128.0f))
        .endMask();

    // Inverted mask on right half.
    canvas.beginMask(true)
        .color(Color(255, 255, 255, 255))
        .roundedRect(Bounds(152.0f, 24.0f, 80.0f, 80.0f), 12.0f)
        .beginMaskedContent()
        .color(Color(255, 40, 180, 255))
        .rect(Bounds(128.0f, 0.0f, 128.0f, 128.0f))
        .endMask();

    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(color_tex, kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    // Inside normal mask -> cyan.
    const RgbaPixel inside_normal = samplePixel(pixels, kWidth, 64, 64);
    EXPECT_NEAR(inside_normal.r, 0, 2);
    EXPECT_NEAR(inside_normal.g, 220, 2);
    EXPECT_NEAR(inside_normal.b, 255, 2);

    // Outside normal mask -> clear background (10, 20, 30).
    const RgbaPixel outside_normal = samplePixel(pixels, kWidth, 10, 10);
    EXPECT_NEAR(outside_normal.r, 10, 2);
    EXPECT_NEAR(outside_normal.g, 20, 2);
    EXPECT_NEAR(outside_normal.b, 30, 2);

    // Inside inverted mask -> clear background (10, 20, 30).
    const RgbaPixel inside_inverted = samplePixel(pixels, kWidth, 192, 64);
    EXPECT_NEAR(inside_inverted.r, 10, 2);
    EXPECT_NEAR(inside_inverted.g, 20, 2);
    EXPECT_NEAR(inside_inverted.b, 30, 2);

    // Outside inverted mask -> magenta (255, 40, 180).
    const RgbaPixel outside_inverted = samplePixel(pixels, kWidth, 138, 10);
    EXPECT_NEAR(outside_inverted.r, 255, 2);
    EXPECT_NEAR(outside_inverted.g, 40, 2);
    EXPECT_NEAR(outside_inverted.b, 180, 2);

    canvas.shutdown();
    bgfx::destroy(fb);
  }

  TEST_F(VisualRegressionTest, NestedStencilMasksPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    constexpr uint64_t kRtFlags = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    const bgfx::TextureHandle color_tex =
        bgfx::createTexture2D(kWidth, kHeight, false, 1, bgfx::TextureFormat::RGBA8, kRtFlags);
    const bgfx::TextureHandle depth_stencil_tex =
        bgfx::createTexture2D(kWidth, kHeight, false, 1, bgfx::TextureFormat::D24S8, BGFX_TEXTURE_RT);
    ASSERT_TRUE(bgfx::isValid(color_tex));
    ASSERT_TRUE(bgfx::isValid(depth_stencil_tex));

    bgfx::Attachment attachments[2]{};
    attachments[0].init(color_tex);
    attachments[1].init(depth_stencil_tex);
    const bgfx::FrameBufferHandle fb = bgfx::createFrameBuffer(2, attachments, true);
    ASSERT_TRUE(bgfx::isValid(fb));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_STENCIL, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, fb);

    canvas.beginMask(false)
        .color(Color(255, 255, 255, 255))
        .rect(Bounds(32.0f, 16.0f, 192.0f, 96.0f))
        .beginMask(false)
        .rect(Bounds(96.0f, 32.0f, 64.0f, 64.0f))
        .beginMaskedContent()
        .color(Color(255, 0, 0, 255))
        .rect(Bounds(0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight)))
        .endMask()
        .color(Color(0, 255, 0, 255))
        .rect(Bounds(40.0f, 40.0f, 24.0f, 24.0f))
        .endMask();

    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(color_tex, kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    const RgbaPixel inner = samplePixel(pixels, kWidth, 128, 64);
    EXPECT_NEAR(inner.r, 255, 2);
    EXPECT_NEAR(inner.g, 0, 2);
    EXPECT_NEAR(inner.b, 0, 2);

    const RgbaPixel outer_only = samplePixel(pixels, kWidth, 48, 48);
    EXPECT_NEAR(outer_only.r, 0, 2);
    EXPECT_NEAR(outer_only.g, 255, 2);
    EXPECT_NEAR(outer_only.b, 0, 2);

    const RgbaPixel outside = samplePixel(pixels, kWidth, 10, 10);
    EXPECT_NEAR(outside.r, 0, 2);
    EXPECT_NEAR(outside.g, 0, 2);
    EXPECT_NEAR(outside.b, 0, 2);

    canvas.shutdown();
    bgfx::destroy(fb);
  }

  TEST_F(VisualRegressionTest, LinearRadialAndRainbowGradientsPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    Layer layer;
    ASSERT_TRUE(layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    const reflet::LinearGradient linear_grad(reflet::Point(16.0f, 24.0f), reflet::Point(116.0f, 24.0f),
                                             reflet::DefaultGradient(Color(255, 0, 0, 255), Color(0, 0, 255, 255)));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer.framebuffer());
    canvas.gradientRect(Bounds(16.0f, 24.0f, 100.0f, 80.0f), linear_grad)
        .radialGradient(reflet::Point(192.0f, 64.0f), 40.0f, Color(255, 255, 255, 255), Color(255, 255, 255, 0));
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    const RgbaPixel left_px = samplePixel(pixels, kWidth, 24, 64);
    EXPECT_GT(left_px.r, 180);
    EXPECT_LT(left_px.b, 80);

    const RgbaPixel right_px = samplePixel(pixels, kWidth, 108, 64);
    EXPECT_GT(right_px.b, 180);
    EXPECT_LT(right_px.r, 80);

    const RgbaPixel radial_center = samplePixel(pixels, kWidth, 192, 64);
    const RgbaPixel radial_outer = samplePixel(pixels, kWidth, 228, 64);
    EXPECT_GT(radial_center.r, 200);
    EXPECT_GT(radial_center.a, 200);
    EXPECT_LT(radial_outer.a, radial_center.a);

    canvas.shutdown();
    layer.shutdown();
  }

  TEST_F(VisualRegressionTest, ShadowGlowAndAsymmetricGlowPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    Layer layer;
    ASSERT_TRUE(layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer.framebuffer());
    canvas.glow(10.0f, Color(0, 200, 255, 255))
        .color(Color(255, 255, 255, 255))
        .rect(Bounds(88.0f, 40.0f, 80.0f, 48.0f))
        .noGlow();
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    const RgbaPixel interior = samplePixel(pixels, kWidth, 128, 64);
    EXPECT_GT(interior.r, 240);
    EXPECT_GT(interior.g, 240);
    EXPECT_GT(interior.b, 240);

    const RgbaPixel near_halo = samplePixel(pixels, kWidth, 83, 64);
    EXPECT_GT(near_halo.b, 20);
    EXPECT_GT(near_halo.a, 20);

    const RgbaPixel far_halo = samplePixel(pixels, kWidth, 40, 64);
    EXPECT_LT(far_halo.a, near_halo.a);

    canvas.shutdown();
    layer.shutdown();
  }

  TEST_F(VisualRegressionTest, TriangleCircleCapsuleAndLinePixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    Layer layer;
    ASSERT_TRUE(layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer.framebuffer());
    canvas.color(Color(255, 0, 0, 255))
        .circle(reflet::Point(36.0f, 64.0f), 20.0f)
        .color(Color(0, 255, 0, 255))
        .segment(reflet::Point(76.0f, 64.0f), reflet::Point(116.0f, 64.0f), 16.0f, true)
        .color(Color(0, 0, 255, 255))
        .triangle(reflet::Point(160.0f, 32.0f), reflet::Point(136.0f, 96.0f), reflet::Point(184.0f, 96.0f))
        .color(Color(255, 255, 0, 255))
        .line(reflet::Point(200.0f, 64.0f), reflet::Point(240.0f, 64.0f), 8.0f);
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    const RgbaPixel circle_px = samplePixel(pixels, kWidth, 36, 64);
    EXPECT_NEAR(circle_px.r, 255, 2);
    EXPECT_NEAR(circle_px.g, 0, 2);
    EXPECT_NEAR(circle_px.b, 0, 2);

    const RgbaPixel capsule_px = samplePixel(pixels, kWidth, 96, 64);
    EXPECT_NEAR(capsule_px.r, 0, 2);
    EXPECT_NEAR(capsule_px.g, 255, 2);
    EXPECT_NEAR(capsule_px.b, 0, 2);

    const RgbaPixel tri_px = samplePixel(pixels, kWidth, 160, 70);
    EXPECT_NEAR(tri_px.r, 0, 2);
    EXPECT_NEAR(tri_px.g, 0, 2);
    EXPECT_NEAR(tri_px.b, 255, 2);

    const RgbaPixel line_px = samplePixel(pixels, kWidth, 220, 64);
    EXPECT_NEAR(line_px.r, 255, 2);
    EXPECT_NEAR(line_px.g, 255, 2);
    EXPECT_NEAR(line_px.b, 0, 2);

    const RgbaPixel bg_px = samplePixel(pixels, kWidth, 4, 4);
    EXPECT_EQ(bg_px.r, 0);
    EXPECT_EQ(bg_px.g, 0);
    EXPECT_EQ(bg_px.b, 0);
    EXPECT_EQ(bg_px.a, 0);

    canvas.shutdown();
    layer.shutdown();
  }

  TEST_F(VisualRegressionTest, ClipStackScissorAndPopClipPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    Layer layer;
    ASSERT_TRUE(layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer.framebuffer());
    canvas.pushClip(Bounds(40.0f, 20.0f, 80.0f, 80.0f))
        .color(Color(255, 40, 40, 255))
        .rect(Bounds(0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight)))
        .popClip()
        .color(Color(0, 255, 0, 255))
        .rect(Bounds(180.0f, 40.0f, 32.0f, 32.0f));
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    const RgbaPixel inside_clip = samplePixel(pixels, kWidth, 60, 60);
    EXPECT_NEAR(inside_clip.r, 255, 2);
    EXPECT_NEAR(inside_clip.g, 40, 2);
    EXPECT_NEAR(inside_clip.b, 40, 2);
    EXPECT_EQ(inside_clip.a, 255);

    const RgbaPixel scissored = samplePixel(pixels, kWidth, 10, 60);
    EXPECT_EQ(scissored.a, 0);

    const RgbaPixel after_pop = samplePixel(pixels, kWidth, 196, 56);
    EXPECT_NEAR(after_pop.r, 0, 2);
    EXPECT_NEAR(after_pop.g, 255, 2);
    EXPECT_NEAR(after_pop.b, 0, 2);
    EXPECT_EQ(after_pop.a, 255);

    canvas.shutdown();
    layer.shutdown();
  }

  TEST_F(VisualRegressionTest, SaveLayerDstOutDissolvesOverMultiColorBackground) {
    constexpr uint16_t kW = 128u;
    constexpr uint16_t kH = 128u;
    Layer output;
    ASSERT_TRUE(output.initialize(kW, kH));

    reflet::TransientTargetPool<4> pool;
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders));

    bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0, kW, kH, output.framebuffer());
    // beginFrame() clears target_pool, so bind it after beginning the frame.
    canvas.setTargetPool(&pool);
    // Split background: bright blue on left, bright orange on right.
    canvas.noBorder().noShadow().crisp(true).color(Color(0, 80, 255, 255)).rect({0, 0, 64, kH});
    canvas.color(Color(255, 140, 0, 255)).rect({64, 0, 64, kH});

    // Isolated layer with pure green content, bottom 48px erased via BlendMode::DstOut.
    canvas.saveLayer({0, 0, kW, kH}, 1.0f);
    canvas.noBorder().noShadow().crisp(true).color(Color(0, 230, 60, 255)).rect({0, 0, kW, kH});
    ASSERT_TRUE(canvas.isTopSaveLayerActive());
    canvas.noBorder()
        .noShadow()
        .crisp(true)
        .blendMode(BlendMode::DstOut)
        .verticalGradientRect({0, 80, kW, 48}, Color(0, 0, 0, 0), Color(0, 0, 0, 255));
    canvas.blendMode(BlendMode::Alpha).crisp(false);
    canvas.restore();
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(output.texture(), kW, kH);
    for (bgfx::ViewId rv = 0u; rv <= 15u; ++rv) {
      bgfx::resetView(rv);
    }
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kW) * kH * 4u);

    const auto top_l = samplePixel(pixels, kW, 32, 20);
    const auto top_r = samplePixel(pixels, kW, 96, 20);
    EXPECT_LT(top_l.r, 15);
    EXPECT_GT(top_l.g, 215);
    EXPECT_LT(top_l.b, 75);
    EXPECT_LT(top_r.r, 15);
    EXPECT_GT(top_r.g, 215);

    // Mid-fade must mix green with blue (left) and green with orange (right) without any solid scrim band.
    const auto mid_l = samplePixel(pixels, kW, 32, 104);
    const auto mid_r = samplePixel(pixels, kW, 96, 104);
    EXPECT_GT(mid_l.g, 80);
    EXPECT_GT(mid_l.b, 80);
    EXPECT_GT(mid_r.r, 80);
    EXPECT_GT(mid_r.g, 120);
    EXPECT_LT(mid_r.b, 60);

    // Outermost bottom row must recover the exact underlying blue/orange background.
    const auto bot_l = samplePixel(pixels, kW, 32, 127);
    const auto bot_r = samplePixel(pixels, kW, 96, 127);
    EXPECT_LT(bot_l.r, 15);
    EXPECT_LT(bot_l.g, 95);
    EXPECT_GT(bot_l.b, 235);
    EXPECT_GT(bot_r.r, 235);
    EXPECT_GT(bot_r.g, 125);
    EXPECT_LT(bot_r.g, 155);
    EXPECT_LT(bot_r.b, 15);

    canvas.setTargetPool(nullptr);
    canvas.shutdown();
    pool.shutdown();
    output.shutdown();
  }
}  // namespace reflet::test
