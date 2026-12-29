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
if(NOT DEFINED REFLET_BLUR_FIXED_TYPE)
  set(REFLET_BLUR_FIXED_TYPE "NONE" CACHE STRING "Optional fixed BlurType to prune unused shader/fields: NONE, DualKawase, Frosted, Gaussian, or Box")
  set_property(CACHE REFLET_BLUR_FIXED_TYPE PROPERTY STRINGS NONE DualKawase Frosted Gaussian Box)
endif()
option(REFLET_ENABLE_PROGRESSIVE_BLUR "Enable single-pass progressive blur shader and cached pyramid targets" ON)
option(REFLET_VFX_ENABLE_GAUSSIAN_BLUR "Enable separable Gaussian blur shader and path in RefletKitVfx" ON)
option(REFLET_VFX_ENABLE_BOX_BLUR "Enable separable Box blur shader and path in RefletKitVfx" ON)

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

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  install(DIRECTORY reflet_kits
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    FILES_MATCHING PATTERN "*.h"
  )
endif()
