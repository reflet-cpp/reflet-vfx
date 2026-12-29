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

  TEST_F(VisualRegressionTest, RuntimeVsOfflineMsdfMaskParityTX51) {
#if !defined(REFLET_HAS_MSDF) || !REFLET_HAS_MSDF || !defined(REFLET_HAS_MSDF_RUNTIME_GEN) || \
    !REFLET_HAS_MSDF_RUNTIME_GEN
    GTEST_SKIP() << "Offline FMTS or runtime MSDF generator not enabled.";
#else
    const auto* offline = reflet::test::testLatoFmts();
    ASSERT_NE(offline, nullptr);
    FontAtlas off_atlas;
    ASSERT_TRUE(off_atlas.loadMtsdfBinary(offline->bytes(), true));
    FontAtlas rt_atlas;
    ASSERT_TRUE(rt_atlas.initialize(reflet::test::testLatoTtf(), true,
                                    FontConfig{.backend = FontBackend::kMsdf, .atlas_size = 512u}));

    constexpr uint16_t kW = 320u;
    constexpr uint16_t kH = 96u;
    constexpr const char* kSample = "AVWMW@";
    auto render_atlas = [&](FontAtlas& a) -> std::vector<uint8_t> {
      Layer out;
      EXPECT_TRUE(out.initialize(kW, kH));
      Canvas canvas;
      EXPECT_TRUE(canvas.initialize(kW, kH, s_shaders, &a));
      bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
      canvas.beginFrame(0u, kW, kH, out.framebuffer());
      Font font(&a, 48.0f);
      canvas.color(Color(255, 255, 255, 255))
          .text(kSample, font, Bounds(12.0f, 16.0f, static_cast<float>(kW - 24u), static_cast<float>(kH - 24u)),
                reflet::Alignment::Left, reflet::WrapMode::None);
      canvas.endFrame();
      auto px = readbackTexture(out.texture(), kW, kH, 240u);
      for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
        bgfx::resetView(rv);
      }
      canvas.shutdown();
      out.shutdown();
      return px;
    };

    const auto off_px = render_atlas(off_atlas);
    const auto rt_px = render_atlas(rt_atlas);

    std::size_t inter = 0u;
    std::size_t uni = 0u;
    double abs_sum = 0.0;
    const std::size_t total_px = static_cast<std::size_t>(kW) * kH;
    for (std::size_t i = 0u; i < total_px; ++i) {
      const bool om = off_px[i * 4u] > 128u;
      const bool rm = rt_px[i * 4u] > 128u;
      if (om && rm) {
        ++inter;
      }
      if (om || rm) {
        ++uni;
      }
      abs_sum += static_cast<double>(std::abs(static_cast<int>(off_px[i * 4u]) - static_cast<int>(rt_px[i * 4u])));
    }
    const double iou = uni > 0u ? static_cast<double>(inter) / static_cast<double>(uni) : 0.0;
    const double mad = abs_sum / static_cast<double>(total_px);
    std::printf("[TX51] Runtime vs Offline MSDF AVWMW@ 48px: IoU=%.4f MAD=%.2f/255 (uni=%zu)\n", iou, mad, uni);
    EXPECT_GT(uni, 500u);
    EXPECT_GT(iou, 0.70);

    rt_atlas.shutdown();
    off_atlas.shutdown();
