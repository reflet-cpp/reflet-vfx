#include <bgfx_compute.sh>

SAMPLER2D(s_src_tex, 0);
IMAGE2D_WO(s_dst_img, rgba8, 1);

uniform ComputeBlurGaussianParams {
  vec4 blur_offset;      // xy = source UV stride, z = is_vertical + tier*2.0, w = tap step in dst texels
  vec4 compute_dst_size; // xy = dst_w, dst_h, zw = 1.0/dst_w, 1.0/dst_h
  vec4 blur_roi;         // xy = roi_origin_px, zw = roi_size_px (z <= 0.5 means full target)
  vec4 blur_sigma;       // x = inv_two_sigma_sq
} u;

float reflet_fast_exp_neg(float z) {
  float p = 1.0 + z * (0.49997 + z * 0.08427);
  float q = 1.0 + z * (1.00018 + z * (0.50012 + z * 0.10055));
  return p / q;
}

SHARED vec4 s_tile[784]; // 16 rows/cols x 49 padded stride (16 left + 16 center + 16 right halo)

vec4 sampleShared(uint row_base, float pos) {
  float clamped = clamp(pos, 0.0, 47.0);
  int i0 = int(floor(clamped));
  int i1 = min(i0 + 1, 47);
  float f = clamped - float(i0);
  return mix(s_tile[row_base + uint(i0)], s_tile[row_base + uint(i1)], f);
}

