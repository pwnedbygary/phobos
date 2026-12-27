//Direct swapchain present pass: samples the hardware colour attachment for 15bpp (including the
//N-times hi-res target) and the raw 16-bit VRAM image for 24bpp FMV. Maps the PS1 display view
//directly into the 4:3 destination rectangle computed by buildPresentParams().
layout(set = 0, binding = 0) uniform sampler2D colorImage;
layout(set = 0, binding = 1) uniform usampler2D rawImage;

layout(push_constant) uniform PresentPush {
  uint dstX;
  uint dstY;
  uint dstWidth;
  uint dstHeight;
  uint extentWidth;
  uint extentHeight;
  uint srcWidth;
  uint srcHeight;
  uint depth;
  uint divider;
  uint displayStartX;
  uint displayStartY;
  uint rangeX1;
  uint rangeY1;
  uint rangeX2;
  uint rangeY2;
  uint pal;
  uint disabled;
  uint field;
  uint interlace;
  uint interleaved;
  uint activeX1;
  uint activeY1;
  uint activeY2;
  uint viewX1;
  uint viewX2;
  uint viewY1;
  uint viewY2;
  uint hiScale;
  uint pad;
} pc;

layout(location = 0) out vec4 outColor;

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

vec4 fromRgb24(uint color) {
  return vec4(float(color & 0xffu) / 255.0,
              float((color >> 8u) & 0xffu) / 255.0,
              float((color >> 16u) & 0xffu) / 255.0, 1.0);
}

vec4 from15(uint c5) {
  uint r5 = c5 & 31u;
  uint g5 = (c5 >> 5u) & 31u;
  uint b5 = (c5 >> 10u) & 31u;
  uint r = (r5 << 3u) | (r5 >> 2u);
  uint g = (g5 << 3u) | (g5 >> 2u);
  uint b = (b5 << 3u) | (b5 >> 2u);
  return vec4(float(r) / 255.0, float(g) / 255.0, float(b) / 255.0, 1.0);
}

uint color15(int row, int x) {
  vec4 c = texelFetch(colorImage, ivec2(x & 1023, row & 511), 0);
  uint r5 = uint(decode5(c.r));
  uint g5 = uint(decode5(c.g));
  uint b5 = uint(decode5(c.b));
  return r5 | (g5 << 5u) | (b5 << 10u);
}

//Filtered high-resolution resolve: sample the Nx colour target with hardware bilinear filtering
//(linearSampler, REPEAT) at a texel-centre coordinate [p] strictly clamped inside the display
//rect [minX, maxX] x [minY, maxY] so adjacent off-screen VRAM never bleeds into border pixels.
vec4 sampleHiColor(vec2 p, vec2 texSize, float minX, float maxX, float minY, float maxY) {
  p.x = clamp(p.x, minX, maxX);
  p.y = clamp(p.y, minY, maxY);
  return textureLod(colorImage, p / texSize, 0.0);
}

