#include <reflet_tests/internal/mock_bgfx_backend.h>
#include <reflet_tests/internal/test_font_fixture.h>
#include <reflet_tests/internal/test_framework.h>

#include <reflet_base/async/virtual_threads.h>
#include <reflet_graphics/canvas/canvas.h>
#include <reflet_graphics/compositing/backdrop.h>
#include <reflet_graphics/compositing/surface_filter.h>
#include <reflet_graphics/rendering/base/renderer.h>
#include <reflet_graphics/rendering/base/swap_chain.h>
#include <reflet_graphics/rendering/graph/render_node.h>
#include <reflet_graphics/rendering/graph/transient_pool.h>
#include <reflet_graphics/rendering/resources/shader.h>
#include <reflet_graphics/typography/font/font.h>
#include <reflet_kits/vfx/blur/blur.h>
#include <reflet_kits/vfx/sharpen/cas_sharpen.h>
#include <reflet_ui/frame/frame.h>
#include <reflet_ui/frame/popup_surface.h>
#include <reflet_platform/window/window_manager.h>

#include <array>
#include <atomic>
#include <cstdint>

namespace {

  using namespace reflet;

  class MockContentFrame final : public Frame {
   public:
    explicit MockContentFrame(Color fill = Color(32, 40, 56, 235)) noexcept : fill_(fill) {
    }

    void draw(Canvas& canvas) override {
      ++draw_count;
      canvas.color(fill_).borderColor(Color(255, 255, 255, 40), 1.0f).roundedRect(bounds_, 10.0f).noBorder();
    }

    bool onTick(float /*dt*/) noexcept override {
      ++tick_count;
      return false;
    }

    int draw_count{0};
    int tick_count{0};

   private:
    Color fill_{};
  };

  // Compile-time checks for solvePopoverPlacement
  constexpr Bounds kWorkArea(0.0f, 0.0f, 1920.0f, 1080.0f);
  constexpr SolvedPlacement kBottomFlipped = solvePopoverPlacement(Bounds(100.0f, 980.0f, 120.0f, 36.0f),
                                                                   Point(200.0f, 160.0f),
                                                                   kWorkArea,
                                                                   PopoverPlacement::BottomStart,
                                                                   6.0f);
  static_assert(kBottomFlipped.flipped);
  static_assert(kBottomFlipped.resolved_placement == PopoverPlacement::TopStart);
  static_assert(kBottomFlipped.bounds.y == 980.0f - 6.0f - 160.0f);

  constexpr SolvedPlacement kOuterDockFlipped = solvePopoverPlacement(Bounds(1700.0f, 100.0f, 200.0f, 400.0f),
                                                                      Point(260.0f, 300.0f),
                                                                      kWorkArea,
                                                                      PopoverPlacement::OuterRightDock,
                                                                      6.0f);
  static_assert(kOuterDockFlipped.flipped);
  static_assert(kOuterDockFlipped.resolved_placement == PopoverPlacement::OuterLeftDock);
  static_assert(kOuterDockFlipped.bounds.x == 1700.0f - 6.0f - 260.0f);

  constexpr SolvedPlacement kCursorFlipped = solvePopoverPlacement(Bounds(1850.0f, 1040.0f, 1.0f, 1.0f),
                                                                   Point(220.0f, 200.0f),
                                                                   kWorkArea,
                                                                   PopoverPlacement::CursorAt,
                                                                   8.0f);
  static_assert(kCursorFlipped.flipped);
  static_assert(kCursorFlipped.bounds.x == 1850.0f - 8.0f - 220.0f);
  static_assert(kCursorFlipped.bounds.y == 1040.0f - 8.0f - 200.0f);

}  // namespace

