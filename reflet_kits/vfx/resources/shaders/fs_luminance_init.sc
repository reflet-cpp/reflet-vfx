$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

uniform LuminanceInitParams {
  vec4 exposure_params; // x = min_log_lum (e.g. -8.0), y = inv_log_lum_range (e.g. 1/12.0)
} u;
SAMPLER2D(s_src_tex, 0);

void main() {
  float lum = dot(texture2D(s_src_tex, v_uv.xy).rgb, vec3(0.2126, 0.7152, 0.0722));
  float log_lum = log(max(lum, 1e-4)) * 1.44269504;
  float norm = clamp((log_lum - u.exposure_params.x) * u.exposure_params.y, 0.0, 1.0);
  gl_FragColor = vec4(norm, norm, norm, 1.0);
}
