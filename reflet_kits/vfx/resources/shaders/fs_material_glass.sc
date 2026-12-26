$input v_uv

#include <shader_include.sh>
#include <reflet_common.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

SAMPLER2D(s_backdrop_tex, 0);

uniform vec4 u_glass_params; // x = style (0=Acrylic, 1=Mica, 2=LiquidGlass), y = refraction_strength, z = grain_strength, w = dispersion
uniform vec4 u_glass_tint;   // rgb = tint color, a = tint opacity
uniform vec4 u_glass_rect;   // xy = center_px, zw = half_size_px
uniform vec4 u_glass_radii;  // tl, tr, br, bl
uniform vec4 u_screen_size;  // x = screen_w, y = screen_h (negative when originBottomLeft), zw = 1/screen_w, 1/screen_h

void main() {
  bool origin_bl = (u_screen_size.y < 0.0);
  vec2 fb_size = vec2(max(u_screen_size.x, 1.0), max(abs(u_screen_size.y), 1.0));
  vec2 uv_tl = origin_bl ? vec2(v_uv.x, 1.0 - v_uv.y) : v_uv;
  vec2 px = uv_tl * fb_size;
  vec2 local = px - u_glass_rect.xy;

  float d = reflet_rounded_box_sdf(local, u_glass_rect.zw, u_glass_radii, 1u);
  float mask = clamp(0.5 - d, 0.0, 1.0);

  vec2 eps = vec2(1.0, 0.0);
  float dx = reflet_rounded_box_sdf(local + eps.xy, u_glass_rect.zw, u_glass_radii, 1u) -
             reflet_rounded_box_sdf(local - eps.xy, u_glass_rect.zw, u_glass_radii, 1u);
  float dy = reflet_rounded_box_sdf(local + eps.yx, u_glass_rect.zw, u_glass_radii, 1u) -
             reflet_rounded_box_sdf(local - eps.yx, u_glass_rect.zw, u_glass_radii, 1u);
  vec2 normal = vec2(dx, dy);
  float nlen = length(normal);
  normal = nlen > 1e-4 ? (normal / nlen) : vec2(0.0, 0.0);

  float style = u_glass_params.x;
  vec2 refr_offset = vec2(0.0, 0.0);
  if (style >= 1.5) {
    float edge_factor = exp(max(d, -64.0) * 0.08);
    refr_offset = normal * (u_glass_params.y * edge_factor) * u_screen_size.zw;
    if (origin_bl) {
      refr_offset.y = -refr_offset.y;
    }
  }

  vec3 backdrop;
  if (style >= 1.5 && u_glass_params.w > 0.001) {
    float disp = u_glass_params.w;
    vec2 uv_r = clamp(v_uv.xy - refr_offset * (1.0 + disp), 0.0, 1.0);
    vec2 uv_g = clamp(v_uv.xy - refr_offset, 0.0, 1.0);
    vec2 uv_b = clamp(v_uv.xy - refr_offset * (1.0 - disp), 0.0, 1.0);
    backdrop = vec3(
        texture2D(s_backdrop_tex, uv_r).r,
        texture2D(s_backdrop_tex, uv_g).g,
        texture2D(s_backdrop_tex, uv_b).b);
  } else {
    backdrop = texture2D(s_backdrop_tex, clamp(v_uv.xy - refr_offset, 0.0, 1.0)).rgb;
  }

  vec3 color;
  if (style < 0.5) {
    // Acrylic
    color = mix(backdrop, u_glass_tint.rgb, u_glass_tint.a);
  } else if (style < 1.5) {
    // Mica
    color = mix(backdrop, u_glass_tint.rgb, u_glass_tint.a * 0.85);
  } else {
    // LiquidGlass
    float rim = clamp(1.0 - abs(d) / 6.0, 0.0, 1.0) * 0.18;
    color = mix(backdrop, u_glass_tint.rgb, u_glass_tint.a) + vec3_splat(rim);
  }

  // Interleaved Gradient Noise grain to prevent banding
  if (u_glass_params.z > 0.0) {
    float ign = fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
    color += (ign - 0.5) * u_glass_params.z;
  }

  gl_FragColor = vec4(clamp(color, 0.0, 1.0), mask);
}
