# reflet-vfx

[![CI](https://github.com/reflet-cpp/reflet-vfx/actions/workflows/ci.yml/badge.svg)](https://github.com/reflet-cpp/reflet-vfx/actions/workflows/ci.yml)
[![OpenSSF Scorecard](https://api.scorecard.dev/projects/github.com/reflet-cpp/reflet-vfx/badge)](https://scorecard.dev/viewer/?uri=github.com/reflet-cpp/reflet-vfx)
[![C++20/23/26](https://img.shields.io/badge/C%2B%2B-20%2F23%2F26-blue.svg)](https://en.cppreference.com/w/cpp/23)
[![Platforms](https://img.shields.io/badge/Platforms-Linux%20%7C%20Windows%20%7C%20macOS%20%7C%20Android%20%7C%20Web-lightgrey.svg)](#connect-with-cmake)
[![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)

Cross-platform GPU visual effects and post-processing kit for [Reflet](https://github.com/reflet-cpp/reflet), built on top of `Reflet::Graphics` with precompiled shaders.

## Modules

- `blur/` — Dual Kawase, Frosted, Gaussian, Box, and 4-stop progressive blur (with optional compute path).
- `materials/` — `GlassMaterial` (refraction, dispersion, specular) and `MorphMaterial` (smooth-min SDF fusion).
- `bloom/` — Multi-mip HDR bloom.
- `sharpen/` — FidelityFX CAS sharpening.
- `tone_mapping/` — Auto exposure and tone mapper.
- `temporal/` — Spatial/temporal upsampler and frame interpolator.

## Connect with `reflet` CLI

Run inside a project directory with `reflet.toml`:

```bash
reflet kit add vfx                    # sibling ../reflet-vfx
reflet kit add vfx --source github    # fetch from GitHub via CMake
reflet kit add vfx --source submodule # vendor into kits/vfx
```

This updates `reflet.toml` and regenerates `reflet.config.cmake` and `reflet.kits.cmake`:

```toml
[kits]
source = "github"
enabled = ["vfx"]
```

Link the target in `CMakeLists.txt`:

```cmake
target_link_libraries(my_app PRIVATE Reflet::Kit::Vfx)
```

See [kits-and-registry.md](https://github.com/reflet-cpp/reflet-buildtools/blob/main/docs/kits-and-registry.md) for registry sync and custom kit options.

## Connect with CMake

Enable the kit via `reflet_configure(KITS VFX)` or `-DREFLET_KITS=VFX`. Reflet resolves it from `-DREFLET_KIT_VFX_DIR=/path/to/reflet-vfx`, submodule `reflet_kits/vfx/`, sibling `../reflet-vfx`, `CMAKE_PREFIX_PATH`, or GitHub when `REFLET_OFFLINE=OFF`:

```cmake
reflet_configure(KITS VFX)
target_link_libraries(my_app PRIVATE Reflet::Kit::Vfx)
```

Configuring requires `REFLET_ENABLE_BLIT=ON` and `REFLET_ENABLE_ENGINE_EVENTS=ON` when those flags are defined.

Standalone build against an installed Reflet prefix:

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/reflet-install
cmake --build build
```

## Minimal usage

```cpp
#include <reflet_kits/vfx/vfx_kit.h>
```

## Integration hooks

- Configure summary: self-registers blur and compute-blur options via `reflet_kit_register_summary_option`.
- Tests: self-registers `reflet_kit_vfx_tests`, `reflet_vfx_compositing_tests`, `reflet_vfx_visual_tests`, `reflet_vfx_mock_backend_tests`, and optional Vulkan/X11 `reflet_host_overlay_gpu_tests` via `reflet_kit_register_tests`.
- Benchmarks: self-registers `benchmarks/bench_vfx_pipeline.cpp` (`pipeline`) and `benchmarks/bench_vfx_gpu.cpp` (`gpu`) via `reflet_kit_register_benchmarks`.

## License

Apache License 2.0. See [LICENSE](LICENSE).