TEST(MultiWindowSwapChainTest, SwapChainSurfaceLifecycleAndResizeNoop) {
  ::testing::NiceMock<reflet::test::MockBgfxCallback> mock_cb;
  EXPECT_CALL(mock_cb, onFatal(::testing::_, ::testing::_, ::testing::_, ::testing::_)).Times(0);

  Renderer renderer;
  RendererConfig cfg{};
  cfg.width = 800;
  cfg.height = 600;
  cfg.api = GpuBackend::Noop;
  cfg.headless = true;
  cfg.callback = &mock_cb;
  ASSERT_TRUE(renderer.initialize(cfg));
  EXPECT_TRUE(renderer.capabilities().swap_chain_supported);

  int fake_nwh = 1;
  SwapChainSurface surface;
  EXPECT_FALSE(surface.isValid());
  EXPECT_FALSE(surface.create(nullptr, 640, 480));
  EXPECT_FALSE(surface.create(&fake_nwh, 0, 480));
  EXPECT_FALSE(surface.create(&fake_nwh, 640, 0));

  ASSERT_TRUE(surface.create(&fake_nwh, 640, 480));
  EXPECT_TRUE(surface.isValid());
  EXPECT_TRUE(bgfx::isValid(surface.handle()));
  EXPECT_EQ(surface.width(), 640u);
  EXPECT_EQ(surface.height(), 480u);
  EXPECT_EQ(surface.nativeWindowHandle(), &fake_nwh);

  const bgfx::FrameBufferHandle initial_handle = surface.handle();
  EXPECT_TRUE(surface.resize(640, 480));
  EXPECT_EQ(surface.handle().idx, initial_handle.idx);

  EXPECT_FALSE(surface.resize(0, 200));
  ASSERT_TRUE(surface.resize(1024, 768));
  EXPECT_TRUE(surface.isValid());
  EXPECT_EQ(surface.width(), 1024u);
  EXPECT_EQ(surface.height(), 768u);

  SwapChainSurface moved = std::move(surface);
  EXPECT_FALSE(surface.isValid());
  EXPECT_TRUE(moved.isValid());
  EXPECT_EQ(moved.width(), 1024u);
  EXPECT_EQ(moved.height(), 768u);

  moved.destroy();
  EXPECT_FALSE(moved.isValid());
  EXPECT_EQ(moved.width(), 0u);
  EXPECT_EQ(moved.height(), 0u);
  EXPECT_EQ(moved.nativeWindowHandle(), nullptr);

  renderer.shutdown();
  EXPECT_EQ(mock_cb.fatal_count.load(), 0u);
}

TEST(MultiWindowSwapChainTest, CanvasAndBlurWithExplicitFrameBuffer) {
  ::testing::NiceMock<reflet::test::MockBgfxCallback> mock_cb;
  EXPECT_CALL(mock_cb, onFatal(::testing::_, ::testing::_, ::testing::_, ::testing::_)).Times(0);

  Renderer renderer;
  RendererConfig cfg{};
  cfg.width = 640;
  cfg.height = 480;
  cfg.api = GpuBackend::Noop;
  cfg.headless = true;
  cfg.callback = &mock_cb;
  ASSERT_TRUE(renderer.initialize(cfg));

  ShaderCache cache;
  ASSERT_TRUE(cache.initialize());

  FontAtlas atlas;
  ASSERT_TRUE(reflet::test::initTestFont(atlas, true));

  int secondary_nwh = 2;
  SwapChainSurface surface;
  ASSERT_TRUE(surface.create(&secondary_nwh, 400, 300));

  Canvas canvas;
  ASSERT_TRUE(canvas.initialize(400, 300, &cache, &atlas));

  Blur blur(6.0f);
  ASSERT_TRUE(blur.initialize(400, 300, cache));
  canvas.setBackdropEffect(&blur);

  Font font(&atlas, 14.0f);
  for (int i = 0; i < 2; ++i) {
    canvas.beginFrame(16, 400, 300, surface.handle());
    canvas.color(Color(24, 28, 38, 255)).roundedRect(Bounds(0.0f, 0.0f, 400.0f, 300.0f), 12.0f);
    canvas.applyBackdropEffect(Bounds(20.0f, 20.0f, 240.0f, 160.0f), PostEffectParams{8.0f});
    canvas.color(Color(255, 255, 255, 255)).text("Secondary SwapChain", font, Bounds(30.0f, 30.0f, 200.0f, 24.0f));
    canvas.endFrame();
    EXPECT_TRUE(canvas.backdropEffectUsed());
    renderer.frame();
  }

  blur.blit(32, atlas.texture(), 400, 300, surface.handle());
  renderer.frame();
  blur.shutdown();

  canvas.shutdown();
  surface.destroy();
  atlas.shutdown();
  cache.shutdown();
  renderer.shutdown();
  EXPECT_EQ(mock_cb.fatal_count.load(), 0u);
}