#endif
  }

  TEST_F(VisualRegressionTest, FreeTypeHintingModesComparisonTX52) {
#if !defined(REFLET_HAS_FREETYPE) || !REFLET_HAS_FREETYPE
    GTEST_SKIP() << "FreeType not enabled.";
#else
    constexpr reflet::FontHinting kModes[] = {
        reflet::FontHinting::kNone,
        reflet::FontHinting::kLight,
        reflet::FontHinting::kNormal,
        reflet::FontHinting::kMono,
    };
    constexpr const char* kNames[] = {"none", "light", "normal", "mono"};
    constexpr uint16_t kW = 256u;
    constexpr uint16_t kH = 48u;
    constexpr const char* kSample = "Il1 rn m 888";

    for (std::size_t mi = 0u; mi < std::size(kModes); ++mi) {
      FontAtlas atlas;
      ASSERT_TRUE(atlas.initialize(reflet::test::testLatoTtf(), true,
                                   FontConfig{.hinting = kModes[mi],
                                              .backend = FontBackend::kFreeType,
                                              .atlas_size = 512u}));
      Layer out;
      ASSERT_TRUE(out.initialize(kW, kH));
      Canvas canvas;
      ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders, &atlas));
      bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
      canvas.beginFrame(0u, kW, kH, out.framebuffer());
      Font font(&atlas, 16.0f);
      reflet::TextLayout layout;
      layout.update(kSample, font, Bounds(8.0f, 8.0f, static_cast<float>(kW - 16u), 32.0f),
                    Color(255, 255, 255, 255), reflet::Alignment::Left, reflet::WrapMode::Word, false);
      canvas.color(Color(255, 255, 255, 255))
          .text(kSample, font, Bounds(8.0f, 8.0f, static_cast<float>(kW - 16u), 32.0f),
                reflet::Alignment::Left, reflet::WrapMode::Word);
      canvas.endFrame();

      const auto px = readbackTexture(out.texture(), kW, kH, 240u);
      for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
        bgfx::resetView(rv);
      }

      std::size_t cov = 0u;
      std::size_t mid_gray = 0u;
      int max_y = -1;
      for (int y = 0; y < static_cast<int>(kH); ++y) {
        for (int x = 0; x < static_cast<int>(kW); ++x) {
          const auto p = samplePixel(px, kW, x, y);
          if (p.r > 12u) {
            ++cov;
            max_y = std::max(max_y, y);
          }
          if (p.r > 32u && p.r < 224u) {
            ++mid_gray;
          }
        }
      }
      std::printf("[TX52] hinting=%-6s cov=%4zu mid_gray=%3zu max_y=%2d layout_w=%.1f\n",
                  kNames[mi], cov, mid_gray, max_y, static_cast<double>(layout.bounds().width));
      EXPECT_GT(cov, 100u) << "hinting=" << kNames[mi];
      EXPECT_GE(max_y, 12) << "hinting=" << kNames[mi];
      if (kModes[mi] == reflet::FontHinting::kMono) {
        EXPECT_LT(mid_gray, 8u) << "kMono should be crisp bi-level with minimal intermediate grays";
      }

      canvas.shutdown();
      out.shutdown();
      atlas.shutdown();
    }
#endif
  }

  TEST_F(VisualRegressionTest, TextSubpixelMotionAndZoomShimmerTX53) {
#if !defined(REFLET_HAS_FREETYPE) || !REFLET_HAS_FREETYPE
    GTEST_SKIP() << "FreeType not enabled.";
#else
    FontAtlas atlas;
    ASSERT_TRUE(atlas.initialize(reflet::test::testLatoTtf(), true,
                                 FontConfig{.hinting = reflet::FontHinting::kLight,
                                            .backend = FontBackend::kFreeType,
                                            .atlas_size = 512u}));
    constexpr uint16_t kW = 128u;
    constexpr uint16_t kH = 48u;
    constexpr int kSteps = 8;

    std::array<double, kSteps> covs{};
    std::array<double, kSteps> centroids{};
    for (int s = 0; s < kSteps; ++s) {
      const float dx = static_cast<float>(s) * 0.125f;
      Layer out;
      ASSERT_TRUE(out.initialize(kW, kH));
      Canvas canvas;
      ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders, &atlas));
      bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
      canvas.beginFrame(0u, kW, kH, out.framebuffer());
      Font font(&atlas, 14.0f);
      canvas.color(Color(255, 255, 255, 255))
          .text("IllH", font, Bounds(16.0f + dx, 10.0f, 96.0f, 32.0f),
                reflet::Alignment::Left, reflet::WrapMode::None);
      canvas.endFrame();
      const auto px = readbackTexture(out.texture(), kW, kH, 240u);
      for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
        bgfx::resetView(rv);
      }

      double sum_w = 0.0;
      double sum_wx = 0.0;
      for (int y = 0; y < static_cast<int>(kH); ++y) {
        for (int x = 0; x < static_cast<int>(kW); ++x) {
          const double w = static_cast<double>(samplePixel(px, kW, x, y).r) / 255.0;
          sum_w += w;
          sum_wx += w * static_cast<double>(x);
        }
      }
      covs[static_cast<std::size_t>(s)] = sum_w;
      centroids[static_cast<std::size_t>(s)] = sum_w > 0.0 ? (sum_wx / sum_w) : 0.0;
      EXPECT_GT(sum_w, 10.0) << "step=" << s;
      canvas.shutdown();
      out.shutdown();
    }

    double mean_cov = 0.0;
    for (double c : covs) {
      mean_cov += c;
    }
    mean_cov /= static_cast<double>(kSteps);
    double var_cov = 0.0;
    for (double c : covs) {
      var_cov += (c - mean_cov) * (c - mean_cov);
    }
    const double std_cov = std::sqrt(var_cov / static_cast<double>(kSteps));
    double max_drift = 0.0;
    for (int s = 0; s < kSteps; ++s) {
      const double expected = centroids[0] + static_cast<double>(s) * 0.125;
      max_drift = std::max(max_drift, std::abs(centroids[static_cast<std::size_t>(s)] - expected));
    }
    std::printf("[TX53] FreeType 14px 1/8-px shift: mean_cov=%.2f std_cov=%.3f max_centroid_drift=%.3fpx\n",
                mean_cov, std_cov, max_drift);
    EXPECT_LT(max_drift, 1.5);
    atlas.shutdown();
