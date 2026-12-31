//The pixel pipeline: what happens to each pixel a primitive covers, once its color is worked out (texture and all).
//In order:
//  0. in 3D only, the depth range test: a pixel whose depth is outside MIN_Z to MAX_Z is dropped (in clear mode too)
//  1. the alpha test: the pixel's alpha against a reference, both masked (ALPHA_TEST: bits 0-2 the comparison, 8-15
//     the reference, 16-23 the mask); failing, the pixel is dropped
//  1b. in 3D with FOG_ENABLE, fog: the color mixed with FOG_COLOR by the pixel's fog f (0-255: how much of the
//     color stays), (color * f + fog color * (255 - f) + 255) / 256
//  2. the color test: its color against a reference, both masked: equal or not (COLOR_TEST, _REFERENCE, _TEST_MASK)
//  3. the stencil test: the stencil, kept in the frame buffer's alpha bits, against a reference, both masked
//     (STENCIL_TEST); failing, the stencil is changed as STENCIL_OPERATION's "fail" says (bits 0-2) and the pixel
//     dropped
//  4. the depth test: the pixel's depth against the depth buffer's (DEPTH_TEST); failing, the stencil changes as
//     "depth fail" says (bits 8-10) and the pixel is dropped; passing, as "pass" says (bits 16-18), and the depth is
//     written unless DEPTH_MASK says not to (only with the test on)
//  5. blending with the frame buffer's color (BLEND_MODE: bits 0-3 the source's factor, 4-7 the destination's, 8-10
//     the operation; BLEND_FIXED_A and _B the fixed factors)
//  6. dithering: a value from -8 to 7, from a 4x4 matrix (DITHER0-3) by the pixel's position, added before the color
//     is held to 0-255
//  7. a logic operation with the frame buffer's color (LOGIC_OP), bitwise; the stencil isn't touched
//  8. the write, leaving the bits MASK_COLOR and MASK_ALPHA set alone
//The alpha written is the stencil: as it was, or as the stencil test made it. A 5650 frame buffer has none (it reads
//as 0); a 5551 one has one bit (reads 0 or 255); 4444 four bits; 8888 eight.
//Clear mode skips all of it: color, alpha (the stencil) and depth are written as CLEAR_MODE says.
//
//Comparisons (pspgu.h's GU_NEVER and on): 0 never, 1 always, 2 equal, 3 not equal, 4 less, 5 less or equal,
//6 greater, 7 greater or equal; the color test has only the first four. Stencil operations: 0 keep, 1 zero, 2 replace
//(with the reference, unmasked), 3 invert, 4 increment, 5 decrement, both stopping at the format's ends.
//(The order, and each step's arithmetic, are as PPSSPP's software renderer has them, which its authors checked
//against tests on the PSP.)

static auto passes(u32 comparison, s32 a, s32 b) -> bool {
  switch(comparison & 7) {
  case 0: return false;
  case 1: return true;
  case 2: return a == b;
  case 3: return a != b;
  case 4: return a < b;
  case 5: return a <= b;
  case 6: return a > b;
  }
  return a >= b;
}

//An 8888 color in a frame buffer format (0 5650, 1 5551, 2 4444, 3 8888), each channel keeping its top bits; and
//back, each widened by repeating its top bits.
static auto narrowPixel(u32 color, u32 format) -> u32 {
  u32 r = color & 0xff, g = color >> 8 & 0xff, b = color >> 16 & 0xff, a = color >> 24;
  if(format == 0) return r >> 3 | g >> 2 << 5 | b >> 3 << 11;
  if(format == 1) return r >> 3 | g >> 3 << 5 | b >> 3 << 10 | a >> 7 << 15;
  if(format == 2) return r >> 4 | g >> 4 << 4 | b >> 4 << 8 | a >> 4 << 12;
  return color;
}
static auto widenPixel(u32 pixel, u32 format) -> u32 {
  if(format == 3) return pixel;
  return widen16(pixel, format) & (format == 0 ? 0x00ff'ffff : 0xffff'ffff);  //5650's alpha reads as 0
}

static auto stencilOperation(u32 operation, u32 format, u32 reference, u32 stencil) -> u32 {
  switch(operation & 7) {
  case 0: return stencil;
  case 1: return 0;
  case 2: return reference;
  case 3: return ~stencil & 0xff;
  case 4:
    if(format == 1) return 0xff;
    if(format == 2) return stencil < 0xf0 ? stencil + 0x10 : stencil;
    return stencil < 0xff ? stencil + 1 : stencil;
  case 5:
    if(format == 1) return 0;
    if(format == 2) return stencil >= 0x10 ? stencil - 0x10 : stencil;
    return stencil ? stencil - 1 : 0;
  }
  return stencil;
}

