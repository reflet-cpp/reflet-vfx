#include "vfx_test_common.h"

namespace reflet::kit::vfx::test {

  TEST_F(VfxGpuFixture, BlurNoSharpFinalAndActiveTargetGuardD07Z05Z06) {
#if !REFLET_HAS_PROGRESSIVE_BLUR
    GTEST_SKIP() << "REFLET_ENABLE_PROGRESSIVE_BLUR is OFF";
    return;
#endif
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    TransientTargetPool<4> pool;
    Blur blur;
    BlurOptions opts{};
    opts.radius = 12.0f;
    opts.progressive.uniform_mode = true;
    opts.progressive.frame_seq = 1u;
    const Bounds roi{0.0f, 0.0f, 32.0f, 32.0f};
    opts.progressive.pyramid_roi = roi;
    blur.setTransientPool(&pool);
    ASSERT_TRUE(blur.prepare(64, 64, shaders_, opts, false));
    blur.resetPlanStats();
    EXPECT_EQ(blur.noSharpFinalCount(), 0u);
    EXPECT_EQ(blur.sharedPyramidHitCount(), 0u);

    // Uniform full-crossfade request with source_is_active_target == true succeeds using far-only shader.
    BackdropFilterRequest req{};
    req.view_id = 0;
    req.source = source_.handle();
    req.width = 64;
    req.height = 64;
    req.source_width = 64;
    req.source_height = 64;
    req.roi = &roi;
    req.shader_cache = &shaders_;
    req.target_pool = &pool;
    req.max_views = 8;
    req.opaque_dest = true;
    req.source_is_active_target = true;
    blur.applyPreparedBackdrop(req, opts);
    EXPECT_TRUE(req.handled);
    EXPECT_GT(blur.noSharpFinalCount(), 0u);

#if REFLET_HAS_PIXEL_CACHE
    // Repeat within same frame_seq hits shared pyramid and still uses no-sharp final shader.
    const uint64_t nosharp_after_first = blur.noSharpFinalCount();
    BackdropFilterRequest req_hit = req;
    req_hit.view_id = 4;
    req_hit.handled = false;
    req_hit.views_consumed = 0;
    blur.applyPreparedBackdrop(req_hit, opts);
    EXPECT_TRUE(req_hit.handled);
    EXPECT_EQ(req_hit.views_consumed, 1u);
    EXPECT_GT(blur.sharedPyramidHitCount(), 0u);
    EXPECT_GT(blur.noSharpFinalCount(), nosharp_after_first);
#endif
    bgfx::frame();

    // Non-uniform progressive blur with source_is_active_target == true MUST refuse safely.
    BlurOptions non_uniform = opts;
    non_uniform.progressive = BlurProgressiveConfig::bottomChrome(12.0f, 0.25f);
    non_uniform.progressive.frame_seq = 2u;
    BackdropFilterRequest req_refuse = req;
    req_refuse.view_id = 0;
    req_refuse.handled = false;
    req_refuse.views_consumed = 0;
    blur.applyPreparedBackdrop(req_refuse, non_uniform);
    EXPECT_FALSE(req_refuse.handled);
    EXPECT_EQ(blur.lastViewsConsumed(), 0u);

    // Partial crossfade on translucent dest (Z06 negative) with active target MUST refuse safely.
    BlurOptions partial_trans = opts;
    partial_trans.radius = 5.0f;
    partial_trans.progressive.frame_seq = 3u;
    BackdropFilterRequest req_trans = req;
    req_trans.view_id = 0;
    req_trans.handled = false;
    req_trans.views_consumed = 0;
    req_trans.opaque_dest = false;
    blur.applyPreparedBackdrop(req_trans, partial_trans);
    EXPECT_FALSE(req_trans.handled);
    EXPECT_EQ(blur.lastViewsConsumed(), 0u);

    blur.resetPlanStats();
    EXPECT_EQ(blur.noSharpFinalCount(), 0u);
    EXPECT_EQ(blur.sharedPyramidHitCount(), 0u);

    pool.releaseAll();
    blur.shutdown();
  }

