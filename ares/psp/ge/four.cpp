//Drawing four pixels at a time: raster.cpp draws a triangle's or sprite's rows this way when submit() lets it
//(fours).
//
//A row is drawn in fours: four pixels side by side, from a column that's a multiple of four, each in a lane of the
//host's SIMD vectors (GCC's and Clang's own vector types, which become NEON on ARM64 and SSE on x86-64). Each lane
//does exactly what drawing its pixel by itself does (raster.cpp, texture.cpp, pixel.cpp), so that every pixel
//comes out the same, bit for bit:
//  - Whole numbers: the same additions, multiplications, shifts and comparisons, lane by lane, in 32 bits, none of
//    which overflows (where one might, it says why not), but for a triangle's stepped colors, fog and depth and its
//    3D texture coordinates' s, t and q, which run round on purpose and still leave every lane inside the triangle
//    its value (fourFriendly() says why).
//  - Floating point: the same expressions, written the same way, with a vector in every product, so that each lane
//    rounds as the single number did. Where the host has fused multiply-adds (ARM64), the compiler fuses a product
//    into the sum it's part of by the expression's shape, for vectors as for single numbers; a product of two single
//    numbers, made a vector afterwards, wouldn't be fused, so none is written that way. One exception: the GE's
//    reciprocal and the 24-bit products of the perspective divide (reciprocalLanes(), productLanes()) are worked out
//    another way than geReciprocal() and trunc24() work them out, every step exact, so they give the same numbers.
//  - The order: no pixel of a primitive depends on another (raster.cpp) but through the frame and depth buffers it's
//    drawn into. Four pixels read and written at once see what drawing them one after another would, as long as the
//    job's frame buffer and depth buffer don't overlap, so that each pixel's bytes are its own, and its texture isn't
//    read from memory as it draws (texture.cpp): fourFriendly() sees to both.
//  - The depth test comes before the texture. Without the stencil test, failing any test only drops the pixel, and the
//    depth test needs only the pixel's depth: testing it first drops the same pixels, before their texels are looked
//    up for nothing. With it, a pixel failing the depth test still changes the stencil once the alpha and color
//    tests have passed it, so it's kept till then (depthFirst()). A triangle's row goes in runs of fours, every
//    four's depth test of a run first (triangleFours() says why that reads the same depths).
//A row's first and last fours may have lanes outside it. They're worked out and dropped (their texels taken from the
//texture's first), and their bytes of the frame and depth buffers are neither read nor written: where a frame buffer
//is barely wider than the area drawn, they can be another row's pixels, which another thread may be drawing. A four
//wholly inside its row reads and writes its four pixels at once, those dropped with the very bytes they had (its own
//pixels, in its own row, which only this thread draws meanwhile); one that isn't, each lane inside it by itself.
//What isn't drawn here (points, lines, the jobs fourFriendly() turns down) is drawn a pixel at a time, as before.

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

static constexpr GE::s32x4 Lanes = {0, 1, 2, 3};

#if defined(__aarch64__)
static alwaysinline auto toNeon(GE::s32x4 v) -> int32x4_t {
  int32x4_t r;
  std::memcpy(&r, &v, sizeof(r));
  return r;
}
static alwaysinline auto fromNeon(int32x4_t v) -> GE::s32x4 {
  GE::s32x4 r;
  std::memcpy(&r, &v, sizeof(r));
  return r;
}
static alwaysinline auto toNeon(GE::u32x4 v) -> uint32x4_t {
  uint32x4_t r;
  std::memcpy(&r, &v, sizeof(r));
  return r;
}
static alwaysinline auto fromNeon(uint32x4_t v) -> GE::u32x4 {
  GE::u32x4 r;
  std::memcpy(&r, &v, sizeof(r));
  return r;
}
static alwaysinline auto toNeonF(GE::f32x4 v) -> float32x4_t {
  float32x4_t r;
  std::memcpy(&r, &v, sizeof(r));
  return r;
}
static alwaysinline auto loadHalf4(const u8* p) -> GE::s32x4 {
  uint16x4_t half = vld1_u16(reinterpret_cast<const u16*>(p));
  return fromNeon(vreinterpretq_s32_u32(vmovl_u16(half)));
}
static alwaysinline auto storeHalf4(u8* p, GE::u32x4 v) -> void {
  vst1_u16(reinterpret_cast<u16*>(p), vmovn_u32(toNeon(v)));
}
#endif

static alwaysinline auto splatLanes(s32 value) -> GE::s32x4 { return GE::s32x4{} + value; }
static alwaysinline auto anyLane(GE::s32x4 mask) -> bool {
#if defined(__aarch64__)
  return vmaxvq_u32(vreinterpretq_u32_s32(toNeon(mask))) != 0;
#else
  u64 halves[2];
  std::memcpy(halves, &mask, sizeof(halves));
  return (halves[0] | halves[1]) != 0;
#endif
}
//Lane by lane, yes where the mask's lane is set (all bits), else no.
static alwaysinline auto pickLanes(GE::s32x4 mask, GE::s32x4 yes, GE::s32x4 no) -> GE::s32x4 {
#if defined(__aarch64__)
  return fromNeon(vbslq_s32(vreinterpretq_u32_s32(toNeon(mask)), toNeon(yes), toNeon(no)));
#else
  return (yes & mask) | (no & ~mask);
#endif
}
static alwaysinline auto pickLanes(GE::s32x4 mask, GE::f32x4 yes, GE::f32x4 no) -> GE::f32x4 {
  return (GE::f32x4)pickLanes(mask, (GE::s32x4)yes, (GE::s32x4)no);
}
//std::clamp() of each lane (whole numbers).
static alwaysinline auto heldLanes(GE::s32x4 value, s32 low, s32 high) -> GE::s32x4 {
#if defined(__aarch64__)
  return fromNeon(vminq_s32(vmaxq_s32(toNeon(value), vdupq_n_s32(low)), vdupq_n_s32(high)));
#else
  value = pickLanes(value < low, splatLanes(low), value);
  return pickLanes(value > high, splatLanes(high), value);
#endif
}
//std::clamp() of each lane, as it treats floats: (value < low) ? low : (high < value) ? high : value, so that a lane
//that isn't a number stays one.
static alwaysinline auto heldLanes(GE::f32x4 value, float low, float high) -> GE::f32x4 {
  value = pickLanes(value < low, GE::f32x4{} + low, value);
  return pickLanes(value > high, GE::f32x4{} + high, value);
}
//s32(std::floor(value)) of each lane, for values within 2^31 of zero (texelAxis() holds them to 2^30). Cut toward
//zero, then one less where that went up: the conversions are exact there, so this is the floor.
static alwaysinline auto floorLanes(GE::f32x4 value) -> GE::s32x4 {
#if defined(__aarch64__)
  return fromNeon(vcvtq_s32_f32(vrndmq_f32(toNeonF(value))));
#else
  GE::s32x4 cut = __builtin_convertvector(value, GE::s32x4);
  return cut + (__builtin_convertvector(cut, GE::f32x4) > value);  //(a comparison that holds is -1)
#endif
}

//Pass 5: a sprite's per-column texture setup is the same for every band of rows it draws, so keep it per worker
//thread and recompute it only when the job or any coordinate/axis input changes.
namespace {
struct SpriteColumns {
  const GE::Job* job = nullptr;
  const GE::Look* look = nullptr;
  s32 firstX = 0, lastX = 0;
  u32 width = 0, height = 0;
  bool linear = false, divided = false, turned = false, clampU = false, clampV = false;
  s32 columnStart = 0;
  f64 columnFirst = 0, columnStep = 0;
  s32 left = 0, right = 0, leftS = 0, rightS = 0, leftQ = 0, rightQ = 0;
  float sUnit = 0, qUnit = 0;
  alignas(16) s32 acrossFirst[1032], acrossSecond[1032], acrossFraction[1032], heldColumns[1032];
  alignas(16) float reciprocals[1032];
};
}
static thread_local SpriteColumns spriteColumnCache;

