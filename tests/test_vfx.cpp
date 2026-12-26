#include <gtest/gtest.h>

#include <bgfx/bgfx.h>

#include <reflet_graphics/canvas/canvas.h>
#include <reflet_graphics/compositing/surface_filter.h>
#include <reflet_graphics/rendering/base/graphics_events.h>
#include <reflet_graphics/rendering/resources/shader.h>
#include <reflet_graphics/rendering/resources/texture.h>
#include <reflet_kits/vfx/vfx_kit.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <cmath>
#include <limits>
#include <string_view>
#include <utility>

namespace reflet::kit::vfx::test {

  namespace {

    // Compile-time kit verification and Blur constexpr helpers.
    static_assert(reflet::RefletKit<VfxKit>);
    static_assert(Blur::resolvePrecision(BlurPrecision::Half) == BlurPrecision::Half);
    static_assert(Blur::resolvePrecision(BlurPrecision::Full) == BlurPrecision::Full);
    static_assert(Blur::constantPassCount<2>() == 2u);
    static_assert(Blur::defaultUpdateInterval() >= 1u);

    constexpr BlurProgressiveConfig kConstProg = BlurProgressiveConfig::verticalGradient(0.0f, 16.0f);
    static_assert(kConstProg.enabled);
    static_assert(kConstProg.stop_count == 2u);
    static_assert(kConstProg.maxIntensity() == 16.0f);
    static_assert(kConstProg.sampleIntensity(0.0f) == 0.0f);
    static_assert(kConstProg.sampleIntensity(1.0f) == 16.0f);

    class VfxGpuFixture : public ::testing::Test {
     protected:
      void SetUp() override {
        unregisterVfxKit();
        bgfx::Init init;
        init.type = bgfx::RendererType::Noop;
        init.resolution.width = 128;
        init.resolution.height = 128;
        init.resolution.reset = BGFX_RESET_NONE;
        bgfx_initialized_ = bgfx::init(init);
        if (bgfx_initialized_) {
          shaders_ready_ = shaders_.initialize();
          if (shaders_ready_) {
            source_ready_ = source_.create2D(64, 64);
          }
        }
      }

      void TearDown() override {
        unregisterVfxKit();
        source_.destroy();
        if (shaders_ready_) {
          shaders_.shutdown();
          shaders_ready_ = false;
        }
        if (bgfx_initialized_) {
          VfxShaderCache::instance().shutdown(true);
          bgfx::shutdown();
          bgfx_initialized_ = false;
        }
      }

      ShaderCache shaders_{};
      Texture source_{};
      bool bgfx_initialized_{false};
      bool shaders_ready_{false};
      bool source_ready_{false};
    };

  }  // namespace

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

}  // namespace reflet::kit::vfx::test