NUM_THREADS(16, 16, 1)
void main() {
  uint lx = gl_LocalInvocationID.x;
  uint ly = gl_LocalInvocationID.y;
  ivec2 roi_origin = (u.blur_roi.z > 0.5) ? ivec2(u.blur_roi.xy) : ivec2(0, 0);
  ivec2 roi_end = (u.blur_roi.z > 0.5) ? min(ivec2(u.compute_dst_size.xy), roi_origin + ivec2(u.blur_roi.zw)) : ivec2(u.compute_dst_size.xy);
  ivec2 group_origin = roi_origin + ivec2(gl_WorkGroupID.xy * 16u);
  ivec2 pixel = group_origin + ivec2(int(lx), int(ly));
  bool vertical = (u.blur_offset.z - floor(u.blur_offset.z * 0.5) * 2.0) > 0.5;
  float tier = floor(u.blur_offset.z * 0.5 + 0.1);
  vec2 inv_dst = u.compute_dst_size.zw;

  if (!vertical) {
    uint row_base = ly * 49u;
    for (uint k = 0u; k < 3u; ++k) {
      uint sx = lx + k * 16u;
      ivec2 src = ivec2(group_origin.x - 16 + int(sx), group_origin.y + int(ly));
      s_tile[row_base + sx] = texture2DLod(s_src_tex, (vec2(src) + vec2_splat(0.5)) * inv_dst, 0.0);
    }
  } else {
    uint col_base = lx * 49u;
    for (uint k = 0u; k < 3u; ++k) {
      uint sy = ly + k * 16u;
      ivec2 src = ivec2(group_origin.x + int(lx), group_origin.y - 16 + int(sy));
      s_tile[col_base + sy] = texture2DLod(s_src_tex, (vec2(src) + vec2_splat(0.5)) * inv_dst, 0.0);
    }
  }

  memoryBarrierShared();
  barrier();

  if (pixel.x >= roi_end.x || pixel.y >= roi_end.y) {
    return;
  }

  float step_px = u.blur_offset.w;
  vec4 color;
  if (step_px <= 2.0) {
    uint row_base = (vertical ? lx : ly) * 49u;
    uint along = (vertical ? ly : lx) + 16u;
    float c = float(along);
    if (tier < 0.5) {
      color = s_tile[row_base + along] * 0.227027;
      color += (sampleShared(row_base, c - step_px * 1.384615) + sampleShared(row_base, c + step_px * 1.384615)) * 0.316216;
      color += (sampleShared(row_base, c - step_px * 3.230769) + sampleShared(row_base, c + step_px * 3.230769)) * 0.070270;
    } else if (tier < 1.5) {
      color = s_tile[row_base + along] * 0.1964825;
      color += (sampleShared(row_base, c - step_px * 1.411765) + sampleShared(row_base, c + step_px * 1.411765)) * 0.2969069;
      color += (sampleShared(row_base, c - step_px * 3.294118) + sampleShared(row_base, c + step_px * 3.294118)) * 0.0944704;
      color += (sampleShared(row_base, c - step_px * 5.176471) + sampleShared(row_base, c + step_px * 5.176471)) * 0.0103814;
    } else {
      float inv_2s2 = (u.blur_sigma.x > 0.0001) ? u.blur_sigma.x : 0.055556;
      float w1 = reflet_fast_exp_neg(1.0 * inv_2s2);
      float w2 = reflet_fast_exp_neg(4.0 * inv_2s2);
      float w3 = reflet_fast_exp_neg(9.0 * inv_2s2);
      float w4 = reflet_fast_exp_neg(16.0 * inv_2s2);
      float w5 = reflet_fast_exp_neg(25.0 * inv_2s2);
      float w6 = reflet_fast_exp_neg(36.0 * inv_2s2);
      float w7 = reflet_fast_exp_neg(49.0 * inv_2s2);
      float w8 = reflet_fast_exp_neg(64.0 * inv_2s2);
      float W1 = w1 + w2; float W2 = w3 + w4; float W3 = w5 + w6; float W4 = w7 + w8;
      float inv_norm = 1.0 / (1.0 + 2.0 * (W1 + W2 + W3 + W4));
      color = s_tile[row_base + along];
      color += (sampleShared(row_base, c - step_px * (1.0 + w2 / W1)) + sampleShared(row_base, c + step_px * (1.0 + w2 / W1))) * W1;
      color += (sampleShared(row_base, c - step_px * (3.0 + w4 / W2)) + sampleShared(row_base, c + step_px * (3.0 + w4 / W2))) * W2;
      color += (sampleShared(row_base, c - step_px * (5.0 + w6 / W3)) + sampleShared(row_base, c + step_px * (5.0 + w6 / W3))) * W3;
      color += (sampleShared(row_base, c - step_px * (7.0 + w8 / W4)) + sampleShared(row_base, c + step_px * (7.0 + w8 / W4))) * W4;
      color *= inv_norm;
    }
  } else {
    vec2 uv = (vec2(pixel) + vec2_splat(0.5)) * inv_dst;
    vec2 stride = u.blur_offset.xy;
    if (tier < 0.5) {
      color = texture2DLod(s_src_tex, uv, 0.0) * 0.227027;
      color += (texture2DLod(s_src_tex, uv - stride * 1.384615, 0.0) + texture2DLod(s_src_tex, uv + stride * 1.384615, 0.0)) * 0.316216;
      color += (texture2DLod(s_src_tex, uv - stride * 3.230769, 0.0) + texture2DLod(s_src_tex, uv + stride * 3.230769, 0.0)) * 0.070270;
    } else if (tier < 1.5) {
      color = texture2DLod(s_src_tex, uv, 0.0) * 0.1964825;
      color += (texture2DLod(s_src_tex, uv - stride * 1.411765, 0.0) + texture2DLod(s_src_tex, uv + stride * 1.411765, 0.0)) * 0.2969069;
      color += (texture2DLod(s_src_tex, uv - stride * 3.294118, 0.0) + texture2DLod(s_src_tex, uv + stride * 3.294118, 0.0)) * 0.0944704;
      color += (texture2DLod(s_src_tex, uv - stride * 5.176471, 0.0) + texture2DLod(s_src_tex, uv + stride * 5.176471, 0.0)) * 0.0103814;
    } else {
      float inv_2s2 = (u.blur_sigma.x > 0.0001) ? u.blur_sigma.x : 0.055556;
      float w1 = reflet_fast_exp_neg(1.0 * inv_2s2);
      float w2 = reflet_fast_exp_neg(4.0 * inv_2s2);
      float w3 = reflet_fast_exp_neg(9.0 * inv_2s2);
      float w4 = reflet_fast_exp_neg(16.0 * inv_2s2);
      float w5 = reflet_fast_exp_neg(25.0 * inv_2s2);
      float w6 = reflet_fast_exp_neg(36.0 * inv_2s2);
      float w7 = reflet_fast_exp_neg(49.0 * inv_2s2);
      float w8 = reflet_fast_exp_neg(64.0 * inv_2s2);
      float W1 = w1 + w2; float W2 = w3 + w4; float W3 = w5 + w6; float W4 = w7 + w8;
      float inv_norm = 1.0 / (1.0 + 2.0 * (W1 + W2 + W3 + W4));
      color = texture2DLod(s_src_tex, uv, 0.0);
      color += (texture2DLod(s_src_tex, uv - stride * (1.0 + w2 / W1), 0.0) + texture2DLod(s_src_tex, uv + stride * (1.0 + w2 / W1), 0.0)) * W1;
      color += (texture2DLod(s_src_tex, uv - stride * (3.0 + w4 / W2), 0.0) + texture2DLod(s_src_tex, uv + stride * (3.0 + w4 / W2), 0.0)) * W2;
      color += (texture2DLod(s_src_tex, uv - stride * (5.0 + w6 / W3), 0.0) + texture2DLod(s_src_tex, uv + stride * (5.0 + w6 / W3), 0.0)) * W3;
      color += (texture2DLod(s_src_tex, uv - stride * (7.0 + w8 / W4), 0.0) + texture2DLod(s_src_tex, uv + stride * (7.0 + w8 / W4), 0.0)) * W4;
      color *= inv_norm;
    }
  }

  imageStore(s_dst_img, pixel, color);
}
