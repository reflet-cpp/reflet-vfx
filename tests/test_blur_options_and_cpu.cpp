#include "vfx_test_common.h"

namespace reflet::kit::vfx::test {

  TEST(BlurConfigTest, DefaultsProgressiveConfigAndSetters) {
    BlurOptions opts{};
    EXPECT_EQ(opts.type, BlurType::DualKawase);
    EXPECT_FLOAT_EQ(opts.radius, 8.0f);
    EXPECT_FLOAT_EQ(opts.sample_step, 1.0f);
    EXPECT_EQ(opts.downsample_levels, 0u);
    EXPECT_FALSE(opts.use_compute);
    EXPECT_EQ(opts.quality, BlurQuality::Auto);
    EXPECT_EQ(opts.format, BlurFormat::Auto);
    EXPECT_FALSE(opts.opaque_backdrop);
    EXPECT_EQ(opts.precision, BlurPrecision::Auto);
    EXPECT_EQ(opts.update_interval_frames, Blur::defaultUpdateInterval());

    // Progressive blur config helpers and clamping.
    BlurProgressiveConfig disabled{};
    EXPECT_FLOAT_EQ(disabled.sampleIntensity(0.5f), 0.0f);
    EXPECT_FLOAT_EQ(disabled.maxIntensity(), 0.0f);
    EXPECT_FLOAT_EQ(disabled.sampleStrength(0.5f), 0.0f);

    const BlurProgressiveConfig horiz = BlurProgressiveConfig::horizontalGradient(4.0f, 20.0f);
    EXPECT_EQ(horiz.direction, BlurGradientDirection::Horizontal);
    EXPECT_FLOAT_EQ(horiz.sampleIntensity(-0.5f), 4.0f);
    EXPECT_FLOAT_EQ(horiz.sampleIntensity(1.5f), 20.0f);
    EXPECT_FLOAT_EQ(horiz.maxIntensity(), 20.0f);
    EXPECT_NEAR(horiz.sampleStrength(0.5f), 0.6f, 0.05f);

    const BlurProgressiveConfig top = BlurProgressiveConfig::topChrome(16.0f, 0.5f);
    EXPECT_EQ(top.stop_count, 3u);
    EXPECT_FLOAT_EQ(top.sampleIntensity(0.0f), 16.0f);
    EXPECT_FLOAT_EQ(top.sampleIntensity(0.75f), 0.0f);

    const BlurProgressiveConfig radial = BlurProgressiveConfig::radialGradient(0.0f, 10.0f);
    EXPECT_EQ(radial.direction, BlurGradientDirection::Radial);
    EXPECT_FLOAT_EQ(radial.sampleIntensity(0.0f), 0.0f);
    EXPECT_FLOAT_EQ(radial.sampleIntensity(1.0f), 10.0f);

    // Deterministic dither seed in [0, 1).
    const float seed0 = Blur::nextDitherSeed(42u);
    EXPECT_FLOAT_EQ(seed0, Blur::nextDitherSeed(42u));
    EXPECT_GE(seed0, 0.0f);
    EXPECT_LT(seed0, 1.0f);

    // Instance setters and safe shutdown without GPU.
    Blur blur;
    EXPECT_FALSE(blur.isInitialized());
    EXPECT_EQ(blur.nodeName(), std::string_view("Blur"));
    blur.setRadius(-5.0f);
    EXPECT_FLOAT_EQ(blur.radius(), 0.0f);
    blur.setDownsampleLevels(255u);
    EXPECT_EQ(blur.downsampleLevels(), Downsampler::kMaxLevels);
    blur.setUpdateIntervalFrames(0u);
    EXPECT_EQ(blur.updateIntervalFrames(), 1u);
    blur.setQuality(BlurQuality::Fast);
    EXPECT_EQ(blur.quality(), BlurQuality::Fast);
    blur.setType(BlurType::Gaussian);
    EXPECT_EQ(blur.type(), BlurType::Gaussian);
    blur.setPrecision(BlurPrecision::Half);
    EXPECT_EQ(blur.precision(), BlurPrecision::Half);
    blur.setProgressive(horiz);
    EXPECT_EQ(blur.progressive(), horiz);
    EXPECT_FALSE(blur.willHitPyramidCache(BGFX_INVALID_HANDLE, 64, 64, PostEffectParams{8.0f}));

    blur.releaseTargets();
    blur.shutdown();
    blur.shutdown();
    EXPECT_FALSE(blur.isInitialized());
  }

