//High-resolution PS1 GPU draw vertex shader (Phase 2b): each instance is one N-times-resolution horizontal span.
//The four-vertex strip covers its pixel-aligned quad in the dummy pass's N-times-sized viewport; the fragment
//shader writes the real N-times colour target through a storage image.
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

layout(push_constant) uniform DrawPush {
  uint flags;
  uint dithering;
  uint semi;
  uint textureDepth;
  uint pageBaseX;
  uint pageBaseY;
  uint paletteX;
  uint paletteY;
  uint texelMaskX;
  uint texelMaskY;
  uint texelOffsetX;
  uint texelOffsetY;
  uint texelErrorMask;
  uint flatColor;
  uint checkMask;
  uint forceMask;
  uint counterSlot;
  uint hiScale;
  uint metaOffset;
} pc;

layout(location = 0) flat out uint spanIndex;

void main() {
  uint index = uint(gl_InstanceIndex);
  Span s = spans[index];
  bool right = (gl_VertexIndex & 1) != 0;
  bool bottom = (gl_VertexIndex & 2) != 0;
  int px = right ? s.x + s.width : s.x;
  int py = bottom ? s.y + 1 : s.y;
  float scale = float(max(pc.hiScale, 1u));
  gl_Position = vec4(float(px) / (512.0 * scale) - 1.0, float(py) / (256.0 * scale) - 1.0, 0.0, 1.0);
  spanIndex = index;
}
