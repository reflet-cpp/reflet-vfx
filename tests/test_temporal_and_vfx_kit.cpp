#include "vfx_test_common.h"

namespace reflet::kit::vfx::test {

  // ---------------------------------------------------------------------------
  // VfxKit metadata & BackdropFilter lifecycle
  // ---------------------------------------------------------------------------

  TEST(VfxKitTraitsTest, KitInfoMatchesSpecification) {
    constexpr KitInfo info = VfxKit::info();
    EXPECT_EQ(std::string_view(info.name), "reflet.kit.vfx");
    EXPECT_EQ(info.version.major, 1u);
    EXPECT_EQ(info.version.minor, 0u);
    EXPECT_EQ(info.version.patch, 0u);
    EXPECT_EQ(std::string_view(info.domain), "vfx");
  }

  TEST(VfxKitLifecycleTest, RegisterUnregisterWithoutGpuIsSafe) {
    unregisterVfxKit();
    EXPECT_FALSE(isVfxKitRegistered());

    registerVfxKit();
    EXPECT_TRUE(isVfxKitRegistered());
    // Idempotent duplicate registration.
    registerVfxKit();
    EXPECT_TRUE(isVfxKitRegistered());

    // Dispatch with invalid request degrades safely.
    BackdropFilterRequest req{};
    events::emit<events::BackdropFilter>(req);
    EXPECT_FALSE(req.handled);
    EXPECT_EQ(req.views_consumed, 0u);

    unregisterVfxKit();
    EXPECT_FALSE(isVfxKitRegistered());
    // Idempotent duplicate unregistration.
    unregisterVfxKit();
    EXPECT_FALSE(isVfxKitRegistered());
  }

  TEST_F(VfxGpuFixture, BackdropFilterDispatchOnNoopBackend) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    registerVfxKit();
    ASSERT_TRUE(isVfxKitRegistered());

    // Already-handled request is untouched.
    {
      BackdropFilterRequest handled_req{};
      handled_req.handled = true;
      handled_req.source = source_.handle();
      handled_req.width = 64;
      handled_req.height = 64;
      handled_req.shader_cache = &shaders_;
      events::emit<events::BackdropFilter>(handled_req);
      EXPECT_TRUE(handled_req.handled);
      EXPECT_EQ(handled_req.views_consumed, 0u);
    }

    // Invalid parameters are rejected cleanly.
    {
      BackdropFilterRequest bad_req{};
      bad_req.source = BGFX_INVALID_HANDLE;
      bad_req.width = 64;
      bad_req.height = 64;
      bad_req.shader_cache = &shaders_;
      events::emit<events::BackdropFilter>(bad_req);
      EXPECT_FALSE(bad_req.handled);

      bad_req.source = source_.handle();
      bad_req.width = 0;
      events::emit<events::BackdropFilter>(bad_req);
      EXPECT_FALSE(bad_req.handled);

      bad_req.width = 64;
      bad_req.shader_cache = nullptr;
      events::emit<events::BackdropFilter>(bad_req);
      EXPECT_FALSE(bad_req.handled);

      bad_req.shader_cache = &shaders_;
      bad_req.max_views = 0;
      events::emit<events::BackdropFilter>(bad_req);
      EXPECT_FALSE(bad_req.handled);
    }

    // Valid dispatch with sufficient view budget handles safely on Noop.
    {
      BackdropFilterRequest valid_req{};
      valid_req.view_id = 0;
      valid_req.source = source_.handle();
      valid_req.width = 64;
      valid_req.height = 64;
      valid_req.params = PostEffectParams{8.0f};
      valid_req.shader_cache = &shaders_;
      valid_req.max_views = 10;
      events::emit<events::BackdropFilter>(valid_req);
      EXPECT_TRUE(valid_req.handled);
      EXPECT_GT(valid_req.views_consumed, 0u);
      bgfx::frame();
    }

