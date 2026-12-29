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

  TEST_F(VisualRegressionTest, MtsdfTextAndOutlinesPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    FontAtlas atlas;
#if defined(REFLET_HAS_MSDF) && REFLET_HAS_MSDF
    ASSERT_TRUE(reflet::test::initTestFont(atlas, true, FontConfig{.backend = FontBackend::kMsdf, .atlas_size = 512}));
#else
    ASSERT_TRUE(atlas.loadMtsdf(reflet::kBuiltinOfflineBakedFont, true));
#endif
    ASSERT_TRUE(atlas.isMtsdf());

    Layer layer;
    ASSERT_TRUE(layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders, &atlas));

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer.framebuffer());
    Font font(&atlas, 56.0f);
    canvas.color(Color(255, 255, 255, 255))
        .textOutline(2.5f, Color(255, 80, 0, 255), 0.0f)
        .addTextOutlineGradient(4.5f, Color(0, 220, 255, 255), Color(255, 0, 200, 255), 4u, 2.0f)
        .text("AB", font, Bounds(24.0f, 20.0f, 200.0f, 90.0f));
    canvas.clearTextOutlines();
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    std::size_t non_bg_count = 0;
    std::size_t white_glyph_count = 0;
    std::size_t colored_outline_count = 0;

    for (std::size_t i = 0; i < pixels.size(); i += 4u) {
      const uint8_t r = pixels[i + 0u];
      const uint8_t g = pixels[i + 1u];
      const uint8_t b = pixels[i + 2u];
      if (r > 10 || g > 10 || b > 10) {
        ++non_bg_count;
      }
      if (r > 210 && g > 210 && b > 210) {
        ++white_glyph_count;
      }
      const int max_ch = std::max({static_cast<int>(r), static_cast<int>(g), static_cast<int>(b)});
      const int min_ch = std::min({static_cast<int>(r), static_cast<int>(g), static_cast<int>(b)});
      if (max_ch - min_ch > 40) {
        ++colored_outline_count;
      }
    }

    EXPECT_GT(non_bg_count, 200u);
    EXPECT_GT(white_glyph_count, 50u);
    EXPECT_GT(colored_outline_count, 50u);

    canvas.shutdown();
    layer.shutdown();
    atlas.shutdown();
  }

  TEST_F(VisualRegressionTest, RichTextMultiSpanPixels) {
    constexpr uint16_t kWidth = 256;
    constexpr uint16_t kHeight = 128;

    FontAtlas atlas;
#if defined(REFLET_HAS_MSDF) && REFLET_HAS_MSDF
    ASSERT_TRUE(reflet::test::initTestFont(atlas, true, FontConfig{.backend = FontBackend::kMsdf, .atlas_size = 512}));
#else
    ASSERT_TRUE(atlas.loadMtsdf(reflet::kBuiltinOfflineBakedFont, true));
#endif

    Layer layer;
    ASSERT_TRUE(layer.initialize(kWidth, kHeight));

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kWidth, kHeight, s_shaders, &atlas));

    Font font(&atlas, 48.0f);
    auto layout = std::make_unique<reflet::TextLayout>();
    const reflet::TextSpan spans[2]{
        {0u, 2u, Color(255, 40, 40, 255), true},
        {3u, 5u, Color(40, 80, 255, 255), true},
    };
    layout->setSpans(spans);
    layout->update("AA BB", font, Bounds(0.0f, 16.0f, static_cast<float>(kWidth), 96.0f), Color(255, 255, 255, 255),
                   reflet::Alignment::Center, reflet::WrapMode::None, false, reflet::VerticalAlignment::Center);

    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
    canvas.beginFrame(0, kWidth, kHeight, layer.framebuffer());
    canvas.text(*layout);
    canvas.endFrame();
    bgfx::frame();

    const std::vector<uint8_t> pixels = readbackTexture(layer.texture(), kWidth, kHeight);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kWidth) * kHeight * 4u);

    std::size_t left_red_count = 0;
    std::size_t right_blue_count = 0;
    for (uint16_t y = 0; y < kHeight; ++y) {
      for (uint16_t x = 0; x < kWidth; ++x) {
        const RgbaPixel px = samplePixel(pixels, kWidth, x, y);
        if (x < kWidth / 2u && px.r > 180 && px.b < 80) {
          ++left_red_count;
        }
        if (x >= kWidth / 2u && px.b > 180 && px.r < 80) {
          ++right_blue_count;
        }
      }
    }

    EXPECT_GT(left_red_count, 30u);
    EXPECT_GT(right_blue_count, 30u);

    canvas.shutdown();
    layer.shutdown();
    atlas.shutdown();
  }

  // ===========================================================================
  // TODO 2 (02-text.md) Lane D: TX46, TX47, TX48
  // ===========================================================================

  TEST_F(VisualRegressionTest, SmallTextSizeScaleMatrixTX46) {
    const reflet::EmbeddedFile& lato_ttf = reflet::test::testLatoTtf();
    if (!lato_ttf.valid()) {
      GTEST_SKIP() << "Lato-Regular.ttf test fixture unavailable.";
    }
    constexpr uint16_t kSizes[] = {9u, 10u, 11u, 12u, 14u, 16u, 20u, 32u, 64u};
    constexpr std::size_t kSizeCount = std::size(kSizes);
    constexpr uint16_t kCanvasW = 768u;
    constexpr uint16_t kCanvasH = 320u;
    constexpr const char* kLatinSample = "Il1 Oo0 rn m 8";
    constexpr const char* kCyrillicSample = "\xD0\xA8 \xD0\xA9 \xD0\x99 \xD1\x91";  // Ш Щ Й ё
    constexpr const char* kCyrillicFontPath = "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf";

    FontAtlas latin_atlas;
    ASSERT_TRUE(latin_atlas.initialize(lato_ttf, true, 1024u));
    const bool has_lato_cyrillic = latin_atlas.hasGlyph(0x0428u);  // 'Ш'

    FontAtlas cyr_atlas;
    const bool has_cyr_file = std::filesystem::exists(kCyrillicFontPath);
    const bool has_cyr_atlas =
        has_cyr_file && cyr_atlas.initializeFromFile(kCyrillicFontPath, true,
                                                     FontConfig{.atlas_size = 1024u});
    if (has_cyr_atlas) {
      EXPECT_TRUE(cyr_atlas.hasGlyph(0x0428u));  // Ш
      EXPECT_TRUE(cyr_atlas.hasGlyph(0x0429u));  // Щ
      EXPECT_TRUE(cyr_atlas.hasGlyph(0x0419u));  // Й
      EXPECT_TRUE(cyr_atlas.hasGlyph(0x0451u));  // ё
    }

    const std::filesystem::path out_dir =
        std::filesystem::temp_directory_path() / "reflet_test_evidence" / "todo2-text" / "tx46-small-text";
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);

    std::printf("[TX46] Lato-Regular Cyrillic(U+0428)=%d | LiberationSans-Regular=%d\n",
                has_lato_cyrillic ? 1 : 0, has_cyr_atlas ? 1 : 0);

    for (int theme = 0; theme < 2; ++theme) {
      const bool dark = (theme == 1);
      const uint32_t clear_rgba = dark ? 0x111111ffu : 0xffffffffu;
      const Color bg_col = dark ? Color(0x11, 0x11, 0x11, 0xff) : Color(0xff, 0xff, 0xff, 0xff);
      const Color fg_col = dark ? Color(0xff, 0xff, 0xff, 0xff) : Color(0x11, 0x11, 0x11, 0xff);

      Layer out;
      ASSERT_TRUE(out.initialize(kCanvasW, kCanvasH));
      Canvas canvas;
      ASSERT_TRUE(canvas.initialize(kCanvasW, kCanvasH, s_shaders, &latin_atlas));

      bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, clear_rgba, 1.0f, 0);
      canvas.beginFrame(0u, kCanvasW, kCanvasH, out.framebuffer());
      canvas.color(bg_col).rect(Bounds(0.0f, 0.0f, static_cast<float>(kCanvasW), static_cast<float>(kCanvasH)));

      std::array<float, kSizeCount> row_y{};
      std::array<float, kSizeCount> row_h{};
      float y = 8.0f;
      for (std::size_t i = 0u; i < kSizeCount; ++i) {
        const float px = static_cast<float>(kSizes[i]);
        row_y[i] = y;
        row_h[i] = std::max(14.0f, px * 1.25f);
        Font latin_font(&latin_atlas, px);
        canvas.color(fg_col).text(kLatinSample, latin_font, Bounds(12.0f, y, 400.0f, row_h[i] + 8.0f),
                                  reflet::Alignment::Left, reflet::WrapMode::None);
        if (has_cyr_atlas) {
          Font cyr_font(&cyr_atlas, px);
          canvas.color(fg_col).text(kCyrillicSample, cyr_font,
                                    Bounds(420.0f, y, static_cast<float>(kCanvasW) - 428.0f, row_h[i] + 8.0f),
                                    reflet::Alignment::Left, reflet::WrapMode::None);
        }
        y += row_h[i] + 4.0f;
      }

      canvas.endFrame();
      const auto pixels = readbackTexture(out.texture(), kCanvasW, kCanvasH, 240u);
      for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
        bgfx::resetView(rv);
      }

      const std::string ppm_name = dark ? "tx46_dark.ppm" : "tx46_light.ppm";
      static_cast<void>(reflet::test_visual::detail::writePpmBinary(out_dir / ppm_name, pixels, kCanvasW, kCanvasH));

      std::size_t cov_9 = 0u;
      std::size_t cov_16 = 0u;
      std::size_t cov_64 = 0u;
      for (std::size_t i = 0u; i < kSizeCount; ++i) {
        const int y0 = std::clamp(static_cast<int>(row_y[i]), 0, static_cast<int>(kCanvasH) - 1);
        const int y1 = std::clamp(static_cast<int>(row_y[i] + row_h[i]), y0 + 1, static_cast<int>(kCanvasH));
        std::size_t covered = 0u;
        for (int py = y0; py < y1; ++py) {
          for (int px = 0; px < static_cast<int>(kCanvasW); ++px) {
            const auto p = samplePixel(pixels, kCanvasW, px, py);
            const int diff = std::abs(static_cast<int>(p.r) - bg_col.r()) +
                             std::abs(static_cast<int>(p.g) - bg_col.g()) +
                             std::abs(static_cast<int>(p.b) - bg_col.b());
            if (diff > 12) {
              ++covered;
            }
          }
        }
        EXPECT_GT(covered, 0u) << "theme=" << (dark ? "dark" : "light") << " size=" << kSizes[i];
        if (kSizes[i] == 9u) {
          cov_9 = covered;
        } else if (kSizes[i] == 16u) {
          cov_16 = covered;
        } else if (kSizes[i] == 64u) {
          cov_64 = covered;
        }
      }
      EXPECT_GT(cov_16, cov_9) << "theme=" << (dark ? "dark" : "light");
      EXPECT_GT(cov_64, cov_16) << "theme=" << (dark ? "dark" : "light");

      canvas.shutdown();
      out.shutdown();
    }

    if (has_cyr_atlas) {
      cyr_atlas.shutdown();
    }
    latin_atlas.shutdown();
  }

  TEST_F(VisualRegressionTest, MtsdfLinearChannelAndMedianParityTX47) {
#if !defined(REFLET_HAS_MSDF) || !REFLET_HAS_MSDF
    GTEST_SKIP() << "MSDF support not enabled.";
#else
    struct CaseColor {
      uint32_t cp;
      uint8_t r;
      uint8_t g;
      uint8_t b;
      uint8_t a;
      const char* label;
    };
    constexpr CaseColor kCases[] = {
        {'A', 64u, 64u, 64u, 64u, "sym_0.25"},
        {'B', 115u, 115u, 115u, 115u, "sym_0.45"},
        {'C', 128u, 128u, 128u, 128u, "sym_0.50"},
        {'D', 140u, 140u, 140u, 140u, "sym_0.55"},
        {'E', 191u, 191u, 191u, 191u, "sym_0.75"},
        {'F', 26u, 128u, 230u, 255u, "perm_rgb_med0.50"},
        {'G', 230u, 26u, 128u, 255u, "perm_brg_med0.50"},
        {'H', 128u, 230u, 26u, 255u, "perm_gbr_med0.50"},
        {'I', 51u, 51u, 242u, 255u, "reject_high_outlier"},
        {'J', 204u, 204u, 13u, 255u, "reject_low_outlier"},
    };
    constexpr uint16_t kAtlasW = 64u;
    constexpr uint16_t kAtlasH = 64u;
    constexpr float kPxRange = 4.0f;
    constexpr uint16_t kCell = 8u;
    constexpr float kFontPx = 16.0f;

    std::vector<uint8_t> atlas_px(static_cast<std::size_t>(kAtlasW) * static_cast<std::size_t>(kAtlasH) * 4u, 0u);
    std::array<reflet::MtsdfGlyphMetric, std::size(kCases)> metrics{};
    for (std::size_t i = 0u; i < std::size(kCases); ++i) {
      const uint16_t cx = static_cast<uint16_t>((i % 8u) * kCell);
      const uint16_t cy = static_cast<uint16_t>((i / 8u) * kCell);
      for (uint16_t py = 0u; py < kCell; ++py) {
        for (uint16_t px = 0u; px < kCell; ++px) {
          const std::size_t idx = (static_cast<std::size_t>(cy + py) * kAtlasW + (cx + px)) * 4u;
          atlas_px[idx + 0u] = kCases[i].r;
          atlas_px[idx + 1u] = kCases[i].g;
          atlas_px[idx + 2u] = kCases[i].b;
          atlas_px[idx + 3u] = kCases[i].a;
        }
      }
      // Quad size == 16x16 px over (kCell - 2) == 6x6 texels -> scale = 16/6, screen_px_range = 0.5 * 4 * 2 * scale.
      metrics[i] = reflet::MtsdfGlyphMetric{
          .code_point = kCases[i].cp,
          .uv = {(static_cast<float>(cx) + 1.0f) / static_cast<float>(kAtlasW),
                 (static_cast<float>(cy) + 1.0f) / static_cast<float>(kAtlasH),
                 (static_cast<float>(cx + kCell) - 1.0f) / static_cast<float>(kAtlasW),
                 (static_cast<float>(cy + kCell) - 1.0f) / static_cast<float>(kAtlasH)},
          .bearing_x = 0.0f,
          .bearing_y = 1.0f,
          .width = 1.0f,
          .height = 1.0f,
          .advance = 1.5f,
      };
    }

    const reflet::MtsdfBakedFont baked =
        reflet::makeMtsdfBakedFont(kAtlasW, kAtlasH, kPxRange, atlas_px, metrics, 1.25f, 1.0f, 0.25f, 1.0f);
    FontAtlas atlas;
    ASSERT_TRUE(atlas.loadMtsdf(baked, true));
    ASSERT_TRUE(atlas.isMtsdf());

    constexpr uint16_t kOutW = 288u;
    constexpr uint16_t kOutH = 48u;
    Layer out;
    ASSERT_TRUE(out.initialize(kOutW, kOutH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kOutW, kOutH, s_shaders, &atlas));

    bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0u, kOutW, kOutH, out.framebuffer());
    Font font(&atlas, kFontPx);
    std::string text;
    for (const auto& tc : kCases) {
      text.push_back(static_cast<char>(tc.cp));
    }
    canvas.color(Color(255, 255, 255, 255))
        .text(text, font, Bounds(8.0f, 8.0f, static_cast<float>(kOutW) - 8.0f, static_cast<float>(kOutH) - 8.0f),
              reflet::Alignment::Left, reflet::WrapMode::None);
    canvas.endFrame();

    const auto pixels = readbackTexture(out.texture(), kOutW, kOutH, 240u);
    for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
      bgfx::resetView(rv);
    }

    // Sub-rect spans (kCell - 2) = 6 texels mapped to 16 screen px.
    const float scale = kFontPx / static_cast<float>(kCell - 2u);
    const float screen_px_range = std::max(0.5f * kPxRange * (scale + scale), 1.0f);

    for (std::size_t i = 0u; i < std::size(kCases); ++i) {
      const auto& tc = kCases[i];
      const int sample_x = static_cast<int>(8.0f + static_cast<float>(i) * (1.5f * kFontPx) + kFontPx * 0.5f);
      const int sample_y = static_cast<int>(8.0f + kFontPx * 0.5f);
      const auto got = samplePixel(pixels, kOutW, sample_x, sample_y);

      const float rf = static_cast<float>(tc.r) / 255.0f;
      const float gf = static_cast<float>(tc.g) / 255.0f;
      const float bf = static_cast<float>(tc.b) / 255.0f;
      const float med = std::max(std::min(rf, gf), std::min(std::max(rf, gf), bf));
      const float expected_alpha = std::clamp(screen_px_range * (med - 0.5f) + 0.5f, 0.0f, 1.0f);
      const int expected_rgb = (expected_alpha <= 0.002f) ? 0 : static_cast<int>(std::lround(expected_alpha * 255.0f));

      EXPECT_NEAR(static_cast<int>(got.r), expected_rgb, 3)
          << "case=" << tc.label << " med=" << med << " screen_px_range=" << screen_px_range
          << " rgba=(" << int(got.r) << "," << int(got.g) << "," << int(got.b) << "," << int(got.a) << ")";
      EXPECT_EQ(got.r, got.g) << "case=" << tc.label;
      EXPECT_EQ(got.g, got.b) << "case=" << tc.label;
    }

    canvas.shutdown();
    out.shutdown();
    atlas.shutdown();