  // ---------------------------------------------------------------------------
  // Standalone ProgressiveBlur decoupling tests
  // ---------------------------------------------------------------------------

  TEST(ProgressiveBlurStandaloneTest, ConfigPresetsZeroRadiusGuardAndRequirements) {
    static_assert(std::is_same_v<VfxKit::Blur, Blur>);
    static_assert(std::is_same_v<VfxKit::ProgressiveBlur, ProgressiveBlur>);

    ProgressiveBlur pblur(16.0f);
    EXPECT_FLOAT_EQ(pblur.maxRadius(), 16.0f);
    EXPECT_FALSE(pblur.isInitialized());
    EXPECT_EQ(std::string_view(pblur.nodeName()), "ProgressiveBlur");
    EXPECT_TRUE(pblur.config().enabled);
    EXPECT_FALSE(pblur.config().uniform_mode);

    const uint64_t rev0 = pblur.filterRevision();
    const ProgressiveBlurConfig bottom = ProgressiveBlurConfig::bottomChrome(14.0f, 0.35f);
    pblur.setConfig(bottom);
    EXPECT_TRUE(pblur.config().enabled);
    EXPECT_FALSE(pblur.config().uniform_mode);
    EXPECT_EQ(pblur.config().stop_count, bottom.stop_count);
    EXPECT_GT(pblur.filterRevision(), rev0);

    // Non-uniform progressive blur must declare positive sampling radius and sharp final sampling.
    const EffectRequirements req_active = pblur.requirements();
    EXPECT_TRUE(req_active.declared);
    EXPECT_GT(req_active.max_neighbor_radius_px, 0u);
    EXPECT_TRUE(req_active.needs_sharp_at_final);

    // Attempting to force uniform_mode via setConfig() is normalized back to non-uniform.
    ProgressiveBlurConfig forced_uniform = ProgressiveBlurConfig::radialGradient(0.0f, 12.0f);
    forced_uniform.uniform_mode = true;
    pblur.setConfig(forced_uniform);
    EXPECT_FALSE(pblur.config().uniform_mode);
    EXPECT_TRUE(pblur.config().enabled);

    // Zero effective radius returns localColorOp() and rejects apply() / applyPreparedBackdrop().
    pblur.setMaxRadius(0.0f);
    const EffectRequirements req_zero = pblur.requirements();
    EXPECT_EQ(req_zero.max_neighbor_radius_px, 0u);
    EXPECT_FALSE(req_zero.needs_sharp_at_final);
    EXPECT_EQ(pblur.effectPassCount(), 0u);
    EXPECT_EQ(pblur.viewCount(), 0u);
    EXPECT_FLOAT_EQ(pblur.padding(), 0.0f);
    EXPECT_FALSE(pblur.apply(0, BGFX_INVALID_HANDLE, 64, 64));
    EXPECT_EQ(pblur.lastViewsConsumed(), 0u);

    BackdropFilterRequest bfreq{};
    ProgressiveBlurOptions zero_opts{};
    zero_opts.max_radius = 0.0f;
    zero_opts.config = bottom;
    pblur.applyPreparedBackdrop(bfreq, zero_opts);
    EXPECT_FALSE(bfreq.handled);
    EXPECT_EQ(bfreq.views_consumed, 0u);

    // Zero-intensity spatial stops also trip the guard even when max_radius > 0.
    ProgressiveBlurOptions zero_ramp_opts{};
    zero_ramp_opts.max_radius = 16.0f;
    zero_ramp_opts.config = ProgressiveBlurConfig::bottomChrome(0.0f, 0.25f);
    EXPECT_FLOAT_EQ(ProgressiveBlur::effectiveMaxRadius(zero_ramp_opts), 0.0f);
    EXPECT_FLOAT_EQ(ProgressiveBlur::effectiveMaxRadius(ProgressiveBlurOptions{
                        .max_radius = std::numeric_limits<float>::quiet_NaN(), .config = bottom}),
                    0.0f);

    // Preset converted via toBlurOptions always enforces non-uniform spatial mode.
    ProgressiveBlurOptions valid_opts{};
    valid_opts.max_radius = 12.0f;
    valid_opts.config = ProgressiveBlurConfig::bottomChrome(12.0f, 0.25f);
    valid_opts.config.uniform_mode = true;
    const BlurOptions blur_opts = ProgressiveBlur::toBlurOptions(valid_opts);
    EXPECT_TRUE(blur_opts.progressive.enabled);
    EXPECT_FALSE(blur_opts.progressive.uniform_mode);
    EXPECT_FLOAT_EQ(blur_opts.radius, 12.0f);
  }

