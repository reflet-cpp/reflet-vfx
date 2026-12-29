#include <reflet_tests/benchmark/bench_registry.h>

#include <reflet_kits/vfx/blur/blur.h>

#include <bgfx/bgfx.h>

#include <cstddef>
#include <cstdio>
#include <vector>

namespace reflet::bench {

  void runVfxPipelineBenchmarks(PipelineContext& ctx, std::vector<BenchmarkResult>& results) {
    constexpr uint16_t kWidth = 1920;
    constexpr uint16_t kHeight = 1080;

    Blur blur(8.0f);
    if (!blur.initialize(kWidth, kHeight, ctx.shaders)) {
      std::fprintf(stderr, "[warn] Skipping VFX blur benchmark: Blur::initialize(%ux%u) failed.\n",
                   static_cast<unsigned>(kWidth), static_cast<unsigned>(kHeight));
      return;
    }

    const int num_iterations = ctx.num_iterations;
    const int num_warmup = ctx.num_warmup;
    const int total_runs = num_warmup + num_iterations;

    std::printf("[6/7] Running Dual Kawase Blur 4-Pass Pipeline Submission (1080p)...\n");

    BenchmarkResult res{
        .id = "6",
        .name = "Dual Kawase Blur 4-Pass Pipeline (1080p)",
        .memory_footprint_bytes = static_cast<std::size_t>(kWidth * kHeight * 4 * 1.66f),
        .items_per_iteration = 1.0,
        .is_fps = true,
    };
    res.timings_us.reserve(static_cast<std::size_t>(num_iterations));
    resetHeapCounters();

    for (int run = 0; run < total_runs; ++run) {
      const bool is_timed = (run >= num_warmup);
      if (is_timed) {
        startHeapTracking();
      }

      const auto t0 = Clock::now();

      const bgfx::TextureHandle blurred = blur.process(10, ctx.scene_layer.texture(), kWidth, kHeight);
      bgfx::frame();
      (void)blurred;

      const auto t1 = Clock::now();

      if (is_timed) {
        stopHeapTracking();
        res.timings_us.push_back(toUs(t1 - t0));
      }
    }

    res.total_heap_allocations = heapAllocCount();
    res.total_heap_bytes = heapAllocBytes();
    results.push_back(std::move(res));

    blur.shutdown();
  }

}  // namespace reflet::bench

REFLET_REGISTER_PIPELINE_BENCH(kRegVfxBlurBench, "kit.vfx.blur", "vfx", 210, reflet::bench::runVfxPipelineBenchmarks);
