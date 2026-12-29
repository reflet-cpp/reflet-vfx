#include <gtest/gtest.h>

#include <reflet_graphics/compositing/backbuffer/import_contract.h>
#include <reflet_graphics/rendering/resources/render_target.h>
#include <reflet_graphics/rendering/resources/texture.h>
#include <reflet_integration/attaching/host_overlay.h>
#include <reflet_kits/vfx/vfx_kit.h>

#include <X11/Xlib.h>
#ifdef None
#undef None
#endif
#ifdef Always
#undef Always
#endif
#ifdef Bool
#undef Bool
#endif
#ifdef Status
#undef Status
#endif
#ifdef Success
#undef Success
#endif

#include <cstdint>
#include <vector>

namespace reflet::test {

  namespace {

    constexpr uint16_t kW = 320u;
    constexpr uint16_t kH = 192u;

    struct BackdropPanel final : Frame {
      bool legacy{false};
      float intensity{12.0f};
      void draw(Canvas& c) override {
        if (legacy) {
          c.backdropSurface(bounds(), 0.0f, intensity, Color(0, 0, 0, 0), Color(0, 0, 0, 0), 0.0f, 0.0f);
        } else {
          c.drawBackdropSurface(bounds(), {.intensity = intensity, .tint = Color(0, 0, 0, 0)});
        }
      }
    };

    struct ColorRectFrame final : Frame {
      Color fill{0, 255, 0, 255};
      void draw(Canvas& c) override {
        c.color(fill).rect(bounds());
      }
    };

    class HostOverlayGpuFixture : public ::testing::Test {
     protected:
      void SetUp() override {
        display_ = XOpenDisplay(nullptr);
        if (!display_) {
          GTEST_SKIP() << "X11 display unavailable";
        }
        window_ = XCreateSimpleWindow(display_, DefaultRootWindow(display_), 0, 0, kW, kH, 0, 0, 0);
        XSync(display_, False);
        target_ = host::Vulkan{
            .window = reinterpret_cast<void*>(window_),
            .display = display_,
            .size = {static_cast<int>(kW), static_cast<int>(kH)},
            .view = 16,
        };
        if (!overlay_.attach(target_)) {
          GTEST_SKIP() << "Vulkan HostOverlay attach unavailable";
        }
        if (bgfx::getRendererType() != bgfx::RendererType::Vulkan) {
          GTEST_SKIP() << "Vulkan renderer not active";
        }
        kit::vfx::registerVfxKit();
        ASSERT_TRUE(host_rt_.ensureValid(kW, kH));
        ASSERT_TRUE(out_rt_.ensureValid(kW, kH));
        ASSERT_TRUE(staging_.create2D(kW, kH, false, 1, bgfx::TextureFormat::RGBA8,
                                      BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK));
      }

      void TearDown() override {
        if (overlay_.isAttached()) {
          kit::vfx::unregisterVfxKit();
        }
        staging_.destroy();
        out_rt_.destroy();
        host_rt_.destroy();
        overlay_.detach();
        if (display_) {
          if (window_) {
            XDestroyWindow(display_, window_);
          }
          XCloseDisplay(display_);
          display_ = nullptr;
        }
      }

      void drawHostScene(Color top, Color bottom) noexcept {
        SwapTarget t = target_;
        t.target_fb = host_rt_.handle();
        t.sampleable_target = false;
        t.host_color = BGFX_INVALID_HANDLE;
        t.target_matches_host_color = false;
        overlay_.onHostCapture({});
        auto scope = overlay_.frame(t);
        ASSERT_TRUE(static_cast<bool>(scope));
        bgfx::setViewClear(scope->uiViewId(), BGFX_CLEAR_COLOR, 0x00000000u, 1.0f, 0);
        scope->color(bottom).rect(Bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH)));
        scope->color(top).rect(Bounds(0.0f, 0.0f, static_cast<float>(kW), 80.0f));
        scope.finish();
      }

      std::vector<uint8_t> readTexture(bgfx::TextureHandle tex) {
        bgfx::blit(230, staging_.handle(), 0, 0, tex);
        bgfx::frame();
        std::vector<uint8_t> pixels(static_cast<std::size_t>(kW) * static_cast<std::size_t>(kH) * 4u, 0u);
        const uint32_t ready = bgfx::readTexture(staging_.handle(), pixels.data());
        for (int i = 0; i < 16; ++i) {
          if (bgfx::frame() >= ready) {
            break;
          }
        }
        return pixels;
      }

