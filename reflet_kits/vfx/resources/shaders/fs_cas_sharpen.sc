$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

SAMPLER2D(s_src_tex, 0);

uniform CasSharpenParams {
  vec4 cas_params; // xy = texel_size (1/w, 1/h), z = sharpness [0..1], w = 0
} u;

void main() {
  vec2 texel = u.cas_params.xy;
  vec4 e_rgba = texture2D(s_src_tex, v_uv.xy);
  vec3 e = e_rgba.rgb;

  vec3 a = texture2D(s_src_tex, v_uv.xy + vec2(-texel.x, -texel.y)).rgb;
  vec3 b = texture2D(s_src_tex, v_uv.xy + vec2(0.0, -texel.y)).rgb;
  vec3 c = texture2D(s_src_tex, v_uv.xy + vec2(texel.x, -texel.y)).rgb;
  vec3 d = texture2D(s_src_tex, v_uv.xy + vec2(-texel.x, 0.0)).rgb;
  vec3 f = texture2D(s_src_tex, v_uv.xy + vec2(texel.x, 0.0)).rgb;
  vec3 g = texture2D(s_src_tex, v_uv.xy + vec2(-texel.x, texel.y)).rgb;
  vec3 h = texture2D(s_src_tex, v_uv.xy + vec2(0.0, texel.y)).rgb;
  vec3 i = texture2D(s_src_tex, v_uv.xy + vec2(texel.x, texel.y)).rgb;

  vec3 mnRGB = min(min(min(d, e), min(f, b)), h);
  vec3 mnRGB2 = min(mnRGB, min(min(a, c), min(g, i)));
  mnRGB = (mnRGB + mnRGB2) * 0.5;

  vec3 mxRGB = max(max(max(d, e), max(f, b)), h);
  vec3 mxRGB2 = max(mxRGB, max(max(a, c), max(g, i)));
  mxRGB = (mxRGB + mxRGB2) * 0.5;

  vec3 ampRGB = clamp(min(mnRGB, vec3_splat(2.0) - mxRGB) / max(mxRGB, vec3_splat(1e-4)), 0.0, 1.0);
  ampRGB = sqrt(ampRGB);

  float peak = -1.0 / mix(8.0, 5.0, clamp(u.cas_params.z, 0.0, 1.0));
  vec3 wRGB = ampRGB * peak;

  vec3 outRGB = clamp((b + d + f + h) * wRGB + e, vec3_splat(0.0), vec3_splat(1e6)) /
                (vec3_splat(1.0) + 4.0 * wRGB);

  gl_FragColor = vec4(outRGB, e_rgba.a);
}