  TEST_F(VfxGpuFixture, BlurInvalidParamsQualityTiersAndRePrepare) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    Blur blur;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    EXPECT_FALSE(blur.prepare(0, 64, shaders_, BlurOptions{}));
    EXPECT_FALSE(blur.prepare(64, 0, shaders_, BlurOptions{}));
    EXPECT_FALSE(blur.prepare(64, 64, shaders_, BlurOptions{.radius = -1.0f}));
    EXPECT_FALSE(blur.prepare(64, 64, shaders_, BlurOptions{.radius = nan}));
    EXPECT_FALSE(blur.prepare(64, 64, shaders_, BlurOptions{.radius = inf}));
    EXPECT_FALSE(blur.prepare(64, 64, shaders_, BlurOptions{.sample_step = 0.0f}));
    EXPECT_FALSE(blur.prepare(64, 64, shaders_, BlurOptions{.sample_step = nan}));
    EXPECT_FALSE(blur.prepare(64, 64, shaders_,
                              BlurOptions{.downsample_levels = static_cast<uint8_t>(Downsampler::kMaxLevels + 1u)}));
    EXPECT_FALSE(blur.prepare(64, 64, shaders_, BlurOptions{.type = static_cast<BlurType>(99)}));
    EXPECT_FALSE(blur.prepare(64, 64, shaders_, BlurOptions{.format = static_cast<BlurFormat>(99)}));
    EXPECT_FALSE(blur.prepare(64, 64, shaders_, BlurOptions{.precision = static_cast<BlurPrecision>(99)}));

