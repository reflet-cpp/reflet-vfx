$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

SAMPLER2D(s_prev_tex, 0);
SAMPLER2D(s_curr_tex, 1);

uniform MotionFlowParams {
  vec4 flow_params; // xy = texel_size (1/w, 1/h), z = max_shift_uv (e.g. 0.04), w = confidence_eps
} u;

float luma(vec3 rgb) {
  return dot(rgb, vec3(0.299, 0.587, 0.114));
}

void main() {
  vec2 uv = v_uv.xy;
  vec2 dx = vec2(u.flow_params.x, 0.0);
  vec2 dy = vec2(0.0, u.flow_params.y);

  // Block-matching SAD mode when u.flow_params.w < -0.5 (handles larger translations).
  if (u.flow_params.w < -0.5) {
    float curr_l = luma(texture2D(s_curr_tex, uv).rgb);
    float best_sad = 1e6;
    vec2 best_dir = vec2_splat(0.0);
    vec2 step_uv = vec2_splat(u.flow_params.z * 0.5);
    for (int j = -1; j <= 1; ++j) {
      for (int i = -1; i <= 1; ++i) {
        vec2 cand = vec2(float(i), float(j));
        vec2 p_uv = clamp(uv - cand * step_uv, vec2_splat(0.0), vec2_splat(1.0));
        float sad = abs(curr_l - luma(texture2D(s_prev_tex, p_uv).rgb));
        if (sad < best_sad) {
          best_sad = sad;
          best_dir = cand * 0.5;
        }
      }
    }
    vec2 flow_rg = clamp(best_dir * 0.5 + 0.5, vec2_splat(0.0), vec2_splat(1.0));
    float conf = clamp(1.0 - best_sad * 2.5, 0.0, 1.0);
    gl_FragColor = vec4(flow_rg, conf, 1.0);
    return;
  }

  float prev_c = luma(texture2D(s_prev_tex, uv).rgb);
  float curr_c = luma(texture2D(s_curr_tex, uv).rgb);
  float It = curr_c - prev_c;

  float avg_xp = 0.5 * (luma(texture2D(s_prev_tex, uv + dx).rgb) + luma(texture2D(s_curr_tex, uv + dx).rgb));
  float avg_xm = 0.5 * (luma(texture2D(s_prev_tex, uv - dx).rgb) + luma(texture2D(s_curr_tex, uv - dx).rgb));
  float avg_yp = 0.5 * (luma(texture2D(s_prev_tex, uv + dy).rgb) + luma(texture2D(s_curr_tex, uv + dy).rgb));
  float avg_ym = 0.5 * (luma(texture2D(s_prev_tex, uv - dy).rgb) + luma(texture2D(s_curr_tex, uv - dy).rgb));

  float Ix = 0.5 * (avg_xp - avg_xm);
  float Iy = 0.5 * (avg_yp - avg_ym);

  float eps = max(u.flow_params.w, 0.005);
  float denom = Ix * Ix + Iy * Iy + eps;
  float vx = -It * Ix / denom;
  float vy = -It * Iy / denom;

  vec2 max_shift_px = max(vec2_splat(u.flow_params.z) / max(u.flow_params.xy, vec2_splat(1e-5)), vec2_splat(1.0));
  vec2 norm_v = clamp(vec2(vx, vy) / max_shift_px, vec2_splat(-1.0), vec2_splat(1.0));

  vec2 flow_rg = clamp(norm_v * 0.5 + 0.5, vec2_splat(0.0), vec2_splat(1.0));
  float confidence = clamp(1.0 - abs(It) * 1.5, 0.0, 1.0);

  gl_FragColor = vec4(flow_rg, confidence, 1.0);
}
