$input a_position, i_data0, i_data1, i_data2
$output v_uv, v_inst_rect, v_inst_radii, v_inst_style

#include <shader_include.sh>

uniform BlurUniformNoSharpInstVsParams {
  // z = framebuffer width in px, w = framebuffer height in px (negative when originBottomLeft == true)
  vec4 prog_params;
} u;

// Instance stream layout (48 bytes):
//   i_data0 = rect origin (xy) and size (zw) in top-left physical px
//   i_data1 = corner radii (tl, tr, br, bl) in physical px
//   i_data2 = vibrancy, brightness, dither, crossfade
void main() {
  vec2 fb_size = vec2(max(u.prog_params.z, 1.0), max(abs(u.prog_params.w), 1.0));
  vec2 rect_size = max(i_data0.zw, vec2(0.0, 0.0));
  vec2 rect_min = i_data0.xy - vec2(1.0, 1.0);
  vec2 rect_max = i_data0.xy + rect_size + vec2(1.0, 1.0);

  // Derive corners strictly from a_position.xy (never a_texcoord0, which flips on originBottomLeft).
  vec2 unit = a_position.xy * 0.5 + vec2(0.5, 0.5);
  // Keep CCW screen-space winding matching FullscreenQuad::kIndices.
  vec2 px = vec2(mix(rect_min.x, rect_max.x, unit.x), mix(rect_max.y, rect_min.y, unit.y));
  vec2 uv_tl = px / fb_size;

  v_uv = (u.prog_params.w < 0.0) ? vec2(uv_tl.x, 1.0 - uv_tl.y) : uv_tl;
  v_inst_rect = i_data0;
  v_inst_radii = i_data1;
  v_inst_style = i_data2;

  gl_Position = vec4(uv_tl.x * 2.0 - 1.0, 1.0 - uv_tl.y * 2.0, 0.0, 1.0);
}