#endif
  }

  TEST_F(VisualRegressionTest, MtsdfDistanceRangeNonUniformScaleTX48) {
#if !defined(REFLET_HAS_MSDF) || !REFLET_HAS_MSDF
    GTEST_SKIP() << "MSDF support not enabled.";
#else
    constexpr uint16_t kAtlasW = 128u;
    constexpr uint16_t kAtlasH = 64u;
    constexpr float kPxRange = 8.0f;
    constexpr auto kPacked = reflet::packMtsdfParams(kPxRange, kAtlasW, kAtlasH);
    static_assert(kPacked[0] == 8.0f);
    static_assert(kPacked[1] == 1.0f / 128.0f);
    static_assert(kPacked[2] == 1.0f / 64.0f);
    static_assert(kPacked[3] == 0.0f);

    // Fill left half (0..63, 0..31) with horizontal linear SDF ramp 0..255.
    std::vector<uint8_t> atlas_px(static_cast<std::size_t>(kAtlasW) * static_cast<std::size_t>(kAtlasH) * 4u, 0u);
    for (uint16_t py = 0u; py < 32u; ++py) {
      for (uint16_t px = 0u; px < 64u; ++px) {
        const uint8_t v = static_cast<uint8_t>((static_cast<uint32_t>(px) * 255u) / 63u);
        const std::size_t idx = (static_cast<std::size_t>(py) * kAtlasW + px) * 4u;
        atlas_px[idx + 0u] = v;
        atlas_px[idx + 1u] = v;
        atlas_px[idx + 2u] = v;
        atlas_px[idx + 3u] = v;
      }
    }

    // Three glyphs sampling the exact same 64x32 texel ramp at different (sx, sy) scales:
    //   'U': uniform 1x (64x32 screen px) -> screen_px_range = 0.5 * 8 * (1 + 1) = 8.0
    //   'N': non-uniform 2x X, 1x Y (128x32 px) -> screen_px_range = 0.5 * 8 * (2 + 1) = 12.0
    //   'T': tiny scale (4x2 screen px) -> clamped to kMinScreenPxRange = 1.0
    constexpr float kFontPx = 64.0f;
    const std::array<reflet::MtsdfGlyphMetric, 3> metrics{{
        reflet::MtsdfGlyphMetric{
            .code_point = 'U',
            .uv = {0.0f, 0.0f, 64.0f / 128.0f, 32.0f / 64.0f},
            .bearing_x = 0.0f,
            .bearing_y = 0.5f,
            .width = 1.0f,
            .height = 0.5f,
            .advance = 1.25f,
        },
        reflet::MtsdfGlyphMetric{
            .code_point = 'N',
            .uv = {0.0f, 0.0f, 64.0f / 128.0f, 32.0f / 64.0f},
            .bearing_x = 0.0f,
            .bearing_y = 0.5f,
            .width = 2.0f,
            .height = 0.5f,
            .advance = 2.25f,
        },
        reflet::MtsdfGlyphMetric{
            .code_point = 'T',
            .uv = {0.0f, 0.0f, 64.0f / 128.0f, 32.0f / 64.0f},
            .bearing_x = 0.0f,
            .bearing_y = 0.5f,
            .width = 0.0625f,
            .height = 0.03125f,
            .advance = 0.25f,
        },
    }};

    const reflet::MtsdfBakedFont baked =
        reflet::makeMtsdfBakedFont(kAtlasW, kAtlasH, kPxRange, atlas_px, metrics, 1.0f, 0.5f, 0.5f, 0.5f);
    FontAtlas atlas;
    ASSERT_TRUE(atlas.loadMtsdf(baked, true));
    ASSERT_EQ(atlas.mtsdfWidth(), kAtlasW);
    ASSERT_EQ(atlas.mtsdfHeight(), kAtlasH);

    constexpr uint16_t kOutW = 256u;
    constexpr uint16_t kOutH = 128u;
    Layer out;
    ASSERT_TRUE(out.initialize(kOutW, kOutH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kOutW, kOutH, s_shaders, &atlas));

    bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0u, kOutW, kOutH, out.framebuffer());
    Font font(&atlas, kFontPx);
    canvas.color(Color(255, 255, 255, 255))
        .text("U", font, Bounds(8.0f, 8.0f, 128.0f, 64.0f), reflet::Alignment::Left, reflet::WrapMode::None);
    canvas.color(Color(255, 255, 255, 255))
        .text("N", font, Bounds(8.0f, 48.0f, 160.0f, 64.0f), reflet::Alignment::Left, reflet::WrapMode::None);
    canvas.color(Color(255, 255, 255, 255))
        .text("T", font, Bounds(160.0f, 8.0f, 64.0f, 64.0f), reflet::Alignment::Left, reflet::WrapMode::None);
    canvas.endFrame();

    const auto pixels = readbackTexture(out.texture(), kOutW, kOutH, 240u);
    for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
      bgfx::resetView(rv);
    }

    auto measure_transition_width = [&](int x0, int w, int y) -> int {
      int lo = -1;
      int hi = -1;
      for (int dx = 0; dx < w; ++dx) {
        const auto p = samplePixel(pixels, kOutW, x0 + dx, y);
        if (lo < 0 && p.r >= 26u) {
          lo = dx;
        }
        if (lo >= 0 && hi < 0 && p.r >= 230u) {
          hi = dx;
        }
      }
      return (lo >= 0 && hi >= lo) ? (hi - lo) : -1;
    };

    // Uniform 1x (64 px wide, screen_px_range=8.0): 0.8 / 8.0 * 64 ~= 6.4 px transition.
    const int trans_u = measure_transition_width(8, 64, 24);
    // Non-uniform 2x X (128 px wide, screen_px_range=12.0): 0.8 / 12.0 * 128 ~= 8.5 px transition.
    const int trans_n = measure_transition_width(8, 128, 64);
    // Tiny glyph (4x2 px, raw=0.5 clamped to kMinScreenPxRange=1.0): verify non-empty clamped output at midpoint.
    const auto mid_t = samplePixel(pixels, kOutW, 162, 9);

    EXPECT_GT(trans_u, 2);
    EXPECT_LT(trans_u, 14);
    EXPECT_GT(trans_n, trans_u) << "trans_u=" << trans_u << " trans_n=" << trans_n;
    EXPECT_LT(trans_n, 16);
    EXPECT_GT(static_cast<unsigned>(mid_t.r), 60u);
    EXPECT_LT(static_cast<unsigned>(mid_t.r), 200u);

    std::printf("[TX48] rect=128x64 px_range=8.0 trans_u=%dpx trans_n=%dpx tiny_mid_r=%u\n",
                trans_u, trans_n, static_cast<unsigned>(mid_t.r));

    canvas.shutdown();
    out.shutdown();
    atlas.shutdown();