    // Progressive config dispatch via params.p[2] + user_data.
    {
      const BlurProgressiveConfig prog = BlurProgressiveConfig::bottomChrome(12.0f, 0.25f);
      BackdropFilterRequest prog_req{};
      prog_req.view_id = 0;
      prog_req.source = source_.handle();
      prog_req.width = 64;
      prog_req.height = 64;
      prog_req.params = PostEffectParams{12.0f, 0.0f, 1.0f, 0.0f, &prog};
      prog_req.shader_cache = &shaders_;
      prog_req.max_views = 10;
      events::emit<events::BackdropFilter>(prog_req);
      EXPECT_TRUE(prog_req.handled);
      EXPECT_GT(prog_req.views_consumed, 0u);
      bgfx::frame();
    }

    // After unregister, requests are no longer handled.
    unregisterVfxKit();
    EXPECT_FALSE(isVfxKitRegistered());
    {
      BackdropFilterRequest post_req{};
      post_req.source = source_.handle();
      post_req.width = 64;
      post_req.height = 64;
      post_req.params = PostEffectParams{8.0f};
      post_req.shader_cache = &shaders_;
      post_req.max_views = 10;
      events::emit<events::BackdropFilter>(post_req);
      EXPECT_FALSE(post_req.handled);
      EXPECT_EQ(post_req.views_consumed, 0u);
    }
  }

  // ---------------------------------------------------------------------------
  // Blur
  // ---------------------------------------------------------------------------

  TEST_F(VfxGpuFixture, UnregisterKeepsResourcesOfIndependentBlur) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }
    Blur blur;
    ASSERT_TRUE(blur.prepare(64, 64, shaders_, BlurOptions{}, true));
    registerVfxKit();
    auto& cache = VfxShaderCache::instance();
    const auto texture = cache.ensureFallbackWhiteTexture();
    ASSERT_TRUE(bgfx::isValid(texture));
    unregisterVfxKit();
    EXPECT_EQ(cache.ensureFallbackWhiteTexture().idx, texture.idx);
    EXPECT_TRUE(bgfx::isValid(blur.processToTexture(0, source_.handle())));
    bgfx::frame();
  }

  TEST_F(VfxGpuFixture, PreparedBlurRejectsInvalidOrUnrecordableRequests) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }
    TransientTargetPool<1> small_pool;
    Blur blur;
    BlurOptions opts{};
    opts.radius = 12.0f;
    opts.progressive.uniform_mode = true;
    opts.progressive.frame_seq = 7u;
    const PostEffectParams params{opts.radius, 0.0f, 1.0f, 0.0f, &opts.progressive};
    ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts));
    const auto source = source_.handle();
    const Bounds roi{8, 8, 32, 32};
    ASSERT_EQ(blur.passCount(), 4u);
    EXPECT_FALSE(blur.applyPreparedToTarget(0, source, 64, 64, BGFX_INVALID_HANDLE, &roi, 3));
    EXPECT_EQ(blur.lastViewsConsumed(), 0u);
    ASSERT_TRUE(blur.applyPreparedToTarget(0, source, 64, 64, BGFX_INVALID_HANDLE, &roi, 4));
    EXPECT_EQ(blur.lastViewsConsumed(), 4u);
    EXPECT_FALSE(blur.applyToTarget(4, BGFX_INVALID_HANDLE, 64, 64, BGFX_INVALID_HANDLE, &roi, params, shaders_));
    EXPECT_EQ(blur.lastViewsConsumed(), 0u);
    for (const Bounds invalid : {Bounds{}, Bounds{72, 0, 4, 4}, Bounds{0, 0, -1, 5},
                                 Bounds{0, std::numeric_limits<float>::quiet_NaN(), 4, 4}}) {
      EXPECT_FALSE(blur.applyToTarget(4, source, 64, 64, BGFX_INVALID_HANDLE, &invalid, params, shaders_));
      EXPECT_EQ(blur.lastViewsConsumed(), 0u);
    }
    blur.setTransientPool(&small_pool);
    EXPECT_FALSE(blur.applyToTarget(4, source, 64, 64, BGFX_INVALID_HANDLE, &roi, params, shaders_));
    EXPECT_EQ(blur.lastViewsConsumed(), 0u);
    EXPECT_EQ(small_pool.activeCount(), 0u);
    blur.setTransientPool(nullptr);
    EXPECT_FALSE(blur.applyPreparedToTarget(4, source, 64, 64, BGFX_INVALID_HANDLE, nullptr));
    EXPECT_EQ(blur.lastViewsConsumed(), 0u);
    blur.releaseTargets();
    EXPECT_FALSE(blur.applyPreparedToTarget(4, source, 64, 64, BGFX_INVALID_HANDLE, nullptr));
    EXPECT_EQ(blur.lastViewsConsumed(), 0u);
    bgfx::frame();
  }

