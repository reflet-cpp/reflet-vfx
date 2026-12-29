#include <bgfx_compute.sh>

SAMPLER2D(s_src_tex, 0);
IMAGE2D_WO(s_dst_img, rgba8, 1);

uniform ComputeBlurBoxParams {
  vec4 blur_offset;      // xy = source UV stride, z = is_vertical + tier*2.0, w = tap step in dst texels
  vec4 compute_dst_size; // xy = dst_w, dst_h, zw = 1.0/dst_w, 1.0/dst_h
  vec4 blur_roi;         // xy = roi_origin_px, zw = roi_size_px (z <= 0.5 means full target)
} u;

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
    color = s_tile[row_base + along];
    color += (sampleShared(row_base, c - step_px * 1.5) + sampleShared(row_base, c + step_px * 1.5)) * 2.0;
    color += (sampleShared(row_base, c - step_px * 3.5) + sampleShared(row_base, c + step_px * 3.5)) * 2.0;
    if (tier < 0.5) {
      color *= (1.0 / 9.0);
    } else {
      color += (sampleShared(row_base, c - step_px * 5.5) + sampleShared(row_base, c + step_px * 5.5)) * 2.0;
      if (tier < 1.5) {
        color *= (1.0 / 13.0);
      } else {
        color += (sampleShared(row_base, c - step_px * 7.5) + sampleShared(row_base, c + step_px * 7.5)) * 2.0;
        color *= (1.0 / 17.0);
      }
    }
  } else {
    vec2 uv = (vec2(pixel) + vec2_splat(0.5)) * inv_dst;
    vec2 stride = u.blur_offset.xy;
    color = texture2DLod(s_src_tex, uv, 0.0);
    color += (texture2DLod(s_src_tex, uv - stride * 1.5, 0.0) + texture2DLod(s_src_tex, uv + stride * 1.5, 0.0)) * 2.0;
    color += (texture2DLod(s_src_tex, uv - stride * 3.5, 0.0) + texture2DLod(s_src_tex, uv + stride * 3.5, 0.0)) * 2.0;
    if (tier < 0.5) {
      color *= (1.0 / 9.0);
    } else {
      color += (texture2DLod(s_src_tex, uv - stride * 5.5, 0.0) + texture2DLod(s_src_tex, uv + stride * 5.5, 0.0)) * 2.0;
      if (tier < 1.5) {
        color *= (1.0 / 13.0);
      } else {
        color += (texture2DLod(s_src_tex, uv - stride * 7.5, 0.0) + texture2DLod(s_src_tex, uv + stride * 7.5, 0.0)) * 2.0;
        color *= (1.0 / 17.0);
      }
    }
  }

  imageStore(s_dst_img, pixel, color);
}
