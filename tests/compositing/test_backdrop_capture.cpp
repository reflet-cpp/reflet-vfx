#include "backdrop_test_common.h"

namespace reflet::test {

  TEST_F(BackdropFixture, OffscreenLayerMode) {
    if (!bgfx_initialized_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    BackdropCapture backdrop;
    EXPECT_FALSE(backdrop.isValid());

    const bool created = backdrop.ensure(128, 128, BackdropMode::OffscreenLayer);
    EXPECT_TRUE(created);
    EXPECT_TRUE(backdrop.isValid());
    EXPECT_EQ(backdrop.mode(), BackdropMode::OffscreenLayer);
    EXPECT_EQ(backdrop.width(), 128);
    EXPECT_EQ(backdrop.height(), 128);

    EXPECT_TRUE(bgfx::isValid(backdrop.stageFramebuffer()));
    EXPECT_TRUE(bgfx::isValid(backdrop.texture()));
    // If effect has not been run, effectTexture falls back to texture
    EXPECT_EQ(backdrop.effectTexture().idx, backdrop.texture().idx);
    EXPECT_FALSE(backdrop.isEffectReady());

    backdrop.shutdown();
    EXPECT_FALSE(backdrop.isValid());
    EXPECT_EQ(backdrop.width(), 0);
  }

  TEST_F(BackdropFixture, BackbufferCaptureMode) {
    if (!bgfx_initialized_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    bgfx::frame();
    const uint16_t baseline = bgfx::getStats()->numFrameBuffers;
    BackdropCapture backdrop;
    const bool created = backdrop.ensure(256, 128, BackdropMode::BackbufferCapture);
    EXPECT_TRUE(created);
    EXPECT_TRUE(backdrop.isValid());
    EXPECT_EQ(backdrop.mode(), BackdropMode::BackbufferCapture);
    EXPECT_TRUE(bgfx::isValid(backdrop.texture()));
    EXPECT_FALSE(BackdropCapture::supportsNativeTextureImport());
    EXPECT_FALSE(backdrop.overrideNative(1));

    EXPECT_FALSE(backdrop.capture(0));
    EXPECT_FALSE(bgfx::isValid(backdrop.stageFramebuffer()));
    EXPECT_FALSE(backdrop.capture(0, backdrop.texture()));

    Texture source;
    ASSERT_TRUE(source.create2D(256, 128));
    const Bounds outside(300.0f, 0.0f, 20.0f, 10.0f);
    EXPECT_FALSE(backdrop.capture(0, source.handle(), &outside));
    const Bounds partial(-4.0f, 120.0f, 16.0f, 16.0f);
    EXPECT_EQ(backdrop.capture(0, source.handle(), &partial), BackdropCapture::supportsTextureBlit());
    bgfx::frame();
    EXPECT_EQ(bgfx::getStats()->numFrameBuffers, baseline);
  }

  TEST_F(BackdropFixture, VersionedCaptureMatchesSourceAndClippedPixelRectangle) {
    ASSERT_TRUE(bgfx_initialized_);
    ASSERT_TRUE(BackdropCapture::supportsTextureBlit());
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture first;
    Texture second;
    ASSERT_TRUE(first.create2D(128, 128));
    ASSERT_TRUE(second.create2D(128, 128));
    BackdropCapture capture;
    ASSERT_TRUE(capture.ensure(128, 128, BackdropMode::BackbufferCapture));
    capture.effectProgram(shaders.ensureProgram<ProgramId::kBlit>());
    constexpr Bounds fractional(-1.5f, 4.25f, 17.25f, 11.5f);
    constexpr Bounds clipped(0.0f, 4.0f, 16.0f, 12.0f);
    ASSERT_TRUE(capture.capture(0, first.handle(), &fractional, 9));
    capture.processEffect(1, 2);
    ASSERT_TRUE(capture.isEffectReady());
    bgfx::frame();

    BackdropCapture moved(std::move(capture));
    EXPECT_FALSE(capture.isValid());
    constexpr Bounds empty(0.0f, 0.0f, 0.0f, 12.0f);
    constexpr Bounds outside(128.0f, 10.0f, 8.0f, 8.0f);
    constexpr Bounds invalid(std::numeric_limits<float>::quiet_NaN(), 4.0f, 16.0f, 12.0f);
    EXPECT_FALSE(moved.capture(0, first.handle(), &empty, 9));
    EXPECT_FALSE(moved.capture(0, first.handle(), &outside, 9));
    EXPECT_FALSE(moved.capture(0, first.handle(), &invalid, 9));
    ASSERT_TRUE(moved.capture(0, first.handle(), &clipped, 9));
    EXPECT_TRUE(moved.isEffectReady());

    capture = std::move(moved);
    ASSERT_TRUE(capture.capture(0, first.handle(), &clipped, 9));
    EXPECT_TRUE(capture.isEffectReady());
    ASSERT_TRUE(capture.capture(0, second.handle(), &clipped, 9));
    EXPECT_FALSE(capture.isEffectReady());
    capture.processEffect(1, 2);
    ASSERT_TRUE(capture.isEffectReady());
    bgfx::frame();

    ASSERT_TRUE(capture.capture(0, second.handle(), nullptr, 9));
    EXPECT_FALSE(capture.isEffectReady());
    capture.processEffect(1, 2);
    ASSERT_TRUE(capture.isEffectReady());
    bgfx::frame();
    ASSERT_TRUE(capture.capture(0, second.handle(), nullptr, 0));
    EXPECT_FALSE(capture.isEffectReady());
  }

  TEST_F(BackdropFixture, SeparableCacheChecksRadiusRoiAndSourceBeforePacing) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture first;
    Texture second;
    ASSERT_TRUE(first.create2D(128, 128));
    ASSERT_TRUE(second.create2D(128, 128));
    BackdropCapture backdrop;
    ASSERT_TRUE(backdrop.ensure(128, 128, BackdropMode::BorrowedTexture));
    ASSERT_TRUE(backdrop.setSourceTexture(first.handle()));
    backdrop.effectProgram(shaders.ensureProgram<ProgramId::kBlit>());
    backdrop.setStaticCaching(true);
    backdrop.setUpdateIntervalFrames(8);
    constexpr Bounds left(12.0f, 8.0f, 16.0f, 16.0f);
    constexpr Bounds right(96.0f, 8.0f, 16.0f, 16.0f);
    const auto process = [&](float radius, const Bounds& roi, bool cached) {
      backdrop.processEffect(1, 2, radius, &roi);
      EXPECT_TRUE(backdrop.isEffectReady());
      EXPECT_EQ(backdrop.wasLastEffectCached(), cached);
      bgfx::frame();
    };
    process(3.0f, left, false);
    process(3.0f, left, true);
    process(4.0f, left, false);
    process(4.0f, right, false);
    process(4.0f, right, true);
    ASSERT_TRUE(backdrop.setSourceTexture(second.handle()));
    process(4.0f, right, false);
    constexpr Bounds empty{};
    backdrop.processEffect(1, 2, 4.0f, &empty);
    EXPECT_FALSE(backdrop.isEffectReady());
    EXPECT_FALSE(backdrop.wasLastEffectCached());
  }

  TEST_F(BackdropFixture, RenderTargetTracksColorAttachmentAcrossResizeMoveAndDestroy) {
    ASSERT_TRUE(bgfx_initialized_);
    RenderTarget target;
    ASSERT_TRUE(target.ensureValid(64, 64));
    EXPECT_EQ(target.texture().idx, bgfx::getTexture(target.handle()).idx);
    ASSERT_TRUE(target.ensureValid(128, 64, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT, true));
    const auto color = bgfx::getTexture(target.handle(), 0);
    ASSERT_TRUE(bgfx::isValid(color));
    EXPECT_EQ(target.texture().idx, color.idx);
    EXPECT_EQ(target.depthTexture().idx, bgfx::getTexture(target.handle(), 1).idx);
    RenderTarget moved(std::move(target));
    EXPECT_FALSE(bgfx::isValid(target.texture()));
    EXPECT_EQ(moved.texture().idx, color.idx);
    ASSERT_TRUE(target.ensureValid(16, 16));
    target = std::move(moved);
    EXPECT_FALSE(bgfx::isValid(moved.texture()));
    EXPECT_EQ(target.texture().idx, color.idx);
    target.destroy();
    EXPECT_FALSE(bgfx::isValid(target.texture()));
    EXPECT_FALSE(bgfx::isValid(target.depthTexture()));
    ASSERT_TRUE(target.ensureValid(64, 64));
    EXPECT_EQ(target.texture().idx, bgfx::getTexture(target.handle()).idx);
    EXPECT_FALSE(target.ensureValid(0, 0));
    EXPECT_FALSE(bgfx::isValid(target.texture()));
  }

  TEST_F(BackdropFixture, BorrowedTextureKeepsTheOriginalHandle) {
    if (!bgfx_initialized_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    Texture source;
    ASSERT_TRUE(source.create2D(64, 32));
    const bgfx::TextureHandle original = source.handle();
    bgfx::frame();
    const uint16_t texture_count = bgfx::getStats()->numTextures;
    const uint16_t framebuffer_count = bgfx::getStats()->numFrameBuffers;

    BackdropCapture backdrop;
    EXPECT_FALSE(backdrop.setSourceTexture(original));
    ASSERT_TRUE(backdrop.ensure(64, 32, BackdropMode::BorrowedTexture));
    EXPECT_FALSE(backdrop.ensure(64, 32, BackdropMode::BorrowedTexture));
    EXPECT_FALSE(backdrop.isValid());
    EXPECT_FALSE(bgfx::isValid(backdrop.stageFramebuffer()));
    EXPECT_FALSE(backdrop.capture(0, original));

    ASSERT_TRUE(backdrop.setSourceTexture(original));
    EXPECT_TRUE(backdrop.isValid());
    EXPECT_EQ(backdrop.texture().idx, original.idx);
    EXPECT_EQ(backdrop.effectTexture().idx, original.idx);
    EXPECT_FALSE(bgfx::isValid(backdrop.stageFramebuffer()));
    EXPECT_FALSE(backdrop.prepareNative(64, 32, bgfx::TextureFormat::BGRA8));
    EXPECT_EQ(backdrop.texture().idx, original.idx);
    bgfx::frame();
    EXPECT_EQ(bgfx::getStats()->numTextures, texture_count);
    EXPECT_EQ(bgfx::getStats()->numFrameBuffers, framebuffer_count);

    auto capture = [original]() noexcept { return original; };
    EXPECT_TRUE(backdrop.captureFromHost(capture));
    EXPECT_EQ(backdrop.texture().idx, original.idx);
    EXPECT_FALSE(backdrop.captureFromHost(nullptr));
    EXPECT_FALSE(backdrop.isValid());
    ASSERT_TRUE(backdrop.setSourceTexture(original));

    ASSERT_TRUE(backdrop.prepareEffect());
    EXPECT_FALSE(backdrop.isEffectReady());
    BackdropCapture moved = std::move(backdrop);
    EXPECT_FALSE(backdrop.isValid());
    EXPECT_EQ(moved.texture().idx, original.idx);
    ASSERT_TRUE(moved.ensure(128, 64, BackdropMode::BorrowedTexture));
    EXPECT_FALSE(moved.isValid());
    moved.shutdown();

    bgfx::setName(original, "caller-owned backdrop");
    EXPECT_TRUE(source.isValid());
  }

  TEST_F(BackdropFixture, EnsureIdempotencyAndResize) {
    if (!bgfx_initialized_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    BackdropCapture backdrop;
    EXPECT_TRUE(backdrop.ensure(100, 100, BackdropMode::OffscreenLayer));
    // Calling ensure with identical parameters is a zero-allocation no-op
    EXPECT_FALSE(backdrop.ensure(100, 100, BackdropMode::OffscreenLayer));

    // Resizing updates dimensions
    EXPECT_TRUE(backdrop.ensure(200, 150, BackdropMode::OffscreenLayer));
    EXPECT_EQ(backdrop.width(), 200);
    EXPECT_EQ(backdrop.height(), 150);
  }

  TEST_F(BackdropFixture, MoveSemantics) {
    if (!bgfx_initialized_) {
      GTEST_SKIP() << "BGFX Noop backend unavailable";
    }

    BackdropCapture b1;
    b1.ensure(64, 64, BackdropMode::OffscreenLayer);
    EXPECT_TRUE(b1.isValid());

    BackdropCapture b2 = std::move(b1);
    EXPECT_TRUE(b2.isValid());
    EXPECT_EQ(b2.width(), 64);
    EXPECT_FALSE(b1.isValid());
    EXPECT_EQ(b1.width(), 0);

    BackdropCapture b3;
    b3 = std::move(b2);
    EXPECT_TRUE(b3.isValid());
    EXPECT_EQ(b3.width(), 64);
    EXPECT_FALSE(b2.isValid());
  }

  TEST_F(BackdropFixture, CanvasReusesBorrowedSceneAndKeepsTwoBlurTargets) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture scene;
    ASSERT_TRUE(scene.create2D(128, 128));
    BackdropCapture backdrop;
    ASSERT_TRUE(backdrop.ensure(128, 128, BackdropMode::BorrowedTexture));
    ASSERT_TRUE(backdrop.setSourceTexture(scene.handle()));
    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(128, 128, &shaders, nullptr));
    Blur backdrop_blur;
    canvas.setBackdropEffect(&backdrop_blur);
    bgfx::frame();
    const uint16_t baseline = bgfx::getStats()->numFrameBuffers;

    const Bounds bounds(0.0f, 0.0f, 128.0f, 128.0f);
    for (int frame = 0; frame < 2; ++frame) {
      canvas.beginFrame(0, 128, 128);
      canvas.setFrameBackdrop(&backdrop).applyBackdropEffect(bounds, PostEffectParams{8.0f});
      EXPECT_TRUE(canvas.backdropEffectUsed());
      canvas.endFrame();
      bgfx::frame();
      EXPECT_EQ(bgfx::getStats()->numFrameBuffers, baseline + 2u);
    }

    canvas.beginFrame(0, 128, 128);
    canvas.applyBackdropEffect(bounds, PostEffectParams{8.0f});
    EXPECT_TRUE(canvas.backdropEffectUsed());
    canvas.endFrame();
    bgfx::frame();
    EXPECT_EQ(bgfx::getStats()->numFrameBuffers, baseline + 3u);
  }

  TEST_F(BackdropFixture, BackdropStaticAndVersionedCachingSkipsRedundantPasses) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(64, 64));

