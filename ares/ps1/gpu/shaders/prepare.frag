//High-resolution tile preparation fragment shader (Phase 2b): copies canonical 1x VRAM into the N-times target,
//nearest upscaled by the internal scale.
layout(std430, set = 0, binding = 1) readonly buffer Vram {
  uint vram[];
};

layout(r32ui, set = 0, binding = 5) uniform uimage2D hiRes;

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

layout(location = 0) out vec4 unusedOutput;

void main() {
  int scale = int(max(pc.hiScale, 1u));
  int hx = int(gl_FragCoord.x);
  int hy = int(gl_FragCoord.y);
  int x = hx / scale;
  int y = hy / scale;
  uint word = vram[(uint(y) & 511u) * 1024u + (uint(x) & 1023u)] & 0xffffu;
  imageStore(hiRes, ivec2(hx, hy), uvec4(word));
}
