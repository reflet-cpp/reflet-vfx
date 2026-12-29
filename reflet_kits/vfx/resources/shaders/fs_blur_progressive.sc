$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

SAMPLER2D(s_sharp, 0);
SAMPLER2D(s_blur_near, 1);
SAMPLER2D(s_blur_far, 2);

uniform BlurProgressiveParams {
  // xy = rect origin in top-left physical px, zw = rect size in physical px
  vec4 prog_rect;
  // x = top-left, y = top-right, z = bottom-right, w = bottom-left radius in physical px
  vec4 prog_radii;
  // xy = stop0 (pos [0,1], norm strength [0,1]), zw = stop1 (pos [0,1], norm strength [0,1])
  vec4 prog_stops0;
  // xy = stop2 (pos [0,1], norm strength [0,1]), zw = stop3 (pos [0,1], norm strength [0,1])
  vec4 prog_stops1;
  // x = mode (0=Vertical, 1=Horizontal, 2=Radial, 3=Uniform),
  // y = edge falloff (> 0),
  // z = framebuffer width in px,
  // w = framebuffer height in px (negative when originBottomLeft == true)
  vec4 prog_params;
  // x = vibrancy/saturation boost (1.0 = neutral, ~1.12 = AOSP SystemUI/Pixel glass),
  // y = brightness multiplier (1.0 = neutral),
  // z = dither strength (Interleaved Gradient Noise, 1.0 = +-1/255 anti-banding),
  // w = far_mix / crossfade alpha in [0, 1] (combines AOSP BlurFilter crossfade & partial Kawase depth)
  vec4 prog_style;
  // xy = sharp uv_scale, zw = sharp uv_offset (identity = 1, 1, 0, 0).
  // Applies ONLY to s_sharp; s_blur_near and s_blur_far remain on raw v_uv.
  vec4 source_uv_remap;
} u;

float reflet_ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

float reflet_eval_prog_segment(float t, vec2 a, vec2 b, float k) {
  float span = b.x - a.x;
  float raw = (span > 1e-5) ? clamp((t - a.x) / span, 0.0, 1.0) : (t >= a.x ? 1.0 : 0.0);
  float sm = raw * raw * (3.0 - 2.0 * raw);
  float weight = (k > 1.0)
      ? (sm + (sm * sm - sm) * min(k - 1.0, 1.0))
      : (raw + (sm - raw) * k);
  return clamp(mix(a.y, b.y, weight), 0.0, 1.0);
}

vec3 reflet_sample_gaussian_disc(vec2 uv, vec2 inv_fb, float radius_px) {
  vec2 s = inv_fb * radius_px;
  vec3 c = texture2D(s_sharp, uv).rgb * 0.20;
  // Inner ring (4 diagonals, weight 0.10 each = 0.40)
  c += texture2D(s_sharp, uv + vec2( 0.50,  0.50) * s).rgb * 0.10;
  c += texture2D(s_sharp, uv + vec2(-0.50,  0.50) * s).rgb * 0.10;
  c += texture2D(s_sharp, uv + vec2( 0.50, -0.50) * s).rgb * 0.10;
  c += texture2D(s_sharp, uv + vec2(-0.50, -0.50) * s).rgb * 0.10;
  // Mid ring (4 cardinals, weight 0.06 each = 0.24)
  c += texture2D(s_sharp, uv + vec2( 0.85,  0.00) * s).rgb * 0.06;
  c += texture2D(s_sharp, uv + vec2(-0.85,  0.00) * s).rgb * 0.06;
  c += texture2D(s_sharp, uv + vec2( 0.00,  0.85) * s).rgb * 0.06;
  c += texture2D(s_sharp, uv + vec2( 0.00, -0.85) * s).rgb * 0.06;
  // Outer ring (4 diagonals, weight 0.04 each = 0.16)
  c += texture2D(s_sharp, uv + vec2( 1.20,  1.20) * s).rgb * 0.04;
  c += texture2D(s_sharp, uv + vec2(-1.20,  1.20) * s).rgb * 0.04;
  c += texture2D(s_sharp, uv + vec2( 1.20, -1.20) * s).rgb * 0.04;
  c += texture2D(s_sharp, uv + vec2(-1.20, -1.20) * s).rgb * 0.04;
  return c;
}

