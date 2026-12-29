#include "backdrop_test_common.h"

namespace reflet::test {

  TEST_F(BackdropFixture, FrameInterpolatorInterpolatesBlendAndMotionCompensated) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture frame_a;
    Texture frame_b;
    ASSERT_TRUE(frame_a.create2D(128, 128));
    ASSERT_TRUE(frame_b.create2D(128, 128));

    FrameInterpolator gen;
    ASSERT_TRUE(gen.prepare(shaders, 128, 128, FrameGenMode::Blend));
    EXPECT_TRUE(gen.isPrepared());
    EXPECT_EQ(gen.passCount(), 1u);
    gen.setKeyFrames(frame_a.handle(), frame_b.handle());
    const auto blend_out = gen.generate(0, 0.5f);
    EXPECT_TRUE(bgfx::isValid(blend_out));
    EXPECT_EQ(blend_out.idx, gen.outputTexture().idx);
    bgfx::frame();

    ASSERT_TRUE(gen.prepare(shaders, 128, 128, FrameGenMode::MotionCompensated));
    EXPECT_GE(gen.passCount(), 2u);
    EXPECT_TRUE(gen.pushKeyFrame(0, frame_a.handle()));
    EXPECT_TRUE(gen.pushKeyFrame(1, frame_b.handle()));
    const Bounds roi(16.0f, 16.0f, 64.0f, 64.0f);
    const auto mc_out = gen.generate(2, 0.5f, BGFX_INVALID_HANDLE, &roi);
    EXPECT_TRUE(bgfx::isValid(mc_out));
    EXPECT_TRUE(bgfx::isValid(gen.flowTexture()));
    bgfx::frame();

    gen.releaseTargets();
    EXPECT_FALSE(gen.isPrepared());

