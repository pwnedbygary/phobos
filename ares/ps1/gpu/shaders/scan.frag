//PS1 GPU scanout shader: reproduces the software Scanout::renderLine() full (non-compact) picture into the
//persistent R32_UINT canvas, one fragment per canvas pixel. At hiScale<=1 it draws the exact 1x canvas (2812x576,
//fragments outside are discarded, preserving the load-op-loaded previous canvas content). At hiScale>1 it renders
//the view rectangle at N-times display resolution, compositing high-resolution-owned tiles from the N-times target
//with canonical 1x VRAM (and always canonical VRAM in 24bpp mode).
layout(std430, set = 0, binding = 0) readonly buffer Vram {
  uint vram[];
};

layout(r32ui, set = 0, binding = 1) readonly uniform uimage2D hiRes;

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
  uint hiScale;
  uint hiOutWidth;
  uint hiOutHeight;
  uint viewX1;
  uint viewX2;
  uint viewY1;
  uint viewY2;
  uint tileBits[8];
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
  if(pc.hiScale <= 1u) {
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
    return;
  }

  //High-resolution display output: the view rectangle at N-times the PS1 pixel grid.
  int scale = int(pc.hiScale);
  int outW = int(pc.hiOutWidth);
  int outH = int(pc.hiOutHeight);
  if(outW <= 0 || outH <= 0) discard;
  uint blank = pc.depth == 0u ? (1u << 24) : 0u;
  if(pc.disabled != 0u) { outColor = blank; return; }
  int divider = int(pc.divider);
  if(divider <= 0) discard;
  int firstX = int(pc.viewX1);
  int lastX = int(pc.viewX2);
  int viewLines = int(pc.viewY2) - int(pc.viewY1);
  if(firstX >= lastX || viewLines <= 0) { outColor = blank; return; }

  float hclock = float(firstX) + (float(x) + 0.5) * float(lastX - firstX) / float(outW);
  int startPixel = int(pc.rangeX1) / divider;
  float srcReal = hclock / float(divider) - float(startPixel);
  int srcIndex = int(floor(srcReal));
  int remaining = (((int(pc.rangeX2) - int(pc.rangeX1)) / divider) + 2) & ~3;
  if(srcIndex < 0 || srcIndex >= remaining) { outColor = blank; return; }
  float frac = srcReal - float(srcIndex);
  if(frac < 0.0) frac = 0.0;
  int subX = int(floor(frac * float(scale)));
  if(subX < 0) subX = 0;
  if(subX >= scale) subX = scale - 1;

  int sourceRow;
  int sourceYSub;
  if(pc.interlace != 0u) {
    float nativeReal = (float(y) + 0.5) / float(scale);
    int nativeRow = int(floor(nativeReal));
    int field = nativeRow & 1;
    if(field != int(pc.field)) discard;
    int lineIndex = nativeRow >> 1;
    if(lineIndex < 0 || lineIndex >= viewLines) { outColor = blank; return; }
    int signalY = int(pc.viewY1) + lineIndex;
    if(signalY < int(pc.rangeY1) || signalY >= int(pc.rangeY2) || signalY >= 512) {
      outColor = blank;
      return;
    }
    float fracV = nativeReal - float(nativeRow);
    int sub = int(floor(fracV * float(scale)));
    if(sub < 0) sub = 0;
    if(sub >= scale) sub = scale - 1;
    sourceYSub = sub;
    int rowIndex = signalY - int(pc.rangeY1);
    sourceRow = int(pc.displayStartY) +
      (pc.interleaved != 0u ? rowIndex * 2 + int(pc.field) : rowIndex);
    sourceRow &= 511;
  } else {
    float lineReal = (float(y) + 0.5) / float(scale);
    int lineIndex = int(floor(lineReal));
    if(lineIndex < 0 || lineIndex >= viewLines) { outColor = blank; return; }
    int signalY = int(pc.viewY1) + lineIndex;
    if(signalY < int(pc.rangeY1) || signalY >= int(pc.rangeY2) || signalY >= 512) {
      outColor = blank;
      return;
    }
    float fracV = lineReal - float(lineIndex);
    int sub = int(floor(fracV * float(scale)));
    if(sub < 0) sub = 0;
    if(sub >= scale) sub = scale - 1;
    sourceYSub = sub;
    int rowIndex = signalY - int(pc.rangeY1);
    sourceRow = int(pc.displayStartY) +
      (pc.interleaved != 0u ? rowIndex * 2 + int(pc.field) : rowIndex);
    sourceRow &= 511;
  }

  uint color;
  if(pc.depth == 0u) {
    int vramX = (int(pc.displayStartX) + srcIndex) & 1023;
    uint tileIndex = uint(((sourceRow >> 5) & 15) * 16 + ((vramX >> 6) & 15));
    bool owned = ((pc.tileBits[tileIndex >> 5u] >> (tileIndex & 31u)) & 1u) != 0u;
    if(owned) {
      int hx = (vramX * scale + subX) % (1024 * scale);
      int hy = (sourceRow * scale + sourceYSub) % (512 * scale);
      uint word = imageLoad(hiRes, ivec2(hx, hy)).r & 0xffffu;
      color = (1u << 24) | (word & 0x7fffu);
    } else {
      uint word = vram[uint(sourceRow) * 1024u + uint(vramX)] & 0xffffu;
      color = (1u << 24) | (word & 0x7fffu);
    }
  } else {
    //24bpp display modes always scan canonical 1x VRAM directly (zero hi-res/FMV corruption).
    uint sourceX = (pc.displayStartX * 2u + uint(srcIndex) * 3u) & 2047u;
    color = byteAt(sourceRow, sourceX)
          | (byteAt(sourceRow, sourceX + 1u) << 8)
          | (byteAt(sourceRow, sourceX + 2u) << 16);
  }
  outColor = color;
}