void main() {
  vec2 fb_size = vec2(max(u.prog_params.z, 1.0), max(abs(u.prog_params.w), 1.0));
  vec2 inv_fb = vec2(1.0, 1.0) / fb_size;
  vec2 uv_tl = (u.prog_params.w < 0.0) ? vec2(v_uv.x, 1.0 - v_uv.y) : v_uv;
  vec2 px = uv_tl * fb_size;

  // Analytical rounded-rectangle SDF in top-left physical pixel coordinates (1px crisp AA).
  vec2 half_size = max(u.prog_rect.zw * 0.5, vec2(0.5, 0.5));
  vec2 center = u.prog_rect.xy + half_size;
  vec2 local = px - center;
  vec2 r2 = (local.x >= 0.0) ? u.prog_radii.yz : u.prog_radii.xw;
  float r = (local.y >= 0.0) ? r2.y : r2.x;
  r = clamp(r, 0.0, min(half_size.x, half_size.y));
  vec2 q = abs(local) - (half_size - vec2(r, r));
  float d = min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0, 0.0))) - r;
  float aa = clamp(0.5 - d, 0.0, 1.0);
  if (aa <= 0.001) {
    discard;
  }

  float mode = u.prog_params.x;
  float s = 1.0;
  if (mode < 2.5) {
    vec2 uv_local = clamp((px - u.prog_rect.xy) / max(u.prog_rect.zw, vec2(1.0, 1.0)),
                          vec2(0.0, 0.0), vec2(1.0, 1.0));
    float t;
    if (mode < 0.5) {
      t = uv_local.y;
    } else if (mode < 1.5) {
      t = uv_local.x;
    } else {
      t = clamp(length(uv_local - vec2(0.5, 0.5)) * 2.0, 0.0, 1.0);
    }
    vec2 s0 = u.prog_stops0.xy;
    vec2 s1 = u.prog_stops0.zw;
    vec2 s2 = u.prog_stops1.xy;
    vec2 s3 = u.prog_stops1.zw;
    float k = max(u.prog_params.y, 0.0);
    if (t <= s1.x) {
      s = reflet_eval_prog_segment(t, s0, s1, k);
    } else if (t <= s2.x) {
      s = reflet_eval_prog_segment(t, s1, s2, k);
    } else {
      s = reflet_eval_prog_segment(t, s2, s3, k);
    }
  }

  float crossfade = clamp(u.prog_style.w, 0.0, 1.0);
  vec2 sharp_uv = v_uv * u.source_uv_remap.xy + u.source_uv_remap.zw;
  vec2 inv_sharp = inv_fb * u.source_uv_remap.xy;
  vec3 c_sharp = texture2D(s_sharp, sharp_uv).rgb;
  vec3 c_near = texture2D(s_blur_near, v_uv).rgb;
  vec3 c_far = texture2D(s_blur_far, v_uv).rgb;

  vec3 col;
  float effect_weight;
  float out_alpha = aa;
  if (mode >= 2.5) {
    // Uniform mode (A16-A17 frosted glass): honor AOSP BlurFilter maxCrossFadeRadius blend directly.
    col = mix(c_sharp, c_far, crossfade);
    effect_weight = crossfade;
  } else {
    // True continuous 3-stage optical progressive blur (filled Gaussian disc, zero starburst ringing):
    // Stage 0: discard zero-blur pixels (no seam or quantization discontinuity over crisp text/cards)
    // Stage 1: monotonic 13-tap 2-ring Gaussian disc directly from sharp source (0px -> 1.8px)
    // Stage 2: matched-frequency crossfade micro -> near (1/2x bridge) -> far (Kawase pyramid)
    float blur_t = pow(clamp(s * crossfade, 0.0, 1.0), 1.45);
    if (blur_t <= 0.002) {
      discard;
    }
    effect_weight = blur_t;
    out_alpha = aa * smoothstep(0.0, 0.06, blur_t);
    if (blur_t < 0.62) {
      float micro_r = clamp(blur_t / 0.36, 0.0, 1.0) * 1.8;
      vec3 c_micro = reflet_sample_gaussian_disc(sharp_uv, inv_sharp, micro_r);
      if (blur_t <= 0.24) {
        col = c_micro;
      } else {
        float w_near = smoothstep(0.24, 0.62, blur_t);
        col = mix(c_micro, c_near, w_near);
      }
      if (blur_t > 0.52) {
        float w_far = smoothstep(0.52, 1.0, blur_t);
        col = mix(col, c_far, w_far);
      }
    } else {
      float w_far = smoothstep(0.52, 1.0, blur_t);
      col = mix(c_near, c_far, w_far);
    }
  }

  // Subtle AOSP SystemUI/Pixel vibrancy + brightness modulation weighted by optical strength.
  float sat = mix(1.0, max(u.prog_style.x, 0.0), effect_weight);
  float bright = mix(1.0, max(u.prog_style.y, 0.0), effect_weight);
  float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
  col = mix(vec3_splat(luma), col, sat) * bright;

  // Interleaved Gradient Noise dither to suppress 8-bit banding on dark gradients.
  float dither_str = u.prog_style.z;
  if (dither_str > 0.001) {
    float n = (reflet_ign(gl_FragCoord.xy) - 0.5) * (dither_str / 255.0);
    col += vec3_splat(n);
  }

  gl_FragColor = vec4(clamp(col, vec3_splat(0.0), vec3_splat(1.0)), out_alpha);
}
