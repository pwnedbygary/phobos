//Full-screen triangle for PS1 GPU post passes (resolve/unpack/stencil/scan/present).
void main() {
  vec2 corner[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
  gl_Position = vec4(corner[gl_VertexIndex], 0.0, 1.0);
}
