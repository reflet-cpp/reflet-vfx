#include "vfx_test_common.h"

namespace reflet::kit::vfx::test {

  // ---------------------------------------------------------------------------
  // Bloom
  // ---------------------------------------------------------------------------

  TEST(BloomStandaloneTest, DefaultsGuardsAndSafeShutdown) {
    Bloom bloom;
    EXPECT_FALSE(bloom.isPrepared());
    EXPECT_EQ(bloom.mipLevels(), 0u);
    EXPECT_EQ(bloom.width(), 0u);
    EXPECT_EQ(bloom.height(), 0u);
    EXPECT_EQ(bloom.viewCount(), 0u);
    EXPECT_EQ(std::string_view(bloom.nodeName()), "Bloom");
    EXPECT_FALSE(bgfx::isValid(bloom.outputTexture()));

    bloom.setThreshold(1.5f);
    EXPECT_FLOAT_EQ(bloom.threshold(), 1.5f);
    bloom.setIntensity(0.75f);
    EXPECT_FLOAT_EQ(bloom.intensity(), 0.75f);
    bloom.setUpdateIntervalFrames(2u);
    bloom.invalidateTemporalCache();

    bloom.releaseTargets();
    bloom.shutdown();
    EXPECT_FALSE(bloom.isPrepared());
  }

  TEST_F(VfxGpuFixture, BloomInvalidParamsNoopRenderAndRePrepare) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    Bloom bloom;
    EXPECT_FALSE(bloom.prepare(shaders_, 0, 64));
    EXPECT_FALSE(bloom.prepare(shaders_, 64, 0));
    EXPECT_FALSE(bloom.prepare(shaders_, 64, 64, 0));
    EXPECT_FALSE(bloom.prepare(shaders_, 64, 64, static_cast<uint8_t>(Bloom::kMaxMipLevels + 1u)));
    EXPECT_FALSE(bgfx::isValid(bloom.process(0, source_.handle())));

    ASSERT_TRUE(bloom.prepare(shaders_, 64, 64, 3, 1.0f, 0.4f));
    EXPECT_TRUE(bloom.isPrepared());
    EXPECT_EQ(bloom.mipLevels(), 3u);
    EXPECT_FALSE(bgfx::isValid(bloom.process(0, BGFX_INVALID_HANDLE)));
    EXPECT_TRUE(bgfx::isValid(bloom.process(0, source_.handle())));
    bgfx::frame();

    Bloom moved(std::move(bloom));
    EXPECT_FALSE(bloom.isPrepared());
    EXPECT_TRUE(moved.isPrepared());
    moved.shutdown();
    EXPECT_FALSE(moved.isPrepared());