  TEST_F(VfxGpuFixture, BackdropFilterSplitsUniformBlurProgressiveBlurAndPureAlpha) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }
    registerVfxKit();

    // 1. Pure alpha/tint request (radius == 0) must NOT be claimed by VFX hook.
    {
      BackdropFilterRequest alpha_req{};
      alpha_req.view_id = 0;
      alpha_req.source = source_.handle();
      alpha_req.width = 64;
      alpha_req.height = 64;
      alpha_req.params = PostEffectParams{0.0f};
      alpha_req.shader_cache = &shaders_;
      alpha_req.max_views = 10;
      events::emit<events::BackdropFilter>(alpha_req);
      EXPECT_FALSE(alpha_req.handled);
      EXPECT_EQ(alpha_req.views_consumed, 0u);
    }

    // 2. Zero-intensity spatial ramp (bottomChrome(0, 0.25)) must also stay unclaimed.
    {
      const ProgressiveBlurConfig zero_ramp = ProgressiveBlurConfig::bottomChrome(0.0f, 0.25f);
      BackdropFilterRequest zero_prog_req{};
      zero_prog_req.view_id = 0;
      zero_prog_req.source = source_.handle();
      zero_prog_req.width = 64;
      zero_prog_req.height = 64;
      zero_prog_req.params = PostEffectParams{12.0f, 0.0f, 1.0f, 0.0f, &zero_ramp};
      zero_prog_req.shader_cache = &shaders_;
      zero_prog_req.max_views = 10;
      events::emit<events::BackdropFilter>(zero_prog_req);
      EXPECT_FALSE(zero_prog_req.handled);
      EXPECT_EQ(zero_prog_req.views_consumed, 0u);
    }

    // 3. Uniform blur (no spatial ramp) routes through Blur and handles the request.
    {
      BackdropFilterRequest uniform_req{};
      uniform_req.view_id = 0;
      uniform_req.source = source_.handle();
      uniform_req.width = 64;
      uniform_req.height = 64;
      uniform_req.params = PostEffectParams{8.0f};
      uniform_req.shader_cache = &shaders_;
      uniform_req.max_views = 10;
      events::emit<events::BackdropFilter>(uniform_req);
      EXPECT_TRUE(uniform_req.handled);
      EXPECT_GT(uniform_req.views_consumed, 0u);
      bgfx::frame();
    }

    // 4. Spatial progressive ramp (bottomChrome) routes through ProgressiveBlur and handles the request.
    {
      const ProgressiveBlurConfig prog = ProgressiveBlurConfig::bottomChrome(12.0f, 0.25f);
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

    // 5. ProgressiveBlur zero-radius applyToTarget refuses without modifying target.
    {
      ProgressiveBlur pblur(12.0f);
      EXPECT_FALSE(pblur.applyToTarget(0, source_.handle(), 64, 64, BGFX_INVALID_HANDLE, nullptr,
                                       PostEffectParams{0.0f}, shaders_));
      EXPECT_EQ(pblur.lastViewsConsumed(), 0u);
    }

    unregisterVfxKit();
  }

}  // namespace reflet::kit::vfx::test
