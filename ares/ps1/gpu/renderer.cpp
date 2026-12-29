
constexpr auto clip = [](auto x, auto lo, auto hi) {
  return std::clamp(x, lo <= hi ? lo : hi, hi >= lo ? hi : lo);
};

static constexpr double CpuToGpuClocks = 53'693'175.0 / 33'868'800.0;


auto GPU::generateTables() -> void {
  static constexpr s8 table[4][4] = {
    {-4, +0, -3, +1},
    {+2, -2, +3, -1},
    {-3, +1, -4, +0},
    {+3, -1, +2, -2},
  };
  for(u32 y : range(4)) {
    for(u32 x : range(4)) {
      for(s32 c : range(256)) {
        ditherTable[y][x][c] = uclamp<8>(c + table[y][x]);
      }
    }
  }

}

//compute barycentric weight (area) between three vertices
auto GPU::Render::weight(Point a, Point b, Point c) const -> s32 {
  return (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
}

auto GPU::Render::drawableArea(Point a, Point b, Point c) const -> s32 {
  Point vmin{min(a.x, b.x, c.x), min(a.y, b.y, c.y)};
  Point vmax{max(a.x, b.x, c.x), max(a.y, b.y, c.y)};
  s32 limitX = gpu.vulkanCapturingHi ? 1024 * gpu.vulkanCaptureScale : 1024;
  s32 limitY = gpu.vulkanCapturingHi ? 512 * gpu.vulkanCaptureScale : 512;
  if(vmax.x - vmin.x >= limitX || vmax.y - vmin.y >= limitY) return 0;
  return weight(a, b, c);
}

auto GPU::Render::delta(Point a, Point b, Point c, s32 d[3], s32 area) const -> Delta {
  s64 x = s64(b.y - c.y) * d[0] + s64(c.y - a.y) * d[1] + s64(a.y - b.y) * d[2];
  s64 y = s64(c.x - b.x) * d[0] + s64(a.x - c.x) * d[1] + s64(b.x - a.x) * d[2];
  int shift = gpu.vulkanCapturingHi ? 16 : 12;
  return {s32((x << shift) / area), s32((y << shift) / area)};
}

auto GPU::invalidateTextureCache() -> void {
  for(auto& entry : textureCache) entry.tag = ~0u;
}

auto GPU::invalidateCLUTCache() -> void {
  clutCacheTag4 = ~0u;
  clutCacheTag8 = ~0u;
}

auto GPU::invalidateCache() -> void {
  invalidateTextureCache();
  invalidateCLUTCache();
}

auto GPU::queueTextureCacheInvalidation() -> void {
  Render render;
  render.command = 0x102;
  renderer.queue(render);
}

auto GPU::queueCacheInvalidation() -> void {
  invalidateVulkanTimingClut();
  Render render;
  render.command = 0x103;
  renderer.queue(render);
}

auto GPU::computeVulkanTexturedTiming(const Render& render, u32 command,
                                      u32& clutTag4, u32& clutTag8,
                                      u32& cyclesOut, u32& blendOut) -> void {
  cyclesOut = 0;
  blendOut = 0;
  bool textured = false;
  if(command >= 0x20 && command <= 0x3f) textured = (command & 4u) != 0;
  else if(command >= 0x60 && command <= 0x7f) textured = (command & 4u) != 0;
  if(!textured) return;
  //Software calls Render::loadCLUTCache() at the top of every textured triangle/rectangle,
  //before degenerate/clipping early-outs, so update the CLUT tags unconditionally here too.
  u64 estimate = 0;
  if(render.textureDepth < 2) {
    u32 tag = (render.texturePaletteY << 6 | render.texturePaletteX >> 4) & 0x7fff;
    if(render.textureDepth == 0 && clutTag4 != tag) {
      clutTag4 = tag;
      estimate += (u64)(16.0 * CpuToGpuClocks);
    } else if(render.textureDepth == 1 && clutTag8 != tag) {
      clutTag8 = tag;
      clutTag4 = tag;
      estimate += (u64)(256.0 * CpuToGpuClocks);
    } else if(render.textureDepth == 1 && clutTag4 != tag) {
      clutTag4 = tag;
      estimate += (u64)(16.0 * CpuToGpuClocks);
    }
  }
  //Estimate real PS1 texture-cache miss cycles from clipped primitive pixel area rather than raw
  //bounding-box * 2 (which inflated io.pcounter 4-10x above Software and caused GPU-bound games to
  //drop extra internal frames under Vulkan).
  u64 pixels = 0;
  if(command >= 0x60 && command <= 0x7f) {
    s32 x0 = i11(render.v0.x + render.drawingAreaOffsetX);
    s32 y0 = i11(render.v0.y + render.drawingAreaOffsetY);
    s32 x1 = x0 + render.size.w;
    s32 y1 = y0 + render.size.h;
    u32 cw = max(0, min(x1, (s32)render.drawingAreaOriginX2 + 1) - max(x0, (s32)render.drawingAreaOriginX1));
    u32 ch = max(0, min(y1, (s32)render.drawingAreaOriginY2 + 1) - max(y0, (s32)render.drawingAreaOriginY1));
    pixels = (u64)cw * ch;
  } else {
    s32 first = render.drawableArea(render.v0, render.v1, render.v2);
    s32 second = (command & 8u) ? render.drawableArea(render.v1, render.v2, render.v3) : 0;
    if(first || second) {
      pixels = ((u64)std::abs(first) >> 1) + ((u64)std::abs(second) >> 1);
      s32 ox = render.drawingAreaOffsetX, oy = render.drawingAreaOffsetY;
      GPU::Point origin = first ? (GPU::Point)render.v0 : (GPU::Point)render.v1;
      s32 x0 = origin.x + ox, x1 = x0, y0 = origin.y + oy, y1 = y0;
      auto extend = [&](const GPU::Vertex& v) {
        x0 = min(x0, v.x + ox); x1 = max(x1, v.x + ox);
        y0 = min(y0, v.y + oy); y1 = max(y1, v.y + oy);
      };
      extend(render.v1); extend(render.v2);
      if(second) extend(render.v3);
      s64 full = (s64)(x1 - x0 + 1) * (y1 - y0 + 1);
      s32 cx0 = max(x0, (s32)render.drawingAreaOriginX1), cx1 = min(x1, (s32)render.drawingAreaOriginX2);
      s32 cy0 = max(y0, (s32)render.drawingAreaOriginY1), cy1 = min(y1, (s32)render.drawingAreaOriginY2);
      s64 clipped = (s64)max(0, cx1 - cx0 + 1) * max(0, cy1 - cy0 + 1);
      if(!clipped) pixels = 0;
      else if(full > 0) pixels = (u64)((s64)pixels * clipped / full);
    }
  }
  if(render.interlacedRendering) pixels /= 2;
  if(pixels > 0) {
    //8-byte PS1 texture cache line holds 16 texels (4bpp), 8 (8bpp), or 4 (15bpp), costing
    //13 GPU clocks per miss; ~1.5x line reuse yields realistic Software-parity miss rates.
    u64 divisor = render.textureDepth == 0 ? 24ull : (render.textureDepth == 1 ? 12ull : 6ull);
    estimate += std::max<u64>(13ull, (pixels * 13ull + divisor - 1ull) / divisor);
  }
  cyclesOut = (u32)std::min<u64>(estimate, 0x3fffffffull);
  //Software only counts textureBlendPixels on textured semi-transparent rectangles (0x60..0x7f).
  if(command >= 0x60 && command <= 0x7f && (command & 2u) && pixels > 0) {
    blendOut = (u32)std::min<u64>(pixels / 2ull + 1ull, 0x3fffffffull);
  }
}

auto GPU::Render::loadCLUTCache() const -> void {
  if(textureDepth >= 2) return;

  u32 tag = (texturePaletteY << 6 | texturePaletteX >> 4) & 0x7fff;
  auto load = [&](u32 count) -> void {
    if(!timingPrecomputed) gpu.renderer.textureCycles += (u32)(count * CpuToGpuClocks);
    for(u32 index : range(count)) {
      gpu.clutCache[index] = gpu.vram2D[texturePaletteY & 511][texturePaletteX + index & 1023];
    }
  };

  if(textureDepth == 0) {
    if(gpu.clutCacheTag4 != tag) {
      gpu.clutCacheTag4 = tag;
      load(16);
    }
    return;
  }

  if(gpu.clutCacheTag8 != tag) {
    gpu.clutCacheTag8 = tag;
    gpu.clutCacheTag4 = tag;
    load(256);
  } else if(gpu.clutCacheTag4 != tag) {
    gpu.clutCacheTag4 = tag;
    load(16);
  }
}

template<bool CheckErrorMask>
auto GPU::Render::texel(Point p) const -> u16 {
  s32 bx = texturePageBaseX;
  s32 by = texturePageBaseY;
  s32 tx = u8(p.x);
  s32 ty = u8(p.y) & texelMaskY | texelOffsetY;

  if constexpr(CheckErrorMask) {
    if(texelErrorMask && (tx & texelErrorMask) == 0) {
      tx = u8(tx - 1);
      tx = u8(tx & texelMaskX | texelOffsetX);
      if(textureDepth == 0 && !(tx & 8)) {
        tx = u8(tx + 1);
      }
    } else {
      tx = u8(tx & texelMaskX | texelOffsetX);
    }
  } else {
    tx = u8(tx & texelMaskX | texelOffsetX);
  }

  auto readTexture = [&](u32 byteX, u32 y) -> u16 {
    byteX &= 2047;
    u32 cacheIndex = textureDepth == 0
      ? ((byteX >> 3) & 0x03) | ((y << 2) & 0xfc)
      : ((byteX >> 3) & 0x07) | ((y << 3) & 0xf8);
    auto& entry = gpu.textureCache[cacheIndex];
    u32 tag = (y << 11) | (byteX & 0x7f8);

    if(entry.tag != tag) {
      if(!timingPrecomputed) gpu.renderer.textureCycles += 13;
      u32 base = byteX >> 1 & ~3u;
      if(tag >= 0x100000) {
        entry.data[0] = 0x7fff;
        entry.data[1] = 0x7fff;
        entry.data[2] = 0x7fff;
        entry.data[3] = 0x7fff;
      } else {
        const u16* row = gpu.vram2D[y & 511] + base;
        entry.data[0] = row[0];
        entry.data[1] = row[1];
        entry.data[2] = row[2];
        entry.data[3] = row[3];
      }
      entry.tag = tag;
    }

    return entry.data[byteX >> 1 & 3];
  };

  auto readCLUT = [&](u32 entry) -> u16 {
    return gpu.clutCache[entry];
  };

  if(textureDepth == 0) {  //4bpp
    u32 byteX = (tx >> 1) + (bx << 1);
    u16 index = readTexture(byteX, ty + by);
    u16 entry = index >> ((byteX & 1) * 8) >> ((tx & 1) * 4) & 15;
    return readCLUT(entry);
  }

  if(textureDepth == 1) {  //8bpp
    u32 byteX = tx + (bx << 1);
    u16 index = readTexture(byteX, ty + by);
    u16 entry = index >> (byteX & 1) * 8 & 255;
    return readCLUT(entry);
  }

  if(textureDepth >= 2) {
    return readTexture((tx + bx) << 1, ty + by);
  }

  return 0;
}

auto GPU::Render::dither(Point p, Color c) const -> Color {
  if(dithering) {
    auto dither = gpu.ditherTable[p.y & 3][p.x & 3];
    c.r = dither[c.r];
    c.g = dither[c.g];
    c.b = dither[c.b];
  }
  return c;
}

auto GPU::Render::modulate(Color texel, Color color) const -> Color {
  texel.r = min(255, (color.r * (texel.r & 0xf8)) >> 7);
  texel.g = min(255, (color.g * (texel.g & 0xf8)) >> 7);
  texel.b = min(255, (color.b * (texel.b & 0xf8)) >> 7);

  return texel;
}

auto GPU::Render::alpha(u16 above, u16 below) const -> u16 {
  switch(semiTransparency) {
  case 0: {
    below |= 0x8000;
    return ((above + below) - ((above ^ below) & 0x0421)) >> 1;
  }
  case 1: {
    below &= ~0x8000;
    u32 sum = above + below;
    u32 carry = (sum - ((above ^ below) & 0x8421)) & 0x8420;
    return (sum - carry) | (carry - (carry >> 5));
  }
  case 2: {
    below |= 0x8000;
    above &= ~0x8000;
    u32 diff = below - above + 0x108420;
    u32 borrow = (diff - ((below ^ above) & 0x108420)) & 0x108420;
    return (diff - borrow) & (borrow - (borrow >> 5));
  }
  case 3: {
    above = ((above >> 2) & 0x1ce7) | 0x8000;
    below &= ~0x8000;
    u32 sum = above + below;
    u32 carry = (sum - ((above ^ below) & 0x8421)) & 0x8420;
    return (sum - carry) | (carry - (carry >> 5));
  }
  }

  return above;
}

template<u32 Flags>
auto GPU::Render::pixel(Point point, Color rgb, Point uv, u16* destination) -> void {
  if(interlacedRendering && (point.y & 1) == activeLineLSB) return;

  Color above;
  bool transparent;
  bool maskBit = forceMaskBit;

  if constexpr(Flags & Texture) {
    u16 pixel = texel<(Flags & Rectangle) != 0>(uv);
    if(!pixel) return;

    transparent = pixel >> 15;
    if constexpr((Flags & Alpha) && (Flags & Rectangle)) {
      if(transparent && !timingPrecomputed) gpu.renderer.textureBlendPixels++;
    }
    maskBit |= transparent;
    if constexpr(Flags & Raw) {
      above = Color::from16(pixel);
    } else if constexpr(true) {
      above = modulate(Color::from16(pixel), rgb);
    }
  } else if constexpr(true) {
    transparent = true;
    above = rgb;
  }
  if constexpr(Flags & Dither) {
    above = dither(point, above);
  }

  if(!destination) destination = &gpu.vram2D[point.y & 511][point.x & 1023];
  u16 input = *destination;
  u16 output = above.to16();

  if constexpr(Flags & Alpha) {
    if(transparent) output = alpha(output | 0x8000, input);
  }
  if constexpr(!(Flags & Texture)) {
    output &= 0x7fff;
  }

  if(input >> 15 & checkMaskBit) return;
  *destination = output | maskBit << 15;
}

template<typename Draw>
auto GPU::Render::writeSpan(s32 x, s32 y, s32 width, Draw&& draw) -> void {
  u16 buffer[18];
  s32 pending = 0;
  s32 written = 0;
  s32 rendered = 0;
  s32 batch = 17;
  const s32 tail = (x & 1) ? 2 : 1;
  u16* row = gpu.vram2D[y & 511];
  const bool noWrap = x >= 0 && x + width <= 1024;
  while(rendered < width) {
    s32 count = min(batch, width - rendered);
    if(noWrap) {
      const u16* source = row + x + rendered;
      for(s32 i = 0; i < count; i++) buffer[pending + i] = source[i];
    } else {
      for(s32 i = 0; i < count; i++) {
        buffer[pending + i] = row[(x + rendered + i) & 1023];
      }
    }
    for(s32 i = 0; i < count; i++) {
      draw(x + rendered + i, &buffer[pending + i]);
    }
    rendered += count;
    pending += count;
    s32 drain = rendered == width ? pending : pending - tail;
    if(noWrap) {
      u16* destination = row + x + written;
      for(s32 i = 0; i < drain; i++) destination[i] = buffer[i];
    } else {
      for(s32 i = 0; i < drain; i++) {
        row[(x + written + i) & 1023] = buffer[i];
      }
    }
    written += drain;
    pending -= drain;
    for(s32 i = 0; i < pending; i++) buffer[i] = buffer[drain + i];
    batch = 16;
  }
}

//Tier 1b rasterizer helpers: depth/semi-transparency/dither/mask specialized span loops with the
//texture page, CLUT, texture window, dither row and destination row hoisted once per span.

template<u32 Semi>
static alwaysinline auto alphaBlend16(u16 above, u16 below) -> u16 {
  if constexpr(Semi == 0) {
    below |= 0x8000;
    return ((above + below) - ((above ^ below) & 0x0421)) >> 1;
  } else if constexpr(Semi == 1) {
    below &= ~0x8000;
    u32 sum = above + below;
    u32 carry = (sum - ((above ^ below) & 0x8421)) & 0x8420;
    return (sum - carry) | (carry - (carry >> 5));
  } else if constexpr(Semi == 2) {
    below |= 0x8000;
    above &= ~0x8000;
    u32 diff = below - above + 0x108420;
    u32 borrow = (diff - ((below ^ above) & 0x108420)) & 0x108420;
    return (diff - borrow) & (borrow - (borrow >> 5));
  } else {
    above = ((above >> 2) & 0x1ce7) | 0x8000;
    below &= ~0x8000;
    u32 sum = above + below;
    u32 carry = (sum - ((above ^ below) & 0x8421)) & 0x8420;
    return (sum - carry) | (carry - (carry >> 5));
  }
}

struct RenderTexelState {
  const u16* clut;
  GPU::TextureCache* cache;
  u16** vramRows;
  u32* textureCycles;
  u32 baseX, baseY;
  u32 maskX, maskY;
  u32 offsetX, offsetY;
  u32 errorMask;
};

static alwaysinline auto makeRenderTexelState(const GPU::Render& render, u32& dummyCycles) -> RenderTexelState {
  RenderTexelState state;
  state.clut = gpu.clutCache;
  state.cache = gpu.textureCache;
  state.vramRows = gpu.vram2D;
  state.textureCycles = render.timingPrecomputed ? &dummyCycles : &gpu.renderer.textureCycles;
  state.baseX = render.texturePageBaseX;
  state.baseY = render.texturePageBaseY;
  state.maskX = render.texelMaskX;
  state.maskY = render.texelMaskY;
  state.offsetX = render.texelOffsetX;
  state.offsetY = render.texelOffsetY;
  state.errorMask = render.texelErrorMask;
  return state;
}

template<u32 Depth>
static alwaysinline auto readTextureFast(const RenderTexelState& state, u32 byteX, u32 y) -> u16 {
  byteX &= 2047;
  u32 cacheIndex = Depth == 0
    ? ((byteX >> 3) & 0x03) | ((y << 2) & 0xfc)
    : ((byteX >> 3) & 0x07) | ((y << 3) & 0xf8);
  auto& entry = state.cache[cacheIndex];
  u32 tag = (y << 11) | (byteX & 0x7f8);

  if(entry.tag != tag) {
    *state.textureCycles += 13;
    u32 base = byteX >> 1 & ~3u;
    if(tag >= 0x100000) {
      entry.data[0] = 0x7fff;
      entry.data[1] = 0x7fff;
      entry.data[2] = 0x7fff;
      entry.data[3] = 0x7fff;
    } else {
      const u16* row = state.vramRows[y & 511] + base;
      entry.data[0] = row[0];
      entry.data[1] = row[1];
      entry.data[2] = row[2];
      entry.data[3] = row[3];
    }
    entry.tag = tag;
  }

  return entry.data[byteX >> 1 & 3];
}

template<u32 Depth, bool CheckErrorMask>
static alwaysinline auto texelFast(const RenderTexelState& state, s32 px, s32 py) -> u16 {
  u32 tx = u32(px) & 0xff;
  u32 ty = (u32(py) & 0xff) & state.maskY | state.offsetY;

  if constexpr(CheckErrorMask) {
    if(state.errorMask && (tx & state.errorMask) == 0) {
      tx = (tx - 1) & 0xff;
      tx = (tx & state.maskX | state.offsetX) & 0xff;
      if constexpr(Depth == 0) {
        if(!(tx & 8)) tx = (tx + 1) & 0xff;
      }
    } else {
      tx = (tx & state.maskX | state.offsetX) & 0xff;
    }
  } else {
    tx = (tx & state.maskX | state.offsetX) & 0xff;
  }

  if constexpr(Depth == 0) {
    u32 byteX = (tx >> 1) + (state.baseX << 1);
    u16 index = readTextureFast<0>(state, byteX, ty + state.baseY);
    u16 entry = index >> ((byteX & 1) * 8) >> ((tx & 1) * 4) & 15;
    return state.clut[entry];
  } else if constexpr(Depth == 1) {
    u32 byteX = tx + (state.baseX << 1);
    u16 index = readTextureFast<1>(state, byteX, ty + state.baseY);
    u16 entry = index >> (byteX & 1) * 8 & 255;
    return state.clut[entry];
  } else {
    return readTextureFast<2>(state, (tx + state.baseX) << 1, ty + state.baseY);
  }
}

static alwaysinline auto clampColor8(s64 value) -> u8 {
  return value < 0 ? u8(0) : value > 255 ? u8(255) : u8(value);
}

struct TriangleSpanState {
  s32 drx = 0, dgx = 0, dbx = 0;
  s32 dux = 0, dvx = 0;
  s64 rPoint = 0, gPoint = 0, bPoint = 0;
  s64 uPoint = 0, vPoint = 0;
  GPU::Color flatColor{};
  s32 screenY = 0;
  bool checkMask = false;
  bool forceMask = false;
  RenderTexelState texel{};
  u32* textureBlendPixels = nullptr;
};

template<u32 Flags, u32 Depth, u32 Semi, bool DitherOn, bool MaskFast, bool CheckErrorMask = false>
struct TriangleSpanPainter {
  s64 rPoint, gPoint, bPoint, uPoint, vPoint;
  s32 drx, dgx, dbx;
  s32 dux, dvx;
  GPU::Color flatColor;
  bool checkMask, forceMask;
  RenderTexelState texel;
  u32* textureBlendPixels;
  const u8* ditherBase;

  alwaysinline TriangleSpanPainter(const TriangleSpanState& state)
    : rPoint(state.rPoint), gPoint(state.gPoint), bPoint(state.bPoint)
    , uPoint(state.uPoint), vPoint(state.vPoint)
    , drx(state.drx), dgx(state.dgx), dbx(state.dbx)
    , dux(state.dux), dvx(state.dvx)
    , flatColor(state.flatColor)
    , checkMask(state.checkMask), forceMask(state.forceMask)
    , texel(state.texel)
    , textureBlendPixels(state.textureBlendPixels)
    , ditherBase(nullptr) {
    if constexpr(DitherOn) ditherBase = &gpu.ditherTable[state.screenY & 3][0][0];
  }

  alwaysinline auto operator()(s32 x, u16* destination) -> void {
    paint(x, destination);
    if constexpr(Flags & GPU::Shade) rPoint += drx, gPoint += dgx, bPoint += dbx;
    if constexpr(Flags & GPU::Texture) uPoint += dux, vPoint += dvx;
  }

  alwaysinline auto paint(s32 x, u16* destination) -> void {
    bool transparent = false;
    bool maskBit = false;
    if constexpr(!MaskFast) maskBit = forceMask;

    u16 pixel = 0;
    if constexpr(Flags & GPU::Texture) {
      pixel = texelFast<Depth, CheckErrorMask>(texel, s32(uPoint >> 12), s32(vPoint >> 12));
      if(!pixel) return;
      transparent = pixel >> 15;
      if constexpr((Flags & GPU::Alpha) && (Flags & GPU::Rectangle)) {
        if(transparent) (*textureBlendPixels)++;
      }
      if constexpr(MaskFast) maskBit = transparent;
      else maskBit = maskBit || transparent;
    }

    u16 output;
    if constexpr(DitherOn) {
      GPU::Color above{};
      if constexpr(Flags & GPU::Texture) {
        GPU::Color rgb;
        if constexpr(Flags & GPU::Shade) {
          rgb = GPU::Color::fromRGB(
            clampColor8(rPoint >> 12),
            clampColor8(gPoint >> 12),
            clampColor8(bPoint >> 12)
          );
        } else {
          rgb = flatColor;
        }
        GPU::Color converted = GPU::Color::from16(pixel);
        if constexpr(Flags & GPU::Raw) {
          above = converted;
        } else {
          above.r = u8(std::min(255, (rgb.r * (converted.r & 0xf8)) >> 7));
          above.g = u8(std::min(255, (rgb.g * (converted.g & 0xf8)) >> 7));
          above.b = u8(std::min(255, (rgb.b * (converted.b & 0xf8)) >> 7));
        }
      } else {
        if constexpr(Flags & GPU::Shade) {
          above = GPU::Color::fromRGB(
            clampColor8(rPoint >> 12),
            clampColor8(gPoint >> 12),
            clampColor8(bPoint >> 12)
          );
        } else {
          above = flatColor;
        }
      }
      const u8* dither = ditherBase + ((u32(x) & 3) << 8);
      above.r = dither[above.r];
      above.g = dither[above.g];
      above.b = dither[above.b];
      output = above.to16();
    } else if constexpr(Flags & GPU::Texture) {
      if constexpr(Flags & GPU::Raw) {
        output = pixel & 0x7fff;
      } else {
        u32 rr, gg, bb;
        if constexpr(Flags & GPU::Shade) {
          rr = clampColor8(rPoint >> 12);
          gg = clampColor8(gPoint >> 12);
          bb = clampColor8(bPoint >> 12);
        } else {
          rr = flatColor.r;
          gg = flatColor.g;
          bb = flatColor.b;
        }
        u32 r5 = pixel >> 0 & 31;
        u32 g5 = pixel >> 5 & 31;
        u32 b5 = pixel >> 10 & 31;
        output = u16(
          std::min(31u, (rr * r5) >> 7) << 0 |
          std::min(31u, (gg * g5) >> 7) << 5 |
          std::min(31u, (bb * b5) >> 7) << 10
        );
      }
    } else {
      if constexpr(Flags & GPU::Shade) {
        u32 rr = clampColor8(rPoint >> 12);
        u32 gg = clampColor8(gPoint >> 12);
        u32 bb = clampColor8(bPoint >> 12);
        output = u16((rr >> 3) << 0 | (gg >> 3) << 5 | (bb >> 3) << 10);
      } else {
        output = u16((flatColor.r >> 3) << 0 | (flatColor.g >> 3) << 5 | (flatColor.b >> 3) << 10);
      }
    }

    u16 input = 0;
    if constexpr(Flags & GPU::Alpha) {
      input = *destination;
    } else if constexpr(!MaskFast) {
      input = *destination;
    }
    if constexpr(!MaskFast) {
      if(checkMask && (input & 0x8000)) return;
    }

    if constexpr(Flags & GPU::Texture) {
      if constexpr(Flags & GPU::Alpha) {
        if(transparent) output = alphaBlend16<Semi>(u16(output | 0x8000), input);
      }
    } else {
      if constexpr(Flags & GPU::Alpha) {
        output = alphaBlend16<Semi>(u16(output | 0x8000), input);
      }
      output &= 0x7fff;
    }

    if constexpr(MaskFast) {
      if constexpr(Flags & GPU::Texture) {
        if(transparent) output |= 0x8000;
      }
    } else {
      if(maskBit) output |= 0x8000;
    }
    *destination = output;
  }
};

template<u32 Flags, u32 Depth, u32 Semi, bool DitherOn, bool MaskFast>
static alwaysinline auto runTexturedTriangleSpan(GPU::Render& render, const TriangleSpanState& state,
                                                 s32 screenX, s32 width) -> void {
  TriangleSpanPainter<Flags, Depth, Semi, DitherOn, MaskFast, false> painter(state);
  render.writeSpan(screenX, state.screenY, width, painter);
}

template<u32 Flags, u32 Depth, u32 Semi, bool DitherOn>
static auto drawTexturedTriangleSpanMask(GPU::Render& render, const TriangleSpanState& state,
                                         s32 screenX, s32 width, bool maskFast) -> void {
  if(maskFast) runTexturedTriangleSpan<Flags, Depth, Semi, DitherOn, true>(render, state, screenX, width);
  else runTexturedTriangleSpan<Flags, Depth, Semi, DitherOn, false>(render, state, screenX, width);
}

template<u32 Flags, u32 Depth, u32 Semi>
static auto drawTexturedTriangleSpanDither(GPU::Render& render, const TriangleSpanState& state,
                                           s32 screenX, s32 width, bool dithering, bool maskFast) -> void {
  if constexpr(Flags & GPU::Dither) {
    if(dithering) drawTexturedTriangleSpanMask<Flags, Depth, Semi, true>(render, state, screenX, width, maskFast);
    else drawTexturedTriangleSpanMask<Flags, Depth, Semi, false>(render, state, screenX, width, maskFast);
  } else {
    drawTexturedTriangleSpanMask<Flags, Depth, Semi, false>(render, state, screenX, width, maskFast);
  }
}

template<u32 Flags, u32 Depth>
static auto drawTexturedTriangleSpanSemi(GPU::Render& render, const TriangleSpanState& state,
                                         s32 screenX, s32 width, u32 semi, bool dithering, bool maskFast) -> void {
  if constexpr(Flags & GPU::Alpha) {
    switch(semi) {
    case 0: drawTexturedTriangleSpanDither<Flags, Depth, 0>(render, state, screenX, width, dithering, maskFast); break;
    case 1: drawTexturedTriangleSpanDither<Flags, Depth, 1>(render, state, screenX, width, dithering, maskFast); break;
    case 2: drawTexturedTriangleSpanDither<Flags, Depth, 2>(render, state, screenX, width, dithering, maskFast); break;
    default: drawTexturedTriangleSpanDither<Flags, Depth, 3>(render, state, screenX, width, dithering, maskFast); break;
    }
  } else {
    drawTexturedTriangleSpanDither<Flags, Depth, 0>(render, state, screenX, width, dithering, maskFast);
  }
}

template<u32 Flags>
static auto drawTexturedTriangleSpan(GPU::Render& render, const TriangleSpanState& state,
                                     s32 screenX, s32 width, u32 textureDepth, u32 semi,
                                     bool dithering) -> void {
  bool maskFast = !state.checkMask && !state.forceMask;
  if(textureDepth == 0) {
    drawTexturedTriangleSpanSemi<Flags, 0>(render, state, screenX, width, semi, dithering, maskFast);
  } else if(textureDepth == 1) {
    drawTexturedTriangleSpanSemi<Flags, 1>(render, state, screenX, width, semi, dithering, maskFast);
  } else {
    drawTexturedTriangleSpanSemi<Flags, 2>(render, state, screenX, width, semi, dithering, maskFast);
  }
}

template<u32 Flags, u32 Semi, bool DitherOn, bool MaskFast>
static alwaysinline auto runUntexturedTriangleSpan(GPU::Render& render, const TriangleSpanState& state,
                                                   s32 screenX, s32 width) -> void {
  (void)render;
  TriangleSpanPainter<Flags, 0, Semi, DitherOn, MaskFast> painter(state);
  u16* row = gpu.vram2D[state.screenY & 511];
  if(screenX + width <= 1024) {
    u16* destination = row + screenX;
    for(s32 i = 0; i < width; i++) painter(screenX + i, destination + i);
  } else {
    for(s32 i = 0; i < width; i++) painter(screenX + i, row + ((screenX + i) & 1023));
  }
}

template<u32 Flags, u32 Semi, bool DitherOn>
static auto drawUntexturedTriangleSpanMask(GPU::Render& render, const TriangleSpanState& state,
                                           s32 screenX, s32 width, bool maskFast) -> void {
  if(maskFast) runUntexturedTriangleSpan<Flags, Semi, DitherOn, true>(render, state, screenX, width);
  else runUntexturedTriangleSpan<Flags, Semi, DitherOn, false>(render, state, screenX, width);
}

template<u32 Flags, u32 Semi>
static auto drawUntexturedTriangleSpanDither(GPU::Render& render, const TriangleSpanState& state,
                                             s32 screenX, s32 width, bool dithering, bool maskFast) -> void {
  if constexpr(Flags & GPU::Dither) {
    if(dithering) drawUntexturedTriangleSpanMask<Flags, Semi, true>(render, state, screenX, width, maskFast);
    else drawUntexturedTriangleSpanMask<Flags, Semi, false>(render, state, screenX, width, maskFast);
  } else {
    drawUntexturedTriangleSpanMask<Flags, Semi, false>(render, state, screenX, width, maskFast);
  }
}

template<u32 Flags>
static auto drawUntexturedTriangleSpan(GPU::Render& render, const TriangleSpanState& state,
                                       s32 screenX, s32 width, u32 semi, bool dithering) -> void {
  bool maskFast = !state.checkMask && !state.forceMask;
  if constexpr(Flags & GPU::Alpha) {
    switch(semi) {
    case 0: drawUntexturedTriangleSpanDither<Flags, 0>(render, state, screenX, width, dithering, maskFast); break;
    case 1: drawUntexturedTriangleSpanDither<Flags, 1>(render, state, screenX, width, dithering, maskFast); break;
    case 2: drawUntexturedTriangleSpanDither<Flags, 2>(render, state, screenX, width, dithering, maskFast); break;
    default: drawUntexturedTriangleSpanDither<Flags, 3>(render, state, screenX, width, dithering, maskFast); break;
    }
  } else {
    drawUntexturedTriangleSpanDither<Flags, 0>(render, state, screenX, width, dithering, maskFast);
  }
}

template<u32 Flags, u32 Depth, u32 Semi, bool MaskFast>
static alwaysinline auto runTexturedRectangleSpan(GPU::Render& render, const TriangleSpanState& state,
                                                  s32 screenX, s32 width) -> void {
  TriangleSpanPainter<Flags, Depth, Semi, false, MaskFast, true> painter(state);
  render.writeSpan(screenX, state.screenY, width, painter);
}

template<u32 Flags, u32 Depth, u32 Semi>
static auto drawTexturedRectangleSpanMask(GPU::Render& render, const TriangleSpanState& state,
                                          s32 screenX, s32 width, bool maskFast) -> void {
  if(maskFast) runTexturedRectangleSpan<Flags, Depth, Semi, true>(render, state, screenX, width);
  else runTexturedRectangleSpan<Flags, Depth, Semi, false>(render, state, screenX, width);
}

template<u32 Flags, u32 Depth>
static auto drawTexturedRectangleSpanSemi(GPU::Render& render, const TriangleSpanState& state,
                                          s32 screenX, s32 width, u32 semi, bool maskFast) -> void {
  if constexpr(Flags & GPU::Alpha) {
    switch(semi) {
    case 0: drawTexturedRectangleSpanMask<Flags, Depth, 0>(render, state, screenX, width, maskFast); break;
    case 1: drawTexturedRectangleSpanMask<Flags, Depth, 1>(render, state, screenX, width, maskFast); break;
    case 2: drawTexturedRectangleSpanMask<Flags, Depth, 2>(render, state, screenX, width, maskFast); break;
    default: drawTexturedRectangleSpanMask<Flags, Depth, 3>(render, state, screenX, width, maskFast); break;
    }
  } else {
    drawTexturedRectangleSpanMask<Flags, Depth, 0>(render, state, screenX, width, maskFast);
  }
}

template<u32 Flags>
static auto drawTexturedRectangleSpan(GPU::Render& render, const TriangleSpanState& state,
                                      s32 screenX, s32 width, u32 textureDepth, u32 semi) -> void {
  bool maskFast = !state.checkMask && !state.forceMask;
  if(textureDepth == 0) {
    drawTexturedRectangleSpanSemi<Flags, 0>(render, state, screenX, width, semi, maskFast);
  } else if(textureDepth == 1) {
    drawTexturedRectangleSpanSemi<Flags, 1>(render, state, screenX, width, semi, maskFast);
  } else {
    drawTexturedRectangleSpanSemi<Flags, 2>(render, state, screenX, width, semi, maskFast);
  }
}

template<u32 Flags>
auto GPU::Render::line() -> void {
  if(gpu.vulkanCapturing) gpu.vulkanBeginGroup();
  const bool hi = gpu.vulkanCapturingHi;
  const s32 hiScale = hi ? gpu.vulkanCaptureScale : 1;
  if(v0.x > v1.x || (v0.x == v1.x && v0.y != v1.y)) swap(v0, v1);

  Point d = {v1.x - v0.x, v1.y - v0.y};
  if(abs(d.x) >= 1024 * hiScale || abs(d.y) >= 512 * hiScale) return;

  s32 steps = abs(d.x) > abs(d.y) ? abs(d.x) : abs(d.y);
  if(steps == 0) {
    Point point{(hi ? (s32)(v0.x + drawingAreaOffsetX) : (s32)i11(v0.x + drawingAreaOffsetX)),
                (hi ? (s32)(v0.y + drawingAreaOffsetY) : (s32)i11(v0.y + drawingAreaOffsetY))};
    if(point.x >= drawingAreaOriginX1 && point.x <= drawingAreaOriginX2
    && point.y >= drawingAreaOriginY1 && point.y <= drawingAreaOriginY2) {
      if(gpu.vulkanCapturing) {
        s32 yParity = hi ? point.y / hiScale : point.y;
        if(!(interlacedRendering && (yParity & 1) == activeLineLSB)) {
          if(hi) {
            gpu.vulkanCaptureHiSpan(0, point.x, point.y, 1, 0, 0, 0, 0, 0,
                                    (s32)v0.r << 16, (s32)v0.g << 16, (s32)v0.b << 16, 0, 0);
          } else {
            gpu.vulkanCaptureSpan(0, point.x, point.y, 1, 0, 0, 0, 0, 0,
                                  (s32)v0.r << 12, (s32)v0.g << 12, (s32)v0.b << 12, 0, 0);
          }
        }
        return;
      }
      return pixel<Flags | Dither>(point, v0);
    }
    return;
  }

  static constexpr s32 VertexBits = 32;
  static constexpr s64 VertexHalf = 1ll << (VertexBits - 1);
  static constexpr s64 VertexBias = 1024;
  static constexpr s64 VertexFixedMask = (1ll << (11 + VertexBits)) - 1;
  static constexpr s64 VertexFixedSign = 1ll << (10 + VertexBits);

  auto divide = [](s64 delta, s32 steps) -> s64 {
    return delta / steps + (delta % steps ? (delta > 0 ? 1 : -1) : 0);
  };

  s64 dx = divide(s64(d.x) << VertexBits, steps);
  s64 dy = divide(s64(d.y) << VertexBits, steps);
  s64 x = (s64(v0.x) << VertexBits) + VertexHalf - VertexBias;
  s64 y = (s64(v0.y) << VertexBits) + VertexHalf - (dy < 0 ? VertexBias : 0);

  x += s64(drawingAreaOffsetX) << VertexBits;
  y += s64(drawingAreaOffsetY) << VertexBits;

  auto clipFixed = [](s64 value) -> s64 {
    value &= VertexFixedMask;
    if(value & VertexFixedSign) value |= ~VertexFixedMask;
    return value;
  };
  if(!hi) {
    x = clipFixed(x);
    y = clipFixed(y);
  }

  int shift = hi ? 16 : 12;
  s32 r = (v0.r << shift) | (1 << (shift - 1));
  s32 g = (v0.g << shift) | (1 << (shift - 1));
  s32 b = (v0.b << shift) | (1 << (shift - 1));
  s32 dr = 0;
  s32 dg = 0;
  s32 db = 0;
  if constexpr(Flags & Shade) {
    dr = ((v1.r - v0.r) << shift) / steps;
    dg = ((v1.g - v0.g) << shift) / steps;
    db = ((v1.b - v0.b) << shift) / steps;
  }

  u32 pixels = 0;
  for(u32 step : range((u32)steps + 1)) {
    Point point{s32(x >> VertexBits), s32(y >> VertexBits)};
    if(point.x >= drawingAreaOriginX1 && point.x <= drawingAreaOriginX2
    && point.y >= drawingAreaOriginY1 && point.y <= drawingAreaOriginY2) {
      if(gpu.vulkanCapturing) {
        s32 yParity = hi ? point.y / hiScale : point.y;
        if(!(interlacedRendering && (yParity & 1) == activeLineLSB)) {
          if(hi) gpu.vulkanCaptureHiSpan(0, point.x, point.y, 1, 0, 0, 0, 0, 0, r, g, b, 0, 0);
          else gpu.vulkanCaptureSpan(0, point.x, point.y, 1, 0, 0, 0, 0, 0, r, g, b, 0, 0);
        }
      } else {
        pixel<Flags | Dither>(point, Color::fromRGB(r >> shift, g >> shift, b >> shift));
      }
    }
    x += dx, y += dy;
    if constexpr(Flags & Shade) r += dr, g += dg, b += db;
    pixels++;
  }

//io.pcounter += cost<Flags | Line>(pixels);
}

template<u32 Flags>
auto GPU::Render::triangle() -> void {
  if(gpu.vulkanCapturing) gpu.vulkanBeginGroup();
  static constexpr u32 Dithering = ((
    ((Flags & Shade) && !((Flags & Texture) && (Flags & Raw)))
    || ((Flags & Texture) && !(Flags & Raw))
  ) && !(Flags & Rectangle)) ? Dither : 0;
  static constexpr u32 DrawFlags = Flags | Dithering;
  static constexpr s32 EdgeBits = 20;
  static constexpr s64 EdgeFraction = (1ll << EdgeBits) - 1;

  if constexpr(Flags & Texture) if(!gpu.vulkanCapturing) loadCLUTCache();

  const bool hi = gpu.vulkanCapturingHi;
  const s32 hiScale = hi ? gpu.vulkanCaptureScale : 1;
  const int shift = hi ? 16 : 12;
  const s64 half = 1ll << (shift - 1);
  auto g0 = v0;
  auto g1 = v1;
  auto g2 = v2;

  s32 signedArea = drawableArea(g0, g1, g2);
  s32 area = signedArea;
  if(area == 0) return;  //do not render colinear triangles
  if(area < 0) swap(g1, g2), area = -area;

  Delta dr{}, dg{}, db{}, du{}, dv{};
  s64 rBase = s64(g0.r) << shift;
  s64 gBase = s64(g0.g) << shift;
  s64 bBase = s64(g0.b) << shift;
  s64 uBase = 0;
  s64 vBase = 0;

  if constexpr(Flags & Shade) {
    s32 r[3] = {g0.r, g1.r, g2.r};
    s32 g[3] = {g0.g, g1.g, g2.g};
    s32 b[3] = {g0.b, g1.b, g2.b};
    dr = delta(g0, g1, g2, r, area);
    dg = delta(g0, g1, g2, g, area);
    db = delta(g0, g1, g2, b, area);
  }

  if constexpr(Flags & Texture) {
    s32 u[3] = {g0.u, g1.u, g2.u};
    s32 v[3] = {g0.v, g1.v, g2.v};
    du = delta(g0, g1, g2, u, area);
    dv = delta(g0, g1, g2, v, area);
  }

  auto xs0 = v0, xs1 = v1, xs2 = v2;
  if(xs1.y < xs0.y) swap(xs0, xs1);
  if(xs2.y < xs1.y) swap(xs1, xs2);
  if(xs1.y < xs0.y) swap(xs0, xs1);
  if(signedArea < 0) swap(xs0, xs2);
  if(xs1.x < xs0.x) swap(xs0, xs1);
  if(xs2.x < xs1.x) swap(xs1, xs2);
  if(xs1.x < xs0.x) swap(xs0, xs1);

  if constexpr(Flags & Shade) {
    rBase = (s64(xs0.r) << shift) + half;
    gBase = (s64(xs0.g) << shift) + half;
    bBase = (s64(xs0.b) << shift) + half;
  }
  if constexpr(Flags & Texture) {
    uBase = (s64(xs0.u) << shift) + half;
    vBase = (s64(xs0.v) << shift) + half;
  }

  struct Edge {
    s32 y0 = 0;
    s32 y1 = 0;
    s64 x = 0;
    s64 step = 0;
    bool active = false;
  };

  auto makeEdge = [&](Vertex from, Vertex to) -> Edge {
    Edge edge;
    if(from.y == to.y) return edge;
    s32 height = abs(to.y - from.y);
    edge.y0 = from.y;
    edge.y1 = to.y;
    edge.x = (s64(from.x) << EdgeBits) | EdgeFraction;
    edge.step = (s64(to.x - from.x) << EdgeBits) / height;
    if(edge.step < 0) edge.step--;
    if(to.y < from.y) edge.step = -edge.step;
    edge.active = true;
    return edge;
  };

  auto edgeXAt = [&](Edge edge, s32 y) -> s64 {
    return edge.x + edge.step * (y - edge.y0);
  };

  auto drawSpan = [&](s32 y, s32 xStart, s32 xEnd) -> u32 {
    if(xEnd <= xStart) return 0;
    s32 screenX = hi ? (s32)(xStart + drawingAreaOffsetX) : (s32)i11(xStart + drawingAreaOffsetX);
    s32 screenY = hi ? xs0.y + drawingAreaOffsetY + (y - xs0.y)
                     : i11(xs0.y + drawingAreaOffsetY) + (y - xs0.y);
    s32 baseX = hi ? (s32)(xs0.x + drawingAreaOffsetX) : (s32)i11(xs0.x + drawingAreaOffsetX);
    s32 baseY = hi ? (s32)(xs0.y + drawingAreaOffsetY) : (s32)i11(xs0.y + drawingAreaOffsetY);
    s64 rPoint = rBase + s64(dr.x) * (screenX - baseX) + s64(dr.y) * (screenY - baseY);
    s64 gPoint = gBase + s64(dg.x) * (screenX - baseX) + s64(dg.y) * (screenY - baseY);
    s64 bPoint = bBase + s64(db.x) * (screenX - baseX) + s64(db.y) * (screenY - baseY);
    s64 uPoint = uBase + s64(du.x) * (screenX - baseX) + s64(du.y) * (screenY - baseY);
    s64 vPoint = vBase + s64(dv.x) * (screenX - baseX) + s64(dv.y) * (screenY - baseY);

    s32 skip = max(0, drawingAreaOriginX1 - screenX);
    s32 width = min(xEnd - xStart - skip, drawingAreaOriginX2 + 1 - (screenX + skip));
    if(width <= 0 || screenY < drawingAreaOriginY1 || screenY > drawingAreaOriginY2) return 0;
    screenX += skip;
    if constexpr(Flags & Shade) {
      rPoint += s64(dr.x) * skip, gPoint += s64(dg.x) * skip, bPoint += s64(db.x) * skip;
    }
    if constexpr(Flags & Texture) {
      uPoint += s64(du.x) * skip, vPoint += s64(dv.x) * skip;
    }
    s32 yParity = hi ? screenY / hiScale : screenY;
    if(interlacedRendering && (yParity & 1) == activeLineLSB) return 0;

    if(gpu.vulkanCapturing) {
      auto fitsS32 = [](s64 value) -> bool {
        return value >= (s64)(-2147483648ll) && value <= (s64)2147483647ll;
      };
      if(!fitsS32(rPoint) || !fitsS32(gPoint) || !fitsS32(bPoint) ||
         !fitsS32(uPoint) || !fitsS32(vPoint)) gpu.vulkanCaptureFail();
      if(hi) {
        gpu.vulkanCaptureHiSpan(0, screenX, screenY, width, dr.x, dg.x, db.x, du.x, dv.x,
                                (s32)rPoint, (s32)gPoint, (s32)bPoint, (s32)uPoint, (s32)vPoint);
      } else {
        gpu.vulkanCaptureSpan(0, screenX, screenY, width, dr.x, dg.x, db.x, du.x, dv.x,
                              (s32)rPoint, (s32)gPoint, (s32)bPoint, (s32)uPoint, (s32)vPoint);
      }
      return (u32)width;
    }

    TriangleSpanState span;
    span.drx = dr.x;
    span.dgx = dg.x;
    span.dbx = db.x;
    span.dux = du.x;
    span.dvx = dv.x;
    span.rPoint = rPoint; span.gPoint = gPoint; span.bPoint = bPoint;
    span.uPoint = uPoint; span.vPoint = vPoint;
    span.flatColor = Color::fromRGB(g0.r, g0.g, g0.b);
    span.screenY = screenY;
    span.checkMask = checkMaskBit;
    span.forceMask = forceMaskBit;
    u32 dummyCycles = 0;
    u32 dummyBlend = 0;
    if constexpr(Flags & Texture) {
      span.texel = makeRenderTexelState(*this, dummyCycles);
      span.textureBlendPixels = timingPrecomputed ? &dummyBlend : &gpu.renderer.textureBlendPixels;
      drawTexturedTriangleSpan<DrawFlags>(*this, span, screenX, width, textureDepth, semiTransparency, dithering);
    } else {
      drawUntexturedTriangleSpan<DrawFlags>(*this, span, screenX, width, semiTransparency, dithering);
    }
    return (u32)width;
  };

  auto drawPart = [&](s32 yStart, s32 yEnd, Edge left, Edge right) -> u32 {
    if(yEnd == yStart) return 0;
    u32 pixels = 0;
    bool up = yEnd < yStart;
    s32 step = up ? -1 : 1;
    s32 y = yStart - s32(up);
    s64 xa = edgeXAt(left, y);
    s64 xb = edgeXAt(right, y);
    const s64 leftDelta = up ? -left.step : left.step;
    const s64 rightDelta = up ? -right.step : right.step;
    for(s32 row = yStart; row != yEnd; row += step, y += step, xa += leftDelta, xb += rightDelta) {
      if(xa < xb) {
        pixels += drawSpan(y, s32(xa >> EdgeBits), s32(xb >> EdgeBits));
      }
    }
    return pixels;
  };

  u32 pixels = 0;
  auto t0 = g0, t1 = g1, t2 = g2;
  if(t1.y < t0.y) swap(t0, t1);
  if(t2.y < t1.y) swap(t1, t2);
  if(t1.y < t0.y) swap(t0, t1);

  if(t0.y != t2.y) {
    bool minorLeft = weight(t0, t1, t2) < 0;
    auto part = [&](s32 start, s32 end, Edge minor, Edge major) {
      return minorLeft ? drawPart(start, end, minor, major) : drawPart(start, end, major, minor);
    };
    if(xs0.y == t0.y) {
      auto major = makeEdge(t0, t2);
      pixels += part(t0.y, t1.y, makeEdge(t0, t1), major);
      pixels += part(t1.y, t2.y, makeEdge(t1, t2), major);
    } else if(xs0.y == t2.y) {
      auto major = makeEdge(t2, t0);
      pixels += part(t2.y, t1.y, makeEdge(t2, t1), major);
      pixels += part(t1.y, t0.y, makeEdge(t1, t0), major);
    } else {
      auto major = makeEdge(t0, t2);
      pixels += part(t1.y, t2.y, makeEdge(t1, t2), major);
      pixels += part(t1.y, t0.y, makeEdge(t1, t0), major);
    }
  }

//io.pcounter += cost<Flags>(pixels);
}

template<u32 Flags>
auto GPU::Render::quadrilateral() -> void {
  auto q0 = v0, q1 = v1, q2 = v2, q3 = v3;
  v0 = q0, v1 = q1, v2 = q2;
  triangle<Flags>();
  v0 = q1, v1 = q2, v2 = q3;
  triangle<Flags>();

  v0 = q0, v1 = q1, v2 = q2, v3 = q3;
}

template<u32 Flags>
auto GPU::Render::rectangle() -> void {
  if(gpu.vulkanCapturing) gpu.vulkanBeginGroup();
  if constexpr(Flags & Texture) if(!gpu.vulkanCapturing) loadCLUTCache();

  const bool hi = gpu.vulkanCapturingHi;
  const s32 hiScale = hi ? gpu.vulkanCaptureScale : 1;
  s32 x0 = (hi ? (s32)(v0.x + drawingAreaOffsetX) : (s32)i11(v0.x + drawingAreaOffsetX));
  s32 y0 = (hi ? (s32)(v0.y + drawingAreaOffsetY) : (s32)i11(v0.y + drawingAreaOffsetY));
  s32 x1 = x0 + size.w;
  s32 y1 = y0 + size.h;
  if(size.w == 0 || size.h == 0) return;
  if(x1 <= drawingAreaOriginX1 || y1 <= drawingAreaOriginY1) return;
  if(x0 > drawingAreaOriginX2 || y0 > drawingAreaOriginY2) return;

  s32 u = v0.u;
  s32 v = v0.v;
  s32 uinc = 1;
  s32 vinc = 1;

  if constexpr(Flags & Texture) {
    texelErrorMask = !textureFlipX && (v0.u & 1) ? (textureDepth < 2 ? 0x07 : 0x03) : 0;
    if(textureFlipX) {
      u = v0.u | 1;
      uinc = -1;
    }
    if(textureFlipY) {
      vinc = -1;
    }
  }

  s32 xStart = max(x0, drawingAreaOriginX1);
  s32 yStart = max(y0, drawingAreaOriginY1);
  s32 xEnd = min(x1, drawingAreaOriginX2 + 1);
  s32 yEnd = min(y1, drawingAreaOriginY2 + 1);
  if constexpr(Flags & Texture) {
    if(hi) {
      u += ((xStart - x0) / hiScale) * uinc;
      v += ((yStart - y0) / hiScale) * vinc;
    } else {
      u += (xStart - x0) * uinc;
      v += (yStart - y0) * vinc;
    }
  }

  if(hi) {
    s32 sourceYStart = yStart / hiScale;
    for(s32 y = yStart; y < yEnd; y++) {
      s32 sourceRow = y / hiScale;
      if(interlacedRendering && (sourceRow & 1) == activeLineLSB) continue;
      s32 rowV = 0;
      if constexpr(Flags & Texture) rowV = v + (sourceRow - sourceYStart) * vinc;
      gpu.vulkanCaptureHiSpan(0, xStart, y, xEnd - xStart, 0, 0, 0,
                              (Flags & Texture) ? uinc : 0, 0, 0, 0, 0,
                              (Flags & Texture) ? u : 0, (Flags & Texture) ? rowV : 0);
    }
    if constexpr(Flags & Texture) texelErrorMask = 0;
    return;
  }

  const Color flatColor = Color::fromRGB(v0.r, v0.g, v0.b);
  for(s32 y : range(yStart, yEnd)) {
    if(interlacedRendering && (y & 1) == activeLineLSB) {
      if constexpr(Flags & Texture) v += vinc;
      continue;
    }
    if(gpu.vulkanCapturing) {
      s32 dux = (Flags & Texture) ? (uinc << 12) : 0;
      s32 uPoint = (Flags & Texture) ? s32(s64(u8(u)) << 12) : 0;
      s32 vPoint = (Flags & Texture) ? s32(s64(u8(v)) << 12) : 0;
      gpu.vulkanCaptureSpan(0, xStart, y, xEnd - xStart, 0, 0, 0, dux, 0,
                            0, 0, 0, uPoint, vPoint);
      if constexpr(Flags & Texture) v += vinc;
      continue;
    }
    TriangleSpanState span;
    span.flatColor = flatColor;
    span.screenY = y;
    span.checkMask = checkMaskBit;
    span.forceMask = forceMaskBit;
    u32 dummyCycles = 0;
    u32 dummyBlend = 0;
    if constexpr(Flags & Texture) {
      span.texel = makeRenderTexelState(*this, dummyCycles);
      span.textureBlendPixels = timingPrecomputed ? &dummyBlend : &gpu.renderer.textureBlendPixels;
      span.uPoint = s64(u8(u)) << 12;
      span.vPoint = s64(u8(v)) << 12;
      span.dux = uinc << 12;
      drawTexturedRectangleSpan<Flags | Rectangle>(*this, span, xStart, xEnd - xStart, textureDepth, semiTransparency);
    } else {
      drawUntexturedTriangleSpan<Flags | Rectangle>(*this, span, xStart, xEnd - xStart, semiTransparency, false);
    }
    if constexpr(Flags & Texture) v += vinc;
  }

  if constexpr(Flags & Texture) {
    texelErrorMask = 0;
  }

}

template<u32 Flags>
auto GPU::Render::fill() -> void {
  auto color = v0.to16();
  for(u32 y : range(size.h)) {
    if(interlacedRendering && (((y + v0.y) & 1) == activeLineLSB)) continue;
    for(u32 x : range(size.w)) {
      u32 vy = (y + v0.y) & 511;
      u32 vx = (x + v0.x) & 1023;
      gpu.vram2D[vy][vx] = color;
    }
  }
//io.pcounter += cost<Flags>(size.width * size.height);
}

static constexpr double FittedWidth = 320.0;

auto GPU::drawCycles(const Render& render) const -> u32 {
  u32 command = render.command;
  bool semi = command & 2;
  bool textured = command & 4;
  double perPixel = 0.0;
  double perScanline = 0.0;
  u32 pixels = 0;
  u32 scanlines = 0;

  double setup = 0.0;
  if(command >= 0x20 && command <= 0x3f) {
    bool quad = command & 8, shaded = command & 0x10;
    setup = quad ? (shaded ? (textured ? 495 : 335) : (textured ? 215 : 50))
                 : (shaded ? (textured ? 295 : 200) : (textured ? 130 : 50));
  } else if(command >= 0x40 && command <= 0x5f) {
    setup = command & 0x10 ? 125 : 60;
  } else if(command >= 0x60 && command <= 0x7f) {
    setup = 50;
  }
  setup *= CpuToGpuClocks;

  if(command == 0x02) {
    pixels = render.size.w * render.size.h;
    scanlines = render.size.h;
    setup = 10 * CpuToGpuClocks;
    perScanline = 5 * CpuToGpuClocks;
    perPixel = 0.137 - perScanline / FittedWidth;
  } else if(command >= 0x20 && command <= 0x3f) {
    s32 first = render.drawableArea(render.v0, render.v1, render.v2);
    s32 second = command & 8 ? render.drawableArea(render.v1, render.v2, render.v3) : 0;
    if(!first && !second) return (u32)setup;
    pixels = (u32)abs(first) >> 1;
    if(second) pixels += (u32)abs(second) >> 1;
    s32 ox = render.drawingAreaOffsetX, oy = render.drawingAreaOffsetY;
    Point origin = first ? render.v0 : render.v1;
    s32 x0 = origin.x + ox, x1 = x0, y0 = origin.y + oy, y1 = y0;
    auto extend = [&](const Vertex& v) {
      x0 = min(x0, v.x + ox); x1 = max(x1, v.x + ox);
      y0 = min(y0, v.y + oy); y1 = max(y1, v.y + oy);
    };
    extend(render.v1); extend(render.v2);
    if(second) extend(render.v3);
    s64 full = (s64)(x1 - x0 + 1) * (y1 - y0 + 1);
    s32 cx0 = max(x0, render.drawingAreaOriginX1), cx1 = min(x1, render.drawingAreaOriginX2);
    s32 cy0 = max(y0, render.drawingAreaOriginY1), cy1 = min(y1, render.drawingAreaOriginY2);
    s64 clipped = (s64)max(0, cx1 - cx0 + 1) * max(0, cy1 - cy0 + 1);
    if(!clipped) return (u32)(setup + (y1 - y0 + 1) * CpuToGpuClocks);
    if(full > 0) pixels = (u32)((s64)pixels * clipped / full);
    scanlines = max(0, min(cy1, y1) - max(cy0, y0) + 1);
    bool quad = command & 8, shaded = command & 0x10;
    double row = quad ? (semi && !textured && !shaded ? 11 : (shaded || textured ? (shaded && textured ? 4 : 3) : 5))
                      : (semi && !textured && !shaded ? 5 : (semi ? 3 : 2));
    perScanline = row * CpuToGpuClocks;
    perPixel = (textured || (command & 0x10) ? 1.746 : (semi ? 1.314 : 0.873)) - perScanline / FittedWidth;
  } else if(command >= 0x40 && command <= 0x5f) {
    s32 dx = render.v1.x - render.v0.x, dy = render.v1.y - render.v0.y;
    if(abs(dx) >= 1024 || abs(dy) >= 512) return (u32)setup;
    s32 x0 = i11(render.v0.x + render.drawingAreaOffsetX);
    s32 y0 = i11(render.v0.y + render.drawingAreaOffsetY);
    s32 x1 = i11(render.v1.x + render.drawingAreaOffsetX);
    s32 y1 = i11(render.v1.y + render.drawingAreaOffsetY);
    if(max(x0, x1) < render.drawingAreaOriginX1 || min(x0, x1) > render.drawingAreaOriginX2
    || max(y0, y1) < render.drawingAreaOriginY1 || min(y0, y1) > render.drawingAreaOriginY2) return (u32)setup;
    pixels = max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy);
    perPixel = 1.0;
  } else if(command >= 0x60 && command <= 0x7f) {
    s32 x0 = i11(render.v0.x + render.drawingAreaOffsetX);
    s32 y0 = i11(render.v0.y + render.drawingAreaOffsetY);
    s32 x1 = x0 + render.size.w;
    s32 y1 = y0 + render.size.h;
    u32 width = max(0, min(x1, render.drawingAreaOriginX2 + 1) - max(x0, render.drawingAreaOriginX1));
    u32 height = max(0, min(y1, render.drawingAreaOriginY2 + 1) - max(y0, render.drawingAreaOriginY1));
    if(!width || !height) return (u32)setup;
    pixels = width * height;
    scanlines = height;
    perScanline = (!textured && semi ? 8 : 2) * CpuToGpuClocks;
    perPixel = (!textured && semi ? 1.298 : 0.858) - perScanline / FittedWidth;
  } else {
    return 0;
  }

  if(render.interlacedRendering && ((command >= 0x20 && command <= 0x3f)
                               || (command >= 0x60 && command <= 0x7f))) {
    pixels /= 2;
    if(scanlines) scanlines = max(1u, scanlines / 2);
  }

  return (u32)(pixels * perPixel + scanlines * perScanline + setup);
}