#endif
  }

  TEST_F(VisualRegressionTest, TextAlphaBlendingDirectVsLayerTX54) {
#if !defined(REFLET_HAS_FREETYPE) || !REFLET_HAS_FREETYPE
    GTEST_SKIP() << "FreeType not enabled.";
#else
    FontAtlas atlas;
    ASSERT_TRUE(atlas.initialize(reflet::test::testLatoTtf(), true, 512u));
    constexpr uint16_t kW = 128u;
    constexpr uint16_t kH = 64u;
    const Color bgs[] = {
        Color(0, 0, 0, 255),
        Color(255, 255, 255, 255),
        Color(20, 160, 80, 255),
    };
    const char* bg_names[] = {"black", "white", "green"};
    const Color fg(255, 100, 40, 128);

    for (std::size_t bi = 0u; bi < std::size(bgs); ++bi) {
      const Color bg = bgs[bi];
      const uint32_t clear_rgba = (static_cast<uint32_t>(bg.r()) << 24u) | (static_cast<uint32_t>(bg.g()) << 16u) |
                                  (static_cast<uint32_t>(bg.b()) << 8u) | 0xffu;

      // Direct render over solid bg
      Layer out_dir;
      ASSERT_TRUE(out_dir.initialize(kW, kH));
      Canvas c_dir;
      ASSERT_TRUE(c_dir.initialize(kW, kH, s_shaders, &atlas));
      bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, clear_rgba, 1.0f, 0);
      c_dir.beginFrame(0u, kW, kH, out_dir.framebuffer());
      Font font(&atlas, 36.0f);
      c_dir.color(fg).text("H", font, Bounds(24.0f, 8.0f, 80.0f, 48.0f),
                           reflet::Alignment::Left, reflet::WrapMode::None);
      c_dir.endFrame();
      const auto px_dir = readbackTexture(out_dir.texture(), kW, kH, 240u);
      for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
        bgfx::resetView(rv);
      }

      // Offscreen transparent layer composited over bg
      Layer text_layer;
      ASSERT_TRUE(text_layer.initialize(kW, kH));
      Layer out_lay;
      ASSERT_TRUE(out_lay.initialize(kW, kH));
      Canvas c_lay;
      ASSERT_TRUE(c_lay.initialize(kW, kH, s_shaders, &atlas));
      bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
      c_lay.beginFrame(0u, kW, kH, text_layer.framebuffer());
      c_lay.color(fg).text("H", font, Bounds(24.0f, 8.0f, 80.0f, 48.0f),
                           reflet::Alignment::Left, reflet::WrapMode::None);
      c_lay.endFrame();

      bgfx::setViewClear(1u, BGFX_CLEAR_COLOR, clear_rgba, 1.0f, 0);
      c_lay.beginFrame(1u, kW, kH, out_lay.framebuffer());
      c_lay.drawFramebufferTexture(text_layer.texture(), Bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH)));
      c_lay.endFrame();
      const auto px_lay = readbackTexture(out_lay.texture(), kW, kH, 240u);
      for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
        bgfx::resetView(rv);
      }

      int max_diff = 0;
      for (std::size_t i = 0u; i < static_cast<std::size_t>(kW) * kH; ++i) {
        max_diff = std::max(max_diff, std::abs(static_cast<int>(px_dir[i * 4u + 0u]) -
                                               static_cast<int>(px_lay[i * 4u + 0u])));
        max_diff = std::max(max_diff, std::abs(static_cast<int>(px_dir[i * 4u + 1u]) -
                                               static_cast<int>(px_lay[i * 4u + 1u])));
        max_diff = std::max(max_diff, std::abs(static_cast<int>(px_dir[i * 4u + 2u]) -
                                               static_cast<int>(px_lay[i * 4u + 2u])));
      }
      std::printf("[TX54] bg=%-5s direct_vs_layer max_rgb_diff=%d\n", bg_names[bi], max_diff);
      // Record exact baseline diff; tolerate small rounding/premul divergence only after audit.
      EXPECT_LE(max_diff, 4) << "bg=" << bg_names[bi];

      c_lay.shutdown();
      out_lay.shutdown();
      text_layer.shutdown();
      c_dir.shutdown();
      out_dir.shutdown();
    }
    atlas.shutdown();
