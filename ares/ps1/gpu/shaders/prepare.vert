//High-resolution tile preparation vertex shader (Phase 2b): one 64x32-pixel canonical VRAM tile per instance,
//as a quad over the N-times viewport. The fragment shader copies the tile's canonical 1x pixels into the N-times
//target before a new high-resolution draw blends against or masks with them.
layout(std430, set = 0, binding = 3) readonly buffer Meta {
  uint meta[];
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

void main() {
  uint tile = meta[pc.metaOffset + uint(gl_InstanceIndex)];
  int tx = int(tile & 15u);
  int ty = int((tile >> 4u) & 15u);
  bool right = (gl_VertexIndex & 1) != 0;
  bool bottom = (gl_VertexIndex & 2) != 0;
  float x = float(tx + (right ? 1 : 0)) * 64.0;
  float y = float(ty + (bottom ? 1 : 0)) * 32.0;
  gl_Position = vec4(x / 512.0 - 1.0, y / 256.0 - 1.0, 0.0, 1.0);
}
