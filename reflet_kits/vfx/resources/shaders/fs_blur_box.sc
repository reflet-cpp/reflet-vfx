$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

uniform BlurBoxParams {
  vec4 blur_offset; // xy = sample stride in source UV, z = quality tier (0=Fast, 1=Balanced, 2=Quality)
} u;
SAMPLER2D(s_src_tex, 0);

void main() {
  vec2 uv = v_uv.xy;
  vec2 stride = u.blur_offset.xy;
  float tier = u.blur_offset.z;

  // Gap-free hardware-bilinear box filter: each ±(i + 0.5) tap averages 2 adjacent texels.
  rhalf4 color = rhalf4(texture2D(s_src_tex, uv));
  color += rhalf4(texture2D(s_src_tex, uv - stride * 1.5) + texture2D(s_src_tex, uv + stride * 1.5)) * rhalf(2.0);
  color += rhalf4(texture2D(s_src_tex, uv - stride * 3.5) + texture2D(s_src_tex, uv + stride * 3.5)) * rhalf(2.0);

  if (tier < 0.5) {
    gl_FragColor = vec4(color * rhalf(1.0 / 9.0));
    return;
  }

  color += rhalf4(texture2D(s_src_tex, uv - stride * 5.5) + texture2D(s_src_tex, uv + stride * 5.5)) * rhalf(2.0);
  if (tier < 1.5) {
    gl_FragColor = vec4(color * rhalf(1.0 / 13.0));
    return;
  }

  color += rhalf4(texture2D(s_src_tex, uv - stride * 7.5) + texture2D(s_src_tex, uv + stride * 7.5)) * rhalf(2.0);
  gl_FragColor = vec4(color * rhalf(1.0 / 17.0));
}