auto GE::pixelState() const -> PixelState {
  PixelState p{};
  u32 mode = commands[ClearMode];
  p.clear = mode & 1;
  p.clearColor = mode >> 8 & 1, p.clearAlpha = mode >> 9 & 1, p.clearDepth = mode >> 10 & 1;
  p.frameBuffer = commands[FrameBufferPointer] & 0x1f'fff0;  //in VRAM, whatever the top bits
  p.stride = commands[FrameBufferWidth] & 0x7fc;
  p.format = commands[FrameBufferPixelFormat] & 3;
  p.depthBuffer = commands[DepthBufferPointer] & 0x1f'fff0;
  p.depthStride = commands[DepthBufferWidth] & 0x7fc;
  p.alphaTest = commands[AlphaTestEnable] & 1;
  p.colorTest = commands[ColorTestEnable] & 1;
  p.stencilTest = commands[StencilTestEnable] & 1;
  p.depthTest = commands[DepthTestEnable] & 1;
  p.blend = commands[AlphaBlendEnable] & 1;
  p.dither = commands[DitherEnable] & 1;
  p.logicOp = commands[LogicOpEnable] & 1;
  p.depthWrite = p.depthTest && !(commands[DepthMask] & 1);
  p.alphaFunction = commands[AlphaTest] & 7;
  p.alphaReference = commands[AlphaTest] >> 8 & 0xff;
  p.alphaMask = commands[AlphaTest] >> 16 & 0xff;
  p.colorFunction = commands[ColorTest] & 3;
  p.colorReference = commands[ColorReference] & 0xff'ffff;
  p.colorMask = commands[ColorTestMask] & 0xff'ffff;
  p.stencilFunction = commands[StencilTest] & 7;
  p.stencilReference = commands[StencilTest] >> 8 & 0xff;
  p.stencilMask = commands[StencilTest] >> 16 & 0xff;
  p.stencilFail = commands[StencilOperation] & 7;
  p.stencilDepthFail = commands[StencilOperation] >> 8 & 7;
  p.stencilPass = commands[StencilOperation] >> 16 & 7;
  p.depthFunction = commands[DepthTest] & 7;
  p.blendSource = commands[BlendMode] & 0xf;
  p.blendDestination = commands[BlendMode] >> 4 & 0xf;
  p.blendOperation = commands[BlendMode] >> 8 & 0xf;
  p.fixedA = commands[BlendFixedA] & 0xff'ffff;
  p.fixedB = commands[BlendFixedB] & 0xff'ffff;
  for(u32 row = 0; row < 4; row++) {
    for(u32 column = 0; column < 4; column++) {
      u32 raw = commands[Dither0 + row] >> column * 4 & 15;
      p.ditherMatrix[row * 4 + column] = raw < 8 ? s32(raw) : s32(raw) - 16;
    }
  }
  p.logic = commands[LogicOp] & 0xf;
  p.writeMask = narrowPixel((commands[MaskColor] & 0xff'ffff) | (commands[MaskAlpha] & 0xff) << 24, p.format);
  u32 scissor1 = commands[Scissor1], scissor2 = commands[Scissor2];
  u32 region1 = commands[Region1], region2 = commands[Region2];
  p.left   = std::max(scissor1 & 0x3ff, region1 & 0x3ff);
  p.top    = std::max(scissor1 >> 10 & 0x3ff, region1 >> 10 & 0x3ff);
  p.right  = std::min(scissor2 & 0x3ff, region2 & 0x3ff);
  p.bottom = std::min(scissor2 >> 10 & 0x3ff, region2 >> 10 & 0x3ff);
  p.minDepth = commands[MinZ] & 0xffff;
  p.maxDepth = commands[MaxZ] & 0xffff;
  p.fogColor = commands[FogColor] & 0xff'ffff;
  return p;  //depthRange and fog: the primitive says (3D only)
}

//Every command pixelState() reads: depthRange and fog are the PRIM's own (drawVertices()), compared by GPU::kept().
static constexpr u8 PixelCommands[] = {
  GE::ClearMode, GE::FrameBufferPointer, GE::FrameBufferWidth, GE::FrameBufferPixelFormat,
  GE::DepthBufferPointer, GE::DepthBufferWidth, GE::AlphaTestEnable, GE::ColorTestEnable,
  GE::StencilTestEnable, GE::DepthTestEnable, GE::AlphaBlendEnable, GE::DitherEnable,
  GE::LogicOpEnable, GE::DepthMask, GE::AlphaTest, GE::ColorTest, GE::ColorReference,
  GE::ColorTestMask, GE::StencilTest, GE::StencilOperation, GE::DepthTest, GE::BlendMode,
  GE::BlendFixedA, GE::BlendFixedB, GE::Dither0, GE::Dither0 + 1, GE::Dither0 + 2, GE::Dither0 + 3,
  GE::LogicOp, GE::MaskColor, GE::MaskAlpha, GE::Scissor1, GE::Scissor2, GE::Region1,
  GE::Region2, GE::MinZ, GE::MaxZ, GE::FogColor
};
static_assert(sizeof(PixelCommands) == GE::KeptPixel::Words);

auto GE::pixelKept() -> const PixelState& {
  auto& k = keptPixel;
  bool same = k.valid;
  for(u32 i = 0; i < KeptPixel::Words; i++) {
    u32 w = commands[PixelCommands[i]];
    same = same && k.words[i] == w;
    k.words[i] = w;
  }
  if(!same) {
    PixelState next = pixelState();
    if(!k.valid || std::memcmp(&k.state, &next, sizeof(PixelState))) {
      k.state = next;
      k.version++;
    }
    k.valid = true;
  }
  return k.state;
}

//A pixel at (x, y), inside the scissor rectangle, with depth z, color (8888, each channel 0-255) and fog (0-255), in
//a frame buffer of Format (p.format). (Its arithmetic is whole numbers throughout, none of them below zero where a
//division becomes a shift.)
template<u32 Format>
alwaysinline auto GE::drawPixelAs(const PixelState& p, s32 x, s32 y, u32 z, u32 color, u32 fog) -> void {
  if(p.depthRange && (z < p.minDepth || z > p.maxDepth)) return;
  constexpr u32 bytes = Format == 3 ? 4 : 2;
  //Both offsets wrap within VRAM and stay multiples of their pixel's size (the buffers start on 16 bytes, VRAM's size
  //is a power of two), so no pixel runs past VRAM's end. The GE reaches its depth buffer as VRAM's second copy shows
  //it with a 16-bit frame buffer, as the fourth does with an 8888 one, so in VRAM itself (and through the first copy)
  //the depth buffer's pieces are rearranged (memory.hpp).
  u32 at = (p.frameBuffer + (y * p.stride + x) * bytes) & (Memory::VRAMSize - 1);
  auto depthAt = [&] {
    return Memory::vramOffset(Memory::depthCopy(Format),
                              (p.depthBuffer + (y * p.depthStride + x) * 2) & (Memory::VRAMSize - 1));
  };
  u8* vram = memory.vram.data();
  u32 old;
  if constexpr(bytes == 4) std::memcpy(&old, vram + at, 4);
  else { u16 half; std::memcpy(&half, vram + at, 2); old = half; }
  auto writeDepth = [&] {
    u32 offset = depthAt();
    vram[offset] = z, vram[offset + 1] = z >> 8;
  };
  auto write = [&](u32 value, u32 keep) {  //keep: bits of the old pixel that stay
    u32 pixel = (narrowPixel(value, Format) & ~keep) | (old & keep);
    if constexpr(bytes == 4) std::memcpy(vram + at, &pixel, 4);
    else { u16 half = pixel; std::memcpy(vram + at, &half, 2); }
  };
  constexpr u32 colorBits = Format == 0 ? 0xffff : Format == 1 ? 0x7fff : Format == 2 ? 0x0fff : 0x00ff'ffff;
  constexpr u32 stencilBits = (Format == 3 ? 0xffff'ffff : 0xffff) & ~colorBits;
  u32 stencil = widenPixel(old, Format) >> 24;

  if(p.clear) {  //the vertex's alpha goes in as the stencil
    if(p.clearDepth) writeDepth();
    return write(color, p.writeMask | (p.clearColor ? 0 : colorBits) | (p.clearAlpha ? 0 : stencilBits));
  }
  s32 alpha = color >> 24;
  if(p.alphaTest && !passes(p.alphaFunction, alpha & p.alphaMask, p.alphaReference & p.alphaMask)) return;
  if(p.fog) {
    u32 fogged = color & 0xff00'0000;
    for(u32 n = 0; n < 3; n++) {
      fogged |= u32((channel(color, n) * s32(fog) + channel(p.fogColor, n) * s32(255 - fog) + 255) >> 8) << n * 8;
    }
    color = fogged;
  }
  if(p.colorTest && p.colorFunction != 1) {
    bool equal = (color & p.colorMask) == (p.colorReference & p.colorMask);
    if(p.colorFunction == 0 || (p.colorFunction == 2) != equal) return;
  }
  bool depthPasses = true;
  if(p.depthTest) {
    u32 offset = depthAt();
    depthPasses = passes(p.depthFunction, z, vram[offset] | vram[offset + 1] << 8);
  }
  if(p.stencilTest) {
    u32 reference = p.stencilReference;
    u32 operation = p.stencilPass;
    bool drop = false;
    if(!passes(p.stencilFunction, reference & p.stencilMask, stencil & p.stencilMask)) {
      operation = p.stencilFail, drop = true;
    } else if(!depthPasses) {
      operation = p.stencilDepthFail, drop = true;
    }
    stencil = stencilOperation(operation, Format, reference, stencil);
    if(drop) return write(stencil << 24, p.writeMask | colorBits);
  } else if(!depthPasses) {
    return;
  }
  if(p.depthWrite) writeDepth();

  u32 oldColor = p.blend || p.logicOp ? widenPixel(old, Format) : 0;
  s32 rgb[3];
  for(u32 n = 0; n < 3; n++) rgb[n] = channel(color, n);
  if(p.blend) {
    //each channel's factor for the source (the pixel's color) and for the destination (the frame buffer's)
    s32 sourceAlpha = alpha, destinationAlpha = oldColor >> 24;
    auto factors = [&](u32 which, u32 other, u32 fixed, s32* factor) {
      switch(which) {
      case 0: for(u32 n = 0; n < 3; n++) factor[n] = channel(other, n); return;  //the other's color
      case 1: for(u32 n = 0; n < 3; n++) factor[n] = 255 - channel(other, n); return;
      case 2: factor[0] = factor[1] = factor[2] = sourceAlpha; return;
      case 3: factor[0] = factor[1] = factor[2] = 255 - sourceAlpha; return;
      case 4: factor[0] = factor[1] = factor[2] = destinationAlpha; return;
      case 5: factor[0] = factor[1] = factor[2] = 255 - destinationAlpha; return;
      case 6: factor[0] = factor[1] = factor[2] = 2 * sourceAlpha; return;
      case 7: factor[0] = factor[1] = factor[2] = 255 - std::min(2 * sourceAlpha, 255); return;
      case 8: factor[0] = factor[1] = factor[2] = 2 * destinationAlpha; return;
      case 9: factor[0] = factor[1] = factor[2] = 255 - std::min(2 * destinationAlpha, 255); return;
      }
      for(u32 n = 0; n < 3; n++) factor[n] = channel(fixed, n);  //10-15: fixed
    };
    s32 sourceFactor[3], destinationFactor[3];
    factors(p.blendSource, oldColor, p.fixedA, sourceFactor);
    factors(p.blendDestination, color, p.fixedB, destinationFactor);
    for(u32 n = 0; n < 3; n++) {
      s32 s = channel(color, n), d = channel(oldColor, n);
      s32 sourceTerm = (s * 2 + 1) * (sourceFactor[n] * 2 + 1) >> 10;
      s32 destinationTerm = (d * 2 + 1) * (destinationFactor[n] * 2 + 1) >> 10;
      switch(p.blendOperation) {
      case 0:  rgb[n] = sourceTerm + destinationTerm; break;
      case 1:  rgb[n] = sourceTerm - destinationTerm; break;
      case 2:  rgb[n] = destinationTerm - sourceTerm; break;
      case 3:  rgb[n] = std::min(s, d); break;
      case 4:  rgb[n] = std::max(s, d); break;
      case 5:  rgb[n] = std::abs(s - d); break;
      default: rgb[n] = s; break;
      }
    }
  }
  if(p.dither) {
    for(u32 n = 0; n < 3; n++) rgb[n] += p.ditherMatrix[(y & 3) * 4 + (x & 3)];
  }
  u32 result = pack(rgb[0], rgb[1], rgb[2], 0) | stencil << 24;
  if(p.logicOp) {
    u32 s = result & 0x00ff'ffff, d = oldColor & 0x00ff'ffff, value = s;
    switch(p.logic) {
    case 0:  value = 0; break;
    case 1:  value = s & d; break;
    case 2:  value = s & ~d; break;
    case 3:  value = s; break;
    case 4:  value = ~s & d; break;
    case 5:  value = d; break;
    case 6:  value = s ^ d; break;
    case 7:  value = s | d; break;
    case 8:  value = ~(s | d); break;
    case 9:  value = ~(s ^ d); break;
    case 10: value = ~d; break;
    case 11: value = s | ~d; break;
    case 12: value = ~s; break;
    case 13: value = ~s | d; break;
    case 14: value = ~(s & d); break;
    case 15: value = 0xff'ffff; break;
    }
    result = (value & 0x00ff'ffff) | (result & 0xff00'0000);
  }
  write(result, p.writeMask);
}
