//High-resolution PS1 GPU fragment shader (Phase 2b): the N-times-resolution companion of draw.frag. Triangles,
//quads, lines and rectangles are re-rasterized with true N-times span geometry (16.16 fixed-point gradients from
//CPU span setup); textures/CLUTs still come from canonical 1x VRAM and the cache shadow, sampled nearest, while
//semi-transparency/mask reasons use the N-times target's own pixels (prepared from canonical 1x VRAM when a tile
//first becomes high-resolution owned).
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

layout(std430, set = 0, binding = 2) buffer State {
  uint cacheTags[256];
  uint cacheData[1024];
  uint clutData[256];
};

layout(std430, set = 0, binding = 4) buffer Counters {
  uint counters[];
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

layout(location = 0) flat in uint spanIndex;
layout(location = 0) out vec4 unusedOutput;

const int ditherTable[16] = int[16](
  -4,  0, -3,  1,
   2, -2,  3, -1,
  -3,  1, -4,  0,
   3, -1,  2, -2
);

int arshift12(int value) {
  if(value >= 0) return int(uint(value) >> 12u);
  return int(~(uint(~value) >> 12u));
}

int arshift16(int value) {
  if(value >= 0) return int(uint(value) >> 16u);
  return int(~(uint(~value) >> 16u));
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

  if((pc.flags & 128u) != 0u) {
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
  int hScale = int(max(pc.hiScale, 1u));
  int px = int(gl_FragCoord.x);
  int py = int(gl_FragCoord.y);
  int offset = px - span.x;

  ivec3 rgb;
  if((pc.flags & 8u) != 0u) {
    rgb = ivec3(
      clamp8(arshift16(scaleValue(span.rPoint, span.drx, offset))),
      clamp8(arshift16(scaleValue(span.gPoint, span.dgx, offset))),
      clamp8(arshift16(scaleValue(span.bPoint, span.dbx, offset)))
    );
  } else {
    rgb = ivec3(int(pc.flatColor & 0xffu), int((pc.flatColor >> 8u) & 0xffu), int((pc.flatColor >> 16u) & 0xffu));
  }

  bool transparent = true;
  bool maskBit = pc.forceMask != 0u;
  ivec3 above;

  if((pc.flags & 4u) != 0u) {
    int u;
    int v;
    if((pc.flags & 128u) != 0u) {
      int sourceOffset = offset / hScale;
      u = span.uPoint + sourceOffset * span.dux;
      v = span.vPoint;
    } else {
      u = arshift16(scaleValue(span.uPoint, span.dux, offset));
      v = arshift16(scaleValue(span.vPoint, span.dvx, offset));
    }
    uint pixel = fetchTexel(u, v);
    if(pixel == 0u) return;
    transparent = (pixel >> 15u) != 0u;
    maskBit = maskBit || transparent;
    ivec3 converted = from16(pixel);
    if((pc.flags & 1u) != 0u) above = converted;
    else above = modulate(converted, rgb);
  } else {
    above = rgb;
    maskBit = pc.forceMask != 0u;
  }

  if((pc.flags & 16u) != 0u && pc.dithering != 0u) {
    int d = ditherTable[((py / hScale) & 3) * 4 + ((px / hScale) & 3)];
    above = ivec3(clamp8(above.r + d), clamp8(above.g + d), clamp8(above.b + d));
  }

  int hiW = 1024 * hScale;
  int hiH = 512 * hScale;
  int wx = ((px % hiW) + hiW) % hiW;
  int wy = ((py % hiH) + hiH) % hiH;
  uint outputPixel = to16(above);
  uint inputPixel = imageLoad(hiRes, ivec2(wx, wy)).r & 0xffffu;
  if((pc.flags & 2u) != 0u) {
    if(transparent) outputPixel = alphaBlend(outputPixel | 0x8000u, inputPixel);
  }
  if((pc.flags & 4u) == 0u) outputPixel &= 0x7fffu;
  if(pc.checkMask != 0u && (inputPixel & 0x8000u) != 0u) return;
  outputPixel = (outputPixel & 0xffffu) | (maskBit ? 0x8000u : 0u);
  imageStore(hiRes, ivec2(wx, wy), uvec4(outputPixel));
}
