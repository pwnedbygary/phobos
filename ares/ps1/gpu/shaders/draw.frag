//Exact 1x PS1 GPU fragment shader (Task 64 Tier 2 Phase 2a): every fragment computes the same integer math as
//ares/ps1/gpu/renderer.cpp's software path (span interpolation, 4/8/15bpp texture fetch, texture window/error mask,
//CLUT cache shadow, Gouraud color, 4x4 ordered dithering, semi-transparency modes 0-3, mask bit). VRAM is an R/W
//storage buffer of one 32-bit word per 16-bit pixel (low 16 bits valid) so neighbouring pixels never share a word.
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

layout(std430, set = 0, binding = 1) buffer Vram {
  uint vram[];
};

//Cache shadow matching ares/ps1/gpu/renderer.cpp's textureCache[256] and clutCache[256].
layout(std430, set = 0, binding = 2) buffer State {
  uint cacheTags[256];
  uint cacheData[1024];  //4 x 16-bit words per entry, each in the low 16 bits
  uint clutData[256];
};

layout(std430, set = 0, binding = 4) buffer Counters {
  uint counters[];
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

layout(location = 0) flat in uint spanIndex;
layout(location = 0) out vec4 unusedOutput;

const int ditherTable[16] = int[16](
  -4,  0, -3,  1,
   2, -2,  3, -1,
  -3,  1, -4,  0,
   3, -1,  2, -2
);

uint readVram(int y, int x) {
  return vram[(uint(y) & 511u) * 1024u + (uint(x) & 1023u)] & 0xffffu;
}

void writeVram(int y, int x, uint value) {
  vram[(uint(y) & 511u) * 1024u + (uint(x) & 1023u)] = value & 0xffffu;
}

int arshift12(int value) {
  if(value >= 0) return int(uint(value) >> 12u);
  return int(~(uint(~value) >> 12u));
}

int clamp8(int value) {
  return value < 0 ? 0 : (value > 255 ? 255 : value);
}

int scaleValue(int start, int delta, int offset) {
  uint value = uint(start) + uint(offset) * uint(delta);
  return int(value);
}

int paletteEntry(uint depth, uint tx, int ty) {
  uint y = uint(ty);
  if(depth == 0u) {
    uint byteX = (tx >> 1u) + (pc.pageBaseX << 1u);
    uint rowY = y + pc.pageBaseY;
    uint word;
    if(rowY >= 512u) {
      word = 0x7fffu;
    } else {
      byteX &= 2047u;
      uint cacheIndex = ((byteX >> 3u) & 3u) | ((rowY << 2u) & 0xfcu);
      uint tag = (rowY << 11u) | (byteX & 0x7f8u);
      if(cacheTags[cacheIndex] == tag) word = cacheData[cacheIndex * 4u + ((byteX >> 1u) & 3u)] & 0xffffu;
      else word = vram[(rowY & 511u) * 1024u + ((byteX >> 1u) & 1023u)] & 0xffffu;
    }
    uint index = (word >> ((byteX & 1u) * 8u) >> ((tx & 1u) * 4u)) & 15u;
    return int(clutData[index] & 0xffffu);
  }
  if(depth == 1u) {
    uint byteX = tx + (pc.pageBaseX << 1u);
    uint rowY = y + pc.pageBaseY;
    uint word;
    if(rowY >= 512u) {
      word = 0x7fffu;
    } else {
      byteX &= 2047u;
      uint cacheIndex = ((byteX >> 3u) & 7u) | ((rowY << 3u) & 0xf8u);
      uint tag = (rowY << 11u) | (byteX & 0x7f8u);
      if(cacheTags[cacheIndex] == tag) word = cacheData[cacheIndex * 4u + ((byteX >> 1u) & 3u)] & 0xffffu;
      else word = vram[(rowY & 511u) * 1024u + ((byteX >> 1u) & 1023u)] & 0xffffu;
    }
    uint index = (word >> ((byteX & 1u) * 8u)) & 255u;
    return int(clutData[index] & 0xffffu);
  }
  uint byteX = (tx + pc.pageBaseX) << 1u;
  uint rowY = y + pc.pageBaseY;
  if(rowY >= 512u) return 0x7fff;
  byteX &= 2047u;
  uint cacheIndex = ((byteX >> 3u) & 7u) | ((rowY << 3u) & 0xf8u);
  uint tag = (rowY << 11u) | (byteX & 0x7f8u);
  if(cacheTags[cacheIndex] == tag) return int(cacheData[cacheIndex * 4u + ((byteX >> 1u) & 3u)] & 0xffffu);
  return int(vram[(rowY & 511u) * 1024u + ((byteX >> 1u) & 1023u)] & 0xffffu);
}

uint fetchTexel(int px, int py) {
  uint tx = uint(px) & 0xffu;
  uint ty = ((uint(py) & 0xffu) & pc.texelMaskY) | pc.texelOffsetY;
  tx &= 0xffu;
  ty &= 0xffu;

  if((pc.flags & 128u) != 0u) {  //Rectangle: error mask applies
    if(pc.texelErrorMask != 0u && (tx & pc.texelErrorMask) == 0u) {
      tx = (tx - 1u) & 0xffu;
      tx = (tx & pc.texelMaskX | pc.texelOffsetX) & 0xffu;
      if(pc.textureDepth == 0u && (tx & 8u) == 0u) tx = (tx + 1u) & 0xffu;
    } else {
      tx = (tx & pc.texelMaskX | pc.texelOffsetX) & 0xffu;
    }
  } else {
    tx = (tx & pc.texelMaskX | pc.texelOffsetX) & 0xffu;
  }

  return uint(paletteEntry(pc.textureDepth, tx, int(ty)));
}

ivec3 from16(uint pixel) {
  int r = int(pixel & 31u);
  int g = int((pixel >> 5u) & 31u);
  int b = int((pixel >> 10u) & 31u);
  return ivec3(r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2);
}

ivec3 modulate(ivec3 texel, ivec3 color) {
  return ivec3(min(255, (color.r * (texel.r & 0xf8)) >> 7),
               min(255, (color.g * (texel.g & 0xf8)) >> 7),
               min(255, (color.b * (texel.b & 0xf8)) >> 7));
}

uint to16(ivec3 color) {
  return uint((color.r >> 3) | ((color.g >> 3) << 5) | ((color.b >> 3) << 10));
}

uint alphaBlend(uint above, uint below) {
  above &= 0xffffu;
  below &= 0xffffu;
  if(pc.semi == 0u) {
    below |= 0x8000u;
    return ((above + below) - ((above ^ below) & 0x0421u)) >> 1u;
  } else if(pc.semi == 1u) {
    below &= ~0x8000u;
    uint sum = above + below;
    uint carry = (sum - ((above ^ below) & 0x8421u)) & 0x8420u;
    return (sum - carry) | (carry - (carry >> 5u));
  } else if(pc.semi == 2u) {
    below |= 0x8000u;
    above &= ~0x8000u;
    uint diff = below - above + 0x108420u;
    uint borrow = (diff - ((below ^ above) & 0x108420u)) & 0x108420u;
    return (diff - borrow) & (borrow - (borrow >> 5u));
  } else {
    above = ((above >> 2u) & 0x1ce7u) | 0x8000u;
    below &= ~0x8000u;
    uint sum = above + below;
    uint carry = (sum - ((above ^ below) & 0x8421u)) & 0x8420u;
    return (sum - carry) | (carry - (carry >> 5u));
  }
}

void main() {
  Span span = spans[spanIndex];
  int px = int(gl_FragCoord.x);
  int py = int(gl_FragCoord.y);
  int offset = px - span.x;

  ivec3 rgb;
  if((pc.flags & 8u) != 0u) {  //Shade
    rgb = ivec3(
      clamp8(arshift12(scaleValue(span.rPoint, span.drx, offset))),
      clamp8(arshift12(scaleValue(span.gPoint, span.dgx, offset))),
      clamp8(arshift12(scaleValue(span.bPoint, span.dbx, offset)))
    );
  } else {
    rgb = ivec3(int(pc.flatColor & 0xffu), int((pc.flatColor >> 8u) & 0xffu), int((pc.flatColor >> 16u) & 0xffu));
  }

  bool transparent = true;
  bool maskBit = pc.forceMask != 0u;
  ivec3 above;

  if((pc.flags & 4u) != 0u) {  //Texture
    int u = arshift12(scaleValue(span.uPoint, span.dux, offset));
    int v = arshift12(scaleValue(span.vPoint, span.dvx, offset));
    uint pixel = fetchTexel(u, v);
    if(pixel == 0u) return;
    transparent = (pixel >> 15u) != 0u;
    if(transparent && (pc.flags & 2u) != 0u && (pc.flags & 128u) != 0u) {
      atomicAdd(counters[pc.counterSlot], 1u);
    }
    maskBit = maskBit || transparent;
    ivec3 converted = from16(pixel);
    if((pc.flags & 1u) != 0u) above = converted;  //Raw
    else above = modulate(converted, rgb);
  } else {
    above = rgb;
    maskBit = pc.forceMask != 0u;
  }

  if((pc.flags & 16u) != 0u && pc.dithering != 0u) {  //Dither
    int d = ditherTable[(py & 3) * 4 + (px & 3)];
    above = ivec3(clamp8(above.r + d), clamp8(above.g + d), clamp8(above.b + d));
  }

  uint outputPixel = to16(above);
  uint inputPixel = readVram(py, px);
  if((pc.flags & 2u) != 0u) {  //Alpha
    if(transparent) outputPixel = alphaBlend(outputPixel | 0x8000u, inputPixel);
  }
  if((pc.flags & 4u) == 0u) outputPixel &= 0x7fffu;
  if(pc.checkMask != 0u && (inputPixel & 0x8000u) != 0u) return;
  outputPixel = (outputPixel & 0xffffu) | (maskBit ? 0x8000u : 0u);
  writeVram(py, px, outputPixel);
}
