//Exact 1x PS1 GPU draw vertex shader (docs/implementation-plan.md, Task 64 Tier 2 Phase 2a).
//Each instance is one horizontal span record; a four-vertex triangle strip covers its pixel-aligned quad
//in the 1024x1024 draw target (VRAM rows wrap at 512, so screen Y up to 1023 is kept).
struct Span {
  int x;
  int y;
  int width;
  int drx, dgx, dbx;
  int dux, dvx;
  int rPoint, gPoint, bPoint;
  int uPoint, vPoint;
};

layout(std430, set = 0, binding = 0) readonly buffer Spans {
  Span spans[];
};

layout(location = 0) flat out uint spanIndex;

void main() {
  uint index = uint(gl_InstanceIndex);
  Span s = spans[index];
  bool right = (gl_VertexIndex & 1) != 0;
  bool bottom = (gl_VertexIndex & 2) != 0;
  int px = right ? s.x + s.width : s.x;
  int py = bottom ? s.y + 1 : s.y;
  gl_Position = vec4(float(px) / 512.0 - 1.0, float(py) / 512.0 - 1.0, 0.0, 1.0);
  spanIndex = index;
}
