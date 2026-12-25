//Textures: the GE looks a texture up at each pixel's texture coordinates and combines it with the pixel's color.
//
//A texture is an image in memory (RAM or VRAM), as these commands describe it:
//  TEXTURE_ADDRESS0        where it starts (the address's top bits ride in TEXTURE_BUFFER_WIDTH0's bits 16-19)
//  TEXTURE_BUFFER_WIDTH0   texels from one row to the next (low 11 bits, rounded down to whole 16 bytes; DXT's to
//                          whole blocks)
//  TEXTURE_SIZE0           its size, each side a power of two: bits 0-3 the width's, bits 8-11 the height's
//  TEXTURE_FORMAT          0 5650, 1 5551, 2 4444, 3 8888; 4-7 indices of 4, 8, 16 or 32 bits into the palette;
//                          8-10 compressed: DXT1, DXT3 and DXT5 (dxtTexel(), below)
//  TEXTURE_MODE bit 0      swizzled: stored in blocks 16 bytes wide and 8 rows high, each block's rows one after
//                          another, blocks left to right and then down (the layout pspsdk's swizzle code writes), so
//                          the GE reads a block at a time
//  TEXTURE_WRAP            past an edge, coordinates repeat (0) or stay at the edge (1); bit 0 across, bit 8 down
//  TEXTURE_FILTER          the nearest texel (0), or the four nearest blended (1): bit 0 when the texture is shrunk,
//                          bit 8 when it's enlarged
//Sides past 512 texels repeat (or stop) at 512, as the GE only counts that far.
//
//The palette (CLUT): CLUT_LOAD copies 32 bytes per count from CLUT_ADDRESS into the GE's own 1 KiB, where textures
//find it. CLUT_FORMAT gives its entries' format (0-3, as above) and turns an index into an entry: shifted right
//(bits 2-6), masked (bits 8-15), then 16 entries per step of offset (bits 16-20) added.
//
//(How texels are addressed, repeated and filtered, and the texture functions' arithmetic, are as PPSSPP's software
//renderer has them, which its authors checked against tests on the PSP; DXT's texels as pspautotests recorded them on
//a PSP. Mipmaps come later.)
//
//Decoded textures. Looking a texel up the way the GE stores it takes a lot of steps: find the memory, unswizzle the
//address, read it, widen a 16-bit color or look an index up in the palette. Drawing does that four times a pixel
//when it filters, and the same texels over and over, so a texture is decoded once into a plain picture of 8888
//texels (decode()), each exactly what texel() would read, and drawing takes each texel from there in one step. The
//copy is good only while the memory it came from stays as it was: the GE watches those pages (Memory::watch()),
//and whoever writes any of them (the CPU, an HLE function, the GE drawing or copying, a state loaded) throws the
//copy away (textureWritten()), unless its own bytes are as they were when it's next drawn with (a copy of them is
//kept to compare), to be decoded afresh then. The palette is part of what a texture of
//indices looks like: its copy is kept for the palette it was decoded with, found again by the palette's hash and
//checked byte for byte whenever the palette has changed since (clutVersion). A texture whose bytes a batch still draws
//over (render to texture) can wait in the next batch and be decoded as that batch starts (ensureDecoded), for that
//batch alone, so the GE's thread does not settle for it (threads.cpp).
//
//Read from memory as before, texel by texel, are: a texture of a format the PSP doesn't have (11-15: texel() notes it
//as it's used); a texture some of whose bytes have no memory behind them (each such read is reported); and a texture
//the primitive may draw over itself (its frame buffer or depth buffer and the texture overlap), whose texels then
//are the pixels it has drawn so far, as this core always drew it, kept so that every pixel stays as it was, unless
//no pixel can take a texel the primitive has drawn by then (draw.cpp's readsAhead()): then a copy taken first
//draws the same. Where such a texture's bytes are all in the host's memory side by side, texel() reads them from
//there (direct()).
//Whether a PSP's texture reads see the pixels of the primitive drawing them hasn't been measured.

static constexpr u32 TexelBits[8] = {16, 16, 16, 32, 4, 8, 16, 32};

static auto channel(u32 color, u32 n) -> s32 { return color >> n * 8 & 0xff; }
static auto pack(s32 r, s32 g, s32 b, s32 a) -> u32 {
  auto held = [](s32 value) { return u32(std::clamp(value, 0, 255)); };
  return held(r) | held(g) << 8 | held(b) << 16 | held(a) << 24;
}