#if REFLET_HAS_PROGRESSIVE_BLUR
  TEST_F(VfxGpuFixture, SpatialBlurFitsExactViewBudget) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }
    Blur blur;
    BlurOptions opts{};
    opts.radius = 24.0f;
    opts.progressive = BlurProgressiveConfig::bottomChrome(opts.radius, 0.25f);
    ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts));
    ASSERT_EQ(blur.passCount(), 7u);
    EXPECT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, nullptr, 7));
    EXPECT_EQ(blur.lastViewsConsumed(), 7u);
    bgfx::frame();
  }

  TEST_F(VfxGpuFixture, CachedPyramidRequiresCurrentLeaseAndConsumerCoverage) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }
    TransientTargetPool<4> pool;
    Blur blur;
    BlurOptions opts{};
    opts.radius = 12.0f;
    opts.progressive.uniform_mode = true;
    opts.progressive.frame_seq = 1u;
    const Bounds roi{0, 0, 16, 16};
    const Bounds outside{48, 48, 16, 16};
    opts.progressive.pyramid_roi = roi;
    blur.setTransientPool(&pool);
    ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts));
    const auto source = source_.handle();
    ASSERT_TRUE(blur.applyPreparedToTarget(0, source, 64, 64, BGFX_INVALID_HANDLE, &roi, 4));
    EXPECT_EQ(pool.activeCount(), 1u);
    blur.setTransientPool(nullptr);
    blur.setTransientPool(&pool);
    BackdropFilterRequest request{};
    request.view_id = 4;
    request.source = source;
    request.width = request.height = 64;
    request.max_views = 1;
    request.roi = &roi;
    blur.applyPreparedBackdrop(request);
    ASSERT_TRUE(request.handled);
    EXPECT_EQ(request.views_consumed, 1u);
    EXPECT_EQ(request.write_bounds.width, 17.0f);
    // D07/Z05: uniform full-crossfade uses kBlurUniformNoSharp and never samples s_sharp on cache hit.
    EXPECT_EQ(request.source_bounds.width, 0.0f);
    EXPECT_EQ(blur.lastViewsConsumed(), 1u);
    EXPECT_FALSE(blur.applyPreparedToTarget(5, source, 64, 64, BGFX_INVALID_HANDLE, &outside, 1));
    EXPECT_FALSE(blur.applyPreparedToTarget(5, source, 64, 64, BGFX_INVALID_HANDLE, nullptr, 1));
    pool.releaseAll();
    const uint8_t reused = pool.acquire(16, 16);
    ASSERT_NE(reused, TransientTargetPoolBase::kInvalidSlot);
    EXPECT_FALSE(blur.applyPreparedToTarget(5, source, 64, 64, BGFX_INVALID_HANDLE, &roi, 1));
    blur.shutdown();
    EXPECT_EQ(pool.activeCount(), 1u);
    pool.releaseAll();
    bgfx::frame();
  }
