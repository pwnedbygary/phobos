//PS1 GPU scanout shader: reproduces the software Scanout::renderLine() full (non-compact)
//picture into the persistent R32_UINT canvas, one fragment per canvas pixel. 15bpp reads the
//authoritative RGBA8 colour attachment; 24bpp FMV reads the raw 16-bit VRAM image. At hiScale>1
//it samples the N-times colour target at the display view's subpixel positions.
layout(set = 0, binding = 0) uniform usampler2D rawImage;
layout(set = 0, binding = 1) uniform sampler2D colorImage;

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

int decode5(float value) {
  return clamp(int(floor(value * 31.0 + 0.2)), 0, 31);
}

uint rawWord(int row, int x) {
  return texelFetch(rawImage, ivec2(x & 1023, row & 511), 0).r & 0xffffu;
}

uint byteAt(int row, uint offset) {
  offset &= 2047u;
  uint word = rawWord(row, int((offset >> 1u) & 1023u));
  return (offset & 1u) != 0u ? ((word >> 8u) & 0xffu) : (word & 0xffu);
}

uint color15(int row, int x) {
  vec4 c = texelFetch(colorImage, ivec2(x & 1023, row & 511), 0);
  uint r5 = uint(decode5(c.r));
  uint g5 = uint(decode5(c.g));
  uint b5 = uint(decode5(c.b));
  return r5 | (g5 << 5u) | (b5 << 10u);
}

uint color15Hi(int row, int x, int subX, int subY, int scale) {
  ivec2 size = ivec2(textureSize(colorImage, 0));
  int hx = ((x * scale + subX) % (1024 * scale) + 1024 * scale) % (1024 * scale);
  int hy = ((row * scale + subY) % (512 * scale) + 512 * scale) % (512 * scale);
  hx = clamp(hx, 0, size.x - 1);
  hy = clamp(hy, 0, size.y - 1);
  vec4 c = texelFetch(colorImage, ivec2(hx, hy), 0);
  uint r5 = uint(decode5(c.r));
  uint g5 = uint(decode5(c.g));
  uint b5 = uint(decode5(c.b));
  return r5 | (g5 << 5u) | (b5 << 10u);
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

    if(pc.disabled != 0u) {
      outColor = pc.depth == 0u ? (1u << 24) : 0u;
      return;
    }
    if(pc.depth == 0u) {
      int vramX = (int(pc.displayStartX) + sourcePixel) & 1023;
      outColor = (1u << 24) | color15(sourceRow, vramX);
    } else {
      uint sourceX = (pc.displayStartX * 2u + uint(sourcePixel) * 3u) & 2047u;
      outColor = byteAt(sourceRow, sourceX)
               | (byteAt(sourceRow, sourceX + 1u) << 8)
               | (byteAt(sourceRow, sourceX + 2u) << 16);
    }
    return;
  }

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
  subX = clamp(subX, 0, scale - 1);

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
    sub = clamp(sub, 0, scale - 1);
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
    sub = clamp(sub, 0, scale - 1);
    sourceYSub = sub;
    int rowIndex = signalY - int(pc.rangeY1);
    sourceRow = int(pc.displayStartY) +
      (pc.interleaved != 0u ? rowIndex * 2 + int(pc.field) : rowIndex);
    sourceRow &= 511;
  }

  if(pc.depth == 0u) {
    int vramX = (int(pc.displayStartX) + srcIndex) & 1023;
    outColor = (1u << 24) | color15Hi(sourceRow, vramX, subX, sourceYSub, scale);
  } else {
    uint sourceX = (pc.displayStartX * 2u + uint(srcIndex) * 3u) & 2047u;
    outColor = byteAt(sourceRow, sourceX)
             | (byteAt(sourceRow, sourceX + 1u) << 8)
             | (byteAt(sourceRow, sourceX + 2u) << 16);
  }
}