TEST(MultiWindowSwapChainTest, WindowManagerMultiWindowAndPopupsZeroAlloc) {
  ::testing::NiceMock<reflet::test::MockBgfxCallback> mock_cb;
  EXPECT_CALL(mock_cb, onFatal(::testing::_, ::testing::_, ::testing::_, ::testing::_)).Times(0);

  HeadlessWindow primary;
  primary.screenPos({100.0f, 80.0f}).workArea({0.0f, 0.0f, 1920.0f, 1080.0f}).setBgfxCallback(&mock_cb);
  ASSERT_TRUE(primary.open("Primary", 1280, 720, GpuBackend::Noop));
  ASSERT_TRUE(primary.renderer().isInitialized());
  EXPECT_TRUE(primary.renderer().capabilities().swap_chain_supported);

  MockContentFrame primary_root(Color(18, 20, 28, 255));
  primary.setRootFrame(&primary_root);

  ShaderCache cache;
  ASSERT_TRUE(cache.initialize());

  FontAtlas atlas;
  ASSERT_TRUE(reflet::test::initTestFont(atlas, true));

  DefaultVirtualScheduler scheduler(0, false);
  scheduler.start(0);

  WindowManager mgr;
  std::array<HeadlessWindow, WindowManager::kMaxOwnedPopups> popup_pool{};
  mgr.setPopupFactory([&popup_pool](std::size_t slot) noexcept -> Window* {
    return (slot < popup_pool.size()) ? &popup_pool[slot] : nullptr;
  });

  ASSERT_TRUE(mgr.attachPrimary(primary, &cache, &atlas, &scheduler));
  EXPECT_EQ(PopupSurfaceRegistry::defaultBridge(), &mgr);
  EXPECT_TRUE(mgr.supportsMultiWindowPopups());
  EXPECT_EQ(mgr.windowCount(), 1u);
  EXPECT_EQ(mgr.parentScreenBounds(), Bounds(100.0f, 80.0f, 1280.0f, 720.0f));
  EXPECT_EQ(mgr.parentClientToScreen(Point(10.0f, 20.0f)), Point(110.0f, 100.0f));

  // Verify scheduler wake callback integration -> primary.wakeEventLoop()
  std::atomic<int> main_jobs_ran{0};
  EXPECT_TRUE(
      scheduler.tryPostMain([&main_jobs_ran]() noexcept { main_jobs_ran.fetch_add(1, std::memory_order_relaxed); }));
  EXPECT_GE(primary.wakeCount(), 1u);
  mgr.pollAll();
  EXPECT_EQ(main_jobs_ran.load(std::memory_order_relaxed), 1);

  HeadlessWindow secondary;
  MockContentFrame secondary_root(Color(30, 36, 48, 255));
  secondary.role(WindowRole::Secondary).parentWindow(&primary).setRootFrame(&secondary_root);
  ASSERT_TRUE(secondary.open("Secondary", 480, 360, GpuBackend::Auto));
  ASSERT_TRUE(mgr.addWindow(secondary));
  EXPECT_EQ(mgr.windowCount(), 2u);

  // Warm-up frames (primary + secondary + one transient popup) before zero-alloc guard
  MockContentFrame popup_root(Color(40, 44, 62, 230));
  const PopupSurfaceDesc warmup_desc{
      .screen_bounds = Bounds(1386.0f, 80.0f, 260.0f, 300.0f),
      .transparent = true,
      .focusable = false,
      .always_on_top = true,
      .auto_dismiss_outside = true,
      .title = "WarmupPopup",
  };
  const PopupHandle warmup_handle = mgr.openPopup(&popup_root, warmup_desc);
  ASSERT_NE(warmup_handle, kInvalidPopupHandle);
  for (int f = 0; f < 3; ++f) {
    mgr.pollAll();
    mgr.tickAll(0.016f);
    mgr.renderAll();
  }
  mgr.closePopup(warmup_handle);
  EXPECT_FALSE(mgr.isPopupOpen(warmup_handle));
  EXPECT_TRUE(popup_pool[0].isRunning());
  EXPECT_EQ(mgr.windowCount(), 2u);

  // Steady-state multi-window + popup open/update/render/close must do ZERO heap allocations
  {
    SCOPED_ZERO_ALLOC_GUARD();

    const PopupSurfaceDesc desc{
        .screen_bounds = Bounds(1386.0f, 80.0f, 260.0f, 320.0f),
        .transparent = true,
        .focusable = false,
        .always_on_top = true,
        .auto_dismiss_outside = true,
        .title = "DockedPopup",
    };
    const PopupHandle h = mgr.openPopup(&popup_root, desc);
    EXPECT_NE(h, kInvalidPopupHandle);
    EXPECT_TRUE(mgr.isPopupOpen(h));
    EXPECT_EQ(mgr.activePopupCount(), 1u);
    EXPECT_EQ(mgr.windowCount(), 3u);

    for (int f = 0; f < 4; ++f) {
      mgr.pollAll();
      mgr.tickAll(0.016f);
      mgr.renderAll();
    }
    EXPECT_FALSE(popup_pool[0].isRunning());

    mgr.updatePopupBounds(h, Bounds(1400.0f, 120.0f, 300.0f, 360.0f));
    mgr.renderAll();

    mgr.closePopup(h);
    EXPECT_FALSE(mgr.isPopupOpen(h));
    EXPECT_EQ(mgr.activePopupCount(), 0u);
    EXPECT_EQ(mgr.windowCount(), 2u);

    // Reopen to confirm generational handle change and slot reuse without allocations
    const PopupHandle h2 = mgr.openPopup(&popup_root, desc);
    EXPECT_NE(h2, kInvalidPopupHandle);
    EXPECT_NE(h2, h);
    EXPECT_FALSE(mgr.isPopupOpen(h));
    EXPECT_TRUE(mgr.isPopupOpen(h2));
    mgr.renderAll();
    mgr.closePopup(h2);
    EXPECT_TRUE(popup_pool[0].isRunning());
    EXPECT_TRUE(mgr.tickAll(0.016f));
  }

  EXPECT_GT(primary_root.draw_count, 0);
  EXPECT_GT(secondary_root.draw_count, 0);
  EXPECT_GT(popup_root.draw_count, 0);
  EXPECT_GT(primary.swapCount(), 0u);
  EXPECT_GT(secondary.swapCount(), 0u);

  mgr.shutdown();
  EXPECT_FALSE(popup_pool[0].isRunning());
  EXPECT_FALSE(popup_pool[1].isRunning());
  EXPECT_EQ(PopupSurfaceRegistry::defaultBridge(), nullptr);
  EXPECT_EQ(mgr.windowCount(), 0u);
  scheduler.stop();

  atlas.shutdown();
  cache.shutdown();
  secondary.close();
  primary.close();
  EXPECT_EQ(mock_cb.fatal_count.load(), 0u);
}

