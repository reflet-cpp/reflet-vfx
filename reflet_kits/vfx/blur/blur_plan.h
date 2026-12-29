#pragma once

/// @file blur_plan.h
/// @brief Pure, zero-allocation reusable execution plan and bounded LRU cache for `Blur`.
/// @ingroup reflet_graphics_post_effects
///
/// Ownership contract (G08):
/// - `BlurPlan` and `BlurPlanKey` are trivially-copyable POD values containing ONLY
///   logical target slot IDs, dimensions, format/flags, numeric kernel constants,
///   `bgfx::ProgramHandle` values (validated against `device_generation_`), and the
///   worst-case view budget.
/// - They hold ZERO raw pointers to encoders, stacks, target pools, transient vertex/index
///   buffers, view IDs, or per-frame borrowed texture handles.

#include <reflet_graphics/compositing/surface_filter.h>
#include <reflet_graphics/vector/shapes.h>

#include <bgfx/bgfx.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace reflet {

  /// @ingroup reflet_graphics_post_effects
  /// @brief Logical slot identifiers referenced by `BlurPlanStep` (never raw handles or pool slots).
  enum class BlurSlot : uint8_t {
    kSource = 0,
    kReduced,
    kHalf,
    kLevel0,
    kLevel1,
    kLevel2,
    kFarScratch,
    kTargetFb,
    kCount,
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Step kind executed by `Blur::executePlan()`.
  enum class BlurStepKind : uint8_t {
    Down = 0,
    Up,
    Blit,
    ComputeDown,
    ComputeUp,
    SeparableH,
    SeparableV,
    ComputeSeparableH,
    ComputeSeparableV,
    ProgressiveComposite,
    ProgressiveBands,
    FinalUp,
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Structural cache key for `BlurPlanCache`.
  /// Intentionally excludes continuous float parameters (`radius`, `sample_step`),
  /// per-frame `source` handles, `frame_seq`, and `roi` so smooth radius animations
  /// and alternating backgrounds never thrash the plan cache.
  struct BlurPlanKey {
    uint16_t width{0u};
    uint16_t height{0u};
    bgfx::TextureFormat::Enum format{bgfx::TextureFormat::RGBA8};
    uint64_t flags{0u};
    uint8_t type{0u};
    uint8_t quality{0u};
    uint8_t downsample_levels{0u};
    uint8_t active_passes{2u};
    bool fuse_pre_downsample{false};
    bool use_compute{false};
    bool texture_output{false};
    bool has_progressive_pipeline{false};
    bool is_non_uniform_progressive{false};
    bool use_uniform_nosharp{false};
    bool origin_bottom_left{false};

    [[nodiscard]] constexpr bool operator==(const BlurPlanKey&) const noexcept = default;
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Descriptor for one logical intermediate render target required by a `BlurPlan`.
  struct BlurLogicalTarget {
    uint16_t width{0u};
    uint16_t height{0u};
    uint8_t slot{0u};
    bool required{false};
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Single precomputed step in a `BlurPlan` referencing logical slots only.
  struct BlurPlanStep {
    BlurStepKind kind{BlurStepKind::Down};
    uint8_t src_slot{0u};
    uint8_t dst_slot{0u};
    uint8_t aux_slot{0u};
    uint8_t weight_index{0u};
    uint8_t level_index{0u};
    uint16_t width{0u};
    uint16_t height{0u};
    float inv_w{0.0f};
    float inv_h{0.0f};
    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
    bool blend_over{false};
    bool is_last_upsample{false};
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Pure, trivially-copyable reusable blur execution plan (no raw pointers, no borrowed handles).
  struct BlurPlan {
    static constexpr std::size_t kMaxLogicalTargets = 5u;
    static constexpr std::size_t kMaxSteps = 10u;

    BlurPlanKey key{};
    std::array<BlurLogicalTarget, kMaxLogicalTargets> targets{};
    std::array<BlurPlanStep, kMaxSteps> steps{};
    uint8_t target_count{0u};
    uint8_t step_count{0u};
    uint8_t max_view_budget{0u};
    uint8_t filter_passes{0u};
    float pitch{4.0f};
    float downsample_scale{1.0f};
    float max_spacing{1.05f};
    float tier_f{1.0f};
    bool valid{false};
  };

  static_assert(std::is_trivially_copyable_v<BlurPlanKey>);
  static_assert(std::is_trivially_copyable_v<BlurLogicalTarget>);
  static_assert(std::is_trivially_copyable_v<BlurPlanStep>);
  static_assert(std::is_trivially_copyable_v<BlurPlan>);

  /// @ingroup reflet_graphics_post_effects
  /// @brief Ephemeral per-call inputs bound when executing a reusable `BlurPlan`.
  struct BlurFrameParams {
    float radius{0.0f};
    float sample_step{1.0f};
    float crossfade{1.0f};
    uint16_t source_width{0u};
    uint16_t source_height{0u};
    uint64_t frame_seq{0u};
    bgfx::TextureHandle source = BGFX_INVALID_HANDLE;
    bgfx::FrameBufferHandle target_fb = BGFX_INVALID_HANDLE;
    bgfx::ViewId first_view{0};
    uint16_t max_views{UINT16_MAX};
    const Bounds* roi{nullptr};
    const BackdropSpatialSpec* progressive{nullptr};
    bool texture_output{false};
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Zero-allocation memoized sorted stop array avoiding per-frame insertion sorts on warm hits.
  struct BlurSortedStops {
    static constexpr std::size_t kMaxStops = BackdropSpatialSpec::kMaxStops;

    std::array<BackdropGradientStop, kMaxStops> raw_stops{};
    std::array<BackdropGradientStop, kMaxStops> sorted_stops{};
    float edge_falloff{1.0f};
    uint8_t stop_count{0u};
    uint8_t direction{0u};
    bool is_uniform{true};
    bool valid{false};

    [[nodiscard]] bool matches(const BackdropSpatialSpec& cfg, bool uniform) const noexcept {
      if (!valid || is_uniform != uniform) {
        return false;
      }
      if (uniform) {
        return true;
      }
      const std::size_t n = std::min(cfg.stop_count, kMaxStops);
      if (stop_count != static_cast<uint8_t>(n) || direction != static_cast<uint8_t>(cfg.direction) ||
          edge_falloff != cfg.edge_falloff) {
        return false;
      }
      for (std::size_t i = 0u; i < n; ++i) {
        if (raw_stops[i] != cfg.stops[i]) {
          return false;
        }
      }
      return true;
    }

    void compute(const BackdropSpatialSpec& cfg, bool uniform) noexcept {
      is_uniform = uniform;
      direction = static_cast<uint8_t>(cfg.direction);
      edge_falloff = cfg.edge_falloff;
      sorted_stops = {
          BackdropGradientStop{0.0f, 1.0f},
          BackdropGradientStop{1.0f, 1.0f},
          BackdropGradientStop{1.0f, 1.0f},
          BackdropGradientStop{1.0f, 1.0f},
      };
      if (uniform) {
        stop_count = 0u;
        valid = true;
        return;
      }
      const std::size_t n = std::min(cfg.stop_count, kMaxStops);
      stop_count = static_cast<uint8_t>(n);
      for (std::size_t i = 0u; i < n; ++i) {
        raw_stops[i] = cfg.stops[i];
      }
      const float max_r = cfg.maxIntensity();
      if (max_r <= 1e-6f) {
        sorted_stops = {
            BackdropGradientStop{0.0f, 0.0f},
            BackdropGradientStop{1.0f, 0.0f},
            BackdropGradientStop{1.0f, 0.0f},
            BackdropGradientStop{1.0f, 0.0f},
        };
      } else if (n == 1u) {
        const float v = std::clamp(cfg.stops[0].intensity / max_r, 0.0f, 1.0f);
        sorted_stops = {
            BackdropGradientStop{0.0f, v},
            BackdropGradientStop{1.0f, v},
            BackdropGradientStop{1.0f, v},
            BackdropGradientStop{1.0f, v},
        };
      } else if (n > 1u) {
        for (std::size_t i = 0u; i < n; ++i) {
          sorted_stops[i] =
              BackdropGradientStop{cfg.stops[i].position, std::clamp(cfg.stops[i].intensity / max_r, 0.0f, 1.0f)};
        }
        // Stable insertion sort on at most 4 elements.
        for (std::size_t i = 1u; i < n; ++i) {
          const BackdropGradientStop key = sorted_stops[i];
          std::size_t j = i;
          while (j > 0u && sorted_stops[j - 1u].position > key.position) {
            sorted_stops[j] = sorted_stops[j - 1u];
            --j;
          }
          sorted_stops[j] = key;
        }
        for (std::size_t i = n; i < kMaxStops; ++i) {
          sorted_stops[i] = sorted_stops[n - 1u];
        }
      }
      valid = true;
    }
  };

  /// @ingroup reflet_graphics_post_effects
  /// @brief Heuristic deciding whether two panel ROIs should share a single blurred pyramid (D01-D03).
  /// Returns true when the expanded union area does not exceed the sum of expanded individual areas
  /// plus the amortized view-submission overhead area.
  [[nodiscard]] constexpr bool shouldSharePyramidRoi(const Bounds& a,
                                                     const Bounds& b,
                                                     float halo_px,
                                                     float view_overhead_px2 = 262144.0f) noexcept {
    const auto is_finite_coord = [](float v) noexcept { return (v == v) && (v > -1e30f) && (v < 1e30f); };
    const auto is_finite_pos = [](float v) noexcept { return (v == v) && (v > 0.0f) && (v < 1e30f); };
    if (!is_finite_coord(a.x) || !is_finite_coord(a.y) || !is_finite_pos(a.width) || !is_finite_pos(a.height) ||
        !is_finite_coord(b.x) || !is_finite_coord(b.y) || !is_finite_pos(b.width) || !is_finite_pos(b.height)) {
      return false;
    }
    const float pad = (halo_px == halo_px && halo_px > 0.0f) ? halo_px : 0.0f;
    const float overhead =
        (view_overhead_px2 == view_overhead_px2 && view_overhead_px2 > 0.0f) ? view_overhead_px2 : 0.0f;
    const Bounds ea = a.expanded(pad, pad);
    const Bounds eb = b.expanded(pad, pad);
    const Bounds uni = ea.unionWith(eb);
    const float area_a = ea.width * ea.height;
    const float area_b = eb.width * eb.height;
    const float area_u = uni.width * uni.height;
    return area_u <= (area_a + area_b + overhead);
  }

  /// @ingroup reflet_graphics_post_effects
  /// @brief Bounded zero-allocation LRU cache of `BlurPlan` entries keyed strictly by `BlurPlanKey`.
  template <std::size_t Capacity = 8u>
  class BlurPlanCache {
   public:
    static constexpr std::size_t kCapacity = Capacity;

    [[nodiscard]] const BlurPlan* find(const BlurPlanKey& key) noexcept {
      for (auto& entry : entries_) {
        if (entry.occupied && entry.plan.valid && entry.plan.key == key) {
          entry.last_use = ++clock_;
          ++hit_count_;
          return &entry.plan;
        }
      }
      return nullptr;
    }

    [[nodiscard]] BlurPlan& insert(const BlurPlanKey& key) noexcept {
      std::size_t target_idx = 0u;
      uint64_t oldest = UINT64_MAX;
      for (std::size_t i = 0u; i < Capacity; ++i) {
        if (!entries_[i].occupied) {
          target_idx = i;
          break;
        }
        if (entries_[i].last_use < oldest) {
          oldest = entries_[i].last_use;
          target_idx = i;
        }
      }
      Entry& e = entries_[target_idx];
      e.plan = BlurPlan{};
      e.plan.key = key;
      e.last_use = ++clock_;
      e.occupied = true;
      ++compile_count_;
      return e.plan;
    }

    void clear() noexcept {
      for (auto& entry : entries_) {
        entry.occupied = false;
        entry.last_use = 0u;
        entry.plan = BlurPlan{};
      }
      clock_ = 0u;
    }

    void resetStats() noexcept {
      compile_count_ = 0u;
      hit_count_ = 0u;
    }

    [[nodiscard]] uint64_t compileCount() const noexcept {
      return compile_count_;
    }

    [[nodiscard]] uint64_t hitCount() const noexcept {
      return hit_count_;
    }

   private:
    struct Entry {
      BlurPlan plan{};
      uint64_t last_use{0u};
      bool occupied{false};
    };

    std::array<Entry, Capacity> entries_{};
    uint64_t clock_{0u};
    uint64_t compile_count_{0u};
    uint64_t hit_count_{0u};
  };

}  // namespace reflet