template<u32 Flags>
auto GPU::Render::cost(u32 pixels) const -> u32 {
  //for now, do not emulate GPU overhead timing ...
  return 1;

  //below numbers are based off timings from ps1-tests/gpu/bandwidth.
  //the numbers are off by a factor of three in other games, however.
  if(Flags & Fill) {
    return pixels * 0.081;
  } else if(Flags & Line) {
    //todo: need to benchmark line drawing speeds
    return pixels * 0.500;
  } else if(Flags & Rectangle) {
    if(Flags & Texture) {
      if(Flags & Alpha) {
        return pixels * 1.497;
      } else {
        return pixels * 1.188;
      }
    } else {
      if(Flags & Alpha) {
        return pixels * 0.797;
      } else {
        return pixels * 0.530;
      }
    }
  } else {
    if(Flags & Texture) {
      if(Flags & Alpha) {
        return pixels * 3.463;
      } else {
        return pixels * 2.980;
      }
    } else {
      if(Flags & Alpha) {
        return pixels * 0.812;
      } else {
        return pixels * 0.538;
      }
    }
  }
}

auto GPU::Render::execute() -> void {
  switch(command) {
  case 0x102: return gpu.invalidateTextureCache();
  case 0x103: return gpu.invalidateCache();
  case 0x02: return fill<Fill>();
  case 0x20: return triangle<None>();
  case 0x21: return triangle<Raw>();
  case 0x22: return triangle<Alpha>();
  case 0x23: return triangle<Alpha | Raw>();
  case 0x24: return triangle<Texture>();
  case 0x25: return triangle<Texture | Raw>();
  case 0x26: return triangle<Texture | Alpha>();
  case 0x27: return triangle<Texture | Alpha | Raw>();
  case 0x28: return quadrilateral<None>();
  case 0x29: return quadrilateral<Raw>();
  case 0x2a: return quadrilateral<Alpha>();
  case 0x2b: return quadrilateral<Alpha | Raw>();
  case 0x2c: return quadrilateral<Texture>();
  case 0x2d: return quadrilateral<Texture | Raw>();
  case 0x2e: return quadrilateral<Texture | Alpha>();
  case 0x2f: return quadrilateral<Texture | Alpha | Raw>();
  case 0x30: return triangle<Shade>();
  case 0x31: return triangle<Shade | Raw>();
  case 0x32: return triangle<Shade | Alpha>();
  case 0x33: return triangle<Shade | Alpha | Raw>();
  case 0x34: return triangle<Shade | Texture>();
  case 0x35: return triangle<Shade | Texture | Raw>();
  case 0x36: return triangle<Shade | Texture | Alpha>();
  case 0x37: return triangle<Shade | Texture | Alpha | Raw>();
  case 0x38: return quadrilateral<Shade>();
  case 0x39: return quadrilateral<Shade | Raw>();
  case 0x3a: return quadrilateral<Shade | Alpha>();
  case 0x3b: return quadrilateral<Shade | Alpha | Raw>();
  case 0x3c: return quadrilateral<Shade | Texture>();
  case 0x3d: return quadrilateral<Shade | Texture | Raw>();
  case 0x3e: return quadrilateral<Shade | Texture | Alpha>();
  case 0x3f: return quadrilateral<Shade | Texture | Alpha | Raw>();
  case 0x40: case 0x41: case 0x44: case 0x45: return line<None>();
  case 0x42: case 0x43: case 0x46: case 0x47: return line<Alpha>();
  case 0x48: case 0x49: case 0x4c: case 0x4d: return line<None>();
  case 0x4a: case 0x4b: case 0x4e: case 0x4f: return line<Alpha>();
  case 0x50: case 0x51: case 0x54: case 0x55: return line<Shade>();
  case 0x52: case 0x53: case 0x56: case 0x57: return line<Shade | Alpha>();
  case 0x58: case 0x59: case 0x5c: case 0x5d: return line<Shade>();
  case 0x5a: case 0x5b: case 0x5e: case 0x5f: return line<Shade | Alpha>();
  case 0x60: case 0x68: case 0x70: case 0x78: return rectangle<None>();
  case 0x61: case 0x69: case 0x71: case 0x79: return rectangle<Raw>();
  case 0x62: case 0x6a: case 0x72: case 0x7a: return rectangle<Alpha>();
  case 0x63: case 0x6b: case 0x73: case 0x7b: return rectangle<Alpha | Raw>();
  case 0x64: case 0x6c: case 0x74: case 0x7c: return rectangle<Texture>();
  case 0x65: case 0x6d: case 0x75: case 0x7d: return rectangle<Texture | Raw>();
  case 0x66: case 0x6e: case 0x76: case 0x7e: return rectangle<Texture | Alpha>();
  case 0x67: case 0x6f: case 0x77: case 0x7f: return rectangle<Texture | Alpha | Raw>();
  }
}