#endif

  // ---------------------------------------------------------------------------
  // Upsampler
  // ---------------------------------------------------------------------------

  TEST(UpsamplerStandaloneTest, DefaultsGuardsAndSafeShutdown) {
    Upsampler up;
    EXPECT_FALSE(up.isPrepared());
    EXPECT_EQ(up.levels(), 0u);
    EXPECT_FLOAT_EQ(up.filterRadius(), 1.0f);
    EXPECT_FLOAT_EQ(up.blendWeight(), 1.0f);
    EXPECT_EQ(up.blendMode(), UpsampleBlend::Replace);
    EXPECT_EQ(up.viewCount(), 1u);
    EXPECT_EQ(std::string_view(up.nodeName()), "Upsampler");
    EXPECT_FALSE(bgfx::isValid(up.outputTexture()));

    up.setFilterRadius(0.0f);
    EXPECT_FLOAT_EQ(up.filterRadius(), 1.0f);
    up.setFilterRadius(-3.0f);
    EXPECT_FLOAT_EQ(up.filterRadius(), 1.0f);
    up.setFilterRadius(2.0f);
    EXPECT_FLOAT_EQ(up.filterRadius(), 2.0f);
    up.setBlendWeight(0.6f);
    EXPECT_FLOAT_EQ(up.blendWeight(), 0.6f);
    up.setBlendMode(UpsampleBlend::Additive);
    EXPECT_EQ(up.blendMode(), UpsampleBlend::Additive);
    up.setInputSize(32, 32);
    up.setUpdateIntervalFrames(2u);
    up.invalidateTemporalCache();

    up.releaseTargets();
    up.shutdown();
    EXPECT_FALSE(up.isPrepared());
  }

  TEST_F(VfxGpuFixture, UpsamplerInvalidParamsNoopRenderAndRePrepare) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    Upsampler up;
    EXPECT_FALSE(up.prepare(shaders_, 0, 64, 1));
    EXPECT_FALSE(up.prepare(shaders_, 64, 0, 1));
    EXPECT_FALSE(up.prepare(shaders_, 64, 64, 0));
    EXPECT_FALSE(up.prepare(shaders_, 64, 64, static_cast<uint8_t>(Upsampler::kMaxLevels + 1u)));
    EXPECT_FALSE(bgfx::isValid(up.processSingle(0, source_.handle(), 32, 32)));
    EXPECT_FALSE(bgfx::isValid(up.processPyramid(0, source_.handle(), 32, 32)));

    ASSERT_TRUE(up.prepare(shaders_, 64, 64, 2));
    EXPECT_TRUE(up.isPrepared());
    EXPECT_FALSE(bgfx::isValid(up.processSingle(0, BGFX_INVALID_HANDLE, 32, 32)));
    EXPECT_FALSE(bgfx::isValid(up.processSingle(0, source_.handle(), 0, 32)));
    EXPECT_FALSE(bgfx::isValid(up.processSingle(0, source_.handle(), 32, 0)));

    for (const UpsampleBlend blend : {UpsampleBlend::Replace, UpsampleBlend::Additive, UpsampleBlend::Alpha}) {
      up.setBlendMode(blend);
      EXPECT_TRUE(bgfx::isValid(up.processSingle(0, source_.handle(), 32, 32)));
      bgfx::frame();
    }
    EXPECT_TRUE(bgfx::isValid(up.processPyramid(0, source_.handle(), 16, 16)));
    bgfx::frame();

    up.shutdown();
    EXPECT_FALSE(up.isPrepared());
    ASSERT_TRUE(up.prepare(shaders_, 32, 32, 1));
    EXPECT_TRUE(up.isPrepared());
    up.shutdown();
  }

  // ---------------------------------------------------------------------------
  // FrameInterpolator
  // ---------------------------------------------------------------------------

  TEST(FrameInterpolatorStandaloneTest, DefaultsGuardsAndSafeShutdown) {
    FrameInterpolator fi;
    EXPECT_FALSE(fi.isPrepared());
    EXPECT_EQ(fi.mode(), FrameGenMode::Blend);
    EXPECT_EQ(fi.passCount(), 1u);
    EXPECT_EQ(std::string_view(fi.nodeName()), "FrameInterpolator");
    EXPECT_FALSE(bgfx::isValid(fi.outputTexture()));
    EXPECT_FALSE(bgfx::isValid(fi.flowTexture()));
    EXPECT_FALSE(fi.pushKeyFrame(0, BGFX_INVALID_HANDLE));
    EXPECT_FALSE(bgfx::isValid(fi.generate(0, 0.5f)));

    fi.releaseTargets();
    fi.shutdown();
    EXPECT_FALSE(fi.isPrepared());
  }

  TEST_F(VfxGpuFixture, FrameInterpolatorInvalidParamsModesNoopRenderAndRePrepare) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    Texture frame_b;
    ASSERT_TRUE(frame_b.create2D(64, 64));

    FrameInterpolator fi;
    EXPECT_FALSE(fi.prepare(shaders_, 0, 64));
    EXPECT_FALSE(fi.prepare(shaders_, 64, 0));

    for (const FrameGenMode mode : {FrameGenMode::Blend, FrameGenMode::MotionCompensated, FrameGenMode::BlockMatch,
                                    FrameGenMode::Extrapolate, FrameGenMode::Adaptive}) {
      ASSERT_TRUE(fi.prepare(shaders_, 64, 64, mode));
      EXPECT_TRUE(fi.isPrepared());
      EXPECT_EQ(fi.mode(), mode);
      EXPECT_EQ(fi.passCount(), mode == FrameGenMode::Blend ? 1u : 2u);

      // Missing key frames returns invalid handle safely.
      fi.setKeyFrames(BGFX_INVALID_HANDLE, BGFX_INVALID_HANDLE);
      EXPECT_FALSE(bgfx::isValid(fi.generate(0, 0.5f)));

      fi.setKeyFrames(source_.handle(), frame_b.handle());
      EXPECT_TRUE(bgfx::isValid(fi.generate(0, 0.5f)));
      bgfx::frame();
    }

    // Single-source paced generation path.
    TemporalPacer pacer(2, 0);
    ASSERT_TRUE(fi.prepare(shaders_, 64, 64, FrameGenMode::Blend));
    EXPECT_TRUE(fi.pushKeyFrame(0, source_.handle()));
    EXPECT_TRUE(bgfx::isValid(fi.generatePaced(1, frame_b.handle(), pacer)));
    bgfx::frame();

    fi.shutdown();
    EXPECT_FALSE(fi.isPrepared());
    ASSERT_TRUE(fi.prepare(shaders_, 32, 32, FrameGenMode::Blend));
    EXPECT_TRUE(fi.isPrepared());
    fi.shutdown();
  }

  // ---------------------------------------------------------------------------
  // Stage 2 G03 / G07 regressions
  // ---------------------------------------------------------------------------

  TEST_F(VfxGpuFixture, VfxViewsConsumedMatchesActualG07) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    // Blur temporal hit: lastViewsConsumed() is 0, so evaluate() must advance next_view by 0.
    {
      Blur blur;
      BlurOptions opts{};
      opts.radius = 12.0f;
      opts.update_interval_frames = 2u;
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, true));
      RenderNodeContext ctx{.next_view = 0, .input = source_.handle()};
      const auto out0 = blur.evaluate(ctx);
      ASSERT_TRUE(bgfx::isValid(out0));
      EXPECT_GT(blur.lastViewsConsumed(), 0u);
      EXPECT_EQ(ctx.next_view, blur.lastViewsConsumed());
      bgfx::frame();

      ctx.next_view = 0;
      const auto out1 = blur.evaluate(ctx);
      ASSERT_TRUE(bgfx::isValid(out1));
      EXPECT_EQ(blur.lastViewsConsumed(), 0u);
      EXPECT_EQ(ctx.next_view, blur.lastViewsConsumed());
      bgfx::frame();

      // Failed evaluate() must advance 0 views and report 0 consumed.
      ctx.next_view = 0;
      ctx.input = BGFX_INVALID_HANDLE;
      EXPECT_FALSE(bgfx::isValid(blur.evaluate(ctx)));
      EXPECT_EQ(blur.lastViewsConsumed(), 0u);
      EXPECT_EQ(ctx.next_view, 0u);
      blur.shutdown();
    }

