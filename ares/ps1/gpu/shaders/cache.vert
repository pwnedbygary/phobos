//Cache shadow update vertex shader: a 256x1 viewport, four vertices covering it.
void main() {
  vec2 corner[4] = vec2[4](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));
  gl_Position = vec4(corner[gl_VertexIndex], 0.0, 1.0);
}
