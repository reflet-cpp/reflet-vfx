#include <bgfx_compute.sh>

SAMPLER2D(s_src_tex, 0);
IMAGE2D_WO(s_dst_img, rgba8, 1);

// Apache License 2.0 — Exact port of AOSP RenderEngine KawaseBlurDualFilter.cpp
// 8-tap regular heptagon kernel in destination-pixel coordinates.
// Negative u.blur_offset.w enables subtle frosted micro-grain jitter while preserving |w| as cross-fade.
uniform ComputeKawaseParams {
  vec4 blur_offset;      // xy = inv_dst_texel_size, z = in_blurOffset (dst px), w = signed in_crossFade
  vec4 compute_dst_size; // xy = dst_w, dst_h, zw = 1.0/dst_w, 1.0/dst_h
  vec4 blur_roi;         // xy = roi_origin_px, zw = roi_size_px (z <= 0.5 means full target)
} u;

float reflet_ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

NUM_THREADS(8, 8, 1)
void main() {
  uint roi_w = (u.blur_roi.z > 0.5) ? uint(u.blur_roi.z) : uint(u.compute_dst_size.x);
  uint roi_h = (u.blur_roi.w > 0.5) ? uint(u.blur_roi.w) : uint(u.compute_dst_size.y);
  if (gl_GlobalInvocationID.x >= roi_w || gl_GlobalInvocationID.y >= roi_h) {
    return;
  }

  uvec2 gid = gl_GlobalInvocationID.xy + uvec2(u.blur_roi.xy);
  if (gid.x >= uint(u.compute_dst_size.x) || gid.y >= uint(u.compute_dst_size.y)) {
    return;
  }

  float offset = u.blur_offset.z;
  float raw_cf = u.blur_offset.w;
  bool frosted = (raw_cf < 0.0);
  float cross_fade = abs(raw_cf);
  if (cross_fade <= 0.0) {
    cross_fade = 1.0;
  }

  vec2 uv = (vec2(gid) + vec2_splat(0.5)) * u.compute_dst_size.zw;
  if (frosted && offset > 0.0001) {
    vec2 rnd = vec2(reflet_ign(vec2(gid)), reflet_ign(vec2(gid) + vec2(17.0, 31.0))) - vec2_splat(0.5);
    uv += rnd * u.blur_offset.xy * 0.35;
  }

  vec4 c = texture2DLod(s_src_tex, uv, 0.0);
  if (offset > 0.0001) {
    vec2 step_scale = u.blur_offset.xy * offset;
    c += texture2DLod(s_src_tex, uv + vec2( 1.0,          0.0         ) * step_scale, 0.0);
    c += texture2DLod(s_src_tex, uv + vec2( 0.623489802,  0.781831482 ) * step_scale, 0.0);
    c += texture2DLod(s_src_tex, uv + vec2(-0.222520934,  0.974927912 ) * step_scale, 0.0);
    c += texture2DLod(s_src_tex, uv + vec2(-0.900968868,  0.433883739 ) * step_scale, 0.0);
    c += texture2DLod(s_src_tex, uv + vec2( 0.900968868, -0.433883739 ) * step_scale, 0.0);
    c += texture2DLod(s_src_tex, uv + vec2(-0.222520934, -0.974927912 ) * step_scale, 0.0);
    c += texture2DLod(s_src_tex, uv + vec2(-0.623489802, -0.781831482 ) * step_scale, 0.0);
    c *= 0.125;
  }

  imageStore(s_dst_img, ivec2(gid), vec4(c.rgb * cross_fade, c.a * cross_fade));
}