    // Re-prepare after shutdown.
    ASSERT_TRUE(moved.prepare(shaders_, 32, 32, 2));
    EXPECT_TRUE(moved.isPrepared());
    moved.shutdown();
  }

  // ---------------------------------------------------------------------------
  // CasSharpen
  // ---------------------------------------------------------------------------

  TEST(CasSharpenStandaloneTest, DefaultsClampingAndSafeShutdown) {
    CasSharpen cas;
    EXPECT_FALSE(cas.isPrepared());
    EXPECT_FLOAT_EQ(cas.sharpness(), 0.5f);
    EXPECT_EQ(cas.viewCount(), 1u);
    EXPECT_EQ(std::string_view(cas.nodeName()), "CasSharpen");
    EXPECT_FALSE(bgfx::isValid(cas.outputTexture()));

    cas.setSharpness(-2.0f);
    EXPECT_FLOAT_EQ(cas.sharpness(), 0.0f);
    cas.setSharpness(4.0f);
    EXPECT_FLOAT_EQ(cas.sharpness(), 1.0f);

    cas.releaseTargets();
    cas.shutdown();
    EXPECT_FALSE(cas.isPrepared());
  }

  TEST_F(VfxGpuFixture, CasSharpenInvalidParamsNoopRenderAndRePrepare) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    CasSharpen cas;
    EXPECT_FALSE(cas.prepare(shaders_, 0, 64));
    EXPECT_FALSE(cas.prepare(shaders_, 64, 0));
    EXPECT_FALSE(bgfx::isValid(cas.process(0, source_.handle())));

    ASSERT_TRUE(cas.prepare(shaders_, 64, 64, 0.8f));
    EXPECT_TRUE(cas.isPrepared());
    EXPECT_FLOAT_EQ(cas.sharpness(), 0.8f);
    EXPECT_FALSE(bgfx::isValid(cas.process(0, BGFX_INVALID_HANDLE)));
    EXPECT_TRUE(bgfx::isValid(cas.process(0, source_.handle())));
    bgfx::frame();

    cas.shutdown();
    EXPECT_FALSE(cas.isPrepared());
    ASSERT_TRUE(cas.prepare(shaders_, 32, 32, 0.25f));
    EXPECT_TRUE(cas.isPrepared());
    cas.shutdown();
  }

  // ---------------------------------------------------------------------------
  // ToneMapper
  // ---------------------------------------------------------------------------

  TEST(ToneMapperStandaloneTest, DefaultsSettersAndSafeShutdown) {
    ToneMapper tm;
    EXPECT_FALSE(tm.isPrepared());
    EXPECT_EQ(tm.mode(), ToneMapMode::KhronosPbrNeutral);
    EXPECT_FLOAT_EQ(tm.exposureBias(), 0.0f);
    EXPECT_TRUE(tm.gammaEncode());
    EXPECT_EQ(tm.viewCount(), 1u);
    EXPECT_EQ(std::string_view(tm.nodeName()), "ToneMapper");
    EXPECT_FALSE(bgfx::isValid(tm.outputTexture()));

    tm.setMode(ToneMapMode::AgX);
    EXPECT_EQ(tm.mode(), ToneMapMode::AgX);
    tm.setExposureBias(-1.5f);
    EXPECT_FLOAT_EQ(tm.exposureBias(), -1.5f);
    tm.setGammaEncode(false);
    EXPECT_FALSE(tm.gammaEncode());

    tm.releaseTargets();
    tm.shutdown();
    EXPECT_FALSE(tm.isPrepared());
  }

  TEST_F(VfxGpuFixture, ToneMapperInvalidParamsModesNoopRenderAndRePrepare) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    ToneMapper tm;
    EXPECT_FALSE(tm.prepare(shaders_, 0, 64));
    EXPECT_FALSE(tm.prepare(shaders_, 64, 0));
    EXPECT_FALSE(bgfx::isValid(tm.process(0, source_.handle())));

    for (const ToneMapMode mode :
         {ToneMapMode::KhronosPbrNeutral, ToneMapMode::AgX, ToneMapMode::Aces, ToneMapMode::Reinhard}) {
      ASSERT_TRUE(tm.prepare(shaders_, 64, 64, mode));
      EXPECT_EQ(tm.mode(), mode);
      EXPECT_FALSE(bgfx::isValid(tm.process(0, BGFX_INVALID_HANDLE)));
      EXPECT_TRUE(bgfx::isValid(tm.process(0, source_.handle())));
      bgfx::frame();
    }

    tm.shutdown();
    EXPECT_FALSE(tm.isPrepared());
    ASSERT_TRUE(tm.prepare(shaders_, 32, 32, ToneMapMode::Reinhard));
    EXPECT_TRUE(tm.isPrepared());
    tm.shutdown();
  }

  // ---------------------------------------------------------------------------
  // AutoExposure
  // ---------------------------------------------------------------------------

  TEST(AutoExposureStandaloneTest, DefaultsConfigAndSafeShutdown) {
    AutoExposure ae;
    EXPECT_FALSE(ae.isPrepared());
    EXPECT_EQ(ae.passCount(), 0u);
    EXPECT_EQ(ae.viewCount(), 0u);
    EXPECT_EQ(std::string_view(ae.nodeName()), "AutoExposure");
    EXPECT_FALSE(bgfx::isValid(ae.exposureTexture()));

    AutoExposureConfig cfg{};
    cfg.min_log_luminance = -6.0f;
    cfg.max_log_luminance = 3.0f;
    cfg.key_value = 0.22f;
    cfg.adaptation_speed = 4.5f;
    ae.setConfig(cfg);
    EXPECT_FLOAT_EQ(ae.config().min_log_luminance, -6.0f);
    EXPECT_FLOAT_EQ(ae.config().max_log_luminance, 3.0f);
    EXPECT_FLOAT_EQ(ae.config().key_value, 0.22f);
    EXPECT_FLOAT_EQ(ae.config().adaptation_speed, 4.5f);
    ae.setUpdateIntervalFrames(2u);

    ae.releaseTargets();
    ae.shutdown();
    EXPECT_FALSE(ae.isPrepared());
  }

  TEST_F(VfxGpuFixture, AutoExposureInvalidParamsNoopRenderAndRePrepare) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    AutoExposure ae;
    EXPECT_FALSE(ae.prepare(shaders_, 0, 64));
    EXPECT_FALSE(ae.prepare(shaders_, 64, 0));
    EXPECT_FALSE(bgfx::isValid(ae.process(0, source_.handle(), 1.0f / 60.0f)));

    ASSERT_TRUE(ae.prepare(shaders_, 64, 64));
    EXPECT_TRUE(ae.isPrepared());
    EXPECT_GE(ae.passCount(), 2u);
    EXPECT_FALSE(bgfx::isValid(ae.process(0, BGFX_INVALID_HANDLE, 1.0f / 60.0f)));
    EXPECT_TRUE(bgfx::isValid(ae.process(0, source_.handle(), 1.0f / 60.0f)));
    bgfx::frame();

    ae.shutdown();
    EXPECT_FALSE(ae.isPrepared());
    ASSERT_TRUE(ae.prepare(shaders_, 32, 32));
    EXPECT_TRUE(ae.isPrepared());
    ae.shutdown();
  }

  // ---------------------------------------------------------------------------
  // GlassMaterial
  // ---------------------------------------------------------------------------

  TEST(GlassMaterialStandaloneTest, DefaultsOptionsAndSafeShutdown) {
    GlassMaterial glass;
    EXPECT_FALSE(glass.isPrepared());
    EXPECT_EQ(glass.options().style, GlassStyle::LiquidGlass);
    EXPECT_EQ(glass.viewCount(), 1u);
    EXPECT_EQ(std::string_view(glass.nodeName()), "GlassMaterial");
    EXPECT_FALSE(bgfx::isValid(glass.outputTexture()));

    GlassOptions opts{};
    opts.style = GlassStyle::Acrylic;
    opts.refraction = 6.0f;
    opts.grain = 0.05f;
    opts.dispersion = 0.5f;
    glass.setOptions(opts);
    EXPECT_EQ(glass.options().style, GlassStyle::Acrylic);
    EXPECT_FLOAT_EQ(glass.options().refraction, 6.0f);

    glass.releaseTargets();
    glass.shutdown();
    EXPECT_FALSE(glass.isPrepared());
  }

  TEST_F(VfxGpuFixture, GlassMaterialInvalidParamsNoopRenderAndRePrepare) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    GlassMaterial glass;
    const Bounds panel(4.0f, 4.0f, 48.0f, 48.0f);
    EXPECT_FALSE(glass.prepare(shaders_, 0, 64));
    EXPECT_FALSE(glass.prepare(shaders_, 64, 0));
    EXPECT_FALSE(bgfx::isValid(glass.process(0, source_.handle(), panel)));

    for (const GlassStyle style : {GlassStyle::Acrylic, GlassStyle::Mica, GlassStyle::LiquidGlass}) {
      ASSERT_TRUE(glass.prepare(shaders_, 64, 64, GlassOptions{.style = style}));
      EXPECT_TRUE(glass.isPrepared());
      EXPECT_FALSE(bgfx::isValid(glass.process(0, BGFX_INVALID_HANDLE, panel)));
      EXPECT_FALSE(bgfx::isValid(glass.process(0, source_.handle(), Bounds{200.0f, 200.0f, 32.0f, 32.0f})));
      EXPECT_TRUE(bgfx::isValid(glass.process(0, source_.handle(), panel)));
      bgfx::frame();
    }

    glass.shutdown();
    EXPECT_FALSE(glass.isPrepared());
    ASSERT_TRUE(glass.prepare(shaders_, 32, 32));
    EXPECT_TRUE(glass.isPrepared());
    glass.shutdown();
  }

  // ---------------------------------------------------------------------------
  // MorphMaterial
  // ---------------------------------------------------------------------------

  TEST(MorphMaterialStandaloneTest, DefaultsInvalidGuardsAndSafeShutdown) {
    EXPECT_EQ(MorphMaterial::kMaxElements, 8u);

    MorphOptions opts{};
    EXPECT_FLOAT_EQ(opts.smoothness_px, 20.0f);
    EXPECT_FLOAT_EQ(opts.refraction_px, 8.0f);
    EXPECT_FLOAT_EQ(opts.blur_sigma_px, 0.0f);
    EXPECT_FLOAT_EQ(opts.rim_strength, 0.3f);

    MorphMaterial morph;
    EXPECT_FALSE(morph.prepare());

    Canvas uninit_canvas;
    MorphElement elem{};
    elem.bounds = Bounds{0.0f, 0.0f, 40.0f, 40.0f};
    elem.radius_px = 8.0f;
    elem.tint = Color(255, 255, 255, 128);

    EXPECT_FALSE(morph.draw(uninit_canvas, {}, MorphViewport{64, 64}, opts));
    EXPECT_FALSE(morph.draw(uninit_canvas, std::span<const MorphElement>(&elem, 1u), MorphViewport{0, 64}, opts));
    EXPECT_FALSE(morph.draw(uninit_canvas, std::span<const MorphElement>(&elem, 1u), MorphViewport{64, 0}, opts));
    EXPECT_FALSE(morph.drawWidget(uninit_canvas, elem.bounds, 8.0f, elem.tint, opts));

    morph.shutdown();
    morph.shutdown();
  }

  TEST_F(VfxGpuFixture, MorphMaterialNoopRejectionGuards) {
    if (!shaders_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    MorphMaterial morph;
    // MorphMaterial explicitly skips Noop renderer allocation.
    EXPECT_FALSE(morph.prepare());

    Canvas canvas;
    if (!canvas.initialize(64, 64, &shaders_, nullptr)) {
      GTEST_SKIP() << "Canvas unavailable on Noop backend";
    }
    canvas.beginFrame(0, 64, 64);

    MorphElement elems[MorphMaterial::kMaxElements + 1u]{};
    for (auto& e : elems) {
      e.bounds = Bounds{4.0f, 4.0f, 24.0f, 24.0f};
      e.radius_px = 6.0f;
      e.tint = Color(255, 255, 255, 120);
    }

    MorphOptions invalid_opts{};
    invalid_opts.rim_strength = 2.0f;
    EXPECT_FALSE(morph.draw(canvas, std::span<const MorphElement>(elems, 1u), MorphViewport{64, 64}, invalid_opts));
    EXPECT_FALSE(morph.draw(canvas, std::span<const MorphElement>(elems, MorphMaterial::kMaxElements + 1u),
                            MorphViewport{64, 64}));
    EXPECT_FALSE(morph.draw(canvas, std::span<const MorphElement>(elems, 1u), MorphViewport{64, 64}));
    EXPECT_FALSE(morph.drawWidget(canvas, Bounds{4.0f, 4.0f, 24.0f, 24.0f}, 6.0f, Color(255, 255, 255, 120)));

    canvas.endFrame();
    canvas.shutdown();
    morph.shutdown();
  }

  // ---------------------------------------------------------------------------
  // Stage 5 U08 / U09 materials, revisions & Bloom borrowed mip-chain reuse
  // ---------------------------------------------------------------------------

  TEST_F(VfxGpuFixture, MaterialsRevisionBatchAndBloomExternalMipsU08U09) {
    if (!source_ready_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    // MorphMaterial: diagnostic stats, Noop guard, and drawBatch() smoothness_px > 0 limit check.
    {
      MorphMaterial morph;
      EXPECT_EQ(morph.prepareLookupCount(), 0u);
      EXPECT_EQ(morph.drawSubmitCount(), 0u);
      Canvas canvas;
      if (canvas.initialize(64, 64, &shaders_, nullptr)) {
        canvas.beginFrame(0, 64, 64);
        MorphElement elems[10]{};
        for (std::size_t i = 0u; i < 10u; ++i) {
          elems[i].bounds = Bounds{static_cast<float>(i * 4), 4.0f, 16.0f, 16.0f};
          elems[i].radius_px = 4.0f;
          elems[i].tint = Color(255, 255, 255, 128);
        }
        // Smooth union rejects > kMaxElements on both Noop and GPU.
        MorphOptions smooth_opts{};
        smooth_opts.smoothness_px = 12.0f;
        EXPECT_FALSE(
            morph.drawBatch(canvas, std::span<const MorphElement>(elems, 10u), MorphViewport{64, 64}, smooth_opts));
        MorphOptions flat_opts{};
        flat_opts.smoothness_px = 0.0f;
        EXPECT_FALSE(
            morph.drawBatch(canvas, std::span<const MorphElement>(elems, 10u), MorphViewport{64, 64}, flat_opts));
        canvas.endFrame();
        canvas.shutdown();
      }
      morph.resetStats();
      morph.shutdown();
    }

    // GlassMaterial: filterRevision() and explicit processToTarget() multi-panel reuse.
    {
      GlassMaterial glass;
      GlassOptions opts{};
      ASSERT_TRUE(glass.prepare(shaders_, 64, 64, opts));
      const uint64_t rev0 = glass.filterRevision();
      glass.setOptions(opts);
      EXPECT_EQ(glass.filterRevision(), rev0);
      opts.refraction = 6.0f;
      glass.setOptions(opts);
      EXPECT_GT(glass.filterRevision(), rev0);

      RenderTarget shared_target;
      ASSERT_TRUE(shared_target.ensureValid(64, 64, bgfx::TextureFormat::RGBA8,
                                            BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP));
      const Bounds p0(2.0f, 2.0f, 24.0f, 24.0f);
      const Bounds p1(34.0f, 2.0f, 24.0f, 24.0f);
      EXPECT_EQ(glass.processToTarget(0, source_.handle(), p0, shared_target.handle()).idx,
                shared_target.texture().idx);
      EXPECT_EQ(glass.processToTarget(1, source_.handle(), p1, shared_target.handle()).idx,
                shared_target.texture().idx);
      bgfx::frame();
      shared_target.destroy();
      glass.shutdown();
    }

    // CasSharpen: filterRevision() bumps on effective change, stays flat on clamped equal.
    {
      CasSharpen cas;
      ASSERT_TRUE(cas.prepare(shaders_, 64, 64, 0.5f));
      const uint64_t rev0 = cas.filterRevision();
      cas.setSharpness(0.5f);
      EXPECT_EQ(cas.filterRevision(), rev0);
      cas.setSharpness(3.0f);
      const uint64_t rev1 = cas.filterRevision();
      EXPECT_GT(rev1, rev0);
      cas.setSharpness(1.0f);
      EXPECT_EQ(cas.filterRevision(), rev1);
      cas.shutdown();
    }

    // Bloom: borrowed external mip chain skips Downsampler views and respects source_hint mismatch.
    {
      Downsampler external_ds;
      ASSERT_TRUE(external_ds.prepare(shaders_, 64, 64, 3));
      const bgfx::TextureHandle coarsest = external_ds.process(0, source_.handle());
      ASSERT_TRUE(bgfx::isValid(coarsest));
      bgfx::frame();

      Bloom bloom;
      ASSERT_TRUE(bloom.prepare(shaders_, 64, 64, 3, 1.0f, 0.4f));
      const uint8_t full_views = bloom.viewCount();
      EXPECT_EQ(full_views, 6u);

      Texture other_src;
      ASSERT_TRUE(other_src.create2D(64, 64));
      const bgfx::TextureHandle ext_levels[3] = {
          source_.handle(),
          external_ds.levelTexture(0),
          external_ds.levelTexture(1),
      };
      ASSERT_TRUE(bloom.setExternalMipChain(ext_levels, 3, coarsest, external_ds.width(), external_ds.height(),
                                            source_.handle()));
      EXPECT_TRUE(bloom.hasExternalMipChain());
      EXPECT_EQ(bloom.viewCount(), 3u);

      // Matching source skips Downsampler (3 views instead of 6).
      ASSERT_TRUE(bgfx::isValid(bloom.process(0, source_.handle())));
      EXPECT_EQ(bloom.lastViewsConsumed(), 3u);
      bgfx::frame();

      // Mismatched source_hint safely falls back to owned Downsampler (6 views).
      ASSERT_TRUE(bgfx::isValid(bloom.process(0, other_src.handle())));
      EXPECT_EQ(bloom.lastViewsConsumed(), 6u);
      bgfx::frame();

      // Clearing external mip chain restores full owned view count.
      bloom.clearExternalMipChain();
      EXPECT_FALSE(bloom.hasExternalMipChain());
      EXPECT_EQ(bloom.viewCount(), 6u);
      ASSERT_TRUE(bgfx::isValid(bloom.process(0, source_.handle())));
      EXPECT_EQ(bloom.lastViewsConsumed(), 6u);
      bgfx::frame();

      other_src.destroy();
      bloom.shutdown();
      external_ds.shutdown();
    }
  }

}  // namespace reflet::kit::vfx::test
