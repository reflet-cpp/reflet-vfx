$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

uniform ExposureAdaptParams {
  vec4 exposure_adapt; // x = min_log_lum, y = log_lum_range, z = adapt_factor (1 - exp(-dt*speed)), w = key_value (e.g. 0.18)
} u;
SAMPLER2D(s_lum_tex, 0);
SAMPLER2D(s_prev_exp_tex, 1);

void main() {
  float norm_lum = texture2D(s_lum_tex, vec2_splat(0.5)).r;
  float avg_lum = exp((norm_lum * u.exposure_adapt.y + u.exposure_adapt.x) * 0.69314718);
  float target_exp = clamp(u.exposure_adapt.w / max(avg_lum, 1e-4), 0.125, 8.0);
  float prev_enc = texture2D(s_prev_exp_tex, vec2_splat(0.5)).r;
  float prev_exp = max(prev_enc * 8.0, 0.05);
  float adapted = mix(prev_exp, target_exp, clamp(u.exposure_adapt.z, 0.0, 1.0));
  gl_FragColor = vec4(clamp(adapted / 8.0, 0.0, 1.0), clamp(avg_lum / 8.0, 0.0, 1.0), 0.0, 1.0);
}
