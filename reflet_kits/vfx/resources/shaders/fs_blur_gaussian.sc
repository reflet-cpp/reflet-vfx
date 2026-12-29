$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

uniform BlurGaussianParams {
  vec4 blur_offset; // xy = sample stride in source UV, z = quality tier (0=Fast, 1=Balanced, 2=Quality), w = inv_two_sigma_sq
} u;
SAMPLER2D(s_src_tex, 0);

// Fast Padé/Remez rational approximation for exp(-z) on z >= 0 (zero exp() instructions).
float reflet_fast_exp_neg(float z) {
  float p = 1.0 + z * (0.49997 + z * 0.08427);
  float q = 1.0 + z * (1.00018 + z * (0.50012 + z * 0.10055));
  return p / q;
}

void main() {
  vec2 uv = v_uv.xy;
  vec2 stride = u.blur_offset.xy;
  float tier = u.blur_offset.z;

  if (tier < 0.5) {
    // Fast tier: 5-tap Daniel Rakos linear-sampled Gaussian (covers 9 texels, dyadic-friendly weights).
    rhalf4 color = rhalf4(texture2D(s_src_tex, uv)) * rhalf(0.227027);
    color += rhalf4(texture2D(s_src_tex, uv - stride * 1.384615) + texture2D(s_src_tex, uv + stride * 1.384615)) *
             rhalf(0.316216);
    color += rhalf4(texture2D(s_src_tex, uv - stride * 3.230769) + texture2D(s_src_tex, uv + stride * 3.230769)) *
             rhalf(0.070270);
    gl_FragColor = vec4(color);
    return;
  }

  if (tier < 1.5) {
    // Balanced tier: 7-tap Daniel Rakos linear-sampled Gaussian (covers 13 texels).
    rhalf4 color = rhalf4(texture2D(s_src_tex, uv)) * rhalf(0.1964825);
    color += rhalf4(texture2D(s_src_tex, uv - stride * 1.411765) + texture2D(s_src_tex, uv + stride * 1.411765)) *
             rhalf(0.2969069);
    color += rhalf4(texture2D(s_src_tex, uv - stride * 3.294118) + texture2D(s_src_tex, uv + stride * 3.294118)) *
             rhalf(0.0944704);
    color += rhalf4(texture2D(s_src_tex, uv - stride * 5.176471) + texture2D(s_src_tex, uv + stride * 5.176471)) *
             rhalf(0.0103814);
    gl_FragColor = vec4(color);
    return;
  }

  // Quality tier: 9-tap Daniel Rakos linear-sampled Gaussian (covers 17 texels) with fast rational exp(-z).
  float inv_2s2 = (u.blur_offset.w > 0.0001) ? u.blur_offset.w : 0.055556; // default sigma = 3.0
  float w1 = reflet_fast_exp_neg(1.0 * inv_2s2);
  float w2 = reflet_fast_exp_neg(4.0 * inv_2s2);
  float w3 = reflet_fast_exp_neg(9.0 * inv_2s2);
  float w4 = reflet_fast_exp_neg(16.0 * inv_2s2);
  float w5 = reflet_fast_exp_neg(25.0 * inv_2s2);
  float w6 = reflet_fast_exp_neg(36.0 * inv_2s2);
  float w7 = reflet_fast_exp_neg(49.0 * inv_2s2);
  float w8 = reflet_fast_exp_neg(64.0 * inv_2s2);

  float W1 = w1 + w2;
  float W2 = w3 + w4;
  float W3 = w5 + w6;
  float W4 = w7 + w8;
  float inv_norm = 1.0 / (1.0 + 2.0 * (W1 + W2 + W3 + W4));

  float o1 = 1.0 + w2 / W1;
  float o2 = 3.0 + w4 / W2;
  float o3 = 5.0 + w6 / W3;
  float o4 = 7.0 + w8 / W4;

  rhalf4 color = rhalf4(texture2D(s_src_tex, uv));
  color += rhalf4(texture2D(s_src_tex, uv - stride * o1) + texture2D(s_src_tex, uv + stride * o1)) * rhalf(W1);
  color += rhalf4(texture2D(s_src_tex, uv - stride * o2) + texture2D(s_src_tex, uv + stride * o2)) * rhalf(W2);
  color += rhalf4(texture2D(s_src_tex, uv - stride * o3) + texture2D(s_src_tex, uv + stride * o3)) * rhalf(W3);
  color += rhalf4(texture2D(s_src_tex, uv - stride * o4) + texture2D(s_src_tex, uv + stride * o4)) * rhalf(W4);
  gl_FragColor = vec4(color * rhalf(inv_norm));
}
