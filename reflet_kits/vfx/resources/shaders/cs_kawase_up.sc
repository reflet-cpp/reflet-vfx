#include <bgfx_compute.sh>

SAMPLER2D(s_src_tex, 0);
IMAGE2D_WO(s_dst_img, rgba8, 1);

// Apache License 2.0 — Exact port of AOSP RenderEngine KawaseBlurDualFilter.cpp
// 8-tap regular heptagon upsample kernel with continuous cross-fade alpha.
uniform ComputeKawaseParams {
  vec4 blur_offset;      // xy = inv_dst_texel_size, z = in_blurOffset (dst px), w = in_crossFade
  vec4 compute_dst_size; // xy = dst_w, dst_h, zw = 1.0/dst_w, 1.0/dst_h
  vec4 blur_roi;         // xy = roi_origin_px, zw = roi_size_px (z <= 0.5 means full target)
} u;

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
  float cross_fade = u.blur_offset.w;
  if (cross_fade <= 0.0) {
    cross_fade = 1.0;
  }

  vec2 uv = (vec2(gid) + vec2_splat(0.5)) * u.compute_dst_size.zw;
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
