//Hardware PS1 GPU fragment shader (color-attachment renderer).
//Renders directly into the RGBA8 colour attachment (5-bit RGB stored as c5/31, alpha = PS1 mask
//bit). Textures and CLUTs are fetched from the authoritative 16-bit raw VRAM image; no software
//texture cache or per-pixel cache-tag loop is involved. Colour/UV use the exact PS1 fixed-point
//planes and 1x scanline coverage rules for software-identical 1x output; the hi-res path uses the
//hardware rasterizer's subpixel geometry directly.
layout(set = 0, binding = 0) uniform usampler2D rawImage;

layout(push_constant) uniform DrawPush {
  uint targetScale;
  uint hiMode;
  uint passFilter;
  uint pad;
  float canvasW;
  float canvasH;
} pc;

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

#ifdef PS1_DUAL_SOURCE
layout(location = 0, index = 0) out vec4 outColor;
layout(location = 0, index = 1) out vec4 outSrc1;
#else
layout(location = 0) out vec4 outColor;
#endif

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

int decode5(float value) {
  //Hardware UNORM8 blend results are decoded with a 0.2 offset into the 5-bit level space: this
  //maps both the rounded integer levels and the odd-average/sub-quarter ranges of the PS1 hardware
  //blend formulas back to the exact PS1 5-bit channel value.
  return clamp(int(floor(value * 31.0 + 0.2)), 0, 31);
}