void main() {
  float extentW = float(pc.extentWidth);
  float extentH = float(pc.extentHeight);
  if(extentW <= 0.0 || extentH <= 0.0) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
  vec2 frag = gl_FragCoord.xy;
  float dstX = float(pc.dstX), dstY = float(pc.dstY);
  float dstW = float(pc.dstWidth), dstH = float(pc.dstHeight);
  if(dstW <= 0.0 || dstH <= 0.0 ||
     frag.x < dstX || frag.y < dstY || frag.x >= dstX + dstW || frag.y >= dstY + dstH) {
    outColor = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  float nx = (frag.x - dstX) / dstW;
  float ny = (frag.y - dstY) / dstH;
  int srcW = int(pc.srcWidth);
  int srcH = int(pc.srcHeight);
  if(srcW <= 0 || srcH <= 0) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
  int ox = clamp(int(floor(nx * float(srcW))), 0, srcW - 1);
  int oy = clamp(int(floor(ny * float(srcH))), 0, srcH - 1);
  int divider = int(pc.divider);
  if(divider <= 0) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
  int startPixel = int(pc.rangeX1) / divider;

  if(pc.hiScale <= 1u) {
    int hclock = int(pc.viewX1) + ox;
    int sourcePixel = hclock / divider - startPixel;
    int remaining = (((int(pc.rangeX2) - int(pc.rangeX1)) / divider) + 2) & ~3;
    if(sourcePixel < 0 || sourcePixel >= remaining) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
    int yCanvas = (int(pc.viewY1) - int(pc.activeY1)) * 2 + oy;
    int signalY;
    int field = 0;
    if(pc.interlace != 0u) {
      //Weave both fields from VRAM: a fresh swapchain image has no previous field to retain,
      //so every output row must be sampled directly instead of blacking out the inactive field.
      field = yCanvas & 1;
      signalY = int(pc.activeY1) + (yCanvas - field) / 2;
    } else {
      signalY = int(pc.activeY1) + yCanvas / 2;
    }
    if(signalY < int(pc.rangeY1) || signalY >= int(pc.rangeY2) || signalY >= 512 ||
       signalY < int(pc.activeY1) || signalY >= int(pc.activeY2)) {
      outColor = vec4(0.0, 0.0, 0.0, 1.0);
      return;
    }
    if(pc.disabled != 0u) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
    int rowIndex = signalY - int(pc.rangeY1);
    int sourceRow = int(pc.displayStartY) +
      (pc.interleaved != 0u ? rowIndex * 2 + field : rowIndex);
    sourceRow &= 511;
    if(pc.depth == 0u) {
      int vramX = (int(pc.displayStartX) + sourcePixel) & 1023;
      if((pc.pad & 1u) != 0u) {
        //Filtered 1x display target: already smooth 8-bit RGB (canonical 5-bit for unfiltered primitives).
        vec4 c = texelFetch(colorImage, ivec2(vramX, sourceRow), 0);
        outColor = vec4(c.rgb, 1.0);
      } else {
        //Bit-exact canonical 1x nearest path: preserve the exact 5-bit expansion.
        outColor = from15(color15(sourceRow, vramX));
      }
    } else {
      uint sourceX = (pc.displayStartX * 2u + uint(sourcePixel) * 3u) & 2047u;
      uint color = byteAt(sourceRow, sourceX)
                 | (byteAt(sourceRow, sourceX + 1u) << 8)
                 | (byteAt(sourceRow, sourceX + 2u) << 16);
      outColor = fromRgb24(color);
    }
    return;
  }

  int scale = int(pc.hiScale);
  int firstX = int(pc.viewX1);
  int lastX = int(pc.viewX2);
  int viewLines = int(pc.viewY2) - int(pc.viewY1);
  if(pc.disabled != 0u || firstX >= lastX || viewLines <= 0) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
  int remaining = (((int(pc.rangeX2) - int(pc.rangeX1)) / divider) + 2) & ~3;
  //Keep the existing 1x texel-grid validity mask (black border outside the view/display range).
  int x = ox;
  int y = oy;
  float hclockOld = float(firstX) + (float(x) + 0.5) * float(lastX - firstX) / float(srcW);
  float srcRealOld = hclockOld / float(divider) - float(startPixel);
  int srcIndexOld = int(floor(srcRealOld));
  if(srcIndexOld < 0 || srcIndexOld >= remaining) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
  int sourceRow;
  if(pc.interlace != 0u) {
    //Weave every interlaced native row from VRAM rather than dropping the inactive field.
    float nativeReal = (float(y) + 0.5) / float(scale);
    int nativeRow = int(floor(nativeReal));
    int field = nativeRow & 1;
    int lineIndex = nativeRow >> 1;
    if(lineIndex < 0 || lineIndex >= viewLines) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
    int signalY = int(pc.viewY1) + lineIndex;
    if(signalY < int(pc.rangeY1) || signalY >= int(pc.rangeY2) || signalY >= 512) {
      outColor = vec4(0.0, 0.0, 0.0, 1.0);
      return;
    }
    int rowIndex = signalY - int(pc.rangeY1);
    sourceRow = int(pc.displayStartY) +
      (pc.interleaved != 0u ? rowIndex * 2 + field : rowIndex);
    sourceRow &= 511;
  } else {
    float lineReal = (float(y) + 0.5) / float(scale);
    int lineIndex = int(floor(lineReal));
    if(lineIndex < 0 || lineIndex >= viewLines) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
    int signalY = int(pc.viewY1) + lineIndex;
    if(signalY < int(pc.rangeY1) || signalY >= int(pc.rangeY2) || signalY >= 512) {
      outColor = vec4(0.0, 0.0, 0.0, 1.0);
      return;
    }
    int rowIndex = signalY - int(pc.rangeY1);
    sourceRow = int(pc.displayStartY) +
      (pc.interleaved != 0u ? rowIndex * 2 + int(pc.field) : rowIndex);
    sourceRow &= 511;
  }
  if(pc.depth != 0u) {
    //24bpp FMV always scans the canonical 1x VRAM (rawImage): keep byte addressing exact.
    uint sourceX = (pc.displayStartX * 2u + uint(srcIndexOld) * 3u) & 2047u;
    uint color = byteAt(sourceRow, sourceX)
               | (byteAt(sourceRow, sourceX + 1u) << 8)
               | (byteAt(sourceRow, sourceX + 2u) << 16);
    outColor = fromRgb24(color);
    return;
  }

  //15bpp at internal scale > 1: filtered resolve from the Nx colour target.
  float fscale = float(scale);
  float hclock = float(firstX) + nx * float(lastX - firstX);
  float srcReal = hclock / float(divider) - float(startPixel);
  float centerX = (float(pc.displayStartX) + srcReal) * fscale;

  int viewY1 = int(pc.viewY1);
  int rangeY1 = int(pc.rangeY1);
  bool interlace = pc.interlace != 0u;
  bool interleaved = pc.interleaved != 0u;
  int baseNativeY = int(pc.displayStartY) +
    ((interlace && interleaved) ? 2 * (viewY1 - rangeY1) : (viewY1 - rangeY1));
  int baseY = baseNativeY * scale;
  float sy = ny * float(srcH);
  float centerY;
  if(interlace && !interleaved) {
    float nativeReal = sy / fscale;
    int nativeRow = int(floor(nativeReal));
    int lineIndex = nativeRow >> 1;
    centerY = float(baseY) + float(lineIndex) * fscale + (sy - float(nativeRow) * fscale);
  } else {
    centerY = float(baseY) + sy;
  }

  //Strict display-rect clamp in unwrapped Nx target texels: [allowX0, allowX1) x
  //[allowY0, allowY1), with bilinear sample points kept at texel centres inside it.
  float viewBaseX = (float(pc.displayStartX) + float(firstX) / float(divider) - float(startPixel)) * fscale;
  int srcX0 = int(floor(viewBaseX + 0.5));
  int srcX1 = srcX0 + srcW;
  int dispX0 = int(pc.displayStartX) * scale;
  int dispX1 = (int(pc.displayStartX) + remaining) * scale;
  int allowX0 = max(srcX0, dispX0);
  int allowX1 = min(srcX1, dispX1);
  int lineMin = max(0, rangeY1 - viewY1);
  int lineMaxExcl = min(viewLines, min(int(pc.rangeY2), 512) - viewY1);
  int rowsPerLine = (interlace && interleaved) ? 2 * scale : scale;
  int allowY0 = baseY + lineMin * rowsPerLine;
  int allowY1 = baseY + lineMaxExcl * rowsPerLine;
  if(allowX1 <= allowX0 || allowY1 <= allowY0) { outColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
  float minEdgeX = float(allowX0) + 0.5;
  float maxEdgeX = float(allowX1) - 0.5;
  float minEdgeY = float(allowY0) + 0.5;
  float maxEdgeY = float(allowY1) - 0.5;

  //Per-output-pixel footprint in Nx texels. When downsampling, a 2x2 box-equivalent pair of
  //bilinear taps per axis (offset d = 1 - 1/foot) reproduces the box filter's centre/neighbour
  //weights; when upsampling, a single bilinear tap at the continuous coordinate.
  float footX = abs(float(lastX - firstX) * fscale / (float(divider) * float(pc.dstWidth)));
  //Non-interleaved interlace pairs two native rows per displayed line: account for the paired
  //rows in the vertical footprint so the resolve does not over-blur vertically.
  float footY = abs(float(srcH) / (float(pc.dstHeight) * ((interlace && !interleaved) ? 2.0 : 1.0)));
  float offX = footX > 1.0 ? 1.0 - 1.0 / footX : 0.0;
  float offY = footY > 1.0 ? 1.0 - 1.0 / footY : 0.0;
  vec2 texWH = vec2(textureSize(colorImage, 0));
  vec4 c;
  if(offX > 0.0 || offY > 0.0) {
    c = sampleHiColor(vec2(centerX - offX, centerY - offY), texWH, minEdgeX, maxEdgeX, minEdgeY, maxEdgeY)
      + sampleHiColor(vec2(centerX + offX, centerY - offY), texWH, minEdgeX, maxEdgeX, minEdgeY, maxEdgeY)
      + sampleHiColor(vec2(centerX - offX, centerY + offY), texWH, minEdgeX, maxEdgeX, minEdgeY, maxEdgeY)
      + sampleHiColor(vec2(centerX + offX, centerY + offY), texWH, minEdgeX, maxEdgeX, minEdgeY, maxEdgeY);
    c *= 0.25;
  } else {
    c = sampleHiColor(vec2(centerX, centerY), texWH, minEdgeX, maxEdgeX, minEdgeY, maxEdgeY);
  }
  //At N>1 (or with the filtered target active) output the smooth 8-bit RGB directly instead of
  //re-quantising through the 5-bit PS1 decode, so bilinear/aniso gradients and AA edges stay smooth.
  outColor = vec4(c.rgb, 1.0);
}