TEST(RenderGraphAndBackdropTest, DeadPassCullingAliasGroupsAndSourceVersion) {
  ::testing::NiceMock<reflet::test::MockBgfxCallback> mock_cb;
  EXPECT_CALL(mock_cb, onFatal(::testing::_, ::testing::_, ::testing::_, ::testing::_)).Times(0);

  Renderer renderer;
  RendererConfig cfg{};
  cfg.width = 256;
  cfg.height = 256;
  cfg.api = GpuBackend::Noop;
  cfg.headless = true;
  cfg.callback = &mock_cb;
  ASSERT_TRUE(renderer.initialize(cfg));

  ShaderCache cache;
  ASSERT_TRUE(cache.initialize());
  Texture src;
  ASSERT_TRUE(src.create2D(64, 64));

  CasSharpen n0, n1, dead_node, sink;
  ASSERT_TRUE(n0.prepare(cache, 64, 64, 0.4f));
  ASSERT_TRUE(n1.prepare(cache, 64, 64, 0.5f));
  ASSERT_TRUE(dead_node.prepare(cache, 64, 64, 0.6f));
  ASSERT_TRUE(sink.prepare(cache, 64, 64, 0.7f));

  RenderGraph<8> graph;
  int8_t i0 = -1;
  int8_t i1 = -1;
  int8_t i_dead = -1;
  int8_t i_sink = -1;
  bgfx::TextureHandle out = BGFX_INVALID_HANDLE;
  bgfx::ViewId view = 0;

  // TypeState fluent builder: addNode -> compile -> execute.
  auto executed = RenderGraphBuilder<8>(graph)
                      .setRetained(true)
                      .setCullingEnabled(true)
                      .addNode(n0, RenderGraph<8>::kSourceInput, RenderGraph<8>::kSourceInput, nullptr, &i0)
                      .addNode(n1, i0, RenderGraph<8>::kSourceInput, nullptr, &i1)
                      .addNode(dead_node, i0, RenderGraph<8>::kSourceInput, nullptr, &i_dead)
                      .addNode(sink, i1, RenderGraph<8>::kSourceInput, nullptr, &i_sink)
                      .setOutputNode(i_sink)
                      .compile()
                      .execute(view, src.handle(), out, 1.0f / 60.0f, 1u);
  (void)executed;
  EXPECT_TRUE(bgfx::isValid(out));
  EXPECT_TRUE(graph.isNodeLive(static_cast<std::size_t>(i0)));
  EXPECT_TRUE(graph.isNodeLive(static_cast<std::size_t>(i1)));
  EXPECT_FALSE(graph.isNodeLive(static_cast<std::size_t>(i_dead)));
  EXPECT_TRUE(graph.isNodeLive(static_cast<std::size_t>(i_sink)));
  EXPECT_EQ(graph.liveCount(), 3u);
  // Disjoint sequential lifetimes: n0 ends at i1, sink starts at i_sink > i1 -> alias reuse.
  EXPECT_EQ(graph.nodeAliasGroup(static_cast<std::size_t>(i0)), graph.nodeAliasGroup(static_cast<std::size_t>(i_sink)));
  EXPECT_EQ(view, 3u);
  EXPECT_FALSE(graph.wasLastExecuteCached());
  renderer.frame();

  // Same handle + same source_version -> cached (0 views).
  bgfx::ViewId clean_view = 0;
  const auto cached_out = graph.execute(clean_view, src.handle(), 1.0f / 60.0f, 1u);
  EXPECT_EQ(cached_out.idx, out.idx);
  EXPECT_TRUE(graph.wasLastExecuteCached());
  EXPECT_EQ(clean_view, 0u);
  renderer.frame();

  // Same handle + bumped source_version -> invalidated (3 live views re-run).
  bgfx::ViewId dirty_view = 0;
  const auto rerun_out = graph.execute(dirty_view, src.handle(), 1.0f / 60.0f, 2u);
  EXPECT_TRUE(bgfx::isValid(rerun_out));
  EXPECT_FALSE(graph.wasLastExecuteCached());
  EXPECT_EQ(dirty_view, 3u);
  renderer.frame();

  dead_node.shutdown();
  sink.shutdown();
  n1.shutdown();
  n0.shutdown();
  src.destroy();
  cache.shutdown();
  renderer.shutdown();
  EXPECT_EQ(mock_cb.fatal_count.load(), 0u);
}