    // Safe shutdown and re-prepare across quality tiers.
    for (const BlurQuality q : {BlurQuality::Auto, BlurQuality::Fast, BlurQuality::Balanced, BlurQuality::Quality}) {
      BlurOptions opts{};
      opts.quality = q;
      opts.radius = 10.0f;
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, true));
      EXPECT_TRUE(blur.isInitialized());
      const bgfx::TextureHandle out = blur.processToTexture(0, source_.handle());
      EXPECT_TRUE(bgfx::isValid(out));
      bgfx::frame();

      blur.shutdown();
      EXPECT_FALSE(blur.isInitialized());
    }
  }

  // ---------------------------------------------------------------------------
  // Stage 3 G08 / B01-B03 BlurPlan & resource lifetime contract
  // ---------------------------------------------------------------------------

  TEST_F(VfxGpuFixture, BlurPlanCacheAndG08Contract) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    static_assert(std::is_trivially_copyable_v<BlurPlanKey>);
    static_assert(std::is_trivially_copyable_v<BlurPlan>);

    Texture src_b;
    ASSERT_TRUE(src_b.create2D(64, 64));

    // B01/B03: Smooth 60-step radius sweep [0..250] compiles at most 3 structural plans (active_passes 1, 2, 3).
    {
      Blur blur;
      BlurOptions opts{};
      opts.type = BlurType::DualKawase;
      opts.radius = 24.0f;
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, false));
      blur.resetPlanStats();

      for (int i = 0; i < 60; ++i) {
        const float r = static_cast<float>(i) * (250.0f / 59.0f);
        const PostEffectParams params{r};
        EXPECT_TRUE(blur.applyToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, nullptr, params, shaders_));
        bgfx::frame();
      }
      // Warm canReusePrepared() hit must not mutate options_.radius (G08).
      EXPECT_FLOAT_EQ(blur.radius(), 24.0f);
      EXPECT_LE(blur.planCompileCount(), 3u);
      EXPECT_GE(blur.planCacheHits(), 57u);
      blur.shutdown();
    }

    // G08: Cold applyToTarget() must leave options_ aligned with prepared GPU state so subsequent setters sync cleanly.
    {
      Blur blur;
      blur.setDownsampleLevels(1u);
      blur.setRadius(8.0f);
      const PostEffectParams params{24.0f};
      EXPECT_TRUE(
          blur.applyToTarget(0, source_.handle(), 64, 64, 32, 32, BGFX_INVALID_HANDLE, nullptr, params, shaders_));
      EXPECT_EQ(blur.downsampleLevels(), 0u);
      EXPECT_FLOAT_EQ(blur.radius(), 24.0f);
      bgfx::frame();

      blur.setDownsampleLevels(1u);
      blur.setRadius(12.0f);
      EXPECT_EQ(blur.downsampleLevels(), 1u);
      EXPECT_FLOAT_EQ(blur.radius(), 12.0f);
      EXPECT_TRUE(bgfx::isValid(blur.process(0, source_.handle(), 64, 64)));
      bgfx::frame();
      blur.shutdown();
    }

    // B02: Alternating background sources through events::BackdropFilter keep planCompileCount flat.
    {
      registerVfxKit();
      const Bounds roi{0.0f, 0.0f, 32.0f, 32.0f};
      BlurProgressiveConfig prog = BlurProgressiveConfig::bottomChrome(14.0f, 0.25f);
      prog.frame_seq = 1u;

      auto dispatchOnce = [&](bgfx::TextureHandle tex, uint64_t seq) {
        prog.frame_seq = seq;
        BackdropFilterRequest req{};
        req.view_id = 0;
        req.source = tex;
        req.width = req.height = 64;
        req.roi = &roi;
        req.params = PostEffectParams{14.0f, 0.0f, 1.0f, 0.0f, &prog};
        req.shader_cache = &shaders_;
        req.max_views = 10;
        events::emit<events::BackdropFilter>(req);
        EXPECT_TRUE(req.handled);
        bgfx::frame();
      };

      dispatchOnce(source_.handle(), 1u);
      dispatchOnce(src_b.handle(), 2u);
      dispatchOnce(source_.handle(), 3u);
      dispatchOnce(src_b.handle(), 4u);
      unregisterVfxKit();
    }

    // B01/B03: Mode parity (DualKawase, Frosted, Gaussian, Box), pooled vs owned, and A-A / A-B-A / A-B-C reuse.
    {
      Blur blur;
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, BlurOptions{.radius = 8.0f}, false));
      blur.resetPlanStats();

      // A-A, A-B-A, A-B-C across distinct radius buckets & modes.
      const BlurType modes[] = {BlurType::DualKawase, BlurType::Frosted, BlurType::Gaussian, BlurType::Box};
      for (const BlurType mode : modes) {
        BlurOptions opts{};
        opts.type = mode;
        opts.radius = 12.0f;
        ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, true));
        EXPECT_TRUE(bgfx::isValid(blur.processToTexture(0, source_.handle())));
        bgfx::frame();
      }
      const uint64_t compiles_after_modes = blur.planCompileCount();
      EXPECT_LE(compiles_after_modes, 4u);

      // Repeating DualKawase hits the bounded LRU<8> cache with 0 new compiles.
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, BlurOptions{.type = BlurType::DualKawase, .radius = 12.0f}, true));
      EXPECT_TRUE(bgfx::isValid(blur.processToTexture(0, source_.handle())));
      EXPECT_EQ(blur.planCompileCount(), compiles_after_modes);
      EXPECT_GE(blur.planCacheHits(), 1u);
      bgfx::frame();

      // Pooled OOM fails cleanly with 0 views consumed (G08).
      TransientTargetPool<1> tiny_pool;
      blur.setTransientPool(&tiny_pool);
      BlurOptions pooled_opts{};
      pooled_opts.type = BlurType::DualKawase;
      pooled_opts.radius = 12.0f;
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, pooled_opts, false));
      EXPECT_FALSE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, nullptr));
      EXPECT_EQ(blur.lastViewsConsumed(), 0u);
      EXPECT_EQ(tiny_pool.activeCount(), 0u);
      blur.setTransientPool(nullptr);
      blur.shutdown();
    }