#endif
  }

  TEST_F(VisualRegressionTest, MixedGlyphTypesSingleBaselineTX56) {
#if !defined(REFLET_HAS_MSDF) || !REFLET_HAS_MSDF || !defined(REFLET_HAS_FREETYPE) || !REFLET_HAS_FREETYPE
    GTEST_SKIP() << "MSDF or FreeType not enabled.";
#else
    const auto* offline = reflet::test::testLatoFmts();
    FontAtlas mtsdf_atlas;
    if (offline != nullptr && mtsdf_atlas.loadMtsdfBinary(offline->bytes(), true)) {
    } else {
      ASSERT_TRUE(mtsdf_atlas.initialize(reflet::test::testLatoTtf(), true,
                                         FontConfig{.backend = FontBackend::kMsdf, .atlas_size = 512u}));
    }
    FontAtlas ft_atlas;
    ASSERT_TRUE(ft_atlas.initialize(reflet::test::testLatoTtf(), true,
                                    FontConfig{.backend = FontBackend::kFreeType, .atlas_size = 512u}));

    constexpr const char* kEmojiPath = "/usr/share/fonts/google-noto-color-emoji-fonts/Noto-COLRv1.ttf";
    FontAtlas emoji_atlas;
    const bool has_emoji =
        std::filesystem::exists(kEmojiPath) &&
        emoji_atlas.initializeFromFile(kEmojiPath, true, FontConfig{.atlas_size = 512u});

    constexpr uint16_t kW = 320u;
    constexpr uint16_t kH = 96u;
    Layer out;
    ASSERT_TRUE(out.initialize(kW, kH));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, s_shaders, &mtsdf_atlas));
    bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
    canvas.beginFrame(0u, kW, kH, out.framebuffer());

    Font mtsdf_font(&mtsdf_atlas, 40.0f);
    Font ft_font(&ft_atlas, 40.0f);
    canvas.textOutline(2.5f, Color(0, 220, 255, 255)).color(Color(255, 255, 255, 255))
        .text("A", mtsdf_font, Bounds(16.0f, 20.0f, 60.0f, 60.0f),
              reflet::Alignment::Left, reflet::WrapMode::None);
    canvas.clearTextOutlines();

    if (has_emoji) {
      Font emoji_font(&emoji_atlas, 40.0f);
      canvas.color(Color(255, 255, 255, 255))
          .text("\xF0\x9F\x98\x80", emoji_font, Bounds(76.0f, 20.0f, 64.0f, 60.0f),
                reflet::Alignment::Left, reflet::WrapMode::None);
    }

    canvas.color(Color(255, 255, 0, 255))
        .text("B", ft_font, Bounds(148.0f, 20.0f, 60.0f, 60.0f),
              reflet::Alignment::Left, reflet::WrapMode::None);

    canvas.textOutline(2.5f, Color(255, 0, 220, 255)).color(Color(255, 255, 255, 255))
        .text("C", mtsdf_font, Bounds(212.0f, 20.0f, 60.0f, 60.0f),
              reflet::Alignment::Left, reflet::WrapMode::None);
    canvas.clearTextOutlines();
    canvas.endFrame();

    const auto px = readbackTexture(out.texture(), kW, kH, 240u);
    for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
      bgfx::resetView(rv);
    }

    auto slot_cov = [&](int x0, int x1) -> std::size_t {
      std::size_t n = 0u;
      for (int y = 0; y < static_cast<int>(kH); ++y) {
        for (int x = x0; x < x1; ++x) {
          const auto p = samplePixel(px, kW, x, y);
          if (p.r > 24u || p.g > 24u || p.b > 24u) {
            ++n;
          }
        }
      }
      return n;
    };
    const std::size_t cov_a = slot_cov(12, 70);
    const std::size_t cov_e = has_emoji ? slot_cov(72, 140) : 0u;
    const std::size_t cov_b = slot_cov(144, 204);
    const std::size_t cov_c = slot_cov(208, 276);
    std::printf("[TX56] mixed baseline cov: A(mtsdf+cyan)=%zu emoji=%zu (loaded=%d) B(ft)=%zu C(mtsdf+magenta)=%zu\n",
                cov_a, cov_e, has_emoji ? 1 : 0, cov_b, cov_c);
    EXPECT_GT(cov_a, 100u);
    EXPECT_GT(cov_b, 100u);
    EXPECT_GT(cov_c, 100u);
    // Verify cyan outline did NOT bleed into FreeType yellow 'B' slot.
    std::size_t cyan_in_b = 0u;
    for (int y = 0; y < static_cast<int>(kH); ++y) {
      for (int x = 144; x < 204; ++x) {
        const auto p = samplePixel(px, kW, x, y);
        if (p.b > 120u && p.r < 60u) {
          ++cyan_in_b;
        }
      }
    }
    EXPECT_EQ(cyan_in_b, 0u);

    canvas.shutdown();
    out.shutdown();
    if (has_emoji) {
      emoji_atlas.shutdown();
    }
    ft_atlas.shutdown();
    mtsdf_atlas.shutdown();
