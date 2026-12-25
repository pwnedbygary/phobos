//PS1 GPU scanout shader: reproduces the software Scanout::renderLine() full (non-compact) picture into the
//persistent 2812x576 R32_UINT canvas, one fragment per canvas pixel. It draws only pixels software would write
//this frame (fragments outside are discarded, preserving the load-op-loaded previous canvas content).
layout(std430, set = 0, binding = 0) readonly buffer Vram {
  uint vram[];
};

layout(push_constant) uniform ScanPush {
  uint depth;
  uint divider;
  uint displayStartX;
  uint displayStartY;
  uint rangeX1;
  uint rangeX2;
  uint rangeY1;
  uint rangeY2;
  uint pal;
  uint disabled;
  uint field;
  uint interlace;
  uint interleaved;
  uint activeX1;
  uint activeX2;
  uint activeY1;
  uint activeY2;
} pc;

layout(location = 0) out uint outColor;

uint byteAt(int row, uint offset) {
  offset &= 2047u;
  uint word = vram[uint(row & 511) * 1024u + (offset >> 1u)] & 0xffffu;
  return (offset & 1u) != 0u ? ((word >> 8u) & 0xffu) : (word & 0xffu);
}

void main() {
  int x = int(gl_FragCoord.x);
  int y = int(gl_FragCoord.y);
  if(x < 0 || x >= 2812 || y < 0 || y >= 576) discard;

  int signalY;
  if(pc.interlace != 0u) {
    if((y & 1) != int(pc.field)) discard;
    signalY = int(pc.activeY1) + (y - int(pc.field)) / 2;
  } else {
    signalY = int(pc.activeY1) + y / 2;
  }
  if(signalY < int(pc.activeY1) || signalY >= int(pc.activeY2)) discard;
  if(signalY < int(pc.rangeY1) || signalY >= int(pc.rangeY2)) discard;
  if(signalY >= 512) discard;

  int first = max(int(pc.rangeX1), 488);
  int last = pc.pal != 0u ? 3300 : 3288;
  int divider = int(pc.divider);
  if(first >= last || divider <= 0) discard;
  int firstX = first - 488;
  int lastX = last - 488;
  if(x < firstX || x >= lastX) discard;

  int remaining = 0;
  if(int(pc.rangeX2) > int(pc.rangeX1)) remaining = (((int(pc.rangeX2) - int(pc.rangeX1)) / divider) + 2) & ~3;
  if(remaining <= 0) discard;
  int startPixel = int(pc.rangeX1) / divider;
  int sourcePixel = (488 + x) / divider - startPixel;
  if(sourcePixel < 0 || sourcePixel >= remaining) discard;

  int rowIndex = signalY - int(pc.rangeY1);
  int sourceRow = int(pc.displayStartY) +
    (pc.interleaved != 0u ? rowIndex * 2 + int(pc.field) : rowIndex);
  sourceRow &= 511;

  uint pixelBytes = pc.depth == 0u ? 2u : 3u;
  uint sourceX = (pc.displayStartX * 2u + uint(sourcePixel) * pixelBytes) & 2047u;

  uint color;
  if(pc.disabled != 0u) {
    color = pc.depth == 0u ? (1u << 24) : 0u;
  } else if(pc.depth == 0u) {
    uint word = vram[uint(sourceRow) * 1024u + ((sourceX >> 1u) & 1023u)] & 0xffffu;
    color = (1u << 24) | (word & 0x7fffu);
  } else {
    color = byteAt(sourceRow, sourceX)
          | (byteAt(sourceRow, sourceX + 1u) << 8)
          | (byteAt(sourceRow, sourceX + 2u) << 16);
  }
  outColor = color;
}
