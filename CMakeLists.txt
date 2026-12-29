if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  cmake_minimum_required(VERSION 3.22)
  project(RefletKitVfx LANGUAGES CXX)
  include(GNUInstallDirs)
  find_package(Reflet CONFIG REQUIRED)
endif()

if(DEFINED REFLET_ENABLE_BLIT AND NOT REFLET_ENABLE_BLIT)
  message(FATAL_ERROR "RefletKitVfx requires REFLET_ENABLE_BLIT=ON.")
endif()
if(DEFINED REFLET_ENABLE_ENGINE_EVENTS AND NOT REFLET_ENABLE_ENGINE_EVENTS)
  message(FATAL_ERROR "RefletKitVfx requires REFLET_ENABLE_ENGINE_EVENTS=ON.")
endif()

if(NOT DEFINED REFLET_BLUR_QUALITY)
  set(REFLET_BLUR_QUALITY "AUTO" CACHE STRING "Default blur shader quality tier: AUTO, FAST, BALANCED, or QUALITY")
endif()
if(NOT DEFINED REFLET_BLUR_HALF_PRECISION)
  set(REFLET_BLUR_HALF_PRECISION "AUTO" CACHE STRING "Enable 16-bit half-precision blur math: AUTO, ON, or OFF")
endif()
if(NOT DEFINED REFLET_BLUR_UPDATE_INTERVAL)
  set(REFLET_BLUR_UPDATE_INTERVAL 1 CACHE STRING "Default temporal amortization interval in frames for Blur")
endif()
if(NOT DEFINED REFLET_BLUR_FIXED_TYPE)
  set(REFLET_BLUR_FIXED_TYPE "NONE" CACHE STRING "Optional fixed BlurType to prune unused shader/fields: NONE, DualKawase, Frosted, Gaussian, or Box")
  set_property(CACHE REFLET_BLUR_FIXED_TYPE PROPERTY STRINGS NONE DualKawase Frosted Gaussian Box)
endif()
option(REFLET_ENABLE_PROGRESSIVE_BLUR "Enable single-pass progressive blur shader and cached pyramid targets" ON)
option(REFLET_VFX_ENABLE_GAUSSIAN_BLUR "Enable separable Gaussian blur shader and path in RefletKitVfx" ON)
option(REFLET_VFX_ENABLE_BOX_BLUR "Enable separable Box blur shader and path in RefletKitVfx" ON)
option(REFLET_ENABLE_COMPUTE_BLUR "Enable compute post-effect blur shaders in VFX kit" ON)
if((DEFINED REFLET_ENABLE_COMPUTE AND NOT REFLET_ENABLE_COMPUTE) OR
   (DEFINED REFLET_KIT_COMPUTE AND NOT REFLET_KIT_COMPUTE))
  set(REFLET_ENABLE_COMPUTE_BLUR OFF)
endif()

string(TOUPPER "${REFLET_BLUR_FIXED_TYPE}" _reflet_blur_fixed_type_upper)
if(_reflet_blur_fixed_type_upper STREQUAL "NONE" OR _reflet_blur_fixed_type_upper STREQUAL "")
  set(_reflet_blur_fixed_type_id 0)
elseif(_reflet_blur_fixed_type_upper STREQUAL "DUALKAWASE")
  set(_reflet_blur_fixed_type_id 1)
elseif(_reflet_blur_fixed_type_upper STREQUAL "FROSTED")
  set(_reflet_blur_fixed_type_id 2)
elseif(_reflet_blur_fixed_type_upper STREQUAL "GAUSSIAN")
  set(_reflet_blur_fixed_type_id 3)
elseif(_reflet_blur_fixed_type_upper STREQUAL "BOX")
  set(_reflet_blur_fixed_type_id 4)
else()
  message(FATAL_ERROR "Invalid REFLET_BLUR_FIXED_TYPE='${REFLET_BLUR_FIXED_TYPE}'. Expected NONE, DualKawase, Frosted, Gaussian, or Box.")
endif()

