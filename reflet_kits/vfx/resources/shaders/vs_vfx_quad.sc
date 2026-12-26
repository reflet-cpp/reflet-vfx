$input a_position, a_texcoord0
$output v_uv

#include <shader_include.sh>

// a_position.xy = clip-space position, a_texcoord0.xy = texture coordinates.
void main() {
  gl_Position = vec4(a_position.xy, 0.0, 1.0);
  v_uv = a_texcoord0.xy;
}