//geReciprocal() (draw.cpp) of each lane, the same numbers, four at once but for the chords' table, read a lane at a
//time. (Reading it once when all four lanes share a chord was slower on the RP6: the test costs more than it saves.)
static alwaysinline auto reciprocalLanes(GE::f32x4 x) -> GE::f32x4 {
  auto bits = (GE::u32x4)x;
  auto exponent = (GE::s32x4)(bits >> 23 & 255);
  GE::s32x4 q;
  for(u32 lane = 0; lane < 4; lane++) {
    auto& line = reciprocalChords.chords[bits[lane] >> 16 & 127];
    q[lane] = (64 * line.start + 63 + line.slope * s32(bits[lane] >> 8 & 255)) >> 7;
  }
  //times 2^(111 - exponent) as two powers of two, each a normal float, so that every product is exact (one below
  //2^-126 too: q has 16 significant bits at most); the sign put back; a zero, denormal, infinity or not a number: 0
  GE::s32x4 power = 111 - exponent, half = power >> 1;
  auto value = __builtin_convertvector(q, GE::f32x4) * (GE::f32x4)((half + 127) << 23) *
               (GE::f32x4)((power - half + 127) << 23);
  GE::s32x4 counts = (exponent != 0) & (exponent != 255);
  return (GE::f32x4)(((GE::u32x4)value | (bits & 0x8000'0000)) & (GE::u32x4)counts);
}
//trunc24(integer * unit * reciprocal) (draw.cpp) of each lane, two at a time in doubles, where each product is exact
//and, being 0 or between 2^-300 and 2^300, a normal double (so clearing its fraction past the top 23 bits is all).
static alwaysinline auto productLanes(GE::s32x4 integer, float unit, GE::f32x4 reciprocal) -> GE::f32x4 {
  //(the halves made from lanes, as GCC before 12 has no __builtin_shufflevector)
  using s32x2 = s32 __attribute__((vector_size(8)));
  using f32x2 = float __attribute__((vector_size(8)));
  auto half = [&](s32x2 whole, f32x2 by) {
    auto product = __builtin_convertvector(whole, GE::f64x2) * f64(unit) * __builtin_convertvector(by, GE::f64x2);
    return __builtin_convertvector((GE::f64x2)((GE::u64x2)product & ~u64(0) << 29), f32x2);
  };
  f32x2 low = half(s32x2{integer[0], integer[1]}, f32x2{reciprocal[0], reciprocal[1]});
  f32x2 high = half(s32x2{integer[2], integer[3]}, f32x2{reciprocal[2], reciprocal[3]});
  return GE::f32x4{low[0], low[1], high[0], high[1]};
}
//passes() (pixel.cpp) lane by lane.
static alwaysinline auto passesLanes(u32 comparison, GE::s32x4 a, GE::s32x4 b) -> GE::s32x4 {
  switch(comparison & 7) {
  case 0: return GE::s32x4{};
  case 1: return splatLanes(-1);
  case 2: return a == b;
  case 3: return a != b;
  case 4: return a < b;
  case 5: return a <= b;
  case 6: return a > b;
  }
  return a >= b;
}
//stencilOperation() (pixel.cpp) lane by lane, in a frame buffer of Format: each lane's stencil as the operation
//changes it.
template<u32 Format>
static alwaysinline auto stencilLanes(u32 operation, s32 reference, GE::s32x4 stencil) -> GE::s32x4 {
  switch(operation & 7) {
  case 0: return stencil;
  case 1: return GE::s32x4{};
  case 2: return splatLanes(reference);
  case 3: return ~stencil & 0xff;
  case 4:
    if constexpr(Format == 1) return splatLanes(0xff);
    else if constexpr(Format == 2) return pickLanes(stencil < 0xf0, stencil + 0x10, stencil);
    else return pickLanes(stencil < 0xff, stencil + 1, stencil);
  case 5:
    if constexpr(Format == 1) return GE::s32x4{};
    else if constexpr(Format == 2) return pickLanes(stencil >= 0x10, stencil - 0x10, stencil);
    else return pickLanes(stencil != 0, stencil - 1, GE::s32x4{});
  }
  return stencil;
}
//The logic operation (drawPixelAs(), pixel.cpp) lane by lane, on a channel of the pixels' colors and the frame
//buffer's, each 0-255: bit by bit, as it works on the three channels at once, each kept to its 8 bits.
static alwaysinline auto logicLanes(u32 operation, GE::s32x4 s, GE::s32x4 d) -> GE::s32x4 {
  switch(operation & 15) {
  case 0:  return GE::s32x4{};
  case 1:  return s & d;
  case 2:  return s & ~d;
  case 3:  return s;
  case 4:  return ~s & d;
  case 5:  return d;
  case 6:  return s ^ d;
  case 7:  return s | d;
  case 8:  return ~(s | d) & 0xff;
  case 9:  return ~(s ^ d) & 0xff;
  case 10: return ~d & 0xff;
  case 11: return (s | ~d) & 0xff;
  case 12: return ~s & 0xff;
  case 13: return (~s | d) & 0xff;
  case 14: return ~(s & d) & 0xff;
  }
  return splatLanes(0xff);
}

template<GE::FourBlend Blend, bool Stencil, bool Clear, bool Fast>
struct FourChoice {
  static constexpr GE::FourBlend blend = Blend;
  static constexpr bool stencil = Stencil;
  static constexpr bool clear = Clear;
  static constexpr bool fast = Fast;
};

//Whether the job may be drawn four pixels at a time (see the top of this file): a triangle or a sprite, its texture
//(if any) kept decoded, or to be as its batch starts (deferred: no band draws before
//that, threads.cpp; one whose primitive is drawn at once instead, defer() turning it down, is read from memory as it
//draws), and its frame buffer's bytes apart from its depth buffer's (when it reaches it) and neither running round
//VRAM's end.
//A triangle's size doesn't matter: its rows are found in 64 bits, as triangleRows() finds them, and its stepped
//values (colors, fog, depth, and in 3D the texture coordinates' s, t and q) stay inside 32 bits at every pixel inside
//it, however steep their steps. All the steps of a triangle come from one reciprocal of its area (stepped(),
//draw.cpp), so each is its true step times one factor between 1 - 2^-15 and 1, less under 1 for rounding down. At a
//pixel inside the triangle the true blend lies between the corners' values (each within 2^30 of 0: a depth is at
//most 65535 16384ths), so the stepped value is off it by under a 2^15th of 2^30, plus one for each sixteenth from the
//corner (under 2^18: positions are held within 2^16 sixteenths of 0, each way).
auto GE::fourFriendly(const Job& job) const -> bool {
  if(!fourPixels || (job.kind != Job::Kind::Sprite && job.kind != Job::Kind::Triangle)) return false;
  auto& look = *job.look;
  auto& p = look.pixel;
  if(look.textured && !look.texture.decoded && !(look.deferRows && drawing.recording)) return false;
  u32 bytes = p.format == 3 ? 4 : 2;
  u64 colorLow = p.frameBuffer + (u64(job.firstY) * p.stride + job.firstX) * bytes;
  u64 colorHigh = p.frameBuffer + (u64(job.lastY) * p.stride + job.lastX) * bytes + bytes - 1;
  if(colorHigh >= Memory::VRAMSize) return false;
  if(p.clear ? p.clearDepth : p.depthTest) {
    u64 depthLow = p.depthBuffer + (u64(job.firstY) * p.depthStride + job.firstX) * 2;
    u64 depthHigh = p.depthBuffer + (u64(job.lastY) * p.depthStride + job.lastX) * 2 + 1;
    if(depthHigh >= Memory::VRAMSize) return false;
    depthLow &= ~0x3fffull, depthHigh |= 0x3fff;  //(each 16 KiB rearranged: memory.hpp)
    if(depthLow <= colorHigh && colorLow <= depthHigh) return false;
  }
  return true;
}

//The depth range test, and the depth test, of four pixels whose depths are worked out (see the top of this file): the
//lanes failing them are dropped, but with the stencil test those failing the depth test, which still change the
//stencil, stay (four.passed says which passed). Returns whether any lane is left. (The depth buffer's four values,
//read here, stay in four.depth for the write.)
template<u32 Format>
alwaysinline auto GE::depthFirst(const PixelState& p, s32 x, s32 y, Four& four) -> bool {
  four.passed = splatLanes(-1);
  if(p.depthRange) four.live &= (four.z >= s32(p.minDepth)) & (four.z <= s32(p.maxDepth));
  if(p.clear ? p.clearDepth : p.depthTest) {
    //The four depths are side by side even as the GE rearranges its depth buffer: the four's first byte is a
    //multiple of 8 (the buffer starts on 16 bytes, its rows are multiples of 4 pixels long, the four starts on a
    //multiple of 4), and either rearrangement leaves an offset's low 5 bits as they are (memory.hpp).
    u32 at = Memory::vramOffset(Memory::depthCopy(Format),
                                (p.depthBuffer + (y * p.depthStride + x) * 2) & (Memory::VRAMSize - 1));
#if defined(__aarch64__)
    if(four.full) {
      four.depth = loadHalf4(memory.vram.data() + at);
    } else {
      u16 depths[4] = {};
      for(u32 n = 0; n < 4; n++) if(four.inside[n]) std::memcpy(&depths[n], memory.vram.data() + at + n * 2, 2);
      four.depth = GE::s32x4{depths[0], depths[1], depths[2], depths[3]};
    }
#else
    u16 depths[4] = {};
    if(four.full) std::memcpy(depths, memory.vram.data() + at, sizeof(depths));
    else for(u32 n = 0; n < 4; n++) if(four.inside[n]) std::memcpy(&depths[n], memory.vram.data() + at + n * 2, 2);
    four.depth = GE::s32x4{depths[0], depths[1], depths[2], depths[3]};
#endif
    if(!p.clear) four.passed = passesLanes(p.depthFunction, four.z, four.depth);
    if(!p.clear && !p.stencilTest) four.live &= four.passed;
  }
  return anyLane(four.live);
}

//texelAxis() (texture.cpp) lane by lane: the texel(s) each lane's coordinate is in, inside the texture, and the
//fraction between them (filtered).
static alwaysinline auto texelAxisLanes(GE::f32x4 coordinate, u32 size, bool clamp, bool linear, GE::s32x4 (&axis)[3])
  -> void {
  s32 last = std::min<s32>(size, 512) - 1;
  auto inside = [&](GE::s32x4 c) { return clamp ? heldLanes(c, 0, last) : c & last; };
  GE::f32x4 held = pickLanes(coordinate != coordinate, GE::f32x4{}, heldLanes(coordinate, -4194304.0f, 4194304.0f));
  if(!linear) {
    axis[0] = inside(floorLanes(held)), axis[1] = axis[2] = GE::s32x4{};
    return;
  }
  GE::s32x4 base = floorLanes(held * 256) - 128;
  axis[0] = inside(base >> 8), axis[1] = inside((base >> 8) + 1), axis[2] = base >> 4 & 15;
}

//The texels at four pixels' texel axes (u and v: first, second, fraction), filtered or not, as sampleWith() takes
//them, as four lanes each of red, green, blue and alpha. The texture is kept decoded (fourFriendly()); lanes not
//live take the texture's first texel, as theirs may lie past the rows kept.
template<bool Linear, bool Coalesce>
alwaysinline auto GE::texelsFour(const Look& look, s32x4 live, const s32x4 (&u)[3], const s32x4 (&v)[3],
                                 s32x4 (&texel)[4]) const -> void {
  auto& t = look.texture;
  s32 width = t.decodedWidth;
  auto gather = [&](s32x4 x, s32x4 y) -> u32x4 {
    s32x4 at = pickLanes(live, y * width + x, s32x4{});
    return u32x4{t.decoded[at[0]], t.decoded[at[1]], t.decoded[at[2]], t.decoded[at[3]]};
  };
  if constexpr(!Linear) {
    if constexpr(Coalesce) {
      s32 x0 = u[0][0], y0 = v[0][0];
      //Pass 5: all four lanes live, same row, four consecutive columns: one 16-byte load instead of four gathers.
      s32x4 bad = (~live) | (u[0] != (x0 + Lanes)) | (v[0] != splatLanes(y0));
      if(!anyLane(bad) && x0 >= 0 && x0 + 3 < width && u32(y0) < t.decodedRows) {
        u32x4 texels;
        std::memcpy(&texels, t.decoded + y0 * width + x0, sizeof(texels));
        for(u32 n = 0; n < 4; n++) texel[n] = s32x4(texels >> n * 8 & 0xff);
        return;
      }
    }
    u32x4 texels = gather(u[0], v[0]);
    for(u32 n = 0; n < 4; n++) texel[n] = s32x4(texels >> n * 8 & 0xff);
    return;
  }
  u32x4 topLeft, topRight, bottomLeft, bottomRight;
  auto fallback = [&] {
    if(width >= 2 && !anyLane(live & (u[1] != u[0] + 1))) {
      //Each right texel just after its left one (not repeated round, nor held at the edge): the two read at once.
      //(Lanes not live read the first two texels, which a texture at least two wide has.)
      s32x4 top = pickLanes(live, v[0] * width + u[0], s32x4{}), bottom = pickLanes(live, v[1] * width + u[0], s32x4{});
      //(each lane's two texels read where they are: a lane not live reads the first two, which a texture two wide has)
      topLeft = u32x4{t.decoded[top[0]], t.decoded[top[1]], t.decoded[top[2]], t.decoded[top[3]]};
      topRight = u32x4{t.decoded[top[0] + 1], t.decoded[top[1] + 1], t.decoded[top[2] + 1], t.decoded[top[3] + 1]};
      bottomLeft = u32x4{t.decoded[bottom[0]], t.decoded[bottom[1]], t.decoded[bottom[2]], t.decoded[bottom[3]]};
      bottomRight = u32x4{t.decoded[bottom[0] + 1], t.decoded[bottom[1] + 1], t.decoded[bottom[2] + 1],
                          t.decoded[bottom[3] + 1]};
    } else {
      topLeft = gather(u[0], v[0]), topRight = gather(u[1], v[0]);
      bottomLeft = gather(u[0], v[1]), bottomRight = gather(u[1], v[1]);
    }
  };
  bool coalesced = false;
  if constexpr(Coalesce) {
    //Pass 5: all four lanes live and their texels span five consecutive columns on two fixed rows: two 16-byte loads
    //per row (at +0 and +1) give left and right texels, cutting sixteen scalar loads to four vector loads.
    s32 ux = u[0][0], vy0 = v[0][0], vy1 = v[1][0];
    s32x4 bad = (~live) | (u[0] != (ux + Lanes)) | (u[1] != (ux + 1 + Lanes)) |
                (v[0] != splatLanes(vy0)) | (v[1] != splatLanes(vy1));
    if(!anyLane(bad) && ux >= 0 && ux + 4 < width && u32(vy0) < t.decodedRows && u32(vy1) < t.decodedRows) {
      auto load4 = [&](s32 at) -> u32x4 {
        u32x4 value;
        std::memcpy(&value, t.decoded + at, sizeof(value));
        return value;
      };
      s32 topAt = vy0 * width + ux, bottomAt = vy1 * width + ux;
      topLeft = load4(topAt), topRight = load4(topAt + 1);
      bottomLeft = load4(bottomAt), bottomRight = load4(bottomAt + 1);
      coalesced = true;
    }
  }
  if(!coalesced) fallback();
  //filtered(): the top two blended across, then the bottom two, then those two down, each step dropping its
  //fraction; two channels side by side in each lane's 32 bits (red and blue, then green and alpha), 16 bits each, as
  //filtered() has four in 64: a channel times sixteenths stays below 4096, so none spills into the next, and each
  //shift's spill from the next is masked off.
  constexpr u32 Two = 0x00ff'00ff;
  //(the filter's arithmetic in 16-bit lanes: each lane's two channels sit side by side as 16-bit values, so a channel
  //times sixteenths stays below 4096, and the multiplies are the host's 16-bit ones, two channels a lane at once)
  using u16x8 = u16 __attribute__((vector_size(16)));
  auto spread = [](u32x4 value) -> u16x8 {
    return u16x8{u16(value[0]), u16(value[0]), u16(value[1]), u16(value[1]), u16(value[2]), u16(value[2]),
                 u16(value[3]), u16(value[3])};
  };
  auto wide = [](u32x4 value) -> u16x8 { u16x8 lanes; std::memcpy(&lanes, &value, sizeof(lanes)); return lanes; };
  auto narrow = [](u16x8 lanes) -> u32x4 { u32x4 value; std::memcpy(&value, &lanes, sizeof(value)); return value; };
  constexpr u16x8 Bytes = {0x00ff, 0x00ff, 0x00ff, 0x00ff, 0x00ff, 0x00ff, 0x00ff, 0x00ff};
  u32x4 across = u32x4(u[2]), down = u32x4(v[2]);
  u16x8 acrossWide = spread(across), acrossLess = spread(u32x4{} + 16 - across);
  u16x8 downWide = spread(down), downLess = spread(u32x4{} + 16 - down);
  auto blend = [&](u32x4 topLeft, u32x4 topRight, u32x4 bottomLeft, u32x4 bottomRight) -> u32x4 {
    u16x8 topLeftWide = wide(topLeft), topRightWide = wide(topRight);
    u16x8 bottomLeftWide = wide(bottomLeft), bottomRightWide = wide(bottomRight);
    u16x8 upper = (topLeftWide * acrossLess + topRightWide * acrossWide) >> 4 & Bytes;
    u16x8 lower = (bottomLeftWide * acrossLess + bottomRightWide * acrossWide) >> 4 & Bytes;
    return narrow((upper * downLess + lower * downWide) >> 4 & Bytes);
  };
  u32x4 redBlue = blend(topLeft & Two, topRight & Two, bottomLeft & Two, bottomRight & Two);
  u32x4 greenAlpha = blend(topLeft >> 8 & Two, topRight >> 8 & Two, bottomLeft >> 8 & Two, bottomRight >> 8 & Two);
  texel[0] = s32x4(redBlue & 0xff), texel[1] = s32x4(greenAlpha & 0xff);
  texel[2] = s32x4(redBlue >> 16), texel[3] = s32x4(greenAlpha >> 16);
}

//The texture function (textureFunctionWith(), texture.cpp) lane by lane, on the pixels' colors and their texels,
//each channel held to 0-255 at the end as pack() holds it. (Every sum stays below 2^18.)
//All other texture functions and doubled modes: kept out of line so the hot MODULATE/REPLACE paths stay tiny.
[[gnu::noinline]] static auto combineFourOther(const GE::Look& look, GE::s32x4 (&color)[4],
                                               const GE::s32x4 (&texel)[4]) -> void {
  GE::s32x4 fragmentAlpha = color[3], texelAlpha = texel[3];
  GE::s32x4 alpha = look.withAlpha ? (fragmentAlpha + 1) * texelAlpha >> 8 : fragmentAlpha;
  s32 twice = look.doubled ? 2 : 1, down = look.doubled ? 7 : 8;
  GE::s32x4 out[3];
  switch(look.function) {
  case 0:
    //(the doubled texture's own scaling is the shift's (down is 7 then, 8 otherwise): a shift, not a multiply)
    for(u32 n = 0; n < 3; n++) out[n] = (color[n] + 1) * texel[n] >> down;
    break;
  case 1:
    for(u32 n = 0; n < 3; n++) {
      out[n] = look.withAlpha ? ((color[n] + 1) * (255 - texelAlpha) + (texel[n] + 1) * texelAlpha) >> down
                              : texel[n] * twice;
    }
    alpha = fragmentAlpha;
    break;
  case 2:
    for(u32 n = 0; n < 3; n++) {
      out[n] = ((255 - texel[n]) * color[n] + texel[n] * s32(channel(look.environment, n)) + 255) >> down;
    }
    break;
  case 3:
    for(u32 n = 0; n < 3; n++) out[n] = texel[n] * twice;
    alpha = look.withAlpha ? texelAlpha : fragmentAlpha;
    break;
  default:
    for(u32 n = 0; n < 3; n++) out[n] = (color[n] + texel[n]) * twice;
    break;
  }
  for(u32 n = 0; n < 3; n++) color[n] = heldLanes(out[n], 0, 255);
  color[3] = heldLanes(alpha, 0, 255);
}

//The texture function (textureFunctionWith(), texture.cpp) lane by lane, on the pixels' colors and their texels,
//each channel held to 0-255 at the end as pack() holds it. (Every sum stays below 2^18.) Inlines MODULATE and
//REPLACE, the two dominant PSP modes, with no indirect call; everything else is out of line.
alwaysinline auto GE::combineFour(const Look& look, s32x4 (&color)[4], const s32x4 (&texel)[4]) const -> void {
  if(look.function == 0 && !look.doubled) {
    s32x4 fragmentAlpha = color[3], texelAlpha = texel[3];
    s32x4 alpha = look.withAlpha ? (fragmentAlpha + 1) * texelAlpha >> 8 : fragmentAlpha;
    s32x4 out[3];
    for(u32 n = 0; n < 3; n++) out[n] = (color[n] + 1) * texel[n] >> 8;
    for(u32 n = 0; n < 3; n++) color[n] = heldLanes(out[n], 0, 255);
    color[3] = heldLanes(alpha, 0, 255);
  } else if(look.function == 3 && !look.doubled) {
    for(u32 n = 0; n < 3; n++) color[n] = texel[n];
    color[3] = look.withAlpha ? texel[3] : color[3];
  } else {
    combineFourOther(look, color, texel);
  }
}

//The pixel pipeline (drawPixelAs(), pixel.cpp) for four pixels whose color, depth and fog are worked out, and which
//depthFirst() has seen: the alpha test, fog, the color test, the stencil test, the depth written, blending, dithering,
//the logic operation and the frame buffer written, lane by lane. All four lanes are written at once, those dropped with the very bytes
//they had (or their stencil changed, by the stencil test).
template<u32 Format, GE::FourBlend Blend, bool Stencil, bool Clear, bool Fast>
alwaysinline auto GE::pixelsFour(const PixelState& p, s32 x, s32 y, Four& four, const s32x4 (&fogColor)[3],
                                 const s32x4 (&fixedA)[3], const s32x4 (&fixedB)[3], const s32x4& ditherRow) -> void {
  constexpr u32 bytes = Format == 3 ? 4 : 2;
  constexpr u32 colorBits = Format == 0 ? 0xffff : Format == 1 ? 0x7fff : Format == 2 ? 0x0fff : 0x00ff'ffff;
  constexpr u32 stencilBits = (Format == 3 ? 0xffff'ffff : 0xffff) & ~colorBits;
  u8* vram = memory.vram.data();
  //(the four's bytes are side by side and on a multiple of their size: see depthFirst())
  u32 at = (p.frameBuffer + (y * p.stride + x) * bytes) & (Memory::VRAMSize - 1);
  auto& color = four.color;
  auto writeDepth = [&] {
    u32 offset = Memory::vramOffset(Memory::depthCopy(Format),
                                    (p.depthBuffer + (y * p.depthStride + x) * 2) & (Memory::VRAMSize - 1));
    s32x4 depth = pickLanes(four.live, four.z, four.depth);
#if defined(__aarch64__)
    if(four.full) {
      storeHalf4(vram + offset, u32x4(depth));
      return;
    }
#endif
    u16 depths[4] = {u16(depth[0]), u16(depth[1]), u16(depth[2]), u16(depth[3])};
    if(four.full) std::memcpy(vram + offset, depths, sizeof(depths));
    else for(u32 n = 0; n < 4; n++) if(four.live[n]) std::memcpy(vram + offset + n * 2, &depths[n], 2);
  };
  //narrowPixel() lane by lane: each channel's top bits
  auto narrow = [&](const s32x4 (&value)[4]) -> u32x4 {
    u32x4 r = u32x4(value[0]), g = u32x4(value[1]), b = u32x4(value[2]), a = u32x4(value[3]);
    if constexpr(Format == 0) return r >> 3 | g >> 2 << 5 | b >> 3 << 11;
    if constexpr(Format == 1) return r >> 3 | g >> 3 << 5 | b >> 3 << 10 | a >> 7 << 15;
    if constexpr(Format == 2) return r >> 4 | g >> 4 << 4 | b >> 4 << 8 | a >> 4 << 12;
    return r | g << 8 | b << 16 | a << 24;
  };
  auto loadOld = [&](const s32x4& mask) -> u32x4 {
    u32x4 old{};
    if(four.full && bytes == 4) {
      std::memcpy(&old, vram + at, 16);
    } else if(four.full) {
#if defined(__aarch64__)
      old = u32x4(loadHalf4(vram + at));
#else
      u16 halves[4];
      std::memcpy(halves, vram + at, 8);
      old = u32x4{halves[0], halves[1], halves[2], halves[3]};
#endif
    } else {
      u32 pixels[4] = {};
      for(u32 n = 0; n < 4; n++) {
        if(!mask[n]) continue;
        if constexpr(bytes == 4) std::memcpy(&pixels[n], vram + at + n * 4, 4);
        else { u16 half; std::memcpy(&half, vram + at + n * 2, 2); pixels[n] = half; }
      }
      old = u32x4{pixels[0], pixels[1], pixels[2], pixels[3]};
    }
    return old;
  };
  auto storePixels = [&](u32x4 pixel, const s32x4& mask) {
    if(four.full) {
      if constexpr(bytes == 4) std::memcpy(vram + at, &pixel, 16);
      else {
#if defined(__aarch64__)
        storeHalf4(vram + at, pixel);
#else
        u16 halves[4] = {u16(pixel[0]), u16(pixel[1]), u16(pixel[2]), u16(pixel[3])};
        std::memcpy(vram + at, halves, 8);
#endif
      }
      return;
    }
    for(u32 n = 0; n < 4; n++) {
      if(!mask[n]) continue;
      if constexpr(bytes == 4) { u32 word = pixel[n]; std::memcpy(vram + at + n * 4, &word, 4); }
      else { u16 half = pixel[n]; std::memcpy(vram + at + n * 2, &half, 2); }
    }
  };
  auto widenRGB = [&](u32x4 old, s32x4 (&out)[3]) {
    s32x4 c = s32x4(old);
    if constexpr(Format == 0) {
      s32x4 r = c & 31, g = c >> 5 & 63, b = c >> 11 & 31;
      out[0] = r << 3 | r >> 2, out[1] = g << 2 | g >> 4, out[2] = b << 3 | b >> 2;
    } else if constexpr(Format == 1) {
      s32x4 r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
      out[0] = r << 3 | r >> 2, out[1] = g << 3 | g >> 2, out[2] = b << 3 | b >> 2;
    } else if constexpr(Format == 2) {
      for(u32 n = 0; n < 3; n++) { s32x4 v = c >> n * 4 & 15; out[n] = v << 4 | v; }
    } else {
      for(u32 n = 0; n < 3; n++) out[n] = s32x4(old >> n * 8 & 0xff);
    }
  };

  auto widenAlpha = [&](u32x4 old) -> s32x4 {
    s32x4 c = s32x4(old);
    if constexpr(Format == 0) return s32x4{};
    else if constexpr(Format == 1) return pickLanes((c >> 15 & 1) != 0, splatLanes(255), s32x4{});
    else if constexpr(Format == 2) { s32x4 v = c >> 12 & 15; return v << 4 | v; }
    else return s32x4(old >> 24 & 0xff);
  };

  if constexpr(Fast) {
    if constexpr(Clear) {
      if(p.clearDepth) writeDepth();
      u32 keep = p.writeMask | (p.clearColor ? 0 : colorBits) | (p.clearAlpha ? 0 : stencilBits);
      if(keep == (bytes == 4 ? u32(0xffff'ffff) : u32(0xffff))) return;  //all bits kept: the pixels stay as they were
      if(keep == 0 && (!four.full || !anyLane(~four.live))) return storePixels(narrow(color), four.live);
      u32x4 old = loadOld(four.inside);
      u32x4 pixel = (narrow(color) & ~keep) | (old & keep);
      pixel = u32x4(pickLanes(four.live, s32x4(pixel), s32x4(old)));
      return storePixels(pixel, four.live);
    }
    s32x4 alpha = color[3];
    if(p.alphaTest) {
      four.live &= passesLanes(p.alphaFunction, alpha & s32(p.alphaMask), splatLanes(p.alphaReference & p.alphaMask));
    }
    if(!anyLane(four.live)) return;
    if(p.fog) {
      for(u32 n = 0; n < 3; n++) {
        color[n] = (color[n] * four.fog + fogColor[n] * (255 - four.fog) + 255) >> 8;
      }
    }
    //The frame buffer's old pixels are loaded only where this path reads them: blending, the stencil test and
    //preserved stencil/alpha bits always need them, as do a write mask and the lanes of a full four that the alpha
    //or depth test dropped (the whole four is stored at once).
    bool needOld;
    if constexpr(Blend != FourBlend::None || Stencil || stencilBits != 0) needOld = true;
    else needOld = p.writeMask != 0 || (four.full && anyLane(~four.live));
    u32x4 old{};
    if(needOld) old = loadOld(four.live);
    s32x4 oldRgb[3];
    if constexpr(Blend != FourBlend::None) widenRGB(old, oldRgb);
    s32x4 rgb[4] = {color[0], color[1], color[2], s32x4{}};
    s32x4 writes = four.live;
    if constexpr(Stencil) {
      s32x4 stencil = widenAlpha(old);
      s32x4 passes = passesLanes(p.stencilFunction, splatLanes(p.stencilReference & p.stencilMask),
                                 stencil & s32(p.stencilMask));
      s32x4 drawn = passes & four.passed;
      stencil = pickLanes(drawn, stencilLanes<Format>(p.stencilPass, p.stencilReference, stencil),
                          pickLanes(passes, stencilLanes<Format>(p.stencilDepthFail, p.stencilReference, stencil),
                                    stencilLanes<Format>(p.stencilFail, p.stencilReference, stencil)));
      s32x4 only[4] = {s32x4{}, s32x4{}, s32x4{}, stencil};
      u32 keepStencil = p.writeMask | colorBits;
      old = u32x4(pickLanes(writes & ~drawn, s32x4((narrow(only) & ~keepStencil) | (old & keepStencil)), s32x4(old)));
      four.live &= drawn;
      if(!anyLane(four.live)) return storePixels(old, writes);
      rgb[3] = stencil;
    }
    if constexpr(Blend != FourBlend::None) {
      [[maybe_unused]] s32x4 alpha2 = alpha * 2 + 1, invAlpha2 = (255 - alpha) * 2 + 1;
      for(u32 n = 0; n < 3; n++) {
        s32x4 s = color[n], d = oldRgb[n];
        s32x4 sourceTerm, destinationTerm;
        if constexpr(Blend == FourBlend::SrcAlpha) {
          sourceTerm = (s * 2 + 1) * alpha2 >> 10;
          destinationTerm = (d * 2 + 1) * invAlpha2 >> 10;
        } else if constexpr(Blend == FourBlend::FixedFixedAdd) {
          s32x4 fA = fixedA[n], fB = fixedB[n];
          sourceTerm = (s * 2 + 1) * (fA * 2 + 1) >> 10;
          destinationTerm = (d * 2 + 1) * (fB * 2 + 1) >> 10;
        } else if constexpr(Blend == FourBlend::SrcAlphaFixedAdd) {
          s32x4 fB = fixedB[n];
          sourceTerm = (s * 2 + 1) * alpha2 >> 10;
          destinationTerm = (d * 2 + 1) * (fB * 2 + 1) >> 10;
        } else if constexpr(Blend == FourBlend::FixedInvSrcColorAdd) {
          s32x4 fA = fixedA[n];
          sourceTerm = (s * 2 + 1) * (fA * 2 + 1) >> 10;
          destinationTerm = (d * 2 + 1) * ((255 - s) * 2 + 1) >> 10;
        } else if constexpr(Blend == FourBlend::FixedSrcAlphaAdd) {
          s32x4 fA = fixedA[n];
          sourceTerm = (s * 2 + 1) * (fA * 2 + 1) >> 10;
          destinationTerm = (d * 2 + 1) * alpha2 >> 10;
        } else if constexpr(Blend == FourBlend::FixedInvSrcAlphaAdd) {
          s32x4 fA = fixedA[n];
          sourceTerm = (s * 2 + 1) * (fA * 2 + 1) >> 10;
          destinationTerm = (d * 2 + 1) * invAlpha2 >> 10;
        } else if constexpr(Blend == FourBlend::DstColorFixedAdd) {
          s32x4 fB = fixedB[n];
          sourceTerm = (s * 2 + 1) * (d * 2 + 1) >> 10;
          destinationTerm = (d * 2 + 1) * (fB * 2 + 1) >> 10;
        } else {  //DstColorSrcColorAdd
          sourceTerm = (s * 2 + 1) * (d * 2 + 1) >> 10;
          destinationTerm = sourceTerm;
        }
        rgb[n] = sourceTerm + destinationTerm;
      }
    }
    if(p.dither) {
      for(u32 n = 0; n < 3; n++) rgb[n] += ditherRow;
    }
    if(Blend != FourBlend::None || p.dither) {
      for(u32 n = 0; n < 3; n++) rgb[n] = heldLanes(rgb[n], 0, 255);
    }
    u32 keep = p.writeMask | (Stencil ? 0 : stencilBits);
    u32x4 pixel = (narrow(rgb) & ~keep) | (old & keep);
    pixel = u32x4(pickLanes(four.live, s32x4(pixel), s32x4(old)));
    if(p.depthWrite) writeDepth();
    return storePixels(pixel, writes);
  }

  u32x4 old = loadOld(four.inside);
  s32x4 writes = four.live;  //the lanes written: those drawn, and those the stencil test dropped
  auto write = [&](u32x4 pixel, u32 keep) {
    pixel = (pixel & ~keep) | (old & keep);
    pixel = u32x4(pickLanes(four.live, s32x4(pixel), s32x4(old)));
    storePixels(pixel, writes);
  };

  if(p.clear) {  //the vertex's alpha goes in as the stencil
    if(p.clearDepth) writeDepth();
    return write(narrow(color), p.writeMask | (p.clearColor ? 0 : colorBits) | (p.clearAlpha ? 0 : stencilBits));
  }
  s32x4 alpha = color[3];
  if(p.alphaTest) {
    four.live &= passesLanes(p.alphaFunction, alpha & s32(p.alphaMask), splatLanes(p.alphaReference & p.alphaMask));
  }
  if(p.fog) {  //(color * fog + fog color * (255 - fog) + 255 stays below 65536, and shifted, below 256)
    for(u32 n = 0; n < 3; n++) {
      color[n] = (color[n] * four.fog + fogColor[n] * (255 - four.fog) + 255) >> 8;
    }
  }
  if(p.colorTest && p.colorFunction != 1) {
    s32x4 equal = splatLanes(-1);
    for(u32 n = 0; n < 3; n++) {
      s32 mask = channel(p.colorMask, n);
      equal &= (color[n] & mask) == s32(channel(p.colorReference, n) & mask);
    }
    four.live &= p.colorFunction == 0 ? s32x4{} : p.colorFunction == 2 ? equal : ~equal;
  }
  if(!anyLane(four.live)) return;

  //the frame buffer's colors, widened (widenPixel()): each narrow channel's top bits repeated; 5650's alpha 0. Its
  //alpha is the stencil.
  s32x4 oldColor[4];
  {
    s32x4 rgbOld[3];
    widenRGB(old, rgbOld);
    for(u32 n = 0; n < 3; n++) oldColor[n] = rgbOld[n];
    s32x4 c = s32x4(old);
    if constexpr(Format == 0) oldColor[3] = s32x4{};
    else if constexpr(Format == 1) oldColor[3] = pickLanes((c >> 15 & 1) != 0, splatLanes(255), s32x4{});
    else if constexpr(Format == 2) { s32x4 v = c >> 12 & 15; oldColor[3] = v << 4 | v; }
    else oldColor[3] = s32x4(old >> 24 & 0xff);
  }
  //The stencil test: a lane failing it, or the depth test (depthFirst() kept those), has its stencil changed as
  //STENCIL_OPERATION's "fail" or "depth fail" says, its color kept, and is dropped; the rest take "pass"'s.
  s32x4 stencil = oldColor[3];
  writes = four.live;
  if(p.stencilTest) {
    s32 reference = p.stencilReference;
    s32x4 passes = passesLanes(p.stencilFunction, splatLanes(reference & p.stencilMask), stencil & s32(p.stencilMask));
    s32x4 drawn = passes & four.passed;
    stencil = pickLanes(drawn, stencilLanes<Format>(p.stencilPass, reference, stencil),
                        pickLanes(passes, stencilLanes<Format>(p.stencilDepthFail, reference, stencil),
                                  stencilLanes<Format>(p.stencilFail, reference, stencil)));
    s32x4 only[4] = {s32x4{}, s32x4{}, s32x4{}, stencil};
    u32 keep = p.writeMask | colorBits;
    old = u32x4(pickLanes(four.live & ~drawn, s32x4((narrow(only) & ~keep) | (old & keep)), s32x4(old)));
    four.live &= drawn;
    if(!anyLane(four.live)) return write(old, 0);
  }
  if(p.depthWrite) writeDepth();
  s32x4 rgb[4] = {color[0], color[1], color[2], stencil};
  if(p.blend) {
    s32x4 sourceAlpha = alpha, destinationAlpha = oldColor[3];
    auto factors = [&](u32 which, const s32x4 (&other)[4], const s32x4 (&fixed)[3], s32x4 (&factor)[3]) {
      switch(which) {
      case 0: for(u32 n = 0; n < 3; n++) factor[n] = other[n]; return;
      case 1: for(u32 n = 0; n < 3; n++) factor[n] = 255 - other[n]; return;
      case 2: factor[0] = factor[1] = factor[2] = sourceAlpha; return;
      case 3: factor[0] = factor[1] = factor[2] = 255 - sourceAlpha; return;
      case 4: factor[0] = factor[1] = factor[2] = destinationAlpha; return;
      case 5: factor[0] = factor[1] = factor[2] = 255 - destinationAlpha; return;
      case 6: factor[0] = factor[1] = factor[2] = 2 * sourceAlpha; return;
      case 7: factor[0] = factor[1] = factor[2] = 255 - heldLanes(2 * sourceAlpha, 0, 255); return;
      case 8: factor[0] = factor[1] = factor[2] = 2 * destinationAlpha; return;
      case 9: factor[0] = factor[1] = factor[2] = 255 - heldLanes(2 * destinationAlpha, 0, 255); return;
      }
      for(u32 n = 0; n < 3; n++) factor[n] = fixed[n];
    };
    s32x4 sourceFactor[3], destinationFactor[3];
    factors(p.blendSource, oldColor, fixedA, sourceFactor);
    factors(p.blendDestination, color, fixedB, destinationFactor);
    //(each term's product is at most 511 * 1021, well inside 32 bits)
    for(u32 n = 0; n < 3; n++) {
      s32x4 s = color[n], d = oldColor[n];
      s32x4 sourceTerm = (s * 2 + 1) * (sourceFactor[n] * 2 + 1) >> 10;
      s32x4 destinationTerm = (d * 2 + 1) * (destinationFactor[n] * 2 + 1) >> 10;
      switch(p.blendOperation) {
      case 0:  rgb[n] = sourceTerm + destinationTerm; break;
      case 1:  rgb[n] = sourceTerm - destinationTerm; break;
      case 2:  rgb[n] = destinationTerm - sourceTerm; break;
      case 3:  rgb[n] = pickLanes(s < d, s, d); break;
      case 4:  rgb[n] = pickLanes(s > d, s, d); break;
      case 5:  rgb[n] = pickLanes(s < d, d - s, s - d); break;
      default: rgb[n] = s; break;
      }
    }
  }
  if(p.dither) {  //(the four starts on a multiple of four: lane n is column n of the matrix)
    for(u32 n = 0; n < 3; n++) rgb[n] += ditherRow;
  }
  for(u32 n = 0; n < 3; n++) rgb[n] = heldLanes(rgb[n], 0, 255);
  if(p.logicOp) for(u32 n = 0; n < 3; n++) rgb[n] = logicLanes(p.logic, rgb[n], oldColor[n]);
  //The alpha written is the stencil: as the stencil test made it, or as it was (widenPixel()'s alpha), which narrowed
  //again is the frame buffer's own alpha bits, which the write keeps instead.
  write(narrow(rgb), p.writeMask | (p.stencilTest ? 0 : stencilBits));
}

//A sprite's rows, four pixels at a time: spriteRows() (raster.cpp), lane by lane. Its depth and color are the same
//at every pixel; across x, its texture coordinate's texel axes (and in 3D, its R(q)) are worked out once a column,
//down y once a row (in 3D t times the column's R(q), at every pixel).
template<u32 Format, GE::FourBlend Blend, bool Stencil, bool Clear, bool Fast>
auto GE::spriteFoursAs(const Job& job, s32 fromY, s32 toY) -> void {
  auto& s = job.sprite;
  auto& look = *job.look;
  auto& p = look.pixel;
  auto& t = look.texture;
  s32 firstY = std::max(job.firstY, fromY), lastY = std::min(job.lastY, toY);
  s32 firstX = job.firstX & ~3, columns = ((job.lastX | 3) - firstX + 1);  //(the fours' columns)
  bool textured = look.textured, divided = s.divided && textured;
  //the columns' texel axes across x, and in 3D their R(q) and whether it's held (as spriteRows() works them out,
  //for the extra columns of the first and last fours too); kept per thread across bands when nothing changed
  if(textured) {
    auto& cache = spriteColumnCache;
    bool reuse = cache.job == &job && cache.look == &look && cache.firstX == firstX && cache.lastX == job.lastX &&
                 cache.linear == job.linear && cache.divided == divided && cache.turned == s.turned &&
                 cache.width == t.width && cache.height == t.height && cache.clampU == t.clampU &&
                 cache.clampV == t.clampV && cache.columnFirst == s.columnFirst &&
                 cache.columnStep == s.columnStep && cache.columnStart == s.columnStart && cache.left == s.left &&
                 cache.right == s.right && cache.leftS == s.leftS && cache.rightS == s.rightS &&
                 cache.leftQ == s.leftQ && cache.rightQ == s.rightQ && cache.sUnit == s.sUnit &&
                 cache.qUnit == s.qUnit;
    if(!reuse) {
      cache.job = &job, cache.look = &look, cache.firstX = firstX, cache.lastX = job.lastX;
      cache.linear = job.linear, cache.divided = divided, cache.turned = s.turned;
      cache.width = t.width, cache.height = t.height, cache.clampU = t.clampU, cache.clampV = t.clampV;
      cache.columnFirst = s.columnFirst, cache.columnStep = s.columnStep, cache.columnStart = s.columnStart;
      cache.left = s.left, cache.right = s.right, cache.leftS = s.leftS, cache.rightS = s.rightS;
      cache.leftQ = s.leftQ, cache.rightQ = s.rightQ, cache.sUnit = s.sUnit, cache.qUnit = s.qUnit;
      for(s32 x = firstX; x < firstX + columns; x++) {
        TexelAxis axis;
        if(divided) {
          s32 q = spriteAt(s.leftQ, s.rightQ, x, s.left, s.right);
          float reciprocal = q > 0 ? geReciprocal(float(q) * s.qUnit) : 0.0f;
          float acrossX = q > 0 ? trunc24(f64(spriteAt(s.leftS, s.rightS, x, s.left, s.right)) * s.sUnit * reciprocal)
                                : HeldCoordinate;
          axis = s.turned ? texelAxis(acrossX, t.height, t.clampV, job.linear)
                          : texelAxis(acrossX, t.width, t.clampU, job.linear);
          cache.reciprocals[x - firstX] = reciprocal, cache.heldColumns[x - firstX] = q <= 0 ? -1 : 0;
        } else {
          float column = spriteAxis(s.columnFirst, s.columnStep, s.columnStart, x);
          axis = s.turned ? texelAxis(column, t.height, t.clampV, job.linear)
                          : texelAxis(column, t.width, t.clampU, job.linear);
        }
        cache.acrossFirst[x - firstX] = axis.first, cache.acrossSecond[x - firstX] = axis.second;
        cache.acrossFraction[x - firstX] = axis.fraction;
      }
    }
  }
  s32x4 baseColor[4], shine[3];
  for(u32 n = 0; n < 4; n++) baseColor[n] = splatLanes(channel(s.color, n));
  for(u32 n = 0; n < 3; n++) shine[n] = splatLanes(channel(s.specular, n));
  u32 downSize = s.turned ? t.width : t.height;
  bool downClamp = s.turned ? t.clampU : t.clampV;
  //Pass 5: constant-color rectangle row fill (clear or opaque full-write, no tests/blend/dither/logic/fog): fill
  //aligned four/eight-pixel runs with wide stores, scalar at the left/right edges, and depth per four-aligned group.
  constexpr u32 colorBits = Format == 0 ? 0xffff : Format == 1 ? 0x7fff : Format == 2 ? 0x0fff : 0x00ff'ffff;
  constexpr u32 stencilBits = (Format == 3 ? 0xffff'ffff : 0xffff) & ~colorBits;
  constexpr u32 bytes = Format == 3 ? 4 : 2;
  bool fillRow = !textured && p.writeMask == 0 &&
                 (p.clear ? (p.clearColor && (p.clearAlpha || stencilBits == 0) && !p.depthRange)
                          : (!p.dither && !p.logicOp && !p.alphaTest && !p.colorTest && !p.stencilTest &&
                             !p.blend && !p.fog && !p.depthRange && !p.depthTest && stencilBits == 0));
  bool fillDepth = p.clear ? p.clearDepth : p.depthWrite;
  if(fillRow && fillDepth) {
    u64 colorLow = p.frameBuffer + (u64(job.firstY) * p.stride + job.firstX) * bytes;
    u64 colorHigh = p.frameBuffer + (u64(job.lastY) * p.stride + job.lastX) * bytes + bytes - 1;
    u64 depthLow = p.depthBuffer + (u64(job.firstY) * p.depthStride + job.firstX) * 2;
    u64 depthHigh = p.depthBuffer + (u64(job.lastY) * p.depthStride + job.lastX) * 2 + 1;
    depthLow &= ~0x3fffull, depthHigh |= 0x3fff;  //(each 16 KiB rearranged: memory.hpp)
    if(depthHigh >= Memory::VRAMSize || (depthLow <= colorHigh && colorLow <= depthHigh)) fillRow = false;
  }
  if(fillRow) {
    s32 fillRgb[4];
    for(u32 n = 0; n < 4; n++) fillRgb[n] = channel(s.color, n);
    if(s.specular) for(u32 n = 0; n < 3; n++) fillRgb[n] = std::min(255, fillRgb[n] + channel(s.specular, n));
    u32 fillPixel;
    if constexpr(Format == 0) {
      fillPixel = u32(fillRgb[0]) >> 3 | u32(fillRgb[1]) >> 2 << 5 | u32(fillRgb[2]) >> 3 << 11;
    } else if constexpr(Format == 1) {
      fillPixel = u32(fillRgb[0]) >> 3 | u32(fillRgb[1]) >> 3 << 5 | u32(fillRgb[2]) >> 3 << 10 |
                  u32(fillRgb[3]) >> 7 << 15;
    } else if constexpr(Format == 2) {
      fillPixel = u32(fillRgb[0]) >> 4 | u32(fillRgb[1]) >> 4 << 4 | u32(fillRgb[2]) >> 4 << 8 |
                  u32(fillRgb[3]) >> 4 << 12;
    } else {
      fillPixel = u32(fillRgb[0]) | u32(fillRgb[1]) << 8 | u32(fillRgb[2]) << 16 | u32(fillRgb[3]) << 24;
    }
    u16 fillZ = u16(s.z);
    u8* vram = memory.vram.data();
    for(s32 y = firstY; y <= lastY; y++) {
      s32 x = job.firstX;
      auto putColor = [&](s32 px) {
        u32 at = (p.frameBuffer + (y * p.stride + px) * bytes) & (Memory::VRAMSize - 1);
        if constexpr(bytes == 4) std::memcpy(vram + at, &fillPixel, 4);
        else { u16 half = u16(fillPixel); std::memcpy(vram + at, &half, 2); }
      };
      auto putDepth = [&](s32 px) {
        s32 group = px & ~3;
        u32 offset = Memory::vramOffset(Memory::depthCopy(Format),
                                        (p.depthBuffer + (y * p.depthStride + group) * 2) & (Memory::VRAMSize - 1));
        offset += u32(px - group) * 2;
        std::memcpy(vram + offset, &fillZ, 2);
      };
      auto putDepth4 = [&](s32 px) {
        u32 offset = Memory::vramOffset(Memory::depthCopy(Format),
                                        (p.depthBuffer + (y * p.depthStride + px) * 2) & (Memory::VRAMSize - 1));
        u16 depths[4] = {fillZ, fillZ, fillZ, fillZ};
        std::memcpy(vram + offset, depths, sizeof(depths));
      };
      for(; x <= job.lastX && (x & 3); x++) {
        putColor(x);
        if(fillDepth) putDepth(x);
      }
      for(; x + 3 <= job.lastX; x += 4) {
        if constexpr(bytes == 2) {
          if(x + 7 <= job.lastX) {
            u32 at = (p.frameBuffer + (y * p.stride + x) * 2) & (Memory::VRAMSize - 1);
            u16 halves[8] = {u16(fillPixel), u16(fillPixel), u16(fillPixel), u16(fillPixel),
                             u16(fillPixel), u16(fillPixel), u16(fillPixel), u16(fillPixel)};
            std::memcpy(vram + at, halves, 16);
            if(fillDepth) { putDepth4(x); putDepth4(x + 4); }
            x += 4;
          } else {
            u32 at = (p.frameBuffer + (y * p.stride + x) * 2) & (Memory::VRAMSize - 1);
            u16 halves[4] = {u16(fillPixel), u16(fillPixel), u16(fillPixel), u16(fillPixel)};
            std::memcpy(vram + at, halves, 8);
            if(fillDepth) putDepth4(x);
          }
        } else {
          u32 at = (p.frameBuffer + (y * p.stride + x) * 4) & (Memory::VRAMSize - 1);
          u32 words[4] = {fillPixel, fillPixel, fillPixel, fillPixel};
          std::memcpy(vram + at, words, 16);
          if(fillDepth) putDepth4(x);
        }
      }
      for(; x <= job.lastX; x++) {
        putColor(x);
        if(fillDepth) putDepth(x);
      }
    }
    return;
  }
  s32x4 fogColor[3] = {}, fixedA[3] = {}, fixedB[3] = {};
  if(p.fog) for(u32 n = 0; n < 3; n++) fogColor[n] = splatLanes(channel(p.fogColor, n));
  if(p.blend) for(u32 n = 0; n < 3; n++) {
    fixedA[n] = splatLanes(channel(p.fixedA, n));
    fixedB[n] = splatLanes(channel(p.fixedB, n));
  }
  for(s32 y = firstY; y <= lastY; y++) {
    s32x4 downAxis[3] = {};
    s32 downT = 0;
    if(textured && divided) {
      downT = spriteAt(s.topT, s.bottomT, y, s.top, s.bottom);
    } else if(textured) {
      float row = spriteAxis(s.rowFirst, s.rowStep, s.rowStart, y);
      TexelAxis axis = texelAxis(row, downSize, downClamp, job.linear);
      downAxis[0] = splatLanes(axis.first), downAxis[1] = splatLanes(axis.second);
      downAxis[2] = splatLanes(axis.fraction);
    }
    s32x4 ditherRow{};
    if(p.dither) {
      const s32* row = &p.ditherMatrix[(y & 3) * 4];
      ditherRow = s32x4{row[0], row[1], row[2], row[3]};
    }
    for(s32 x = firstX; x <= job.lastX; x += 4) {
      Four four;
      s32x4 column = x + Lanes;
      four.live = four.inside = (column >= job.firstX) & (column <= job.lastX);
      four.full = x >= job.firstX && x + 3 <= job.lastX;
      if constexpr(!Fast) {
        four.z = splatLanes(s.z);
        four.depth = s32x4{};
        if(!depthFirst<Format>(p, x, y, four)) continue;
      } else {
        four.z = splatLanes(s.z);
        four.depth = s32x4{};
        four.passed = splatLanes(-1);
        if((p.depthTest || p.depthRange) && !depthFirst<Format>(p, x, y, four)) continue;
      }
      for(u32 n = 0; n < 4; n++) four.color[n] = baseColor[n];
      if(textured) {
        u32 at = x - firstX;
        s32x4 acrossAxis[3];
        std::memcpy(&acrossAxis[0], spriteColumnCache.acrossFirst + at, 16);
        std::memcpy(&acrossAxis[1], spriteColumnCache.acrossSecond + at, 16);
        std::memcpy(&acrossAxis[2], spriteColumnCache.acrossFraction + at, 16);
        if(divided) {  //t times each column's R(q), or held (spriteRows())
          f32x4 reciprocal;
          s32x4 held;
          std::memcpy(&reciprocal, spriteColumnCache.reciprocals + at, 16);
          std::memcpy(&held, spriteColumnCache.heldColumns + at, 16);
          f32x4 downY = pickLanes(held, f32x4{} + HeldCoordinate, productLanes(splatLanes(downT), s.tUnit, reciprocal));
          texelAxisLanes(downY, downSize, downClamp, job.linear, downAxis);
        }
        s32x4 texel[4];
        if(s.turned) {
          if(job.linear) texelsFour<true, true>(look, four.live, downAxis, acrossAxis, texel);
          else texelsFour<false, true>(look, four.live, downAxis, acrossAxis, texel);
        } else {
          if(job.linear) texelsFour<true, true>(look, four.live, acrossAxis, downAxis, texel);
          else texelsFour<false, true>(look, four.live, acrossAxis, downAxis, texel);
        }
        combineFour(look, four.color, texel);
      }
      if(s.specular) {
        for(u32 n = 0; n < 3; n++) four.color[n] = heldLanes(four.color[n] + shine[n], 0, 255);
      }
      if(p.fog) {  //fogAt(): the right half's fog from the middle column on
        four.fog = pickLanes(column * 16 + 8 + 1 >= s.middle, splatLanes(s.rightFog), splatLanes(s.leftFog));
      }
      pixelsFour<Format, Blend, Stencil, Clear, Fast>(p, x, y, four, fogColor, fixedA, fixedB, ditherRow);
    }
  }
}

template<u32 Format, bool Sprite>
alwaysinline auto GE::foursDispatch(const Job& job, s32 fromY, s32 toY) -> void {
  auto& p = job.look->pixel;
  auto run = [&](auto choice) -> void {
    constexpr FourBlend blend = decltype(choice)::blend;
    constexpr bool stencil = decltype(choice)::stencil;
    constexpr bool clear = decltype(choice)::clear;
    constexpr bool fast = decltype(choice)::fast;
    if constexpr(Sprite) return spriteFoursAs<Format, blend, stencil, clear, fast>(job, fromY, toY);
    else return triangleFoursAs<Format, blend, stencil, clear, fast>(job, fromY, toY);
  };
  if(p.clear) return run(FourChoice<FourBlend::None, false, true, true>{});
  if(p.colorTest || p.logicOp) return run(FourChoice<FourBlend::Generic, false, false, false>{});
  if(!p.blend) {
    if(p.stencilTest) return run(FourChoice<FourBlend::None, true, false, true>{});
    return run(FourChoice<FourBlend::None, false, false, true>{});
  }
  if(p.blendOperation == 0) {
    u32 source = p.blendSource, destination = p.blendDestination;
    if(source == 2 && destination == 3) {
      if(p.stencilTest) return run(FourChoice<FourBlend::SrcAlpha, true, false, true>{});
      return run(FourChoice<FourBlend::SrcAlpha, false, false, true>{});
    } else if(source >= 10 && destination >= 10) {
      if(p.stencilTest) return run(FourChoice<FourBlend::FixedFixedAdd, true, false, true>{});
      return run(FourChoice<FourBlend::FixedFixedAdd, false, false, true>{});
    } else if(source == 2 && destination >= 10) {
      if(p.stencilTest) return run(FourChoice<FourBlend::SrcAlphaFixedAdd, true, false, true>{});
      return run(FourChoice<FourBlend::SrcAlphaFixedAdd, false, false, true>{});
    } else if(!p.stencilTest) {
      if(source >= 10 && destination == 1) return run(FourChoice<FourBlend::FixedInvSrcColorAdd, false, false, true>{});
      if(source >= 10 && destination == 2) return run(FourChoice<FourBlend::FixedSrcAlphaAdd, false, false, true>{});
      if(source >= 10 && destination == 3) return run(FourChoice<FourBlend::FixedInvSrcAlphaAdd, false, false, true>{});
      if(source == 0 && destination >= 10) return run(FourChoice<FourBlend::DstColorFixedAdd, false, false, true>{});
      if(source == 0 && destination == 0) return run(FourChoice<FourBlend::DstColorSrcColorAdd, false, false, true>{});
    }
  }
  return run(FourChoice<FourBlend::Generic, false, false, false>{});
}

template<u32 Format>
[[gnu::noinline]] auto GE::spriteFours(const Job& job, s32 fromY, s32 toY) -> void {
  return foursDispatch<Format, true>(job, fromY, toY);
}

//A triangle's rows, four pixels at a time: triangleRows() (raster.cpp), lane by lane. Each row's pixels inside it are
//found as there (in 64 bits); its fours then run from the multiple of four at or before the first.
template<u32 Format, GE::FourBlend Blend, bool Stencil, bool Clear, bool Fast>
auto GE::triangleFoursAs(const Job& job, s32 fromY, s32 toY) -> void {
  auto& r = job.triangle;
  auto& look = *job.look;
  auto& p = look.pixel;
  auto& t = look.texture;
  s64 a[3], b[3], c[3], least[3];
  for(u32 k = 0; k < 3; k++) {
    u32 from = (k + 1) % 3, to = (k + 2) % 3;
    a[k] = r.y[from] - r.y[to], b[k] = r.x[to] - r.x[from], c[k] = r.y[to] * r.x[from] - r.x[to] * r.y[from];
    least[k] = a[k] > 0 || (a[k] == 0 && b[k] > 0) ? 0 : 1;
  }
  bool needsZ = p.depthRange || (p.clear ? p.clearDepth : p.depthTest);
  bool blended = !r.flat, shining = !r.flat && r.shines;
  //Colors, the shine, fog and depth stepped (triangleRows()), lane by lane: each one's 16384ths at a four's pixels,
  //and a four's step, kept in 32 bits that may run round. Every lane inside the triangle keeps its value, which
  //fits (a level or a depth, and how far the steps' rounding takes it: fourFriendly() says why); the lanes
  //outside it may come out anything.
  const Job::Stepped* stepped[9] = {&r.colors[0], &r.colors[1], &r.colors[2], &r.colors[3],
                                    &r.shine[0], &r.shine[1], &r.shine[2], &r.fog, &r.depth};
  u32x4 values[9] = {}, steps[9] = {};
  u32 used[9], uses = 0;
  for(u32 n = 0; n < 9; n++) {
    if(n < 4 ? blended : n < 7 ? shining : n < 8 ? p.fog : needsZ) {
      used[uses++] = n, steps[n] = u32x4{} + u32(stepped[n]->across * 64);
    }
  }
  s32x4 flatColor[4], flatShine[3];
  for(u32 n = 0; n < 4; n++) flatColor[n] = splatLanes(channel(r.flatColor, n));
  for(u32 n = 0; n < 3; n++) flatShine[n] = splatLanes(channel(r.flatSpecular, n));
  //(shadeAs() adds a shine only where it isn't 0; adding 0 changes nothing, so a lane adds whatever it has)
  bool addsShine = shining || r.flatSpecular;
  s32x4 fogColor[3] = {}, fixedA[3] = {}, fixedB[3] = {};
  if(p.fog) for(u32 n = 0; n < 3; n++) fogColor[n] = splatLanes(channel(p.fogColor, n));
  if(p.blend) for(u32 n = 0; n < 3; n++) {
    fixedA[n] = splatLanes(channel(p.fixedA, n));
    fixedB[n] = splatLanes(channel(p.fixedB, n));
  }
  for(s32 y = std::max(job.firstY, fromY); y <= std::min(job.lastY, toY); y++) {
    s64 sampleY = s64(y) * 16 + 8;
    s64 sampleX = s64(job.firstX) * 16 + 8;
    s64 start = job.firstX, stop = job.lastX;
    for(u32 k = 0; k < 3; k++) {  //(as triangleRows())
      s64 have = a[k] * sampleX + b[k] * sampleY + c[k] - least[k], step = a[k] * 16;
      if(step > 0 && have < 0) start = std::max(start, job.firstX + (-have + step - 1) / step);
      if(step < 0) stop = have < 0 ? -1 : std::min(stop, job.firstX + have / -step);
      if(step == 0 && have < 0) stop = -1;
    }
    if(start > stop) continue;
    s32x4 ditherRow{};
    if(p.dither) {
      const s32* row = &p.ditherMatrix[(y & 3) * 4];
      ditherRow = s32x4{row[0], row[1], row[2], row[3]};
    }
    s32 first = s32(start) & ~3;
    for(u32 k = 0; k < uses; k++) {
      auto& c = *stepped[used[k]];
      s128 at = c.start + s128(s64(first) * 16 + 8 - r.startX) * c.across + s128(sampleY - r.startY) * c.down;
      values[used[k]] = u32(at) + u32(c.across * 16) * u32x4(Lanes);
    }
    //s, t and q (part 60) as the colors: 32-bit lanes that may run round, as every lane inside the triangle keeps its
    //value (each within 2^30 of 0 there), from the row's first four, and a four's step
    u32x4 texLanes[3] = {};
    u32 texSteps[3] = {};
    if(look.textured && r.perspective) {
      const Job::Stepped* tex[3] = {&r.texS, &r.texT, &r.texQ};
      for(u32 k = 0; k < 3; k++) {
        auto& c = *tex[k];
        s128 at = c.start + s128(s64(first) * 16 + 8 - r.startX) * c.across + s128(sampleY - r.startY) * c.down;
        texLanes[k] = u32(at) + u32(c.across * 16) * u32x4(Lanes);
        texSteps[k] = u32(c.across * 64);
      }
    }
    //A run of fours drawn in three passes: the depth test of each, which drops many (about half of them in the 3D
    //scenes measured); then the texel axes of those left, each four's apart from the others', so that the long chain
    //from s, t and q to the texels' addresses (the reciprocal's table, the products, the floor) runs for several fours
    //at once rather than holding up each four's drawing; then those fours' texels and pixels. Each four's numbers are
    //worked out by the same operations as one at a time (the values at the four k fours along taking k steps at once,
    //which run round alike), and reading the run's depths before writing any reads what drawing the fours one after
    //another would: no two pixels of a row share a byte (fourFriendly()), and the job draws each once.
    constexpr u32 Run = 32;
    struct Kept { s32 x; s32x4 live, z, depth, passed; } kept[Run];
    s32x4 uAxes[Run][3], vAxes[Run][3];
    auto levelsAt = [&](u32 n, u32 k) {
      return heldLanes(s32x4(values[n] + k * steps[n]) >> 14, 0, n < 8 ? 255 : 65535);
    };
    for(s32 from = first; from <= stop; from += 4 * Run) {
      u32 count = 0;
      for(s32 x = from; x <= std::min<s32>(stop, from + 4 * (Run - 1)); x += 4) {
        Four four;
        s32x4 column = x + Lanes;
        four.live = four.inside = (column >= s32(start)) & (column <= s32(stop));
        four.full = x >= start && x + 3 <= stop;
        four.z = needsZ ? levelsAt(8, (x - first) >> 2) : s32x4{};
        four.depth = s32x4{};
        if(depthFirst<Format>(p, x, y, four)) kept[count++] = {x, four.live, four.z, four.depth, four.passed};
      }
      //each four's texel axes (u's and v's: first, second, fraction): in 3D, each lane the floored units times R(q),
      //as triangleRows() works them out; in 2D, from the four's column itself
      if(look.textured) for(u32 n = 0; n < count; n++) {
        s32 x = kept[n].x;
        u32 k = (x - first) >> 2;
        f32x4 u, v;
        if(r.perspective) {
          s32x4 sAt = s32x4(texLanes[0] + k * texSteps[0]) >> 14, tAt = s32x4(texLanes[1] + k * texSteps[1]) >> 14;
          s32x4 qAt = s32x4(texLanes[2] + k * texSteps[2]) >> 14;
          f32x4 reciprocal = reciprocalLanes(__builtin_convertvector(qAt, f32x4) * r.qUnit);
          s32x4 held = qAt <= 0;  //(HeldCoordinate)
          u = pickLanes(held, f32x4{} + HeldCoordinate, productLanes(sAt, r.sUnit, reciprocal));
          v = pickLanes(held, f32x4{} + HeldCoordinate, productLanes(tAt, r.tUnit, reciprocal));
        } else {  //(in doubles, two lanes at a time; each lane's difference is a whole number, exact as a double)
          f64 across = f64(s64(x) * 16 + 8 - r.startX);
          f64x2 near = f64x2{across, across + 16}, far = f64x2{across + 32, across + 48};
          f64x2 down = f64x2{} + f64(sampleY - r.startY);
          f64x2 nearU = r.uStart + near / 16 * r.uAcross + down / 16 * r.uDown;
          f64x2 farU = r.uStart + far / 16 * r.uAcross + down / 16 * r.uDown;
          f64x2 nearV = r.vStart + near / 16 * r.vAcross + down / 16 * r.vDown;
          f64x2 farV = r.vStart + far / 16 * r.vAcross + down / 16 * r.vDown;
          u = f32x4{float(nearU[0]), float(nearU[1]), float(farU[0]), float(farU[1])};
          v = f32x4{float(nearV[0]), float(nearV[1]), float(farV[0]), float(farV[1])};
        }
        texelAxisLanes(u, t.width, t.clampU, job.linear, uAxes[n]);
        texelAxisLanes(v, t.height, t.clampV, job.linear, vAxes[n]);
      }
      for(u32 n = 0; n < count; n++) {
        s32 x = kept[n].x;
        u32 k = (x - first) >> 2;
        Four four;
        s32x4 column = x + Lanes;
        four.inside = (column >= s32(start)) & (column <= s32(stop));
        four.full = x >= start && x + 3 <= stop;
        four.live = kept[n].live, four.z = kept[n].z, four.depth = kept[n].depth, four.passed = kept[n].passed;
        if(blended) for(u32 c = 0; c < 4; c++) four.color[c] = levelsAt(c, k);
        else for(u32 c = 0; c < 4; c++) four.color[c] = flatColor[c];
        if(look.textured) {
          s32x4 texel[4];
          if(job.linear) texelsFour<true, false>(look, four.live, uAxes[n], vAxes[n], texel);
          else texelsFour<false, false>(look, four.live, uAxes[n], vAxes[n], texel);
          combineFour(look, four.color, texel);
        }
        if(addsShine) {
          for(u32 c = 0; c < 3; c++) {
            four.color[c] = heldLanes(four.color[c] + (shining ? levelsAt(4 + c, k) : flatShine[c]), 0, 255);
          }
        }
        if(p.fog) four.fog = levelsAt(7, k);
        pixelsFour<Format, Blend, Stencil, Clear, Fast>(p, x, y, four, fogColor, fixedA, fixedB, ditherRow);
      }
    }
  }
}

template<u32 Format>
[[gnu::noinline]] auto GE::triangleFours(const Job& job, s32 fromY, s32 toY) -> void {
  return foursDispatch<Format, false>(job, fromY, toY);
}
