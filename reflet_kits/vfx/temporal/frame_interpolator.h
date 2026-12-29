#pragma once

/// @file frame_interpolator.h
/// @brief Standalone, reusable GPU frame interpolation and optical motion flow generator.
/// @ingroup reflet_graphics_rendering

#include <reflet_base/base/compiler_features.h>
#include <reflet_graphics/rendering/base/device_resource.h>
#include <reflet_graphics/rendering/gpu/pipeline.h>
#include <reflet_graphics/rendering/graph/render_node_base.h>
#include <reflet_graphics/rendering/graph/temporal_pacer.h>
#include <reflet_graphics/rendering/resources/render_target.h>
#include <reflet_kits/vfx/vfx_shader_cache.h>

#include <bgfx/bgfx.h>

#include <array>
#include <cstdint>

namespace reflet {

  class ShaderCache;
  struct Bounds;

  /// @ingroup reflet_graphics_rendering
  /// @brief Interpolation strategy used by `FrameInterpolator`.
  enum class FrameGenMode : uint8_t {
    Blend = 0,          ///< Fast 1-pass temporal cross-fade between key frames.
    MotionCompensated,  ///< 2-pass optical motion flow + confidence-weighted bidirectional warping.
    BlockMatch,         ///< 2-pass 3x3 SAD block-matching motion estimation for larger UI/scroll shifts.
    Extrapolate,        ///< 2-pass low-latency forward motion extrapolation from current frame.
    Adaptive            ///< Confidence-gated hybrid blending optical flow warp and linear cross-fade.
  };

  /// @ingroup reflet_graphics_rendering
  /// @brief Standalone GPU frame generator supporting zero-copy key frames or single-source push.
  /// Steady-state `setKeyFrames()`, `pushKeyFrame()`, and `generate()` perform zero heap allocations.
  class FrameInterpolator : public RenderNode {
   public:
    static constexpr float kDefaultMaxShiftUv = 0.04f;
    static constexpr float kDefaultConfidenceEps = 0.005f;
    static constexpr uint8_t kMaxFlowDownsampleLevels = 6;

    /// @brief Constructs an uninitialized frame generator.
    FrameInterpolator() noexcept = default;
    /// @brief Destroys owned GPU targets.
    ~FrameInterpolator() noexcept override {
      shutdown();
    }

    FrameInterpolator(const FrameInterpolator&) REFLET_DELETE("FrameInterpolator owns GPU render targets");
    FrameInterpolator& operator=(const FrameInterpolator&) REFLET_DELETE("FrameInterpolator owns GPU render targets");

    /// @brief Move-constructs a frame generator, transferring GPU resource ownership.
    FrameInterpolator(FrameInterpolator&& other) noexcept;
    /// @brief Move-assigns a frame generator, releasing previously owned GPU resources.
    FrameInterpolator& operator=(FrameInterpolator&& other) noexcept;

    /// @brief Prepares shared shader pipeline and render targets for `(width, height)`.
    bool prepare(const ShaderCache& cache,
                 uint16_t width,
                 uint16_t height,
                 FrameGenMode mode = FrameGenMode::Blend,
                 bgfx::TextureFormat::Enum format = bgfx::TextureFormat::RGBA8,
                 uint8_t flow_downsample_levels = 2) noexcept;

    /// @brief Binds external previous and current key-frame textures with zero copies.
    void setKeyFrames(bgfx::TextureHandle prev_tex, bgfx::TextureHandle curr_tex) noexcept;

    /// @brief Copies `source` into rotating internal key-frame targets on `copy_view`.
    /// Intended for callers that only have a single changing source texture.
    bool pushKeyFrame(bgfx::ViewId copy_view, bgfx::TextureHandle source) noexcept;

    /// @brief Generates an interpolated frame at `alpha_t` in `[0, 1]`.
    bgfx::TextureHandle generate(bgfx::ViewId first_view,
                                 float alpha_t,
                                 bgfx::FrameBufferHandle target_fb = BGFX_INVALID_HANDLE,
                                 const Bounds* roi = nullptr) noexcept;

    /// @brief Composes `TemporalPacer` with `pushKeyFrame` + `generate`.
    bgfx::TextureHandle generatePaced(bgfx::ViewId first_view,
                                      bgfx::TextureHandle source,
                                      TemporalPacer& pacer,
                                      bgfx::FrameBufferHandle target_fb = BGFX_INVALID_HANDLE,
                                      const Bounds* roi = nullptr) noexcept {
      const TemporalDecision decision = pacer.step();
      if (decision.should_update) {
        if (!pushKeyFrame(first_view, source)) {
          last_views_consumed_ = 0u;
          return BGFX_INVALID_HANDLE;
        }
        const bgfx::TextureHandle out =
            generate(static_cast<bgfx::ViewId>(first_view + 1u), decision.alpha, target_fb, roi);
        if (bgfx::isValid(out)) {
          last_views_consumed_ = static_cast<uint8_t>(last_views_consumed_ + 1u);
        }
        return out;
      }
      return generate(first_view, decision.alpha, target_fb, roi);
    }

