//Optional PS1 display-space bilinear/anisotropic filtered colour output (Track 7).
//Additive companion to draw.frag: attachment 0 is the exact canonical nearest PS1 5-bit result
//(verbatim draw.frag math, preserving exact 1x VRAM/RTT/save states), attachment 1 is smooth
//8-bit RGB filtered in the PS1 texture domain (CLUT/15bpp aware, UV-bounds clamped, skipping
//zero-transparent texels, binary STP/mask taken from the nearest centre tap).
layout(set = 0, binding = 0) uniform usampler2D rawImage;

layout(push_constant) uniform DrawPush {
  uint targetScale;
  uint hiMode;
  uint passFilter;
  uint filterParams;   //bits 0..1 mode (0 nearest,1 bilinear,2 bilinear 3D only), bits 4..8 anisotropy cap
  float canvasW;
  float canvasH;
} pc;

layout(constant_id = 0) const uint SPEC_FILTER_MODE = 1u;  //0 passthrough, 1 bilinear, 2 bilinear 3D only
layout(constant_id = 1) const uint SPEC_ANISO_CAP = 1u;    //1, 2, 4, 8, or 16

layout(location = 0) flat in ivec4 vState;
layout(location = 1) flat in ivec4 vColorBase;
layout(location = 2) flat in ivec4 vColorDelta;
layout(location = 3) flat in ivec4 vColorDelta2;
layout(location = 4) flat in ivec4 vUvBase;
layout(location = 5) flat in ivec4 vUvDelta;
layout(location = 6) flat in ivec4 vTex0;
layout(location = 7) flat in ivec4 vTex1;
layout(location = 8) flat in ivec4 vTex2;
layout(location = 9) flat in ivec4 vPart0;
layout(location = 10) flat in ivec4 vPart1;
layout(location = 11) flat in ivec4 vPart2;
layout(location = 12) flat in ivec4 vTri0;
layout(location = 13) flat in ivec2 vTri1;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outFiltered;

const uint F_TEXTURE = 1u << 0u;
const uint F_RAW = 1u << 1u;
const uint F_SHADE = 1u << 2u;
const uint F_DITHER = 1u << 3u;
const uint F_RECT = 1u << 4u;
const uint F_ALPHA = 1u << 5u;
const uint F_FORCE = 1u << 6u;
const uint F_ERROR = 1u << 11u;
const uint F_FILL = 1u << 12u;
const uint F_INTERLACE = 1u << 13u;
const uint F_COPY = 1u << 14u;

const int ditherTable[16] = int[16](
  -4,  0, -3,  1,
   2, -2,  3, -1,
  -3,  1, -4,  0,
   3, -1,  2, -2
);

struct S64 {
  int hi;
  uint lo;
};

S64 mulS64(int a, int b) {
  int msb;
  int lsb;
  imulExtended(a, b, msb, lsb);
  return S64(msb, uint(lsb));
}

S64 addS64(S64 a, S64 b) {
  uint lo = a.lo + b.lo;
  int carry = int(lo < a.lo);
  return S64(a.hi + b.hi + carry, lo);
}

S64 subpixelS64(int deltaX, int deltaY, int subX, int subY, int scale) {
  if(subX == 0 && subY == 0) return S64(0, 0u);
  int value = int(floor((float(deltaX) * float(subX) + float(deltaY) * float(subY)) / float(scale)));
  return S64(value < 0 ? -1 : 0, uint(value));
}

int arshift64(S64 value, int shift) {
  uint lo = (value.lo >> uint(shift)) | (uint(value.hi) << uint(32 - shift));
  return int(lo);
}

int clamp8(int value) {
  return value < 0 ? 0 : (value > 255 ? 255 : value);
}

bool partCovers(int rawX, int rawY, int rowPacked, int leftX0, int leftStep, int rightX0, int rightStep) {
  int lo = (int(uint(rowPacked) << 16u) >> 16);
  int hi = rowPacked >> 16;
  if(rawY < lo || rawY >= hi) return false;
  int dy = rawY - lo;
  int left = leftX0 + leftStep * dy;
  int right = rightX0 + rightStep * dy;
  if(left >= right) return false;
  int xs = left >> 20;
  int xe = right >> 20;
  return rawX >= xs && rawX < xe;
}