static auto completedAtLeast(u32 completed, u32 target) -> bool {
  return s32(completed - target) >= 0;
}

auto GPU::Renderer::queue(Render& render) -> u32 {
  if constexpr(Accuracy::GPU::Threaded) {
    if(unlikely(!fifo.write(render))) {
      if(unlikely(self.stats.enabled.load(std::memory_order_relaxed))) self.stats.queueFullWaits.fetch_add(1, std::memory_order_relaxed);
      do { std::this_thread::yield(); } while(!fifo.write(render));
    }
    u32 sequence = workSequence.fetch_add(1, std::memory_order_seq_cst) + 1;
    if(sleeping.load(std::memory_order_seq_cst)) {
      wakeCounter.fetch_add(1, std::memory_order_seq_cst);
      wakeCounter.notify_one();
    }
    return sequence;
  } else if constexpr(true) {
    render.execute();
    return 0;
  }
  return 0;
}

auto GPU::Renderer::requestFlush(u32 target) -> void {
  if constexpr(Accuracy::GPU::Threaded) {
    u32 current = flushRequest.load(std::memory_order_seq_cst);
    while(s32(target - current) > 0 &&
          !flushRequest.compare_exchange_weak(current, target, std::memory_order_seq_cst,
                                              std::memory_order_seq_cst)) {}
    if(sleeping.load(std::memory_order_seq_cst)) {
      wakeCounter.fetch_add(1, std::memory_order_seq_cst);
      wakeCounter.notify_one();
    }
  }
}