#if REFLET_HAS_PROGRESSIVE_BLUR
    // Blur pyramid hit: applyPreparedBackdrop consumes 1 view (< full passCount(false)).
    {
      TransientTargetPool<4> pool;
      Blur blur;
      BlurOptions opts{};
      opts.radius = 12.0f;
      opts.progressive.uniform_mode = true;
      opts.progressive.frame_seq = 1u;
      const Bounds roi{0, 0, 16, 16};
      opts.progressive.pyramid_roi = roi;
      blur.setTransientPool(&pool);
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts));
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 4));
      EXPECT_EQ(blur.lastViewsConsumed(), blur.passCount(false));

      BackdropFilterRequest req{};
      req.view_id = 4;
      req.source = source_.handle();
      req.width = req.height = 64;
      req.max_views = 1;
      req.roi = &roi;
      blur.applyPreparedBackdrop(req);
      ASSERT_TRUE(req.handled);
      EXPECT_EQ(req.views_consumed, 1u);
      EXPECT_EQ(blur.lastViewsConsumed(), 1u);
      EXPECT_LT(blur.lastViewsConsumed(), blur.passCount(false));
      pool.releaseAll();
      blur.shutdown();
    }
#endif

    // Bloom temporal hit must advance next_view by 0.
    {
      Bloom bloom;
      ASSERT_TRUE(bloom.prepare(shaders_, 64, 64, 3, 1.0f, 0.4f));
      bloom.setUpdateIntervalFrames(2u);
      RenderNodeContext ctx{.next_view = 0, .input = source_.handle()};
      ASSERT_TRUE(bgfx::isValid(bloom.evaluate(ctx)));
      EXPECT_EQ(ctx.next_view, bloom.viewCount());
      bgfx::frame();

      ctx.next_view = 0;
      ASSERT_TRUE(bgfx::isValid(bloom.evaluate(ctx)));
      EXPECT_EQ(ctx.next_view, 0u);
      bgfx::frame();
      bloom.shutdown();
    }

    // Downsampler temporal hit must advance next_view by 0.
    {
      Downsampler ds;
      ASSERT_TRUE(ds.prepare(shaders_, 64, 64, 2));
      ds.setUpdateIntervalFrames(2u);
      RenderNodeContext ctx{.next_view = 0, .input = source_.handle()};
      ASSERT_TRUE(bgfx::isValid(ds.evaluate(ctx)));
      EXPECT_EQ(ctx.next_view, ds.levels());
      bgfx::frame();

      ctx.next_view = 0;
      ASSERT_TRUE(bgfx::isValid(ds.evaluate(ctx)));
      EXPECT_EQ(ctx.next_view, 0u);
      bgfx::frame();
      ds.shutdown();
    }

    // Upsampler temporal hit must advance next_view by 0.
    {
      Upsampler up;
      ASSERT_TRUE(up.prepare(shaders_, 64, 64, 2));
      up.setUpdateIntervalFrames(2u);
      RenderNodeContext ctx{.next_view = 0, .input = source_.handle()};
      ASSERT_TRUE(bgfx::isValid(up.evaluate(ctx)));
      EXPECT_EQ(ctx.next_view, 1u);
      bgfx::frame();

      ctx.next_view = 0;
      ASSERT_TRUE(bgfx::isValid(up.evaluate(ctx)));
      EXPECT_EQ(ctx.next_view, 0u);
      bgfx::frame();

      // Upsampler::processPyramid must invalidate cache when detail_levels[1] changes
      // and reset cadence for the new key.
      Texture detail_a;
      Texture detail_b;
      ASSERT_TRUE(detail_a.create2D(32, 32));
      ASSERT_TRUE(detail_b.create2D(32, 32));
      const bgfx::TextureHandle details_first[2] = {source_.handle(), detail_a.handle()};
      const bgfx::TextureHandle details_second[2] = {source_.handle(), detail_b.handle()};
      ASSERT_TRUE(bgfx::isValid(up.processPyramid(0, source_.handle(), 16, 16, details_first, 2)));
      EXPECT_EQ(up.lastViewsConsumed(), up.levels());
      bgfx::frame();
      ASSERT_TRUE(bgfx::isValid(up.processPyramid(0, source_.handle(), 16, 16, details_first, 2)));
      EXPECT_EQ(up.lastViewsConsumed(), 0u);
      bgfx::frame();
      ASSERT_TRUE(bgfx::isValid(up.processPyramid(0, source_.handle(), 16, 16, details_second, 2)));
      EXPECT_EQ(up.lastViewsConsumed(), up.levels());
      bgfx::frame();
      // Fresh cadence interval after key mismatch: next identical frame skips.
      ASSERT_TRUE(bgfx::isValid(up.processPyramid(0, source_.handle(), 16, 16, details_second, 2)));
      EXPECT_EQ(up.lastViewsConsumed(), 0u);
      bgfx::frame();
      detail_b.destroy();
      detail_a.destroy();
      up.shutdown();
    }
  }

  TEST_F(VfxGpuFixture, VfxBloomThresholdAndBlurCacheKeysG03) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    // Bloom::setThreshold() must invalidate cached paced output.
    {
      Bloom bloom;
      ASSERT_TRUE(bloom.prepare(shaders_, 64, 64, 3, 1.0f, 0.4f));
      bloom.setUpdateIntervalFrames(2u);
      RenderNodeContext ctx{.next_view = 0, .input = source_.handle()};
      ASSERT_TRUE(bgfx::isValid(bloom.evaluate(ctx)));
      bgfx::frame();

      bloom.setThreshold(2.5f);
      ctx.next_view = 0;
      ASSERT_TRUE(bgfx::isValid(bloom.evaluate(ctx)));
      EXPECT_EQ(ctx.next_view, bloom.viewCount());
      bgfx::frame();
      bloom.shutdown();
    }