void main() {
  int pixX = int(floor(gl_FragCoord.x));
  int pixY = int(floor(gl_FragCoord.y));
  bool hi = pc.hiMode != 0u;
  int scale = int(max(pc.targetScale, 1u));

  uint flags = uint(vState.x);
  int flatColor = vState.y;
  int baseX = vState.z;
  int baseY = vState.w;

  int offsetX = vColorBase.w;
  int offsetY = vColorDelta2.z;

  //Exact 1x PS1 scanline coverage. The hardware triangle is a conservative superset; this test
  //keeps precisely the spans the software PS1 rasterizer produces. Hi-res geometry uses the
  //hardware rasterizer's true N-times edges instead.
  if(!hi && (flags & (F_RECT | F_FILL | F_COPY)) == 0u) {
    int rawX = pixX - offsetX;
    int rawY = pixY - offsetY;
    bool covered = partCovers(rawX, rawY, vPart0.x, vPart0.y, vPart0.z, vPart0.w, vPart1.x) ||
                   partCovers(rawX, rawY, vPart1.y, vPart1.z, vPart1.w, vPart2.x, vPart2.y);
    if(!covered) discard;
  }

  if((flags & F_INTERLACE) != 0u) {
    int parityRow = hi ? (pixY / scale) : pixY;
    if((parityRow & 1) == (vTex2.y & 1)) discard;
  }

  if((flags & F_FILL) != 0u) {
    ivec3 c5 = ivec3((flatColor >> 0) & 0xff, (flatColor >> 8) & 0xff, (flatColor >> 16) & 0xff) >> 3;
    outColor = vec4(float(c5.r) / 31.0, float(c5.g) / 31.0, float(c5.b) / 31.0, 0.0);
#ifdef PS1_DUAL_SOURCE
    outSrc1 = vec4(0.0);
#endif
    return;
  }

  if((flags & F_COPY) != 0u) {
    int offX = hi ? (pixX - baseX) / scale : (pixX - baseX);
    int offY = hi ? (pixY - baseY) / scale : (pixY - baseY);
    int sx = (vUvBase.x + offX) & 1023;
    int sy = (vUvBase.y + offY) & 511;
    uint word = texelFetch(rawImage, ivec2(sx, sy), 0).r & 0xffffu;
    bool sourceMask = ((word >> 15u) & 1u) != 0u;
    bool maskBit = sourceMask || ((flags & F_FORCE) != 0u);
    if(pc.passFilter == 1u && maskBit) discard;
    if(pc.passFilter == 2u && !maskBit) discard;
    int r5 = int(word & 31u);
    int g5 = int((word >> 5u) & 31u);
    int b5 = int((word >> 10u) & 31u);
    outColor = vec4(float(r5) / 31.0, float(g5) / 31.0, float(b5) / 31.0, maskBit ? 1.0 : 0.0);
#ifdef PS1_DUAL_SOURCE
    outSrc1 = vec4(0.0);
#endif
    return;
  }

  bool textured = (flags & F_TEXTURE) != 0u;
  bool shaded = (flags & F_SHADE) != 0u;
  bool raw = (flags & F_RAW) != 0u;
  bool alpha = (flags & F_ALPHA) != 0u;
  bool forceMask = (flags & F_FORCE) != 0u;
  int semi = int((flags >> 7u) & 3u);
  int depth = int((flags >> 9u) & 3u);
  bool rect = (flags & F_RECT) != 0u;

  ivec3 rgb8;
  if(shaded) {
    int shift = hi ? 16 : 12;
    S64 rgb = S64(vColorBase.x < 0 ? -1 : 0, uint(vColorBase.x));
    rgb = addS64(rgb, mulS64(vColorDelta.x, pixX - baseX));
    rgb = addS64(rgb, mulS64(vColorDelta.y, pixY - baseY));
    S64 gg = S64(vColorBase.y < 0 ? -1 : 0, uint(vColorBase.y));
    gg = addS64(gg, mulS64(vColorDelta.z, pixX - baseX));
    gg = addS64(gg, mulS64(vColorDelta.w, pixY - baseY));
    S64 bb = S64(vColorBase.z < 0 ? -1 : 0, uint(vColorBase.z));
    bb = addS64(bb, mulS64(vColorDelta2.x, pixX - baseX));
    bb = addS64(bb, mulS64(vColorDelta2.y, pixY - baseY));
    rgb8 = ivec3(clamp8(arshift64(rgb, shift)),
                 clamp8(arshift64(gg, shift)),
                 clamp8(arshift64(bb, shift)));
  } else {
    rgb8 = ivec3(flatColor & 0xff, (flatColor >> 8) & 0xff, (flatColor >> 16) & 0xff);
  }

  bool transparent = true;
  bool maskBit = forceMask;
  ivec3 color8 = rgb8;

  if(textured) {
    int u;
    int v;
    if(hi && rect) {
      int sourceOffsetX = (pixX - baseX) / scale;
      int sourceOffsetY = (pixY - baseY) / scale;
      u = vUvBase.x + sourceOffsetX * vUvBase.z;
      v = vUvBase.y + sourceOffsetY * vUvDelta.x;
    } else {
      int shift = hi ? 16 : 12;
      S64 uu = S64(vUvBase.x < 0 ? -1 : 0, uint(vUvBase.x));
      uu = addS64(uu, mulS64(vUvBase.z, pixX - baseX));
      uu = addS64(uu, mulS64(vUvBase.w, pixY - baseY));
      S64 vv = S64(vUvBase.y < 0 ? -1 : 0, uint(vUvBase.y));
      vv = addS64(vv, mulS64(vUvDelta.x, pixX - baseX));
      vv = addS64(vv, mulS64(vUvDelta.y, pixY - baseY));
      u = arshift64(uu, shift);
      v = arshift64(vv, shift);
    }

    int pageX = vTex0.x;
    int pageY = vTex0.y;
    int paletteX = vTex0.z;
    int paletteY = vTex0.w;
    int maskX = vTex1.x;
    int maskY = vTex1.y;
    int wOffsetX = vTex1.z;
    int wOffsetY = vTex1.w;
    int errorMask = vTex2.x;

    int tx = u & 0xff;
    int ty = ((v & 0xff) & maskY) | wOffsetY;
    ty &= 0xff;
    if((flags & F_ERROR) != 0u && errorMask != 0 && (tx & errorMask) == 0) {
      tx = (tx - 1) & 0xff;
      tx = (tx & maskX | wOffsetX) & 0xff;
      if(depth == 0 && (tx & 8) == 0) tx = (tx + 1) & 0xff;
    } else {
      tx = (tx & maskX | wOffsetX) & 0xff;
    }

    uint pixel = 0u;
    if(depth == 0) {
      int byteX = ((tx >> 1) + (pageX << 1)) & 2047;
      int rowY = ty + pageY;
      uint word = 0x7fffu;
      if(rowY < 512) word = texelFetch(rawImage, ivec2((byteX >> 1) & 1023, rowY & 511), 0).r & 0xffffu;
      uint index = (word >> uint((byteX & 1) * 8) >> uint((tx & 1) * 4)) & 15u;
      pixel = texelFetch(rawImage, ivec2((paletteX + int(index)) & 1023, paletteY & 511), 0).r & 0xffffu;
    } else if(depth == 1) {
      int byteX = (tx + (pageX << 1)) & 2047;
      int rowY = ty + pageY;
      uint word = 0x7fffu;
      if(rowY < 512) word = texelFetch(rawImage, ivec2((byteX >> 1) & 1023, rowY & 511), 0).r & 0xffffu;
      uint index = (word >> uint((byteX & 1) * 8)) & 255u;
      pixel = texelFetch(rawImage, ivec2((paletteX + int(index)) & 1023, paletteY & 511), 0).r & 0xffffu;
    } else {
      int byteX = ((tx + pageX) << 1) & 2047;
      int rowY = ty + pageY;
      if(rowY < 512) pixel = texelFetch(rawImage, ivec2((byteX >> 1) & 1023, rowY & 511), 0).r & 0xffffu;
      else pixel = 0x7fffu;
    }

    if(pixel == 0u) discard;
    transparent = (pixel >> 15u) != 0u;
    if(pc.passFilter == 1u && transparent) discard;
    if(pc.passFilter == 2u && !transparent) discard;
    maskBit = forceMask || transparent;

    int r5 = int(pixel & 31u);
    int g5 = int((pixel >> 5u) & 31u);
    int b5 = int((pixel >> 10u) & 31u);
    if(raw) {
      color8 = ivec3((r5 << 3) | (r5 >> 2), (g5 << 3) | (g5 >> 2), (b5 << 3) | (b5 >> 2));
    } else {
      int mr = (rgb8.r * (r5 << 3)) >> 7;
      int mg = (rgb8.g * (g5 << 3)) >> 7;
      int mb = (rgb8.b * (b5 << 3)) >> 7;
      color8 = ivec3(min(255, mr), min(255, mg), min(255, mb));
    }
  } else {
    transparent = true;
    maskBit = forceMask;
  }

  if((flags & F_DITHER) != 0u) {
    int dy = hi ? (pixY / scale) : pixY;
    int dx = hi ? (pixX / scale) : pixX;
    int d = ditherTable[(dy & 3) * 4 + (dx & 3)];
    color8 = ivec3(clamp8(color8.r + d), clamp8(color8.g + d), clamp8(color8.b + d));
  }

  ivec3 c5 = color8 >> 3;
  bool willBlend = alpha && (!textured || transparent);
  if(willBlend && semi == 3) c5 >>= 2;

  outColor = vec4(float(c5.r) / 31.0, float(c5.g) / 31.0, float(c5.b) / 31.0, maskBit ? 1.0 : 0.0);

#ifdef PS1_DUAL_SOURCE
  float stp = transparent ? 1.0 : 0.0;
  float factor = semi == 0 ? 0.5 * stp : stp;
  outSrc1 = vec4(factor, factor, factor, 1.0);
#endif
}