    /// @brief Binds an optional `TemporalPacer` for polymorphic `RenderNode::evaluate()`.
    void setPacer(TemporalPacer* pacer) noexcept {
      if (pacer_ == pacer) {
        return;
      }
      pacer_ = pacer;
      markDirty();
    }

    [[nodiscard]] bgfx::TextureHandle evaluate(RenderNodeContext& ctx) noexcept override {
      if (pacer_) {
        const bgfx::TextureHandle out = generatePaced(ctx.next_view, ctx.input, *pacer_, BGFX_INVALID_HANDLE, ctx.roi);
        if (bgfx::isValid(out)) {
          ctx.next_view = static_cast<bgfx::ViewId>(ctx.next_view + last_views_consumed_);
        }
        return out;
      }
      const bgfx::TextureHandle out = generate(ctx.next_view, 0.5f, BGFX_INVALID_HANDLE, ctx.roi);
      if (bgfx::isValid(out)) {
        ctx.next_view = static_cast<bgfx::ViewId>(ctx.next_view + last_views_consumed_);
      }
      return out;
    }
    [[nodiscard]] uint8_t viewCount() const noexcept override {
      return static_cast<uint8_t>(passCount() + (pacer_ ? 1u : 0u));
    }
    [[nodiscard]] uint8_t lastViewsConsumed() const noexcept override {
      return last_views_consumed_;
    }
    [[nodiscard]] NodeExecutionPolicy executionPolicy() const noexcept override {
      return NodeExecutionPolicy::HasHistory;
    }
    [[nodiscard]] const char* nodeName() const noexcept override {
      return "FrameInterpolator";
    }

    /// @brief Returns the number of bgfx views consumed by `generate()` for the current mode.
    [[nodiscard]] uint8_t passCount() const noexcept {
      return mode_ == FrameGenMode::Blend ? 1 : 2;
    }

    /// @brief Returns the internal output texture handle.
    [[nodiscard]] bgfx::TextureHandle outputTexture() const noexcept {
      return output_target_.texture();
    }

    /// @brief Returns the internal motion flow texture handle (valid in `MotionCompensated` mode).
    [[nodiscard]] bgfx::TextureHandle flowTexture() const noexcept {
      return flow_target_.texture();
    }

    /// @brief Returns true if `prepare()` succeeded and targets have not been released.
    [[nodiscard]] bool isPrepared() const noexcept {
      return prepared_ && output_target_.isValid() && DeviceResource::isCurrent(device_generation_);
    }

    /// @brief Returns the active frame generation mode.
    [[nodiscard]] FrameGenMode mode() const noexcept {
      return mode_;
    }

    /// @brief Releases all owned GPU targets.
    void shutdown() noexcept;

    /// @brief Releases owned render targets without detaching device state.
    void releaseTargets() noexcept;

   private:
    RenderTarget output_target_{};
    RenderTarget flow_target_{};
    std::array<RenderTarget, 2> key_targets_{};
    gpu::RenderPipeline<kit::vfx::shaders::FrameInterpParams, kit::vfx::shaders::FrameInterpSampler> interp_pipeline_{};
    gpu::RenderPipeline<kit::vfx::shaders::MotionFlowParams, kit::vfx::shaders::MotionFlowSampler> flow_pipeline_{};
    DeviceResourceGuard device_guard_{};
    kit::vfx::VfxCacheLease cache_lease_{};
    uint64_t device_generation_{0u};
    TemporalPacer* pacer_{nullptr};

    bgfx::TextureHandle prev_tex_ = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle curr_tex_ = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle last_flow_prev_ = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle last_flow_curr_ = BGFX_INVALID_HANDLE;

    uint16_t width_{0};
    uint16_t height_{0};
    bgfx::TextureFormat::Enum format_{bgfx::TextureFormat::RGBA8};
    FrameGenMode mode_{FrameGenMode::Blend};
    FrameGenMode last_flow_mode_{FrameGenMode::Blend};
    uint8_t flow_downsample_levels_{2};
    uint8_t key_write_index_{0};
    uint8_t last_views_consumed_{0};
    bool prepared_{false};
  };

}  // namespace reflet