reflet_add_kit(RefletKitVfx
  ALIAS Reflet::Kit::Vfx
  INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}"
  SOURCES
    reflet_kits/vfx/vfx_kit.cpp
    reflet_kits/vfx/bloom/bloom.cpp
    reflet_kits/vfx/blur/blur.cpp
    reflet_kits/vfx/blur/progressive_blur.cpp
    reflet_kits/vfx/sharpen/cas_sharpen.cpp
    reflet_kits/vfx/tone_mapping/auto_exposure.cpp
    reflet_kits/vfx/tone_mapping/tone_mapper.cpp
    reflet_kits/vfx/materials/glass_material.cpp
    reflet_kits/vfx/materials/morph_material.cpp
    reflet_kits/vfx/temporal/upsampler.cpp
    reflet_kits/vfx/temporal/frame_interpolator.cpp
  HEADERS
    reflet_kits/vfx/vfx_kit.h
    reflet_kits/vfx/vfx_shader_cache.h
    reflet_kits/vfx/bloom/bloom.h
    reflet_kits/vfx/blur/blur.h
    reflet_kits/vfx/blur/blur_plan.h
    reflet_kits/vfx/blur/progressive_blur.h
    reflet_kits/vfx/sharpen/cas_sharpen.h
    reflet_kits/vfx/tone_mapping/auto_exposure.h
    reflet_kits/vfx/tone_mapping/tone_mapper.h
    reflet_kits/vfx/materials/glass_material.h
    reflet_kits/vfx/materials/morph_material.h
    reflet_kits/vfx/temporal/upsampler.h
    reflet_kits/vfx/temporal/frame_interpolator.h
  DEPENDS
    Reflet::Graphics
  SHADER_HEADER vfx_kit_shaders.h
  SHADER_NAMESPACE reflet::kit::vfx::shaders
  SHADER_LEGACY_NAMESPACE reflet::kit::vfx_shaders
  SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/reflet_kits/vfx/resources/shaders"
)

target_compile_definitions(RefletKitVfx PUBLIC
  REFLET_HAS_VFX=1
  REFLET_BLUR_QUALITY_DEFAULT=$<IF:$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_QUALITY}>,FAST>,1,$<IF:$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_QUALITY}>,BALANCED>,2,$<IF:$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_QUALITY}>,QUALITY>,3,$<IF:$<OR:$<BOOL:${ANDROID}>,$<BOOL:${EMSCRIPTEN}>,$<STREQUAL:$<UPPER_CASE:${REFLET_SHADER_TIERS}>,BASELINE>,$<STREQUAL:$<UPPER_CASE:${REFLET_SHADER_TIERS}>,STANDARD>>,1,2>>>>
  REFLET_BLUR_HALF_PRECISION_DEFAULT=$<IF:$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_HALF_PRECISION}>,ON>,1,$<IF:$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_HALF_PRECISION}>,OFF>,0,$<IF:$<OR:$<BOOL:${ANDROID}>,$<BOOL:${EMSCRIPTEN}>,$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_QUALITY}>,FAST>>,1,0>>>
  REFLET_BLUR_UPDATE_INTERVAL_DEFAULT=${REFLET_BLUR_UPDATE_INTERVAL}
  REFLET_BLUR_FIXED_TYPE=${_reflet_blur_fixed_type_id}
  REFLET_HAS_PROGRESSIVE_BLUR=$<BOOL:${REFLET_ENABLE_PROGRESSIVE_BLUR}>
  REFLET_HAS_COMPUTE_BLUR=$<IF:$<AND:$<BOOL:${REFLET_KIT_COMPUTE}>,$<BOOL:${REFLET_ENABLE_COMPUTE_BLUR}>>,1,0>
  REFLET_HAS_VFX_GAUSSIAN_BLUR=$<BOOL:${REFLET_VFX_ENABLE_GAUSSIAN_BLUR}>
  REFLET_HAS_VFX_BOX_BLUR=$<BOOL:${REFLET_VFX_ENABLE_BOX_BLUR}>
)

if(COMMAND reflet_kit_register_summary_option)
  reflet_kit_register_summary_option(RefletKitVfx REFLET_BLUR_QUALITY "${REFLET_BLUR_QUALITY}")
  reflet_kit_register_summary_option(RefletKitVfx REFLET_BLUR_HALF_PRECISION "${REFLET_BLUR_HALF_PRECISION}")
  reflet_kit_register_summary_option(RefletKitVfx REFLET_BLUR_UPDATE_INTERVAL "${REFLET_BLUR_UPDATE_INTERVAL}")
  reflet_kit_register_summary_option(RefletKitVfx REFLET_BLUR_FIXED_TYPE "${REFLET_BLUR_FIXED_TYPE}")
  reflet_kit_register_summary_option(RefletKitVfx REFLET_ENABLE_PROGRESSIVE_BLUR "${REFLET_ENABLE_PROGRESSIVE_BLUR}")
  reflet_kit_register_summary_option(RefletKitVfx REFLET_VFX_ENABLE_GAUSSIAN_BLUR "${REFLET_VFX_ENABLE_GAUSSIAN_BLUR}")
  reflet_kit_register_summary_option(RefletKitVfx REFLET_VFX_ENABLE_BOX_BLUR "${REFLET_VFX_ENABLE_BOX_BLUR}")
  reflet_kit_register_summary_option(RefletKitVfx REFLET_ENABLE_COMPUTE_BLUR "${REFLET_ENABLE_COMPUTE_BLUR}")
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  install(DIRECTORY reflet_kits
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    FILES_MATCHING PATTERN "*.h"
  )