#endif
  }

  // ===========================================================================
  // TODO 2 (02-text.md) Lane D Wave 2: TX49-TX54, TX56-TX57, TX62
  // ===========================================================================

  TEST_F(VisualRegressionTest, TextOutlineRingGlowSeparationTX49) {
#if !defined(REFLET_HAS_MSDF) || !REFLET_HAS_MSDF
    GTEST_SKIP() << "MSDF support not enabled.";
#else
    const auto* offline = reflet::test::testLatoFmts();
    FontAtlas atlas;
    if (offline != nullptr && atlas.loadMtsdfBinary(offline->bytes(), true)) {
    } else {
      ASSERT_TRUE(atlas.initialize(reflet::test::testLatoTtf(), true,
                                   FontConfig{.backend = FontBackend::kMsdf, .atlas_size = 512u}));
    }
    ASSERT_TRUE(atlas.isMtsdf());

    constexpr uint16_t kW = 256u;
    constexpr uint16_t kH = 96u;
    constexpr const char* kSample = "MW@";
    const std::filesystem::path out_dir =
        std::filesystem::temp_directory_path() / "reflet_test_evidence" / "todo2-text" / "tx49-tx57";
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);

    auto render_mode = [&](int mode, const char* ppm_name) -> std::size_t {
      Layer out;
      EXPECT_TRUE(out.initialize(kW, kH));
      Canvas canvas;
      EXPECT_TRUE(canvas.initialize(kW, kH, s_shaders, &atlas));
      bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
      canvas.beginFrame(0u, kW, kH, out.framebuffer());
      Font font(&atlas, 48.0f);
      const Bounds box(16.0f, 16.0f, static_cast<float>(kW - 32u), static_cast<float>(kH - 24u));
      if (mode == 0) {
        canvas.clearTextOutlines().color(Color(255, 255, 255, 255))
            .text(kSample, font, box, reflet::Alignment::Left, reflet::WrapMode::None);
      } else if (mode == 1) {
        canvas.textOutline(1.0f, Color(0, 220, 255, 255)).color(Color(255, 255, 255, 255))
            .text(kSample, font, box, reflet::Alignment::Left, reflet::WrapMode::None);
        canvas.clearTextOutlines();
      } else if (mode == 2) {
        canvas.textOutline(4.0f, Color(0, 220, 255, 255)).color(Color(255, 255, 255, 255))
            .text(kSample, font, box, reflet::Alignment::Left, reflet::WrapMode::None);
        canvas.clearTextOutlines();
      } else {
        canvas.clearTextOutlines().color(Color(255, 255, 255, 255))
            .textGlow(kSample, font, box, Color(255, 160, 0, 255), 4.0f, 0.85f,
                      reflet::Alignment::Left, reflet::WrapMode::None);
      }
      canvas.endFrame();
      const auto px = readbackTexture(out.texture(), kW, kH, 240u);
      for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
        bgfx::resetView(rv);
      }
      static_cast<void>(reflet::test_visual::detail::writePpmBinary(out_dir / ppm_name, px, kW, kH));
      std::size_t cov = 0u;
      for (std::size_t i = 0u; i < static_cast<std::size_t>(kW) * kH; ++i) {
        if (px[i * 4u + 0u] > 16u || px[i * 4u + 1u] > 16u || px[i * 4u + 2u] > 16u) {
          ++cov;
        }
      }
      canvas.shutdown();
      out.shutdown();
      return cov;
    };

    const std::size_t cov_fill = render_mode(0, "tx49_fill.ppm");
    const std::size_t cov_thin = render_mode(1, "tx49_outline_thin.ppm");
    const std::size_t cov_thick = render_mode(2, "tx49_outline_thick.ppm");
    const std::size_t cov_glow = render_mode(3, "tx49_glow.ppm");
    std::printf("[TX49] MW@ coverage: fill=%zu thin_out=%zu thick_out=%zu glow=%zu\n",
                cov_fill, cov_thin, cov_thick, cov_glow);

    EXPECT_GT(cov_fill, 200u);
    EXPECT_GT(cov_thin, cov_fill);
    EXPECT_GT(cov_thick, cov_thin);
    EXPECT_GT(cov_glow, cov_fill);

    atlas.shutdown();