    for (const FrameGenMode m : {FrameGenMode::BlockMatch, FrameGenMode::Extrapolate, FrameGenMode::Adaptive}) {
      ASSERT_TRUE(gen.prepare(shaders, 128, 128, m));
      EXPECT_EQ(gen.passCount(), 2u);
      gen.setKeyFrames(frame_a.handle(), frame_b.handle());
      EXPECT_TRUE(bgfx::isValid(gen.generate(0, 0.5f)));
      bgfx::frame();
    }
  }

  TEST_F(BackdropFixture, TemporalPacerComposesWithDownsampleAndFrameInterpolator) {
    TemporalPacer pacer(3, 0);
    const auto d0 = pacer.step();
    EXPECT_TRUE(d0.should_update);
    EXPECT_FLOAT_EQ(d0.alpha, 0.0f);

    const auto d1 = pacer.step();
    EXPECT_FALSE(d1.should_update);
    EXPECT_NEAR(d1.alpha, 1.0f / 3.0f, 1e-4f);

    const auto d2 = pacer.step();
    EXPECT_FALSE(d2.should_update);
    EXPECT_NEAR(d2.alpha, 2.0f / 3.0f, 1e-4f);

    const auto d3 = pacer.step();
    EXPECT_TRUE(d3.should_update);

    pacer.invalidate();
    EXPECT_TRUE(pacer.step().should_update);

    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(64, 64));

    Downsampler downsample;
    downsample.setUpdateIntervalFrames(2);
    ASSERT_TRUE(downsample.prepare(shaders, 64, 64, 2));
    const auto ds0 = downsample.process(0, source.handle());
    EXPECT_TRUE(bgfx::isValid(ds0));
    bgfx::frame();
    const auto ds1 = downsample.process(0, source.handle());
    EXPECT_EQ(ds1.idx, ds0.idx);
    bgfx::frame();

    FrameInterpolator gen;
    ASSERT_TRUE(gen.prepare(shaders, 64, 64, FrameGenMode::Blend));
    TemporalPacer gen_pacer(2, 0);
    EXPECT_TRUE(bgfx::isValid(gen.generatePaced(0, ds0, gen_pacer)));
    bgfx::frame();
    EXPECT_TRUE(bgfx::isValid(gen.generatePaced(0, ds0, gen_pacer)));
    bgfx::frame();
  }

  TEST_F(BackdropFixture, RenderGraphComposesDownsamplerBlurAndFrameGen) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(128, 128));

    Downsampler ds;
    ASSERT_TRUE(ds.prepare(shaders, 128, 128, 1));

    Blur blur(6.0f);
    ASSERT_TRUE(blur.prepare(64, 64, shaders, BlurOptions{.type = BlurType::DualKawase, .radius = 6.0f}, true));

    FrameInterpolator fg;
    ASSERT_TRUE(fg.prepare(shaders, 64, 64, FrameGenMode::Blend));
    TemporalPacer fg_pacer(2, 0);
    fg.setPacer(&fg_pacer);

    RenderGraph<8> graph;
    const int8_t n0 = graph.addNode(ds);
    const int8_t n1 = graph.addNode(blur, n0);
    const int8_t n2 = graph.addNode(fg, n1);
    ASSERT_GE(n2, 0);
    EXPECT_EQ(graph.size(), 3u);

    bgfx::ViewId view = 0;
    const auto out = graph.execute(view, source.handle());
    EXPECT_TRUE(bgfx::isValid(out));
    EXPECT_EQ(out.idx, graph.nodeOutput(static_cast<std::size_t>(n2)).idx);
    EXPECT_GT(view, 0u);
    bgfx::frame();
  }

  TEST_F(BackdropFixture, ToneMapperCasBloomGlassAndGraphLivenessWork) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(128, 128));

    class PooledLivenessNode final : public RenderNode {
     public:
      uint8_t slot{TransientTargetPoolBase::kInvalidSlot};

      [[nodiscard]] bgfx::TextureHandle evaluate(RenderNodeContext& ctx) noexcept override {
        slot = TransientTargetPoolBase::kInvalidSlot;
        if (!ctx.pool) {
          return BGFX_INVALID_HANDLE;
        }
        slot = ctx.pool->acquire(128, 128, bgfx::TextureFormat::RGBA8,
                                 BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, true);
        RenderTarget* rt = ctx.pool->get(slot);
        if (!rt || !rt->isValid()) {
          slot = TransientTargetPoolBase::kInvalidSlot;
          return BGFX_INVALID_HANDLE;
        }
        return rt->texture();
      }
      [[nodiscard]] uint8_t leasedPoolSlot() const noexcept override {
        return slot;
      }
      [[nodiscard]] const char* nodeName() const noexcept override {
        return "PooledLivenessNode";
      }
    };

    TransientTargetPool<16> pool;
    PooledLivenessNode s0, s1, s2;

    RenderGraph<8> pool_graph;
    pool_graph.setTargetPool(&pool);
    const int8_t i0 = pool_graph.addNode(s0);
    const int8_t i1 = pool_graph.addNode(s1, i0);
    const int8_t i2 = pool_graph.addNode(s2, i1);
    ASSERT_GE(i2, 0);
    bgfx::ViewId v = 0;
    EXPECT_TRUE(bgfx::isValid(pool_graph.execute(v, source.handle())));
    // Intra-frame liveness auto-release lets 3 sequential nodes share <= 2 pool slots!
    EXPECT_LE(pool.poolCount(), 2u);
    bgfx::frame();

    AutoExposure exposure;
    ASSERT_TRUE(exposure.prepare(shaders, 128, 128));
    ToneMapper tone_mapper;
    ASSERT_TRUE(tone_mapper.prepare(shaders, 128, 128, ToneMapMode::AgX));
    CasSharpen cas;
    ASSERT_TRUE(cas.prepare(shaders, 128, 128, 0.6f));
    Bloom bloom;
    ASSERT_TRUE(bloom.prepare(shaders, 128, 128, 3, 1.0f, 0.4f));
    GlassMaterial glass;
    ASSERT_TRUE(glass.prepare(shaders, 128, 128, GlassOptions{.style = GlassStyle::LiquidGlass}));

    RenderGraph<8> fx_graph;
    const int8_t g_exp = fx_graph.addNode(exposure);
    const int8_t g_bloom = fx_graph.addNode(bloom);
    const int8_t g_tm = fx_graph.addNode(tone_mapper, g_bloom, g_exp);
    const int8_t g_cas = fx_graph.addNode(cas, g_tm);
    const Bounds glass_roi(16.0f, 16.0f, 96.0f, 96.0f);
    const int8_t g_glass = fx_graph.addNode(glass, g_cas, RenderGraph<8>::kSourceInput, &glass_roi);
    ASSERT_GE(g_glass, 0);

    bgfx::ViewId fx_view = 0;
    EXPECT_TRUE(bgfx::isValid(fx_graph.execute(fx_view, source.handle())));
    bgfx::frame();
  }

  TEST_F(BackdropFixture, RetainedRenderGraphSkipsCleanFramesAndBatcherBaseUnifies) {
    ShapeBatcher sb;
    GlyphBatcher gb;
    RetainedBatch rb;
    const BatcherBase* batchers[3] = {&sb, &gb, &rb};
    EXPECT_FALSE(batchers[0]->isRetained());
    EXPECT_FALSE(batchers[1]->isRetained());
    EXPECT_TRUE(batchers[2]->isRetained());
    sb.clearDirty();
    EXPECT_FALSE(sb.isDirty());

    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(64, 64));

    CasSharpen cas0, cas1;
    ASSERT_TRUE(cas0.prepare(shaders, 64, 64, 0.5f));
    ASSERT_TRUE(cas1.prepare(shaders, 64, 64, 0.5f));

    RenderGraph<4> graph;
    graph.setRetained(true);
    const int8_t n0 = graph.addNode(cas0);
    const int8_t n1 = graph.addNode(cas1, n0);
    ASSERT_GE(n1, 0);

    bgfx::ViewId view = 0;
    const auto out0 = graph.execute(view, source.handle(), 1.0f / 60.0f, 1u);
    EXPECT_TRUE(bgfx::isValid(out0));
    EXPECT_FALSE(graph.wasLastExecuteCached());
    EXPECT_EQ(view, 2u);
    bgfx::frame();

    // Clean frame with explicit non-zero source_version: 0 views consumed, cached output reused.
    bgfx::ViewId view_clean = 0;
    const auto out1 = graph.execute(view_clean, source.handle(), 1.0f / 60.0f, 1u);
    EXPECT_EQ(out1.idx, out0.idx);
    EXPECT_TRUE(graph.wasLastExecuteCached());
    EXPECT_EQ(view_clean, 0u);
    bgfx::frame();

    // Partial invalidation of downstream node 1 only re-runs node 1 (1 view instead of 2).
    graph.invalidateNode(static_cast<std::size_t>(n1));
    bgfx::ViewId view_partial = 0;
    const auto out2 = graph.execute(view_partial, source.handle(), 1.0f / 60.0f, 1u);
    EXPECT_TRUE(bgfx::isValid(out2));
    EXPECT_FALSE(graph.wasLastExecuteCached());
    EXPECT_EQ(view_partial, 1u);
    bgfx::frame();
  }

  TEST_F(BackdropFixture, RenderGraphOutputSwitchReturnsCorrectNodeG01) {
    ASSERT_TRUE(bgfx_initialized_);
    Texture source;
    Texture tex_a;
    Texture tex_b;
    ASSERT_TRUE(source.create2D(64, 64));
    ASSERT_TRUE(tex_a.create2D(64, 64));
    ASSERT_TRUE(tex_b.create2D(64, 64));

    struct StubNodeFunctor {
      bgfx::TextureHandle tex = BGFX_INVALID_HANDLE;
      int eval_count{0};

      bgfx::TextureHandle operator()(RenderNodeContext&) noexcept {
        ++eval_count;
        return tex;
      }
    };
    StubNodeFunctor state_a{.tex = tex_a.handle()};
    StubNodeFunctor state_b{.tex = tex_b.handle()};

    CallbackNode node_a(CallbackNode::Fn(state_a), "NodeA");
    CallbackNode node_b(CallbackNode::Fn(state_b), "NodeB");

    RenderGraph<4> graph;
    graph.setRetained(true);
    graph.setCullingEnabled(true);
    const int8_t idx_a = graph.addNode(node_a);
    const int8_t idx_b = graph.addNode(node_b, idx_a);
    ASSERT_GE(idx_b, 0);
    graph.setOutputNode(idx_b);

    // Warm up graph with output = B.
    bgfx::ViewId v = 0;
    const auto out_b0 = graph.execute(v, source.handle(), 1.0f / 60.0f, 1u);
    EXPECT_EQ(out_b0.idx, tex_b.handle().idx);
    EXPECT_EQ(state_a.eval_count, 1);
    EXPECT_EQ(state_b.eval_count, 1);
    EXPECT_FALSE(graph.wasLastExecuteCached());

    // Repeated call with same source and version hits cache.
    v = 0;
    const auto out_b1 = graph.execute(v, source.handle(), 1.0f / 60.0f, 1u);
    EXPECT_EQ(out_b1.idx, tex_b.handle().idx);
    EXPECT_EQ(state_a.eval_count, 1);
    EXPECT_EQ(state_b.eval_count, 1);
    EXPECT_TRUE(graph.wasLastExecuteCached());

    // Switch output to A with unchanged source/version: must return A without re-evaluating.
    graph.setOutputNode(idx_a);
    v = 0;
    const auto out_a = graph.execute(v, source.handle(), 1.0f / 60.0f, 1u);
    EXPECT_EQ(out_a.idx, tex_a.handle().idx);
    EXPECT_EQ(state_a.eval_count, 1);
    EXPECT_EQ(state_b.eval_count, 1);

    // Switch back to B: must return B without re-evaluating while A is unchanged.
    graph.setOutputNode(idx_b);
    v = 0;
    const auto out_b2 = graph.execute(v, source.handle(), 1.0f / 60.0f, 1u);
    EXPECT_EQ(out_b2.idx, tex_b.handle().idx);
    EXPECT_EQ(state_a.eval_count, 1);
    EXPECT_EQ(state_b.eval_count, 1);

    // Switch to A, invalidate A and execute, then switch back to B: B must re-evaluate.
    graph.setOutputNode(idx_a);
    graph.invalidateNode(static_cast<std::size_t>(idx_a));
    v = 0;
    const auto out_a_dirty = graph.execute(v, source.handle(), 1.0f / 60.0f, 1u);
    EXPECT_EQ(out_a_dirty.idx, tex_a.handle().idx);
    EXPECT_EQ(state_a.eval_count, 2);
    EXPECT_EQ(state_b.eval_count, 1);

    graph.setOutputNode(idx_b);
    v = 0;
    const auto out_b_stale = graph.execute(v, source.handle(), 1.0f / 60.0f, 1u);
    EXPECT_EQ(out_b_stale.idx, tex_b.handle().idx);
    EXPECT_EQ(state_b.eval_count, 2);

    // Pin/unpin live subgraph toggle after upstream invalidation.
    graph.setOutputNode(idx_a);
    graph.invalidateNode(static_cast<std::size_t>(idx_a));
    v = 0;
    EXPECT_EQ(graph.execute(v, source.handle(), 1.0f / 60.0f, 1u).idx, tex_a.handle().idx);
    EXPECT_EQ(state_a.eval_count, 3);
    EXPECT_EQ(state_b.eval_count, 2);

    graph.setNodePinned(static_cast<std::size_t>(idx_b), true);
    v = 0;
    EXPECT_EQ(graph.execute(v, source.handle(), 1.0f / 60.0f, 1u).idx, tex_a.handle().idx);
    EXPECT_EQ(state_b.eval_count, 3);

    graph.setNodePinned(static_cast<std::size_t>(idx_b), false);
    v = 0;
    EXPECT_EQ(graph.execute(v, source.handle(), 1.0f / 60.0f, 1u).idx, tex_a.handle().idx);
    bgfx::frame();
  }

  TEST_F(BackdropFixture, RenderGraphOutputLifetimeNoAliasG02) {
    ASSERT_TRUE(bgfx_initialized_);
    Texture source;
    ASSERT_TRUE(source.create2D(64, 64));

    class PooledStubNode final : public RenderNode {
     public:
      bool should_fail{false};
      uint8_t slot{TransientTargetPoolBase::kInvalidSlot};
      bgfx::TextureHandle last_tex = BGFX_INVALID_HANDLE;
      int eval_count{0};

      [[nodiscard]] bgfx::TextureHandle evaluate(RenderNodeContext& ctx) noexcept override {
        ++eval_count;
        slot = TransientTargetPoolBase::kInvalidSlot;
        last_tex = BGFX_INVALID_HANDLE;
        if (should_fail || !ctx.pool) {
          return BGFX_INVALID_HANDLE;
        }
        slot = ctx.pool->acquire(64, 64, bgfx::TextureFormat::RGBA8,
                                 BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, false);
        RenderTarget* rt = ctx.pool->get(slot);
        if (!rt || !rt->isValid()) {
          slot = TransientTargetPoolBase::kInvalidSlot;
          return BGFX_INVALID_HANDLE;
        }
        last_tex = rt->texture();
        return last_tex;
      }
      [[nodiscard]] uint8_t leasedPoolSlot() const noexcept override {
        return slot;
      }
      [[nodiscard]] const char* nodeName() const noexcept override {
        return "PooledStubNode";
      }
    };

    // Output A is read by late pinned B, followed by compatible pinned C.
    TransientTargetPool<4> pool;
    PooledStubNode node_a;
    PooledStubNode node_b;
    PooledStubNode node_c;

    RenderGraph<8> graph;
    graph.setTargetPool(&pool);
    const int8_t idx_a = graph.addNode(node_a);
    const int8_t idx_b = graph.addNode(node_b, idx_a);
    const int8_t idx_c = graph.addNode(node_c);
    ASSERT_GE(idx_c, 0);
    graph.setOutputNode(idx_a);
    graph.setNodePinned(static_cast<std::size_t>(idx_b), true);
    graph.setNodePinned(static_cast<std::size_t>(idx_c), true);
    graph.compile();

    EXPECT_NE(graph.nodeAliasGroup(static_cast<std::size_t>(idx_a)),
              graph.nodeAliasGroup(static_cast<std::size_t>(idx_c)));

    bgfx::ViewId v = 0;
    const auto out_a = graph.execute(v, source.handle());
    ASSERT_TRUE(bgfx::isValid(out_a));
    EXPECT_NE(out_a.idx, node_c.last_tex.idx);
    EXPECT_GE(pool.activeCount(), 1u);
    pool.releaseAll();

    // Failure rollback must release only the graph's own leases, preserving external leases.
    const uint8_t ext_slot = pool.acquire(32, 32, bgfx::TextureFormat::RGBA8,
                                          BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, false);
    ASSERT_NE(ext_slot, TransientTargetPoolBase::kInvalidSlot);
    const uint64_t ext_lease = pool.leaseId(ext_slot);
    node_b.should_fail = true;
    v = 0;
    EXPECT_FALSE(bgfx::isValid(graph.execute(v, source.handle())));
    EXPECT_EQ(pool.activeCount(), 1u);
    EXPECT_EQ(pool.leaseId(ext_slot), ext_lease);
    node_b.should_fail = false;
    pool.release(ext_slot);
    pool.releaseAll();

    // Switching the target pool must invalidate cached results bound to the old pool.
    TransientTargetPool<4> pool2;
    PooledStubNode single_node;
    RenderGraph<4> swap_graph;
    swap_graph.setRetained(true);
    swap_graph.setTargetPool(&pool);
    ASSERT_GE(swap_graph.addNode(single_node), 0);
    v = 0;
    EXPECT_TRUE(bgfx::isValid(swap_graph.execute(v, source.handle(), 1.0f / 60.0f, 1u)));
    const int evals_before_swap = single_node.eval_count;
    swap_graph.setTargetPool(&pool2);
    v = 0;
    EXPECT_TRUE(bgfx::isValid(swap_graph.execute(v, source.handle(), 1.0f / 60.0f, 1u)));
    EXPECT_GT(single_node.eval_count, evals_before_swap);
    EXPECT_FALSE(swap_graph.wasLastExecuteCached());
    pool.releaseAll();
    pool2.releaseAll();

    // Double-release of a stale slot lease after reacquisition must not drop the new lease.
    const uint8_t s1 = pool.acquire(16, 16);
    ASSERT_NE(s1, TransientTargetPoolBase::kInvalidSlot);
    const uint64_t lease1 = pool.leaseId(s1);
    ASSERT_TRUE(pool.releaseLease(s1, lease1));
    const uint8_t s2 = pool.acquire(16, 16);
    ASSERT_EQ(s2, s1);
    const uint64_t lease2 = pool.leaseId(s2);
    EXPECT_NE(lease2, lease1);
    EXPECT_FALSE(pool.releaseLease(s1, lease1));
    EXPECT_EQ(pool.leaseId(s2), lease2);
    EXPECT_EQ(pool.activeCount(), 1u);
    EXPECT_TRUE(pool.releaseLease(s2, lease2));
    pool.releaseAll();
    bgfx::frame();
  }

  TEST_F(BackdropFixture, RenderGraphParamInvalidationG03) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    ASSERT_TRUE(source.create2D(64, 64));

    auto runStep = [&](auto& graph, bool expect_rerun, const char* label) {
      bgfx::ViewId v = 0;
      const auto out = graph.execute(v, source.handle(), 1.0f / 60.0f, 1u);
      EXPECT_TRUE(bgfx::isValid(out)) << label;
      EXPECT_EQ(!graph.wasLastExecuteCached(), expect_rerun) << label;
      if (expect_rerun) {
        EXPECT_GT(v, 0u) << label;
      } else {
        EXPECT_EQ(v, 0u) << label;
      }
      bgfx::frame();
    };

    // ToneMapper: setMode, setExposureBias, setGammaEncode.
    {
      ToneMapper tm;
      ASSERT_TRUE(tm.prepare(shaders, 64, 64, ToneMapMode::KhronosPbrNeutral));
      RenderGraph<2> g;
      g.setRetained(true);
      ASSERT_GE(g.addNode(tm), 0);
      runStep(g, true, "ToneMapper initial");
      tm.setMode(ToneMapMode::KhronosPbrNeutral);
      runStep(g, false, "ToneMapper::setMode(same)");
      tm.setMode(ToneMapMode::AgX);
      runStep(g, true, "ToneMapper::setMode(AgX)");
      tm.setExposureBias(1.5f);
      runStep(g, true, "ToneMapper::setExposureBias(1.5)");
      tm.setExposureBias(1.5f);
      runStep(g, false, "ToneMapper::setExposureBias(same)");
      tm.setGammaEncode(false);
      runStep(g, true, "ToneMapper::setGammaEncode(false)");
      tm.setGammaEncode(false);
      runStep(g, false, "ToneMapper::setGammaEncode(same)");
      tm.shutdown();
    }

    // CasSharpen: setSharpness (including clamp canonical equality).
    {
      CasSharpen cas;
      ASSERT_TRUE(cas.prepare(shaders, 64, 64, 0.5f));
      RenderGraph<2> g;
      g.setRetained(true);
      ASSERT_GE(g.addNode(cas), 0);
      runStep(g, true, "CasSharpen initial");
      cas.setSharpness(0.5f);
      runStep(g, false, "CasSharpen::setSharpness(same)");
      cas.setSharpness(0.8f);
      runStep(g, true, "CasSharpen::setSharpness(0.8)");
      cas.setSharpness(5.0f);
      runStep(g, true, "CasSharpen::setSharpness(5.0->1.0)");
      cas.setSharpness(1.0f);
      runStep(g, false, "CasSharpen::setSharpness(1.0 canonical eq)");
      cas.shutdown();
    }

    // GlassMaterial: setOptions.
    {
      GlassMaterial glass;
      GlassOptions opts{};
      ASSERT_TRUE(glass.prepare(shaders, 64, 64, opts));
      RenderGraph<2> g;
      g.setRetained(true);
      ASSERT_GE(g.addNode(glass), 0);
      runStep(g, true, "GlassMaterial initial");
      glass.setOptions(opts);
      runStep(g, false, "GlassMaterial::setOptions(same)");
      opts.refraction = 4.0f;
      glass.setOptions(opts);
      runStep(g, true, "GlassMaterial::setOptions(changed)");
      glass.shutdown();
    }

    // Downsampler: setKarisThreshold, setFilter.
    {
      Downsampler ds;
      ds.setFilter(DownsampleFilter::KarisAverage);
      ASSERT_TRUE(ds.prepare(shaders, 64, 64, 2));
      RenderGraph<2> g;
      g.setRetained(true);
      ASSERT_GE(g.addNode(ds), 0);
      runStep(g, true, "Downsampler initial");
      ds.setKarisThreshold(1.5f);
      runStep(g, true, "Downsampler::setKarisThreshold(1.5)");
      ds.setKarisThreshold(1.5f);
      runStep(g, false, "Downsampler::setKarisThreshold(same)");
      ds.setFilter(DownsampleFilter::Bilinear);
      runStep(g, true, "Downsampler::setFilter(Bilinear)");
      ds.setFilter(DownsampleFilter::Bilinear);
      runStep(g, false, "Downsampler::setFilter(same)");
      ds.shutdown();
    }

    // Upsampler: setFilterRadius, setBlendWeight, setBlendMode, setInputSize.
    {
      Upsampler up;
      ASSERT_TRUE(up.prepare(shaders, 64, 64, 2));
      RenderGraph<2> g;
      g.setRetained(true);
      ASSERT_GE(g.addNode(up), 0);
      runStep(g, true, "Upsampler initial");
      up.setFilterRadius(2.0f);
      runStep(g, true, "Upsampler::setFilterRadius(2.0)");
      up.setFilterRadius(2.0f);
      runStep(g, false, "Upsampler::setFilterRadius(same)");
      up.setFilterRadius(-1.0f);
      runStep(g, true, "Upsampler::setFilterRadius(-1.0->1.0)");
      up.setFilterRadius(1.0f);
      runStep(g, false, "Upsampler::setFilterRadius(1.0 canonical eq)");
      up.setBlendWeight(0.5f);
      runStep(g, true, "Upsampler::setBlendWeight(0.5)");
      up.setBlendMode(UpsampleBlend::Additive);
      runStep(g, true, "Upsampler::setBlendMode(Additive)");
      up.setInputSize(16, 16);
      runStep(g, true, "Upsampler::setInputSize(16,16)");
      up.shutdown();
    }

    // Bloom: setThreshold, setIntensity.
    {
      Bloom bloom;
      ASSERT_TRUE(bloom.prepare(shaders, 64, 64, 3, 1.0f, 0.4f));
      RenderGraph<2> g;
      g.setRetained(true);
      ASSERT_GE(g.addNode(bloom), 0);
      runStep(g, true, "Bloom initial");
      bloom.setThreshold(2.0f);
      runStep(g, true, "Bloom::setThreshold(2.0)");
      bloom.setThreshold(2.0f);
      runStep(g, false, "Bloom::setThreshold(same)");
      bloom.setIntensity(0.8f);
      runStep(g, true, "Bloom::setIntensity(0.8)");
      bloom.setIntensity(0.8f);
      runStep(g, false, "Bloom::setIntensity(same)");
      bloom.shutdown();
    }

    // Blur: setRadius, setQuality, setDownsampleLevels, setType, setProgressive.
    {
      Blur blur;
      ASSERT_TRUE(blur.prepare(64, 64, shaders, BlurOptions{.radius = 8.0f}, true));
      RenderGraph<2> g;
      g.setRetained(true);
      ASSERT_GE(g.addNode(blur), 0);
      runStep(g, true, "Blur initial");
      blur.setRadius(16.0f);
      runStep(g, true, "Blur::setRadius(16.0)");
      blur.setRadius(16.0f);
      runStep(g, false, "Blur::setRadius(same)");
      blur.setRadius(-3.0f);
      runStep(g, true, "Blur::setRadius(-3.0->0.0)");
      blur.setRadius(0.0f);
      runStep(g, false, "Blur::setRadius(0.0 canonical eq)");
      blur.setQuality(BlurQuality::Fast);
      runStep(g, true, "Blur::setQuality(Fast)");
      blur.setQuality(BlurQuality::Fast);
      runStep(g, false, "Blur::setQuality(same)");
      blur.setDownsampleLevels(1);
      runStep(g, true, "Blur::setDownsampleLevels(1)");
      blur.setDownsampleLevels(1);
      runStep(g, false, "Blur::setDownsampleLevels(same)");
      blur.setType(BlurType::Gaussian);
      runStep(g, true, "Blur::setType(Gaussian)");
      blur.setType(BlurType::Gaussian);
      runStep(g, false, "Blur::setType(same)");
      const BlurProgressiveConfig prog = BlurProgressiveConfig::verticalGradient(0.0f, 12.0f);
      blur.setProgressive(prog);
      runStep(g, true, "Blur::setProgressive(verticalGradient)");
      blur.setProgressive(prog);
      runStep(g, false, "Blur::setProgressive(same)");
      blur.shutdown();
    }
  }

  TEST_F(BackdropFixture, SharedNodeAcrossTwoGraphsG04) {
    ASSERT_TRUE(bgfx_initialized_);
    Texture source;
    Texture out_tex;
    ASSERT_TRUE(source.create2D(64, 64));
    ASSERT_TRUE(out_tex.create2D(64, 64));

    struct CountingFunctor {
      bgfx::TextureHandle tex = BGFX_INVALID_HANDLE;
      int eval_count{0};

      bgfx::TextureHandle operator()(RenderNodeContext&) noexcept {
        ++eval_count;
        return tex;
      }
    };
    CountingFunctor shared_fn{.tex = out_tex.handle()};
    CallbackNode shared_node(CallbackNode::Fn(shared_fn), "SharedNode");

    RenderGraph<2> g1;
    RenderGraph<2> g2;
    g1.setRetained(true);
    g2.setRetained(true);
    ASSERT_GE(g1.addNode(shared_node), 0);
    ASSERT_GE(g2.addNode(shared_node), 0);

    bgfx::ViewId v = 0;
    EXPECT_EQ(g1.execute(v, source.handle(), 1.0f / 60.0f, 1u).idx, out_tex.handle().idx);
    EXPECT_EQ(shared_fn.eval_count, 1);
    EXPECT_EQ(g2.execute(v, source.handle(), 1.0f / 60.0f, 1u).idx, out_tex.handle().idx);
    EXPECT_EQ(shared_fn.eval_count, 2);

    // Mark dirty once: g1 clears dirty_, yet g2 must still observe the revision bump.
    shared_node.markDirty();
    EXPECT_EQ(g1.execute(v, source.handle(), 1.0f / 60.0f, 1u).idx, out_tex.handle().idx);
    EXPECT_FALSE(g1.wasLastExecuteCached());
    EXPECT_EQ(shared_fn.eval_count, 3);

    EXPECT_EQ(g2.execute(v, source.handle(), 1.0f / 60.0f, 1u).idx, out_tex.handle().idx);
    EXPECT_FALSE(g2.wasLastExecuteCached());
    EXPECT_EQ(shared_fn.eval_count, 4);

    // Both graphs now hit cache on unchanged revision.
    EXPECT_EQ(g1.execute(v, source.handle(), 1.0f / 60.0f, 1u).idx, out_tex.handle().idx);
    EXPECT_TRUE(g1.wasLastExecuteCached());
    EXPECT_EQ(g2.execute(v, source.handle(), 1.0f / 60.0f, 1u).idx, out_tex.handle().idx);
    EXPECT_TRUE(g2.wasLastExecuteCached());
    EXPECT_EQ(shared_fn.eval_count, 4);
    bgfx::frame();
  }

  TEST_F(BackdropFixture, UnknownSourceVersionDisablesCacheHitG05) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture src_a;
    Texture src_b;
    ASSERT_TRUE(src_a.create2D(64, 64));
    ASSERT_TRUE(src_b.create2D(64, 64));

    CasSharpen cas;
    ASSERT_TRUE(cas.prepare(shaders, 64, 64, 0.5f));
    RenderGraph<2> graph;
    graph.setRetained(true);
    ASSERT_GE(graph.addNode(cas), 0);

    // Unknown version (0) must never produce a retained pixel cache hit.
    bgfx::ViewId v = 0;
    EXPECT_TRUE(bgfx::isValid(graph.execute(v, src_a.handle(), 1.0f / 60.0f, 0u)));
    EXPECT_FALSE(graph.wasLastExecuteCached());
    EXPECT_EQ(v, 1u);
    bgfx::frame();

    v = 0;
    EXPECT_TRUE(bgfx::isValid(graph.execute(v, src_a.handle(), 1.0f / 60.0f, 0u)));
    EXPECT_FALSE(graph.wasLastExecuteCached());
    EXPECT_EQ(v, 1u);
    bgfx::frame();

    // Explicit non-zero version hits cache until bumped.
    v = 0;
    EXPECT_TRUE(bgfx::isValid(graph.execute(v, src_a.handle(), 1.0f / 60.0f, 10u)));
    EXPECT_FALSE(graph.wasLastExecuteCached());
    EXPECT_EQ(v, 1u);
    bgfx::frame();

    v = 0;
    EXPECT_TRUE(bgfx::isValid(graph.execute(v, src_a.handle(), 1.0f / 60.0f, 10u)));
    EXPECT_TRUE(graph.wasLastExecuteCached());
    EXPECT_EQ(v, 0u);
    bgfx::frame();

    // Downsampler temporal cache must miss when source handle changes.
    Downsampler ds;
    ASSERT_TRUE(ds.prepare(shaders, 64, 64, 2));
    ds.setUpdateIntervalFrames(2u);
    ASSERT_TRUE(bgfx::isValid(ds.process(0, src_a.handle())));
    EXPECT_EQ(ds.lastViewsConsumed(), 2u);
    bgfx::frame();
    ASSERT_TRUE(bgfx::isValid(ds.process(0, src_a.handle())));
    EXPECT_EQ(ds.lastViewsConsumed(), 0u);
    bgfx::frame();
    ASSERT_TRUE(bgfx::isValid(ds.process(0, src_b.handle())));
    EXPECT_EQ(ds.lastViewsConsumed(), 2u);
    bgfx::frame();
    ds.shutdown();

    // Upsampler temporal cache must miss when source handle changes.
    Upsampler up;
    ASSERT_TRUE(up.prepare(shaders, 64, 64, 2));
    up.setUpdateIntervalFrames(2u);
    ASSERT_TRUE(bgfx::isValid(up.processSingle(0, src_a.handle(), 32, 32)));
    EXPECT_EQ(up.lastViewsConsumed(), 1u);
    bgfx::frame();
    ASSERT_TRUE(bgfx::isValid(up.processSingle(0, src_a.handle(), 32, 32)));
    EXPECT_EQ(up.lastViewsConsumed(), 0u);
    bgfx::frame();
    ASSERT_TRUE(bgfx::isValid(up.processSingle(0, src_b.handle(), 32, 32)));
    EXPECT_EQ(up.lastViewsConsumed(), 1u);
    bgfx::frame();
    up.shutdown();
    cas.shutdown();
  }

  TEST_F(BackdropFixture, HistoryAndAlwaysRunPoliciesG06) {
    ASSERT_TRUE(bgfx_initialized_);
    ShaderCache shaders;
    ASSERT_TRUE(shaders.initialize());
    Texture source;
    Texture out_tex;
    ASSERT_TRUE(source.create2D(64, 64));
    ASSERT_TRUE(out_tex.create2D(64, 64));

    struct SideEffectFunctor {
      bgfx::TextureHandle tex = BGFX_INVALID_HANDLE;
      int calls{0};

      bgfx::TextureHandle operator()(RenderNodeContext&) noexcept {
        ++calls;
        return tex;
      }
    };
    SideEffectFunctor fn{.tex = out_tex.handle()};
    CallbackNode side_effect(CallbackNode::Fn(fn), "SideEffect", NodeExecutionPolicy::AlwaysRun);

    RenderGraph<2> g_cb;
    g_cb.setRetained(true);
    ASSERT_GE(g_cb.addNode(side_effect), 0);

    bgfx::ViewId v = 0;
    EXPECT_TRUE(bgfx::isValid(g_cb.execute(v, source.handle(), 1.0f / 60.0f, 1u)));
    EXPECT_FALSE(g_cb.wasLastExecuteCached());
    EXPECT_EQ(fn.calls, 1);
    EXPECT_TRUE(bgfx::isValid(g_cb.execute(v, source.handle(), 1.0f / 60.0f, 1u)));
    EXPECT_FALSE(g_cb.wasLastExecuteCached());
    EXPECT_EQ(fn.calls, 2);

    // AutoExposure (HasHistory) must continue adapting on static retained scenes.
    AutoExposure ae;
    ASSERT_TRUE(ae.prepare(shaders, 64, 64));
    EXPECT_EQ(ae.executionPolicy(), NodeExecutionPolicy::HasHistory);
    RenderGraph<2> g_ae;
    g_ae.setRetained(true);
    ASSERT_GE(g_ae.addNode(ae), 0);

    v = 0;
    EXPECT_TRUE(bgfx::isValid(g_ae.execute(v, source.handle(), 1.0f / 60.0f, 1u)));
    EXPECT_GT(v, 0u);
    bgfx::frame();

    v = 0;
    EXPECT_TRUE(bgfx::isValid(g_ae.execute(v, source.handle(), 1.0f / 60.0f, 1u)));
    EXPECT_FALSE(g_ae.wasLastExecuteCached());
    EXPECT_GT(v, 0u);
    bgfx::frame();

    ae.shutdown();
  }
}  // namespace reflet::test