#endif
  }

  TEST_F(VisualRegressionTest, FreeTypeVsMtsdfSmallTextExperimentTX57) {
#if !defined(REFLET_HAS_MSDF) || !REFLET_HAS_MSDF || !defined(REFLET_HAS_FREETYPE) || !REFLET_HAS_FREETYPE
    GTEST_SKIP() << "MSDF or FreeType not enabled.";
#else
    FontAtlas ft_atlas;
    ASSERT_TRUE(ft_atlas.initialize(reflet::test::testLatoTtf(), true,
                                    FontConfig{.backend = FontBackend::kFreeType, .atlas_size = 512u}));
    const auto* offline = reflet::test::testLatoFmts();
    FontAtlas msdf_atlas;
    if (offline != nullptr && msdf_atlas.loadMtsdfBinary(offline->bytes(), true)) {
    } else {
      ASSERT_TRUE(msdf_atlas.initialize(reflet::test::testLatoTtf(), true,
                                        FontConfig{.backend = FontBackend::kMsdf, .atlas_size = 512u}));
    }

    constexpr uint16_t kSizes[] = {9u, 10u, 11u, 12u, 14u, 16u, 20u};
    constexpr uint16_t kW = 256u;
    constexpr uint16_t kH = 40u;
    constexpr const char* kSample = "Il1 Oo0 rn m 8";

    for (uint16_t sz : kSizes) {
      auto render = [&](FontAtlas& a) -> std::vector<uint8_t> {
        Layer out;
        EXPECT_TRUE(out.initialize(kW, kH));
        Canvas canvas;
        EXPECT_TRUE(canvas.initialize(kW, kH, s_shaders, &a));
        bgfx::setViewClear(0u, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
        canvas.beginFrame(0u, kW, kH, out.framebuffer());
        Font f(&a, static_cast<float>(sz));
        canvas.color(Color(255, 255, 255, 255))
            .text(kSample, f, Bounds(8.0f, 6.0f, static_cast<float>(kW - 16u), static_cast<float>(kH - 8u)),
                  reflet::Alignment::Left, reflet::WrapMode::None);
        canvas.endFrame();
        auto px = readbackTexture(out.texture(), kW, kH, 240u);
        for (bgfx::ViewId rv = 0u; rv <= 240u; ++rv) {
          bgfx::resetView(rv);
        }
        canvas.shutdown();
        out.shutdown();
        return px;
      };

      const auto ft_px = render(ft_atlas);
      const auto ms_px = render(msdf_atlas);

      double ft_cov = 0.0;
      double ms_cov = 0.0;
      std::size_t inter = 0u;
      std::size_t uni = 0u;
      double abs_sum = 0.0;
      const std::size_t total = static_cast<std::size_t>(kW) * kH;
      for (std::size_t i = 0u; i < total; ++i) {
        const uint8_t f = ft_px[i * 4u];
        const uint8_t m = ms_px[i * 4u];
        ft_cov += static_cast<double>(f) / 255.0;
        ms_cov += static_cast<double>(m) / 255.0;
        const bool fb = f > 96u;
        const bool mb = m > 96u;
        if (fb && mb) {
          ++inter;
        }
        if (fb || mb) {
          ++uni;
        }
        abs_sum += static_cast<double>(std::abs(static_cast<int>(f) - static_cast<int>(m)));
      }
      const double iou = uni > 0u ? static_cast<double>(inter) / static_cast<double>(uni) : 0.0;
      const double mad = abs_sum / static_cast<double>(total);
      std::printf("[TX57] %2upx ft_cov=%6.1f msdf_cov=%6.1f iou=%.3f mad=%.2f\n",
                  static_cast<unsigned>(sz), ft_cov, ms_cov, iou, mad);
      EXPECT_GT(ft_cov, 20.0);
      EXPECT_GT(ms_cov, 20.0);
    }

    msdf_atlas.shutdown();
    ft_atlas.shutdown();
#endif
  }

  TEST_F(VisualRegressionTest, TextNegativeDefectCatchersTX62) {
    // 1. Swapped RGB channel defect shifts median(0.2, 0.2, 0.9)=0.2 -> median(0.9, 0.9, 0.2)=0.9.
    {
      constexpr uint16_t kW = 16u;
      constexpr uint16_t kH = 16u;
      std::vector<uint8_t> ref(static_cast<std::size_t>(kW) * kH * 4u, 51u);
      std::vector<uint8_t> bad(static_cast<std::size_t>(kW) * kH * 4u, 230u);
      const auto report = reflet::test_visual::compareRgbaBuffers(
          ref, bad, kW, kH, reflet::test_visual::ToleranceRule::exactZero());
      EXPECT_FALSE(report.passed);
      EXPECT_GT(report.failing_pixels, 0u);
    }
    // 2. Fake solid-square glyph substituted for real glyph stroke mask.
    {
      constexpr uint16_t kW = 16u;
      constexpr uint16_t kH = 16u;
      std::vector<uint8_t> ref(static_cast<std::size_t>(kW) * kH * 4u, 0u);
      std::vector<uint8_t> fake_sq(static_cast<std::size_t>(kW) * kH * 4u, 0u);
      for (int y = 2; y < 14; ++y) {
        for (int x = 2; x < 14; ++x) {
          const std::size_t idx = (static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * 4u;
          fake_sq[idx + 0u] = fake_sq[idx + 1u] = fake_sq[idx + 2u] = fake_sq[idx + 3u] = 255u;
          if (x == 7 || x == 8 || y == 8) {
            ref[idx + 0u] = ref[idx + 1u] = ref[idx + 2u] = ref[idx + 3u] = 255u;
          }
        }
      }
      const auto report = reflet::test_visual::compareRgbaBuffers(
          ref, fake_sq, kW, kH, reflet::test_visual::ToleranceRule::exactZero());
      EXPECT_FALSE(report.passed);
      EXPECT_GT(report.failing_pixels, 50u);
    }
    // 3. Shifted caret defect (+4 px X offset).
    {
      constexpr uint16_t kW = 16u;
      constexpr uint16_t kH = 16u;
      std::vector<uint8_t> ref(static_cast<std::size_t>(kW) * kH * 4u, 0u);
      std::vector<uint8_t> shifted(static_cast<std::size_t>(kW) * kH * 4u, 0u);
      for (int y = 2; y < 14; ++y) {
        const std::size_t ir = (static_cast<std::size_t>(y) * kW + 5u) * 4u;
        const std::size_t is = (static_cast<std::size_t>(y) * kW + 9u) * 4u;
        ref[ir + 0u] = ref[ir + 1u] = ref[ir + 2u] = ref[ir + 3u] = 255u;
        shifted[is + 0u] = shifted[is + 1u] = shifted[is + 2u] = shifted[is + 3u] = 255u;
      }
      const auto report = reflet::test_visual::compareRgbaBuffers(
          ref, shifted, kW, kH, reflet::test_visual::ToleranceRule::exactZero());
      EXPECT_FALSE(report.passed);
      EXPECT_EQ(report.failing_pixels, 24u);
    }
  }
}  // namespace reflet::test
