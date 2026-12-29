#include "vfx_test_common.h"

namespace reflet::kit::vfx::test {

  TEST_F(VfxVulkanFixture, CompactUvRemapR02MatchesFullTexture) {
#if !REFLET_HAS_PROGRESSIVE_BLUR
    GTEST_SKIP() << "REFLET_ENABLE_PROGRESSIVE_BLUR is OFF";
    return;
#endif
    constexpr uint16_t kW = 320u;
    constexpr uint16_t kH = 192u;
    Texture full_src = createPatternTexture(kW, kH);
    ASSERT_TRUE(full_src.isValid());
    const Bounds panel{120.0f, 56.0f, 80.0f, 64.0f};
    const bgfx::Caps* caps = bgfx::getCaps();
    const bool origin_bl = (caps != nullptr) ? caps->originBottomLeft : false;

    auto runCase = [&](const BlurOptions& opts, const char* label) {
      SCOPED_TRACE(label);
      const uint16_t halo = Blur::computeTotalSampleHaloPx(opts);
      const Bounds expanded = panel.expanded(static_cast<float>(halo), static_cast<float>(halo));
      const CompactSnapshotRect roi_map = computeCompactSnapshotRect(expanded, kW, kH, origin_bl);
      ASSERT_TRUE(roi_map.valid);

      RenderTarget compact_rt;
      ASSERT_TRUE(compact_rt.ensureValid(
          roi_map.alloc_w, roi_map.alloc_h, bgfx::TextureFormat::RGBA8,
          BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_TEXTURE_BLIT_DST));
      RenderTarget ref_rt;
      RenderTarget cand_rt;
      ASSERT_TRUE(ref_rt.ensureValid(kW, kH));
      ASSERT_TRUE(cand_rt.ensureValid(kW, kH));

      bgfx::blit(0, compact_rt.texture(), 0, 0, full_src.handle(), roi_map.src_x, roi_map.src_y, roi_map.copy_w,
                 roi_map.copy_h);
      bgfx::setViewClear(1, BGFX_CLEAR_COLOR, 0x102030FFu);
      bgfx::setViewFrameBuffer(1, ref_rt.handle());
      bgfx::setViewRect(1, 0, 0, kW, kH);
      bgfx::touch(1);
      bgfx::setViewClear(2, BGFX_CLEAR_COLOR, 0x102030FFu);
      bgfx::setViewFrameBuffer(2, cand_rt.handle());
      bgfx::setViewRect(2, 0, 0, kW, kH);
      bgfx::touch(2);
      bgfx::frame();

      Blur blur;
      ASSERT_TRUE(blur.prepare(kW, kH, shaders_, opts, false));

      BackdropFilterRequest req_ref{};
      req_ref.view_id = 0;
      req_ref.source = full_src.handle();
      req_ref.width = kW;
      req_ref.height = kH;
      req_ref.source_width = kW;
      req_ref.source_height = kH;
      req_ref.target_fb = ref_rt.handle();
      req_ref.roi = &panel;
      req_ref.shader_cache = &shaders_;
      req_ref.max_views = 16;
      blur.applyPreparedBackdrop(req_ref, opts);
      ASSERT_TRUE(req_ref.handled);

      BackdropFilterRequest req_cand = req_ref;
      req_cand.view_id = 16;
      req_cand.source = compact_rt.texture();
      req_cand.source_width = roi_map.alloc_w;
      req_cand.source_height = roi_map.alloc_h;
      req_cand.target_fb = cand_rt.handle();
      req_cand.uv_scale[0] = roi_map.uv_scale[0];
      req_cand.uv_scale[1] = roi_map.uv_scale[1];
      req_cand.uv_offset[0] = roi_map.uv_offset[0];
      req_cand.uv_offset[1] = roi_map.uv_offset[1];
      req_cand.handled = false;
      req_cand.views_consumed = 0u;
      blur.applyPreparedBackdrop(req_cand, opts);
      ASSERT_TRUE(req_cand.handled);
      bgfx::frame();

      const auto px_ref = readTexture(ref_rt.texture(), kW, kH);
      const auto px_cand = readTexture(cand_rt.texture(), kW, kH);
      EXPECT_LE(maxChannelDiff(px_ref, px_cand, kW, kH, 120, 56, 200, 120), 1);

      blur.shutdown();
      cand_rt.destroy();
      ref_rt.destroy();
      compact_rt.destroy();
    };

    BlurOptions uniform_opts{};
    uniform_opts.type = BlurType::DualKawase;
    uniform_opts.radius = 12.0f;
    uniform_opts.progressive.uniform_mode = true;
    uniform_opts.progressive.dither = 0.0f;
    runCase(uniform_opts, "uniform");

    BlurOptions prog_opts{};
    prog_opts.type = BlurType::DualKawase;
    prog_opts.radius = 12.0f;
    prog_opts.progressive = BlurProgressiveConfig::bottomChrome(12.0f, 0.25f);
    prog_opts.progressive.dither = 0.0f;
    runCase(prog_opts, "non_uniform_progressive");

    full_src.destroy();
  }

