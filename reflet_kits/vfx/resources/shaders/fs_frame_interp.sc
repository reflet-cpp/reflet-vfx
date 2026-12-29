$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

SAMPLER2D(s_prev_tex, 0);
SAMPLER2D(s_curr_tex, 1);
SAMPLER2D(s_flow_tex, 2);

uniform FrameInterpParams {
  vec4 interp_params; // x = alpha_t [0..1], y = use_motion (0=Blend, 1=MotionCompensated), z = max_shift_uv, w = 0
} u;

void main() {
  vec2 uv = v_uv.xy;
  float t = u.interp_params.x;

  if (u.interp_params.y < 0.5) {
    gl_FragColor = mix(texture2D(s_prev_tex, uv), texture2D(s_curr_tex, uv), t);
    return;
  }

  vec4 flow_sample = texture2D(s_flow_tex, uv);
  vec2 flow = (flow_sample.xy * 2.0 - 1.0) * u.interp_params.z;

  if (u.interp_params.y > 1.5) {
    // Low-latency forward motion extrapolation from curr_tex.
    vec4 curr_c = texture2D(s_curr_tex, uv);
    vec4 extrap = texture2D(s_curr_tex, clamp(uv - flow * t, vec2_splat(0.0), vec2_splat(1.0)));
    gl_FragColor = mix(curr_c, extrap, flow_sample.z);
    return;
  }

  vec4 p = texture2D(s_prev_tex, clamp(uv - flow * t, vec2_splat(0.0), vec2_splat(1.0)));
  vec4 c = texture2D(s_curr_tex, clamp(uv + flow * (1.0 - t), vec2_splat(0.0), vec2_splat(1.0)));

  vec4 linear_mix = mix(texture2D(s_prev_tex, uv), texture2D(s_curr_tex, uv), t);
  vec4 warped_mix = mix(p, c, t);

  gl_FragColor = mix(linear_mix, warped_mix, flow_sample.z);
}