//A 16-bit color of format 0-2 as 8888 (red in the low byte), each narrow field widened by repeating its top bits.
static auto widen16(u32 c, u32 format) -> u32 {
  auto widen = [](u32 value, u32 bits) { return value << (8 - bits) | value >> (2 * bits - 8); };
  if(format == 0) return widen(c & 31, 5) | widen(c >> 5 & 63, 6) << 8 | widen(c >> 11 & 31, 5) << 16 | 0xff00'0000;
  if(format == 1) return widen(c & 31, 5) | widen(c >> 5 & 31, 5) << 8 | widen(c >> 10 & 31, 5) << 16 | (c >> 15 ? 0xff00'0000 : 0);
  return widen(c & 15, 4) | widen(c >> 4 & 15, 4) << 8 | widen(c >> 8 & 15, 4) << 16 | widen(c >> 12 & 15, 4) << 24;
}

auto GE::sampler() const -> Sampler {
  Sampler t{};
  t.format = commands[TextureFormat] & 0xf;
  t.address = (commands[TextureAddress0] & 0xff'fff0) | (commands[TextureBufferWidth0] << 8 & 0x0f00'0000);
  if(t.format < 8) {
    u32 bits = TexelBits[t.format];
    u32 width = commands[TextureBufferWidth0] & 0x7ff & ~(128 / bits - 1);
    t.bufferWidth = width ? width : 128 / bits;  //at least 16 bytes
  } else {  //DXT: whole blocks of 4 texels (pspautotests' programs give 8 for 8 texels; less isn't measured)
    u32 width = commands[TextureBufferWidth0] & 0x7fc;
    t.bufferWidth = width ? width : 4;
  }
  t.width = 1 << (commands[TextureSize0] & 0xf);
  t.height = 1 << (commands[TextureSize0] >> 8 & 0xf);
  t.swizzled = commands[TextureMode] & 1;
  t.clampU = commands[TextureWrap] & 1;
  t.clampV = commands[TextureWrap] >> 8 & 1;
  t.clutFormat = commands[ClutFormat] & 3;
  t.clutShift = commands[ClutFormat] >> 2 & 0x1f;
  t.clutMask = commands[ClutFormat] >> 8 & 0xff;
  t.clutOffset = (commands[ClutFormat] >> 16 & 0x1f) << 4;
  return t;
}

static constexpr u8 SamplerCommands[] = {
  GE::TextureFormat, GE::TextureAddress0, GE::TextureBufferWidth0, GE::TextureSize0,
  GE::TextureMode, GE::TextureWrap, GE::ClutFormat
};
static_assert(sizeof(SamplerCommands) == GE::KeptSampler::Words);

auto GE::samplerKept() -> const Sampler& {
  auto& k = keptSampler;
  bool same = k.valid;
  for(u32 i = 0; i < KeptSampler::Words; i++) {
    u32 w = commands[SamplerCommands[i]];
    same = same && k.words[i] == w;
    k.words[i] = w;
  }
  if(!same) k.state = sampler(), k.valid = true;
  return k.state;
}

//CLUT_LOAD: the palette copied into the GE.
auto GE::loadClut() -> void {
  if(render) return handClut();  //(threaded: thread.cpp)
  u32 address = (commands[ClutAddress] & 0xff'fff0) | (commands[ClutAddressUpper] << 8 & 0x0f00'0000);
  u32 bytes = std::min<u32>((commands[ClutLoad] & 0x3f) * 32, sizeof(clut));
  if(pspTiming) pipeDrain(), pipeItem(Cost::PaletteLoad + bytes * Cost::PaletteByte, 1);  //(the GE's time: Cost, Pipe)
  drawnFirst(address, bytes);  //(from VRAM primitives waiting to be drawn draw over: threads.cpp)
  u8 before[sizeof(clut)];
  std::memcpy(before, clut, sizeof(clut));
  bool copied = [&] {
    Memory::KnownDrawn known;  //(inside one area, as drawnFirst() saw it; not past a copy's end, below)
    return memory.copyOut(clut, address, bytes);
  }();
  if(!copied) {
    for(u32 n = 0; n < bytes; n++) clut[n] = memory.read(1, address + n);
  }
  if(std::memcmp(before, clut, sizeof(clut))) paletteChanged();
}

//The palette's contents changed: a new hash and version, by which decoded textures of indices find theirs. (Only
//whether two hashes are equal matters, and a decoded texture found by its palette's hash is checked byte for byte
//against the palette: the hash goes eight bytes at a time, in four lanes side by side, for speed.)
auto GE::paletteChanged() -> void {
  u64 lanes[4] = {0x9e37'79b9'7f4a'7c15, 0xc2b2'ae3d'27d4'eb4f, 0x1656'67b1'9e37'79f9, 0x85eb'ca77'c2b2'ae63};
  for(u32 n = 0; n < sizeof(clut); n += 32) {
    for(u32 k = 0; k < 4; k++) {
      u64 word;
      std::memcpy(&word, clut + n + k * 8, 8);
      u64 mixed = lanes[k] ^ word;
      lanes[k] = (mixed << 23 | mixed >> 41) * 0x9e37'79b9'7f4a'7c15;
    }
  }
  u64 hash = lanes[0];
  for(u32 k = 1; k < 4; k++) hash = (hash ^ lanes[k]) * 0x100'0000'01b3, hash ^= hash >> 29;
  clutHash = hash;
  clutVersion++;
}

//DXT (TEXTURE_FORMAT 8-10): S3TC's compressed textures, in blocks of 4x4 texels, as pspautotests' gpu/texcolors/dxt1,
//dxt3 and dxt5 recorded them on a PSP (all 2216 of their results). The blocks go a row after another, bufferWidth / 4
//to a row, as S3TC's do (that isn't in the recordings, which repeat one block). In a block, unlike S3TC's own layout:
//  - first the colors (every format), 8 bytes: the texels' 2-bit indices, a byte a row, the leftmost in the low bits;
//    then two colors of 16 bits, RGB 565 with red in the top bits (unlike the GE's 5650), widened by shifting alone
//    (31 becomes 248, not 255). With the first above the second (as numbers), index 0 is the first color, 1 the
//    second, 2 and 3 a third and two thirds of the way ((2a + b) / 3 and (a + 2b) / 3 for each 8-bit channel,
//    rounded down); otherwise 2 is half way ((a + b) / 2, rounded down) and 3 black, transparent in DXT1;
//  - DXT3: then each texel's alpha in 4 bits, two bytes a row, the leftmost in the low bits, widened by shifting
//    alone (15 becomes 240);
//  - DXT5: then 48 bits of 3-bit indices, the top row's leftmost in the low bits, and two alphas of 8 bits. With the
//    first above the second, index 0 is the first, 1 the second, and 2-7 six steps between, ((7 - k) * a + k * b) / 7
//    for k from 1 to 6, rounded down; otherwise 2-5 four steps, ((5 - k) * a + k * b) / 5 for k from 1 to 4, 6 is 0
//    and 7 255. (The recordings place the first texel's index; the rest are taken in order, as S3TC's are.)
//TEXTURE_MODE's swizzling is taken not to apply: the blocks are 4 rows high already (unmeasured).
template<typename Read>
static auto dxtTexel(const GE::Sampler& t, s32 u, s32 v, const Read& read) -> u32 {
  u32 blockBytes = t.format == 8 ? 8 : 16, x = u & 3, y = v & 3, texel = y * 4 + x;
  u32 at = t.address + (u32(v) / 4 * (t.bufferWidth / 4) + u32(u) / 4) * blockBytes;
  u32 index = read(4, at) >> texel * 2 & 3, colors = read(4, at + 4);
  u32 first = colors & 0xffff, second = colors >> 16;
  s32 a[3] = {s32(first >> 11) << 3, s32(first >> 5 & 63) << 2, s32(first & 31) << 3};
  s32 b[3] = {s32(second >> 11) << 3, s32(second >> 5 & 63) << 2, s32(second & 31) << 3};
  s32 rgb[3];
  for(u32 n = 0; n < 3; n++) {
    if(index < 2) rgb[n] = index ? b[n] : a[n];
    else if(first > second) rgb[n] = index == 2 ? (2 * a[n] + b[n]) / 3 : (a[n] + 2 * b[n]) / 3;
    else rgb[n] = index == 2 ? (a[n] + b[n]) / 2 : 0;
  }
  u32 alpha = index == 3 && first <= second ? 0 : 255;
  if(t.format == 9) alpha = (read(2, at + 8 + y * 2) >> x * 4 & 15) << 4;
  if(t.format == 10) {
    u32 k = (read(4, at + 8) | u64(read(2, at + 12)) << 32) >> texel * 3 & 7;
    u32 alphaA = read(1, at + 14), alphaB = read(1, at + 15);
    if(k < 2) alpha = k ? alphaB : alphaA;
    else if(alphaA > alphaB) alpha = ((8 - k) * alphaA + (k - 1) * alphaB) / 7;
    else alpha = k == 6 ? 0 : k == 7 ? 255 : ((6 - k) * alphaA + (k - 1) * alphaB) / 5;
  }
  return rgb[0] | rgb[1] << 8 | rgb[2] << 16 | alpha << 24;
}

//The texel at (u, v), already inside the texture, as 8888, from clut and read(size, address): texel() reads memory
//as the CPU would, decode() reads the very same bytes straight from where they are in the host's memory.
template<typename Read>
static auto texelFrom(const GE::Sampler& t, const u8* clut, s32 u, s32 v, const Read& read) -> u32 {
  if(t.format >= 8) return dxtTexel(t, u, v, read);
  u32 bits = TexelBits[t.format], rowBytes = t.bufferWidth * bits / 8, byte = u32(u) * bits / 8, offset;
  if(!t.swizzled) offset = v * rowBytes + byte;
  else offset = (v / 8 * (rowBytes / 16) + byte / 16) * 128 + v % 8 * 16 + byte % 16;
  u32 at = t.address + offset;
  if(t.format < 3) return widen16(read(2, at), t.format);
  if(t.format == 3) return read(4, at);
  u32 index = t.format == 4 ? read(1, at) >> (u & 1) * 4 & 15
            : t.format == 5 ? read(1, at) : read(t.format == 6 ? 2 : 4, at);
  u32 entry = ((index >> t.clutShift) & t.clutMask) | (t.clutOffset & (t.clutFormat == 3 ? 0xff : 0x1ff));
  if(t.clutFormat == 3) {
    entry &= 0xff;
    return clut[entry * 4] | clut[entry * 4 + 1] << 8 | clut[entry * 4 + 2] << 16 | clut[entry * 4 + 3] << 24;
  }
  entry &= 0x1ff;
  return widen16(clut[entry * 2] | clut[entry * 2 + 1] << 8, t.clutFormat);
}

//texelFrom() for rows from up to rows (not including) of a texture of format 0-7 (into out, width texels a row from
//row outTop and column outLeft; of each row only columns left up to right), whose bytes lie side by side in the
//host's memory, base being where address low is: each texel exactly as texelFrom() reads it, with what doesn't change
//along a row worked out once a row, and what a palette's entry becomes once an entry (once an index, for indices of
//4 or 8 bits).
//decodeRows()'s rows for one format and swizzling, both chosen once for all rows.
template<u32 Format, bool Swizzled>
static auto decodeFormatRows(const GE::Sampler& t, const u8* first, u32 rowBytes, u32 width, u32 from, u32 rows,
                             u32* out, u32 left, u32 right, u32 outTop, u32 outLeft, u32 limit, u32 offset,
                             const u32* entries, const u32* indices) -> void {
  for(u32 v = from; v < rows; v++) {
    const u8* row;
    if constexpr(Swizzled) row = first + v / 8 * (rowBytes / 16) * 128 + v % 8 * 16;
    else row = first + v * rowBytes;
    auto at = [&](u32 byte) -> const u8* {
      if constexpr(Swizzled) return row + byte / 16 * 128 + byte % 16;
      else return row + byte;
    };
    auto read16 = [&](u32 byte) { u16 value; std::memcpy(&value, at(byte), 2); return u32(value); };
    auto read32 = [&](u32 byte) { u32 value; std::memcpy(&value, at(byte), 4); return value; };
    u32* texels = out + (v - outTop) * width;
    if constexpr(Format < 3) {
      for(u32 u = left; u < right; u++) texels[u - outLeft] = widen16(read16(u * 2), Format);
    } else if constexpr(Format == 3) {
      for(u32 u = left; u < right; u++) texels[u - outLeft] = read32(u * 4);
    } else if constexpr(Format == 4) {
      for(u32 u = left; u < right; u++) texels[u - outLeft] = indices[*at(u / 2) >> (u & 1) * 4 & 15];
    } else if constexpr(Format == 5) {
      for(u32 u = left; u < right; u++) texels[u - outLeft] = indices[*at(u)];
    } else {
      for(u32 u = left; u < right; u++) {
        u32 index;
        if constexpr(Format == 6) index = read16(u * 2);
        else index = read32(u * 4);
        texels[u - outLeft] = entries[(((index >> t.clutShift) & t.clutMask) | offset) & limit];
      }
    }
  }
}
template<bool Swizzled>
static auto decodeRowsSwizzle(const GE::Sampler& t, const u8* first, u32 rowBytes, u32 width, u32 from, u32 rows,
                              u32* out, u32 left, u32 right, u32 outTop, u32 outLeft, u32 limit, u32 offset,
                              const u32* entries, const u32* indices) -> void {
  switch(t.format) {
  case 0: decodeFormatRows<0, Swizzled>(t, first, rowBytes, width, from, rows, out, left, right, outTop, outLeft, limit, offset, entries, indices); break;
  case 1: decodeFormatRows<1, Swizzled>(t, first, rowBytes, width, from, rows, out, left, right, outTop, outLeft, limit, offset, entries, indices); break;
  case 2: decodeFormatRows<2, Swizzled>(t, first, rowBytes, width, from, rows, out, left, right, outTop, outLeft, limit, offset, entries, indices); break;
  case 3: decodeFormatRows<3, Swizzled>(t, first, rowBytes, width, from, rows, out, left, right, outTop, outLeft, limit, offset, entries, indices); break;
  case 4: decodeFormatRows<4, Swizzled>(t, first, rowBytes, width, from, rows, out, left, right, outTop, outLeft, limit, offset, entries, indices); break;
  case 5: decodeFormatRows<5, Swizzled>(t, first, rowBytes, width, from, rows, out, left, right, outTop, outLeft, limit, offset, entries, indices); break;
  case 6: decodeFormatRows<6, Swizzled>(t, first, rowBytes, width, from, rows, out, left, right, outTop, outLeft, limit, offset, entries, indices); break;
  case 7: decodeFormatRows<7, Swizzled>(t, first, rowBytes, width, from, rows, out, left, right, outTop, outLeft, limit, offset, entries, indices); break;
  }
}
static auto decodeRows(const GE::Sampler& t, const u8* clut, const u8* base, u32 low, u32 width, u32 from, u32 rows,
                       u32* out, u32 left, u32 right, u32 outTop = 0, u32 outLeft = 0) -> void {
  u32 bits = TexelBits[t.format], rowBytes = t.bufferWidth * bits / 8;
  const u8* first = base + (t.address - low);
  u32 limit = t.clutFormat == 3 ? 0xff : 0x1ff, offset = t.clutOffset & limit;
  u32 entries[512], indices[256];
  if(t.format >= 4) {
    for(u32 entry = 0; entry <= limit; entry++) {
      entries[entry] = t.clutFormat == 3
        ? clut[entry * 4] | clut[entry * 4 + 1] << 8 | clut[entry * 4 + 2] << 16 | u32(clut[entry * 4 + 3]) << 24
        : widen16(clut[entry * 2] | clut[entry * 2 + 1] << 8, t.clutFormat);
    }
    for(u32 index = 0; index < 256; index++) {
      indices[index] = entries[(((index >> t.clutShift) & t.clutMask) | offset) & limit];
    }
  }
  if(t.swizzled) {
    decodeRowsSwizzle<true>(t, first, rowBytes, width, from, rows, out, left, right, outTop, outLeft,
                            limit, offset, entries, indices);
  } else {
    decodeRowsSwizzle<false>(t, first, rowBytes, width, from, rows, out, left, right, outTop, outLeft,
                             limit, offset, entries, indices);
  }
}

auto GE::texel(const Sampler& t, s32 u, s32 v) -> u32 {
  if(t.format > 10) {
    note("a texture format the PSP doesn't have (11-15): its texels read as 0");
    return 0;
  }
  if(t.bytes) {  //(the very bytes memory.read() would give: see direct())
    return texelFrom(t, clut, u, v, [&](u32 size, u32 at) -> u32 {
      const u8* bytes = t.bytes + (at - t.address);
      if(size == 1) return bytes[0];
      if(size == 2) return bytes[0] | bytes[1] << 8;
      return bytes[0] | bytes[1] << 8 | bytes[2] << 16 | u32(bytes[3]) << 24;
    });
  }
  return texelFrom(t, clut, u, v, [&](u32 size, u32 at) { return memory.read(size, at); });
}

//For a texture read from memory as it's drawn (not decoded: see the top of this file): where all of its bytes are
//in the host's memory, side by side, or none. Its texels are then read from there, the same bytes memory.read()
//gives (VRAM's first and third copies, or RAM: nothing rearranged, nothing unmapped to report), without finding the
//memory again at every texel. Such a primitive is drawn at once, after what waits (threads.cpp), so the bytes are
//as memory.read() would find them as it draws.
auto GE::direct(const Sampler& t) -> const u8* {
  if(t.format > 10) return nullptr;
  u32 low, high;
  textureBytes(t, std::min<u32>(t.height, 512), low, high);
  return memory.pointer(low, high - low);
}

//The bytes texel() reads for every texel inside the texture's first rows: from low up to (not including) high. For
//a swizzled texture, a little past them at most (the last block's whole width and height); for DXT, every byte of the
//blocks up to the last texel's.
auto GE::textureBytes(const Sampler& t, u32 rows, u32& low, u32& high) const -> void {
  u32 width = std::min<u32>(t.width, 512), height = rows;
  if(t.format >= 8) {
    u32 blockBytes = t.format == 8 ? 8 : 16;
    low = t.address;
    high = t.address + ((height - 1) / 4 * (t.bufferWidth / 4) + (width - 1) / 4 + 1) * blockBytes;
    return;
  }
  u32 bits = TexelBits[t.format], rowBytes = t.bufferWidth * bits / 8, lastByte = (width - 1) * bits / 8;
  u32 size = t.format < 3 || t.format == 6 ? 2 : t.format == 3 || t.format == 7 ? 4 : 1;  //the last read's
  u32 last = !t.swizzled ? (height - 1) * rowBytes + lastByte
           : ((height - 1) / 8 * (rowBytes / 16) + lastByte / 16) * 128 + 7 * 16 + 15;
  low = t.address;
  high = t.address + last + size;
}

//Where in VRAM's 2 MiB the size bytes from address are, first to last (inclusive): false if they aren't in VRAM.
//Through the copies that rearrange each 16 KiB (memory.hpp), every 16 KiB the range touches.
static auto vramSpan(u32 address, u32 size, u32& first, u32& last) -> bool {
  u32 physical = address & 0x1fff'ffff;
  if(!size || physical < Memory::VRAMBase || physical - Memory::VRAMBase >= Memory::VRAMWindow) return false;
  u32 copy = (physical - Memory::VRAMBase) / Memory::VRAMSize;
  u32 seen = (physical - Memory::VRAMBase) % Memory::VRAMSize;
  first = seen, last = std::min<u32>(seen + std::min<u32>(size, Memory::VRAMSize), Memory::VRAMSize) - 1;
  if(copy & 1) first &= ~0x3fffu, last |= 0x3fff;
  return true;
}

//The bytes of VRAM a texture's texels are read from (offsets in VRAM): its first rows, each rowBytes long, pitch apart
//from first; or (rows 0) every byte from first to last, where they aren't laid out so (swizzled, DXT, a row's
//texels more than the rows' pitch, through VRAM's copies that rearrange it, running past VRAM's end).
struct TexelRows { u32 first, last, pitch = 0, rowBytes = 0, rows = 0; };

//Whether a primitive drawing with these settings, its pixels inside left-right and top-bottom (in the scissor
//rectangle), may write any byte its texels are read from: those pixels' bytes in its frame buffer, row by row,
//against the texture's rows (a texture beside the picture in the same rows, or in the unused columns right of it,
//isn't drawn over), and its depth buffer's, when it writes depth (as a whole: the GE reaches it with each 16 KiB
//rearranged, memory.hpp), against all of the texture's span.
static auto drawsOver(const GE::PixelState& p, const TexelRows& texels, s32 left, s32 top, s32 right, s32 bottom)
  -> bool {
  if(left > right || top > bottom) return false;
  u32 first = texels.first, last = texels.last;
  //whether the bytes from s to e (inclusive, s no more than e) are any texel's: in the texel row at or before s, or
  //reaching the next one
  auto meets = [&](u32 s, u32 e) {
    if(e < first || s > last) return false;
    if(!texels.rows) return true;
    u32 v = s < first ? 0 : (s - first) / texels.pitch;
    if(v >= texels.rows) return false;
    u32 start = first + v * texels.pitch;
    if(s < start || s - start < texels.rowBytes) return true;
    return v + 1 < texels.rows && e >= start + texels.pitch;
  };
  auto overlaps = [&](u32 from, u32 to, bool depth) {  //from VRAM offset from to to, before wrapping at its end
    if(to - from >= Memory::VRAMSize - 1) return true;
    from &= Memory::VRAMSize - 1, to &= Memory::VRAMSize - 1;
    if(depth) from &= ~0x3fffu, to |= 0x3fff;
    if(from > to) return first <= to || last >= from;  //wrapped round VRAM's end
    return first <= to && last >= from;
  };
  u32 bytes = p.format == 3 ? 4 : 2, rowBytes = p.stride * bytes;
  u32 from = p.frameBuffer + (top * p.stride + left) * bytes;
  u32 to = p.frameBuffer + (bottom * p.stride + right) * bytes;
  if(overlaps(from, to + bytes - 1, false)) {
    //the rows' span reaches the bytes: whether a row does. (Where the span wraps round VRAM's end, it counts.)
    if(to + bytes - 1 >= Memory::VRAMSize || !rowBytes) return true;
    u32 segment = (right - left + 1) * bytes;  //a row's bytes, from its first pixel's
    u32 lowest = first >= segment - 1 + from ? (first - (segment - 1) - from) / rowBytes : 0;
    for(u32 row = lowest; row <= u32(bottom - top) && from + row * rowBytes <= last; row++) {
      if(meets(from + row * rowBytes, from + row * rowBytes + segment - 1)) return true;
    }
  }
  bool depth = p.clear ? p.clearDepth : p.depthWrite;
  from = p.depthBuffer + (top * p.depthStride + left) * 2;
  return depth && overlaps(from, p.depthBuffer + (bottom * p.depthStride + right) * 2 + 1, true);
}

//The texture decoded into look (look.texture.decoded, look.decoded): found in the cache or decoded now, kept by the
//Look while it draws, as the cache may let it go meanwhile. Where it's read from memory as before (see the top of
//this file), look.decoded stays empty. region: where the primitive may draw; rows: how many of the texture's rows
//it may take texels from (all of them, past its height). A primitive that may draw over its own texture is decoded
//too where copyDraws() says a copy taken before it draws the same as memory read as it draws.
//
//allowDefer: when workers are drawing, a texture whose bytes a batch still draws over (render to texture) is not
//decoded here. The batch that draws them is launched if it's the one being filled, the Look waits in the next batch
//with deferRows, and ensureDecoded() decodes once that next batch starts — by then every batch before it is drawn,
//so the GE's thread never waits on the decode. The palette is kept as it is now (a later CLUT_LOAD must not change
//what this primitive samples).
auto GE::decode(Look& look, const Region& region, u32 rows, bool allowDefer,
                FunctionRef<bool()> copyDraws,
                FunctionRef<TexelBox()> boxOf) -> void {
  Sampler& t = look.texture;
  const PixelState& pixel = look.pixel;
  look.decoded.reset();
  look.deferRows = 0;
  look.deferClut.clear();
  t.decoded = nullptr;
  if(t.format > 10 || !memory.canWatch()) return;
  rows = std::min({rows, t.height, 512u});
  u32 low, high;
  textureBytes(t, rows, low, high);
  //(a span that wraps VRAM's first copy's end, which Memory::reaches() refuses: decoded afresh in fillDecoded(). Only
  // that copy's: a texture at one of VRAM's plain mirror copies is brought to the first, and a span outside VRAM that
  // wraps stays as it was — not decoded here.)
  if(!memory.reaches(low, high - low)) {
    u32 physical = t.address & 0x1fff'ffff;
    if(physical - Memory::VRAMBase >= Memory::VRAMWindow ||
       ((physical - Memory::VRAMBase) / Memory::VRAMSize & 1)) return;
    fillDecoded(look, rows, boxOf);
    return;
  }
  if(u32 first, last; vramSpan(low, high - low, first, last)) {
    TexelRows texels{first, last};
    u32 seen = (t.address & 0x1fff'ffff) - Memory::VRAMBase;
    if(!t.swizzled && t.format < 8 && !(seen / Memory::VRAMSize & 1)) {  //(VRAM's plain copies)
      u32 bits = TexelBits[t.format], pitch = t.bufferWidth * bits / 8;
      u32 rowBytes = (std::min<u32>(t.width, 512) * bits + 7) / 8;
      if(rowBytes && rowBytes <= pitch && first + (rows - 1) * pitch + rowBytes - 1 <= last) {
        texels = {first, last, pitch, rowBytes, rows};
      }
    }
    bool own = drawsOver(pixel, texels, region.left, region.top, region.right, region.bottom);
    if(own && !(copyDraws && copyDraws())) return;
    auto over = [&](const Batch& batch) {
      for(u32 page = first >> 12; page <= last >> 12; page++) {
        if(batch.pending[page]) return true;
      }
      return false;
    };
    bool fromCurrent = !drawing.batch->jobs.empty() && over(*drawing.batch);
    bool fromLaunched = false;
    for(auto& batch : drawing.batches) {
      if(unfinished(batch) && over(batch)) { fromLaunched = true; break; }
    }
    if((fromCurrent || fromLaunched) && allowDefer && drawing.deferring && !drawing.workers.empty()) {
      if(fromCurrent) launch(false);  //(drawn while this Look's batch is set up and then drawn after it)
      look.deferRows = rows;
      look.deferFirst = first, look.deferLast = last;
      if(t.format >= 4 && t.format < 8) look.deferClut.assign(clut, clut + sizeof(clut));
      return;
    }
  }
  fillDecoded(look, rows, boxOf);
}

//Decodes every Look in the batch that was left for later (decode's allowDefer): the batches before this one are
//drawn, so their pixels are in VRAM, and nobody else has touched the texture's bytes since (the batch's reads keep
//them busy). Called as the batch starts being drawn (drawBands, on any thread) or drawn at once (flush). Those pages
//may still be marked busy: Memory::knownDrawn has pointer() read them without settling (which would wait for this
//batch, re-entering drawBands while decodeState is still 1) or looking at busy pages (the emulation thread's).
//Each is decoded for the batch alone, not kept in the cache: a copy decoded here is of VRAM as the batch starts, and
//primitives set up after it may already have drawn over those bytes (their changes were heard of before the copy
//existed); nor may any thread but the GE's watch memory. Looks of one batch with the same texture and palette share
//a copy: none of the batch's primitives between them can draw over it (decode() would have launched the batch).
auto GE::ensureDecoded(Batch& batch) -> void {
  Memory::KnownDrawn known;
  for(auto look = batch.looks.begin(); look != batch.looks.end(); look++) {
    if(!look->deferRows) continue;
    const ReadsAsOf* itsPrimitive = nullptr;  //(threaded: as of its PRIM's place, whatever record the thread does now)
    for(auto& [deferred, reads] : batch.asOf) itsPrimitive = deferred == &*look ? &reads : itsPrimitive;
    AsOf asOf{itsPrimitive};
    Sampler& t = look->texture;
    bool indexed = t.format >= 4 && t.format < 8;
    //every Look after it with this texture and palette, and the most rows any of them takes
    auto same = [&](const Look& other) {
      const Sampler& o = other.texture;
      return other.deferRows && o.address == t.address && o.bufferWidth == t.bufferWidth && o.format == t.format &&
             std::min<u32>(o.width, 512) == std::min<u32>(t.width, 512) && o.swizzled == t.swizzled &&
             (!indexed || (o.clutFormat == t.clutFormat && o.clutShift == t.clutShift && o.clutMask == t.clutMask &&
                           o.clutOffset == t.clutOffset && other.deferClut == look->deferClut));
    };
    //and of those rows, the texels their jobs can take (record()): all of them, or those in rows and columns marked
    u32 rows = 0, width = std::min<u32>(t.width, 512);
    Reach reach;
    for(auto other = look; other != batch.looks.end(); other++) {
      if(!same(*other)) continue;
      rows = std::max(rows, std::min({other->deferRows, other->texture.height, 512u}));
      if(!other->reach) continue;  //(no job recorded: no texel taken)
      auto& taken = *other->reach;
      reach.all |= taken.all;
      for(u32 n = 0; n < 8; n++) reach.rows[n] |= taken.rows[n], reach.columns[n] |= taken.columns[n];
    }
    //each run of marked rows (up to rows) and of marked columns, first to last; and the rows kept, up to the last one
    //(at least one, which none marked leaves undecoded)
    auto runs = [](const std::array<u64, 8>& bits, u32 end) {
      std::vector<std::pair<u32, u32>> found;
      for(u32 n = 0; n < end; n++) {
        if(!(bits[n / 64] >> n % 64 & 1)) continue;
        if(found.empty() || found.back().second + 1 != n) found.push_back({n, n});
        else found.back().second = n;
      }
      return found;
    };
    std::vector<std::pair<u32, u32>> rowRuns{{0, rows - 1}}, columnRuns{{0, width - 1}};
    if(!reach.all) rowRuns = runs(reach.rows, rows), columnRuns = runs(reach.columns, width);
    if(rowRuns.empty() || columnRuns.empty()) rowRuns.clear(), columnRuns.clear();
    //(many pieces, as sprites from all over a font's picture make: the rectangle round them, decoded in one go)
    if(rowRuns.size() * columnRuns.size() > 16) {
      rowRuns = {{rowRuns.front().first, rowRuns.back().second}};
      columnRuns = {{columnRuns.front().first, columnRuns.back().second}};
    }
    rows = rowRuns.empty() ? 1 : rowRuns.back().second + 1;
    auto entry = std::make_shared<Decoded>();
    entry->key = {t.address, t.bufferWidth, t.format, width, t.swizzled, 0, 0, 0, 0, 0};
    entry->rows = rows;
    entry->deferred = true;
    //(into an earlier copy's room where there's one: its texels the jobs can't take stay as that left them)
    {
      std::lock_guard lock(spares->mutex);
      if(!spares->texels.empty()) entry->texels = std::move(spares->texels.back()), spares->texels.pop_back();
    }
    entry->texels.resize(width * rows);
    u32 low, high;
    textureBytes(t, rows, low, high);
    const u8* palette = indexed ? look->deferClut.data() : nullptr;  //(only indices look at the palette)
    for(auto [top, bottom] : rowRuns) {
      for(auto [left, right] : columnRuns) {
        decodeTexels(t, palette, low, high, width, top, bottom + 1, entry->texels.data(), left, right + 1);
      }
    }
    //(for fetch()'s check: the rectangle round them)
    u32 from = rowRuns.empty() ? rows : rowRuns.front().first;
    u32 first = columnRuns.empty() ? 0 : columnRuns.front().first;
    u32 last = columnRuns.empty() ? 0 : columnRuns.back().second + 1;
    for(auto other = look; other != batch.looks.end(); other++) {
      if(other != look && !same(*other)) continue;
      other->decoded = entry;
      other->texture.decoded = entry->texels.data();
      other->texture.decodedWidth = width;
      other->texture.decodedRows = rows;
      other->texture.decodedTop = from, other->texture.decodedLeft = first, other->texture.decodedRight = last;
      other->deferRows = 0;
    }
  }
  for(auto& look : batch.looks) look.deferClut.clear();
}

//The texture's rows from up to rows (not including) decoded into texels, width to a row from row outTop and column
//outLeft (of each, the columns left up to right, within width plus outLeft), from palette: the bytes from low to high
//read straight from where they are in the host's memory, or (through VRAM's copies that rearrange it) through
//memory.read(), each texel exactly as texel() reads it.
auto GE::decodeTexels(const Sampler& t, const u8* palette, u32 low, u32 high, u32 width, u32 from, u32 rows,
                      u32* texels, u32 left, u32 right, u32 outTop, u32 outLeft) -> void {
  right = std::min(right, width + outLeft);
  auto decodeWith = [&](const auto& read) {
    for(u32 v = from; v < rows; v++) {
      for(u32 u = left; u < right; u++) {
        texels[(v - outTop) * width + u - outLeft] = texelFrom(t, palette, u, v, read);
      }
    }
  };
  Reading reading{*this, low, high - low};  //(as of the PRIM's place, threaded: versions.cpp)
  if(const u8* base = reading.pointer(low, high - low); base && t.format < 8) {
    decodeRows(t, palette, base, low, width, from, rows, texels, left, right, outTop, outLeft);
  } else if(base) {
    decodeWith([&](u32 size, u32 at) -> u32 {
      const u8* bytes = base + (at - low);
      if(size == 1) return bytes[0];
      if(size == 2) return bytes[0] | bytes[1] << 8;
      return bytes[0] | bytes[1] << 8 | bytes[2] << 16 | u32(bytes[3]) << 24;
    });
  } else {
    decodeWith([&](u32 size, u32 at) { return reading.read(size, at); });
  }
}

//Puts the decoded texture into look (look.decoded, look.texture.decoded): found in the cache, or decoded now from the
//palette as it is, after anything waiting to be drawn over its bytes is drawn (threads.cpp), and kept. Only the GE's
//thread keeps decoded textures (deferred ones are decoded apart: ensureDecoded()).
//
//boxOf: the texels a hardware renderer may take (texelBox()), where they're known, asked for only where a copy in the
//cache doesn't serve the PRIM as it is. Of a texture laid out in rows (not swizzled, not DXT), it needs only those:
//the bytes of the box's rows, first to last, waited for and looked at. A copy whose pages were written since is
//taken where those bytes are as it was decoded from (it stays suspect where the box leaves some of its source unseen,
//and is cleared and watched again where the box is all of it); and where decoding it
//whole would wait for the GPU (some byte of it drawn there since the last finish: render to texture, as Backbone's
//glow tiles, each taking 32x34 texels of a 512x512 picture whose last rows are the frame buffer they draw into), only
//the box is decoded, as a part (Decoded::part).
auto GE::fillDecoded(Look& look, u32 rows, FunctionRef<TexelBox()> boxOf) -> void {
  Sampler& t = look.texture;
  rows = std::min({rows, t.height, 512u});
  u32 low, high;
  textureBytes(t, rows, low, high);
  if(!memory.reaches(low, high - low)) {
    //(The GE on its own thread: the render GE's reads are watched against the emulation thread's model, and a wrapped
    // span's second run (VRAM's start) reads pages the model's reach for this PRIM doesn't declare — so a wrapped
    // texture stays the software renderer's there, as before, rather than tripping the model.)
    if(versioned()) return;
    //(the bytes run round VRAM's end: gathered from its two runs into one linear image, then decoded afresh for this
    // PRIM — not kept in the cache, whose watching and in-place reading both follow pointer()-reachable spans)
    if(t.swizzled || t.format >= 8) return;
    u32 pitch = t.bufferWidth * TexelBits[t.format] / 8;
    u64 span = u64(rows) * pitch;
    if(!pitch || span > (64_MiB)) return;
    std::vector<u8> bytes(span);
    u32 offset = ((t.address & 0x1fff'ffff) - Memory::VRAMBase) % Memory::VRAMSize;  //(a plain copy, brought home)
    u64 firstRun = std::min<u64>(span, Memory::VRAMSize - offset);
    auto gather = [&](u32 at, u64 size, u8* out) {
      Reading reading{*this, at, u32(size)};
      const u8* base = reading.pointer(at, u32(size));
      if(base) { std::memcpy(out, base, size); return; }
      for(u64 n = 0; n < size; n += 4) {
        u32 part = u32(std::min<u64>(4, size - n));
        u32 value = part == 4 ? reading.read(4, at + u32(n))
                  : part == 2 ? reading.read(2, at + u32(n)) : reading.read(1, at + u32(n));
        std::memcpy(out + n, &value, part);
      }
    };
    gather(Memory::VRAMBase + offset, firstRun, bytes.data());
    if(span > firstRun) gather(Memory::VRAMBase, span - firstRun, bytes.data() + firstRun);
    TextureKey wrappingKey{t.address, t.bufferWidth, t.format, std::min<u32>(t.width, 512), t.swizzled, 0, 0, 0, 0, 0};
    if(t.format >= 4 && t.format < 8) {
      wrappingKey.clutFormat = t.clutFormat, wrappingKey.clutShift = t.clutShift, wrappingKey.clutMask = t.clutMask,
      wrappingKey.clutOffset = t.clutOffset, wrappingKey.clutHash = clutHash;
    }
    auto fresh = std::make_shared<Decoded>();
    fresh->key = wrappingKey;
    fresh->rows = rows;
    fresh->right = std::min<u32>(t.width, 512);
    fresh->texels.resize(u64(fresh->right) * rows);
    decodeRows(t, clut, bytes.data(), t.address, fresh->right, 0, rows, fresh->texels.data(), 0, fresh->right);
    look.decoded = fresh;
    t.decoded = fresh->texels.data(), t.decodedWidth = fresh->right;
    t.decodedRows = rows, t.decodedTop = 0, t.decodedLeft = 0, t.decodedRight = fresh->right;
    return;
  }
  bool indexed = t.format >= 4 && t.format < 8;
  TextureKey key{t.address, t.bufferWidth, t.format, std::min<u32>(t.width, 512), t.swizzled, 0, 0, 0, 0, 0};
  if(indexed) key.clutFormat = t.clutFormat, key.clutShift = t.clutShift, key.clutMask = t.clutMask,
              key.clutOffset = t.clutOffset, key.clutHash = clutHash;
  std::shared_ptr<Decoded> entry;
  if(textures.last && textures.last->key == key) entry = textures.last;
  else if(auto found = textures.entries.find(key); found != textures.entries.end()) entry = found->second;
  if(entry && indexed && entry->paletteChecked != clutVersion) {
    if(!std::memcmp(entry->palette.data(), clut, sizeof(clut))) entry->paletteChecked = clutVersion;
    else forget(entry.get()), entry.reset();  //another palette with the same hash: decoded afresh
  }
  //(the box inside the rows the PRIM may take, and its rows' bytes: from boxLow up to boxHigh)
  TexelBox box{};
  if(boxOf && (!entry || entry->suspect || entry->part || entry->rows < rows)) box = boxOf();
  bool boxed = box.known && !t.swizzled && t.format < 8 && box.top < rows;
  u32 bottom = std::min(box.bottom, rows - 1), pitch = boxed ? t.bufferWidth * TexelBits[t.format] / 8 : 0;
  u32 boxLow = 0, boxHigh = 0;
  if(boxed) {
    u32 first;
    textureBytes(t, bottom + 1, first, boxHigh);
    boxLow = t.address + box.top * pitch;
  }
  auto covers = [&](const Decoded& e) {
    return e.top <= box.top && e.rows > bottom && e.left <= box.left && e.right > box.right;
  };
  if(entry && entry->part && !(boxed && covers(*entry))) forget(entry.get()), entry.reset();
  if(entry && entry->suspect && boxed) {
    bool same = false, whole = false;
    if(covers(*entry)) {
      drawnFirst(boxLow, boxHigh - boxLow);  //(from VRAM primitives waiting to be drawn draw over: threads.cpp)
      Memory::KnownDrawn known;
      Reading reading{*this, boxLow, boxHigh - boxLow};
      const u8* bytes = reading.pointer(boxLow, boxHigh - boxLow);
      u32 at = boxLow - t.address - (entry->part ? entry->top * pitch : 0);  //(where they are in its source)
      same = bytes && u64(at) + (boxHigh - boxLow) <= entry->source.size() &&
             !std::memcmp(bytes, entry->source.data() + at, boxHigh - boxLow);
      //(the box's bytes are the whole source: cleared and watched again as the unboxed path does; a box of fewer
      //rows leaves it suspect, its other decoded bytes unseen)
      whole = same && at == 0 && boxHigh - boxLow == entry->source.size();
    }
    if(!same) forget(entry.get()), entry.reset();
    else if(whole) {
      entry->suspect = false;
      memory.watch(boxLow, boxHigh - boxLow);
    }
  }
  //One whose pages were written since (textureWritten()): kept if its bytes are still those it was decoded from (a
  //write beside it in the same 4 KiB, or the same bytes written again), watched again; else decoded afresh, as one
  //with more rows than this PRIM takes is (its other rows' bytes might wait for drawing this PRIM doesn't need).
  if(entry && entry->suspect && !boxed && entry->rows > rows) forget(entry.get()), entry.reset();
  if(entry && entry->suspect && !boxed) {
    u32 kept, keptEnd;
    textureBytes(t, entry->rows, kept, keptEnd);
    drawnFirst(kept, keptEnd - kept);  //(from VRAM primitives waiting to be drawn draw over: threads.cpp)
    Memory::KnownDrawn known;
    Reading reading{*this, kept, keptEnd - kept};
    const u8* bytes = reading.pointer(kept, keptEnd - kept);
    if(bytes && entry->source.size() == keptEnd - kept && !std::memcmp(bytes, entry->source.data(), keptEnd - kept)) {
      entry->suspect = false;
      memory.watch(kept, keptEnd - kept);
    } else {
      forget(entry.get()), entry.reset();
    }
  }
  //A texture is kept once, with as many rows as any primitive has reached: one reaching fewer draws from it as it
  //is, one reaching more gets a longer copy, the rows kept already copied into it (still as their memory is, or
  //they'd be gone) and the rest decoded. A box is served by a copy holding it.
  if(!entry || (boxed ? !covers(*entry) : entry->rows < rows)) {
    auto shorter = std::move(entry);
    //(the whole waiting for the GPU's drawing: only the box decoded, after what the GPU drew in its rows alone)
    u32 first, last;
    bool part = boxed && renderer && memory.vramBusy && vramSpan(low, high - low, first, last) &&
                renderer->drawnOver(*this, first, last);
    if(part) {
      if(shorter) forget(shorter.get()), shorter.reset();
      low = boxLow, high = boxHigh;
    }
    drawnFirst(low, high - low);  //(from VRAM primitives waiting to be drawn draw over: threads.cpp)
    Memory::KnownDrawn known;
    entry = std::make_shared<Decoded>();
    entry->key = key;
    entry->rows = rows;
    entry->right = key.width;
    if(part) {
      entry->part = true, entry->top = box.top, entry->rows = bottom + 1;
      entry->left = box.left, entry->right = box.right + 1;
      u32 width = entry->right - entry->left;
      entry->texels.resize(width * (entry->rows - entry->top));
      decodeTexels(t, clut, t.address, high, width, entry->top, entry->rows, entry->texels.data(), entry->left,
                   entry->right, entry->top, entry->left);
    } else {
      entry->texels.resize(key.width * rows);
      u32 from = 0;
      if(shorter) {
        std::copy(shorter->texels.begin(), shorter->texels.end(), entry->texels.begin());
        from = shorter->rows;
        forget(shorter.get());
      }
      decodeTexels(t, clut, low, high, key.width, from, rows, entry->texels.data());
    }
    if(indexed) entry->palette.assign(clut, clut + sizeof(clut)), entry->paletteChecked = clutVersion;
    //(no copy bigger than the texels: a texture of rows longer than it is wide, as a frame buffer's part, goes as
    //its pages are written, as before)
    if(high - low <= entry->texels.size() * 4) {
      Reading reading{*this, low, high - low};
      const u8* bytes = reading.pointer(low, high - low);
      if(bytes) entry->source.assign(bytes, bytes + (high - low));
    }
    memory.pagesOf(low, high - low, entry->firstPage, entry->lastPage);
    memory.watch(low, high - low);
    for(u32 page = entry->firstPage; page <= entry->lastPage; page++) textures.pages[page].push_back(entry.get());
    textures.bytes += entry->texels.size() * 4;
    textures.entries[key] = entry;
    entry->place = textures.recent.insert(textures.recent.begin(), entry.get());
    //too much kept: those unused longest go (this one, the last used, stays even past the budget by itself)
    while(textures.bytes > textures.budget && textures.recent.size() > 1) forget(textures.recent.back());
  } else {
    textures.recent.splice(textures.recent.begin(), textures.recent, entry->place);
  }
  textures.last = entry;
  look.decoded = entry;
  t.decoded = entry->texels.data();
  t.decodedWidth = key.width;
  t.decodedRows = std::min(rows, entry->rows);
  t.decodedTop = 0, t.decodedLeft = 0, t.decodedRight = key.width;
  //(a part, packed, is the renderer's alone: none of it is the GE's to fetch, but it isn't read from memory either)
  if(entry->part) t.decodedRows = 0, t.decodedRight = 0;
}

//Memory::watchedWritten(): the page changed, so every texture decoded from it may be stale: each is looked at again
//when next drawn with (fillDecoded()), against a copy of the bytes it was decoded from, or goes now if it has none.
auto GE::textureWritten(u32 page) -> void {
  auto found = textures.pages.find(page);
  if(found == textures.pages.end()) return;
  auto stale = found->second;  //(forget() edits the lists)
  for(auto* entry : stale) {
    if(entry->source.empty()) forget(entry);
    else entry->suspect = true;
  }
}

//A decoded texture out of the cache (a primitive drawing with it keeps it until it's done).
auto GE::forget(Decoded* entry) -> void {
  for(u32 page = entry->firstPage; page <= entry->lastPage; page++) {
    auto found = textures.pages.find(page);
    if(found == textures.pages.end()) continue;
    auto& list = found->second;
    list.erase(std::remove(list.begin(), list.end(), entry), list.end());
    if(list.empty()) textures.pages.erase(found);
  }
  textures.bytes -= entry->texels.size() * 4;
  textures.recent.erase(entry->place);
  if(textures.last.get() == entry) textures.last.reset();
  auto found = textures.entries.find(entry->key);
  //(the last reference but a drawing primitive's: entry may be gone after this)
  if(found != textures.entries.end() && found->second.get() == entry) textures.entries.erase(found);
}

auto GE::dropTextures() -> void {
  textures.entries.clear();
  textures.pages.clear();
  textures.recent.clear();
  textures.last.reset();
  textures.bytes = 0;
}

//The texture at (u, v), in texels (a texel's middle is at +0.5): the texel there, or, filtered, the four whose
//middles are nearest, weighted by sixteenths: the top two blended, then the bottom two, then those two results, each
//step dropping its fraction (measured on a PSP, docs/psp-core.md: every pixel of the three filter-magnify files).
auto GE::sample(const Sampler& t, float u, float v) -> u32 {
  return sampleWith(t, t.linear, u, v);
}

//As sample(), filtered as linear says.
//A texture coordinate as sampling takes it: the texel it's in (first; nearest), or the two whose middles it lies
//between (first, second) and how far from the first to the second, in sixteenths (fraction; filtered), each already
//inside the texture (repeated or held at the edge). size and clamp: the texture's width and TEXTURE_WRAP's bit for u,
//or its height and bit for v.
alwaysinline auto GE::texelAxis(float coordinate, u32 size, bool clamp, bool linear) -> TexelAxis {
  auto inside = [&](s32 c) -> s32 {
    s32 last = std::min<s32>(size, 512) - 1;
    return clamp ? std::clamp(c, 0, last) : c & last;
  };
  auto spot = texelSpot(coordinate, linear);
  if(!linear) return {inside(spot.first), 0, 0};
  return {inside(spot.first), inside(spot.first + 1), spot.fraction};
}

//texelAxis() before the texels are put inside the texture: the texel the coordinate is in, or (linear) the first of
//the two whose middles it lies between, and how far toward the second, in sixteenths.
alwaysinline auto GE::texelSpot(float coordinate, bool linear) -> TexelSpot {
  //coordinates as far out as the GE reads them (2^22 texels: round 6's texel-range and recip-vertex read texels at
  //2^17 and past 2^21), wild ones (from garbage, or none at all, from a division by zero) held there
  float held = std::isnan(coordinate) ? 0.0f : std::clamp(coordinate, -4194304.0f, 4194304.0f);
  if(!linear) return {s32(std::floor(held)), 0};
  s32 base = s32(std::floor(held * 256)) - 128;
  return {base >> 8, base >> 4 & 15};
}

//The texel at (x, y), inside the texture: decoded already, or read from memory. (A row past those draw.cpp worked
//out the primitive may reach isn't in the decoded copy, nor in a deferred one a texel its jobs can't take.)
alwaysinline auto GE::fetch(const Sampler& t, s32 x, s32 y) -> u32 {
  assert(!t.decoded || (u32(y) < t.decodedRows && u32(y) >= t.decodedTop && u32(x) >= t.decodedLeft &&
                        u32(x) < t.decodedRight));
  return t.decoded ? t.decoded[y * t.decodedWidth + x] : texel(t, x, y);
}

//The four texels around (u, v) blended: the top two, then the bottom two, then those two results, each step dropping
//its fraction. The four channels go side by side, each in 16 bits of one number: a channel times sixteenths stays
//below 4096, so none spills into the next, and each shift's spill from the next is masked off.
alwaysinline auto GE::filtered(const Sampler& t, TexelAxis u, TexelAxis v) -> u32 {
  auto spread = [](u32 c) -> u64 {
    return (c & 0xff) | u64(c & 0xff00) << 8 | u64(c & 0xff'0000) << 16 | u64(c & 0xff00'0000) << 24;
  };
  constexpr u64 Channels = 0x00ff'00ff'00ff'00ff;
  u64 topLeft = spread(fetch(t, u.first, v.first)), topRight = spread(fetch(t, u.second, v.first));
  u64 bottomLeft = spread(fetch(t, u.first, v.second)), bottomRight = spread(fetch(t, u.second, v.second));
  u64 across = u.fraction, down = v.fraction;
  u64 upper = (topLeft * (16 - across) + topRight * across) >> 4 & Channels;
  u64 lower = (bottomLeft * (16 - across) + bottomRight * across) >> 4 & Channels;
  u64 mixed = (upper * (16 - down) + lower * down) >> 4 & Channels;
  return u32(mixed & 0xff) | u32(mixed >> 8 & 0xff00) | u32(mixed >> 16 & 0xff'0000) | u32(mixed >> 24 & 0xff00'0000);
}

alwaysinline auto GE::sampleWith(const Sampler& t, bool linear, float u, float v) -> u32 {
  auto across = texelAxis(u, t.width, t.clampU, linear), down = texelAxis(v, t.height, t.clampV, linear);
  return linear ? filtered(t, across, down) : fetch(t, across.first, down.first);
}

//How the texture's color (Ct) and the pixel's own (Cf) combine (TEXTURE_FUNCTION: bits 0-2 which, bit 8 whether the
//texture's alpha counts, bit 16 color doubling: the result's color times two), as pspgu.h describes them:
//  modulate Cv = Ct*Cf; decal Cv = Ct (with alpha: Cf*(1-At) + Ct*At); blend Cv = Cf*(1-Ct) + Cc*Ct, with Cc
//  TEXTURE_ENVIRONMENT_COLOR; replace Cv = Ct; add Cv = Cf+Ct. Alpha is Af, or with the texture's alpha At*Af (At
//  for replace; decal keeps Af).
//The PSP's rounding: products are (Cf+1)*Ct/256, except blend's, which rounds up.
static alwaysinline auto textureFunctionWith(u32 function, bool withAlpha, bool doubled, u32 environment, u32 color,
                                             u32 texel) -> u32 {
  s32 fragmentAlpha = channel(color, 3), texelAlpha = channel(texel, 3);
  s32 modulatedAlpha = withAlpha ? (fragmentAlpha + 1) * texelAlpha >> 8 : fragmentAlpha;
  s32 out[3], alpha = modulatedAlpha, twice = doubled ? 2 : 1, down = doubled ? 7 : 8;  //(none of it below zero)
  switch(function) {
  case 0:
    for(u32 n = 0; n < 3; n++) out[n] = (channel(color, n) + 1) * channel(texel, n) * twice >> 8;
    break;
  case 1:
    for(u32 n = 0; n < 3; n++) {
      s32 f = channel(color, n), t = channel(texel, n);
      out[n] = withAlpha ? ((f + 1) * (255 - texelAlpha) + (t + 1) * texelAlpha) >> down : t * twice;
    }
    alpha = fragmentAlpha;
    break;
  case 2:
    for(u32 n = 0; n < 3; n++) {
      s32 f = channel(color, n), t = channel(texel, n);
      out[n] = ((255 - t) * f + t * channel(environment, n) + 255) >> down;
    }
    break;
  case 3:
    for(u32 n = 0; n < 3; n++) out[n] = channel(texel, n) * twice;
    alpha = withAlpha ? texelAlpha : fragmentAlpha;
    break;
  default:  //add (and 5-7, which act as add)
    for(u32 n = 0; n < 3; n++) out[n] = (channel(color, n) + channel(texel, n)) * twice;
    break;
  }
  return pack(out[0], out[1], out[2], alpha);
}

auto GE::textureFunction(u32 color, u32 texel) const -> u32 {
  u32 function = commands[TextureFunction] & 7;
  bool withAlpha = commands[TextureFunction] >> 8 & 1, doubled = commands[TextureFunction] >> 16 & 1;
  return textureFunctionWith(function, withAlpha, doubled, commands[TextureEnvironmentColor], color, texel);
}

//The texture function as a primitive's Look took it from the commands.
alwaysinline auto GE::combine(const Look& look, u32 color, u32 texel) const -> u32 {
  return textureFunctionWith(look.function, look.withAlpha, look.doubled, look.environment, color, texel);
}