  TEST_F(VfxVulkanFixture, InstancedUniformNoSharpD04MatchesSequentialExactZero) {
#if !REFLET_HAS_PROGRESSIVE_BLUR
    GTEST_SKIP() << "REFLET_ENABLE_PROGRESSIVE_BLUR is OFF";
    return;
#endif
    constexpr uint16_t kW = 320u;
    constexpr uint16_t kH = 192u;
    Texture src = createPatternTexture(kW, kH);
    ASSERT_TRUE(src.isValid());

    Blur blur;
    BlurOptions opts{};
    opts.type = BlurType::DualKawase;
    opts.radius = 12.0f;
    opts.progressive.uniform_mode = true;
    ASSERT_TRUE(blur.prepare(kW, kH, shaders_, opts, true));
    const bgfx::TextureHandle far_tex = blur.processToTexture(0, src.handle());
    ASSERT_TRUE(bgfx::isValid(far_tex));
    bgfx::frame();

    const BlurCompositeInstance panels[4] = {
        {Bounds{8.0f, 8.0f, 72.0f, 64.0f}, CornerRadii(10.0f), 1.08f, 1.0f, 0.0f, 1.0f},
        {Bounds{112.0f, 16.0f, 84.0f, 56.0f}, CornerRadii(16.0f, 4.0f, 12.0f, 6.0f), 1.0f, 1.0f, 0.0f, 0.5f},
        {Bounds{24.0f, 108.0f, 96.0f, 68.0f}, CornerRadii(14.0f), 1.15f, 1.05f, 1.0f, 1.0f},
        {Bounds{204.0f, 96.0f, 100.0f, 80.0f}, CornerRadii(20.0f), 1.0f, 1.0f, 0.0f, 0.75f},
    };

    RenderTarget ref_rt;
    RenderTarget cand_rt;
    ASSERT_TRUE(ref_rt.ensureValid(kW, kH));
    ASSERT_TRUE(cand_rt.ensureValid(kW, kH));

    // Sequential reference (4 individual draws).
    bgfx::setViewClear(10, BGFX_CLEAR_COLOR, 0x142850FFu);
    bgfx::setViewFrameBuffer(10, ref_rt.handle());
    bgfx::setViewRect(10, 0, 0, kW, kH);
    bgfx::touch(10);
    for (std::size_t i = 0u; i < 4u; ++i) {
      const BlurCompositeInstance single[1] = {panels[i]};
      // Call with count=1 for sequential baseline parity.
      ASSERT_TRUE(blur.renderUniformNoSharpBatch(static_cast<bgfx::ViewId>(11u + i), ref_rt.handle(), kW, kH, far_tex,
                                                 single, 1u));
    }

    // Instanced candidate (1 draw call on BGFX_CAPS_INSTANCING).
    bgfx::setViewClear(20, BGFX_CLEAR_COLOR, 0x142850FFu);
    bgfx::setViewFrameBuffer(20, cand_rt.handle());
    bgfx::setViewRect(20, 0, 0, kW, kH);
    bgfx::touch(20);
    blur.resetPlanStats();
    ASSERT_TRUE(blur.renderUniformNoSharpBatch(21, cand_rt.handle(), kW, kH, far_tex, panels, 4u));
    if ((bgfx::getCaps()->supported & BGFX_CAPS_INSTANCING) != 0u) {
      EXPECT_EQ(blur.noSharpFinalCount(), 1u);
    }
    bgfx::frame();

    const auto px_ref = readTexture(ref_rt.texture(), kW, kH);
    const auto px_cand = readTexture(cand_rt.texture(), kW, kH);
    EXPECT_EQ(maxChannelDiff(px_ref, px_cand, kW, kH, 0, 0, kW, kH), 0);

    cand_rt.destroy();
    ref_rt.destroy();
    blur.shutdown();
    src.destroy();
  }

