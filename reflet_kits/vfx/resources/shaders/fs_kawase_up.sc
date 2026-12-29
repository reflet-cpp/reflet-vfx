$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

// Apache License 2.0 — Exact port of AOSP RenderEngine KawaseBlurDualFilter.cpp
// 8-tap regular heptagon upsample kernel with continuous cross-fade alpha.
uniform KawaseUpParams {
  vec4 blur_offset; // xy = inv_dst_texel_size, z = in_blurOffset (dst px), w = in_crossFade
} u;
SAMPLER2D(s_src_tex, 0);

void main() {
  float offset = u.blur_offset.z;
  float cross_fade = u.blur_offset.w;
  if (cross_fade <= 0.0) {
    cross_fade = 1.0;
  }

  vec4 c = texture2D(s_src_tex, v_uv.xy);
  if (offset > 0.0001) {
    vec2 step_scale = u.blur_offset.xy * offset;
    c += texture2D(s_src_tex, v_uv.xy + vec2( 1.0,          0.0         ) * step_scale);
    c += texture2D(s_src_tex, v_uv.xy + vec2( 0.623489802,  0.781831482 ) * step_scale);
    c += texture2D(s_src_tex, v_uv.xy + vec2(-0.222520934,  0.974927912 ) * step_scale);
    c += texture2D(s_src_tex, v_uv.xy + vec2(-0.900968868,  0.433883739 ) * step_scale);
    c += texture2D(s_src_tex, v_uv.xy + vec2( 0.900968868, -0.433883739 ) * step_scale);
    c += texture2D(s_src_tex, v_uv.xy + vec2(-0.222520934, -0.974927912 ) * step_scale);
    c += texture2D(s_src_tex, v_uv.xy + vec2(-0.623489802, -0.781831482 ) * step_scale);
    c *= 0.125;
  }

  gl_FragColor = vec4(c.rgb * cross_fade, c.a * cross_fade);
}