    BackdropCapture backdrop;
    ASSERT_TRUE(backdrop.ensure(64, 64, BackdropMode::BorrowedTexture));
    ASSERT_TRUE(backdrop.setSourceTexture(source.handle()));
    backdrop.setStaticCaching(true);
    Blur blur;
    ASSERT_TRUE(blur.prepare(64, 64, shaders, BlurOptions{.type = BlurType::DualKawase, .radius = 8.0f}, true));
    backdrop.setBackdropEffect(&blur, &shaders);

    // First run executes GPU blur.
    ASSERT_TRUE(backdrop.processEffect(1));
    EXPECT_FALSE(backdrop.wasLastEffectCached());
    const auto cached_tex = backdrop.effectTexture();
    bgfx::frame();

    // Second run with unchanged static backdrop skips GPU blur (0 passes).
    ASSERT_TRUE(backdrop.processEffect(1));
    EXPECT_TRUE(backdrop.wasLastEffectCached());
    EXPECT_EQ(backdrop.effectTexture().idx, cached_tex.idx);
    bgfx::frame();

    // After invalidate(), GPU blur runs again.
    backdrop.invalidate();
    ASSERT_TRUE(backdrop.processEffect(1));
    EXPECT_FALSE(backdrop.wasLastEffectCached());
    bgfx::frame();