  TEST_F(VfxVulkanFixture, FusedPreDownsampleD09ComparisonAllModes) {
    constexpr uint16_t kW = 256u;
    constexpr uint16_t kH = 128u;
    Texture src = createPatternTexture(kW, kH);
    ASSERT_TRUE(src.isValid());
    const Bounds roi{32.5f, 24.25f, 95.5f, 63.75f};

    const BlurType modes[] = {BlurType::DualKawase, BlurType::Frosted, BlurType::Gaussian, BlurType::Box};
    for (const BlurType mode : modes) {
      const bool separable = (mode == BlurType::Gaussian || mode == BlurType::Box);
      BlurOptions base_opts{};
      base_opts.type = mode;
      base_opts.radius = 10.0f;
      base_opts.downsample_levels = 1u;
      base_opts.fuse_pre_downsample = false;

      BlurOptions fused_opts = base_opts;
      fused_opts.fuse_pre_downsample = true;

      RenderTarget rt_base;
      RenderTarget rt_fused;
      ASSERT_TRUE(rt_base.ensureValid(kW, kH));
      ASSERT_TRUE(rt_fused.ensureValid(kW, kH));

      Blur blur_base;
      Blur blur_fused;
      ASSERT_TRUE(blur_base.prepare(kW, kH, shaders_, base_opts, false));
      ASSERT_TRUE(blur_fused.prepare(kW, kH, shaders_, fused_opts, false));

      bgfx::TextureHandle out_base = blur_base.process(0, src.handle(), kW, kH, rt_base.handle(), &roi);
      bgfx::TextureHandle out_fused = blur_fused.process(16, src.handle(), kW, kH, rt_fused.handle(), &roi);
      ASSERT_TRUE(bgfx::isValid(out_base));
      ASSERT_TRUE(bgfx::isValid(out_fused));
      const uint8_t views_base = blur_base.lastViewsConsumed();
      const uint8_t views_fused = blur_fused.lastViewsConsumed();
      bgfx::frame();

      if (separable) {
        EXPECT_EQ(views_fused + 1u, views_base);
        EXPECT_EQ(blur_fused.passCount(false) + 1u, blur_base.passCount(false));
      } else {
        EXPECT_EQ(views_fused, views_base);
      }

      const auto px_base = readTexture(rt_base.texture(), kW, kH);
      const auto px_fused = readTexture(rt_fused.texture(), kW, kH);
      const std::size_t center_idx = (static_cast<std::size_t>(64u) * kW + 64u) * 4u;
      EXPECT_GT(px_base[center_idx] + px_base[center_idx + 1u] + px_base[center_idx + 2u], 0u);
      EXPECT_GT(px_fused[center_idx] + px_fused[center_idx + 1u] + px_fused[center_idx + 2u], 0u);

      // Compare total RGB energy and bounded RGBA difference across the active ROI.
      double energy_base = 0.0;
      double energy_fused = 0.0;
      for (int y = 26; y < 86; ++y) {
        for (int x = 34; x < 126; ++x) {
          const std::size_t idx = (static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * 4u;
          energy_base += static_cast<double>(px_base[idx]) + px_base[idx + 1u] + px_base[idx + 2u];
          energy_fused += static_cast<double>(px_fused[idx]) + px_fused[idx + 1u] + px_fused[idx + 2u];
        }
      }
      ASSERT_GT(energy_base, 0.0);
      const double rel_energy_diff = std::abs(energy_fused - energy_base) / energy_base;
      const int roi_max_diff = maxChannelDiff(px_base, px_fused, kW, kH, 34, 26, 126, 86);
      if (separable) {
        EXPECT_LE(rel_energy_diff, 0.15);
        EXPECT_LE(roi_max_diff, 40);
      } else {
        EXPECT_EQ(roi_max_diff, 0);
      }

      blur_fused.shutdown();
      blur_base.shutdown();
      rt_fused.destroy();
      rt_base.destroy();
    }
    src.destroy();
  }

  TEST_F(VfxVulkanFixture, SeparableEdgesAndSeparateLevelsD10D11) {
    struct SizeCase {
      uint16_t w;
      uint16_t h;
    };
    const SizeCase sizes[] = {{128u, 128u}, {800u, 48u}, {333u, 197u}};
    for (const SizeCase sz : sizes) {
      Texture src = createPatternTexture(sz.w, sz.h);
      ASSERT_TRUE(src.isValid());
      for (const BlurType mode : {BlurType::Gaussian, BlurType::Box}) {
        Blur blur;
        BlurOptions opts{};
        opts.type = mode;
        opts.quality = BlurQuality::Quality;
        opts.radius = 12.0f;
        RenderTarget out_rt;
        ASSERT_TRUE(out_rt.ensureValid(sz.w, sz.h));
        ASSERT_TRUE(blur.prepare(sz.w, sz.h, shaders_, opts, false));
        ASSERT_TRUE(bgfx::isValid(blur.process(0, src.handle(), sz.w, sz.h, out_rt.handle())));
        bgfx::frame();
        const auto px = readTexture(out_rt.texture(), sz.w, sz.h);
        const std::size_t mid = (static_cast<std::size_t>(sz.h / 2u) * sz.w + (sz.w / 2u)) * 4u;
        EXPECT_GT(px[mid] + px[mid + 1u] + px[mid + 2u], 0u);
        blur.shutdown();
        out_rt.destroy();
      }

      // Verify DualKawase transient pool allocates separate single-mip targets (mip_count == 1).
      TransientTargetPool<8> pool;
      Blur kawase;
      BlurOptions kopts{};
      kopts.type = BlurType::DualKawase;
      kopts.radius = 16.0f;
      kopts.progressive.uniform_mode = true;
      kopts.progressive.frame_seq = 1u;
      kawase.setTransientPool(&pool);
      RenderTarget k_out;
      ASSERT_TRUE(k_out.ensureValid(sz.w, sz.h));
      ASSERT_TRUE(kawase.prepare(sz.w, sz.h, shaders_, kopts, false));
      ASSERT_TRUE(bgfx::isValid(kawase.process(0, src.handle(), sz.w, sz.h, k_out.handle())));
      bgfx::frame();

      uint64_t expected_single_mip_bytes = 0u;
      for (uint8_t s = 0u; s < 8u; ++s) {
        if (const RenderTarget* rt = pool.get(s); rt != nullptr && rt->isValid()) {
          expected_single_mip_bytes +=
              estimateAttachmentBytes(rt->width(), rt->height(), bgfx::TextureFormat::RGBA8, 1u, 1u);
        }
      }
      const FrameMemorySummary mem = pool.summarizeFrameMemory();
      EXPECT_GT(mem.pool_color_bytes, 0u);
      EXPECT_EQ(mem.pool_color_bytes, expected_single_mip_bytes);
      pool.releaseAll();
      kawase.shutdown();
      k_out.destroy();
      src.destroy();
    }
  }

  TEST_F(VfxVulkanFixture, LocalTintHardwareBlendVsBlurNeighborhoodN03) {
    // Pure local tint/opacity needs 0 neighbor taps and 0 snapshot copies.
    const EffectRequirements local_req = EffectRequirements::localColorOp();
    EXPECT_TRUE(local_req.declared);
    EXPECT_EQ(local_req.max_neighbor_radius_px, 0u);
    EXPECT_FALSE(local_req.needs_sharp_at_final);
    EXPECT_TRUE(local_req.allows_coord_remap);

    // Neighborhood filters report strictly positive sampling halo radius.
    Blur kawase(12.0f);
    kawase.setType(BlurType::DualKawase);
    EXPECT_GT(kawase.requirements().max_neighbor_radius_px, 0u);
    Blur gaussian(12.0f);
    gaussian.setType(BlurType::Gaussian);
    EXPECT_GT(gaussian.requirements().max_neighbor_radius_px, 0u);

    constexpr uint16_t kW = 160u;
    constexpr uint16_t kH = 112u;
    RenderTarget rt;
    ASSERT_TRUE(rt.ensureValid(kW, kH));

    // Opaque destination (40, 80, 160, 255) = 0x2850A0FF.
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x2850A0FFu);
    bgfx::setViewFrameBuffer(0, rt.handle());
    bgfx::setViewRect(0, 0, 0, kW, kH);
    bgfx::touch(0);

    Canvas canvas;
    ASSERT_TRUE(canvas.initialize(kW, kH, &shaders_, nullptr));
    const Color tint(200u, 100u, 50u, 128u);
    canvas.beginFrame(1, kW, kH, rt.handle());
    canvas.color(tint).rect(Bounds{32.0f, 24.0f, 96.0f, 64.0f});
    canvas.endFrame();
    bgfx::frame();

    const auto px = readTexture(rt.texture(), kW, kH);
    const float a = static_cast<float>(tint.a()) / 255.0f;
    const int exp_r = static_cast<int>(std::lround(40.0f * (1.0f - a) + static_cast<float>(tint.r()) * a));
    const int exp_g = static_cast<int>(std::lround(80.0f * (1.0f - a) + static_cast<float>(tint.g()) * a));
    const int exp_b = static_cast<int>(std::lround(160.0f * (1.0f - a) + static_cast<float>(tint.b()) * a));

    int max_in_diff = 0;
    for (int y = 26; y < 86; ++y) {
      for (int x = 34; x < 126; ++x) {
        const std::size_t idx = (static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * 4u;
        max_in_diff = std::max(max_in_diff, std::abs(static_cast<int>(px[idx + 0u]) - exp_r));
        max_in_diff = std::max(max_in_diff, std::abs(static_cast<int>(px[idx + 1u]) - exp_g));
        max_in_diff = std::max(max_in_diff, std::abs(static_cast<int>(px[idx + 2u]) - exp_b));
        max_in_diff = std::max(max_in_diff, std::abs(static_cast<int>(px[idx + 3u]) - 255));
      }
    }
    EXPECT_LE(max_in_diff, 1);

    // Confirm pixels outside the tinted rect remain untouched.
    const std::size_t out_idx = (static_cast<std::size_t>(8u) * kW + 8u) * 4u;
    EXPECT_EQ(px[out_idx + 0u], 40u);
    EXPECT_EQ(px[out_idx + 1u], 80u);
    EXPECT_EQ(px[out_idx + 2u], 160u);
    EXPECT_EQ(px[out_idx + 3u], 255u);

    canvas.shutdown();
    rt.destroy();
  }

  TEST_F(VfxVulkanFixture, ProgressiveBlurMatchesBlurExactZeroOnGpu) {
    constexpr uint16_t kW = 128u;
    constexpr uint16_t kH = 96u;
    Texture src = createPatternTexture(kW, kH);
    ASSERT_TRUE(src.isValid());

    const ProgressiveBlurConfig presets[] = {
        ProgressiveBlurConfig::bottomChrome(12.0f, 0.25f),
        ProgressiveBlurConfig::radialGradient(0.0f, 12.0f),
    };

    for (std::size_t i = 0u; i < 2u; ++i) {
      RenderTarget ref_rt;
      RenderTarget cand_rt;
      ASSERT_TRUE(ref_rt.ensureValid(kW, kH));
      ASSERT_TRUE(cand_rt.ensureValid(kW, kH));

      Blur blur;
      BlurOptions bopts{};
      bopts.type = BlurType::DualKawase;
      bopts.quality = BlurQuality::Balanced;
      bopts.format = BlurFormat::Rgba8;
      bopts.precision = BlurPrecision::Full;
      bopts.radius = 12.0f;
      bopts.progressive = presets[i];
      bopts.progressive.enabled = true;
      bopts.progressive.uniform_mode = false;
      ASSERT_TRUE(blur.prepare(kW, kH, shaders_, bopts, false));
      ASSERT_TRUE(blur.applyPreparedToTarget(0, src.handle(), kW, kH, ref_rt.handle(), nullptr));
      bgfx::frame();

      ProgressiveBlur pblur(12.0f);
      ProgressiveBlurOptions popts{};
      popts.type = BlurType::DualKawase;
      popts.quality = BlurQuality::Balanced;
      popts.format = BlurFormat::Rgba8;
      popts.precision = BlurPrecision::Full;
      popts.max_radius = 12.0f;
      popts.config = presets[i];
      ASSERT_TRUE(pblur.prepare(kW, kH, shaders_, popts, false));
      ASSERT_TRUE(pblur.apply(0, src.handle(), kW, kH, cand_rt.handle(), nullptr));
      bgfx::frame();

      const auto px_ref = readTexture(ref_rt.texture(), kW, kH);
      const auto px_cand = readTexture(cand_rt.texture(), kW, kH);
      ASSERT_EQ(px_ref.size(), px_cand.size());

      int max_diff = 0;
      for (std::size_t p = 0u; p < px_ref.size(); ++p) {
        max_diff = std::max(max_diff, std::abs(static_cast<int>(px_ref[p]) - static_cast<int>(px_cand[p])));
      }
      EXPECT_EQ(max_diff, 0) << "preset index=" << i;

      pblur.shutdown();
      blur.shutdown();
      ref_rt.destroy();
      cand_rt.destroy();
    }

    src.destroy();
  }

}  // namespace reflet::kit::vfx::test