#if REFLET_HAS_PROGRESSIVE_BLUR
    // B01/B03: Warm progressive frames perform 0 extra stop sorts; distinct float radii miss pixel cache.
    {
      TransientTargetPool<4> pool;
      Blur blur;
      BlurOptions opts{};
      opts.radius = 12.0f;
      opts.progressive = BlurProgressiveConfig::bottomChrome(12.0f, 0.25f);
      opts.progressive.frame_seq = 1u;
      const Bounds roi{0.0f, 0.0f, 16.0f, 16.0f};
      opts.progressive.pyramid_roi = roi;
      blur.setTransientPool(&pool);
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, false));
      blur.resetPlanStats();

      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
      const uint64_t sorts_after_first = blur.stopSortCount();
      const uint64_t compiles_after_first = blur.planCompileCount();
      EXPECT_EQ(compiles_after_first, 1u);
      bgfx::frame();

      // Repeat with identical stops & changing source -> 0 new sorts and 0 new plan compiles.
      ASSERT_TRUE(blur.applyPreparedToTarget(0, src_b.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
      EXPECT_EQ(blur.stopSortCount(), sorts_after_first);
      EXPECT_EQ(blur.planCompileCount(), compiles_after_first);
      EXPECT_GE(blur.planCacheHits(), 1u);

      // Pixel cache equality stays strictly tighter than plan equality (never rounds float radius).
      const PostEffectParams exact_params{12.0f, 0.0f, 1.0f, 0.0f, &opts.progressive};
      const PostEffectParams slight_params{12.1f, 0.0f, 1.0f, 0.0f, &opts.progressive};
#if REFLET_HAS_PIXEL_CACHE
      EXPECT_TRUE(blur.willHitPyramidCache(src_b.handle(), 64, 64, exact_params, &roi));
      EXPECT_FALSE(blur.willHitPyramidCache(src_b.handle(), 64, 64, slight_params, &roi));
#else
      EXPECT_FALSE(blur.willHitPyramidCache(src_b.handle(), 64, 64, exact_params, &roi));
      EXPECT_FALSE(blur.willHitPyramidCache(src_b.handle(), 64, 64, slight_params, &roi));
#endif
      pool.releaseAll();
      blur.shutdown();
    }
#endif

    // G08: Pool destroy + recreate mismatch must not alias leased output slots.
    {
      Blur blur;
      {
        TransientTargetPool<4> pool1;
        blur.setTransientPool(&pool1);
        ASSERT_TRUE(blur.prepare(64, 64, shaders_, BlurOptions{.radius = 8.0f}, true));
        EXPECT_TRUE(bgfx::isValid(blur.processToTexture(0, source_.handle())));
        EXPECT_EQ(pool1.activeCount(), 1u);
        // pool1 destroyed before detach -> simulate stale pointer reuse safety.
      }
      TransientTargetPool<4> pool2;
      blur.setTransientPool(&pool2);
      EXPECT_EQ(pool2.activeCount(), 0u);
      EXPECT_TRUE(bgfx::isValid(blur.processToTexture(0, source_.handle())));
      EXPECT_EQ(pool2.activeCount(), 1u);
      blur.setTransientPool(nullptr);
      blur.shutdown();
    }

    src_b.destroy();
  }

  // ---------------------------------------------------------------------------
  // Stage 4 B05 / B07 / B09 pyramid split, styling isolation & hysteresis
  // ---------------------------------------------------------------------------

  TEST_F(VfxGpuFixture, BlurPyramidSplitStylingAndHysteresisB05B07B09) {
#if !REFLET_HAS_PIXEL_CACHE || !REFLET_HAS_PROGRESSIVE_BLUR
    GTEST_SKIP() << "REFLET_ENABLE_PIXEL_CACHE or REFLET_ENABLE_PROGRESSIVE_BLUR is OFF";
#else
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    Texture src_b;
    ASSERT_TRUE(src_b.create2D(64, 64));

    // B05: Pool releaseAll() eviction falls back cleanly to executing the ready BlurPlan with 0 recompiles.
    {
      TransientTargetPool<4> pool;
      Blur blur;
      BlurOptions opts{};
      opts.radius = 12.0f;
      opts.progressive.uniform_mode = true;
      opts.progressive.frame_seq = 1u;
      const Bounds roi{0.0f, 0.0f, 16.0f, 16.0f};
      opts.progressive.pyramid_roi = roi;
      blur.setTransientPool(&pool);
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, false));
      blur.resetPlanStats();

      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
      EXPECT_EQ(blur.planCompileCount(), 1u);
      const uint64_t passes_cold = blur.blurPassCount();
      EXPECT_GT(passes_cold, 0u);
      bgfx::frame();

      // Pyramid hit: 0 blur passes.
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
      EXPECT_EQ(blur.blurPassCount(), passes_cold);
      bgfx::frame();

      // Evict pool leases: fallback must re-run blur passes using the ALREADY compiled plan (0 recompiles).
      pool.releaseAll();
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
      EXPECT_EQ(blur.planCompileCount(), 1u);
      EXPECT_GT(blur.blurPassCount(), passes_cold);
      pool.releaseAll();
      blur.shutdown();
    }