    // Versioned mode without staticCaching: matching version skips, new version re-blurs.
    backdrop.setStaticCaching(false);
    backdrop.setContentVersion(42);
    ASSERT_TRUE(backdrop.processEffect(1));
    EXPECT_FALSE(backdrop.wasLastEffectCached());
    bgfx::frame();

    ASSERT_TRUE(backdrop.processEffect(1));
    EXPECT_TRUE(backdrop.wasLastEffectCached());
    bgfx::frame();

    backdrop.setContentVersion(43);
    ASSERT_TRUE(backdrop.processEffect(1));
    EXPECT_FALSE(backdrop.wasLastEffectCached());
    bgfx::frame();
  }

  TEST_F(BackdropFixture, EffectStrategyAxesAndRequirementsF01F02) {
    static_assert(sizeof(SurfaceFilterView) == 2 * sizeof(void*));
    static_assert(!EffectRequirements::conservative().declared);
    static_assert(EffectRequirements::conservative().source_role == SourceRole::ReadArbitrary);
    static_assert(EffectRequirements::conservative().max_neighbor_radius_px == EffectRequirements::kUnboundedRadius);
    static_assert(EffectRequirements::backdropBlur(12u, false, 6u).declared);
    static_assert(EffectRequirements::backdropBlur(12u, false, 6u).source_role == SourceRole::ReadOnceEarly);
    static_assert(EffectRequirements::backdropBlur(12u, true, 6u).source_role == SourceRole::ReadAtFinal);
    static_assert(EffectRequirements::localColorOp().declared);
    static_assert(EffectRequirements::localColorOp().max_neighbor_radius_px == 0u);
    static_assert(EffectRequirements::localColorOp().max_views == 1u);

    // Undeclared polymorphic SurfaceFilter defaults to conservative().
    struct UndeclaredPoly final : SurfaceFilter {
      uint8_t effectPassCount() const noexcept override {
        return 2u;
      }
    };
    UndeclaredPoly undeclared_poly;
    EXPECT_EQ(undeclared_poly.requirements(), EffectRequirements::conservative());
    EXPECT_EQ(SurfaceFilterView(&undeclared_poly).requirements(), EffectRequirements::conservative());

    // Declared polymorphic SurfaceFilter exposes its exact requirements via SurfaceFilterView.
    struct DeclaredPoly final : SurfaceFilter {
      uint8_t effectPassCount() const noexcept override {
        return 4u;
      }
      EffectRequirements requirements() const noexcept override {
        return EffectRequirements::backdropBlur(16u, false, 4u);
      }
    };
    DeclaredPoly declared_poly;
    EXPECT_EQ(SurfaceFilterView(&declared_poly).requirements(), EffectRequirements::backdropBlur(16u, false, 4u));

    // Duck-typed SurfaceFilterLike without/with requirements().
    struct UndeclaredDuck {
      uint8_t effectPassCount() const noexcept {
        return 1u;
      }
      bool applyToTarget(bgfx::ViewId,
                         bgfx::TextureHandle,
                         uint16_t,
                         uint16_t,
                         bgfx::FrameBufferHandle,
                         const Bounds*,
                         const FilterParams&,
                         const ShaderCache&) noexcept {
        return false;
      }
    };
    struct DeclaredDuck : UndeclaredDuck {
      EffectRequirements requirements() const noexcept {
        return EffectRequirements::localColorOp();
      }
    };
    UndeclaredDuck ud;
    DeclaredDuck dd;
    EXPECT_EQ(SurfaceFilterView::from(ud).requirements(), EffectRequirements::conservative());
    EXPECT_EQ(SurfaceFilterView::from(dd).requirements(), EffectRequirements::localColorOp());
    EXPECT_EQ(SurfaceFilterView{}.requirements(), EffectRequirements::conservative());

    // BackdropFilterRequest defaults to undeclared conservative contract.
    BackdropFilterRequest req{};
    EXPECT_FALSE(req.requirements.declared);
    EXPECT_EQ(req.requirements, EffectRequirements::conservative());

    // Independent strategy axes: ReusePolicy::Disabled does not force FullSnapshot.
    CompositeStrategy strat{};
    strat.reuse = ReusePolicy::Disabled;
    strat.source = SourceKind::External;
    strat.read = ReadMethod::Direct;
    strat.fallback = FallbackPolicy::NoCopies;
    EXPECT_FALSE(strat.allowsPlanCache());
    EXPECT_FALSE(strat.allowsResultCache());
    EXPECT_FALSE(strat.allowsCopy());
    EXPECT_EQ(strat.read, ReadMethod::Direct);

    Compositor comp;
    comp.setStrategy(strat);
    EXPECT_EQ(comp.strategy(), strat);

    strat.reuse = ReusePolicy::PlanOnly;
    EXPECT_TRUE(strat.allowsPlanCache());
    EXPECT_FALSE(strat.allowsResultCache());
    strat.reuse = ReusePolicy::PlanAndResult;
    EXPECT_TRUE(strat.allowsPlanCache());
    EXPECT_TRUE(strat.allowsResultCache());
  }

  TEST_F(BackdropFixture, BackdropWriteLogAndVersionedSourceKeyB06H08) {
    // B06: BackdropWriteLog tracks disjoint writes, merges overlaps, and overflows safely.
    BackdropWriteLog<8u> log;
    log.recordWrite(Bounds(0.0f, 0.0f, 20.0f, 20.0f));
    const uint64_t seq1 = log.currentSeq();
    EXPECT_EQ(log.entryCount(), 1u);
    EXPECT_TRUE(log.hasWriteIntersectingSince(Bounds(10.0f, 10.0f, 20.0f, 20.0f), 0u));
    EXPECT_FALSE(log.hasWriteIntersectingSince(Bounds(100.0f, 100.0f, 20.0f, 20.0f), 0u));
    EXPECT_FALSE(log.hasWriteIntersectingSince(Bounds(10.0f, 10.0f, 20.0f, 20.0f), seq1));

    // Disjoint move records both old and new rects.
    log.recordMove(Bounds(40.0f, 0.0f, 10.0f, 10.0f), Bounds(200.0f, 0.0f, 10.0f, 10.0f));
    EXPECT_TRUE(log.hasWriteIntersectingSince(Bounds(42.0f, 2.0f, 4.0f, 4.0f), seq1));
    EXPECT_TRUE(log.hasWriteIntersectingSince(Bounds(202.0f, 2.0f, 4.0f, 4.0f), seq1));

    // dirtyBoundsIntersectingSince returns the exact union of matching entries newer than since_seq.
    const Bounds match_union = log.dirtyBoundsIntersectingSince(Bounds(0.0f, 0.0f, 220.0f, 20.0f), seq1);
    EXPECT_FLOAT_EQ(match_union.x, 40.0f);
    EXPECT_FLOAT_EQ(match_union.y, 0.0f);
    EXPECT_FLOAT_EQ(match_union.right(), 210.0f);
    EXPECT_FLOAT_EQ(match_union.bottom(), 10.0f);
    const Bounds empty_union = log.dirtyBoundsIntersectingSince(Bounds(100.0f, 100.0f, 16.0f, 16.0f), seq1);
    EXPECT_FLOAT_EQ(empty_union.width, 0.0f);

    // Exceeding capacity collapses safely to a conservative union entry.
    for (int i = 0; i < 12; ++i) {
      log.recordWrite(Bounds(static_cast<float>(i * 30), 100.0f, 8.0f, 8.0f));
    }
    EXPECT_TRUE(log.overflowed());
    EXPECT_EQ(log.entryCount(), 1u);
    EXPECT_TRUE(log.hasWriteIntersectingSince(Bounds(150.0f, 102.0f, 4.0f, 4.0f), seq1));
    const Bounds ov_union = log.dirtyBoundsIntersectingSince(Bounds(150.0f, 102.0f, 4.0f, 4.0f), seq1);
    EXPECT_GT(ov_union.width, 0.0f);
    EXPECT_GT(ov_union.height, 0.0f);

    // Partially overlapping write at seq2 must NOT rejuvenate disjoint pixels from seq1.
    log.reset();
    log.recordWrite(Bounds(0.0f, 0.0f, 40.0f, 40.0f));
    const uint64_t rseq1 = log.currentSeq();
    log.recordWrite(Bounds(30.0f, 0.0f, 40.0f, 40.0f));
    const uint64_t rseq2 = log.currentSeq();
    EXPECT_EQ(log.entryCount(), 2u);
    const Bounds stale_only = log.dirtyBoundsIntersectingSince(Bounds(0.0f, 0.0f, 20.0f, 20.0f), rseq1);
    EXPECT_FLOAT_EQ(stale_only.width, 0.0f);

    // pruneUpTo(rseq1) removes entries <= rseq1 while preserving currentSeq() and newer entries.
    log.pruneUpTo(rseq1);
    EXPECT_EQ(log.currentSeq(), rseq2);
    EXPECT_EQ(log.entryCount(), 1u);
    const Bounds kept_new = log.dirtyBoundsIntersectingSince(Bounds(30.0f, 0.0f, 40.0f, 40.0f), rseq1);
    EXPECT_FLOAT_EQ(kept_new.x, 30.0f);
    EXPECT_FLOAT_EQ(kept_new.right(), 70.0f);

    // Compositor forwards write log cleanly.
    Compositor comp;
    comp.recordSceneMove(Bounds(0.0f, 0.0f, 16.0f, 16.0f), Bounds(64.0f, 64.0f, 16.0f, 16.0f));
    EXPECT_TRUE(comp.writeLog().hasWriteIntersectingSince(Bounds(4.0f, 4.0f, 4.0f, 4.0f), 0u));
    EXPECT_TRUE(comp.writeLog().hasWriteIntersectingSince(Bounds(68.0f, 68.0f, 4.0f, 4.0f), 0u));

    // H08: VersionedSourceKey validates version!=0, device gen, surface ID, and subset ROI coverage.
    ASSERT_TRUE(bgfx_initialized_);
    Texture src;
    ASSERT_TRUE(src.create2D(64, 64));
    const uint64_t dev_gen = DeviceResource::currentGeneration();
    VersionedSourceKey key{
        .handle = src.handle(),
        .content_version = 5u,
        .device_generation = dev_gen,
        .surface_id = 2u,
        .valid_rect = IBounds(0, 0, 64, 64),
    };
    EXPECT_TRUE(key.canReuseFor(src.handle(), 5u, dev_gen, 2u, IBounds(8, 8, 32, 32)));
    EXPECT_FALSE(key.canReuseFor(src.handle(), 0u, dev_gen, 2u, IBounds(8, 8, 32, 32)));
    EXPECT_FALSE(key.canReuseFor(src.handle(), 5u, dev_gen + 1u, 2u, IBounds(8, 8, 32, 32)));
    EXPECT_FALSE(key.canReuseFor(src.handle(), 5u, dev_gen, 3u, IBounds(8, 8, 32, 32)));
    EXPECT_FALSE(key.canReuseFor(src.handle(), 5u, dev_gen, 2u, IBounds(48, 48, 32, 32)));

    // H08: BackdropCapture static caching must not skip dynamic BorrowedTexture with content_version == 0.
    BackdropCapture cap;
    ASSERT_TRUE(cap.ensure(64, 64, BackdropMode::BorrowedTexture));
    ASSERT_TRUE(cap.setSourceTexture(src.handle()));
    cap.setStaticCaching(true);
    cap.setSurfaceId(1u);
    EXPECT_EQ(cap.surfaceId(), 1u);
    cap.setContentVersion(0u);
    EXPECT_FALSE(cap.wasLastEffectCached());
    cap.shutdown();
  }

  TEST(ConditionalFieldLayoutF04Z10, CompactSnapshotAndPixelCacheFlagsShrinkDisabledState) {
    struct EnabledCompactState {
      uint8_t base{0u};
      REFLET_NO_UNIQUE_ADDRESS ConditionalField<true, uint8_t, SlotBFullFieldTag> slot_b_full{};
      REFLET_NO_UNIQUE_ADDRESS ConditionalField<true, CompactSnapshotRect, CompactRoiFieldTag> roi{};
      REFLET_NO_UNIQUE_ADDRESS ConditionalField<true, bool, CompactActiveFieldTag> active{};
      REFLET_NO_UNIQUE_ADDRESS ConditionalField<true, bool, PendingFullFieldTag> pending{};
    };
    struct DisabledCompactState {
      uint8_t base{0u};
      REFLET_NO_UNIQUE_ADDRESS ConditionalField<false, uint8_t, SlotBFullFieldTag> slot_b_full{};
      REFLET_NO_UNIQUE_ADDRESS ConditionalField<false, CompactSnapshotRect, CompactRoiFieldTag> roi{};
      REFLET_NO_UNIQUE_ADDRESS ConditionalField<false, bool, CompactActiveFieldTag> active{};
      REFLET_NO_UNIQUE_ADDRESS ConditionalField<false, bool, PendingFullFieldTag> pending{};
    };
    static_assert(sizeof(DisabledCompactState) < sizeof(EnabledCompactState));
    static_assert(Compositor::kHasCompactSnapshot == build::kHasCompactSnapshot);
    EXPECT_EQ(build::kHasCompactSnapshot, (REFLET_HAS_COMPACT_SNAPSHOT != 0));
    EXPECT_EQ(build::kHasPixelCache, (REFLET_HAS_PIXEL_CACHE != 0));
    EXPECT_LT(sizeof(DisabledCompactState), sizeof(EnabledCompactState));
  }
}  // namespace reflet::test
