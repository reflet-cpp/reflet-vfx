#include "backdrop_test_common.h"

namespace reflet::test {

  TEST_F(BackdropFixture, BlurUsesTransientTargetPoolWhenBound) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(128, 128));

    TransientTargetPool<16> pool;
    Blur blur(8.0f);
    blur.setTransientPool(&pool);
    ASSERT_TRUE(blur.prepare(128, 128, shaders, BlurOptions{.type = BlurType::DualKawase, .radius = 8.0f}, true));

    const auto out = blur.processToTexture(0, source.handle());
    EXPECT_TRUE(bgfx::isValid(out));
    EXPECT_GT(pool.poolCount(), 0u);
    bgfx::frame();

    blur.shutdown();
    pool.shutdown();
  }

  TEST_F(BackdropFixture, DownsampleReusesTargetsAndRejectsFeedback) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(65, 33));
    Downsampler downsample;
    EXPECT_FALSE(downsample.prepare(shaders, 65, 33, Downsampler::kMaxLevels + 1));
    ASSERT_TRUE(downsample.prepare(shaders, 65, 33, 2));
    EXPECT_EQ(downsample.width(), 16);
    EXPECT_EQ(downsample.height(), 8);
    const auto target = downsample.framebuffer();
    const auto output = downsample.texture();
    const auto end = static_cast<bgfx::ViewId>(bgfx::getCaps()->limits.maxViews - 1);
    EXPECT_FALSE(bgfx::isValid(downsample.process(end, source.handle())));
    EXPECT_FALSE(bgfx::isValid(downsample.process(0, output)));
    EXPECT_EQ(downsample.process(0, source.handle()).idx, output.idx);
    bgfx::frame();
    ASSERT_TRUE(downsample.prepare(shaders, 65, 33, 2));
    EXPECT_EQ(downsample.framebuffer().idx, target.idx);
    EXPECT_EQ(downsample.process(0, source.handle()).idx, output.idx);
    bgfx::frame();
  }

  TEST_F(BackdropFixture, DownsampleSupportsExplicitSizeAndBorrowedTarget) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(128, 96));
    RenderTarget target;
    ASSERT_TRUE(target.ensure(25, 19));
    const auto target_fb = target.handle();
    const auto target_texture = target.texture();

    Downsampler downsample;
    ASSERT_TRUE(downsample.prepare(shaders, 128, 96, 25, 19, bgfx::TextureFormat::RGBA8, target_fb, target_texture));
    EXPECT_EQ(downsample.width(), 25);
    EXPECT_EQ(downsample.height(), 19);
    EXPECT_EQ(downsample.framebuffer().idx, target_fb.idx);
    EXPECT_EQ(downsample.texture().idx, target_texture.idx);
    EXPECT_FALSE(bgfx::isValid(downsample.process(0, target_texture)));
    EXPECT_EQ(downsample.process(0, source.handle()).idx, target_texture.idx);
    bgfx::frame();

    ASSERT_TRUE(downsample.prepare(shaders, 128, 96, 25, 19, bgfx::TextureFormat::RGBA8, target_fb, target_texture));
    EXPECT_EQ(downsample.framebuffer().idx, target_fb.idx);
    EXPECT_EQ(downsample.process(0, source.handle()).idx, target_texture.idx);
    bgfx::frame();
    downsample.shutdown();
    EXPECT_TRUE(target.isValid());
    EXPECT_EQ(target.texture().idx, target_texture.idx);
    bgfx::setName(target_texture, "caller-owned reduction target");
    bgfx::frame();
  }

  TEST_F(BackdropFixture, DownsampleRejectsInvalidExplicitSizesAndTargets) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Downsampler downsample;
    ASSERT_TRUE(downsample.prepare(shaders, 64, 48, 23, 17));
    const auto output = downsample.texture();
    EXPECT_FALSE(downsample.prepare(shaders, 64, 48, 0, 17));
    EXPECT_FALSE(downsample.prepare(shaders, 64, 48, 65, 17));
    RenderTarget target;
    ASSERT_TRUE(target.ensure(23, 17));
    EXPECT_FALSE(
        downsample.prepare(shaders, 64, 48, 23, 17, bgfx::TextureFormat::RGBA8, target.handle(), BGFX_INVALID_HANDLE));
    EXPECT_EQ(downsample.texture().idx, output.idx);
    EXPECT_EQ(downsample.width(), 23);
    EXPECT_EQ(downsample.height(), 17);
  }

  TEST_F(BackdropFixture, DownsampleRejectsBorrowingItsOwnTargetOnReconfiguration) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(128, 96));

    Downsampler downsample;
    ASSERT_TRUE(downsample.prepare(shaders, 128, 96, 64, 48));
    const auto owned_framebuffer = downsample.framebuffer();
    const auto owned_texture = downsample.texture();
    EXPECT_FALSE(
        downsample.prepare(shaders, 127, 96, 64, 48, bgfx::TextureFormat::RGBA8, owned_framebuffer, owned_texture));
    EXPECT_EQ(downsample.framebuffer().idx, owned_framebuffer.idx);
    EXPECT_EQ(downsample.texture().idx, owned_texture.idx);
    EXPECT_EQ(downsample.process(0, source.handle()).idx, owned_texture.idx);
    bgfx::frame();
  }

  TEST_F(BackdropFixture, PreparedBlurModesShareTheReductionTarget) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(128, 128));
    BackdropCapture backdrop;
    ASSERT_TRUE(backdrop.ensure(128, 128, BackdropMode::BorrowedTexture));
    ASSERT_TRUE(backdrop.setSourceTexture(source.handle()));
    bgfx::frame();
    const uint16_t baseline = bgfx::getStats()->numFrameBuffers;

    Blur blur;
    BlurOptions options{.type = BlurType::Gaussian, .radius = 10.0f, .sample_step = 1.5f, .downsample_levels = 1};
    EXPECT_FALSE(blur.prepare(128, 128, shaders, BlurOptions{.sample_step = 0.0f}, true));
    ASSERT_TRUE(blur.prepare(128, 128, shaders, options, true));
    backdrop.setBackdropEffect(&blur, &shaders);
    EXPECT_EQ(backdrop.effectPassCount(), 3u);
    ASSERT_TRUE(backdrop.processEffect(1));
    EXPECT_TRUE(backdrop.isEffectReady());
    const auto output = backdrop.effectTexture();
    EXPECT_NE(output.idx, source.handle().idx);
    bgfx::frame();
    EXPECT_EQ(bgfx::getStats()->numFrameBuffers, baseline + 2u);

    options.type = BlurType::Box;
    ASSERT_TRUE(blur.prepare(128, 128, shaders, options, true));
    backdrop.setBackdropEffect(&blur, &shaders);
    ASSERT_TRUE(backdrop.processEffect(1));
    EXPECT_EQ(backdrop.effectTexture().idx, output.idx);
    bgfx::frame();
    EXPECT_EQ(bgfx::getStats()->numFrameBuffers, baseline + 2u);
  }

  TEST_F(BackdropFixture, DownsampleSupportsDeepChainAndCustomFilter) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(128, 64));

    Downsampler downsample;
    downsample.setFilter(DownsampleFilter::Bilinear);
    ASSERT_TRUE(downsample.prepare(shaders, 128, 64, 4));
    EXPECT_EQ(downsample.levels(), 4u);
    EXPECT_EQ(downsample.width(), 8u);
    EXPECT_EQ(downsample.height(), 4u);
    EXPECT_TRUE(bgfx::isValid(downsample.process(0, source.handle())));
    bgfx::frame();

    const auto custom_prog = shaders.ensureProgram<ProgramId::kBlit>();
    ASSERT_TRUE(bgfx::isValid(custom_prog));
    downsample.setCustomProgram(custom_prog);
    ASSERT_TRUE(downsample.prepare(shaders, 128, 64, 5));
    EXPECT_EQ(downsample.levels(), 5u);
    EXPECT_EQ(downsample.width(), 4u);
    EXPECT_EQ(downsample.height(), 2u);
    EXPECT_TRUE(bgfx::isValid(downsample.process(0, source.handle())));
    bgfx::frame();
  }

  TEST_F(BackdropFixture, BlurQualityTiersPrepareAndProcess) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(128, 128));
    BackdropCapture backdrop;
    ASSERT_TRUE(backdrop.ensure(128, 128, BackdropMode::BorrowedTexture));
    ASSERT_TRUE(backdrop.setSourceTexture(source.handle()));
    bgfx::frame();

    Blur blur;
    for (const BlurQuality q : {BlurQuality::Fast, BlurQuality::Balanced, BlurQuality::Quality}) {
      for (const BlurType t : {BlurType::DualKawase, BlurType::Frosted, BlurType::Gaussian, BlurType::Box}) {
        BlurOptions opts{.type = t, .radius = 20.0f, .downsample_levels = 1, .quality = q};
        ASSERT_TRUE(blur.prepare(128, 128, shaders, opts, true));
        backdrop.setBackdropEffect(&blur, &shaders);
        ASSERT_TRUE(backdrop.processEffect(1));
        EXPECT_TRUE(backdrop.isEffectReady());
        bgfx::frame();
      }
    }
  }

  TEST_F(BackdropFixture, DownsampleMipPyramidGeneratesSingleTexture) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(128, 64));

    Downsampler downsample;
    ASSERT_TRUE(downsample.prepareMipPyramid(shaders, 128, 64, 3, bgfx::TextureFormat::R5G6B5));
    EXPECT_TRUE(downsample.isMipPyramidPrepared());
    EXPECT_GE(downsample.mipPyramidPassCount(), 4u);
    const auto pyr_tex = downsample.processMipPyramid(0, source.handle());
    EXPECT_TRUE(bgfx::isValid(pyr_tex));
    EXPECT_EQ(pyr_tex.idx, downsample.mipPyramidTexture().idx);
    bgfx::frame();

    downsample.releaseMipPyramid();
    EXPECT_FALSE(downsample.isMipPyramidPrepared());
    EXPECT_FALSE(bgfx::isValid(downsample.mipPyramidTexture()));
  }

  TEST_F(BackdropFixture, BlurRoiPackedFormatAndTemporalAmortization) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(128, 128));

    Blur blur(10.0f);
    BlurOptions opts{
        .type = BlurType::DualKawase,
        .radius = 10.0f,
        .format = BlurFormat::Auto,
        .opaque_backdrop = true,
        .update_interval_frames = 2,
    };
    ASSERT_TRUE(blur.prepare(128, 128, shaders, opts, true));

    const Bounds roi(20.0f, 20.0f, 48.0f, 48.0f);
    const auto out0 = blur.processToTexture(0, source.handle(), &roi);
    EXPECT_TRUE(bgfx::isValid(out0));
    bgfx::frame();

    // Frame 1 (odd frame) reuses cached output without re-running pyramid.
    const auto out1 = blur.processToTexture(0, source.handle(), &roi);
    EXPECT_EQ(out1.idx, out0.idx);
    bgfx::frame();

    // Explicit packed/HDR formats fall back gracefully if unsupported on backend.
    opts.format = BlurFormat::R11G11B10F;
    opts.update_interval_frames = 1;
    ASSERT_TRUE(blur.prepare(128, 128, shaders, opts, true));
    EXPECT_TRUE(bgfx::isValid(blur.processToTexture(0, source.handle(), &roi)));
    bgfx::frame();

    blur.setPrecision(BlurPrecision::Half);
    EXPECT_EQ(blur.precision(), BlurPrecision::Half);
    blur.setUpdateIntervalFrames(3);
    EXPECT_EQ(blur.updateIntervalFrames(), 3u);
    EXPECT_TRUE(bgfx::isValid(blur.processToTexture(0, source.handle(), &roi)));
    bgfx::frame();
  }

  TEST_F(BackdropFixture, TransientPoolUpsamplerAndAutoExposureWork) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(128, 128));

    TransientTargetPool<4> pool;
    const uint8_t s0 = pool.acquire(64, 64);
    const uint8_t s1 = pool.acquire(64, 64);
    EXPECT_NE(s0, TransientTargetPool<4>::kInvalidSlot);
    EXPECT_NE(s1, TransientTargetPool<4>::kInvalidSlot);
    EXPECT_NE(s0, s1);
    EXPECT_EQ(pool.poolCount(), 2u);
    pool.release(s0);
    const uint8_t s0_reused = pool.acquire(64, 64);
    EXPECT_EQ(s0_reused, s0);
    EXPECT_EQ(pool.poolCount(), 2u);
    pool.releaseAll();
    EXPECT_EQ(pool.activeCount(), 0u);

    PingPongTarget pp;
    ASSERT_TRUE(pp.ensure(32, 32));
    const auto first_read = pp.readTexture();
    pp.swap();
    EXPECT_NE(pp.readTexture().idx, first_read.idx);

    Upsampler up;
    ASSERT_TRUE(up.prepare(shaders, 128, 128, 2));
    up.setBlendMode(UpsampleBlend::Additive);
    const auto up_out = up.processPyramid(0, source.handle(), 32, 32);
    EXPECT_TRUE(bgfx::isValid(up_out));
    bgfx::frame();

    AutoExposure exposure;
    ASSERT_TRUE(exposure.prepare(shaders, 128, 128));
    EXPECT_GE(exposure.passCount(), 3u);
    const auto exp_tex = exposure.process(0, source.handle(), 1.0f / 60.0f);
    EXPECT_TRUE(bgfx::isValid(exp_tex));
    EXPECT_EQ(exp_tex.idx, exposure.exposureTexture().idx);
    bgfx::frame();
  }

  TEST_F(BackdropFixture, BatchQueueSortsAndFlushesBatchersWithMetrics) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    const bgfx::ProgramHandle sdf_prog = shaders.ensureProgram<ProgramId::kSdfShapes>();
    ASSERT_TRUE(bgfx::isValid(sdf_prog));

    ShapeBatcher sb1;
    ShapeBatcher sb2;
    ASSERT_TRUE(sb1.initialize());
    ASSERT_TRUE(sb2.initialize());

    SdfInstance s1{};
    s1.rect[0] = 0.0f;
    s1.rect[1] = 0.0f;
    s1.rect[2] = 16.0f;
    s1.rect[3] = 16.0f;
    s1.fill_color = 0xFFFFFFFFu;
    EXPECT_TRUE(sb1.addInstance(s1));
    EXPECT_TRUE(sb2.addInstance(s1));
    EXPECT_TRUE(sb2.addInstance(s1));

    BatchQueue<8> queue;
    BatchSubmitContext ctx_high{};
    ctx_high.view_id = 2;
    ctx_high.program = sdf_prog;
    BatchSubmitContext ctx_low{};
    ctx_low.view_id = 0;
    ctx_low.program = sdf_prog;

    EXPECT_TRUE(queue.enqueue(sb1, ctx_high));
    EXPECT_TRUE(queue.enqueue(sb2, ctx_low));
    EXPECT_EQ(queue.size(), 2u);

    const uint32_t flushed = queue.flushAll();
    EXPECT_EQ(flushed, 2u);
    EXPECT_EQ(queue.size(), 0u);
    EXPECT_EQ(sb1.metrics().instance_count, 1u);
    EXPECT_EQ(sb1.metrics().draw_calls, 1u);
    EXPECT_FALSE(sb1.metrics().retained_hit);
    EXPECT_EQ(sb2.metrics().instance_count, 2u);
    EXPECT_EQ(sb2.metrics().draw_calls, 1u);
    EXPECT_FALSE(sb2.metrics().retained_hit);
    bgfx::frame();
  }

  TEST_F(BackdropFixture, CompactRoiCoordinatesReadHintAndPoolMemoryR01R04R06R08) {
    // R01: Half-texel, fractional scroll, outward rounding, and single originBottomLeft flip.
    const CompactSnapshotRect tl = computeCompactSnapshotRect(Bounds(10.25f, 20.75f, 30.5f, 40.5f), 200u, 100u, false);
    ASSERT_TRUE(tl.valid);
    EXPECT_EQ(tl.src_x, 10u);
    EXPECT_EQ(tl.src_y, 20u);
    EXPECT_EQ(tl.copy_w, 31u);
    EXPECT_EQ(tl.copy_h, 42u);
    EXPECT_EQ(tl.alloc_w, 31u);
    EXPECT_EQ(tl.alloc_h, 42u);
    EXPECT_FLOAT_EQ(tl.uv_scale[0], 200.0f / 31.0f);
    EXPECT_FLOAT_EQ(tl.uv_scale[1], 100.0f / 42.0f);
    EXPECT_FLOAT_EQ(tl.uv_offset[0], -10.0f / 31.0f);
    EXPECT_FLOAT_EQ(tl.uv_offset[1], -20.0f / 42.0f);

    const CompactSnapshotRect bl = computeCompactSnapshotRect(Bounds(10.25f, 20.75f, 30.5f, 40.5f), 200u, 100u, true);
    ASSERT_TRUE(bl.valid);
    EXPECT_EQ(bl.src_y, 100u - (20u + 42u));
    EXPECT_FLOAT_EQ(bl.uv_offset[1], -static_cast<float>(bl.src_y) / 42.0f);

    // R01: Kernel larger than screen clamps cleanly to full viewport without overflow.
    const CompactSnapshotRect clamped = computeCompactSnapshotRect(Bounds(-50.0f, -20.0f, 500.0f, 300.0f), 128u, 96u, false);
    ASSERT_TRUE(clamped.valid);
    EXPECT_EQ(clamped.src_x, 0u);
    EXPECT_EQ(clamped.src_y, 0u);
    EXPECT_EQ(clamped.copy_w, 128u);
    EXPECT_EQ(clamped.copy_h, 96u);
    EXPECT_FLOAT_EQ(clamped.uv_scale[0], 1.0f);
    EXPECT_FLOAT_EQ(clamped.uv_scale[1], 1.0f);

    // R01: NaN, Inf, zero-size, and offscreen ROIs return invalid.
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(computeCompactSnapshotRect(Bounds(qnan, 0.0f, 16.0f, 16.0f), 128u, 96u, false).valid);
    EXPECT_FALSE(computeCompactSnapshotRect(Bounds(0.0f, 0.0f, inf, 16.0f), 128u, 96u, false).valid);
    EXPECT_FALSE(computeCompactSnapshotRect(Bounds(0.0f, 0.0f, 0.0f, 16.0f), 128u, 96u, false).valid);
    EXPECT_FALSE(computeCompactSnapshotRect(Bounds(200.0f, 200.0f, 16.0f, 16.0f), 128u, 96u, false).valid);
    EXPECT_FALSE(computeCompactSnapshotRect(Bounds(0.0f, 0.0f, 16.0f, 16.0f), 0u, 96u, false).valid);

    // R04: BackdropReadHint & BackdropFilterRequest additive defaults preserve compatibility.
    EXPECT_EQ(BackdropReadHint::UnknownFull, static_cast<BackdropReadHint>(0));
    BackdropFilterRequest req{};
    EXPECT_FLOAT_EQ(req.uv_scale[0], 1.0f);
    EXPECT_FLOAT_EQ(req.uv_scale[1], 1.0f);
    EXPECT_FLOAT_EQ(req.uv_offset[0], 0.0f);
    EXPECT_FLOAT_EQ(req.uv_offset[1], 0.0f);
    EXPECT_TRUE(req.opaque_dest);
    EXPECT_FALSE(req.source_is_active_target);

    // R06: Extended TransientTargetPool key distinguishes device_gen, mip_count, and usage_flags.
    ASSERT_TRUE(bgfx_initialized_);
    TransientTargetPool<4> pool;
    const uint64_t rt_flags = BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    const uint8_t s0 = pool.acquire(64, 64, bgfx::TextureFormat::RGBA8, rt_flags, false, 1u, 1u, 0u);
    ASSERT_NE(s0, TransientTargetPoolBase::kInvalidSlot);
    pool.release(s0);

    // Same full key reuses slot 0.
    const uint8_t s0_reuse = pool.acquire(64, 64, bgfx::TextureFormat::RGBA8, rt_flags, false, 1u, 1u, 0u);
    EXPECT_EQ(s0_reuse, s0);
    pool.release(s0_reuse);

    // Differing device_gen, mip_count, or usage_flags must allocate distinct slots.
    const uint8_t s_gen = pool.acquire(64, 64, bgfx::TextureFormat::RGBA8, rt_flags, false, 2u, 1u, 0u);
    const uint8_t s_mip = pool.acquire(64, 64, bgfx::TextureFormat::RGBA8, rt_flags, false, 1u, 4u, 0u);
    const uint8_t s_use = pool.acquire(64, 64, bgfx::TextureFormat::RGBA8, rt_flags, false, 1u, 1u, 1u);
    EXPECT_NE(s_gen, s0);
    EXPECT_NE(s_mip, s0);
    EXPECT_NE(s_use, s0);
    EXPECT_EQ(pool.poolCount(), 4u);

    // R08: Verify mip-chain 4/3 accounting and 1080p / 4K attachment memory baselines.
    const uint64_t c_1080p = estimateAttachmentBytes(1920u, 1080u, bgfx::TextureFormat::RGBA8, 1u, 1u);
    EXPECT_EQ(c_1080p, 1920ull * 1080ull * 4ull);
    const uint64_t c_4k_two = estimateAttachmentBytes(3840u, 2160u, bgfx::TextureFormat::RGBA8, 1u, 1u) * 2ull;
    EXPECT_EQ(c_4k_two, 3840ull * 2160ull * 4ull * 2ull);
    const uint64_t c_1080p_mip = estimateAttachmentBytes(1920u, 1080u, bgfx::TextureFormat::RGBA8, 1u, 4u);
    EXPECT_GT(c_1080p_mip, c_1080p);
    const FrameMemorySummary summary = pool.summarizeFrameMemory(c_1080p, c_1080p_mip);
    EXPECT_EQ(summary.total_bytes, pool.totalAllocatedBytes() + c_1080p + c_1080p_mip);
    pool.shutdown();
  }
}  // namespace reflet::test