      static int channel(const std::vector<uint8_t>& px, int x, int y, int c) noexcept {
        return static_cast<int>(px[static_cast<std::size_t>(4 * (y * static_cast<int>(kW) + x) + c)]);
      }

      Display* display_{nullptr};
      ::Window window_{0};
      SwapTarget target_{};
      HostOverlay overlay_{};
      RenderTarget host_rt_{};
      RenderTarget out_rt_{};
      Texture staging_{};
    };

  }  // namespace

  TEST_F(HostOverlayGpuFixture, DirectAndLegacyMatrixMatchesHostScene) {
    BackdropPanel panel;
    ColorRectFrame marker;
    panel.bounds(64.0f, 32.0f, 192.0f, 128.0f).usesBackdrop(true);
    marker.bounds(80.0f, 48.0f, 32.0f, 48.0f);
    marker.fill = Color(0, 255, 0, 255);
    Frame root;
    root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    root.addChild(&marker).addChild(&panel);

    for (int mode = 0; mode < 4; ++mode) {
      drawHostScene(Color(255, 0, 0, 255), Color(0, 0, 255, 255));
      panel.legacy = (mode & 2) != 0;

      SwapTarget t = target_;
      t.sampleable_target = (mode & 1) != 0;
      t.target_fb = t.sampleable_target ? host_rt_.handle() : out_rt_.handle();
      if (t.sampleable_target) {
        t.host_color = host_rt_.texture();
        t.host_color_size = {static_cast<int>(kW), static_cast<int>(kH)};
        t.host_color_format = bgfx::TextureFormat::RGBA8;
        t.host_color_samples = 1u;
        t.host_color_generation = DeviceResource::currentGeneration();
        overlay_.onHostCapture({});
      } else {
        t.host_color = BGFX_INVALID_HANDLE;
        overlay_.onHostCapture([this]() noexcept { return host_rt_.texture(); });
      }
      ASSERT_TRUE(overlay_.present(t, root)) << "mode=" << mode;
      const auto px = readTexture(t.sampleable_target ? host_rt_.texture() : out_rt_.texture());
      EXPECT_GT(channel(px, 160, 16, 0), 250) << "mode=" << mode;
      EXPECT_GT(channel(px, 160, 176, 2), 250) << "mode=" << mode;
      EXPECT_GT(channel(px, 208, 80, 0), 24) << "mode=" << mode;
      EXPECT_GT(channel(px, 208, 80, 2), 24) << "mode=" << mode;
      EXPECT_GT(channel(px, 114, 72, 1), 24) << "mode=" << mode;
    }
  }

  TEST_F(HostOverlayGpuFixture, SameHandleUpdatesAndCaptureCountsAndOverlap) {
    BackdropPanel panel_a;
    BackdropPanel panel_b;
    ColorRectFrame marker;
    panel_a.bounds(48.0f, 32.0f, 128.0f, 128.0f).usesBackdrop(true);
    panel_b.bounds(112.0f, 48.0f, 128.0f, 96.0f).usesBackdrop(true);
    marker.bounds(128.0f, 64.0f, 32.0f, 48.0f);
    marker.fill = Color(0, 255, 0, 255);

    // 1. Same-handle host content changes (version=0 dynamic, then bumping non-zero version).
    Frame single_root;
    single_root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    single_root.addChild(&panel_a);

    auto runSingle = [&](Color bg, uint64_t version) -> std::vector<uint8_t> {
      drawHostScene(bg, bg);
      SwapTarget t = target_;
      t.target_fb = host_rt_.handle();
      t.host_color = host_rt_.texture();
      t.sampleable_target = true;
      t.host_version.content_version = version;
      t.host_version.surface_id = 1u;
      EXPECT_TRUE(overlay_.present(t, single_root));
      return readTexture(host_rt_.texture());
    };
    const auto red_px = runSingle(Color(240, 20, 20, 255), 0u);
    EXPECT_GT(channel(red_px, 112, 96, 0), 180);
    const auto blue_px = runSingle(Color(20, 20, 240, 255), 0u);
    EXPECT_GT(channel(blue_px, 112, 96, 2), 180);
    const auto green_px = runSingle(Color(20, 240, 20, 255), 2u);
    EXPECT_GT(channel(green_px, 112, 96, 1), 180);

    // 2. Two overlapping backdrop panels with marker drawn between them.
    Frame overlap_root;
    overlap_root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    overlap_root.addChild(&panel_a).addChild(&marker).addChild(&panel_b);
    drawHostScene(Color(10, 10, 40, 255), Color(10, 10, 40, 255));
    SwapTarget overlap_t = target_;
    overlap_t.target_fb = host_rt_.handle();
    overlap_t.host_color = host_rt_.texture();
    overlap_t.sampleable_target = true;
    ASSERT_TRUE(overlay_.present(overlap_t, overlap_root));
    const auto ov_px = readTexture(host_rt_.texture());
    EXPECT_GT(channel(ov_px, 144, 88, 1), 100);

    // 3. Static host scene + changing UI overlay.
    ColorRectFrame ui_badge;
    ui_badge.bounds(10.0f, 10.0f, 40.0f, 40.0f);
    ui_badge.fill = Color(255, 255, 0, 255);
    Frame static_host_root;
    static_host_root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    static_host_root.addChild(&ui_badge);
    drawHostScene(Color(30, 30, 60, 255), Color(30, 30, 60, 255));
    SwapTarget out_t = target_;
    out_t.target_fb = out_rt_.handle();
    out_t.host_color = host_rt_.texture();
    out_t.sampleable_target = false;
    ASSERT_TRUE(overlay_.present(out_t, static_host_root));
    const auto static_px1 = readTexture(out_rt_.texture());
    EXPECT_GT(channel(static_px1, 20, 20, 0), 220);
    EXPECT_GT(channel(static_px1, 20, 20, 1), 220);
    ui_badge.fill = Color(0, 255, 255, 255);
    ASSERT_TRUE(overlay_.present(out_t, static_host_root));
    const auto static_px2 = readTexture(out_rt_.texture());
    EXPECT_LT(channel(static_px2, 20, 20, 0), 30);
    EXPECT_GT(channel(static_px2, 20, 20, 2), 220);

    // 4. Live changing host scene + static glass panel (re-attach panel_a since overlap_root reparented it).
    single_root.addChild(&panel_a);
    for (int f = 0; f < 3; ++f) {
      const Color host_col = (f == 0) ? Color(220, 20, 20, 255)
                             : (f == 1) ? Color(20, 220, 20, 255)
                                        : Color(20, 20, 220, 255);
      drawHostScene(host_col, host_col);
      SwapTarget live_t = target_;
      live_t.target_fb = out_rt_.handle();
      live_t.host_color = host_rt_.texture();
      live_t.sampleable_target = false;
      ASSERT_TRUE(overlay_.present(live_t, single_root));
      const auto live_px = readTexture(out_rt_.texture());
      EXPECT_GT(channel(live_px, 112, 96, f), 160);
    }

    // 5. onHostCapture counts: 0 when no backdrop, 1 when needed, 0 when explicit host_color provided.
    int capture_calls = 0;
    overlay_.onHostCapture([&]() noexcept {
      ++capture_calls;
      return host_rt_.texture();
    });
    SwapTarget probe_t = target_;
    probe_t.target_fb = out_rt_.handle();
    probe_t.host_color = BGFX_INVALID_HANDLE;
    probe_t.sampleable_target = false;

    Frame no_backdrop_root;
    no_backdrop_root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    no_backdrop_root.addChild(&ui_badge);
    ASSERT_TRUE(overlay_.present(probe_t, no_backdrop_root));
    EXPECT_EQ(capture_calls, 0);

    ASSERT_TRUE(overlay_.present(probe_t, single_root));
    EXPECT_EQ(capture_calls, 1);

    probe_t.host_color = host_rt_.texture();
    ASSERT_TRUE(overlay_.present(probe_t, single_root));
    EXPECT_EQ(capture_calls, 1);
  }

  TEST_F(HostOverlayGpuFixture, PendingBatchMarkerSweepAndDependentPanelZ02) {
    BackdropPanel panel_a;
    BackdropPanel panel_b;
    ColorRectFrame marker;
    panel_a.bounds(64.0f, 32.0f, 128.0f, 128.0f).usesBackdrop(true);
    panel_b.bounds(140.0f, 48.0f, 112.0f, 96.0f).usesBackdrop(true);
    marker.fill = Color(0, 255, 0, 255);

    auto runEntry = [&](bool via_frame_scope, const Bounds& marker_bounds, bool include_panel_b) {
      drawHostScene(Color(200, 10, 10, 255), Color(10, 10, 200, 255));
      marker.bounds(marker_bounds);
      Frame root;
      root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
      root.addChild(&panel_a);
      if (include_panel_b) {
        root.addChild(&marker).addChild(&panel_b);
      }

      SwapTarget t = target_;
      t.target_fb = out_rt_.handle();
      t.host_color = host_rt_.texture();
      t.sampleable_target = false;
      t.target_matches_host_color = true;
      t.host_version.content_version = 10u;
      t.host_version.surface_id = 1u;

      if (via_frame_scope) {
        auto scope = overlay_.frame(t);
        EXPECT_TRUE(static_cast<bool>(scope));
        if (!include_panel_b) {
          // Unsubmitted marker drawn into pending manual batch before renderOverlay().
          scope->color(marker.fill).rect(marker_bounds);
        }
        EXPECT_TRUE(scope.renderOverlay(root));
      } else {
        Frame pre_root;
        pre_root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
        if (!include_panel_b) {
          pre_root.addChild(&marker);
        }
        pre_root.addChild(&panel_a);
        if (include_panel_b) {
          pre_root.addChild(&marker).addChild(&panel_b);
        }
        EXPECT_TRUE(overlay_.present(t, pre_root));
      }
      return readTexture(out_rt_.texture());
    };

    // Marker inside kernel, halo-only (just outside right edge), and completely outside.
    for (int entry = 0; entry < 2; ++entry) {
      const bool via_scope = (entry == 1);
      const auto px_in = runEntry(via_scope, Bounds(112.0f, 80.0f, 32.0f, 32.0f), false);
      EXPECT_GT(channel(px_in, 128, 96, 1), 120) << "entry=" << entry;

      const auto px_halo = runEntry(via_scope, Bounds(194.0f, 80.0f, 16.0f, 32.0f), false);
      EXPECT_GT(channel(px_halo, 190, 96, 1), 8) << "entry=" << entry;

      const auto px_out = runEntry(via_scope, Bounds(276.0f, 80.0f, 24.0f, 24.0f), false);
      EXPECT_GT(channel(px_out, 288, 92, 1), 240) << "entry=" << entry;
      EXPECT_LT(channel(px_out, 128, 96, 1), 40) << "entry=" << entry;

      // D05: Dependent second panel must observe marker and panel A.
      const auto px_d05 = runEntry(via_scope, Bounds(156.0f, 72.0f, 32.0f, 48.0f), true);
      EXPECT_GT(channel(px_d05, 172, 96, 1), 100) << "entry=" << entry;
    }
  }

  TEST_F(HostOverlayGpuFixture, ZeroCopyStrictAndRequirementsMatrixZ03Z08Z09Z16) {
    BackdropPanel panel;
    panel.bounds(64.0f, 32.0f, 160.0f, 112.0f).usesBackdrop(true);
    panel.backdropRequirements(EffectRequirements::backdropBlur(12u, false, 6u, true));
    Frame root;
    root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    root.addChild(&panel);

    // 1. Independent matching host_color (H04/Z03): 0 seed, 0 blit, 0 final, 0 pool targets.
    drawHostScene(Color(220, 30, 30, 255), Color(30, 30, 220, 255));
    SwapTarget t_ind = target_;
    t_ind.target_fb = out_rt_.handle();
    t_ind.host_color = host_rt_.texture();
    t_ind.sampleable_target = false;
    t_ind.target_matches_host_color = true;
    t_ind.host_version.content_version = 7u;
    t_ind.host_version.surface_id = 1u;
    ASSERT_TRUE(overlay_.present(t_ind, root));
    const auto& s_ind = overlay_.compositor().lastStats();
    EXPECT_EQ(s_ind.snapshot_copy_pixels, 0u);
    EXPECT_EQ(s_ind.seed_draws, 0u);
    EXPECT_EQ(s_ind.final_draws, 0u);
    EXPECT_EQ(s_ind.blit_count, 0u);
    EXPECT_EQ(s_ind.direct_read_epochs, 1u);

    // 2. Sampleable active attachment + ReadOnceEarly (D06/Z03/Z16): 0 seed, 0 blit, 0 final, 0 full RT.
    drawHostScene(Color(220, 30, 30, 255), Color(30, 30, 220, 255));
    SwapTarget t_att = target_;
    t_att.target_fb = host_rt_.handle();
    t_att.host_color = host_rt_.texture();
    t_att.sampleable_target = true;
    t_att.host_version.content_version = 8u;
    t_att.host_version.surface_id = 1u;
    ASSERT_TRUE(overlay_.present(t_att, root));
    const auto& s_att = overlay_.compositor().lastStats();
    EXPECT_EQ(s_att.snapshot_copy_pixels, 0u);
    EXPECT_EQ(s_att.seed_draws, 0u);
    EXPECT_EQ(s_att.final_draws, 0u);
    EXPECT_EQ(s_att.blit_count, 0u);
    EXPECT_EQ(s_att.direct_read_epochs, 1u);
    EXPECT_EQ(overlay_.compositor().targetPool()->activeCount(), 0u);
    const auto px_att = readTexture(host_rt_.texture());
    EXPECT_GT(channel(px_att, 160, 16, 0), 200);
    EXPECT_GT(channel(px_att, 160, 176, 2), 200);

    // 3. Z08: Bounded sharp-at-final consumer selects compact snapshot (strictly smaller than full viewport).
    panel.backdropRequirements(EffectRequirements::backdropBlur(8u, true, 6u, true));
    drawHostScene(Color(220, 30, 30, 255), Color(30, 30, 220, 255));
    ASSERT_TRUE(overlay_.present(t_att, root));
    const auto& s_compact = overlay_.compositor().lastStats();
    const uint64_t full_px = static_cast<uint64_t>(kW) * static_cast<uint64_t>(kH);
    EXPECT_EQ(s_compact.compact_snapshot_epochs, 1u);
    EXPECT_GT(s_compact.snapshot_copy_pixels, 0u);
    EXPECT_LT(s_compact.snapshot_copy_pixels, full_px);

    // 4. Z08/Z09: Undeclared conservative consumer under NoCopies fails without blitting.
    panel.backdropRequirements(EffectRequirements::conservative());
    SwapTarget t_strict = t_att;
    t_strict.strategy = CompositeStrategy{.read = ReadMethod::Auto, .fallback = FallbackPolicy::NoCopies};
    EXPECT_FALSE(overlay_.present(t_strict, root));
    EXPECT_EQ(overlay_.lastRouteDiagnostic().reason, RouteFailureReason::CopyForbidden);
    EXPECT_EQ(overlay_.compositor().lastStats().blit_count, 0u);
    EXPECT_EQ(overlay_.compositor().lastStats().snapshot_copy_pixels, 0u);
  }

  TEST_F(HostOverlayGpuFixture, CompactSnapshotR02MatchesFullSnapshotPixels) {
    BackdropPanel panel;
    panel.bounds(64.0f, 48.0f, 128.0f, 96.0f).usesBackdrop(true);
    panel.backdropRequirements(EffectRequirements::backdropBlur(16u, true, 6u, true));
    ColorRectFrame marker;
    marker.bounds(112.0f, 64.0f, 32.0f, 48.0f);
    marker.fill = Color(0, 255, 64, 255);
    Frame root;
    root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    root.addChild(&marker).addChild(&panel);

    auto runMode = [&](ReadMethod mode) {
      drawHostScene(Color(220, 30, 30, 255), Color(30, 30, 220, 255));
      SwapTarget t = target_;
      t.target_fb = host_rt_.handle();
      t.host_color = host_rt_.texture();
      t.sampleable_target = true;
      t.strategy = CompositeStrategy{.read = mode, .fallback = FallbackPolicy::AllowFallback};
      EXPECT_TRUE(overlay_.present(t, root));
      return readTexture(host_rt_.texture());
    };

    const auto full_px = runMode(ReadMethod::FullSnapshot);
    const auto compact_px = runMode(ReadMethod::Auto);
    const auto& s_compact = overlay_.compositor().lastStats();
    const uint64_t full_area = static_cast<uint64_t>(kW) * static_cast<uint64_t>(kH);
    EXPECT_GE(s_compact.compact_snapshot_epochs, 1u);
    EXPECT_GT(s_compact.snapshot_copy_pixels, 0u);
    EXPECT_LT(s_compact.snapshot_copy_pixels, full_area);

    int max_diff = 0;
    int mx = 0;
    int my = 0;
    int mc = 0;
    int mref = 0;
    int mgot = 0;
    for (std::size_t i = 0u; i < full_px.size(); ++i) {
      const int d = std::abs(static_cast<int>(full_px[i]) - static_cast<int>(compact_px[i]));
      if (d > max_diff) {
        max_diff = d;
        const std::size_t px_idx = i / 4u;
        mx = static_cast<int>(px_idx % kW);
        my = static_cast<int>(px_idx / kW);
        mc = static_cast<int>(i % 4u);
        mref = static_cast<int>(full_px[i]);
        mgot = static_cast<int>(compact_px[i]);
      }
    }
    EXPECT_LE(max_diff, 1) << "at (" << mx << "," << my << ") ch=" << mc << " full=" << mref << " compact=" << mgot
                           << " snap_px=" << s_compact.snapshot_copy_pixels;
  }

  TEST_F(HostOverlayGpuFixture, CompactSnapshotR03SmallCardUnknownShaderSecondCard) {
    struct UnknownShaderFrame final : Frame {
      bool saw_valid_full{false};
      bool saw_distinct_from_compact{false};
      void draw(Canvas& c) override {
        const bgfx::TextureHandle compact_h = c.backdropTexture(Bounds(120.0f, 120.0f, 24.0f, 24.0f));
        const bgfx::TextureHandle full_h = c.backdropTexture({});
        saw_valid_full = bgfx::isValid(full_h);
        saw_distinct_from_compact = bgfx::isValid(compact_h) && bgfx::isValid(full_h) && full_h.idx != compact_h.idx;
        if (saw_valid_full) {
          c.color(Color(255, 220, 0, 255)).rect(bounds());
        }
      }
    };

    BackdropPanel card1;
    UnknownShaderFrame unknown;
    BackdropPanel card2;
    card1.bounds(20.0f, 20.0f, 64.0f, 48.0f).usesBackdrop(true);
    card1.backdropRequirements(EffectRequirements::backdropBlur(8u, true, 6u, true));
    unknown.bounds(120.0f, 120.0f, 24.0f, 24.0f).usesBackdrop(true);
    unknown.backdropRequirements(EffectRequirements::backdropBlur(8u, true, 6u, true));
    card2.bounds(220.0f, 20.0f, 64.0f, 48.0f).usesBackdrop(true);
    card2.backdropRequirements(EffectRequirements::backdropBlur(8u, true, 6u, true));

    Frame root;
    root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    root.addChild(&card1).addChild(&unknown).addChild(&card2);

    auto runMode = [&](ReadMethod mode) {
      drawHostScene(Color(220, 20, 20, 255), Color(20, 20, 220, 255));
      SwapTarget t = target_;
      t.target_fb = host_rt_.handle();
      t.host_color = host_rt_.texture();
      t.sampleable_target = true;
      t.strategy = CompositeStrategy{.read = mode, .fallback = FallbackPolicy::AllowFallback};
      EXPECT_TRUE(overlay_.present(t, root));
      return readTexture(host_rt_.texture());
    };

    const auto full_px = runMode(ReadMethod::FullSnapshot);
    unknown.saw_valid_full = false;
    unknown.saw_distinct_from_compact = false;
    const auto r03_px = runMode(ReadMethod::Auto);
    EXPECT_TRUE(unknown.saw_valid_full);
    EXPECT_TRUE(unknown.saw_distinct_from_compact);
    EXPECT_GE(overlay_.compositor().lastStats().snapshot_copy_pixels,
              static_cast<uint64_t>(kW) * static_cast<uint64_t>(kH));

    auto checkRegion = [&](int x0, int y0, int x1, int y1, const char* label) {
      int max_diff = 0;
      for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
          for (int c = 0; c < 4; ++c) {
            const int d = std::abs(channel(full_px, x, y, c) - channel(r03_px, x, y, c));
            if (d > max_diff) {
              max_diff = d;
            }
          }
        }
      }
      EXPECT_LE(max_diff, 1) << label;
    };
    checkRegion(20, 20, 84, 68, "card1");
    checkRegion(120, 120, 144, 144, "unknown");
    checkRegion(220, 20, 284, 68, "card2");
  }

  TEST_F(HostOverlayGpuFixture, PartialCrossfadeZ06OpaqueVsTransparentTarget) {
    struct CrossfadePanel final : Frame {
      float intensity{0.0f};
      BackdropSpatialSpec spec{};
      void draw(Canvas& c) override {
        spec.enabled = true;
        spec.uniform_mode = true;
        spec.vibrancy = 1.0f;
        spec.brightness = 1.0f;
        spec.dither = 0.0f;
        spec.stop_count = 1u;
        spec.stops[0] = BackdropGradientStop{0.0f, intensity};
        c.drawBackdropSurface(bounds(), {.intensity = intensity, .tint = Color(0, 0, 0, 0), .spatial = &spec});
      }
    };

    CrossfadePanel panel;
    panel.bounds(64.0f, 32.0f, 160.0f, 112.0f).usesBackdrop(true);
    panel.backdropRequirements(EffectRequirements::backdropBlur(12u, false, 6u, true));
    Frame root;
    root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    root.addChild(&panel);

    constexpr float kLevels[4] = {0.0f, 2.5f, 5.0f, 10.0f};
    for (float intensity : kLevels) {
      panel.intensity = intensity;
      // Opaque target: direct ReadOnceEarly matches FullSnapshot.
      drawHostScene(Color(220, 30, 30, 255), Color(30, 30, 220, 255));
      SwapTarget t_full = target_;
      t_full.target_fb = host_rt_.handle();
      t_full.host_color = host_rt_.texture();
      t_full.sampleable_target = true;
      t_full.opaque_target = true;
      t_full.strategy = CompositeStrategy{.read = ReadMethod::FullSnapshot, .fallback = FallbackPolicy::AllowFallback};
      ASSERT_TRUE(overlay_.present(t_full, root));
      const auto ref_px = readTexture(host_rt_.texture());

      drawHostScene(Color(220, 30, 30, 255), Color(30, 30, 220, 255));
      SwapTarget t_auto = t_full;
      t_auto.strategy = CompositeStrategy{.read = ReadMethod::Auto, .fallback = FallbackPolicy::AllowFallback};
      ASSERT_TRUE(overlay_.present(t_auto, root));
      const auto got_px = readTexture(host_rt_.texture());
      EXPECT_EQ(overlay_.compositor().lastStats().direct_read_epochs, 1u) << "intensity=" << intensity;

      int max_diff = 0;
      int mx = 0;
      int my = 0;
      int mc = 0;
      int mref = 0;
      int mgot = 0;
      for (std::size_t i = 0u; i < ref_px.size(); ++i) {
        const int d = std::abs(static_cast<int>(ref_px[i]) - static_cast<int>(got_px[i]));
        if (d > max_diff) {
          max_diff = d;
          const std::size_t px_idx = i / 4u;
          mx = static_cast<int>(px_idx % kW);
          my = static_cast<int>(px_idx / kW);
          mc = static_cast<int>(i % 4u);
          mref = static_cast<int>(ref_px[i]);
          mgot = static_cast<int>(got_px[i]);
        }
      }
      EXPECT_LE(max_diff, 1) << "opaque intensity=" << intensity << " at (" << mx << "," << my << ") ch=" << mc
                             << " ref=" << mref << " got=" << mgot;

      // Transparent target with partial crossfade must preserve alpha cleanly.
      drawHostScene(Color(220, 30, 30, 128), Color(30, 30, 220, 128));
      SwapTarget t_tr = t_full;
      t_tr.opaque_target = false;
      t_tr.strategy = CompositeStrategy{.read = ReadMethod::FullSnapshot, .fallback = FallbackPolicy::AllowFallback};
      ASSERT_TRUE(overlay_.present(t_tr, root));
      const auto tr_px = readTexture(host_rt_.texture());
      EXPECT_GT(channel(tr_px, 144, 88, 3), 0) << "transparent alpha lost at intensity=" << intensity;
    }
  }

  TEST_F(HostOverlayGpuFixture, DirectReadD06OwnSceneMultiEpochStackZeroBlits) {
    BackdropPanel panels[4];
    for (int i = 0; i < 4; ++i) {
      panels[i].bounds(32.0f + static_cast<float>(i) * 32.0f, 24.0f + static_cast<float>(i) * 12.0f, 96.0f, 96.0f);
      panels[i].usesBackdrop(true);
      panels[i].backdropRequirements(EffectRequirements::backdropBlur(12u, false, 6u, true));
    }
    ColorRectFrame bg_top;
    bg_top.bounds(0.0f, 0.0f, static_cast<float>(kW), 96.0f);
    bg_top.fill = Color(220, 40, 40, 255);
    ColorRectFrame bg_bot;
    bg_bot.bounds(0.0f, 96.0f, static_cast<float>(kW), static_cast<float>(kH) - 96.0f);
    bg_bot.fill = Color(40, 40, 220, 255);

    auto runStack = [&](ReadMethod mode, CompositorStats& out_stats) {
      Frame stack_root;
      stack_root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
      stack_root.addChild(&bg_top).addChild(&bg_bot);
      for (auto& p : panels) {
        stack_root.addChild(&p);
      }
      FrameCompositor fc;
      fc.compositor().setStrategy(CompositeStrategy{.read = mode, .fallback = FallbackPolicy::AllowFallback});
      SwapTarget t = target_;
      t.target_fb = out_rt_.handle();
      t.host_color = BGFX_INVALID_HANDLE;
      t.sampleable_target = false;
      overlay_.onHostCapture({});
      {
        auto scope = overlay_.frame(t);
        EXPECT_TRUE(static_cast<bool>(scope));
        fc.renderTree(*scope, stack_root);
      }
      out_stats = fc.compositor().lastStats();
      return readTexture(out_rt_.texture());
    };

    CompositorStats full_stats{};
    CompositorStats auto_stats{};
    const auto full_px = runStack(ReadMethod::FullSnapshot, full_stats);
    const auto auto_px = runStack(ReadMethod::Auto, auto_stats);
    EXPECT_EQ(auto_stats.blit_count, 0u);
    EXPECT_EQ(auto_stats.snapshot_copy_pixels, 0u);
    EXPECT_GE(auto_stats.direct_read_epochs, 3u);

    for (std::size_t i = 0u; i < full_px.size(); ++i) {
      EXPECT_EQ(auto_px[i], full_px[i]) << "byte=" << i;
    }
  }

  TEST_F(HostOverlayGpuFixture, LocalReadVulkanCapabilitiesAndRoutingZ11) {
    const LocalReadSupport lr = queryRuntimeLocalReadSupport();
    if (!lr.supported) {
      GTEST_SKIP() << "Vulkan driver/bgfx build does not advertise BGFX_CAPS_LOCAL_READ";
    }
    EXPECT_TRUE(lr.requires_subpass_input);
    EXPECT_STREQ(lr.extension_name, "VK_KHR_dynamic_rendering_local_read");

    struct LocalTintFrame final : Frame {
      void draw(Canvas& c) override {
        c.color(Color(255, 255, 255, 64)).rect(bounds());
      }
    };

    // 1. Pixel-local op (max_neighbor_radius_px == 0) succeeds under LocalRead + StrictFail with 0 blits/copies.
    LocalTintFrame tint;
    tint.bounds(48.0f, 32.0f, 128.0f, 96.0f).usesBackdrop(true);
    tint.backdropRequirements(EffectRequirements::localColorOp());
    Frame tint_root;
    tint_root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    tint_root.addChild(&tint);

    drawHostScene(Color(220, 30, 30, 255), Color(30, 30, 220, 255));
    FrameCompositor fc_local;
    fc_local.compositor().setStrategy(
        CompositeStrategy{.read = ReadMethod::LocalRead, .fallback = FallbackPolicy::StrictFail});
    {
      SwapTarget t = target_;
      t.target_fb = host_rt_.handle();
      t.host_color = BGFX_INVALID_HANDLE;
      t.sampleable_target = false;
      overlay_.onHostCapture({});
      auto scope = overlay_.frame(t);
      ASSERT_TRUE(static_cast<bool>(scope));
      fc_local.renderOverlay(*scope, tint_root, host_rt_.texture(), true);
    }
    const auto& diag_ok = fc_local.compositor().lastRouteDiagnostic();
    EXPECT_FALSE(diag_ok.failed);
    EXPECT_EQ(diag_ok.actual, ReadMethod::LocalRead);
    EXPECT_EQ(fc_local.compositor().lastStats().blit_count, 0u);
    EXPECT_EQ(fc_local.compositor().lastStats().snapshot_copy_pixels, 0u);

    // 2. Neighborhood blur (max_neighbor_radius_px > 0) refuses under LocalRead + StrictFail with 0 blits.
    BackdropPanel blur_panel;
    blur_panel.bounds(48.0f, 32.0f, 128.0f, 96.0f).usesBackdrop(true);
    blur_panel.backdropRequirements(EffectRequirements::backdropBlur(12u, false, 6u, true));
    Frame blur_root;
    blur_root.bounds(0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH));
    blur_root.addChild(&blur_panel);

    drawHostScene(Color(220, 30, 30, 255), Color(30, 30, 220, 255));
    FrameCompositor fc_blur;
    fc_blur.compositor().setStrategy(
        CompositeStrategy{.read = ReadMethod::LocalRead, .fallback = FallbackPolicy::StrictFail});
    {
      SwapTarget t = target_;
      t.target_fb = host_rt_.handle();
      t.host_color = BGFX_INVALID_HANDLE;
      t.sampleable_target = false;
      overlay_.onHostCapture({});
      auto scope = overlay_.frame(t);
      ASSERT_TRUE(static_cast<bool>(scope));
      fc_blur.renderOverlay(*scope, blur_root, host_rt_.texture(), true);
    }
    const auto& diag_fail = fc_blur.compositor().lastRouteDiagnostic();
    EXPECT_TRUE(diag_fail.failed);
    EXPECT_EQ(diag_fail.reason, RouteFailureReason::LocalReadUnavailable);
    EXPECT_EQ(fc_blur.compositor().lastStats().blit_count, 0u);
    EXPECT_EQ(fc_blur.compositor().lastStats().snapshot_copy_pixels, 0u);
  }

}  // namespace reflet::test