auto GPU::Renderer::synchronize() -> void {
  synchronize(workSequence.load(std::memory_order_acquire));
}

auto GPU::Renderer::synchronizePending() -> void {
  //Wait for the worker to finish recording queued ops into the open batch, without flushing it:
  //the caller (direct presentation) records the batch and present pass into one submission itself.
  if constexpr(Accuracy::GPU::Threaded) {
    u32 target = workSequence.load(std::memory_order_acquire);
    static constexpr u32 SpinLimit = 128;
    for(u32 spins = 0; spins < SpinLimit; spins++) {
      if(completedAtLeast(completedSequence.load(std::memory_order_acquire), target)) return;
      spinloop();
    }
    waiters.fetch_add(1, std::memory_order_seq_cst);
    while(true) {
      u32 current = completedSequence.load(std::memory_order_seq_cst);
      if(completedAtLeast(current, target)) break;
      completedSequence.wait(current, std::memory_order_seq_cst);
    }
    waiters.fetch_sub(1, std::memory_order_release);
  }
}

auto GPU::Renderer::synchronizeCompleted(u32 target) -> void {
  if constexpr(Accuracy::GPU::Threaded) {
    static constexpr u32 SpinLimit = 128;
    for(u32 spins = 0; spins < SpinLimit; spins++) {
      if(completedAtLeast(completedSequence.load(std::memory_order_acquire), target)) return;
      spinloop();
    }
    waiters.fetch_add(1, std::memory_order_seq_cst);
    while(true) {
      u32 current = completedSequence.load(std::memory_order_seq_cst);
      if(completedAtLeast(current, target)) break;
      completedSequence.wait(current, std::memory_order_seq_cst);
    }
    waiters.fetch_sub(1, std::memory_order_release);
  }
}