#if REFLET_HAS_PROGRESSIVE_BLUR
    // Blur::setQuality() and setProgressive() must invalidate pyramid cache; canonical-equal preserves it.
    {
      TransientTargetPool<4> pool;
      Blur blur;
      BlurOptions opts{};
      opts.radius = 12.0f;
      opts.quality = BlurQuality::Balanced;
      opts.progressive = BlurProgressiveConfig::verticalGradient(0.0f, 12.0f);
      opts.progressive.frame_seq = 1u;
      const Bounds roi{0, 0, 16, 16};
      opts.progressive.pyramid_roi = roi;
      const PostEffectParams params{opts.radius, 0.0f, 1.0f, 0.0f, &opts.progressive};
      blur.setTransientPool(&pool);
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts));
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
      EXPECT_TRUE(blur.willHitPyramidCache(source_.handle(), 64, 64, params, &roi));

      // Canonical equal setProgressive keeps cache valid.
      blur.setProgressive(opts.progressive);
      EXPECT_TRUE(blur.willHitPyramidCache(source_.handle(), 64, 64, params, &roi));

      // Quality change must invalidate pyramid cache.
      blur.setQuality(BlurQuality::Fast);
      EXPECT_FALSE(blur.willHitPyramidCache(source_.handle(), 64, 64, params, &roi));

      // Rebuild cache, then effective progressive change must invalidate pyramid cache.
      opts.quality = BlurQuality::Fast;
      ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts));
      ASSERT_TRUE(blur.applyPreparedToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, &roi, 8));
      EXPECT_TRUE(blur.willHitPyramidCache(source_.handle(), 64, 64, params, &roi));

      BlurProgressiveConfig changed = BlurProgressiveConfig::horizontalGradient(0.0f, 12.0f);
      changed.frame_seq = 1u;
      changed.pyramid_roi = roi;
      blur.setProgressive(changed);
      const PostEffectParams changed_params{opts.radius, 0.0f, 1.0f, 0.0f, &changed};
      EXPECT_FALSE(blur.willHitPyramidCache(source_.handle(), 64, 64, changed_params, &roi));
      pool.releaseAll();
      blur.shutdown();
    }
#endif
  }

}  // namespace reflet::kit::vfx::test