TEST(RenderGraphAndBackdropTest, RenderGraphOutputSwitchMatchesLiveSinkG01) {
  ::testing::NiceMock<reflet::test::MockBgfxCallback> mock_cb;
  EXPECT_CALL(mock_cb, onFatal(::testing::_, ::testing::_, ::testing::_, ::testing::_)).Times(0);

  Renderer renderer;
  RendererConfig cfg{};
  cfg.width = 256;
  cfg.height = 256;
  cfg.api = GpuBackend::Noop;
  cfg.headless = true;
  cfg.callback = &mock_cb;
  ASSERT_TRUE(renderer.initialize(cfg));

  ShaderCache cache;
  ASSERT_TRUE(cache.initialize());
  Texture src;
  ASSERT_TRUE(src.create2D(64, 64));

  CasSharpen node_a, node_b;
  ASSERT_TRUE(node_a.prepare(cache, 64, 64, 0.25f));
  ASSERT_TRUE(node_b.prepare(cache, 64, 64, 0.75f));

  RenderGraph<4> graph;
  int8_t idx_a = -1;
  int8_t idx_b = -1;
  bgfx::TextureHandle out_b = BGFX_INVALID_HANDLE;
  bgfx::ViewId view = 0;

  static_cast<void>(RenderGraphBuilder<4>(graph)
                        .setRetained(true)
                        .setCullingEnabled(true)
                        .addNode(node_a, RenderGraph<4>::kSourceInput, RenderGraph<4>::kSourceInput, nullptr, &idx_a)
                        .addNode(node_b, idx_a, RenderGraph<4>::kSourceInput, nullptr, &idx_b)
                        .setOutputNode(idx_b)
                        .compile()
                        .execute(view, src.handle(), out_b, 1.0f / 60.0f, 1u));
  ASSERT_TRUE(bgfx::isValid(out_b));
  EXPECT_EQ(out_b.idx, node_b.outputTexture().idx);
  EXPECT_EQ(view, 2u);
  renderer.frame();

  // Switch output from B to A without changing source_version: must return A's texture with 0 views.
  graph.setOutputNode(idx_a);
  bgfx::ViewId switch_view = 0;
  const auto out_a = graph.execute(switch_view, src.handle(), 1.0f / 60.0f, 1u);
  EXPECT_EQ(out_a.idx, node_a.outputTexture().idx);
  EXPECT_NE(out_a.idx, node_b.outputTexture().idx);
  EXPECT_EQ(switch_view, 0u);
  renderer.frame();

  // Return to B after invalidating and re-running A: B must re-evaluate (1 view for B).
  graph.invalidateNode(static_cast<std::size_t>(idx_a));
  switch_view = 0;
  EXPECT_EQ(graph.execute(switch_view, src.handle(), 1.0f / 60.0f, 1u).idx, node_a.outputTexture().idx);
  EXPECT_EQ(switch_view, 1u);
  renderer.frame();

  graph.setOutputNode(idx_b);
  switch_view = 0;
  const auto out_b_after = graph.execute(switch_view, src.handle(), 1.0f / 60.0f, 1u);
  EXPECT_EQ(out_b_after.idx, node_b.outputTexture().idx);
  EXPECT_EQ(switch_view, 1u);
  renderer.frame();

  node_b.shutdown();
  node_a.shutdown();
  src.destroy();
  cache.shutdown();
  renderer.shutdown();
  EXPECT_EQ(mock_cb.fatal_count.load(), 0u);
}

