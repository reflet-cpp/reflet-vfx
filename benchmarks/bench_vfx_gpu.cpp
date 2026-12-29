#include <reflet_tests/benchmark/bench_registry.h>
#include <reflet_tests/benchmark/internal/bench_metrics.h>

#include <reflet_graphics/color/color.h>
#include <reflet_graphics/rendering/batching/shape_batcher.h>
#include <reflet_graphics/rendering/graph/downsample.h>
#include <reflet_graphics/rendering/resources/render_target.h>
#include <reflet_graphics/rendering/resources/shader.h>
#include <reflet_graphics/rendering/resources/uniform.h>
#include <reflet_graphics/vector/shapes.h>
#include <reflet_kits/vfx/blur/blur.h>
#include <reflet_kits/vfx/vfx_kit.h>

#include <bgfx/bgfx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace reflet::bench {

  namespace {

    void printVfxAbPairSummary(const char* pair_name,
                               const char* label_a,
                               const std::vector<CompositionSummaryRow>& runs_a,
                               const char* label_b,
                               const std::vector<CompositionSummaryRow>& runs_b) noexcept {
      if (runs_a.empty() || runs_b.empty()) {
        return;
      }
      auto summarize = [](const std::vector<CompositionSummaryRow>& runs, double& out_med, double& out_p95,
                          double& out_p99, double& out_min, double& out_max, uint64_t& out_samples) {
        std::vector<double> vals;
        vals.reserve(runs.size());
        out_p95 = 0.0;
        out_p99 = 0.0;
        out_samples = 0u;
        for (const CompositionSummaryRow& r : runs) {
          vals.push_back(r.gpu_p50_us);
          out_p95 += r.gpu_p95_us;
          out_p99 += r.gpu_p99_us;
          out_samples += r.gpu_matched;
        }
        const double inv = 1.0 / static_cast<double>(runs.size());
        out_p95 *= inv;
        out_p99 *= inv;
        out_med = percentile(vals, 0.50);
        auto [mn, mx] = std::minmax_element(vals.begin(), vals.end());
        out_min = *mn;
        out_max = *mx;
      };
      double a_med = 0.0, a_p95 = 0.0, a_p99 = 0.0, a_min = 0.0, a_max = 0.0;
      double b_med = 0.0, b_p95 = 0.0, b_p99 = 0.0, b_min = 0.0, b_max = 0.0;
      uint64_t a_samples = 0u, b_samples = 0u;
      summarize(runs_a, a_med, a_p95, a_p99, a_min, a_max, a_samples);
      summarize(runs_b, b_med, b_p95, b_p99, b_min, b_max, b_samples);
      const double delta_us = b_med - a_med;
      const bool non_overlapping = (b_max < a_min) || (a_max < b_min);
      const double pct = (a_med > 0.001) ? (std::abs(delta_us) / a_med) : 0.0;
      const bool significant = (a_samples >= 10u && b_samples >= 10u) && (non_overlapping || pct >= 0.02);
      std::printf(
          "[ab] %-24s | %s med=%.2f p95=%.2f p99=%.2f [%.2f..%.2f] n=%llu | "
          "%s med=%.2f p95=%.2f p99=%.2f [%.2f..%.2f] n=%llu | delta=%+.2f us | %s\n",
          pair_name, label_a, a_med, a_p95, a_p99, a_min, a_max, static_cast<unsigned long long>(a_samples), label_b,
          b_med, b_p95, b_p99, b_min, b_max, static_cast<unsigned long long>(b_samples), delta_us,
          significant ? "SIGNIFICANT" : "INCONCLUSIVE");
    }

    CompositionSummaryRow runDisjoint4AbSingle(const char* name,
                                               bool instanced,
                                               const BenchOptions& options,
                                               int width,
                                               int height,
                                               const char* backend_name,
                                               ShaderCache& shaders,
                                               Delegate<void()> poll_fn,
                                               Delegate<bool()> running_fn) noexcept {
      RenderTarget src_rt;
      RenderTarget dst_rt;
      CompositionSummaryRow row{};
      row.scene = name;
      row.backend = backend_name;
      row.width = width;
      row.height = height;
      if (!src_rt.ensureValid(static_cast<uint16_t>(width), static_cast<uint16_t>(height)) ||
          !dst_rt.ensureValid(static_cast<uint16_t>(width), static_cast<uint16_t>(height))) {
        return row;
      }
      Blur blur;
      BlurOptions opts{};
      opts.type = BlurType::DualKawase;
      opts.radius = 12.0f;
      opts.progressive.uniform_mode = true;
      opts.progressive.enabled = true;
      opts.progressive.vibrancy = 1.0f;
      opts.progressive.brightness = 1.0f;
      opts.progressive.dither = 0.0f;
      if (!blur.prepare(static_cast<uint16_t>(width), static_cast<uint16_t>(height), shaders, opts, false)) {
        return row;
      }
      const std::array<BlurCompositeInstance, 4> insts{{
          {Bounds(40.0f, 40.0f, 220.0f, 160.0f), CornerRadii(12.0f), 1.0f, 1.0f, 0.0f, 1.0f},
          {Bounds(320.0f, 40.0f, 220.0f, 160.0f), CornerRadii(12.0f), 1.0f, 1.0f, 0.0f, 1.0f},
          {Bounds(40.0f, 260.0f, 220.0f, 160.0f), CornerRadii(12.0f), 1.0f, 1.0f, 0.0f, 1.0f},
          {Bounds(320.0f, 260.0f, 220.0f, 160.0f), CornerRadii(12.0f), 1.0f, 1.0f, 0.0f, 1.0f},
      }};
      const int count = std::max(1, options.frames);
      const int warmup = std::max(0, options.warmup);
      std::vector<double> gpu_us;
      std::vector<double> rec_us;
      gpu_us.reserve(static_cast<std::size_t>(count));
      rec_us.reserve(static_cast<std::size_t>(count));
      DeferredGpuTimer gpu_timer{};
      gpu_timer.reset();
      for (int i = -warmup; i < count && running_fn(); ++i) {
        poll_fn();
        const auto t0 = Clock::now();
        bgfx::setViewFrameBuffer(0, dst_rt.handle());
        bgfx::setViewRect(0, 0, 0, static_cast<uint16_t>(width), static_cast<uint16_t>(height));
        bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x000000ffu, 1.0f, 0);
        bgfx::touch(0);
        if (instanced) {
          static_cast<void>(blur.renderUniformNoSharpBatch(1u, dst_rt.handle(), static_cast<uint16_t>(width),
                                                           static_cast<uint16_t>(height), src_rt.texture(),
                                                           insts.data(), insts.size(), nullptr));
        } else {
          for (std::size_t k = 0u; k < insts.size(); ++k) {
            static_cast<void>(blur.renderUniformNoSharpBatch(
                static_cast<bgfx::ViewId>(1u + k), dst_rt.handle(), static_cast<uint16_t>(width),
                static_cast<uint16_t>(height), src_rt.texture(), &insts[k], 1u, nullptr));
          }
        }
        const auto t1 = Clock::now();
        const uint32_t sub = bgfx::frame();
        gpu_timer.onFrameSubmitted(sub, i >= 0);
        gpu_timer.pollStats(bgfx::getStats(), gpu_us);
        if (i >= 0) {
          rec_us.push_back(toUs(t1 - t0));
        }
      }
      for (int d = 0; d < 4; ++d) {
        (void)bgfx::frame();
        gpu_timer.pollStats(bgfx::getStats(), gpu_us);
      }
      blur.shutdown();
      row.record_p50_us = percentile(rec_us, 0.50);
      row.record_p95_us = percentile(rec_us, 0.95);
      row.gpu_p50_us = percentile(gpu_us, 0.50);
      row.gpu_p95_us = percentile(gpu_us, 0.95);
      row.gpu_p99_us = percentile(gpu_us, 0.99);
      row.gpu_matched = gpu_timer.matched();
      row.gpu_dropped = gpu_timer.dropped();
      row.gpu_duplicates = gpu_timer.duplicates();
      return row;
    }

    void runVfxNoSharpAb(int width,
                         int height,
                         ShaderCache& shaders,
                         const BenchOptions& options,
                         const char* backend_name,
                         Delegate<void()> poll_fn,
                         Delegate<bool()> running_fn,
                         std::vector<CompositionSummaryRow>& out_rows) noexcept {
      const int pairs = options.ab_pairs > 0 ? options.ab_pairs : 5;
      std::vector<CompositionSummaryRow> p3_a, p3_b;
      p3_a.reserve(static_cast<std::size_t>(pairs));
      p3_b.reserve(static_cast<std::size_t>(pairs));
      for (int p = 0; p < pairs && running_fn(); ++p) {
        const bool flip = (p & 1) != 0;
        if (!flip) {
          p3_a.push_back(runDisjoint4AbSingle("disjoint4_seq", false, options, width, height, backend_name, shaders,
                                              poll_fn, running_fn));
          p3_b.push_back(runDisjoint4AbSingle("disjoint4_instanced", true, options, width, height, backend_name,
                                              shaders, poll_fn, running_fn));
        } else {
          p3_b.push_back(runDisjoint4AbSingle("disjoint4_instanced", true, options, width, height, backend_name,
                                              shaders, poll_fn, running_fn));
          p3_a.push_back(runDisjoint4AbSingle("disjoint4_seq", false, options, width, height, backend_name, shaders,
                                              poll_fn, running_fn));
        }
      }
      printVfxAbPairSummary("disjoint4_seq_vs_inst", "seq", p3_a, "inst", p3_b);
      for (const auto& r : p3_a)
        out_rows.push_back(r);
      for (const auto& r : p3_b)
        out_rows.push_back(r);
    }

    std::vector<SdfInstance> makeBlurPatternShapes(uint32_t count, uint16_t width, uint16_t height) {
      std::vector<SdfInstance> out(count);
      const float virtual_w = static_cast<float>(width) * 2.0f;
      const float virtual_h = static_cast<float>(height) * 2.0f;
      const uint32_t cols = std::max(1u, static_cast<uint32_t>(std::sqrt(static_cast<double>(count) * 1.6)));
      const float cell_w = virtual_w / static_cast<float>(cols);
      const uint32_t rows = (count + cols - 1u) / cols;
      const float cell_h = virtual_h / static_cast<float>(std::max(1u, rows));

      constexpr uint32_t kColors[] = {
          Color(10, 132, 255, 220).value, Color(255, 159, 10, 220).value, Color(90, 200, 250, 220).value,
          Color(48, 209, 88, 220).value,  Color(255, 55, 95, 220).value,
      };
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t c = i % cols;
        const uint32_t r = i / cols;
        SdfInstance inst{};
        inst.rect[0] = static_cast<float>(c) * cell_w;
        inst.rect[1] = static_cast<float>(r) * cell_h;
        inst.rect[2] = std::max(2.0f, cell_w - 2.0f);
        inst.rect[3] = std::max(2.0f, cell_h - 2.0f);
        inst.radii[0] = inst.radii[1] = inst.radii[2] = inst.radii[3] = 3.0f;
        inst.fill_color = kColors[i % 5u];
        out[i] = inst;
      }
      return out;
    }

    template <typename FrameFn>
    void measureBlurScenario(
        const char* name,
        const BenchOptions& options,
        Delegate<void()> poll_fn,
        Delegate<bool()> running_fn,
        void (*record_row)(void* user, const char* name, double gpu_ms, double cpu_ms, double dispatches),
        void* user,
        FrameFn&& frame_fn) noexcept {
      if (record_row == nullptr) {
        return;
      }
      Measurements m;
      m.reserve(options.frames);
      uint32_t last_gpu_frame = 0;
      bool have_gpu_frame = false;
      const int total_frames = std::max(0, options.warmup) + std::max(1, options.frames);

      for (int frame = 0; frame < total_frames && running_fn(); ++frame) {
        poll_fn();
        if (!running_fn()) {
          break;
        }

        const auto t0 = Clock::now();
        static_cast<void>(frame_fn(frame));
        const auto t1 = Clock::now();
        bgfx::frame();
        const auto t2 = Clock::now();

        if (frame >= options.warmup) {
          m.recordCpuTimings(t0, t1, t2);
          if (const bgfx::Stats* stats = bgfx::getStats(); stats != nullptr) {
            m.compute_dispatches.push_back(static_cast<double>(stats->numCompute));
            if (stats->gpuTimerFreq > 0 && stats->gpuTimeEnd > stats->gpuTimeBegin &&
                (!have_gpu_frame || stats->gpuFrameNum != last_gpu_frame)) {
              const double ticks = static_cast<double>(stats->gpuTimeEnd - stats->gpuTimeBegin);
              m.gpu_us.push_back(ticks * 1'000'000.0 / static_cast<double>(stats->gpuTimerFreq));
              last_gpu_frame = stats->gpuFrameNum;
              have_gpu_frame = true;
            }
          }
        }
      }

      const double gpu_ms = average(m.gpu_us) / 1000.0;
      const double cpu_ms = average(m.build_us) / 1000.0;
      const double dispatches = average(m.compute_dispatches);
      record_row(user, name, gpu_ms, cpu_ms, dispatches);
    }

    void runVfxComputeBlur(
        int width,
        int height,
        ShaderCache& shaders,
        const BenchOptions& options,
        Delegate<void()> poll_fn,
        Delegate<bool()> running_fn,
        void (*record_row)(void* user, const char* name, double gpu_ms, double cpu_ms, double dispatches),
        void* user) noexcept {
      const auto w16 = static_cast<uint16_t>(width);
      const auto h16 = static_cast<uint16_t>(height);
      constexpr uint16_t kBlurW = 1920u;
      constexpr uint16_t kBlurH = 1080u;
      RenderTarget source_rt;
      if (!source_rt.ensure(kBlurW, kBlurH, bgfx::TextureFormat::RGBA8,
                            BGFX_TEXTURE_RT | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP)) {
        return;
      }

      ShapeBatcher shape_batcher;
      shape_batcher.initialize();
      Uniform u_screen_size;
      u_screen_size.create("u_screen_size", bgfx::UniformType::Vec4);
      const bgfx::ProgramHandle sdf_prog = shaders.getProgram(ProgramId::kSdfShapes);

      // Populate source texture once with SDF shapes.
      const auto pattern = makeBlurPatternShapes(256u, kBlurW, kBlurH);
      const float blur_screen[4] = {static_cast<float>(kBlurW), static_cast<float>(kBlurH),
                                    1.0f / static_cast<float>(kBlurW), 1.0f / static_cast<float>(kBlurH)};
      bgfx::setViewRect(0, 0, 0, kBlurW, kBlurH);
      bgfx::setViewFrameBuffer(0, source_rt.handle());
      bgfx::setViewClear(0, BGFX_CLEAR_COLOR, 0x161b26ff);
      shape_batcher.reset();
      for (const SdfInstance& inst : pattern) {
        shape_batcher.addInstance(inst);
      }
      u_screen_size.set(blur_screen);
      shape_batcher.submit(0, sdf_prog);
      bgfx::frame();

      Blur blur;
      struct BlurCase {
        const char* label;
        BlurType type;
        bool use_compute;
      };
      constexpr BlurCase kBlurCases[] = {
          {"Kawase 1080p / Fragment", BlurType::DualKawase, false},
          {"Kawase 1080p / Compute", BlurType::DualKawase, true},
          {"Gaussian 1080p / Fragment", BlurType::Gaussian, false},
          {"Gaussian 1080p / Compute LDS", BlurType::Gaussian, true},
          {"Box 1080p / Fragment", BlurType::Box, false},
          {"Box 1080p / Compute LDS", BlurType::Box, true},
      };

      for (const BlurCase& bc : kBlurCases) {
        BlurOptions bopt{};
        bopt.type = bc.type;
        bopt.radius = 12.0f;
        bopt.use_compute = bc.use_compute;
        if (blur.prepare(kBlurW, kBlurH, shaders, bopt, true) && (!bc.use_compute || blur.isComputeActive())) {
          const uint8_t passes = blur.passCount(true);
          const auto blit_view = static_cast<bgfx::ViewId>(passes + 1u);
          measureBlurScenario(bc.label, options, poll_fn, running_fn, record_row, user, [&](int /*frame*/) noexcept {
            const bgfx::TextureHandle out = blur.processToTexture(1, source_rt.texture());
            if (bgfx::isValid(out)) {
              blur.blit(blit_view, out, w16, h16, BGFX_INVALID_HANDLE);
            }
            return blur.isComputeActive();
          });
        } else if (record_row != nullptr) {
          record_row(user, bc.label, 0.0, 0.0, 0.0);
        }
      }
      blur.shutdown();

      Downsampler downsample;
      Blur ds_blitter;
      const bool ds_blitter_ok = ds_blitter.prepare(w16, h16, shaders, BlurOptions{}, false);
      for (bool use_compute : {false, true}) {
        const char* label = use_compute ? "Downsample 2x 1080p / Compute" : "Downsample 2x 1080p / Fragment";
        downsample.setUseCompute(use_compute);
        if (downsample.prepare(shaders, kBlurW, kBlurH, 2) && (!use_compute || downsample.isComputeActive())) {
          measureBlurScenario(label, options, poll_fn, running_fn, record_row, user, [&](int /*frame*/) noexcept {
            const bgfx::TextureHandle out = downsample.process(1, source_rt.texture());
            if (ds_blitter_ok && bgfx::isValid(out)) {
              ds_blitter.blit(4, out, w16, h16, BGFX_INVALID_HANDLE);
            }
            return downsample.isComputeActive();
          });
        } else if (record_row != nullptr) {
          record_row(user, label, 0.0, 0.0, 0.0);
        }
      }
      ds_blitter.shutdown();
      downsample.shutdown();
      u_screen_size.destroy();
      shape_batcher.shutdown();
      source_rt.destroy();
      bgfx::setViewFrameBuffer(0, BGFX_INVALID_HANDLE);
      bgfx::setViewClear(0, BGFX_CLEAR_NONE);
    }

    struct GpuVfxHookRegistrar {
      GpuVfxHookRegistrar() noexcept {
        registerGpuVfxHooks(GpuVfxHooks{
            .register_vfx = &kit::vfx::registerVfxKit,
            .unregister_vfx = &kit::vfx::unregisterVfxKit,
            .run_nosharp_ab = &runVfxNoSharpAb,
            .run_compute_blur = &runVfxComputeBlur,
        });
      }
    };

    const GpuVfxHookRegistrar kGpuVfxHookRegistrar{};

  }  // namespace

}  // namespace reflet::bench
