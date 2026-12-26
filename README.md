# reflet-vfx

Optional VFX & post-processing kit for [Reflet](https://github.com/reflet-cpp/reflet), built on top of `Reflet::Graphics` with precompiled shaders.

## Modules

- `blur/` — Dual Kawase, Frosted, Gaussian, Box, and 4-stop progressive blur (with optional compute path).
- `materials/` — `GlassMaterial` (refraction/dispersion/specular) and `MorphMaterial` (smooth-min SDF fusion).
- `bloom/` — Multi-mip HDR bloom.
- `sharpen/` — FidelityFX CAS sharpening.
- `tone_mapping/` — Auto exposure and tone mapper.
- `temporal/` — Spatial/temporal upsampler and frame interpolator.

## Usage

Place as a sibling checkout (`../reflet-vfx`), submodule (`reflet_kits/vfx/`), or pass `-DREFLET_KIT_VFX_DIR=/path/to/reflet-vfx`.
Link `Reflet::Kit::Vfx`.