#endif
  }

  TEST_F(VisualRegressionTest, TextAtlasNeighborBleedTX50) {
#if !defined(REFLET_HAS_MSDF) || !REFLET_HAS_MSDF
    GTEST_SKIP() << "MSDF support not enabled.";
#else
    constexpr uint16_t kAtlasW = 64u;
    constexpr uint16_t kAtlasH = 64u;
    constexpr float kPxRange = 4.0f;
    // Entire atlas defaults to solid white SDF (1.0) so any neighbor bleed outside cell 'A' turns bright.
    std::vector<uint8_t> atlas_px(static_cast<std::size_t>(kAtlasW) * static_cast<std::size_t>(kAtlasH) * 4u, 255u);
    // Cell 'A' occupies (0..15, 0..15): empty dark exterior (0) with a centered 6x6 solid core (255).
    for (uint16_t py = 0u; py < 16u; ++py) {
      for (uint16_t px = 0u; px < 16u; ++px) {
        const bool core = (px >= 5u && px <= 10u && py >= 5u && py <= 10u);
        const uint8_t v = core ? 255u : 0u;
        const std::size_t idx = (static_cast<std::size_t>(py) * kAtlasW + px) * 4u;
        atlas_px[idx + 0u] = v;
        atlas_px[idx + 1u] = v;
        atlas_px[idx + 2u] = v;
        atlas_px[idx + 3u] = v;
      }
    }
    // Inset UV by 1 texel from the bright neighbor border to match atlas gutter hygiene.
    const std::array<reflet::MtsdfGlyphMetric, 1> metrics{{
        reflet::MtsdfGlyphMetric{
            .code_point = 'A',
            .uv = {1.0f / 64.0f, 1.0f / 64.0f, 15.0f / 64.0f, 15.0f / 64.0f},
            .bearing_x = 0.0f,
            .bearing_y = 1.0f,
            .width = 1.0f,
            .height = 1.0f,
            .advance = 1.0f,
        },
    }};
    const reflet::MtsdfBakedFont baked =
        reflet::makeMtsdfBakedFont(kAtlasW, kAtlasH, kPxRange, atlas_px, metrics, 1.0f, 1.0f, 0.0f, 1.0f);
    FontAtlas atlas;
    ASSERT_TRUE(atlas.loadMtsdf(baked, true));

    constexpr uint16_t kW = 64u;
    constexpr uint16_t kH = 64u;
    constexpr float kShifts[] = {0.0f, 0.25f, 0.50f, 0.75f};
    constexpr float kOutlines[] = {0.0f, 2.0f, 4.0f};
    for (float outline_w : kOutlines) {
      for (float sx : kShifts) {
        Layer out;
        ASSERT_TRUE(out.initialize(kW, kH));
        Canvas canvas;
        ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders, &atlas));
        bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
        canvas.beginFrame(0u, kW, kH, out.framebuffer());
        Font font(&atlas, 24.0f);
        if (outline_w > 0.0f) {
          canvas.textOutline(outline_w, Color(255, 0, 0, 255));
        } else {
          canvas.clearTextOutlines();
        }
        canvas.color(Color(255, 255, 255, 255))
            .text("A", font, Bounds(16.0f + sx, 16.0f, 40.0f, 40.0f),
                  reflet::Alignment::Left, reflet::WrapMode::None);
        canvas.clearTextOutlines();
        canvas.endFrame();

        const auto px = readbackTexture(out.texture(), kW, kH, 240u);
        for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
          bgfx::resetView(rv);
        }
        // Check outer frame well outside glyph quad: zero bleed from surrounding white neighbor texels.
        const auto far_corner = samplePixel(px, kW, 4, 4);
        const auto near_edge = samplePixel(px, kW, 12, 28);
        EXPECT_EQ(static_cast<unsigned>(far_corner.r), 0u) << "outline=" << outline_w << " shift=" << sx;
        if (outline_w == 0.0f) {
          EXPECT_EQ(static_cast<unsigned>(near_edge.r), 0u) << "outline=0 shift=" << sx;
        }
        canvas.shutdown();
        out.shutdown();
      }
    }
    atlas.shutdown();
#endif
  }
}  // namespace reflet::test
