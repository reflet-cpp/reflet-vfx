$input v_uv, v_inst_rect, v_inst_radii, v_inst_style

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

// Instanced far-only uniform rounded-rect composite shader (D04/D07/Z05/Z06).
// Declares ONLY s_blur_far at slot 0 (no s_sharp, no s_blur_near).
SAMPLER2D(s_blur_far, 0);

uniform BlurUniformNoSharpInstParams {
  // z = framebuffer width in px, w = framebuffer height in px (negative when originBottomLeft == true)
  vec4 prog_params;
} u;

float reflet_ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
  vec2 fb_size = vec2(max(u.prog_params.z, 1.0), max(abs(u.prog_params.w), 1.0));
  vec2 uv_tl = (u.prog_params.w < 0.0) ? vec2(v_uv.x, 1.0 - v_uv.y) : v_uv;
  vec2 px = uv_tl * fb_size;

  // Analytical rounded-rectangle SDF in top-left physical pixel coordinates (1px crisp AA).
  vec2 half_size = max(v_inst_rect.zw * 0.5, vec2(0.5, 0.5));
  vec2 center = v_inst_rect.xy + half_size;
  vec2 local = px - center;
  vec2 r2 = (local.x >= 0.0) ? v_inst_radii.yz : v_inst_radii.xw;
  float r = (local.y >= 0.0) ? r2.y : r2.x;
  r = clamp(r, 0.0, min(half_size.x, half_size.y));
  vec2 q = abs(local) - (half_size - vec2(r, r));
  float d = min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0, 0.0))) - r;
  float aa = clamp(0.5 - d, 0.0, 1.0);
  if (aa <= 0.001) {
    discard;
  }

  float crossfade = clamp(v_inst_style.w, 0.0, 1.0);
  float out_alpha = (crossfade < 0.999) ? (aa * crossfade) : aa;
  if (out_alpha <= 0.001) {
    discard;
  }

  vec3 col = texture2D(s_blur_far, v_uv).rgb;

  // Vibrancy and brightness apply proportionally to crossfade.
  float sat = mix(1.0, max(v_inst_style.x, 0.0), crossfade);
  float bright = mix(1.0, max(v_inst_style.y, 0.0), crossfade);
  float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
  col = mix(vec3_splat(luma), col, sat) * bright;

  // Interleaved Gradient Noise dither to suppress 8-bit banding on dark gradients.
  float dither_str = v_inst_style.z;
  if (dither_str > 0.001) {
    float n = (reflet_ign(gl_FragCoord.xy) - 0.5) * (dither_str / 255.0);
    col += vec3_splat(n);
  }

  gl_FragColor = vec4(clamp(col, vec3_splat(0.0), vec3_splat(1.0)), out_alpha);
}
