$input v_uv

#include <shader_include.sh>

#if BGFX_SHADER_LANGUAGE_GLSL && defined(GL_ES)
precision mediump float;
#endif

SAMPLER2D(s_src_tex, 0);
SAMPLER2D(s_exposure_tex, 1);

uniform ToneMapParams {
  vec4 tonemap_params; // x = mode (0=KhronosPbrNeutral, 1=AgX, 2=ACES, 3=Reinhard), y = exposure_bias, z = use_auto_exposure (>0.5), w = gamma_encode (>0.5)
} u;

vec3 khronosPbrNeutral(vec3 color) {
  float startCompression = 0.8 - 0.04;
  float desaturation = 0.15;
  float x = min(color.r, min(color.g, color.b));
  float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
  color -= offset;
  float peak = max(color.r, max(color.g, color.b));
  if (peak < startCompression) {
    return color;
  }
  float d = 1.0 - startCompression;
  float newPeak = 1.0 - d * d / (peak + d - startCompression);
  color *= newPeak / peak;
  float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
  return mix(color, vec3_splat(newPeak), g);
}

vec3 agxToneMap(vec3 color) {
  // AgX inset matrix (sRGB -> AgX log space)
  vec3 inset = vec3(
      dot(color, vec3(0.842479062253094, 0.0784335999999992, 0.0792237451477643)),
      dot(color, vec3(0.0423282422610123, 0.878468636469772, 0.0791661274605434)),
      dot(color, vec3(0.0423756549057051, 0.0784336, 0.879142973793104)));

  float minEv = -12.47393;
  float maxEv = 4.026069;
  vec3 logCol = log(max(inset, vec3_splat(1e-10))) * 1.44269504;
  vec3 t = clamp((logCol - minEv) / (maxEv - minEv), 0.0, 1.0);

  // 6th-order polynomial sigmoid approximation
  vec3 t2 = t * t;
  vec3 t4 = t2 * t2;
  vec3 sigmoid = 15.5 * t4 * t2
               - 40.14 * t4 * t
               + 31.96 * t4
               - 6.868 * t2 * t
               + 0.4298 * t2
               + 0.1191 * t
               - 0.00232;

  // AgX outset matrix (AgX -> sRGB)
  vec3 outset = vec3(
      dot(sigmoid, vec3(1.19687900512017, -0.0980208811401368, -0.0990297440797205)),
      dot(sigmoid, vec3(-0.0528968517574562, 1.15190312990417, -0.0989611768448433)),
      dot(sigmoid, vec3(-0.0529716355144438, -0.0980434501171241, 1.15107367264116)));

  return clamp(outset, 0.0, 1.0);
}

vec3 acesFitted(vec3 x) {
  return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

vec3 reinhard(vec3 x) {
  return x / (vec3_splat(1.0) + x);
}

void main() {
  vec4 src = texture2D(s_src_tex, v_uv.xy);
  vec3 color = max(src.rgb, vec3_splat(0.0));

  if (u.tonemap_params.z > 0.5) {
    float exp_val = max(texture2D(s_exposure_tex, vec2_splat(0.5)).r * 8.0, 0.05);
    color *= exp_val;
  }

  color *= u.tonemap_params.y;

  float mode = u.tonemap_params.x;
  if (mode < 0.5) {
    color = khronosPbrNeutral(color);
  } else if (mode < 1.5) {
    color = agxToneMap(color);
  } else if (mode < 2.5) {
    color = acesFitted(color);
  } else {
    color = reinhard(color);
  }

  if (u.tonemap_params.w > 0.5) {
    color = pow(max(color, vec3_splat(0.0)), vec3_splat(1.0 / 2.2));
  }

  gl_FragColor = vec4(color, src.a);
}