auto GPU::Renderer::synchronize(u32 target) -> void {
  if constexpr(Accuracy::GPU::Threaded) {
    if(self.rendererVulkanActive()) requestFlush(target);
    static constexpr u32 SpinLimit = 128;
    const bool statsEnabled = self.stats.enabled.load(std::memory_order_relaxed);
    std::chrono::steady_clock::time_point started;
    if(unlikely(statsEnabled)) started = std::chrono::steady_clock::now();
    auto recordStats = [&](u32 spins) -> void {
      if(unlikely(!statsEnabled)) return;
      if(spins) self.stats.syncSpins.fetch_add(spins, std::memory_order_relaxed);
      auto finished = std::chrono::steady_clock::now();
      self.stats.syncWaitCount.fetch_add(1, std::memory_order_relaxed);
      self.stats.syncWaitNs.fetch_add(
        (u64)std::chrono::duration_cast<std::chrono::nanoseconds>(finished - started).count(),
        std::memory_order_relaxed);
    };

    bool complete = false;
    for(u32 spins = 0; spins < SpinLimit; spins++) {
      if(completedAtLeast(completedSequence.load(std::memory_order_acquire), target)) {
        recordStats(spins);
        complete = true;
        break;
      }
      spinloop();
    }
    if(!complete) {
      waiters.fetch_add(1, std::memory_order_seq_cst);
      while(true) {
        u32 current = completedSequence.load(std::memory_order_seq_cst);
        if(completedAtLeast(current, target)) break;
        if(unlikely(statsEnabled)) self.stats.syncSleeps.fetch_add(1, std::memory_order_relaxed);
        completedSequence.wait(current, std::memory_order_seq_cst);
      }
      waiters.fetch_sub(1, std::memory_order_release);
      recordStats(SpinLimit);
    }
  }
  //Even when the completion fast path was taken, wait for the worker's active batch flush to finish so callers
  //(scanout/presentation, readback, save states) never read VRAM before pending GPU ops were submitted.
  if(self.vulkan && self.rendererVulkanActive()) {
    u32 spins = 0;
    for(; spins < 128; spins++) {
      if(completedAtLeast(flushedSequence.load(std::memory_order_acquire), target)) return;
      std::this_thread::yield();
    }
    while(true) {
      u32 current = flushedSequence.load(std::memory_order_acquire);
      if(completedAtLeast(current, target)) break;
      flushedSequence.wait(current, std::memory_order_acquire);
    }
  }
}

