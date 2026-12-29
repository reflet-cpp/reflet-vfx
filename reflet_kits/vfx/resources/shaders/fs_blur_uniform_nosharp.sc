$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

// Far-only uniform rounded-rect composite shader (D07 / Z05 / Z06).
// Declares ONLY s_blur_far at slot 0 (no s_sharp, no s_blur_near) so callers
// can safely read the active framebuffer in pass 0 without simultaneous R/W.
SAMPLER2D(s_blur_far, 0);

uniform BlurUniformNoSharpParams {
  // xy = rect origin in top-left physical px, zw = rect size in physical px
  vec4 prog_rect;
  // x = top-left, y = top-right, z = bottom-right, w = bottom-left radius in physical px
  vec4 prog_radii;
  // x = mode (3=Uniform),
  // y = edge falloff (> 0, unused in uniform mode),
  // z = framebuffer width in px,
  // w = framebuffer height in px (negative when originBottomLeft == true)
  vec4 prog_params;
  // x = vibrancy/saturation boost (1.0 = neutral),
  // y = brightness multiplier (1.0 = neutral),
  // z = dither strength (Interleaved Gradient Noise, 1.0 = +-0.5/255 anti-banding),
  // w = far_mix / crossfade alpha in [0, 1]
  vec4 prog_style;
} u;

float reflet_ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
  vec2 fb_size = vec2(max(u.prog_params.z, 1.0), max(abs(u.prog_params.w), 1.0));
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

  float crossfade = clamp(u.prog_style.w, 0.0, 1.0);
  float out_alpha = (crossfade < 0.999) ? (aa * crossfade) : aa;
  if (out_alpha <= 0.001) {
    discard;
  }

  vec3 col = texture2D(s_blur_far, v_uv).rgb;

  // Vibrancy and brightness apply proportionally to crossfade.
  // When Z06 holds for partial crossfade, vibrancy == 1.0, brightness == 1.0, dither <= 0.001.
  float sat = mix(1.0, max(u.prog_style.x, 0.0), crossfade);
  float bright = mix(1.0, max(u.prog_style.y, 0.0), crossfade);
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