#if REFLET_HAS_PROGRESSIVE_BLUR
    // B07: Composite-only styling (vibrancy/brightness/dither/radii) keeps pyramid valid (0 blur passes);
    // moving a panel inside covered pyramid_roi reuses pyramid; moving outside reruns using ready plan.
    {
      TransientTargetPool<4> pool;
      Blur blur;
      BlurOptions opts{};
      opts.radius = 12.0f;
      opts.progressive.uniform_mode = true;
      opts.progressive.frame_seq = 1u;
      const Bounds covered_roi{0.0f, 0.0f, 32.0f, 32.0f};
      const Bounds inner_roi{4.0f, 4.0f, 16.0f, 16.0f};
      const Bounds outside_roi{40.0f, 40.0f, 16.0f, 16.0f};
      opts.progressive.pyramid_roi = covered_roi;
      blur.setTransientPool(&pool);
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, false));
      blur.resetPlanStats();

      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &covered_roi, 8));
      const uint64_t passes_after_first = blur.blurPassCount();
      const uint64_t compiles_after_first = blur.planCompileCount();
      const uint64_t rev_before_style = blur.filterRevision();
      bgfx::frame();

      // Composite-only styling update: revision bumps (for CachedSurface B08), pyramid runs 0 blur passes.
      BlurProgressiveConfig styled = opts.progressive;
      styled.vibrancy = 1.4f;
      styled.brightness = 1.15f;
      styled.dither = 0.5f;
      styled.corner_radii_px = CornerRadii(6.0f);
      blur.setProgressive(styled);
      EXPECT_GT(blur.filterRevision(), rev_before_style);
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &inner_roi, 8));
      EXPECT_EQ(blur.blurPassCount(), passes_after_first);
      EXPECT_EQ(blur.planCompileCount(), compiles_after_first);
      bgfx::frame();

      // Move panel outside covered pyramid_roi: reruns blur using cached plan (0 recompiles).
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &outside_roi, 8));
      EXPECT_GT(blur.blurPassCount(), passes_after_first);
      EXPECT_EQ(blur.planCompileCount(), compiles_after_first);
      pool.releaseAll();
      blur.shutdown();
    }

    // B09: Adaptive pixel-cache hysteresis disables retention after sustained misses while keeping BlurPlan warm,
    // re-enables after stable repeats, and respects ForceOn / ForceOff.
    {
      TransientTargetPool<4> pool;
      Blur blur;
      BlurOptions opts{};
      opts.radius = 12.0f;
      opts.progressive.uniform_mode = true;
      opts.progressive.frame_seq = 1u;
      const Bounds roi{0.0f, 0.0f, 16.0f, 16.0f};
      opts.progressive.pyramid_roi = roi;
      blur.setTransientPool(&pool);
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, false));
      blur.resetPlanStats();
      EXPECT_EQ(blur.pixelCacheMode(), PixelCacheMode::Auto);
      EXPECT_TRUE(blur.pixelCacheRetentionEnabled());

      // 12 consecutive misses (changing source every frame) disable pixel retention while keeping BlurPlan warm.
      for (int i = 0; i < 12; ++i) {
        const bgfx::TextureHandle tex = (i % 2 == 0) ? source_.handle() : src_b.handle();
        ASSERT_TRUE(blur.applyPreparedToTarget(0, tex, 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
        bgfx::frame();
      }
      EXPECT_FALSE(blur.pixelCacheRetentionEnabled());
      EXPECT_EQ(blur.planCompileCount(), 1u);
      EXPECT_GE(blur.pixelCacheMissStreak(), PixelCacheHysteresis::kDisableAfterMisses);

      // 6 consecutive identical frames re-enable pixel retention and then hit with 0 blur passes.
      for (int i = 0; i < 6; ++i) {
        ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
        bgfx::frame();
      }
      EXPECT_TRUE(blur.pixelCacheRetentionEnabled());
      const uint64_t passes_retained = blur.blurPassCount();
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
      EXPECT_EQ(blur.blurPassCount(), passes_retained);
      bgfx::frame();

      // ForceOff never retains/hits; ForceOn always retains.
      blur.setPixelCacheMode(PixelCacheMode::ForceOff);
      EXPECT_FALSE(blur.pixelCacheRetentionEnabled());
      const uint64_t passes_before_off = blur.blurPassCount();
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
      EXPECT_GT(blur.blurPassCount(), passes_before_off);
      bgfx::frame();

      blur.setPixelCacheMode(PixelCacheMode::ForceOn);
      EXPECT_TRUE(blur.pixelCacheRetentionEnabled());
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
      const uint64_t passes_on = blur.blurPassCount();
      bgfx::frame();
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
      EXPECT_EQ(blur.blurPassCount(), passes_on);

      // Planned shared-epoch (disjoint 2-panel) sequence reuses pyramid immediately even after
      // single-panel hysteresis disabled retention, and re-enables retention cleanly.
      blur.setPixelCacheMode(PixelCacheMode::Auto);
      for (int i = 0; i < 12; ++i) {
        opts.progressive.frame_seq = static_cast<uint64_t>(10 + i);
        opts.progressive.pyramid_roi = roi;
        ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, false));
        ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
        bgfx::frame();
      }
      EXPECT_FALSE(blur.pixelCacheRetentionEnabled());

      const Bounds panel_a{0.0f, 0.0f, 16.0f, 16.0f};
      const Bounds panel_b{32.0f, 0.0f, 16.0f, 16.0f};
      const Bounds shared_union{0.0f, 0.0f, 48.0f, 16.0f};
      opts.progressive.pyramid_roi = shared_union;
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, false));
      for (int e = 0; e < 4; ++e) {
        opts.progressive.frame_seq = static_cast<uint64_t>(100 + e);
        ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, false));
        const uint64_t passes_before_a = blur.blurPassCount();
        ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &panel_a, 8));
        const uint64_t passes_after_a = blur.blurPassCount();
        EXPECT_GT(passes_after_a, passes_before_a);
        // Second panel in the same planned shared epoch MUST hit the pyramid (1 view, 0 extra blur passes).
        ASSERT_TRUE(blur.applyPreparedToTarget(4, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &panel_b, 8));
        EXPECT_EQ(blur.lastViewsConsumed(), 1u);
        EXPECT_EQ(blur.blurPassCount(), passes_after_a);
        bgfx::frame();
      }
      EXPECT_TRUE(blur.pixelCacheRetentionEnabled());

      // ForceOff must still disable retention even for planned shared epochs.
      blur.setPixelCacheMode(PixelCacheMode::ForceOff);
      opts.progressive.frame_seq = 200u;
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, false));
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &panel_a, 8));
      const uint64_t passes_off_a = blur.blurPassCount();
      ASSERT_TRUE(blur.applyPreparedToTarget(4, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &panel_b, 8));
      EXPECT_GT(blur.blurPassCount(), passes_off_a);

      pool.releaseAll();
      blur.shutdown();
    }