auto GPU::Renderer::main(uintptr_t) -> void {
  thread::setName("ps1-gpu-render");
  static constexpr u32 IdleSpinLimit = 128;
  const bool statsEnabled = self.stats.enabled.load(std::memory_order_relaxed);
  auto flushPending = [&]() -> bool {
    if(s32(flushRequest.load(std::memory_order_seq_cst) -
           flushedSequence.load(std::memory_order_seq_cst)) <= 0) return false;
    return self.vulkanHasOpenBatch();
  };
  auto hasWork = [&]() -> bool {
    return !fifo.empty() || flushPending();
  };
  while(true) {
    u32 spins = 0;
    for(; spins < IdleSpinLimit && !hasWork(); spins++) spinloop();
    if(unlikely(statsEnabled)) self.stats.rendererIdleSpins.fetch_add(spins, std::memory_order_relaxed);
    while(!hasWork()) {
      u32 wake = wakeCounter.load(std::memory_order_seq_cst);
      sleeping.store(true, std::memory_order_seq_cst);
      if(!hasWork() && wakeCounter.load(std::memory_order_seq_cst) == wake) {
        if(unlikely(statsEnabled)) self.stats.rendererIdleSleeps.fetch_add(1, std::memory_order_relaxed);
        wakeCounter.wait(wake, std::memory_order_seq_cst);
      }
      sleeping.store(false, std::memory_order_relaxed);
    }
    self.vram.mutex.lock();
    u32 processed = 0;
    bool terminate = false;
    do {
      if(fifo.empty()) break;
      auto render = fifo.await_read();
      if(render.command == 0x100) {
        terminate = true;
        processed++;
        completedSequence.fetch_add(1, std::memory_order_release);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if(waiters.load(std::memory_order_relaxed) != 0) completedSequence.notify_all();
        break;
      }
      self.executeRender(render);
      processed++;
      completedSequence.fetch_add(1, std::memory_order_release);
      std::atomic_thread_fence(std::memory_order_seq_cst);
      if(waiters.load(std::memory_order_relaxed) != 0) completedSequence.notify_all();
    } while(processed < (self.rendererVulkanActive() ? 4096u : 64u) && !fifo.empty());
    //Recorded GPU work is submitted while the VRAM lock is still held (uploads read the host mirror).
    //Batches stay open across a frame and are only flushed when a synchronizer asks for a target sequence,
    //when the batch nears capacity, or when the renderer shuts down.
    bool shouldFlush = terminate ||
      (fifo.empty() && s32(flushRequest.load(std::memory_order_seq_cst) -
                           flushedSequence.load(std::memory_order_seq_cst)) > 0);
    //With no open GPU batch every completed op is already submitted (or was handled synchronously), so
    //flushedSequence can advance; this also covers commands that fell back to Software without opening a batch.
    bool flushedNow = !self.vulkan || !self.vulkanHasOpenBatch();
    if(shouldFlush && self.vulkan) {
      self.vulkanFlushWorker();
      flushedNow = !self.vulkanHasOpenBatch();
    }
    if(flushedNow) {
      u32 flushed = completedSequence.load(std::memory_order_acquire);
      self.vram.mutex.unlock();
      flushedSequence.store(flushed, std::memory_order_release);
      flushedSequence.notify_all();
    } else {
      self.vram.mutex.unlock();
    }
    if(terminate) return;
  }
}

auto GPU::Renderer::kill() -> void {
  if constexpr(Accuracy::GPU::Threaded) {
    Render kill;
    kill.command = 0x100;
    queue(kill);
    handle.join();
  }
}

auto GPU::Renderer::power(bool resetStats) -> void {
  if constexpr(Accuracy::GPU::Threaded) {
    kill();
    if(resetStats) {
      const char* statsSetting = std::getenv("PHOBOS_PS1_GPU_STATS");
      self.stats.enabled.store(statsSetting && statsSetting[0] && statsSetting[0] != '0', std::memory_order_relaxed);
      self.stats.reset();
    }
    fifo.flush();
    workSequence = 0;
    completedSequence = 0;
    flushedSequence = 0;
    flushRequest = 0;
    wakeCounter = 0;
    waiters = 0;
    sleeping = false;
    handle = thread::create(std::bind_front(&GPU::Renderer::main, &self.renderer));
  }
}
