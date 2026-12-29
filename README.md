# reflet-vfx

Optional VFX and post-processing kit for [Reflet](https://github.com/reflet-cpp/reflet), built on top of `Reflet::Graphics` with precompiled shaders.

## Modules

- `blur/` — Dual Kawase, Frosted, Gaussian, Box, and 4-stop progressive blur (with optional compute path).
- `materials/` — `GlassMaterial` (refraction, dispersion, specular) and `MorphMaterial` (smooth-min SDF fusion).
- `bloom/` — Multi-mip HDR bloom.
- `sharpen/` — FidelityFX CAS sharpening.
- `tone_mapping/` — Auto exposure and tone mapper.
- `temporal/` — Spatial/temporal upsampler and frame interpolator.

## Quick start

Place as a sibling checkout (`../reflet-vfx`), submodule (`reflet_kits/vfx/`), or pass `-DREFLET_KIT_VFX_DIR=/path/to/reflet-vfx`, then link `Reflet::Kit::Vfx`.

For standalone builds against an installed Reflet prefix:

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/reflet-install
cmake --build build
```

Configuring requires `REFLET_ENABLE_BLIT=ON` and `REFLET_ENABLE_ENGINE_EVENTS=ON` when those flags are defined.

## Integration hooks

- Configure summary: self-registers blur and compute-blur options via `reflet_kit_register_summary_option`.
- Tests: self-registers `reflet_kit_vfx_tests`, `reflet_vfx_compositing_tests`, `reflet_vfx_visual_tests`, `reflet_vfx_mock_backend_tests`, and optional Vulkan/X11 `reflet_host_overlay_gpu_tests` via `reflet_kit_register_tests`.
- Benchmarks: self-registers `benchmarks/bench_vfx_pipeline.cpp` (`pipeline`) and `benchmarks/bench_vfx_gpu.cpp` (`gpu`) via `reflet_kit_register_benchmarks`.

## License

PolyForm Small Business License 1.0.0. See [LICENSE](LICENSE).