float edgeFn(float ax, float ay, float bx, float by, float px, float py) {
  return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

bool topLeft(float ax, float ay, float bx, float by, float e) {
  if(e > 0.0) return true;
  if(e < 0.0) return false;
  float dx = bx - ax, dy = by - ay;
  return dy < 0.0 || (dy == 0.0 && dx > 0.0);
}

bool insideHiTriangle(float px, float py, float x0, float y0, float x1, float y1, float x2, float y2) {
  float area = edgeFn(x0, y0, x1, y1, x2, y2);
  if(area == 0.0) return false;
  if(area < 0.0) {
    float tx = x1, ty = y1;
    x1 = x2; y1 = y2;
    x2 = tx; y2 = ty;
  }
  float e0 = edgeFn(x0, y0, x1, y1, px, py);
  float e1 = edgeFn(x1, y1, x2, y2, px, py);
  float e2 = edgeFn(x2, y2, x0, y0, px, py);
  return topLeft(x0, y0, x1, y1, e0) && topLeft(x1, y1, x2, y2, e1) && topLeft(x2, y2, x0, y0, e2);
}

int decode5(float value) {
  return clamp(int(floor(value * 31.0 + 0.2)), 0, 31);
}

struct TexParams {
  int pageX;
  int pageY;
  int paletteX;
  int paletteY;
  int maskX;
  int maskY;
  int wOffsetX;
  int wOffsetY;
  int depth;
};

struct TapCache {
  int centerU;
  int centerV;
  int lastWordX;
  int lastRowY;
  uint lastWord;
  int lastClutIdx;
  uint lastClutPixel;
};

//Fetch one logical texture tap for filtering. Bounds are checked in the unwrapped parameter
//space BEFORE the 8-bit wrap and PS1 texture window; pixel == 0 (fully transparent black) is
//invalid so it contributes no weight (no dark transparency fringes).
bool fetchTapRGB(int tx, int ty, int minU, int maxU, int minV, int maxV,
                 TexParams tp, inout TapCache tc, vec3 centerRGB8, vec3 centerRGBMod,
                 out vec3 rgb8, out vec3 rgbMod) {
  rgb8 = vec3(0.0);
  rgbMod = vec3(0.0);
  if(tx < minU || tx > maxU || ty < minV || ty > maxV) return false;
  if(tx == tc.centerU && ty == tc.centerV) {
    rgb8 = centerRGB8;
    rgbMod = centerRGBMod;
    return true;
  }

  int txx = tx & 0xff;
  int tyy = ((ty & 0xff) & tp.maskY) | tp.wOffsetY;
  tyy &= 0xff;
  txx = (txx & tp.maskX | tp.wOffsetX) & 0xff;

  uint pixel = 0u;
  if(tp.depth == 0) {
    int byteX = ((txx >> 1) + (tp.pageX << 1)) & 2047;
    int rowY = tyy + tp.pageY;
    uint word = 0x7fffu;
    if(rowY < 512) {
      int wordX = (byteX >> 1) & 1023;
      if(wordX == tc.lastWordX && rowY == tc.lastRowY) {
        word = tc.lastWord;
      } else {
        word = texelFetch(rawImage, ivec2(wordX, rowY & 511), 0).r & 0xffffu;
        tc.lastWordX = wordX;
        tc.lastRowY = rowY;
        tc.lastWord = word;
      }
    }
    uint index = (word >> uint((byteX & 1) * 8) >> uint((txx & 1) * 4)) & 15u;
    if(int(index) == tc.lastClutIdx) {
      pixel = tc.lastClutPixel;
    } else {
      pixel = texelFetch(rawImage, ivec2((tp.paletteX + int(index)) & 1023, tp.paletteY & 511), 0).r & 0xffffu;
      tc.lastClutIdx = int(index);
      tc.lastClutPixel = pixel;
    }
  } else if(tp.depth == 1) {
    int byteX = (txx + (tp.pageX << 1)) & 2047;
    int rowY = tyy + tp.pageY;
    uint word = 0x7fffu;
    if(rowY < 512) {
      int wordX = (byteX >> 1) & 1023;
      if(wordX == tc.lastWordX && rowY == tc.lastRowY) {
        word = tc.lastWord;
      } else {
        word = texelFetch(rawImage, ivec2(wordX, rowY & 511), 0).r & 0xffffu;
        tc.lastWordX = wordX;
        tc.lastRowY = rowY;
        tc.lastWord = word;
      }
    }
    uint index = (word >> uint((byteX & 1) * 8)) & 255u;
    if(int(index) == tc.lastClutIdx) {
      pixel = tc.lastClutPixel;
    } else {
      pixel = texelFetch(rawImage, ivec2((tp.paletteX + int(index)) & 1023, tp.paletteY & 511), 0).r & 0xffffu;
      tc.lastClutIdx = int(index);
      tc.lastClutPixel = pixel;
    }
  } else {
    int byteX = ((txx + tp.pageX) << 1) & 2047;
    int rowY = tyy + tp.pageY;
    if(rowY < 512) {
      int wordX = (byteX >> 1) & 1023;
      if(wordX == tc.lastWordX && rowY == tc.lastRowY) {
        pixel = tc.lastWord;
      } else {
        pixel = texelFetch(rawImage, ivec2(wordX, rowY & 511), 0).r & 0xffffu;
        tc.lastWordX = wordX;
        tc.lastRowY = rowY;
        tc.lastWord = pixel;
      }
    } else {
      pixel = 0x7fffu;
    }
  }
  if(pixel == 0u) return false;
  int r5 = int(pixel & 31u);
  int g5 = int((pixel >> 5u) & 31u);
  int b5 = int((pixel >> 10u) & 31u);
  rgb8 = vec3(float((r5 << 3) | (r5 >> 2)),
              float((g5 << 3) | (g5 >> 2)),
              float((b5 << 3) | (b5 >> 2)));
  //Canonical PS1 modulation multiplies by c5 * 8 (0..248), not the expanded 0..255 raw level.
  rgbMod = vec3(float(r5 << 3), float(g5 << 3), float(b5 << 3));
  return true;
}

//Bilinear sample in PS1 UV parameter space (integer UV selects a texel; texel centres are at
//i + 0.5). Accumulates RGB*weight for valid taps only; totalWeight carries the sum of valid
//weights scaled by baseWeight so callers can renormalise.
void sampleBilinear(vec2 uv, int minU, int maxU, int minV, int maxV, float baseWeight,
                    TexParams tp, inout TapCache tc, vec3 centerRGB8, vec3 centerRGBMod,
                    inout vec3 accum, inout vec3 accumMod, inout float totalWeight) {
  //uv uses the shader's texel-centre space: texel i has its centre at uv = i + 0.5.
  vec2 center = uv - vec2(0.5);
  float fx = floor(center.x);
  float fy = floor(center.y);
  int x0 = int(fx);
  int y0 = int(fy);
  float tx = center.x - fx;
  float ty = center.y - fy;
  float tx0 = 1.0 - tx;
  float ty0 = 1.0 - ty;
  vec3 tap;
  vec3 tapMod;
  float weight = tx0 * ty0 * baseWeight;
  if(weight > 0.0 && fetchTapRGB(x0, y0, minU, maxU, minV, maxV, tp, tc, centerRGB8, centerRGBMod, tap, tapMod)) {
    accum += tap * weight;
    accumMod += tapMod * weight;
    totalWeight += weight;
  }
  weight = tx * ty0 * baseWeight;
  if(weight > 0.0 && fetchTapRGB(x0 + 1, y0, minU, maxU, minV, maxV, tp, tc, centerRGB8, centerRGBMod, tap, tapMod)) {
    accum += tap * weight;
    accumMod += tapMod * weight;
    totalWeight += weight;
  }
  weight = tx0 * ty * baseWeight;
  if(weight > 0.0 && fetchTapRGB(x0, y0 + 1, minU, maxU, minV, maxV, tp, tc, centerRGB8, centerRGBMod, tap, tapMod)) {
    accum += tap * weight;
    accumMod += tapMod * weight;
    totalWeight += weight;
  }
  weight = tx * ty * baseWeight;
  if(weight > 0.0 && fetchTapRGB(x0 + 1, y0 + 1, minU, maxU, minV, maxV, tp, tc, centerRGB8, centerRGBMod, tap, tapMod)) {
    accum += tap * weight;
    accumMod += tapMod * weight;
    totalWeight += weight;
  }
}

//Lean zero-cache tap fetch used when SPEC_ANISO_CAP > 1u to avoid holding TapCache's
//extra live scalar registers across the multi-tap anisotropic loop on mobile GPUs.
bool fetchTapRGBDirect(int tx, int ty, int minU, int maxU, int minV, int maxV,
                       TexParams tp, out vec3 rgb8, out vec3 rgbMod) {
  rgb8 = vec3(0.0);
  rgbMod = vec3(0.0);
  if(tx < minU || tx > maxU || ty < minV || ty > maxV) return false;

  int txx = tx & 0xff;
  int tyy = ((ty & 0xff) & tp.maskY) | tp.wOffsetY;
  tyy &= 0xff;
  txx = (txx & tp.maskX | tp.wOffsetX) & 0xff;

  uint pixel = 0u;
  if(tp.depth == 0) {
    int byteX = ((txx >> 1) + (tp.pageX << 1)) & 2047;
    int rowY = tyy + tp.pageY;
    uint word = 0x7fffu;
    if(rowY < 512) word = texelFetch(rawImage, ivec2((byteX >> 1) & 1023, rowY & 511), 0).r & 0xffffu;
    uint index = (word >> uint((byteX & 1) * 8) >> uint((txx & 1) * 4)) & 15u;
    pixel = texelFetch(rawImage, ivec2((tp.paletteX + int(index)) & 1023, tp.paletteY & 511), 0).r & 0xffffu;
  } else if(tp.depth == 1) {
    int byteX = (txx + (tp.pageX << 1)) & 2047;
    int rowY = tyy + tp.pageY;
    uint word = 0x7fffu;
    if(rowY < 512) word = texelFetch(rawImage, ivec2((byteX >> 1) & 1023, rowY & 511), 0).r & 0xffffu;
    uint index = (word >> uint((byteX & 1) * 8)) & 255u;
    pixel = texelFetch(rawImage, ivec2((tp.paletteX + int(index)) & 1023, tp.paletteY & 511), 0).r & 0xffffu;
  } else {
    int byteX = ((txx + tp.pageX) << 1) & 2047;
    int rowY = tyy + tp.pageY;
    if(rowY < 512) pixel = texelFetch(rawImage, ivec2((byteX >> 1) & 1023, rowY & 511), 0).r & 0xffffu;
    else pixel = 0x7fffu;
  }
  if(pixel == 0u) return false;
  int r5 = int(pixel & 31u);
  int g5 = int((pixel >> 5u) & 31u);
  int b5 = int((pixel >> 10u) & 31u);
  rgb8 = vec3(float((r5 << 3) | (r5 >> 2)),
              float((g5 << 3) | (g5 >> 2)),
              float((b5 << 3) | (b5 >> 2)));
  rgbMod = vec3(float(r5 << 3), float(g5 << 3), float(b5 << 3));
  return true;
}

void sampleBilinearDirect(vec2 uv, int minU, int maxU, int minV, int maxV, float baseWeight,
                          TexParams tp, inout vec3 accum, inout vec3 accumMod, inout float totalWeight) {
  vec2 center = uv - vec2(0.5);
  float fx = floor(center.x);
  float fy = floor(center.y);
  int x0 = int(fx);
  int y0 = int(fy);
  float tx = center.x - fx;
  float ty = center.y - fy;
  float tx0 = 1.0 - tx;
  float ty0 = 1.0 - ty;
  vec3 tap;
  vec3 tapMod;
  float weight = tx0 * ty0 * baseWeight;
  if(weight > 0.0 && fetchTapRGBDirect(x0, y0, minU, maxU, minV, maxV, tp, tap, tapMod)) {
    accum += tap * weight;
    accumMod += tapMod * weight;
    totalWeight += weight;
  }
  weight = tx * ty0 * baseWeight;
  if(weight > 0.0 && fetchTapRGBDirect(x0 + 1, y0, minU, maxU, minV, maxV, tp, tap, tapMod)) {
    accum += tap * weight;
    accumMod += tapMod * weight;
    totalWeight += weight;
  }
  weight = tx0 * ty * baseWeight;
  if(weight > 0.0 && fetchTapRGBDirect(x0, y0 + 1, minU, maxU, minV, maxV, tp, tap, tapMod)) {
    accum += tap * weight;
    accumMod += tapMod * weight;
    totalWeight += weight;
  }
  weight = tx * ty * baseWeight;
  if(weight > 0.0 && fetchTapRGBDirect(x0 + 1, y0 + 1, minU, maxU, minV, maxV, tp, tap, tapMod)) {
    accum += tap * weight;
    accumMod += tapMod * weight;
    totalWeight += weight;
  }
}

void main() {
  int pixX = int(floor(gl_FragCoord.x));
  int pixY = int(floor(gl_FragCoord.y));
  bool hi = pc.hiMode != 0u;
  int scale = int(max(pc.targetScale, 1u));
  int rawX = pixX / scale;
  int rawY = pixY / scale;
  int subX = pixX - rawX * scale;
  int subY = pixY - rawY * scale;

  uint flags = uint(vState.x);
  TexParams tp;
  tp.pageX = vTex0.x;
  tp.pageY = vTex0.y;
  tp.paletteX = vTex0.z;
  tp.paletteY = vTex0.w;
  tp.maskX = vTex1.x;
  tp.maskY = vTex1.y;
  tp.wOffsetX = vTex1.z;
  tp.wOffsetY = vTex1.w;
  tp.depth = int((flags >> 9u) & 3u);
  int flatColor = vState.y;
  int baseX = vState.z;
  int baseY = vState.w;

  int offsetX = vColorBase.w;
  int offsetY = vColorDelta2.z;

  if((flags & (F_RECT | F_FILL | F_COPY)) == 0u) {
    if(!hi) {
      int checkX = rawX - offsetX;
      int checkY = rawY - offsetY;
      bool covered = partCovers(checkX, checkY, vPart0.x, vPart0.y, vPart0.z, vPart0.w, vPart1.x) ||
                     partCovers(checkX, checkY, vPart1.y, vPart1.z, vPart1.w, vPart2.x, vPart2.y);
      if(!covered) discard;
    } else if(subX == 0 && subY == 0) {
      int checkX = rawX - offsetX;
      int checkY = rawY - offsetY;
      bool covered = partCovers(checkX, checkY, vPart0.x, vPart0.y, vPart0.z, vPart0.w, vPart1.x) ||
                     partCovers(checkX, checkY, vPart1.y, vPart1.z, vPart1.w, vPart2.x, vPart2.y);
      if(!covered) discard;
    } else {
      float s = float(scale);
      float x0 = float(vTri0.x + offsetX) * s, y0 = float(vTri0.y + offsetY) * s;
      float x1 = float(vTri0.z + offsetX) * s, y1 = float(vTri0.w + offsetY) * s;
      float x2 = float(vTri1.x + offsetX) * s, y2 = float(vTri1.y + offsetY) * s;
      if(!insideHiTriangle(float(pixX) + 0.5, float(pixY) + 0.5, x0, y0, x1, y1, x2, y2)) discard;
    }
  }

  if((flags & F_INTERLACE) != 0u) {
    if((rawY & 1) == (vTex2.y & 1)) discard;
  }

  if((flags & F_FILL) != 0u) {
    ivec3 c5 = ivec3((flatColor >> 0) & 0xff, (flatColor >> 8) & 0xff, (flatColor >> 16) & 0xff) >> 3;
    outColor = vec4(float(c5.r) / 31.0, float(c5.g) / 31.0, float(c5.b) / 31.0, 0.0);
    outFiltered = outColor;
    return;
  }

  if((flags & F_COPY) != 0u) {
    int sx = (vUvBase.x + rawX - baseX) & 1023;
    int sy = (vUvBase.y + rawY - baseY) & 511;
    uint word = texelFetch(rawImage, ivec2(sx, sy), 0).r & 0xffffu;
    bool sourceMask = ((word >> 15u) & 1u) != 0u;
    bool maskBit = sourceMask || ((flags & F_FORCE) != 0u);
    if(pc.passFilter == 1u && maskBit) discard;
    if(pc.passFilter == 2u && !maskBit) discard;
    int r5 = int(word & 31u);
    int g5 = int((word >> 5u) & 31u);
    int b5 = int((word >> 10u) & 31u);
    outColor = vec4(float(r5) / 31.0, float(g5) / 31.0, float(b5) / 31.0, maskBit ? 1.0 : 0.0);
    outFiltered = outColor;
    return;
  }

  bool textured = (flags & F_TEXTURE) != 0u;
  bool shaded = (flags & F_SHADE) != 0u;
  bool raw = (flags & F_RAW) != 0u;
  bool alpha = (flags & F_ALPHA) != 0u;
  bool forceMask = (flags & F_FORCE) != 0u;
  int semi = int((flags >> 7u) & 3u);
  int depth = tp.depth;
  bool rect = (flags & F_RECT) != 0u;

  ivec3 rgb8;
  if(shaded) {
    S64 rgb = S64(vColorBase.x < 0 ? -1 : 0, uint(vColorBase.x));
    rgb = addS64(rgb, mulS64(vColorDelta.x, rawX - baseX));
    rgb = addS64(rgb, mulS64(vColorDelta.y, rawY - baseY));
    S64 gg = S64(vColorBase.y < 0 ? -1 : 0, uint(vColorBase.y));
    gg = addS64(gg, mulS64(vColorDelta.z, rawX - baseX));
    gg = addS64(gg, mulS64(vColorDelta.w, rawY - baseY));
    S64 bb = S64(vColorBase.z < 0 ? -1 : 0, uint(vColorBase.z));
    bb = addS64(bb, mulS64(vColorDelta2.x, rawX - baseX));
    bb = addS64(bb, mulS64(vColorDelta2.y, rawY - baseY));
    if(hi) {
      rgb = addS64(rgb, subpixelS64(vColorDelta.x, vColorDelta.y, subX, subY, scale));
      gg = addS64(gg, subpixelS64(vColorDelta.z, vColorDelta.w, subX, subY, scale));
      bb = addS64(bb, subpixelS64(vColorDelta2.x, vColorDelta2.y, subX, subY, scale));
    }
    rgb8 = ivec3(clamp8(arshift64(rgb, 12)),
                 clamp8(arshift64(gg, 12)),
                 clamp8(arshift64(bb, 12)));
  } else {
    rgb8 = ivec3(flatColor & 0xff, (flatColor >> 8) & 0xff, (flatColor >> 16) & 0xff);
  }

  bool transparent = true;
  bool maskBit = forceMask;
  ivec3 color8 = rgb8;
  bool filtering = false;
  vec2 baseUV = vec2(0.0);
  vec3 centerRGB8 = vec3(0.0);
  vec3 centerRGBMod = vec3(0.0);
  int centerU = 0;
  int centerV = 0;
  int centerWordX = -1;
  int centerRowY = -1;
  uint centerWord = 0u;
  int centerClutIdx = -1;
  uint centerPixel = 0u;

  if(textured) {
    S64 uu = S64(vUvBase.x < 0 ? -1 : 0, uint(vUvBase.x));
    uu = addS64(uu, mulS64(vUvBase.z, rawX - baseX));
    uu = addS64(uu, mulS64(vUvBase.w, rawY - baseY));
    S64 vv = S64(vUvBase.y < 0 ? -1 : 0, uint(vUvBase.y));
    vv = addS64(vv, mulS64(vUvDelta.x, rawX - baseX));
    vv = addS64(vv, mulS64(vUvDelta.y, rawY - baseY));
    if(hi && !rect) {
      uu = addS64(uu, subpixelS64(vUvBase.z, vUvBase.w, subX, subY, scale));
      vv = addS64(vv, subpixelS64(vUvDelta.x, vUvDelta.y, subX, subY, scale));
    }
    int u = arshift64(uu, 12);
    int v = arshift64(vv, 12);
    //Triangle fixed-point UV already carries the +0.5 pixel-centre bias; rectangles address
    //integer texel coordinates directly, so shift those to texel-centre space here.
    baseUV = vec2(float(u) + float(int(uu.lo & 0xfffu)) / 4096.0,
                  float(v) + float(int(vv.lo & 0xfffu)) / 4096.0);
    if(rect) baseUV += vec2(0.5, 0.5);
    if(SPEC_FILTER_MODE != 0u && SPEC_ANISO_CAP <= 1u) {
      centerU = u;
      centerV = v;
    }

    int errorMask = vTex2.x;

    int tx = u & 0xff;
    int ty = ((v & 0xff) & tp.maskY) | tp.wOffsetY;
    ty &= 0xff;
    if((flags & F_ERROR) != 0u && errorMask != 0 && (tx & errorMask) == 0) {
      tx = (tx - 1) & 0xff;
      tx = (tx & tp.maskX | tp.wOffsetX) & 0xff;
      if(depth == 0 && (tx & 8) == 0) tx = (tx + 1) & 0xff;
    } else {
      tx = (tx & tp.maskX | tp.wOffsetX) & 0xff;
    }

    uint pixel = 0u;
    if(depth == 0) {
      int byteX = ((tx >> 1) + (tp.pageX << 1)) & 2047;
      int rowY = ty + tp.pageY;
      uint word = 0x7fffu;
      if(rowY < 512) {
        int wordX = (byteX >> 1) & 1023;
        word = texelFetch(rawImage, ivec2(wordX, rowY & 511), 0).r & 0xffffu;
        if(SPEC_FILTER_MODE != 0u && SPEC_ANISO_CAP <= 1u) {
          centerWordX = wordX;
          centerRowY = rowY;
          centerWord = word;
        }
      }
      uint index = (word >> uint((byteX & 1) * 8) >> uint((tx & 1) * 4)) & 15u;
      pixel = texelFetch(rawImage, ivec2((tp.paletteX + int(index)) & 1023, tp.paletteY & 511), 0).r & 0xffffu;
      if(SPEC_FILTER_MODE != 0u && SPEC_ANISO_CAP <= 1u) {
        centerClutIdx = int(index);
        centerPixel = pixel;
      }
    } else if(depth == 1) {
      int byteX = (tx + (tp.pageX << 1)) & 2047;
      int rowY = ty + tp.pageY;
      uint word = 0x7fffu;
      if(rowY < 512) {
        int wordX = (byteX >> 1) & 1023;
        word = texelFetch(rawImage, ivec2(wordX, rowY & 511), 0).r & 0xffffu;
        if(SPEC_FILTER_MODE != 0u && SPEC_ANISO_CAP <= 1u) {
          centerWordX = wordX;
          centerRowY = rowY;
          centerWord = word;
        }
      }
      uint index = (word >> uint((byteX & 1) * 8)) & 255u;
      pixel = texelFetch(rawImage, ivec2((tp.paletteX + int(index)) & 1023, tp.paletteY & 511), 0).r & 0xffffu;
      if(SPEC_FILTER_MODE != 0u && SPEC_ANISO_CAP <= 1u) {
        centerClutIdx = int(index);
        centerPixel = pixel;
      }
    } else {
      int byteX = ((tx + tp.pageX) << 1) & 2047;
      int rowY = ty + tp.pageY;
      if(rowY < 512) {
        int wordX = (byteX >> 1) & 1023;
        pixel = texelFetch(rawImage, ivec2(wordX, rowY & 511), 0).r & 0xffffu;
        if(SPEC_FILTER_MODE != 0u && SPEC_ANISO_CAP <= 1u) {
          centerWordX = wordX;
          centerRowY = rowY;
          centerWord = pixel;
        }
      } else {
        pixel = 0x7fffu;
      }
    }

    if(pixel == 0u) discard;
    transparent = (pixel >> 15u) != 0u;
    if(pc.passFilter == 1u && transparent) discard;
    if(pc.passFilter == 2u && !transparent) discard;
    maskBit = forceMask || transparent;

    int r5 = int(pixel & 31u);
    int g5 = int((pixel >> 5u) & 31u);
    int b5 = int((pixel >> 10u) & 31u);
    centerRGB8 = vec3(float((r5 << 3) | (r5 >> 2)),
                      float((g5 << 3) | (g5 >> 2)),
                      float((b5 << 3) | (b5 >> 2)));
    centerRGBMod = vec3(float(r5 << 3), float(g5 << 3), float(b5 << 3));
    if(raw) {
      color8 = ivec3((r5 << 3) | (r5 >> 2), (g5 << 3) | (g5 >> 2), (b5 << 3) | (b5 >> 2));
    } else {
      int mr = (rgb8.r * (r5 << 3)) >> 7;
      int mg = (rgb8.g * (g5 << 3)) >> 7;
      int mb = (rgb8.b * (b5 << 3)) >> 7;
      color8 = ivec3(min(255, mr), min(255, mg), min(255, mb));
    }
    filtering = (SPEC_FILTER_MODE != 0u) && !(SPEC_FILTER_MODE == 2u && rect) && (flags & F_ERROR) == 0u;
  } else {
    transparent = true;
    maskBit = forceMask;
  }

  if((flags & F_DITHER) != 0u) {
    int d = ditherTable[(rawY & 3) * 4 + (rawX & 3)];
    color8 = ivec3(clamp8(color8.r + d), clamp8(color8.g + d), clamp8(color8.b + d));
  }

  ivec3 c5 = color8 >> 3;
  bool willBlend = alpha && (!textured || transparent);
  if(willBlend && semi == 3) c5 >>= 2;

  outColor = vec4(float(c5.r) / 31.0, float(c5.g) / 31.0, float(c5.b) / 31.0, maskBit ? 1.0 : 0.0);
  outFiltered = outColor;

  if(SPEC_FILTER_MODE != 0u && filtering) {
    int minU = (vTex2.z << 16) >> 16;
    int maxU = vTex2.z >> 16;
    int minV = (vTex2.w << 16) >> 16;
    int maxV = vTex2.w >> 16;

    //Analytic UV Jacobian from the affine vertex attributes (per 1x pixel), divided by target scale.
    float invScale = 1.0 / float(scale);
    float dux = float(vUvBase.z) / 4096.0 * invScale;
    float duy = float(vUvBase.w) / 4096.0 * invScale;
    float dvx = float(vUvDelta.x) / 4096.0 * invScale;
    float dvy = float(vUvDelta.y) / 4096.0 * invScale;

    //Bilinearly magnified GP0(64h..7Fh) rectangles: at scale>1 vary the filtered UV across the
    //scale x scale subpixels of each 1x pixel (respecting flip direction) while clamping to the
    //primitive's texel-centre bounds so sprites never bleed across an atlas border. Mode 2
    //(Bilinear 3D Only) never filters rectangles; canonical outColor remains exact regardless.
    vec2 filteredUV = baseUV;
    if(SPEC_FILTER_MODE == 1u && rect && scale > 1) {
      float stepU = float(vUvBase.z) / 4096.0;
      float stepV = float(vUvDelta.y) / 4096.0;
      vec2 subOffset = (vec2(float(subX), float(subY)) + 0.5) / float(scale) - 0.5;
      filteredUV += vec2(stepU, stepV) * subOffset;
      filteredUV = clamp(filteredUV,
                         vec2(float(minU) + 0.5, float(minV) + 0.5),
                         vec2(float(maxU) + 0.5, float(maxV) + 0.5));
    }

    vec3 accum = vec3(0.0);
    vec3 accumMod = vec3(0.0);
    float totalWeight = 0.0;
    if(SPEC_ANISO_CAP > 1u) {
      bool anisotropic = false;
      float a = dux * dux + dvx * dvx;
      float b = dux * duy + dvx * dvy;
      float c = duy * duy + dvy * dvy;
      float tr = a + c;
      // l1 <= tr, so tr <= 1 already implies r1 <= 1: skip the eigen math entirely.
      if(tr > 1.0) {
        float diff = a - c;
        float disc = sqrt(max(0.0, diff * diff + 4.0 * b * b));
        float l1 = 0.5 * (tr + disc);
        float l2 = max(0.0, 0.5 * (tr - disc));
        float r1 = sqrt(max(l1, 0.0));
        float r2 = sqrt(l2);
        if(r1 > 1.0 && r1 > 1.05 * max(r2, 1e-5)) {
          vec2 e1;
          float bv = l1 - a;
          float len = sqrt(b * b + bv * bv);
          if(len > 1e-7) e1 = vec2(b, bv) / len;
          else e1 = a >= c ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
          vec2 jv = vec2(dux * e1.x + duy * e1.y, dvx * e1.x + dvy * e1.y);
          float jlen = length(jv);
          if(jlen > 1e-7) {
            vec2 dir = jv / jlen;
            int taps = clamp(int(ceil(r1 / max(r2, 1e-5))), 1, int(SPEC_ANISO_CAP));
            if(taps > 1) {
              anisotropic = true;
              for(int i = 0; i < 16; i++) {
                if(i >= taps) break;
                float t = float(i) * 2.0 / float(taps - 1) - 1.0;
                float gw = exp(-2.0 * t * t);
                sampleBilinearDirect(filteredUV + dir * (t * (0.5 * r1)), minU, maxU, minV, maxV, gw,
                                     tp, accum, accumMod, totalWeight);
              }
            }
          }
        }
      }
      if(!anisotropic) {
        sampleBilinearDirect(filteredUV, minU, maxU, minV, maxV, 1.0, tp, accum, accumMod, totalWeight);
      }
    } else {
      TapCache tc;
      tc.centerU = centerU;
      tc.centerV = centerV;
      tc.lastWordX = centerWordX;
      tc.lastRowY = centerRowY;
      tc.lastWord = centerWord;
      tc.lastClutIdx = centerClutIdx;
      tc.lastClutPixel = centerPixel;
      sampleBilinear(filteredUV, minU, maxU, minV, maxV, 1.0, tp, tc, centerRGB8, centerRGBMod,
                     accum, accumMod, totalWeight);
    }

    vec3 filteredTex = centerRGB8;
    vec3 filteredTexMod = centerRGBMod;
    if(totalWeight > 0.0) {
      filteredTex = accum / totalWeight;
      filteredTexMod = accumMod / totalWeight;
    }
    vec3 filteredRgb;
    if(raw) {
      //Raw textures expose the full 8-bit expanded texel range (0..255).
      filteredRgb = filteredTex;
    } else {
      //Match canonical PS1 modulation brightness: multiply by c5 * 8 (0..248), clamp to 255.
      //Dithering is intentionally not applied to the smooth 8-bit filtered output.
      vec3 rgb8f = vec3(float(rgb8.r), float(rgb8.g), float(rgb8.b));
      vec3 modulated = floor(rgb8f * filteredTexMod / 128.0);
      filteredRgb = clamp(modulated, vec3(0.0), vec3(255.0));
    }
    if(willBlend && semi == 3) filteredRgb *= 0.25;
    outFiltered = vec4(filteredRgb / 255.0, maskBit ? 1.0 : 0.0);
  }
}