endif()

if(COMMAND reflet_kit_register_tests)
  reflet_kit_register_tests(RefletKitVfx
    TARGET_NAME reflet_kit_vfx_tests
    CTEST_NAME RefletKitVfxTests
    SOURCES
      tests/test_blur_options_and_cpu.cpp
      tests/test_blur_vulkan.cpp
      tests/test_blur_progressive_and_nosharp.cpp
      tests/test_effects_tone_bloom_glass.cpp
      tests/test_temporal_and_vfx_kit.cpp
    DEPENDS Reflet::Kit::Foundation
  )
  reflet_kit_register_tests(RefletKitVfx
    TARGET_NAME reflet_vfx_compositing_tests
    CTEST_NAME RefletVfxCompositingTests
    SOURCES
      tests/compositing/test_backdrop_capture.cpp
      tests/compositing/test_backdrop_regions_and_pool.cpp
      tests/compositing/test_render_graph_and_effects.cpp
      tests/compositing/test_surface_and_glow.cpp
    DEPENDS Reflet::Kit::Foundation RefletShaderResources RefletResourceData
    INCLUDE_DIRS tests/compositing
  )
  reflet_kit_register_tests(RefletKitVfx
    TARGET_NAME reflet_vfx_visual_tests
    CTEST_NAME RefletVfxVisualTests
    SOURCES
      tests/visual/test_visual_backdrop.cpp
      tests/visual/test_visual_blur_and_morph.cpp
      tests/visual/test_visual_compositing_and_graph.cpp
      tests/visual/test_visual_parity_and_soak.cpp
      tests/visual/test_visual_primitives_and_blend.cpp
      tests/visual/test_visual_retained_and_epochs.cpp
      tests/visual/test_visual_text_basics.cpp
      tests/visual/test_visual_text_parity.cpp
    DEPENDS
      Reflet::Kit::Foundation
      RefletShaderResources
      RefletResourceData
      RefletImageData
      $<TARGET_NAME_IF_EXISTS:Reflet::Kit::Media>
    INCLUDE_DIRS tests/visual
  )
  reflet_kit_register_tests(RefletKitVfx
    TARGET_NAME reflet_vfx_mock_backend_tests
    CTEST_NAME RefletVfxMockBackendTests
    SOURCES
      tests/test_mock_backend_render.cpp
      tests/test_multiwindow_swapchain.cpp
    DEPENDS Reflet::Kit::Foundation RefletShaderResources RefletResourceData bgfx bx
  )
  if(UNIX AND NOT APPLE AND NOT ANDROID AND REFLET_ENABLE_VULKAN AND REFLET_LINUX_X11)
    option(REFLET_BUILD_HOST_OVERLAY_GPU_TESTS "Build optional Vulkan/X11 HostOverlay GPU regression tests" ON)
    if(REFLET_BUILD_HOST_OVERLAY_GPU_TESTS)
      find_package(X11 REQUIRED)
      reflet_kit_register_tests(RefletKitVfx
        TARGET_NAME reflet_host_overlay_gpu_tests
        CTEST_NAME RefletHostOverlayGpuTests
        REQUIRES_TARGETS RefletAttached
        SOURCES tests/test_host_overlay_gpu.cpp
        DEPENDS RefletAttached RefletShaderResources ${X11_LIBRARIES}
        INCLUDE_DIRS ${X11_INCLUDE_DIR}
      )
    endif()
  endif()
endif()

if(COMMAND reflet_kit_register_benchmarks)
  reflet_kit_register_benchmarks(RefletKitVfx
    NAME blur
    RUNNER pipeline
    SOURCES benchmarks/bench_vfx_pipeline.cpp
  )
  reflet_kit_register_benchmarks(RefletKitVfx
    NAME gpu_vfx
    RUNNER gpu
    SOURCES benchmarks/bench_vfx_gpu.cpp
  )
endif()