#endif

    src_b.destroy();
#endif
  }

  // ---------------------------------------------------------------------------
  // Stage 6 D01-D03, D06-D07, Z05-Z06, F02/Z08
  // ---------------------------------------------------------------------------

  TEST(VfxCpuContracts, ShouldSharePyramidRoiAndUniformNoSharpD01D07Z06) {
    // D01-D03: 4K opposite corners must NOT share a single pyramid ROI; adjacent panels SHOULD merge.
    static_assert(
        !shouldSharePyramidRoi(Bounds{0.0f, 0.0f, 200.0f, 200.0f}, Bounds{3640.0f, 1960.0f, 200.0f, 200.0f}, 32.0f));
    static_assert(
        shouldSharePyramidRoi(Bounds{100.0f, 100.0f, 200.0f, 200.0f}, Bounds{240.0f, 100.0f, 200.0f, 200.0f}, 32.0f));
    EXPECT_FALSE(shouldSharePyramidRoi(Bounds{0.0f, 0.0f, 0.0f, 100.0f}, Bounds{0.0f, 0.0f, 100.0f, 100.0f}, 8.0f));
    EXPECT_FALSE(shouldSharePyramidRoi(Bounds{std::numeric_limits<float>::quiet_NaN(), 0.0f, 100.0f, 100.0f},
                                       Bounds{0.0f, 0.0f, 100.0f, 100.0f}, 8.0f));

    // D07/Z05/Z06: canUseUniformNoSharp positive & negative boundaries.
    BlurOptions non_uniform{};
    non_uniform.progressive = BlurProgressiveConfig::bottomChrome(12.0f, 0.25f);
    EXPECT_FALSE(Blur::canUseUniformNoSharp(non_uniform, 1.0f, true));

    BlurOptions uniform_styled{};
    uniform_styled.progressive.uniform_mode = true;
    uniform_styled.progressive.vibrancy = 1.15f;
    uniform_styled.progressive.brightness = 1.05f;
    uniform_styled.progressive.dither = 1.0f;
    EXPECT_TRUE(Blur::canUseUniformNoSharp(uniform_styled, 1.0f, true));
    EXPECT_TRUE(Blur::canUseUniformNoSharp(uniform_styled, 0.999f, false));
    EXPECT_FALSE(Blur::canUseUniformNoSharp(uniform_styled, 0.5f, true));

    BlurOptions uniform_neutral{};
    uniform_neutral.progressive.uniform_mode = true;
    uniform_neutral.progressive.vibrancy = 1.0f;
    uniform_neutral.progressive.brightness = 1.0f;
    uniform_neutral.progressive.dither = 0.0f;
    EXPECT_TRUE(Blur::canUseUniformNoSharp(uniform_neutral, 0.5f, true));
    EXPECT_FALSE(Blur::canUseUniformNoSharp(uniform_neutral, 0.5f, false));

    uniform_neutral.progressive.brightness = 1.1f;
    EXPECT_FALSE(Blur::canUseUniformNoSharp(uniform_neutral, 0.5f, true));
    uniform_neutral.progressive.brightness = 1.0f;
    uniform_neutral.progressive.dither = 0.01f;
    EXPECT_FALSE(Blur::canUseUniformNoSharp(uniform_neutral, 0.5f, true));

    // F02/Z08: Blur::requirements() reflects ReadOnceEarly vs ReadAtFinal accurately.
    Blur blur(12.0f);
    BlurProgressiveConfig prog_u{};
    prog_u.uniform_mode = true;
    prog_u.vibrancy = 1.08f;
    blur.setProgressive(prog_u);
    const EffectRequirements req_full = blur.requirements();
    EXPECT_TRUE(req_full.declared);
    EXPECT_EQ(req_full.source_role, SourceRole::ReadOnceEarly);
    EXPECT_FALSE(req_full.needs_sharp_at_final);
    EXPECT_TRUE(req_full.allows_coord_remap);
    EXPECT_GE(req_full.max_neighbor_radius_px, 24u);
    BlurOptions expected_opts{};
    expected_opts.radius = 12.0f;
    expected_opts.progressive = prog_u;
    EXPECT_EQ(req_full.max_neighbor_radius_px, Blur::computeTotalSampleHaloPx(expected_opts));

    blur.setRadius(5.0f);
    const EffectRequirements req_styled_cf = blur.requirements();
    EXPECT_EQ(req_styled_cf.source_role, SourceRole::ReadAtFinal);
    EXPECT_TRUE(req_styled_cf.needs_sharp_at_final);

    prog_u.vibrancy = 1.0f;
    prog_u.brightness = 1.0f;
    prog_u.dither = 0.0f;
    blur.setProgressive(prog_u);
    const EffectRequirements req_neutral_cf = blur.requirementsForTarget(true);
    EXPECT_EQ(req_neutral_cf.source_role, SourceRole::ReadOnceEarly);
    EXPECT_FALSE(req_neutral_cf.needs_sharp_at_final);
    const EffectRequirements req_neutral_trans = blur.requirementsForTarget(false);
    EXPECT_EQ(req_neutral_trans.source_role, SourceRole::ReadAtFinal);
    EXPECT_TRUE(req_neutral_trans.needs_sharp_at_final);

    blur.setRadius(0.0f);
    EXPECT_EQ(blur.requirements().max_neighbor_radius_px, 0u);

    // F04/Z10: Disabled ConditionalField collapses to 1-byte empty tag (0 bytes with [[no_unique_address]]).
    static_assert(sizeof(EmptyField<Blur::BlurPyramidCacheFieldTag>) == 1u);
    static_assert(sizeof(ConditionalField<false, Blur::BlurPyramidCacheState, Blur::BlurPyramidCacheFieldTag>) == 1u);
    static_assert(sizeof(Blur::BlurPyramidCacheState) > 64u);
    EXPECT_GT(sizeof(Blur::BlurPyramidCacheState),
              sizeof(ConditionalField<false, Blur::BlurPyramidCacheState, Blur::BlurPyramidCacheFieldTag>));
  }

}  // namespace reflet::kit::vfx::test
