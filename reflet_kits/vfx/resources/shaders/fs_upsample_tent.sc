$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

uniform UpsampleTentParams {
  vec4 upsample_params; // xy = src_texel_size * filter_radius, z = blend_weight, w = has_detail_tex (>0.5)
} u;
SAMPLER2D(s_src_tex, 0);
SAMPLER2D(s_detail_tex, 1);

void main() {
  vec2 texel = u.upsample_params.xy;
  // 9-tap 3x3 tent filter (4, 2, 1) / 16 for isotropic, artifact-free upsampling.
  rhalf4 color = rhalf4(texture2D(s_src_tex, v_uv.xy)) * rhalf(4.0);
  color += rhalf4(texture2D(s_src_tex, v_uv.xy + vec2(-texel.x, 0.0)) +
                  texture2D(s_src_tex, v_uv.xy + vec2(texel.x, 0.0)) +
                  texture2D(s_src_tex, v_uv.xy + vec2(0.0, -texel.y)) +
                  texture2D(s_src_tex, v_uv.xy + vec2(0.0, texel.y))) *
           rhalf(2.0);
  color += rhalf4(texture2D(s_src_tex, v_uv.xy + vec2(-texel.x, -texel.y)));
  color += rhalf4(texture2D(s_src_tex, v_uv.xy + vec2(texel.x, -texel.y)));
  color += rhalf4(texture2D(s_src_tex, v_uv.xy + vec2(-texel.x, texel.y)));
  color += rhalf4(texture2D(s_src_tex, v_uv.xy + vec2(texel.x, texel.y)));
  color *= rhalf(1.0 / 16.0);

  if (u.upsample_params.w > 0.5) {
    color = rhalf4(texture2D(s_detail_tex, v_uv.xy)) + color * rhalf(u.upsample_params.z);
  } else {
    color *= rhalf(u.upsample_params.z);
  }

  gl_FragColor = vec4(color);
}
