#pragma once

#include <gtest/gtest.h>

#include <limits>
#include <utility>

#include <reflet_graphics/canvas/canvas.h>
#include <reflet_graphics/compositing/backdrop.h>
#include <reflet_graphics/compositing/compact_roi.h>
#include <reflet_graphics/compositing/compositor.h>
#include <reflet_graphics/rendering/batching/batch_queue.h>
#include <reflet_graphics/rendering/batching/retained_batch.h>
#include <reflet_graphics/rendering/batching/shape_batcher.h>
#include <reflet_graphics/rendering/graph/downsample.h>
#include <reflet_graphics/rendering/graph/render_node.h>
#include <reflet_graphics/rendering/graph/temporal_pacer.h>
#include <reflet_graphics/rendering/graph/transient_pool.h>
#include <reflet_kits/vfx/bloom/bloom.h>
#include <reflet_kits/vfx/blur/blur.h>
#include <reflet_kits/vfx/materials/glass_material.h>
#include <reflet_kits/vfx/sharpen/cas_sharpen.h>
#include <reflet_kits/vfx/temporal/frame_interpolator.h>
#include <reflet_kits/vfx/temporal/upsampler.h>
#include <reflet_kits/vfx/tone_mapping/auto_exposure.h>
#include <reflet_kits/vfx/tone_mapping/tone_mapper.h>

namespace reflet::test {

  class BackdropFixture : public ::testing::Test {
   protected:
    void SetUp() override {
      bgfx::Init init;
      init.type = bgfx::RendererType::Noop;
      init.resolution.width = 128;
      init.resolution.height = 128;
      init.resolution.reset = BGFX_RESET_NONE;
      bgfx_initialized_ = bgfx::init(init);
    }

    void TearDown() override {
      if (bgfx_initialized_) {
        bgfx::shutdown();
      }
    }

    bool bgfx_initialized_{false};
  };

}  // namespace reflet::test
