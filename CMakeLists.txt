if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  cmake_minimum_required(VERSION 3.22)
  project(RefletKitVfx LANGUAGES CXX)
  include(GNUInstallDirs)
  find_package(Reflet CONFIG REQUIRED)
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

reflet_add_kit(RefletKitVfx
  ALIAS Reflet::Kit::Vfx
  INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}"
  SOURCES
    reflet_kits/vfx/vfx_kit.cpp
    reflet_kits/vfx/bloom/bloom.cpp
    reflet_kits/vfx/blur/blur.cpp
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
  SHADER_NAMESPACE reflet::kit::vfx_shaders
  SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/reflet_kits/vfx/resources/shaders"
)

target_compile_definitions(RefletKitVfx PUBLIC
  REFLET_HAS_VFX=1
  REFLET_BLUR_QUALITY_DEFAULT=$<IF:$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_QUALITY}>,FAST>,1,$<IF:$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_QUALITY}>,BALANCED>,2,$<IF:$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_QUALITY}>,QUALITY>,3,$<IF:$<OR:$<BOOL:${ANDROID}>,$<BOOL:${EMSCRIPTEN}>,$<STREQUAL:$<UPPER_CASE:${REFLET_SHADER_TIERS}>,BASELINE>,$<STREQUAL:$<UPPER_CASE:${REFLET_SHADER_TIERS}>,STANDARD>>,1,2>>>>
  REFLET_BLUR_HALF_PRECISION_DEFAULT=$<IF:$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_HALF_PRECISION}>,ON>,1,$<IF:$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_HALF_PRECISION}>,OFF>,0,$<IF:$<OR:$<BOOL:${ANDROID}>,$<BOOL:${EMSCRIPTEN}>,$<STREQUAL:$<UPPER_CASE:${REFLET_BLUR_QUALITY}>,FAST>>,1,0>>>
  REFLET_BLUR_UPDATE_INTERVAL_DEFAULT=${REFLET_BLUR_UPDATE_INTERVAL}
  REFLET_HAS_COMPUTE_BLUR=$<IF:$<AND:$<BOOL:${REFLET_KIT_COMPUTE}>,$<BOOL:${REFLET_ENABLE_COMPUTE_BLUR}>>,1,0>
)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  install(DIRECTORY reflet_kits
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    FILES_MATCHING PATTERN "*.h"
  )
endif()
