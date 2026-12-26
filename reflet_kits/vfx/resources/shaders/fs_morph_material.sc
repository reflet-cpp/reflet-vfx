$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision highp float;
#endif

// Keep in sync with MorphMaterial::kMaxElements.
#define MAX_MORPH_ELEMENTS 8

SAMPLER2D(s_morph_backdrop, 0);

uniform vec4 u_morph_rects[MAX_MORPH_ELEMENTS]; // center.xy, half size.zw
uniform vec4 u_morph_radii[MAX_MORPH_ELEMENTS];
uniform vec4 u_morph_tints[MAX_MORPH_ELEMENTS];
uniform vec4 u_morph_viewport; // size.x, size.y (negative when originBottomLeft), count.z, has backdrop.w
uniform vec4 u_morph_params; // smoothness, refraction, blur sigma, rim strength
uniform vec4 u_morph_backdrop_uv; // scale.xy, offset.zw

// Distance and analytic gradient in pixel space. The outer corner uses the
// same length for distance and gradient.
vec3 roundedRect(vec2 local, vec2 q, float radius) {
  vec2 direction = step(vec2(0.0), local) * 2.0 - 1.0;
  if (q.x > 0.0 && q.y > 0.0) {
    float corner = length(q);
    return vec3(corner - radius, direction * (q / corner));
  }
  if (q.x > q.y) {
    return vec3(q.x - radius, direction.x, 0.0);
  }
  return vec3(q.y - radius, 0.0, direction.y);
}

vec4 backdropSample(vec2 uv) {
  // Coverage can discard adjacent fragments, so sample without derivatives.
  vec2 clampedUv = clamp(uv, vec2(0.001, 0.001), vec2(0.999, 0.999));
  return texture2DLod(s_morph_backdrop, clampedUv, 0.0);
}

// Two rotated four-tap rings approximate unit variance on both axes.
// Distinct horizontal and vertical offsets avoid repeating thin grid lines.
vec4 ring(vec2 uv, vec2 scale, vec2 tap) {
  vec2 a = tap * scale;
  vec2 b = vec2(-tap.y, tap.x) * scale;
  return backdropSample(uv + a) + backdropSample(uv - a) + backdropSample(uv + b) + backdropSample(uv - b);
}

vec4 sampleBackdrop(vec2 uv, vec2 sigmaUv) {
  if (u_morph_params.z <= 0.0) {
    return backdropSample(uv);
  }
  return 0.16 * backdropSample(uv) +
         0.14 * ring(uv, sigmaUv, vec2(0.375, 1.125)) +
         0.07 * ring(uv, sigmaUv, vec2(1.93, 0.78));
}

void main() {
  bool origin_bl = (u_morph_viewport.y < 0.0);
  vec2 screen = vec2(max(u_morph_viewport.x, 1.0), max(abs(u_morph_viewport.y), 1.0));
  vec2 uv_tl = origin_bl ? vec2(v_uv.x, 1.0 - v_uv.y) : v_uv;
  vec2 px = uv_tl * screen;
  float smoothness = u_morph_params.x;

  vec4 firstRect = u_morph_rects[0];
  float firstRadius = u_morph_radii[0].x;
  vec2 firstLocal = px - firstRect.xy;
  vec3 surface = roundedRect(firstLocal, abs(firstLocal) - (firstRect.zw - firstRadius), firstRadius);
  vec4 tint = u_morph_tints[0];

  for (int i = 1; i < MAX_MORPH_ELEMENTS; ++i) {
    if (float(i) >= u_morph_viewport.z) {
      break;
    }
    vec4 rect = u_morph_rects[i];
    float radius = u_morph_radii[i].x;
    vec2 local = px - rect.xy;
    vec2 q = abs(local) - (rect.zw - radius);
    if (max(q.x, q.y) - radius >= surface.x + smoothness) {
      continue;
    }
    vec3 other = roundedRect(local, q, radius);
    float weight = smoothness > 0.001
                       ? clamp(0.5 + 0.5 * ((surface.x - other.x) / smoothness), 0.0, 1.0)
                       : (other.x < surface.x ? 1.0 : (other.x > surface.x ? 0.0 : 0.5));
    // The derivative of the polynomial smooth min uses the same weights.
    surface = mix(surface, other, weight);
    surface.x -= smoothness * weight * (1.0 - weight);
    tint = mix(tint, u_morph_tints[i], weight);
  }

  float distancePx = surface.x;
  vec2 gradient = surface.yz;
  float aaWidth = max(length(gradient), 1.0);
  float coverage = clamp(0.5 - distancePx / aaWidth, 0.0, 1.0);
  if (coverage <= 0.0) {
    discard;
  }

  vec3 out_pm = tint.rgb * tint.a;
  float out_a = tint.a;
  if (u_morph_viewport.w > 0.5) {
    vec2 normal = gradient / sqrt(max(dot(gradient, gradient), 0.0001));
    float depth = max(-distancePx, 0.0);
    float edge = 1.0 - smoothstep(0.0, 12.0, depth);
    vec2 refractedUvTl = uv_tl - (normal * edge * u_morph_params.y) / screen;
    vec2 uvTlScaled = refractedUvTl * u_morph_backdrop_uv.xy + u_morph_backdrop_uv.zw;
    vec2 uv = origin_bl ? vec2(uvTlScaled.x, 1.0 - uvTlScaled.y) : uvTlScaled;
    uv = clamp(uv, vec2(0.001, 0.001), vec2(0.999, 0.999));
    vec2 sigmaUv = (vec2(u_morph_params.z) / screen) * u_morph_backdrop_uv.xy;
    vec4 bg = sampleBackdrop(uv, sigmaUv);
    out_a = clamp(bg.a + tint.a * (1.0 - bg.a), 0.0, 1.0);
    out_pm = tint.rgb * tint.a + bg.rgb * (1.0 - tint.a);
    float facing = abs(dot(normal, vec2(-0.67, -0.74)));
    float rim = (1.0 - smoothstep(0.0, 2.4, depth)) * (0.25 + 0.75 * facing);
    out_pm = mix(out_pm, vec3(out_a), rim * u_morph_params.w);
  }
  gl_FragColor = vec4(out_pm * coverage, out_a * coverage);
}