TEST(RenderGraphAndBackdropTest, PostEffectViewDuckTypedAndHalfResBackdrop) {
  struct DuckEffect {
    int apply_calls{0};
    int target_calls{0};
    uint8_t effectPassCount() const noexcept {
      return 1u;
    }
    float padding() const noexcept {
      return 4.0f;
    }
    bgfx::TextureHandle applyEffect(bgfx::ViewId& next_view,
                                    bgfx::TextureHandle input_tex,
                                    uint16_t,
                                    uint16_t,
                                    const ShaderCache&) noexcept {
      ++apply_calls;
      next_view = static_cast<bgfx::ViewId>(next_view + 1u);
      return input_tex;
    }
    bool applyToTarget(bgfx::ViewId,
                       bgfx::TextureHandle,
                       uint16_t,
                       uint16_t,
                       uint16_t,
                       uint16_t,
                       bgfx::FrameBufferHandle,
                       const Bounds*,
                       const PostEffectParams&,
                       const ShaderCache&) noexcept {
      ++target_calls;
      return true;
    }
  };
  static_assert(PostEffectLike<DuckEffect>);
  static_assert(ScaledPostEffectLike<DuckEffect>);
  static_assert(TexturePostEffectLike<DuckEffect>);
  static_assert(PaddedPostEffectLike<DuckEffect>);

  ::testing::NiceMock<reflet::test::MockBgfxCallback> mock_cb;
  EXPECT_CALL(mock_cb, onFatal(::testing::_, ::testing::_, ::testing::_, ::testing::_)).Times(0);

  Renderer renderer;
  RendererConfig cfg{};
  cfg.width = 256;
  cfg.height = 256;
  cfg.api = GpuBackend::Noop;
  cfg.headless = true;
  cfg.callback = &mock_cb;
  ASSERT_TRUE(renderer.initialize(cfg));

  ShaderCache cache;
  ASSERT_TRUE(cache.initialize());
  Texture src;
  ASSERT_TRUE(src.create2D(128, 128));

  DuckEffect duck;
  PostEffectView view = PostEffectView::from(duck);
  EXPECT_TRUE(view.isValid());
  EXPECT_EQ(view.effectPassCount(), 1u);
  EXPECT_FLOAT_EQ(view.padding(), 4.0f);
  EXPECT_TRUE(view.applyToTarget(0, src.handle(), 128, 128, 64, 64, BGFX_INVALID_HANDLE, nullptr,
                                 PostEffectParams{4.0f}, cache));
  EXPECT_EQ(duck.target_calls, 1);

  BackdropCapture backdrop;
  ASSERT_TRUE(backdrop.ensure(128, 128, BackdropMode::BorrowedTexture));
  ASSERT_TRUE(backdrop.setSourceTexture(src.handle()));
  ASSERT_TRUE(backdrop.prepareEffect(0.5f));
  backdrop.setBackdropEffect(view, &cache);
  backdrop.setContentVersion(1u);
  ASSERT_TRUE(backdrop.processEffect(0));
  EXPECT_EQ(duck.apply_calls, 1);
  // Same content version -> cached (0 extra calls).
  ASSERT_TRUE(backdrop.processEffect(0));
  EXPECT_TRUE(backdrop.wasLastEffectCached());
  EXPECT_EQ(duck.apply_calls, 1);

  // Verify Philox / fallback dither seed stays in [0, 1) and is deterministic.
  const float s0 = Blur::nextDitherSeed(42u);
  const float s1 = Blur::nextDitherSeed(42u);
  EXPECT_FLOAT_EQ(s0, s1);
  EXPECT_GE(s0, 0.0f);
  EXPECT_LT(s0, 1.0f);
  EXPECT_EQ(Blur::constantPassCount<2u>(), 2u);

  backdrop.shutdown();
  src.destroy();
  cache.shutdown();
  renderer.shutdown();
  EXPECT_EQ(mock_cb.fatal_count.load(), 0u);
}
