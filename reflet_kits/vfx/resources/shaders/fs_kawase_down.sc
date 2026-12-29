$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

// Apache License 2.0 — Exact port of AOSP RenderEngine KawaseBlurDualFilter.cpp
// 8-tap regular heptagon kernel in destination-pixel coordinates.
// Negative u.blur_offset.w enables subtle frosted micro-grain jitter while preserving |w| as cross-fade.
uniform KawaseDownParams {
  vec4 blur_offset;     // xy = inv_dst_texel_size, z = in_blurOffset (dst px), w = signed in_crossFade
  vec4 source_uv_remap; // xy = uv_scale, zw = uv_offset (identity = 1, 1, 0, 0)
} u;
SAMPLER2D(s_src_tex, 0);

float reflet_ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
  float offset = u.blur_offset.z;
  float raw_cf = u.blur_offset.w;
  bool frosted = (raw_cf < 0.0);
  float cross_fade = abs(raw_cf);
  if (cross_fade <= 0.0) {
    cross_fade = 1.0;
  }

  vec2 uv = v_uv.xy;
  if (frosted && offset > 0.0001) {
    vec2 rnd = vec2(reflet_ign(gl_FragCoord.xy), reflet_ign(gl_FragCoord.xy + vec2(17.0, 31.0))) - vec2_splat(0.5);
    uv += rnd * u.blur_offset.xy * 0.35;
  }

  vec2 src_uv = uv * u.source_uv_remap.xy + u.source_uv_remap.zw;
  vec4 c = texture2D(s_src_tex, src_uv);
  if (offset > 0.0001) {
    vec2 step_scale = u.blur_offset.xy * offset * u.source_uv_remap.xy;
    c += texture2D(s_src_tex, src_uv + vec2( 1.0,          0.0         ) * step_scale);
    c += texture2D(s_src_tex, src_uv + vec2( 0.623489802,  0.781831482 ) * step_scale);
    c += texture2D(s_src_tex, src_uv + vec2(-0.222520934,  0.974927912 ) * step_scale);
    c += texture2D(s_src_tex, src_uv + vec2(-0.900968868,  0.433883739 ) * step_scale);
    c += texture2D(s_src_tex, src_uv + vec2( 0.900968868, -0.433883739 ) * step_scale);
    c += texture2D(s_src_tex, src_uv + vec2(-0.222520934, -0.974927912 ) * step_scale);
    c += texture2D(s_src_tex, src_uv + vec2(-0.623489802, -0.781831482 ) * step_scale);
    c *= 0.125;
  }

  gl_FragColor = vec4(c.rgb * cross_fade, c.a * cross_fade);
}
