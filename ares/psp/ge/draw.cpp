//Drawing: PRIM's vertices become primitives, and the pixels each covers go through the pixel pipeline (pixel.cpp),
//textured (texture.cpp) if TEXTURE_MAPPING_ENABLE says so. In through mode (2D) positions are already pixels (with
//four fraction bits: the GE works in sixteenths of a pixel) and texture coordinates are texels; in 3D, transform.cpp
//first puts the vertices on the screen, and cuts triangles at the near plane.
//
//  - Sprites: a rectangle between each pair of vertices, in the second's color and depth. It covers the pixels whose
//    middles are inside, the left and top edges included and the right and bottom ones not, its left edge reaching a
//    sixteenth further left. Texture coordinates run from one vertex's to the other's, across with x and down with
//    y; but if the corners are bottom-left and top-right (in either order), the texture is turned a quarter: its
//    coordinates run down with x and across with y. In 3D the texture coordinates follow the perspective, and the
//    fog is split at the middle column (see rectangle()).
//  - Triangles (each three vertices, or a strip, or a fan): the pixels whose middles are inside, those on an edge
//    counting only on left and top edges, so triangles sharing an edge don't both draw it. Texture coordinates are
//    blended across from the corners at each pixel's middle (in 2D, stepped from a corner: shortStep()); color, fog
//    and depth are stepped from a corner, as a PSP steps them (stepped()), or with flat shading (SHADE_MODE 0) the
//    color is the last vertex's. In 3D each corner's texture coordinate is divided by w with the GE's reciprocal
//    first (geReciprocal()), then s, t and q are stepped as the colors are; a pixel divides s and t by q the
//    same way. Colors, fog and depth aren't divided by w. Fog is turned into 0-255 at each corner first (measured:
//    ramp-fog).
//  - Culling (CULL_FACE_ENABLE, not in clear mode): with CULL 1 only triangles whose corners run clockwise on the
//    screen are drawn, with 0 only those running counterclockwise (pspsdk's sceGuFrontFace(GU_CW) sets 1). Every
//    other triangle of a strip runs the other way round, so for those it's the other way.
//  - Points: the pixel each vertex is in.
//  - Lines (each two vertices, or a strip): a pixel wide, by the "diamond exit" rule (see line()), colors, depth, fog
//    and texture coordinates blended along them, straight (unmeasured: not stepped as triangles' are). In 3D they're
//    cut at the near plane too. Anti-aliased, a pixel's alpha is its coverage, its texel the one at its own place
//    (raster.cpp's linePixels()).
//A vertex without a color takes the material's ambient color (AMBIENT_COLOR, AMBIENT_ALPHA).
//(Coverage, the sample points and how texture coordinates are stepped were measured on a PSP (docs/psp-core.md,
//tools/psp-measure), where PPSSPP's software renderer, which the rest follows, has triangles sampled 7/16 in. Lines
//follow what pspautotests recorded of them on a PSP, the rest of their rule unmeasured (line()). Not yet: PRIM's
//kind 7, which goes on with the last primitive's vertices.)
//
//How it's done: each primitive is first set up (here), and then drawn (raster.cpp). Setting up works out once
//everything about the primitive that doesn't change from pixel to pixel (which rows and columns it may cover, its
//edges, what its colors, depth and texture coordinates are blended from, its filter) into a Job; drawing then works
//out each pixel from that with exactly the arithmetic a pixel always had, so a job's rows can be drawn in any order,
//a few at a time, by any thread, and come out the same. The settings a primitive is drawn with (the pixel pipeline's,
//the texture's) are its Look, shared by all the jobs it makes.

//A screen position in pixels as the GE holds it, in sixteenths. Wild values (from garbage vertices) are held to the
//GE's range.
static auto fixed(float position) -> s32 {
  if(!(position >= -4096 && position <= 4096)) position = position > 0 ? 4096 : -4096;
  return s32(position * 16);
}
//fixed() of each lane.
static alwaysinline auto fixedFour(GE::f32x4 position) -> GE::s32x4 {
  GE::f32x4 held = pickFloats(position > 0, GE::f32x4{} + 4096, GE::f32x4{} - 4096);
  GE::f32x4 kept = pickFloats((position >= -4096) & (position <= 4096), position, held);
  return __builtin_convertvector(kept * 16, GE::s32x4);
}

static auto floorDivide(s32 value, s32 by) -> s32 { return value >= 0 ? value / by : -((-value + by - 1) / by); }
static auto floorDivide64(s64 value, s64 by) -> s64 { return value >= 0 ? value / by : -((-value + by - 1) / by); }

//A 2D sprite's texture coordinate across x (or down y) at the middle of pixel column (or row) at: from the one at
//sixteenth start, by its step a pixel (spriteJob()). As drawing takes each (raster.cpp, four.cpp).
static alwaysinline auto spriteAxis(f64 first, f64 step, s32 start, s32 at) -> float {
  return first + f64(at * 16 + 8 - start) / 16 * step;
}

//The texture's rows and columns a 2D sprite's job takes texels from, every one drawing it may (spriteRows(),
//spriteFours(): their coordinates' texels, and the second of each where it filters, whatever its weight), first to
//last: false where some may repeat round, or aren't numbers, or for a 3D sprite (whose texels follow the perspective
//at each pixel). A coordinate runs one way along the job (spriteAxis(): from a number by a step, both numbers, and
//rounding keeps the order), so its texels' first and last are those at the job's ends. weighed: only the texels whose
//weight isn't 0 (a filter's second texel, a fraction 0 from the first, is multiplied by 0), which are all a hardware
//renderer's sprites take anything from.
static auto spriteReach(const GE::Job& job, const GE::Sampler& t, s32 (&rows)[2], s32 (&columns)[2],
                        bool weighed = false) -> bool {
  auto& s = job.sprite;
  if(s.divided) return false;
  auto ends = [&](f64 first, f64 step, s32 start, s32 from, s32 to, u32 size, bool clamp, s32 (&reach)[2]) {
    if(!std::isfinite(first) || !std::isfinite(step)) return false;
    s32 low = std::numeric_limits<s32>::max(), high = std::numeric_limits<s32>::min();
    s32 last = std::min<s32>(size, 512) - 1;
    for(s32 at : {from, to}) {
      float coordinate = spriteAxis(first, step, start, at);
      if(std::isnan(coordinate)) return false;
      auto spot = GE::texelSpot(coordinate, job.linear);
      low = std::min(low, spot.first), high = std::max(high, spot.first + (job.linear && (!weighed || spot.fraction)));
    }
    if(clamp) low = std::clamp(low, 0, last), high = std::clamp(high, 0, last);
    else if(low < 0 || high > last) return false;
    reach[0] = low, reach[1] = high;
    return true;
  };
  s32 across[2], down[2];
  if(!ends(s.columnFirst, s.columnStep, s.columnStart, job.firstX, job.lastX, s.turned ? t.height : t.width,
           s.turned ? t.clampV : t.clampU, across)) return false;
  if(!ends(s.rowFirst, s.rowStep, s.rowStart, job.firstY, job.lastY, s.turned ? t.width : t.height,
           s.turned ? t.clampU : t.clampV, down)) return false;
  for(u32 n : range(2)) rows[n] = s.turned ? across[n] : down[n], columns[n] = s.turned ? down[n] : across[n];
  return true;
}

//The texels a hardware renderer may take for a PRIM (GE::TexelBox), where its vertices tell: 3D triangles mapped by
//UV (TEXTURE_MAP_MODE 0), from each vertex's s and t, its u and v by the scale and offset in texels as
//transformRest() and the GPU's transform.vert make them, q being 1. Every pixel the GPU draws of a triangle, at any
//resolution, has its middle inside it and takes its coordinates mixed from the corners' by weights of 0 to 1
//(draw.frag), as are a clipped corner's; its texels are where texelAxis() puts those: the coordinate's, or a filter's
//two round it, half a texel either way. A rasterizer works out a pixel's weights from the same snapped corners it
//finds the pixel inside by, so they're below 0 or above 1 by its rounding alone: two texels more on each side, and a
//256th of the reach's length, leave room for that. Inside a texture at most 512 by 512: held at its edges, or not
//past them where it repeats. Not known otherwise: a reach repeating round, coordinates far off or not numbers, a
//larger texture, the texture matrix's or the environment's mapping; nor for 2D, sprites, lines or points, whose
//pixels may reach a little past their corners' coordinates (a sprite's left edge a sixteenth of a pixel further, and
//above 1x a pixel's middle between two of the GE's).
static auto texelBox(const GE::Sampler& texture, u32 kind, bool through, const std::vector<GE::Vertex>& vertices,
                     const GE::Transform& t) -> GE::TexelBox {
  GE::TexelBox box{};
  bool triangles = kind == GE::Triangles || kind == GE::TriangleStrip || kind == GE::TriangleFan;
  if(through || !triangles || t.mapMode != 0 || vertices.empty() || texture.width > 512 || texture.height > 512) {
    return box;
  }
  f64 low[2] = {1e9, 1e9}, high[2] = {-1e9, -1e9};
  for(auto& v : vertices) {
    f64 s = (v.u * t.textureScale[0] + t.textureOffset[0]) * texture.width;
    f64 r = (v.v * t.textureScale[1] + t.textureOffset[1]) * texture.height;
    if(std::isnan(s) || std::isnan(r)) return box;  //(the GPU takes texel 0 for one: draw.frag)
    low[0] = std::min(low[0], s), high[0] = std::max(high[0], s);
    low[1] = std::min(low[1], r), high[1] = std::max(high[1], r);
  }
  auto axis = [](f64 low, f64 high, u32 size, bool held, u32& first, u32& last) {
    if(!(low >= -65536 && high <= 65536 && low <= high)) return false;
    f64 margin = 2 + (high - low) / 256;
    s32 from = s32(std::floor(low - margin)), to = s32(std::floor(high + margin)), end = s32(size) - 1;
    if(held) from = std::clamp(from, 0, end), to = std::clamp(to, 0, end);
    else if(from < 0 || to > end) return false;
    first = from, last = to;
    return true;
  };
  box.known = axis(low[0], high[0], texture.width, texture.clampU, box.left, box.right) &&
              axis(low[1], high[1], texture.height, texture.clampV, box.top, box.bottom);
  return box;
}

//Whether every pixel drawn with these settings is left as it was, whatever its color, depth and fog: blending keeps
//the frame buffer's color (the source times a fixed 0, plus the destination times a fixed 255, which comes back
//exactly: (2d + 1) * 511 >> 10 is d for every d up to 255), with no dithering or logic operation after it, the
//stencil kept (no stencil test) and no depth written; not clear mode. The pixel written back is then the very bits it
//was: each format's channels, widened and narrowed again, are as they were (pixel.cpp), and the tests only drop
//pixels.
static auto keepsPixels(const GE::PixelState& p) -> bool {
  return !p.clear && p.blend && p.blendOperation == 0 && p.blendSource >= 10 && p.blendDestination >= 10 &&
         p.fixedA == 0 && p.fixedB == 0xff'ffff && !p.dither && !p.logicOp && !p.stencilTest && !p.depthWrite;
}

//A triangle's pixels inside the scissor rectangle and drawing region, its corners in sixteenths, for the GE's time
//(owePrimitive()): its area there. (It draws the pixels whose middles are inside it: as many, but for those along its
//edges.) One reaching past the rectangle is cut to it (pixelsCut()).
static auto pixelsCut(const s64 (&x)[3], const s64 (&y)[3], f64 left, f64 right, f64 top, f64 bottom) -> u64;
struct Sixteenths { f64 left, right, top, bottom; };  //(the rectangle's edges, in sixteenths)
static auto sixteenthsOf(const GE::PixelState& p) -> Sixteenths {
  return {p.left * 16.0, (p.right + 1) * 16.0, p.top * 16.0, (p.bottom + 1) * 16.0};
}
static alwaysinline auto pixelsInside(const s64 (&x)[3], const s64 (&y)[3], const Sixteenths& r) -> u64 {
  auto [left, right, top, bottom] = r;
  if(left >= right || top >= bottom) return 0;
  s64 twice = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
  if(std::min({x[0], x[1], x[2]}) >= left && std::max({x[0], x[1], x[2]}) <= right &&
     std::min({y[0], y[1], y[2]}) >= top && std::max({y[0], y[1], y[2]}) <= bottom) return u64(std::abs(twice)) / 512;
  return pixelsCut(x, y, left, right, top, bottom);
}
static alwaysinline auto pixelsInside(const s64 (&x)[3], const s64 (&y)[3], const GE::PixelState& p) -> u64 {
  return pixelsInside(x, y, sixteenthsOf(p));
}

//pixelsInside()'s triangle reaching past the rectangle (in sixteenths): cut at each side of it in turn (each cut adds
//a corner at most: seven), then what's left's area.
static auto pixelsCut(const s64 (&x)[3], const s64 (&y)[3], f64 left, f64 right, f64 top, f64 bottom) -> u64 {
  f64 px[8], py[8], qx[8], qy[8];
  u32 count = 3;
  for(u32 k = 0; k < 3; k++) px[k] = f64(x[k]), py[k] = f64(y[k]);
  auto cut = [&](bool across, f64 limit, bool above) {
    bool inside = true;  //(every corner inside this side: cut, the polygon would be as it is)
    for(u32 k = 0; k < count && inside; k++) inside = above ? (across ? px[k] : py[k]) >= limit
                                                            : (across ? px[k] : py[k]) <= limit;
    if(inside) return;
    u32 kept = 0;
    for(u32 k = 0; k < count; k++) {
      u32 before = (k + count - 1) % count;
      f64 from = across ? px[before] : py[before], to = across ? px[k] : py[k];
      bool fromIn = above ? from >= limit : from <= limit, toIn = above ? to >= limit : to <= limit;
      if(fromIn != toIn) {
        f64 t = (limit - from) / (to - from);
        qx[kept] = px[before] + (px[k] - px[before]) * t, qy[kept] = py[before] + (py[k] - py[before]) * t, kept++;
      }
      if(toIn) qx[kept] = px[k], qy[kept] = py[k], kept++;
    }
    count = kept;
    for(u32 k = 0; k < count; k++) px[k] = qx[k], py[k] = qy[k];
  };
  cut(true, left, true), cut(true, right, false), cut(false, top, true), cut(false, bottom, false);
  f64 area = 0;
  for(u32 k = 0; k < count; k++) area += px[k] * py[(k + 1) % count] - px[(k + 1) % count] * py[k];
  return u64(std::abs(area) / 512);
}

//The rows (or columns) of pixels a triangle with its corners at these sixteenths down (or across) may cover inside
//first-last: as many as its box's middles have there.
static auto pixelsAcross(const s64 (&at)[3], s32 first, s32 last) -> s64 {
  s64 from = std::max<s64>(floorDivide64(std::min({at[0], at[1], at[2]}) - 8 + 15, 16), first);
  s64 to = std::min<s64>(floorDivide64(std::max({at[0], at[1], at[2]}) - 8, 16), last);
  return std::max<s64>(0, to - from + 1);
}

//A triangle placed already (placedTriangle()), its texels where 3D's texture mapping doesn't take them from elsewhere
//(mapped), as meshTriangles() counts them.
static auto owePlacedTriangle(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& a,
                              const GE::Vertex& b, const GE::Vertex& c, bool mapped, s64 area, const s64 (&x)[3],
                              const s64 (&y)[3]) -> void {
  f64 texels = 1;
  GE::TexelsRead box;
  if(look.textured && mapped) {
    f64 texelArea = (f64(b.u) - a.u) * (f64(c.v) - a.v) - (f64(b.v) - a.v) * (f64(c.u) - a.u);
    texels = std::abs(texelArea) / (std::abs(area) / 256.0);
    box = {std::min({a.u, b.u, c.u}), std::min({a.v, b.v, c.v}), std::max({a.u, b.u, c.u}), std::max({a.v, b.v, c.v})};
  }
  auto& r = look.pixel;
  ge.owePrimitive(pt, pixelsInside(x, y, r), pixelsAcross(y, r.top, r.bottom), pixelsAcross(x, r.left, r.right),
                  texels, box, 4);
}
//A sprite (rectangle()): its texels a pixel its texture's area over its own.
static auto oweSprite(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& from,
                      const GE::Vertex& to, const GE::Job& job, bool covers) -> void {
  s64 columns = covers ? job.lastX - job.firstX + 1 : 0, rows = covers ? job.lastY - job.firstY + 1 : 0;
  f64 texels = 1;
  GE::TexelsRead box;
  if(look.textured) {
    box = {std::min(f64(from.u), f64(to.u)), std::min(f64(from.v), f64(to.v)), std::max(f64(from.u), f64(to.u)),
           std::max(f64(from.v), f64(to.v))};
    f64 area = f64(job.sprite.right - job.sprite.left) * f64(job.sprite.bottom - job.sprite.top) / 256;
    texels = (box.u1 - box.u0) * (box.v1 - box.v0) / area;
  }
  ge.owePrimitive(pt, u64(columns * rows), rows, columns, texels, box, 3);
}

auto GE::primTiming(const Look& look, bool sprite) const -> PrimTiming {
  PrimTiming pt;
  auto& p = look.pixel;
  pt.pixelRateWide = p.format == 3 ? Cost::Pixel32 : Cost::Pixel16;
  pt.depthPixel = (p.format == 3 && (p.clear ? p.clearDepth : p.depthTest)) ? Cost::DepthPixel : 0.0;
  pt.textured = look.textured;
  pt.wide16 = p.format != 3;
  pt.sprite = sprite;
  if(look.textured) {
    auto& t = look.texture;
    pt.bits = t.format < 8 ? TexelBits[t.format] : t.format == 8 ? 4 : 8;
    u32 physical = t.address & 0x1fff'ffff;
    pt.vram = physical >= Memory::VRAMBase && physical < Memory::VRAMBase + Memory::VRAMWindow;
    pt.levels = commands[TextureMode] >> 16 & 7;
    pt.bias = f64(s8(commands[TextureLevel] >> 16)) / 16;
    pt.levelMode = commands[TextureLevel] & 3;
    pt.baseWidth = std::min<u32>(t.width, 512);
    pt.baseHeight = std::min<u32>(t.height, 512);
    pt.swizzled = t.swizzled;
    pt.compressed = t.format >= 8;
    pt.indices = pt.bits <= 8;
    pt.threshold = pt.indices ? Cost::WideIndices : Cost::WideTexels;
    const f64* rate = t.format == 7 ? Cost::Clut32FetchByte : Cost::FetchByte;
    pt.fetchRate = rate[(pt.vram ? 2 : 0) + !pt.swizzled];
    pt.from0 = pt.vram ? 3 : pt.swizzled ? 0 : pt.baseWidth * pt.baseHeight * pt.bits / 8 > Cost::SmallBytes ? 2 : 1;
    pt.narrowRate0 = sprite ? Cost::TexelByte[pt.indices][pt.from0][0] : Cost::TriangleTexelByte[pt.indices][pt.from0];
    pt.wideRate0 = Cost::TexelByte[pt.indices][pt.from0][1];
  }
  return pt;
}

auto GE::owePrimitive(const Look& look, u64 pixels, s64 rows, s64 columns, f64 texels, const TexelsRead& box,
                      f64 entries, bool sprite) -> void {
  owePrimitive(primTiming(look, sprite), pixels, rows, columns, texels, box, entries);
}

//A primitive met with the PSP's timing: what Sony's peaks count of it, and its time in the GE's back end (Cost), handed
//on through the queue between the two ends (pipeItem()) with the front end's work since the last item and its share of
//its PRIM's vertices' work: setting it up; its rows, each the longer of the least a row takes and its pixels' (columns:
//its box's width there, which decides how fast they go); the depth test's; and its texels' (texelClocks()).
auto GE::owePrimitive(const PrimTiming& pt, u64 pixels, s64 rows, s64 columns, f64 texels, const TexelsRead& box,
                      f64 entries) -> void {
  owedPixels += pixels, owedPrimitives++;  //(what Sony's peaks count, for the GE profile)
  f64 back = Cost::Primitive;
  if(pixels && rows > 0) {
    f64 rate = columns <= Cost::NarrowColumns ? Cost::NarrowPixel : pt.pixelRateWide;
    back += f64(rows) * std::max(Cost::Row, f64(pixels) / f64(rows) * rate);
    if(pt.depthPixel > 0) back += f64(pixels) * pt.depthPixel;
    if(pt.textured) {
      f64 texelTime = texelClocks(pt, pixels, texels, box);
      back += texelTime;
      if constexpr(Cost::Contended) {  //(all of the back end's clocks counted below)
        if(!pt.vram) ramClocks[2] += texelTime;
      }
    }
  }
  f64 share = 0;
  if(pipe.left) {
    share = pipe.vertices / pipe.left;
    pipe.pending += share, pipe.vertices -= share, pipe.left--;
  }
  if(pt.textured && share > 0 && !pt.vram) back += share * Cost::RamShare;
  otherWork(back);
  pipeItem(back, entries);
}

auto GE::texelClocks(const Look& look, u64 pixels, f64 texels, const TexelsRead& box, bool sprite) -> f64 {
  return texelClocks(primTiming(look, sprite), pixels, texels, box);
}

//A primitive's texels' time (Cost::FetchByte, TexelByte), at the mipmap level TEX_LEVEL chooses. The texels it may read
//(box, in whole fetches) are fetched into the cache where it doesn't hold them yet, while they fit (texelCache); a
//primitive reading more brings in its bytes as the pixels take them: the texels a pixel covers (texels: the texture's
//area over the pixels'), but for a texture repeating across the primitive, whose repeats on a row come from the cache;
//at a rate by where they come from, the texel's size and whether its rows read wide.
auto GE::texelClocks(const PrimTiming& pt, u64 pixels, f64 texels, const TexelsRead& box) -> f64 {
  u32 bits = pt.bits;
  f64 perPixel = std::isfinite(texels) ? std::clamp(texels, 0.0, Cost::TexelsMost) : 1.0;
  u32 level = 0;
  if(pt.levels && std::isfinite(texels) && texels > 0) {
    f64 chosen = pt.levelMode == 1 ? pt.bias : 0.5 * std::log2(texels) + pt.bias;
    level = u32(std::clamp(std::floor(chosen + 0.5), 0.0, f64(pt.levels)));
    perPixel = std::clamp(texels / f64(1u << 2 * level), 0.0, Cost::TexelsMost);
  }
  f64 width = std::max(1u, pt.baseWidth >> level);
  f64 height = std::max(1u, pt.baseHeight >> level);
  f64 scale = 1.0 / f64(1u << level);
  bool known = box.u1 >= box.u0 && box.v1 >= box.v0;
  f64 span = known ? (box.u1 - box.u0) * scale : 0;  //the level's texels a row spans
  f64 reuse = span > width ? width / span : 1;  //(repeating across: each texel read once a row)
  //the box at the level in whole fetches (all of the texture where it isn't known, or spans or wraps past an edge)
  auto fetches = [&](f64 from, f64 to, f64 size, f64 unit, f64& first, f64& last) {
    from *= scale, to *= scale;
    f64 start = from - std::floor(from / size) * size, end = start + std::max(to - from, 1.0);
    if(!known || end > size) first = 0, last = size;
    else first = std::floor(start / unit) * unit, last = std::min(size, std::ceil(end / unit) * unit);
  };
  f64 u0, u1, v0, v1;
  fetches(box.u0, box.u1, width, std::min(128.0 / bits, width), u0, u1);
  fetches(box.v0, box.v1, height, pt.swizzled ? std::min(8.0, height) : 1.0, v0, v1);
  f64 region = (u1 - u0) * (v1 - v0) * bits / 8;
  if(region <= Cost::CacheBytes) {
    auto& c = texelCache;
    bool held = c.u1 > c.u0 && c.v1 > c.v0;
    f64 inside = 0;
    if(held) {
      f64 across = std::max(0.0, std::min(u1, f64(c.u1)) - std::max(u0, f64(c.u0)));
      f64 down = std::max(0.0, std::min(v1, f64(c.v1)) - std::max(v0, f64(c.v0)));
      inside = across * down * bits / 8;
    }
    f64 fresh = region - inside, clocks = 0;
    if(fresh > 0) {
      clocks = (c.fetched ? 0 : Cost::FetchFixed) + fresh * pt.fetchRate;
      c.fetched = true;
    }
    if(held) {
      f64 nu0 = std::min(u0, f64(c.u0)), nu1 = std::max(u1, f64(c.u1));
      f64 nv0 = std::min(v0, f64(c.v0)), nv1 = std::max(v1, f64(c.v1));
      if((nu1 - nu0) * (nv1 - nv0) * bits / 8 <= Cost::CacheBytes) u0 = nu0, u1 = nu1, v0 = nv0, v1 = nv1;
    }
    c.u0 = u16(u0), c.u1 = u16(u1), c.v0 = u16(v0), c.v1 = u16(v1);
    return clocks;
  }
  texelCache = {0, 0, 0, 0, true};  //(holding the last of what it streamed)
  f64 root = std::sqrt(perPixel);
  f64 shrunk = perPixel <= Cost::ShrunkMost ? perPixel : root * std::sqrt(Cost::ShrunkMost);
  f64 narrow = f64(pixels) * shrunk * reuse * bits / 8, wide = f64(pixels) * root * reuse * bits / 8;
  if(pt.compressed) return wide * Cost::CompressedByte;
  f64 distinct = std::min(span, width);
  f64 rowsWide = 0;
  if(distinct > pt.threshold) {
    f64 narrowRows = (pt.threshold / distinct) * (pt.threshold / distinct);
    if(pt.wide16) narrowRows *= 1 - Cost::TriangleWide16;
    rowsWide = pt.sprite ? 1 : 1 - narrowRows;
  }
  f64 narrowRate = pt.narrowRate0, wideRate = pt.wideRate0;
  if(level > 0) {
    u32 from = pt.vram ? 3 : pt.swizzled ? 0 : width * height * bits / 8 > Cost::SmallBytes ? 2 : 1;
    narrowRate = pt.sprite ? Cost::TexelByte[pt.indices][from][0] : Cost::TriangleTexelByte[pt.indices][from];
    wideRate = Cost::TexelByte[pt.indices][from][1];
  }
  return (1 - rowsWide) * narrow * narrowRate + rowsWide * wide * wideRate;
}

//With the PSP's timing, a PRIM met: what the last left of its vertices' work (primitives culled or cut away) goes to
//the front end, then the PRIM's own, read where its vertices are (from RAM, or VRAM's other work, as theirs:
//oweVertices()); its vertices' work (readVertices(), drawVertices()) is shared out among the primitives it may draw,
//as they come (owePrimitive()).
auto GE::pipePrimitive(u32 kind, u32 count) -> void {
  pipe.pending += pipe.vertices + Cost::Prim;
  pipe.vertices = 0;
  if(readsRam(vertexAddress)) ramRead(0, Cost::Prim);
  else otherWork(Cost::Prim);
  pipe.left = kind == Points ? count : kind == Lines || kind == Sprites ? count / 2 : kind == LineStrip
            ? (count ? count - 1 : 0) : kind == Triangles ? count / 3 : count > 2 ? count - 2 : 0;
}

//The front end waiting for the back end to be done with all it has been handed (before a palette's load, which what
//it has is drawn with).
auto GE::pipeDrain() -> void {
  pipe.front = std::max(pipe.front + pipe.pending, pipe.back);
  pipe.pending = 0, pipe.first = pipe.count = 0, pipe.entries = 0;
}

//An item handed on by the front end, with its work since the last (pipe.pending), to the back end, which takes back
//clocks over it: the front end waits for room in the queue (Cost::Queue), the oldest items done; the back end takes
//it once it has it and is done with the one before.
auto GE::pipeItem(f64 back, f64 entries) -> void {
  auto& q = pipe;
  constexpr u32 Room = Pipe::Room;
  if(wordsRun && *wordsRun != q.words) {  //(the words read since the last item: from RAM, and from VRAM, ramWordsAt())
    u64 ram = ramWordsAt(*wordsRun);
    ramRead(1, f64(ram - q.ramWords) * Cost::Command);
    otherWork(f64(*wordsRun - q.words - (ram - q.ramWords)) * Cost::Command);
    q.pending += f64(*wordsRun - q.words) * Cost::Command, q.words = *wordsRun, q.ramWords = ram;
  }
  f64 front = q.front + q.pending;
  q.pending = 0;
  while(q.count && (q.entries + entries > Cost::Queue || q.count == Room)) {
    auto& oldest = q.items[q.first];
    front = std::max(front, oldest.done);
    q.entries -= oldest.entries;
    q.first = (q.first + 1) % Room, q.count--;
  }
  q.front = front;
  q.back = std::max(q.back, front) + back;
  q.items[(q.first + q.count) % Room] = {entries, q.back};
  q.count++, q.entries += entries;
}

//A block transfer's time (Cost, part 76): its rows, and its bytes by where they come from and go (RAM or VRAM).
auto GE::oweTransfer(u32 width, u32 height, u32 bytes, u32 source, u32 destination) -> void {
  if(!pspTiming) return;
  auto inVRAM = [](u32 address) {
    u32 physical = address & 0x1fff'ffff;
    return physical >= Memory::VRAMBase && physical < Memory::VRAMBase + Memory::VRAMWindow;
  };
  f64 perByte = Cost::TransferByte[inVRAM(source)][inVRAM(destination)];
  f64 clocks = height * Cost::TransferRow + f64(width) * height * bytes * perByte;
  if(inVRAM(source) && inVRAM(destination)) otherWork(clocks);
  else ramRead(3, clocks);
  pipeItem(clocks, 1);
}

//The settings a primitive is drawn with: these pipeline and texture settings, with the commands' texture function.
auto GE::lookFor(const PixelState& pixel, const Sampler* texture) const -> Look {
  Look look;
  look.pixel = pixel;
  look.pixelVersion = keptPixel.version;
  look.textured = texture != nullptr;
  if(texture) look.texture = *texture;
  look.function = commands[TextureFunction] & 7;
  look.withAlpha = commands[TextureFunction] >> 8 & 1;
  look.doubled = commands[TextureFunction] >> 16 & 1;
  look.environment = commands[TextureEnvironmentColor];
  return look;
}

//A through-mode texture coordinate as the GE keeps it: 15 significant bits, cut toward zero (round 6's texel-range:
//coordinates of 2^15 and more lose their lowest bits, a texel more for each doubling, up to 2^23; one below 0 loses
//them from its magnitude). In 3D, s, t and q keep 15 bits on their own terms (triangle()). Only whole texels in
//floats were measured: the same cut of an 8- or 16-bit coordinate of 32768 or more, of a linear filter's sixteenths
//from 2048 texels on, and of a fraction's low bits (a sprite's steps from 100.1, say) is taken, not seen.
static auto keep15(float coordinate) -> float {
  u32 bits;
  std::memcpy(&bits, &coordinate, 4);
  if((bits >> 23 & 255) != 255) bits &= ~0x1ffu;  //(infinities and not a number as they are)
  std::memcpy(&coordinate, &bits, 4);
  return coordinate;
}

//Where a run's bytes are side by side in the host's memory: main RAM, or VRAM through one of its two plain copies
//(0 and 2: copies 1 and 3 rearrange each 32 bytes, so those take the per-vertex reads). nullptr if the range isn't
//all inside one such area, wraps 32-bit addresses, crosses an address window, or is elsewhere (special memory); vram
//tells whether drawnFirst() asks for it.
static auto runBytes(Memory& memory, u32 address, u64 size, bool& vram) -> const u8* {
  vram = false;
  if(!size || size > 0xffff'ffffull) return nullptr;
  u64 end = u64(address) + size;
  if(end > 0x1'0000'0000ull) return nullptr;  //(32-bit addresses wrap)
  if((address >> 29) != u32((end - 1) >> 29)) return nullptr;  //(one address window)
  u32 physical = address & 0x1fff'ffff;
  if(physical >= Memory::RAMBase && physical - Memory::RAMBase < memory.ram.size()) {
    u64 offset = physical - Memory::RAMBase;
    if(offset + size > memory.ram.size()) return nullptr;
    return &memory.ram[offset];
  }
  if(physical >= Memory::VRAMBase && physical - Memory::VRAMBase < Memory::VRAMWindow) {
    u32 relative = physical - Memory::VRAMBase;
    if((relative / Memory::VRAMSize) & 1) return nullptr;  //(a copy that rearranges VRAM)
    u32 offset = relative % Memory::VRAMSize;
    if(size > Memory::VRAMSize - offset) return nullptr;
    vram = true;
    return &memory.vram[offset];
  }
  return nullptr;
}

//PRIM's (and BOUNDING_BOX's) count vertices into primitiveVertices, as the vertex type lays them out, from the vertex
//address or by the indices at the index address; then the next carries on where this one stopped: after its
//indices if it had them, else after its vertices.
auto GE::readVertices(u32 count, const VertexFormat& format) -> void {
  if(copied.ranges) return readCopiedVertices(count, format);  //(the render GE's, handed over: thread.cpp)
  u32 ambient = (commands[AmbientColor] & 0xff'ffff) | (commands[AmbientAlpha] & 0xff) << 24;
  u32 indexBytes = format.indexFormat == 3 ? 4 : format.indexFormat;
  auto& vertices = primitiveVertices;  //(kept from one primitive to the next, with room for them)
  vertices.clear();
  //(vertices in a row, no indices, in RAM or in one of VRAM's copies: whatever waits to be drawn over any of their
  //bytes drawn first for them all, as the first vertex it reaches would have had it drawn, nothing being drawn
  //between their reads; then read without each asking again. God of War draws 37,600 PRIMs a frame of about seven
  //vertices each, from VRAM.)
  u64 low = vertexAddress & 0x1fff'ffff, high = low + u64(count) * format.size;
  auto inside = [&](u64 base, u64 size) { return low >= base && high <= base + size; };
  u64 copy = (low - Memory::VRAMBase) / Memory::VRAMSize * Memory::VRAMSize + Memory::VRAMBase;
  bool together = !format.indexFormat && count && (inside(Memory::RAMBase, memory.ram.size()) ||
                  (low >= Memory::VRAMBase && inside(copy, Memory::VRAMSize) &&
                   inside(Memory::VRAMBase, Memory::VRAMWindow)));
  if(together) drawnFirst(vertexAddress, count * format.size);
  Memory::KnownDrawn known{together};
  //(without morph targets, read in a run over all of them where their bytes are all side by side in the host's
  //memory: in a row, after the drawing above; or by indices, the indices in a run (VRAM's waited for once) and the
  //[least..most] vertex span in a run after its own drawnFirst())
  const u8* bytes = nullptr;
  bool contiguous = !format.indexFormat;
  if(vertexRuns && format.morphs == 1 && count && format.size) {
    if(contiguous) {
      if(together) bytes = memory.pointer(vertexAddress, count * format.size);
    } else {
      u64 indexSize = u64(count) * indexBytes;
      bool indexVram = false;
      const u8* indices = runBytes(memory, indexAddress, indexSize, indexVram);
      if(indices) {
        if(indexVram) drawnFirst(indexAddress, u32(indexSize));
        auto& offsets = vertexOffsets;
        offsets.resize(count);
        u32 least = ~0u, most = 0;
        if(indexBytes == 1) {
          for(u32 n = 0; n < count; n++) {
            u32 index = indices[n];
            offsets[n] = index;
            least = std::min(least, index), most = std::max(most, index);
          }
        } else if(indexBytes == 2) {
          for(u32 n = 0; n < count; n++) {
            u16 half;
            std::memcpy(&half, indices + n * 2, 2);
            u32 index = half;
            offsets[n] = index;
            least = std::min(least, index), most = std::max(most, index);
          }
        } else {
          for(u32 n = 0; n < count; n++) {
            u32 index;
            std::memcpy(&index, indices + n * 4, 4);
            index &= 0xffff;
            offsets[n] = index;
            least = std::min(least, index), most = std::max(most, index);
          }
        }
        //One range drawnFirst() for the [least..most] vertex span, then the same run readers as RAM gather them.
        u64 scaled = u64(least) * format.size;
        u64 base = u64(vertexAddress) + scaled;
        u64 span = (u64(most) - least + 1) * format.size;
        bool vertexVram = false;
        const u8* vertexBytes = scaled <= 0xffff'ffffull && base <= 0xffff'ffffull
                              ? runBytes(memory, u32(base), span, vertexVram) : nullptr;
        if(vertexBytes) {
          if(vertexVram) drawnFirst(u32(base), u32(span));
          for(auto& offset : offsets) offset = (offset - least) * format.size;
          bytes = vertexBytes;
        }
      }
    }
  }
  if(bytes) {
    vertices.resize(count);
    if(contiguous) readVerticesFrom(bytes, format.size, count, format, vertices.data());
    else readVerticesFrom(bytes, vertexOffsets.data(), count, format, vertices.data());
    vertexRunsRead++;
  } else {
    for(u32 n = 0; n < count; n++) {
      //(indices and vertices in VRAM that primitives waiting to be drawn draw over: they're drawn first, threads.cpp)
      if(format.indexFormat) drawnFirst(indexAddress + n * indexBytes, indexBytes);
      u32 index = format.indexFormat ? readIndex(n, format) : n;
      u32 address = vertexAddress + index * format.size;
      if(!together) drawnFirst(address, format.size);
      vertices.push_back(readVertex(address, format));
    }
  }
  if(!format.colorFormat || format.through) {
    for(auto& vertex : vertices) {
      if(!format.colorFormat) vertex.color = ambient;
      if(format.through) vertex.u = keep15(vertex.u), vertex.v = keep15(vertex.v);
    }
  }
  u32 from = vertexAddress;
  if(format.indexFormat) indexAddress += count * indexBytes;
  else vertexAddress += count * format.size;
  oweVertices(count, format, from);
}

//(the GE's time: vertices in a row come in at a byte a VertexByte, VertexFloor at least, each one through an index far
//slower, the work shared out among the PRIM's primitives: Cost, Pipe; read from RAM, or VRAM's other work, by where
//they start, or through indices their base. Threaded, the control pass's, a bounding box's, go to the render GE's
//pipeline after its word: thread.hpp)
auto GE::oweVertices(u32 count, const VertexFormat& format, u32 from) -> void {
  if(!pspTiming) return;
  f64 each = format.size == 3 ? Cost::Vertex3 : std::max(Cost::VertexFloor, format.size * Cost::VertexByte);
  f64 work = format.indexFormat ? count * Cost::IndexedVertex : count * each;
  bool ram = readsRam(from);
  if(thread) return thread->front(work, ram ? GeThread::VerticesRam : GeThread::VerticesVram);
  pipe.vertices += work;
  if(ram) ramRead(0, work);
  else otherWork(work);
}

auto GE::primitive(u32 kind, u32 count) -> void {
  if(render) return handPrimitive(Primitive << 24 | (kind & 7) << 16 | (count & 0xffff), count, false);  //(thread.cpp)
  if(!drawing.deferring) settle();  //(called by itself, outside run(): what the last list left being drawn first)
  auto format = vertexFormat();
  if(pspTiming) pipePrimitive(kind, count);  //(the GE's time: Pipe)
  readVertices(count, format);
  if(kind == 7) return note("PRIM's kind 7 (going on with the last primitive's vertices) isn't emulated yet");
  if(!format.positionFormat) return;  //vertices without positions draw nothing (as PPSSPP has it)
  drawVertices(kind, format, primitiveVertices, count);
}

//Draws vertices (as the vertex type laid them out; 3D ones are transformed here) as primitives of kind: PRIM's, or a
//curved surface's (curves.cpp), whose rows are strips of strip vertices each, drawn one after another as if each were
//a PRIM of its own (a strip, or points, of all of them: strip as many as there are).
//The texels a PRIM may take (drawVertices()' takes), from u and v between low and high, held inside the texture where
//it holds them there, all of it where they may repeat round: margin texels round them, or tight (margin 0), those
//the GPU's filter takes at any u and v between (its weights in sixteenths: a second texel at a sixteenth or more;
//filtered, either way it may be), a 256th of a texel round them for its arithmetic and 2^-13 of their size for the
//GE's (a 3D corner's coordinates keep 15 significant bits).
static auto texelsInside(GE::Region& takes, const GE::Sampler& texture, bool filtered, f64 lowU, f64 highU, f64 lowV,
                         f64 highV, f64 margin) -> void {
  auto axis = [&](f64 low, f64 high, s32 size, bool held, s32& first, s32& last) {
    if(!(low <= high)) return;  //(not a number)
    f64 from = std::floor(low - margin), to = std::floor(high + margin);
    f64 hair = 1.0 / 256 + std::max(std::abs(low), std::abs(high)) / 8192;
    if(!margin && filtered) {
      low -= 0.5 + hair, high -= 0.5 - hair;
      from = std::floor(low), to = std::floor(high) + (high - std::floor(high) >= 1.0 / 16);
    } else if(!margin) {
      from = std::floor(low - hair), to = std::floor(high + hair);
    }
    if(!held && (from < 0 || to >= size)) return;
    first = s32(std::clamp<f64>(from, 0, size - 1)), last = s32(std::clamp<f64>(to, 0, size - 1));
  };
  axis(lowU, highU, takes.right + 1, texture.clampU, takes.left, takes.right);
  axis(lowV, highV, takes.bottom + 1, texture.clampV, takes.top, takes.bottom);
}

//Where a PRIM's pixels can be, inside its region, and their depths (Renderer::begin() asks). In 2D its region is its
//vertices' reach already, and its depths its vertices', as the GE takes them: held to 0-65535, whole (a sprite's its
//second corner's, a triangle's stepped between its corners'). In 3D its vertices placed on the screen as
//transformAll() places them: the rectangle round them, a pixel wider each way than a line's diamonds reach (fast
//mode's GPU, placing them itself, may round them a hair apart); its region where one is somewhere the GE leaves out
//or cuts (off the screen, past either end of the depths, behind the camera or nearer than the near plane), which the
//rectangle can't tell.
auto GE::reachedBy(bool through, const std::vector<Vertex>& vertices, const Transform& t, const Region& region)
  -> Reached {
  Reached all{region, 0, 65535};
  if(vertices.empty()) return all;
  if(through) {
    f32 low = 65535, high = 0;
    for(auto& vertex : vertices) {
      if(vertex.z != vertex.z) return all;
      low = std::min(low, vertex.z), high = std::max(high, vertex.z);
    }
    return {region, u32(std::clamp(low, 0.0f, 65535.0f)), u32(std::clamp(high, 0.0f, 65535.0f))};
  }
  s32 low[2] = {1 << 30, 1 << 30}, high[2] = {-(1 << 30), -(1 << 30)};
  for(auto vertex : vertices) {
    transform(vertex, t);
    bool cut = !(vertex.clip[3] > 0) || !(vertex.clip[2] + vertex.clip[3] >= 0);
    if(vertex.outside || vertex.far || vertex.near || cut) return all;
    s32 at[2] = {fixed(vertex.x), fixed(vertex.y)};
    for(u32 n : {0u, 1u}) low[n] = std::min(low[n], at[n]), high[n] = std::max(high[n], at[n]);
  }
  Region box{floorDivide(low[0] - 1, 16) - 1, floorDivide(low[1] - 1, 16) - 1, floorDivide(high[0], 16) + 1,
             floorDivide(high[1], 16) + 1};
  return {{std::max(region.left, box.left), std::max(region.top, box.top), std::min(region.right, box.right),
           std::min(region.bottom, box.bottom)}, 0, 65535};
}

//The texels a 3D PRIM mapped by UV takes at the PSP's pixels, columns and rows first to last (a hardware renderer's
//holds(), above 1x): its corners placed on the screen as the GE places them (transform()), each triangle it draws set
//up as placedTriangle() sets it up (triangleJob()) and its texels found by texelSpan(), each sprite's by spriteSpan(),
//a filter's second texel only where its weight isn't 0; inside the texture, held at its edges, or not past them where
//it repeats. A frame buffer read as a texture 512 rows tall by a quad over its picture takes only the picture's rows
//so, where its corners' coordinates alone may reach a row past each end. None (left past right) where any primitive
//can't tell: a corner off the screen, past the depths, behind the camera or cut (as reachedBy() gives up), q changing
//across one, a reach repeating round; and for a PRIM of more than 1,024 corners.
auto GE::texelsReached(const Look& look, const Transform& t, u32 kind, u32 strip, s32 facing,
                       const std::vector<Vertex>& vertices) -> Region {
  Region none{0, 0, -1, -1};
  bool triangles = kind == Triangles || kind == TriangleStrip || kind == TriangleFan;
  u32 count = vertices.size();
  if(!look.textured || t.mapMode != 0 || (!triangles && kind != Sprites) || !count || count > 1024) return none;
  std::vector<Vertex> corners = vertices;
  for(auto& vertex : corners) {
    transform(vertex, t);
    bool cut = !(vertex.clip[3] > 0) || !(vertex.clip[2] + vertex.clip[3] >= 0);
    if(vertex.outside || vertex.far || vertex.near || cut) return none;
  }
  s32 rows[2] = {std::numeric_limits<s32>::max(), std::numeric_limits<s32>::min()};
  s32 columns[2] = {rows[0], rows[1]};
  bool known = true;
  auto add = [&](const s32 (&r)[2], const s32 (&c)[2]) {
    rows[0] = std::min(rows[0], r[0]), rows[1] = std::max(rows[1], r[1]);
    columns[0] = std::min(columns[0], c[0]), columns[1] = std::max(columns[1], c[1]);
  };
  auto triangle = [&](u32 a, u32 b, u32 c, s32 facing) {
    auto &va = corners[a], &vb = corners[b], &vc = corners[c];
    s64 x[3] = {fixed(va.x), fixed(vb.x), fixed(vc.x)}, y[3] = {fixed(va.y), fixed(vb.y), fixed(vc.y)};
    s64 area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
    if(!known || area == 0 || (facing && (area > 0) != (facing > 0))) return;  //(not drawn: placedTriangle())
    Job job{};
    triangleJob(job, look, va, vb, vc, x, y, area, true);
    if(job.firstX > job.lastX || job.firstY > job.lastY) return;
    s32 down[2], across[2];
    if(!texelSpan(job, down, across, true)) return void(known = false);
    add(down, across);
  };
  strip = std::max(strip, 1u);
  switch(kind) {
  case Triangles:
    for(u32 n = 0; n + 2 < count; n += 3) triangle(n, n + 1, n + 2, facing);
    break;
  case TriangleStrip:
    for(u32 first = 0; first < count; first += strip) {
      u32 end = std::min(first + strip, count);
      for(u32 n = first; n + 2 < end; n++) triangle(n, n + 1, n + 2, (n - first) & 1 ? -facing : facing);
    }
    break;
  case TriangleFan:
    for(u32 n = 1; n + 1 < count; n++) triangle(0, n, n + 1, facing);
    break;
  case Sprites:
    for(u32 n = 0; n + 1 < count && known; n += 2) {
      Job job;
      if(!spriteJob(look, corners[n], corners[n + 1], true, job)) continue;
      if(job.firstX > job.lastX || job.firstY > job.lastY) continue;
      s32 down[2], across[2];
      if(!spriteSpan(job, down, across)) known = false;
      else add(down, across);
    }
    break;
  }
  if(!known || rows[0] > rows[1] || columns[0] > columns[1]) return none;
  auto inside = [](s32 (&span)[2], u32 size, bool held) {
    s32 last = std::min<s32>(size, 512) - 1;
    if(held) span[0] = std::clamp(span[0], 0, last), span[1] = std::clamp(span[1], 0, last);
    return held || (span[0] >= 0 && span[1] <= last);
  };
  auto& texture = look.texture;
  if(!inside(rows, texture.height, texture.clampV) || !inside(columns, texture.width, texture.clampU)) return none;
  return {columns[0], rows[0], columns[1], rows[1]};
}

static auto triangleWithTiming(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& a,
                               const GE::Vertex& b, const GE::Vertex& c, s32 facing, bool perspective) -> void;
static auto placedTriangleWithTiming(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& a,
                                     const GE::Vertex& b, const GE::Vertex& c, s32 facing, bool perspective,
                                     const s64 (&x)[3], const s64 (&y)[3]) -> void;
static auto rectangleWithTiming(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& from,
                                const GE::Vertex& to, bool perspective) -> void;
static auto pointWithTiming(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& at) -> void;
static auto lineWithTiming(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& from,
                           const GE::Vertex& to, bool perspective) -> void;

auto GE::drawVertices(u32 kind, const VertexFormat& format, std::vector<Vertex>& vertices, u32 strip) -> void {
  u32 count = vertices.size();
  strip = std::max(strip, 1u);
  auto pixel = pixelKept();
  pixel.depthRange = !format.through;
  pixel.fog = !format.through && !pixel.clear && (commands[FogEnable] & 1);
  Sampler texture = samplerKept();
  bool textured = (commands[TextureMappingEnable] & 1) && !pixel.clear;
  Look look = lookFor(pixel, textured ? &texture : nullptr);
  //Where it may draw: inside the scissor rectangle, and in 2D, where its vertices' sprites, triangles or points can
  //reach (the pixels rectangle(), triangle() and point() would cover between its outermost vertices); and in 2D,
  //the rows of its texture it can take texels from: those its vertices' v reach, two more for the filter and
  //stepping (in eights), when nothing can repeat round to the far end (below), or v is held at the top. A texture
  //of more rows is often a picture of fewer (a frame buffer of 272), the rest maybe where this one draws. Its
  //columns likewise, by u (for a hardware renderer, which copies no more of a frame buffer than they: holds()).
  Region region{pixel.left, pixel.top, pixel.right, pixel.bottom};
  u32 rows = ~0u, columns = ~0u;
  //(and for a hardware renderer, the rectangle of texels it may take, whatever it holds: texelsInside(). holds()
  //copies no more where the target changes outside it.)
  Region takes{0, 0, s32(std::min<u32>(texture.width, 512)) - 1, s32(std::min<u32>(texture.height, 512)) - 1};
  bool filtered = commands[TextureFilter] & 0x101;
  if(format.through && !vertices.empty()) {
    s32 minX = 65536, maxX = -65536, minY = 65536, maxY = -65536;
    f64 minU = 65536, maxU = -65536, minV = 65536, maxV = -65536;
    for(auto& vertex : vertices) {
      minX = std::min(minX, fixed(vertex.x)), maxX = std::max(maxX, fixed(vertex.x));
      minY = std::min(minY, fixed(vertex.y)), maxY = std::max(maxY, fixed(vertex.y));
      minU = std::min<f64>(minU, vertex.u), maxU = std::max<f64>(maxU, vertex.u);
      minV = std::min<f64>(minV, vertex.v), maxV = std::max<f64>(maxV, vertex.v);
    }
    //A sprite turned a quarter has v running across x, and its first column's middle may lie a sixteenth of a pixel
    //left of its left corner (its left edge reaches that much further: rectangle()), where v is a sixteenth of a
    //pixel's step (|dv| over the corners' distance in sixteenths) past the corner's. Its v's reach widens by that,
    //and by a 65536th of a texel more, which the rounding of v there and here can't come near; its u, running down
    //y, likewise by a sixteenth of a pixel's step down.
    if(kind == Sprites) {
      for(u32 n = 0; n + 1 < count; n += 2) {
        auto &from = vertices[n], &to = vertices[n + 1];
        s32 x0 = fixed(from.x), y0 = fixed(from.y), x1 = fixed(to.x), y1 = fixed(to.y);
        if(x0 == x1 || y0 == y1 || (x0 < x1) == (y0 < y1)) continue;
        f64 beyond = std::abs(f64(to.v) - f64(from.v)) / std::abs(x1 - x0) + 1.0 / 65536;
        minV = std::min(minV, std::min<f64>(from.v, to.v) - beyond);
        maxV = std::max(maxV, std::max<f64>(from.v, to.v) + beyond);
        beyond = std::abs(f64(to.u) - f64(from.u)) / std::abs(y1 - y0) + 1.0 / 65536;
        minU = std::min(minU, std::min<f64>(from.u, to.u) - beyond);
        maxU = std::max(maxU, std::max<f64>(from.u, to.u) + beyond);
      }
    }
    if(kind == Points) {
      region.left = std::max(region.left, minX >> 4), region.right = std::min(region.right, maxX >> 4);
      region.top = std::max(region.top, minY >> 4), region.bottom = std::min(region.bottom, maxY >> 4);
    } else if(kind == Lines || kind == LineStrip) {  //the pixels whose diamonds the lines can reach (line())
      region.left = std::max(region.left, floorDivide(minX - 1, 16));
      region.right = std::min(region.right, floorDivide(maxX, 16));
      region.top = std::max(region.top, floorDivide(minY - 1, 16));
      region.bottom = std::min(region.bottom, floorDivide(maxY, 16));
    } else {
      region.left = std::max(region.left, floorDivide(minX - 9 + 15, 16));
      region.right = std::min(region.right, floorDivide(maxX - 8, 16));
      region.top = std::max(region.top, floorDivide(minY - 8 + 15, 16));
      region.bottom = std::min(region.bottom, floorDivide(maxY - 8, 16));
    }
    //(a sprite's or point's v stays inside that reach, so it repeats round only from below 0, or below a half when
    //it may be filtered; a triangle's steps may take it a hair past its vertices')
    u32 height = std::min<u32>(texture.height, 512);
    bool filters = commands[TextureFilter] & 0x101;
    float lowest = kind == Sprites || kind == Points ? (filters ? 0.5f : 0.0f) : 2.0f;
    //(anti-aliased lines, as line() marks them, take the texels at their pixels, not at their vertices: all of them)
    bool smooth = (kind == Lines || kind == LineStrip) && (commands[AntiAliasEnable] & 1) && !pixel.clear;
    if(!smooth && (minV >= lowest || texture.clampV) && maxV + 2 < height) {
      u32 reach = maxV + 2 > 0 ? u32(maxV + 2) : 0;  //(all of them below the top, held at it)
      rows = std::min<u32>((reach + 8) & ~7u, height);
    }
    u32 width = std::min<u32>(texture.width, 512);
    if(!smooth && (minU >= lowest || texture.clampU) && maxU + 2 < width) {
      u32 reach = maxU + 2 > 0 ? u32(maxU + 2) : 0;
      columns = std::min<u32>((reach + 8) & ~7u, width);
    }
    //(two texels round 2D's coordinates for the filter and stepping; a sprite's GPU quads cover whole pixels, above
    //1x past the GE's middles by half of one, which takes as much more of a step as a pixel's is, u's along x and
    //v's along y, or the other way round for a sprite turned a quarter. A coordinate that's not a number takes all.)
    f64 step = 0;
    bool numbers = true;
    for(u32 n = 0; renderer && n < vertices.size(); n++) {
      numbers &= vertices[n].u == vertices[n].u && vertices[n].v == vertices[n].v;
    }
    for(u32 n = 0; renderer && textured && kind == Sprites && n + 1 < count; n += 2) {
      auto &from = vertices[n], &to = vertices[n + 1];
      f64 x = std::max(std::abs(f64(to.x) - from.x), 1.0), y = std::max(std::abs(f64(to.y) - from.y), 1.0);
      f64 u = std::abs(f64(to.u) - from.u), v = std::abs(f64(to.v) - from.v);
      bool turned = (to.x < from.x) != (to.y < from.y);
      step = std::max({step, u / (turned ? y : x), v / (turned ? x : y)});
    }
    if(renderer && !smooth && numbers) {
      texelsInside(takes, texture, filtered, minU, maxU, minV, maxV, 2 + std::ceil(0.6 * step));
    }
  }
  //With a hardware renderer (ge.hpp's Renderer) the primitives go to it, their settings first. Its texture is the
  //renderer's own where it's in a frame buffer the GPU has drawn (render to texture), else always decoded, even one
  //the primitive draws over itself (the GPU reads it as it was before the primitive, as the software renderer's
  //drawing a pixel at a time from memory doesn't: Region{0, 0, -1, -1} reaches nothing).
  //A PRIM the renderer refuses (begin()) is drawn here instead, as without one: what it drew put back in memory
  //first, and the texture decoded for the region it draws in; and at once, not left waiting in the batch, as what
  //the renderer draws next takes its pixels from memory, and a batch's settle gives every busy page back to the CPU,
  //the renderer's too (freeVRAM()).
#if defined(PHOBOS_GE_STRESS_HOOK)
  if(stressEvery && renderer && ++stressPrims % stressEvery == 0) renderer->finish(*this);
#endif
  hardware = renderer && renderer->ready();
  bool refused = false;
  //A primitive drawn with settings that leave every pixel as it was (keepsPixels()) is set up as ever, and what it
  //may draw over reported, but it isn't drawn, nor its texture decoded: nothing it would draw could change. Unless
  //reading its texels would be reported (a format the PSP doesn't have, bytes with no memory behind them: texel()).
  auto quiet = [&] {
    if(texture.format > 10) return false;
    u32 low, high;
    textureBytes(texture, std::min<u32>(texture.height, 512), low, high);
    return memory.reaches(low, high - low);
  };
  skipping = !hardware && keepsPixels(pixel) && (!textured || quiet());
  //A 2D sprite's texels are taken where its pixels' middles fall, so the rows it reaches are exactly those
  //spriteReach() finds, often fewer than its vertices' reach above can say: a sprite sampling a frame buffer (a
  //texture of 512 rows) from its top edge, filtered, may reach round to the far end there for all that can tell.
  //A hardware renderer takes those rows and columns exactly (holds(): the part of a frame buffer it copies), as its
  //sprites' texels are the GE's, those whose weight is 0 left out (its fetches are held inside the copy, and what
  //they find multiplied by 0). (Midnight Club 3's bloom samples its 480x272 picture as a texture 512 rows tall,
  //whose last rows are other frame buffers': the GPU takes it from its frame buffer, not from memory.)
  u32 drawnRows = rows, heldRows = rows, heldColumns = columns;
  if(textured && !skipping && format.through && kind == Sprites) {
    s32 reached = 1, across = 1;
    bool exact = true;
    for(u32 n = 0; n + 1 < count && exact; n += 2) {
      Job job;
      if(!spriteJob(look, vertices[n], vertices[n + 1], false, job)) continue;
      if(job.firstX > job.lastX || job.firstY > job.lastY) continue;
      s32 rowsReached[2], columnsReached[2];
      if(!(exact = spriteReach(job, look.texture, rowsReached, columnsReached, hardware))) break;
      reached = std::max(reached, rowsReached[1] + 1), across = std::max(across, columnsReached[1] + 1);
    }
    if(exact) {
      drawnRows = std::min<u32>(rows, (reached + 7) & ~7);  //(in eights, as above)
      heldRows = std::min<u32>(rows, reached), heldColumns = std::min<u32>(columns, across);
    }
  }
  //(3D's settings: the last PRIM's kept, worked out again where they've changed, with this PRIM's own set; 2D uses
  //none of them)
  Transform& t = format.through ? keptTransform.transform : transformKept(format.weightFormat != 0);
  s32 facing = (commands[CullFaceEnable] & 1) && !pixel.clear ? (commands[Cull] & 1 ? 1 : -1) : 0;
  if(!format.through) {
    t.weights = format.weightFormat ? format.weights : 0;
    t.textureWidth = texture.width, t.textureHeight = texture.height;
    t.vertexColor = format.colorFormat != 0;
    if(pspTiming) {  //(the GE's time a vertex: its skinning and its lights, Cost)
      f64 each = t.weights * Cost::Weight;
      u32 shining = 0;
      for(auto& light : t.lights) {
        if(!t.lighting || !light.enabled) continue;
        if(!light.directional) each += light.spot ? Cost::SpotLight : Cost::PointLight;
        if(light.specular) each += light.directional ? Cost::DirectionalShine : Cost::PointShine, shining++;
      }
      if(shining == 1) each += Cost::OneShine;
      pipe.vertices += count * each;
      otherWork(count * each);
    }
  }
  //(3D triangles' texels where they're the vertices' own coordinates, scaled and offset as transform() maps them:
  //every pixel's lie between its corners', as their perspective weighs them, and clipping cuts along its edges; a
  //sprite's or a line's pixels may lie past them, which leaves the whole texture. Killzone's menus blur a strip so,
  //800 quads a frame, each reading one half of it while writing the other. Worked out only where the renderer holds
  //the texture.)
  struct Taken {
    Region takes; const Sampler& texture; const Transform& t; const std::vector<Vertex>& vertices; bool filtered, own;
  };
  bool flat = kind == Triangles || kind == TriangleStrip || kind == TriangleFan;  //(triangles, whose texels are inside)
  Taken taken{takes, texture, t, vertices, filtered, !format.through && t.mapMode == 0 && flat && !vertices.empty()};
  auto texelsTaken = [&taken]() -> Region {
    auto& a = taken;
    Region takes = a.takes;
    if(!a.own) return takes;
    f64 lowU = 1e30, highU = -1e30, lowV = 1e30, highV = -1e30;
    for(auto& vertex : a.vertices) {
      f64 u = (vertex.u * a.t.textureScale[0] + a.t.textureOffset[0]) * a.texture.width;
      f64 v = (vertex.v * a.t.textureScale[1] + a.t.textureOffset[1]) * a.texture.height;
      if(u != u || v != v) return takes;  //(not a number: the whole texture)
      lowU = std::min(lowU, u), highU = std::max(highU, u), lowV = std::min(lowV, v), highV = std::max(highV, v);
    }
    texelsInside(takes, a.texture, a.filtered, lowU, highU, lowV, highV, 0);
    return takes;
  };
  //(and those the PSP's pixels take, for a renderer above 1x where it holds the texture: texelsReached())
  struct Reaching { GE& ge; const Look& look; const Transform& t; u32 kind, strip; s32 facing;
                    const std::vector<Vertex>& vertices; bool through; };
  Reaching reaching{*this, look, t, kind, strip, facing, vertices, format.through};
  auto texelsReached = [&reaching]() -> Region {
    auto& a = reaching;
    if(a.through) return {0, 0, -1, -1};
    return a.ge.texelsReached(a.look, a.t, a.kind, a.strip, a.facing, a.vertices);
  };
  //Without a renderer to hand them to (which may transform its own), 3D vertices are transformed before the texture
  //is decoded: whether a primitive drawing over its own texture draws the same from a copy goes by where they land.
  bool transformed = !format.through && !hardware;
  if(transformed) transformAll(vertices, t);
  //(a primitive drawing over its own texture is still decoded where a copy taken first draws the same: readsAhead()
  //for 2D sprites, readsApart() for 3D triangles)
  struct Ahead {
    GE& ge; const Look& look; const std::vector<Vertex>& vertices; u32 count; bool sprites, triangles;
    const Transform& t; u32 kind, strip; s32 facing;
  };
  Ahead ahead{*this, look, vertices, count, format.through && kind == Sprites, transformed, t, kind, strip, facing};
  auto copyDraws = [&ahead] {
    auto& a = ahead;
    if(a.sprites) return a.ge.readsAhead(a.look, a.vertices, a.count);
    return a.triangles && a.ge.readsApart(a.look, a.t, a.vertices, a.kind, a.strip, a.facing);
  };
  if(textured && !skipping &&
     !(hardware && renderer->holds(*this, look.texture, heldRows, heldColumns, texelsTaken, texelsReached))) {
    //Hardware keeps its own copy of a frame buffer: don't defer a software-batch wait for it. It takes texels only
    //inside its box, where that's known (texelBox()): of a texture in VRAM, where the GPU may have drawn it.
    if(hardware && rows == ~0u) drawnRows = renderer->memoryRows(*this, look.texture, texelsTaken);
    auto boxCalc = [&] { return texelBox(look.texture, kind, format.through, vertices, t); };
    FunctionRef<TexelBox()> boxOf;
    u32 physical = look.texture.address & 0x1fff'ffff;
    if(hardware && boxes && physical - Memory::VRAMBase < Memory::VRAMWindow) boxOf = boxCalc;
    decode(look, hardware ? Region{0, 0, -1, -1} : region, drawnRows, !hardware, copyDraws, boxOf);
    if(!look.texture.decoded && !look.deferRows) look.texture.bytes = direct(look.texture);
  }
  if(hardware && !renderer->begin(*this, look, format.through, region, vertices, t)) {
    if(renderer->ready()) renderer->refusedForRoom() ? roomRefusals++ : refusals++;
    renderer->finish(*this);
    hardware = false, refused = true;
    if(textured) {
      decode(look, region, rows, false, copyDraws);
      if(!look.texture.decoded && !look.deferRows) look.texture.bytes = direct(look.texture);
    }
  }
  //Waiting in the batch, to be drawn in bands with the rest (threads.cpp); or drawn at once, after what waits. A
  //texture read from memory as it's drawn (texture.cpp) has it drawn at once, and so has a PRIM the renderer
  //refused. One deferred until the batch starts (render to texture) still waits in the batch: ensureDecoded fills it
  //before any band draws.
  drawing.recording = !hardware && !refused && !skipping &&
                      !(look.textured && !look.texture.decoded && !look.deferRows) && defer(pixel, region);
  if(!drawing.recording && !hardware && !skipping) flush();
  const Look& drawn = drawing.recording ? drawing.batch->looks.emplace_back(std::move(look)) : look;
  if(drawing.recording && drawn.deferRows) {  //(the CPU waits for its texture's pages till it's decoded: threads.cpp)
    for(u32 page = drawn.deferFirst >> 12; page <= drawn.deferLast >> 12; page++) drawing.batch->reads.set(page);
    if(versioned()) {
      drawing.batch->asOf.push_back({&drawn, {place, declared != nullptr, declared ? *declared : GeModel::Interest{}}});
    }
  }
  if(!format.through && !transformed) {
    //(a renderer transforming its own: the triangles the GE would draw whole handed over as they are)
    bool triangles = kind == Triangles || kind == TriangleStrip || kind == TriangleFan;
    if(hardware && triangles && renderer->meshes(*this, t, count)) {
      meshTriangles(drawn, t, kind, strip, facing, vertices);
      return void(hardware = false);
    }
    transformAll(vertices, t);
  }
  //(3D triangles: each vertex's place in sixteenths, as triangle() works it out, and what clipTriangle() asks of it,
  //as bits, once a vertex, not at each of the triangles it's a corner of: off the screen; z / w past the far end, or
  //the near one (outOfSight()); w below 0; nearer than the near plane, z + w not at least 0. Those reaching past it are
  //cut by clipTriangle() as ever.)
  enum : u32 { Outside = 1, Far = 2, Near = 4, Behind = 8, Cut = 16 };
  if(!format.through && (kind == Triangles || kind == TriangleStrip || kind == TriangleFan)) {
    placed.resize(count);
    for(u32 n = 0; n < count; n++) {
      auto& v = vertices[n];
      placed[n] = {fixed(v.x), fixed(v.y), (v.outside ? Outside : 0u) | (v.far ? Far : 0u) | (v.near ? Near : 0u) |
                   (v.clip[3] < 0 ? Behind : 0u) | (v.clip[2] + v.clip[3] >= 0 ? 0u : Cut)};
    }
  }
  //(one PrimTiming for the PRIM's primitives: its settings don't change among them)
  PrimTiming pt{};
  if(pspTiming) pt = primTiming(drawn, kind == Sprites);
  auto drawTriangle = [&](u32 a, u32 b, u32 c, s32 facing) {
    auto &va = vertices[a], &vb = vertices[b], &vc = vertices[c];
    if(format.through) return triangleWithTiming(*this, drawn, pt, va, vb, vc, facing, false);
    auto &pa = placed[a], &pb = placed[b], &pc = placed[c];
    u32 any = pa.bits | pb.bits | pc.bits, all = pa.bits & pb.bits & pc.bits;
    if((any & Outside) || (t.depthClamp ? all & (Far | Near) : any & (Far | Near))) return;
    if(all & Behind) return;
    if(any & Cut) return clipTriangle(drawn, t, va, vb, vc, facing);
    placedTriangleWithTiming(*this, drawn, pt, va, vb, vc, facing, true, {pa.x, pb.x, pc.x}, {pa.y, pb.y, pc.y});
  };
  touched = {};
  switch(kind) {
  case Points:
    //a point is a primitive of one corner: in 3D, one whose z / w is past either end of the depths isn't drawn
    //either, as a sprite's or a line's corners all past one end aren't (the PSP's 3d-rules pictures, measured in
    //round 3, come closer so: two fewer pixels apart)
    for(auto& vertex : vertices) {
      if(format.through ? !vertex.outside : !outOfSight(t.depthClamp, {&vertex})) {
        pointWithTiming(*this, drawn, pt, vertex);
      }
    }
    break;
  case Lines:
  case LineStrip:
    for(u32 first = 0; first < count; first += strip) {
      u32 end = std::min(first + strip, count);
      for(u32 n = first; n + 1 < end; n += kind == Lines ? 2 : 1) {
        if(format.through) {
          lineWithTiming(*this, drawn, pt, vertices[n], vertices[n + 1], false);
        } else {
          auto &a = vertices[n], &b = vertices[n + 1];
          if(outOfSight(t.depthClamp, {&a, &b}) || (a.clip[3] < 0 && b.clip[3] < 0)) continue;
          if(a.clip[2] + a.clip[3] >= 0 && b.clip[2] + b.clip[3] >= 0) {
            lineWithTiming(*this, drawn, pt, a, b, true);
          } else {
            clipLine(drawn, t, a, b);
          }
        }
      }
    }
    break;
  case Triangles:
    for(u32 n = 0; n + 2 < count; n += 3) drawTriangle(n, n + 1, n + 2, facing);
    break;
  case TriangleStrip:
    for(u32 first = 0; first < count; first += strip) {
      u32 end = std::min(first + strip, count);
      for(u32 n = first; n + 2 < end; n++) drawTriangle(n, n + 1, n + 2, (n - first) & 1 ? -facing : facing);
    }
    break;
  case TriangleFan:
    for(u32 n = 1; n + 1 < count; n++) drawTriangle(0, n, n + 1, facing);
    break;
  case Sprites:
    for(u32 n = 0; n + 1 < count; n += 2) {
      if(!format.through && outOfSight(t.depthClamp, {&vertices[n], &vertices[n + 1]})) continue;
      rectangleWithTiming(*this, drawn, pt, vertices[n], vertices[n + 1], !format.through);
    }
    break;
  }
  //what it may have drawn over (or will, once the batch is drawn), for whoever keeps a copy of memory (the
  //recompiler, decoded textures), and for the batch; a hardware renderer tells memory of its own pages (begin())
  if(hardware) return void(hardware = false);
  for(auto& range : touched) {
    if(range.high < range.low) continue;
    memory.changed(Memory::VRAMBase + range.low, range.high - range.low + 1);
    if(drawing.recording) {
      for(u32 page = range.low >> 12; page <= range.high >> 12; page++) drawing.batch->pending.set(page);
    }
  }
  drawing.recording = false;
  skipping = false;
}

//A 3D PRIM's triangles for a renderer that transforms and lights them itself (Renderer::meshes()), kept to the GE's
//rules: each corner's place on the screen worked out as project() has it, the triangles clipTriangle() and
//triangle() wouldn't draw dropped (out of sight, behind the camera, no area, facing away), and those reaching past
//the near plane (or with a corner behind the camera, which projects through its w as the GPU doesn't) transformed,
//cut and drawn by the GE as ever: the GPU's clipper would blend their new corners' colors and fog across the
//screen, not in clip space as the GE does. The rest are handed over whole, untransformed,
//in runs between those, so that they're drawn in order. (The corners' clip positions come through the world, view
//and projection matrices made one, once a PRIM: clipPosition()'s but for a float's rounding, which can only move a
//triangle lying on an edge of these rules across it.) What the rules ask of each corner is kept in its bits, so that a
//strip's triangles, three to a corner, look at those. Corners are put on the screen four at a time, each lane's
//arithmetic the same as one corner's alone (projectedFour()), unskinned ones placed four at a time too; a skinned
//one's bones are summed a corner at a time, as transformAll() sums them: the compiler may sum them across the bones
//there, each product rounded before it's added, which lanes holding a corner each can't do the same way.
auto GE::meshTriangles(const Look& look, const Transform& t, u32 kind, u32 strip, s32 facing,
                       std::vector<Vertex>& vertices) -> void {
  u32 count = vertices.size();
  placed.resize(count);
  float localClipping[16];
  const float* clipping = keptTransform.clipping;
  if(&t != &keptTransform.transform) {
    float viewWorld[12];
    for(u32 c = 0; c < 4; c++) turn43(t.view, t.world + c * 3, viewWorld + c * 3);
    for(u32 r = 0; r < 3; r++) viewWorld[9 + r] += t.view[9 + r];
    for(u32 c = 0; c < 4; c++) {
      for(u32 r = 0; r < 4; r++) {
        localClipping[c * 4 + r] = viewWorld[c * 3] * t.projection[r] +
                                   viewWorld[c * 3 + 1] * t.projection[4 + r] +
                                   viewWorld[c * 3 + 2] * t.projection[8 + r] +
                                   (c == 3 ? t.projection[12 + r] : 0.0f);
      }
    }
    clipping = localClipping;
  }
  //a corner's bits: off the screen; z / w past the far end, or the near one (outOfSight()); w below 0; w not above 0;
  //nearer than the near plane (z + w below 0)
  enum : u32 { Outside = 1, Far = 2, Near = 4, Behind = 8, NotAhead = 16, Nearer = 32 };
  //(four corners' clip positions, from the n-th on, onto the screen: their places and bits)
  u32 clipBits = 0;
  auto placeFour = [&](u32 n, f32x4 cx, f32x4 cy, f32x4 cz, f32x4 cw) {
    auto screen = projectedFour(t, cx, cy, cz, cw);
    s32x4 across = fixedFour(screen.x), down = fixedFour(screen.y);
    s32x4 laneBits = (screen.outside & s32(Outside)) | (screen.far & s32(Far)) | (screen.near & s32(Near)) |
                     ((cw < 0) & s32(Behind)) | (~(cw > 0) & s32(NotAhead)) | ((cz + cw < 0) & s32(Nearer));
    for(u32 k = 0; k < 4 && n + k < count; k++) {
      placed[n + k] = {across[k], down[k], u32(laneBits[k])};
      clipBits |= u32(laneBits[k]);
    }
  };
  for(u32 first = 0; first < count && t.weights; first += 64) {
    u32 run = std::min(count - first, 64u);
    float clip[64][4];
    for(u32 n = 0; n < run; n++) {
      auto& v = vertices[first + n];
      float model[3] = {v.x, v.y, v.z};
      float position[3] = {};
      for(u32 bone = 0; bone < t.weights; bone++) {
        float moved[3];
        times43(t.bones + bone * 12, model, moved);
        for(u32 k = 0; k < 3; k++) position[k] += moved[k] * v.weights[bone];
      }
      times44(clipping, position, clip[n]);
    }
    for(u32 n = 0; n < run; n += 4) {
      auto lane = [&](u32 k, u32 part) { return clip[std::min(n + k, run - 1)][part]; };
      auto part = [&](u32 p) { return f32x4{lane(0, p), lane(1, p), lane(2, p), lane(3, p)}; };
      placeFour(first + n, part(0), part(1), part(2), part(3));
    }
  }
  for(u32 n = 0; n < count && !t.weights; n += 4) {
    const Vertex* v[4];
    for(u32 k = 0; k < 4; k++) v[k] = &vertices[std::min(n + k, count - 1)];
    f32x4 x = {v[0]->x, v[1]->x, v[2]->x, v[3]->x};
    f32x4 y = {v[0]->y, v[1]->y, v[2]->y, v[3]->y};
    f32x4 z = {v[0]->z, v[1]->z, v[2]->z, v[3]->z};
    //(times44()'s, with clipping)
    f32x4 cx = x * clipping[0] + y * clipping[4] + z * clipping[8] + clipping[12];
    f32x4 cy = x * clipping[1] + y * clipping[5] + z * clipping[9] + clipping[13];
    f32x4 cz = x * clipping[2] + y * clipping[6] + z * clipping[10] + clipping[14];
    f32x4 cw = x * clipping[3] + y * clipping[7] + z * clipping[11] + clipping[15];
    placeFour(n, cx, cy, cz, cw);
  }
  bool again = false;
  handed.resize(3 * count);
  u32* handedOut = handed.data();
  auto hand = [&] {
    if(!handedOut || handedOut == handed.data()) return;
    u32 written = u32(handedOut - handed.data());
    if(!written) return;
    handed.resize(written);
    renderer->mesh(*this, t, vertices, handed, again);
    again = true;
    handed.resize(3 * count);
    handedOut = handed.data();
  };
  Sixteenths inside = sixteenthsOf(look.pixel);
  const bool boxValid = inside.left < inside.right && inside.top < inside.bottom;
  PrimTiming pt{};
  bool mapUv = false;
  f64 uScale = 0, uOffset = 0, vScale = 0, vOffset = 0;
  const auto& r = look.pixel;
  bool unmappedStream = false;
  f64 unmappedRate = 0;
  f64 vertexShare = 0;
  if(pspTiming) {
    pt = primTiming(look);
    mapUv = look.textured && t.mapMode == 0;
    uScale = f64(t.textureScale[0]) * t.textureWidth;
    uOffset = f64(t.textureOffset[0]) * t.textureWidth;
    vScale = f64(t.textureScale[1]) * t.textureHeight;
    vOffset = f64(t.textureOffset[1]) * t.textureHeight;
    if(wordsRun && *wordsRun != pipe.words) {
      u64 ram = ramWordsAt(*wordsRun);
      ramRead(1, f64(ram - pipe.ramWords) * Cost::Command);
      otherWork(f64(*wordsRun - pipe.words - (ram - pipe.ramWords)) * Cost::Command);
      pipe.pending += f64(*wordsRun - pipe.words) * Cost::Command;
      pipe.words = *wordsRun, pipe.ramWords = ram;
    }
    if(pipe.left) vertexShare = pipe.vertices / pipe.left;
    if(pt.textured && !mapUv) {
      u32 level = 0;
      f64 perPixel = 1.0;
      if(pt.levels) {
        level = u32(std::clamp(std::floor(pt.bias + 0.5), 0.0, f64(pt.levels)));
        perPixel = std::clamp(1.0 / f64(1u << 2 * level), 0.0, Cost::TexelsMost);
      }
      f64 width = std::max(1u, pt.baseWidth >> level);
      f64 height = std::max(1u, pt.baseHeight >> level);
      f64 region = width * height * pt.bits / 8;
      if(region > Cost::CacheBytes) {
        unmappedStream = true;
        f64 root = std::sqrt(perPixel);
        f64 shrunk = perPixel <= Cost::ShrunkMost ? perPixel : root * std::sqrt(Cost::ShrunkMost);
        if(pt.compressed) {
          unmappedRate = root * (pt.bits / 8.0) * Cost::CompressedByte;
        } else {
          f64 narrowRate = pt.narrowRate0;
          if(level > 0) {
            u32 from = pt.vram ? 3 : pt.swizzled ? 0 : width * height * pt.bits / 8 > Cost::SmallBytes ? 2 : 1;
            narrowRate = Cost::TriangleTexelByte[pt.indices][from];
          }
          unmappedRate = shrunk * (pt.bits / 8.0) * narrowRate;
        }
      }
    }
  }
  const bool anyClip = (clipBits & (Nearer | NotAhead)) != 0;
  auto consider = [&](u32 a, u32 b, u32 c, s32 facing) {
    const MeshCorner &pa = placed[a], &pb = placed[b], &pc = placed[c];
    u32 any = pa.bits | pb.bits | pc.bits, all = pa.bits & pb.bits & pc.bits;
    if((any & Outside) || (t.depthClamp ? all & (Far | Near) : any & (Far | Near))) return;  //(outOfSight())
    if(all & Behind) return;
    if(anyClip && (any & (Nearer | NotAhead))) {
      hand();
      Vertex corners[3] = {vertices[a], vertices[b], vertices[c]};  //(the vertices kept as they came, for the runs)
      for(auto& corner : corners) transform(corner, t);
      clipTriangle(look, t, corners[0], corners[1], corners[2], facing);
      if(pspTiming) vertexShare = pipe.left ? pipe.vertices / pipe.left : 0;
      return;
    }
    s64 x0 = pa.x, y0 = pa.y, x1 = pb.x, y1 = pb.y, x2 = pc.x, y2 = pc.y;
    s64 area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if(area == 0 || (facing && (area > 0) != (facing > 0))) return;
    s64 minX = std::min({x0, x1, x2}), maxX = std::max({x0, x1, x2});
    s64 minY = std::min({y0, y1, y2}), maxY = std::max({y0, y1, y2});
    u64 pixels = boxValid
               ? (minX >= inside.left && maxX <= inside.right && minY >= inside.top && maxY <= inside.bottom
                  ? u64(std::abs(area)) / 512
                  : pixelsCut({x0, x1, x2}, {y0, y1, y2}, inside.left, inside.right, inside.top, inside.bottom))
               : 0;
    if(!pspTiming) {
      owe(pixels);
    } else {
      owedPixels += pixels, owedPrimitives++;
      f64 back = Cost::Primitive;
      if(pixels) {
        s64 rows = std::max<s64>(0, std::min<s64>(floorDivide64(maxY - 8, 16), r.bottom) -
                                    std::max<s64>(floorDivide64(minY - 8 + 15, 16), r.top) + 1);
        if(rows > 0) {
          s64 columns = std::max<s64>(0, std::min<s64>(floorDivide64(maxX - 8, 16), r.right) -
                                         std::max<s64>(floorDivide64(minX - 8 + 15, 16), r.left) + 1);
          f64 rate = columns <= Cost::NarrowColumns ? Cost::NarrowPixel : pt.pixelRateWide;
          back += f64(rows) * std::max(Cost::Row, f64(pixels) / f64(rows) * rate);
          if(pt.depthPixel > 0) back += f64(pixels) * pt.depthPixel;
          if(pt.textured) {
            f64 texelTime;
            if(!mapUv) {
              if(unmappedStream) {
                texelCache = {0, 0, 0, 0, true};
                texelTime = f64(pixels) * unmappedRate;
              } else {
                texelTime = texelClocks(pt, pixels, 1.0, {});
              }
            } else {
              f64 u0 = f64(vertices[a].u) * uScale + uOffset, v0 = f64(vertices[a].v) * vScale + vOffset;
              f64 u1 = f64(vertices[b].u) * uScale + uOffset, v1 = f64(vertices[b].v) * vScale + vOffset;
              f64 u2 = f64(vertices[c].u) * uScale + uOffset, v2 = f64(vertices[c].v) * vScale + vOffset;
              f64 texels = std::abs((u1 - u0) * (v2 - v0) - (v1 - v0) * (u2 - u0)) / (f64(std::abs(area)) / 256.0);
              TexelsRead box{std::min({u0, u1, u2}), std::min({v0, v1, v2}), std::max({u0, u1, u2}),
                             std::max({v0, v1, v2})};
              texelTime = texelClocks(pt, pixels, texels, box);
            }
            back += texelTime;
            if constexpr(Cost::Contended) {
              if(!pt.vram) ramClocks[2] += texelTime;
            }
          }
        }
      }
      f64 share = 0;
      if(pipe.left) {
        share = vertexShare;
        pipe.pending += share, pipe.vertices -= share, pipe.left--;
      }
      if(pt.textured && share > 0 && !pt.vram) back += share * Cost::RamShare;
      otherWork(back);
      static_assert((Pipe::Room & (Pipe::Room - 1)) == 0);
      auto& q = pipe;
      f64 front = q.front + q.pending;
      q.pending = 0;
      while(q.count && (q.entries + 4 > Cost::Queue || q.count == Pipe::Room)) {
        auto& oldest = q.items[q.first];
        front = std::max(front, oldest.done);
        q.entries -= oldest.entries;
        q.first = (q.first + 1) & (Pipe::Room - 1), q.count--;
      }
      q.front = front;
      q.back = std::max(q.back, front) + back;
      q.items[(q.first + q.count) & (Pipe::Room - 1)] = {4, q.back};
      q.count++, q.entries += 4;
    }
    handedOut[0] = c, handedOut[1] = a, handedOut[2] = b, handedOut += 3;
  };
  if(kind == Triangles) {
    for(u32 n = 0; n + 2 < count; n += 3) consider(n, n + 1, n + 2, facing);
  } else if(kind == TriangleStrip) {
    for(u32 first = 0; first < count; first += strip) {
      u32 end = std::min(first + strip, count);
      for(u32 n = first; n + 2 < end; n++) consider(n, n + 1, n + 2, (n - first) & 1 ? -facing : facing);
    }
  } else {
    for(u32 n = 1; n + 1 < count; n++) consider(0, n, n + 1, facing);
  }
  hand();
  if(!handedOut || handedOut == handed.data()) handed.clear();
}

//A job set up: drawn, and the bytes of VRAM it may write noted (touched: its frame buffer's rows, and its depth
//buffer's, by the 16 KiB the GE rearranges each in, where it tests depth), for primitive() to report.
auto GE::submit(Job& job) -> bool {
  if(job.firstX > job.lastX || job.firstY > job.lastY) return false;
  job.fours = fourFriendly(job);
  auto& p = job.look->pixel;
  auto note = [&](u32 which, u32 from, u32 to, bool depth) {  //VRAM offsets, before wrapping at its end
    if(to - from >= Memory::VRAMSize - 1 || (from & ~(Memory::VRAMSize - 1)) != (to & ~(Memory::VRAMSize - 1))) {
      from = 0, to = Memory::VRAMSize - 1;  //round VRAM's end: all of it
    }
    from &= Memory::VRAMSize - 1, to &= Memory::VRAMSize - 1;
    if(depth) from &= ~0x3fffu, to |= 0x3fff;
    touched[which].low = std::min(touched[which].low, from);
    touched[which].high = std::max(touched[which].high, to);
  };
  u32 bytes = p.format == 3 ? 4 : 2;
  note(0, p.frameBuffer + (job.firstY * p.stride + job.firstX) * bytes,
       p.frameBuffer + (job.lastY * p.stride + job.lastX) * bytes + bytes - 1, false);
  if(p.clear ? p.clearDepth : p.depthTest) {  //(reading it as well: the batch's own while it waits, threads.cpp)
    note(1, p.depthBuffer + (job.firstY * p.depthStride + job.firstX) * 2,
         p.depthBuffer + (job.lastY * p.depthStride + job.lastX) * 2 + 1, true);
  }
  if(skipping) return false;
  if(drawing.recording) record(job);
  else rasterize(job, job.firstY, job.lastY);
  return true;
}

//The fog at a vertex, 0-255, from its 0-1: rounded down, 1 or more giving 255. Measured (docs/psp-core.md,
//ramp-fog): this amount is what is stepped across a triangle (stepped()) and blended along a line, not the 0-1;
//blending the 0-1 and converting at each pixel leaves the first pixel of a ramp unfogged (255) where the PSP has
//already stepped to 254.
static auto fogAmount(float fog) -> u32 {
  if(std::signbit(fog)) return 0;
  if(!(fog < 1)) return 255;
  return u32(fog * 256);
}

//The filter for a primitive: TEXTURE_FILTER's for enlarging if a texel covers a pixel or more, else its for shrinking
//(of which the mipmap kinds, 4-7, filter as their bit 0 says: mipmaps aren't emulated yet).
static auto chooseFilter(u32 filter, float texelsPerPixel) -> bool {
  return texelsPerPixel <= 1.0f ? filter >> 8 & 1 : filter & 1;
}

//How a PSP steps texture coordinates across a primitive (measured, docs/psp-core.md): from its leftmost corner (the
//topmost of two), by a step per pixel that's cut short, toward zero, to a 65536th of a texel when it isn't exact. So
//a coordinate that should land exactly on a texel boundary falls a hair short of it, on that corner's side (256
//texels over 240 pixels), while an exact step lands on it (4 texels over 2 pixels). How many bits the step keeps,
//and which way a step going down (to the left or up) is cut, aren't pinned down; this fits every measurement.
static auto shortStep(f64 step) -> f64 { return std::trunc(step * 65536) / 65536; }

//The GE's reciprocal's 128 straight chords (geReciprocal()): where chord s starts (in half units) and its slope
//over its 256 positions, as the owner's PSP's round 6 read every one at every other position (recip-pixels and
//recip-projected: q's reciprocal at all 16383 of 16384 14-bit qs, the same in every binade, either way along a strip
//and down v; docs/psp-core.md, part 75). Each chord is the straight line whose worst error against the true
//reciprocal over its positions is least, but for chord 0, which starts at exactly 1, so that a power of two's
//reciprocal is exact; chord 127's start, which no picture tells from one less (its odd positions, which recip-vertex-1
//reads, go through 15 bits that drop the difference), is the least error's too. (Part 60 took the starts as
//round(2^17 / (1 + s/128)) and the slopes from them, which leaves 71 chords a unit or two off at some positions.)
struct ReciprocalChords {
  struct Chord { s32 start, slope; } chords[128];
  constexpr ReciprocalChords() : chords() {
    constexpr s32 starts[128] = {
      131072, 130055, 129054, 128071, 127099, 126143, 125203, 124274, 123361, 122461, 121574, 120700,
      119836, 118986, 118150, 117323, 116508, 115704, 114913, 114130, 113358, 112599, 111847, 111107,
      110375, 109654, 108943, 108239, 107545, 106861, 106184, 105517, 104858, 104206, 103563, 102927,
      102300, 101680, 101067, 100463, 99865, 99273, 98689, 98113, 97542, 96977, 96421, 95869,
      95326, 94786, 94255, 93727, 93207, 92691, 92182, 91680, 91180, 90688, 90201, 89717,
      89240, 88769, 88302, 87838, 87381, 86928, 86481, 86037, 85599, 85164, 84732, 84307,
      83885, 83468, 83055, 82646, 82241, 81839, 81442, 81049, 80659, 80275, 79892, 79513,
      79138, 78766, 78398, 78033, 77673, 77315, 76960, 76608, 76260, 75914, 75574, 75234,
      74898, 74564, 74236, 73908, 73584, 73264, 72944, 72628, 72316, 72005, 71697, 71393,
      71090, 70789, 70493, 70197, 69906, 69615, 69327, 69042, 68759, 68479, 68200, 67925,
      67650, 67378, 67109, 66841, 66577, 66313, 66052, 65793,
    };
    constexpr s32 slopes[128] = {
      -254, -250, -246, -243, -239, -235, -232, -228, -225, -222, -219, -216, -212, -209, -207, -204,
      -201, -198, -196, -193, -190, -188, -185, -183, -180, -178, -176, -173, -171, -169, -167, -165,
      -163, -161, -159, -157, -155, -153, -151, -150, -148, -146, -144, -143, -141, -139, -138, -136,
      -135, -133, -132, -130, -129, -127, -126, -125, -123, -122, -121, -119, -118, -117, -116, -114,
      -113, -112, -111, -110, -109, -108, -106, -105, -104, -103, -102, -101, -100, -99, -98, -97,
      -96, -96, -95, -94, -93, -92, -91, -90, -90, -89, -88, -87, -86, -85, -85, -84,
      -83, -82, -82, -81, -80, -80, -79, -78, -78, -77, -76, -76, -75, -74, -74, -73,
      -73, -72, -71, -71, -70, -70, -69, -69, -68, -67, -67, -66, -66, -65, -65, -64,
    };
    for(u32 s = 0; s < 128; s++) chords[s] = {starts[s], slopes[s]};
  }
};
static constexpr ReciprocalChords reciprocalChords;

//The GE's reciprocal, for the perspective divide (measured, docs/psp-core.md, part 60). Not a division: the top 7
//bits of the magnitude's fraction pick a chord, the next 8 the position along it, and the result is that chord in
//units of 2^-16 of the fraction's reciprocal (32769 to 65536), placed back at the exponent, the sign kept. A zero, a
//denormal, an infinity or not a number gives 0.
static alwaysinline auto geReciprocal(float x) -> float {
  u32 bits;
  std::memcpy(&bits, &x, 4);
  u32 exponent = bits >> 23 & 255, chord = bits >> 16 & 127, at = bits >> 8 & 255;
  if(exponent == 0 || exponent == 255) return 0.0f;
  auto& line = reciprocalChords.chords[chord];
  s32 q = (64 * line.start + 63 + line.slope * s32(at)) >> 7;
  float value;
  if(exponent <= 237) {  //times 2^(111 - exponent), a power of two a float holds: exact
    u32 power = (238 - exponent) << 23;
    std::memcpy(&value, &power, 4);
    value *= float(q);
  } else {
    value = std::ldexp(float(q), 111 - s32(exponent));
  }
  return bits >> 31 ? -value : value;
}

auto GE::reciprocal(float x) -> float { return geReciprocal(x); }
auto GE::reciprocalChord(u32 chord) -> std::pair<s32, s32> {
  auto& line = reciprocalChords.chords[chord & 127];
  return {line.start, line.slope};
}

//A float with its low 8 fraction bits cut off (the GE's float24): toward zero.
static auto cutLowBits(float x) -> float {
  u32 bits;
  std::memcpy(&bits, &x, 4);
  bits &= 0xffff'ff00;
  std::memcpy(&x, &bits, 4);
  return x;
}

//A product kept to 24 significant bits and cut toward zero (the pixel's s * R(q); a float multiply would round): a
//double's fraction past its top 23 bits cleared. Zeros, infinities and not a number stay as they are, and a double
//too small for its leading one to be normal is far below any float. (One below 2^-126 then rounds as a float holds
//it, with fewer bits: far below any texel.)
static alwaysinline auto trunc24(f64 x) -> float {
  u64 bits;
  std::memcpy(&bits, &x, 8);
  u32 exponent = bits >> 52 & 2047;
  if(exponent == 0 || exponent == 2047) return float(x);
  bits &= ~u64(0) << 29;
  std::memcpy(&x, &bits, 8);
  return float(x);
}

//A pixel whose q is 0 or below takes the texture's last texel each way (round 6's recip-projected: a q of +0, -0, a
//tiny one below 0, and -0.375 to -3, at every corner, all gave texel (255, 255) of a repeating 256x256 texture): its
//coordinates held at their largest, 2^22 - 1 texels (texelSpot()'s limit's last whole texel, every low bit set).
//(Measured with nearest filtering: a linear filter there blends the last two texels each way, the coordinate being
//on a texel's edge. Whether a clamped texture takes its last texel there too isn't measured.)
static constexpr float HeldCoordinate = 4'194'303;

//A 3D sprite's s, q or t at a column's (or row's) middle at: from its value at sixteenth start to its value at end,
//floored (spriteJob()).
static alwaysinline auto spriteAt(s32 from, s32 to, s32 at, s32 start, s32 end) -> s32 {
  return s32(std::floor(from + (to - from) * (f64(at * 16 + 8 - start) / (end - start))));
}

//Three values as 15-bit integers on the unit of the largest one's exponent (the largest's leading one is the
//integers' bit 14), cut toward zero; returns the unit (1 when all three are 0). A pixel rebuilds a value as the
//integer times the unit. Infinities and not a number count as 0. Mostly each integer is the value's 24 bits (the
//hidden one and the fraction) shifted down by how far its exponent is below the largest's, and 9 more; a trio with
//a denormal, or whose largest is below 2^-112, is worked out in doubles, where its unit always fits (as a float, a
//tiny trio's unit can be 0, which leaves its pixels' values 0).
static auto quantize15(const float (&value)[3], s32 (&out)[3]) -> float {
  u32 bits[3], top = 0;  //the largest exponent among the finite values
  bool tiny = false;
  for(u32 k = 0; k < 3; k++) {
    std::memcpy(&bits[k], &value[k], 4);
    u32 exponent = bits[k] >> 23 & 255;
    if(exponent == 255) continue;
    tiny |= exponent == 0 && bits[k] << 1;
    top = std::max(top, exponent);
  }
  if(!tiny && top >= 15) {
    for(u32 k = 0; k < 3; k++) {
      u32 exponent = bits[k] >> 23 & 255, shift = 9 + top - exponent;
      bool counts = exponent && exponent < 255 && shift < 24;  //(0, infinities and not a number: 0)
      s32 magnitude = counts ? s32(((bits[k] & 0x7f'ffff) | 0x80'0000) >> shift) : 0;
      out[k] = bits[k] >> 31 ? -magnitude : magnitude;
    }
    u32 unitBits = (top - 14) << 23;
    float unit;
    std::memcpy(&unit, &unitBits, 4);
    return unit;
  }
  s32 largest = -1000;  //the largest one's exponent: it's 1 to 2 times 2 to that
  for(u32 k = 0; k < 3; k++) {
    u32 exponent = bits[k] >> 23 & 255, fraction = bits[k] & 0x7f'ffff;
    if(exponent == 255 || (exponent == 0 && fraction == 0)) continue;
    largest = std::max(largest, exponent ? s32(exponent) - 127 : -118 - __builtin_clz(fraction));  //(denormal)
  }
  if(largest == -1000) return out[0] = out[1] = out[2] = 0, 1.0f;
  u64 unitBits = u64(1023 + largest - 14) << 52, inverseBits = u64(1023 - largest + 14) << 52;
  f64 unit, inverse;
  std::memcpy(&unit, &unitBits, 8);
  std::memcpy(&inverse, &inverseBits, 8);
  for(u32 k = 0; k < 3; k++) out[k] = std::isfinite(value[k]) ? s32(f64(value[k]) * inverse) : 0;
  return float(unit);
}

//How a PSP steps colors, fog and depth across a triangle (measured, docs/psp-core.md, part 48: every pixel of round
//3's color and fog ramps and bezier-flat, and round 2's gouraud, 3d-clip, 3d-floor-fog and 3d-floor-depth). Each
//starts at the corner texture coordinates are stepped from (the leftmost, the topmost of two) and is stepped from
//there, a step a sixteenth of a pixel across and one down, each in 16384ths of a level (or of a depth) and rounded
//down; so a value can come out a level under the true blend, the more likely the further from that corner. The steps
//come through the reciprocal of twice the triangle's area (in sixteenths squared) kept to 16 significant bits,
//rounded down: an area that's a power of two is exact, but a step that should be a whole number of 16384ths (17/16
//a pixel, say) then falls one short of it, or one further down. At a pixel the value is the corner's, plus each step
//times the sixteenths from that corner to the pixel's middle, rounded down (raster.cpp, four.cpp).
//  - The start is exactly the corner's value (its depth a whole number, cut down as a point's is). The reciprocal to
//    17 bits, or 15, leaves round 3's 3D ramps 144 and 320 values apart; steps in 512ths, 2048ths or 4096ths of a
//    level a pixel (not 1024ths), thousands. Depths in 2^-12 or 2^-16, 692 and 209 of 3d-floor-depth's 7728.
//  - An area of 2^bits or more, below 2^(bits + 1): the reciprocal 2^(bits + 16) / area, which keeps 16 bits.
//(stepScale() works the reciprocal out once a triangle, for each value stepped.)
struct StepScale { u32 shift; s64 reciprocal; };
static auto stepScale(s64 area) -> StepScale {
  u32 shift = 64 - __builtin_clzll(u64(area)) + 15;  //(area is above 0, and below 2^36: positions are held)
  return {shift, (s64(1) << shift) / area};
}
static alwaysinline auto steppedDeltas(s64 x1, s64 y1, s64 x2, s64 y2, StepScale scale,
                                      const s32 (&value)[3], s32 start) -> GE::Job::Stepped {
  u32 shift = scale.shift;
  s64 reciprocal = scale.reciprocal;
  s64 across = s64(value[1] - value[0]) * y2 - s64(value[2] - value[0]) * y1;
  s64 down = s64(value[2] - value[0]) * x1 - s64(value[1] - value[0]) * x2;
  //(each below 2 * 65535 * 2^17, times the reciprocal's 2^16: below 2^51. Times 2^14 then down shift bits is down
  //shift - 14 bits, which rounds down as well, since shift is at least 16)
  return {across * reciprocal >> (shift - 14), down * reciprocal >> (shift - 14), start * 16384};
}

//perspective: 3D. A 3D sprite is drawn as a PSP draws it (measured, docs/psp-core.md, round 3's 3d-sprite-fog and
//3d-sprite-texels, a sprite from a near corner at the top left to a far one at the bottom right):
//  - Its fog is split at the middle column between its corners, and each half takes the fog of the corner on the
//    other side: there the left half took the far corner's fog. Only that order was measured (the first corner at
//    the top left); PPSSPP's software renderer splits it this way whichever corner comes first, and so does this.
//    Where the middle falls to the sixteenth isn't measured either (the case allows anywhere in a column): here it's
//    halfway, rounded down, and the right half's left edge reaches a sixteenth further left, as any sprite's does,
//    so a column on the middle is the right half's.
//  - Its texture coordinates follow the perspective, through the GE's own divide, as a triangle's do (round 6's
//    recip-sprites, 4096 sprites each at a w of its own, is recip-vertex-0's triangles pixel for pixel): each
//    corner's s = u * R(w), t = v * R(w) and q = R(w) cut to float24 and made 15-bit integers (triangle()); across x,
//    s and q go from the left corner's to the right corner's, down y t goes from the top corner's to the bottom one's,
//    each floored at a pixel's middle; and a pixel's coordinates are s and t times R(q) (raster.cpp). How a PSP steps
//    them across a sprite whose corners' w differ isn't pinned down (here a straight blend, then floored). A turned
//    sprite isn't measured: its coordinate running across x is taken as u is, the one running down y as v is.
//In 2D, texture coordinates are taken at each pixel's middle, stepped from the left (or top) edge's towards the
//other's (raster.cpp).
static auto rectangleWithTiming(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& from,
                                const GE::Vertex& to, bool perspective) -> void {
  GE::Job job;
  if(!ge.spriteJob(look, from, to, perspective, job)) return;
  bool covers = job.firstX <= job.lastX && job.firstY <= job.lastY;
  if(!ge.pspTiming) ge.owe(covers ? u64(job.lastX - job.firstX + 1) * u64(job.lastY - job.firstY + 1) : 0);
  else oweSprite(ge, look, pt, from, to, job, covers);
  if(ge.hardware) return ge.renderer->sprite(job);  //(its pixels, and their coordinates' steps, worked out as here)
  ge.submit(job);
}

auto GE::rectangle(const Look& look, const Vertex& from, const Vertex& to, bool perspective) -> void {
  PrimTiming pt{};
  if(pspTiming) pt = primTiming(look, true);
  rectangleWithTiming(*this, look, pt, from, to, perspective);
}

//Whether 2D sprites drawing over their own texture (texture.cpp's drawsOver()) come out the same drawn from a copy of
//it taken just before them (decoded) as reading it from memory as they draw (texture.cpp): so when no texel any of
//their pixels takes, where its weight isn't zero (a filter's second texel, a fraction 0 from the first, is multiplied
//by 0), is a pixel they have drawn by then, drawing their jobs one after another, each row by row and left to right
//(raster.cpp, as such a primitive is drawn). Pixels a test drops aren't drawn, but count as drawn here.
//Looked into only for unturned sprites without a depth buffer drawn, into a frame buffer laid out as the texture is in
//VRAM's plain copies (the same bytes from one row to the next, a texel a pixel): a texel is then the frame buffer's
//pixel a whole number of rows and columns from where it would be at the frame buffer's start (rows dy down, and
//within its row, past columns made up by the row after: a carry). Each job's texels are its columns' by its rows':
//one taken in a row above it, or to its left in its own row, may be one it has drawn; one in an earlier job's area,
//one that job drew.
auto GE::readsAhead(const Look& look, const std::vector<Vertex>& vertices, u32 count) const -> bool {
  auto& p = look.pixel;
  auto& t = look.texture;
  s64 bytes = p.format == 3 ? 4 : 2;
  if(p.clear || p.depthWrite || t.swizzled || t.format >= 8 || TexelBits[t.format] != bytes * 8) return false;
  u32 physical = t.address & 0x1fff'ffff;
  if(physical < Memory::VRAMBase || physical - Memory::VRAMBase >= Memory::VRAMWindow) return false;
  if((physical - Memory::VRAMBase) / Memory::VRAMSize & 1) return false;  //(a copy that rearranges VRAM)
  s64 pitch = s64(p.stride) * bytes, texture = (physical - Memory::VRAMBase) % Memory::VRAMSize;
  s64 width = std::min<u32>(t.width, 512), height = std::min<u32>(t.height, 512);
  if(!pitch || pitch != s64(t.bufferWidth) * bytes) return false;
  if(texture + (height - 1) * pitch + width * bytes > Memory::VRAMSize) return false;  //(all of it in this copy)
  //texel (c, r) is the frame buffer's pixel (column(c), r + down + carry(c)): apart = down rows and along bytes
  s64 apart = texture - s64(p.frameBuffer);  //(both on 16 bytes: a whole number of pixels)
  s64 down = apart >= 0 ? apart / pitch : -((-apart + pitch - 1) / pitch), along = apart - down * pitch;
  auto column = [&](s64 c) { return (along + c * bytes) % pitch / bytes; };
  auto carry = [&](s64 c) { return (along + c * bytes) / pitch; };
  std::vector<Job> jobs;
  for(u32 n = 0; n + 1 < count; n += 2) {
    Job job;
    if(!spriteJob(look, vertices[n], vertices[n + 1], false, job)) continue;
    if(job.firstX > job.lastX || job.firstY > job.lastY) continue;
    if(job.sprite.turned || job.lastX >= s32(p.stride) || jobs.size() == 256) return false;
    if(p.frameBuffer + (s64(job.lastY) * p.stride + job.lastX + 1) * bytes > Memory::VRAMSize) return false;
    jobs.push_back(job);
  }
  //each job's texels whose weights aren't 0: its columns' (each with its pixel column), its rows' (each with its row)
  struct Texel { s64 texel, at; };
  struct Taken { std::vector<Texel> columns, rows; };
  std::vector<Taken> taken(jobs.size());
  for(u32 j = 0; j < jobs.size(); j++) {
    auto& job = jobs[j];
    auto& s = job.sprite;
    for(s32 x = job.firstX; x <= job.lastX; x++) {
      auto a = texelAxis(spriteAxis(s.columnFirst, s.columnStep, s.columnStart, x), t.width, t.clampU, job.linear);
      taken[j].columns.push_back({a.first, x});
      if(job.linear && a.fraction) taken[j].columns.push_back({a.second, x});
    }
    for(s32 y = job.firstY; y <= job.lastY; y++) {
      auto a = texelAxis(spriteAxis(s.rowFirst, s.rowStep, s.rowStart, y), t.height, t.clampV, job.linear);
      taken[j].rows.push_back({a.first, y});
      if(job.linear && a.fraction) taken[j].rows.push_back({a.second, y});
    }
  }
  for(u32 j = 0; j < jobs.size(); j++) {
    auto& job = jobs[j];
    //by carry: the pixel columns its texel columns are, those inside its own area (any; and one left of the pixel
    //that took it)
    struct Carry { s64 carry; std::vector<s64> columns; bool inside = false, left = false; };
    std::vector<Carry> carries;
    for(auto& c : taken[j].columns) {
      s64 k = carry(c.texel), x = column(c.texel);
      auto at = std::find_if(carries.begin(), carries.end(), [&](auto& e) { return e.carry == k; });
      if(at == carries.end()) at = carries.insert(carries.end(), Carry{k, {}, false, false});
      at->columns.push_back(x);
      if(x >= job.firstX && x <= job.lastX) at->inside = true, at->left |= x < c.at;
    }
    std::vector<s64> rows;
    for(auto& r : taken[j].rows) rows.push_back(r.texel);
    std::sort(rows.begin(), rows.end());
    auto any = [](const std::vector<s64>& sorted, s64 low, s64 high) {
      auto at = std::lower_bound(sorted.begin(), sorted.end(), low);
      return at != sorted.end() && *at <= high;
    };
    for(auto& e : carries) std::sort(e.columns.begin(), e.columns.end());
    //an earlier job's area: drawn before any of this job's pixels
    for(u32 i = 0; i < j; i++) {
      auto& before = jobs[i];
      for(auto& e : carries) {
        if(any(e.columns, before.firstX, before.lastX) &&
           any(rows, before.firstY - down - e.carry, before.lastY - down - e.carry)) return false;
      }
    }
    //its own area: a row above the pixel's, or its own row left of it
    for(auto& r : taken[j].rows) {
      for(auto& e : carries) {
        s64 y = r.texel + down + e.carry;
        if(y < job.firstY || y > job.lastY || !e.inside) continue;
        if(y < r.at || (y == r.at && e.left)) return false;
      }
    }
  }
  return true;
}

//Whether a 3D primitive drawing over its own texture (texture.cpp's drawsOver(), by its scissor rectangle) comes out
//the same drawn from a copy of it taken just before it as reading it from memory as it draws: so when no byte any of
//its triangles' pixels may write (in each one's rows and columns, and its depth buffer where it writes depth) is one
//any of them may take a texel from (texelSpan(), each axis's texels put inside the texture as texelAxis() puts them:
//texelRuns()), which drawsOver() tells, given those texels' rows. Its vertices transformed (transformAll()), its
//triangles are those clipTriangle() hands triangle() whole, set up as triangle() sets them up (triangleJob()).
//Looked into only for triangles (a primitive with one cut at the near plane isn't), and a texture in one of VRAM's
//plain copies, laid out in rows (not swizzled nor DXT).
auto GE::readsApart(const Look& look, const Transform& t, const std::vector<Vertex>& vertices, u32 kind, u32 strip,
                    s32 facing) const -> bool {
  auto& tex = look.texture;
  if(kind != Triangles && kind != TriangleStrip && kind != TriangleFan) return false;
  if(tex.swizzled || tex.format >= 8) return false;
  u32 physical = tex.address & 0x1fff'ffff;
  if(physical < Memory::VRAMBase || physical - Memory::VRAMBase >= Memory::VRAMWindow) return false;
  if((physical - Memory::VRAMBase) / Memory::VRAMSize & 1) return false;  //(a copy that rearranges VRAM)
  u32 texture = (physical - Memory::VRAMBase) % Memory::VRAMSize;
  u32 bits = TexelBits[tex.format], pitch = tex.bufferWidth * bits / 8;
  std::vector<Job> jobs;
  bool whole = true;  //every triangle looked into
  auto consider = [&](const Vertex& a, const Vertex& b, const Vertex& c, s32 facing) {
    if(!whole || outOfSight(t.depthClamp, {&a, &b, &c})) return;
    if(a.clip[3] < 0 && b.clip[3] < 0 && c.clip[3] < 0) return;
    auto nearer = [](const Vertex& v) { return v.clip[2] + v.clip[3]; };
    if(nearer(a) < 0 || nearer(b) < 0 || nearer(c) < 0 || jobs.size() == 256) return void(whole = false);
    s64 x[3] = {fixed(a.x), fixed(b.x), fixed(c.x)}, y[3] = {fixed(a.y), fixed(b.y), fixed(c.y)};
    s64 area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);  //(as triangle())
    if(area == 0 || (facing && (area > 0) != (facing > 0))) return;
    Job job{};
    triangleJob(job, look, a, b, c, x, y, area, true);
    if(job.firstX <= job.lastX && job.firstY <= job.lastY) jobs.push_back(job);
  };
  u32 count = vertices.size();
  if(kind == Triangles) {
    for(u32 n = 0; n + 2 < count; n += 3) consider(vertices[n], vertices[n + 1], vertices[n + 2], facing);
  } else if(kind == TriangleStrip) {
    for(u32 first = 0; first < count; first += strip) {
      u32 end = std::min(first + strip, count);
      for(u32 n = first; n + 2 < end; n++) {
        consider(vertices[n], vertices[n + 1], vertices[n + 2], (n - first) & 1 ? -facing : facing);
      }
    }
  } else {
    for(u32 n = 1; n + 1 < count; n++) consider(vertices[0], vertices[n], vertices[n + 1], facing);
  }
  if(!whole) return false;
  //every texel any of them may take, in rectangles of rows by columns, as drawsOver() takes them (offsets in VRAM)
  std::vector<TexelRows> taken;
  for(auto& job : jobs) {
    s32 span[2][2], rows[2][2], columns[2][2];  //(span: rows, then columns)
    if(!texelSpan(job, span[0], span[1])) return false;
    u32 rowRuns = texelRuns(span[0], tex.height, tex.clampV, rows);
    u32 columnRuns = texelRuns(span[1], tex.width, tex.clampU, columns);
    for(u32 r = 0; r < rowRuns; r++) {
      for(u32 c = 0; c < columnRuns; c++) {
        u32 first = texture + rows[r][0] * pitch + columns[c][0] * bits / 8;
        u32 rowBytes = ((columns[c][1] + 1) * bits + 7) / 8 - columns[c][0] * bits / 8;
        u32 count = rows[r][1] - rows[r][0] + 1;
        if(rowBytes > pitch || u64(first) + u64(count - 1) * pitch + rowBytes > Memory::VRAMSize) return false;
        taken.push_back({first, first + (count - 1) * pitch + rowBytes - 1, pitch, rowBytes, count});
      }
    }
  }
  for(auto& job : jobs) {
    for(auto& texels : taken) {
      if(drawsOver(look.pixel, texels, job.firstX, job.firstY, job.lastX, job.lastY)) return false;
    }
  }
  return true;
}

//A sprite's job (rectangle()): false if it covers no area at all (its corners in one row or column of sixteenths).
auto GE::spriteJob(const Look& look, const Vertex& from, const Vertex& to, bool perspective, Job& job) const -> bool {
  auto& pixel = look.pixel;
  s32 x0 = fixed(from.x), y0 = fixed(from.y), x1 = fixed(to.x), y1 = fixed(to.y);
  if(x0 == x1 || y0 == y1) return false;
  s32 left = std::min(x0, x1), right = std::max(x0, x1), top = std::min(y0, y1), bottom = std::max(y0, y1);
  job = {};
  job.kind = Job::Kind::Sprite;
  job.look = &look;
  //The pixels whose middles (eight sixteenths in) are inside, the left and top edges included and the right and
  //bottom ones not, as for triangles; but the left edge reaches a sixteenth further left (measured on a PSP,
  //docs/psp-core.md: a column is drawn while the left edge is at most 9/16 into it).
  job.firstX = std::max(floorDivide(left - 9 + 15, 16), pixel.left);
  job.lastX = std::min(floorDivide(right - 8 - 1, 16), pixel.right);
  job.firstY = std::max(floorDivide(top - 8 + 15, 16), pixel.top);
  job.lastY = std::min(floorDivide(bottom - 8 - 1, 16), pixel.bottom);
  bool turned = (x0 < x1) != (y0 < y1);  //bottom-left and top-right corners: the texture turns a quarter
  if(look.textured) {
    float across = std::abs(turned ? to.v - from.v : to.u - from.u) / ((right - left) / 16.0f);
    job.linear = chooseFilter(commands[TextureFilter], across);
  }
  job.sprite = {};
  auto& s = job.sprite;
  s.z = u32(std::clamp(to.z, 0.0f, 65535.0f));
  s.color = to.color, s.specular = to.specular;
  const Vertex& leftCorner = x0 < x1 ? from : to;
  const Vertex& rightCorner = x0 < x1 ? to : from;
  s.leftFog = fogAmount(rightCorner.fog), s.rightFog = fogAmount(leftCorner.fog);  //the halves' fog (3D only)
  s.middle = left + (right - left) / 2;
  s.turned = turned;
  //In 2D, the coordinate across x runs from one corner's to the other's as x runs from one's sixteenth to the
  //other's (from the left one's, by a step a pixel: shortStep()), and the one down y likewise down y.
  auto axis = [](f64 first, f64 second, s32 start, s32 end, f64& from, f64& step, s32& at) {
    if(start > end) std::swap(first, second), std::swap(start, end);
    from = first, at = start, step = shortStep(16 * (second - first) / f64(end - start));
  };
  axis(turned ? from.v : from.u, turned ? to.v : to.u, x0, x1, s.columnFirst, s.columnStep, s.columnStart);
  axis(turned ? from.u : from.v, turned ? to.u : to.v, y0, y1, s.rowFirst, s.rowStep, s.rowStart);
  //In 3D, the coordinate running across x (u, or v when turned) and its divisor, and the one running down y, over w
  //at the corners by the GE's reciprocal, as triangle() takes them. A corner with no w in front of the camera falls
  //back on 2D's way.
  s.divided = perspective && from.clip[3] > 0 && to.clip[3] > 0;
  const Vertex& topCorner = y0 < y1 ? from : to;
  const Vertex& bottomCorner = y0 < y1 ? to : from;
  s.left = left, s.right = right, s.top = top, s.bottom = bottom;
  if(s.divided) {
    auto over = [](const Vertex& corner, float value) { return cutLowBits(value * geReciprocal(corner.clip[3])); };
    float across[3] = {over(leftCorner, turned ? leftCorner.v : leftCorner.u),
                       over(rightCorner, turned ? rightCorner.v : rightCorner.u), 0};
    float divisor[3] = {over(leftCorner, leftCorner.q), over(rightCorner, rightCorner.q), 0};
    float down[3] = {over(topCorner, turned ? topCorner.u : topCorner.v),
                     over(bottomCorner, turned ? bottomCorner.u : bottomCorner.v), 0};
    s32 a[3], q[3], d[3];
    s.sUnit = quantize15(across, a), s.qUnit = quantize15(divisor, q), s.tUnit = quantize15(down, d);
    s.leftS = a[0], s.rightS = a[1], s.leftQ = q[0], s.rightQ = q[1], s.topT = d[0], s.bottomT = d[1];
  }
  return true;
}

static auto triangleWithTiming(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& a,
                               const GE::Vertex& b, const GE::Vertex& c, s32 facing, bool perspective) -> void {
  placedTriangleWithTiming(ge, look, pt, a, b, c, facing, perspective, {fixed(a.x), fixed(b.x), fixed(c.x)},
                           {fixed(a.y), fixed(b.y), fixed(c.y)});
}

//A triangle. facing: 0 draws it either way round; 1 only if its corners run clockwise on the screen (y down), -1
//only counterclockwise. perspective: 3D, its texture coordinates blended as the perspective has them.
auto GE::triangle(const Look& look, const Vertex& a, const Vertex& b, const Vertex& c, s32 facing,
                  bool perspective) -> void {
  PrimTiming pt{};
  if(pspTiming) pt = primTiming(look);
  triangleWithTiming(*this, look, pt, a, b, c, facing, perspective);
}

static auto placedTriangleWithTiming(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& a,
                                     const GE::Vertex& b, const GE::Vertex& c, s32 facing, bool perspective,
                                     const s64 (&x)[3], const s64 (&y)[3]) -> void {
  s64 area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);  //above 0: clockwise
  if(area == 0) return;
  if(facing && (area > 0) != (facing > 0)) return;
  if(!ge.pspTiming) ge.owe(pixelsInside(x, y, look.pixel));
  else {
    bool mapped = !perspective || (ge.commands[GE::TextureMapMode] & 3) == 0;
    owePlacedTriangle(ge, look, pt, a, b, c, mapped, area, x, y);
  }
  if(ge.hardware) return ge.renderer->triangleAt(a, b, c, x, y);
  if(ge.drawing.recording && !ge.skipping) {  //(set up where the batch keeps it, not copied there: a triangle's is 470 bytes)
    auto& jobs = ge.drawing.batch->jobs;
    ge.triangleJob(jobs.emplace_back(), look, a, b, c, x, y, area, perspective);
    if(!ge.submit(jobs.back())) jobs.pop_back();
    return;
  }
  GE::Job job{};
  ge.triangleJob(job, look, a, b, c, x, y, area, perspective);
  ge.submit(job);
}

//triangle() with its corners' places in sixteenths (x, y) worked out already.
auto GE::placedTriangle(const Look& look, const Vertex& a, const Vertex& b, const Vertex& c, s32 facing,
                        bool perspective, const s64 (&x)[3], const s64 (&y)[3]) -> void {
  PrimTiming pt{};
  if(pspTiming) pt = primTiming(look);
  placedTriangleWithTiming(*this, look, pt, a, b, c, facing, perspective, x, y);
}

//The job of a triangle triangle() draws, set up in job (Job{}, all 0, as it comes): its corners (sixteenths) and area
//(not 0) as triangle() works them out.
auto GE::triangleJob(Job& job, const Look& look, const Vertex& a, const Vertex& b, const Vertex& c, const s64 (&x)[3],
                     const s64 (&y)[3], s64 area, bool perspective) const -> void {
  auto& pixel = look.pixel;
  struct Corner { s64 x, y; const Vertex* vertex; };
  Corner p[3] = {{x[0], y[0], &a}, {x[1], y[1], &b}, {x[2], y[2], &c}};
  if(area < 0) std::swap(p[1], p[2]), area = -area;  //the same corners, turned the way the edges are worked out for
  //(which pixels on its edges it draws: triangleRows(), raster.cpp)
  job.kind = Job::Kind::Triangle;
  job.look = &look;
  auto& r = job.triangle;
  s64 minX = std::min({p[0].x, p[1].x, p[2].x}), maxX = std::max({p[0].x, p[1].x, p[2].x});
  s64 minY = std::min({p[0].y, p[1].y, p[2].y}), maxY = std::max({p[0].y, p[1].y, p[2].y});
  job.firstX = std::max<s32>(floorDivide(s32(minX) - 8 + 15, 16), pixel.left);
  job.lastX = std::min<s32>(floorDivide(s32(maxX) - 8, 16), pixel.right);
  job.firstY = std::max<s32>(floorDivide(s32(minY) - 8 + 15, 16), pixel.top);
  job.lastY = std::min<s32>(floorDivide(s32(maxY) - 8, 16), pixel.bottom);

  r.flat = !(commands[ShadeMode] & 1);
  r.flatColor = c.color, r.flatSpecular = c.specular;  //flat shading: the last vertex's, however the corners turn
  r.shines = a.specular || b.specular || c.specular;
  r.perspective = perspective;
  const Vertex &va = *p[0].vertex, &vb = *p[1].vertex, &vc = *p[2].vertex;
  if(look.textured) {
    float texels = std::abs((vb.u - va.u) * (vc.v - va.v) - (vb.v - va.v) * (vc.u - va.u));
    job.linear = chooseFilter(commands[TextureFilter], std::sqrt(texels / (area / 256.0f)));
  }
  for(u32 k = 0; k < 3; k++) r.x[k] = p[k].x, r.y[k] = p[k].y;
  //Without perspective, texture coordinates are stepped from the leftmost corner (see shortStep): its value, then a
  //step per pixel across and down, from the plane through the three corners.
  s64 dx1 = p[1].x - p[0].x, dy1 = p[1].y - p[0].y, dx2 = p[2].x - p[0].x, dy2 = p[2].y - p[0].y;
  struct Steps { f64 start, across, down; };
  auto stepsFor = [&](f64 first, f64 second, f64 third, f64 last) -> Steps {
    f64 x1 = f64(dx1), y1 = f64(dy1), x2 = f64(dx2), y2 = f64(dy2);
    f64 across = ((second - first) * y2 - (third - first) * y1) / f64(area);
    f64 down = ((third - first) * x1 - (second - first) * x2) / f64(area);
    return {last, shortStep(16 * across), shortStep(16 * down)};
  };
  u32 leftmost = 0;
  for(u32 k : range(1, 3)) {
    if(std::tie(p[k].x, p[k].y) < std::tie(p[leftmost].x, p[leftmost].y)) leftmost = k;
  }
  r.startX = p[leftmost].x, r.startY = p[leftmost].y;
  //Colors, the shine, fog and depth stepped from there (stepped()); fog held to 0-255 at each corner first
  //(fogAmount()), and a depth to 0-65535.
  auto scale = stepScale(area);
  auto steps = [&](auto&& of) {
    s32 value[3] = {s32(of(*p[0].vertex)), s32(of(*p[1].vertex)), s32(of(*p[2].vertex))};
    return steppedDeltas(dx1, dy1, dx2, dy2, scale, value, value[leftmost]);
  };
  //Only those its pixels use (as triangleRows() and triangleFours() choose them); the rest are left 0.
  bool needsZ = pixel.depthRange || (pixel.clear ? pixel.clearDepth : pixel.depthTest);
  if(!r.flat) for(u32 n = 0; n < 4; n++) r.colors[n] = steps([n](const Vertex& v) { return channel(v.color, n); });
  if(!r.flat && r.shines) {
    for(u32 n = 0; n < 3; n++) r.shine[n] = steps([n](const Vertex& v) { return channel(v.specular, n); });
  }
  if(pixel.fog) r.fog = steps([](const Vertex& v) { return fogAmount(v.fog); });
  if(needsZ) {
    r.depth = steps([](const Vertex& v) { return v.z > 0 ? u32(std::min(v.z, 65535.0f)) : 0u; });  //(not a number: 0)
  }
  //In 3D, each corner takes s = float24(u * R(w)), t = float24(v * R(w)) and q = float24(q * R(w)), where its own
  //q is 1 but with the texture matrix's (TEXTURE_MAP_MODE 1: the divide by q the blend had before, carried over, not
  //measured). Every other way q is then R(w) itself: it has 16 significant bits at most (but where it's a denormal,
  //for w of 2^126 or more), which the cut keeps. s, t and q then become 15-bit integers on the largest exponent among
  //the three of each, and are stepped from the same corner as the colors (part 60). A pixel's coordinate is the
  //floored step times R of the floored q.
  if(look.textured && perspective) {
    float qs[3], ss[3], ts[3];
    for(u32 k = 0; k < 3; k++) {
      auto& v = *p[k].vertex;
      float reciprocal = geReciprocal(v.clip[3]);
      qs[k] = cutLowBits(v.q * reciprocal);
      ss[k] = cutLowBits(v.u * reciprocal);
      ts[k] = cutLowBits(v.v * reciprocal);
    }
    s32 si[3], ti[3], qi[3];
    r.sUnit = quantize15(ss, si), r.tUnit = quantize15(ts, ti), r.qUnit = quantize15(qs, qi);
    r.texS = steppedDeltas(dx1, dy1, dx2, dy2, scale, si, si[leftmost]);
    r.texT = steppedDeltas(dx1, dy1, dx2, dy2, scale, ti, ti[leftmost]);
    r.texQ = steppedDeltas(dx1, dy1, dx2, dy2, scale, qi, qi[leftmost]);
  }
  if(look.textured && !perspective) {
    const Vertex& start = *p[leftmost].vertex;
    auto u = stepsFor(va.u, vb.u, vc.u, start.u), v = stepsFor(va.v, vb.v, vc.v, start.v);
    r.uStart = u.start, r.uAcross = u.across, r.uDown = u.down;
    r.vStart = v.start, r.vAcross = v.across, r.vDown = v.down;
  }
}

static auto pointWithTiming(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& at) -> void {
  auto& pixel = look.pixel;
  s32 x = fixed(at.x) >> 4, y = fixed(at.y) >> 4;
  if(x < pixel.left || x > pixel.right || y < pixel.top || y > pixel.bottom) return;
  if(!ge.pspTiming) ge.owe(1);
  else ge.owePrimitive(pt, 1, 1, 1, 1, {}, 2);
  if(ge.hardware) return ge.renderer->point(at);
  GE::Job job{};
  job.kind = GE::Job::Kind::Point;
  job.look = &look;
  job.firstX = job.lastX = x, job.firstY = job.lastY = y;
  if(look.textured) job.linear = chooseFilter(ge.commands[GE::TextureFilter], 1.0f);
  job.point = {x, y, u32(std::clamp(at.z, 0.0f, 65535.0f)), at.color, at.specular, fogAmount(at.fog), at.u, at.v};
  ge.submit(job);
}

auto GE::point(const Look& look, const Vertex& at) -> void {
  PrimTiming pt{};
  if(pspTiming) pt = primTiming(look);
  pointWithTiming(*this, look, pt, at);
}

//Whether the line from (ax, ay) to (bx, by) leaves the diamond around (x, y), all in sixteenths: it meets the diamond
//and doesn't end inside it. Turned 45 degrees the diamond is a square, u = dx + dy and v = dx - dy (dx and dy from
//its middle) each from -8 to 8, of whose edges all count as inside but u = 8 (the diamond's bottom-right edge, with
//its bottom and right corners). The line's points are a + t (b - a) for t from 0 to 1; each edge keeps t on one side
//of a fraction, and the line meets the diamond if some t is left. Exact: the numbers are whole, and fractions are
//compared by multiplying out (positions are held to the GE's range, so the products fit in 64 bits).
static auto leavesDiamond(s64 ax, s64 ay, s64 bx, s64 by, s64 x, s64 y) -> bool {
  s64 ua = ax - x + (ay - y), va = ax - x - (ay - y), ub = bx - x + (by - y), vb = bx - x - (by - y);
  if(ub >= -8 && ub < 8 && vb >= -8 && vb <= 8) return false;  //it ends inside
  struct Limit { s64 n, d; bool open; };  //t at n / d (d above 0), the limit itself left out if open
  Limit low{0, 1, false}, high{1, 1, false};
  auto below = [](const Limit& p, const Limit& q) { return p.n * q.d < q.n * p.d; };
  //from + t * step at least limit (or at most it; open: and not equal to it)
  auto keep = [&](s64 from, s64 step, s64 limit, bool atLeast, bool open) -> bool {
    if(step == 0) return atLeast ? (open ? from > limit : from >= limit) : (open ? from < limit : from <= limit);
    Limit at = step > 0 ? Limit{limit - from, step, open} : Limit{from - limit, -step, open};
    if((step > 0) == atLeast) {  //a limit from below
      if(below(low, at) || (!below(at, low) && open)) low = at;
    } else {
      if(below(at, high) || (!below(high, at) && open)) high = at;
    }
    return true;
  };
  if(!keep(ua, ub - ua, -8, true, false) || !keep(ua, ub - ua, 8, false, true)) return false;
  if(!keep(va, vb - va, -8, true, false) || !keep(va, vb - va, 8, false, false)) return false;
  if(below(low, high)) return true;
  return !below(high, low) && !low.open && !high.open;
}

//A line, a pixel wide. Which pixels it lights is the "diamond exit" rule of OpenGL and Direct3D (pspautotests'
//gpu/exact/lines names it the PSP's), fitted to every picture of lines pspautotests recorded on a PSP
//(gpu/primitives/lines, linestrip and indices), and otherwise unmeasured (tools/psp-measure's round 4 records it):
//  - Each pixel has a diamond around its middle: the points less than half a pixel from it, the distance across
//    and the distance down added. A line lights the pixels whose diamonds it leaves: those it meets and doesn't end
//    in. So a line a whole pixel long lights one pixel, the first along it and not the last, and in a strip the
//    pixel holding the point where two lines meet is lit once, by the second.
//  - Of a diamond's edge, its top and left corners count as inside it, with all of its edges but the bottom-right
//    one: a level line along the boundary between two rows lights the row below it, and an upright one between two
//    columns the column right of it, as the PSP drew them (a line from (14, 10) to (16, 10) lights (14, 10) and
//    (15, 10), one from (24, 10) to (22, 10) lights (22, 10) and (23, 10)).
//  - Along its longer axis (x for a line as wide as tall), it lights one pixel in each column whose diamond it
//    passes through: the one in the row it crosses the column's middle in. Near its ends, a column's pixel is lit
//    only if the line leaves its diamond (leavesDiamond()).
//Colors, depth, fog and texture coordinates are blended along it as at the point where it crosses the pixel's
//middle column (its middle row, along y), held to its ends; with flat shading it takes its second vertex's color;
//in 2D, texture coordinates are stepped from the left (top) end, as for sprites and triangles (shortStep()).
//pspautotests' gpu/exact/lines checks lines by CRCs of whole pictures, which this rule doesn't meet: the PSP's rule
//differs somewhere it doesn't say. Anti-aliased lines (ANTI_ALIAS_ENABLE) light the same pixels, each with its
//coverage for its alpha (raster.cpp's linePixels()).
static auto lineWithTiming(GE& ge, const GE::Look& look, const GE::PrimTiming& pt, const GE::Vertex& from,
                           const GE::Vertex& to, bool perspective) -> void {
  auto& pixel = look.pixel;
  s64 x0 = fixed(from.x), y0 = fixed(from.y), x1 = fixed(to.x), y1 = fixed(to.y);
  if(x0 == x1 && y0 == y1) return;  //(it leaves no diamond)
  //With x and y swapped, the diamond's rule reads the same (its top and left corners swap, and its bottom-left and
  //top-right edges, all of which count), so a steep line is worked out as a shallow one turned.
  bool steep = std::abs(y1 - y0) > std::abs(x1 - x0);
  if(steep) std::swap(x0, y0), std::swap(x1, y1);
  s64 along = x1 - x0, rise = y1 - y0;
  auto acrossAt = [&](s64 column) {  //the row in which the line crosses the column's middle
    s64 n = y0 * along + rise * (column * 16 + 8 - x0), d = along * 16;
    return d > 0 ? floorDivide64(n, d) : floorDivide64(-n, -d);
  };
  //The columns whose diamonds it may meet; it lights those whose diamonds lie wholly between its ends, corners
  //and all, and of the rest those whose diamonds it leaves. Those it lights follow one after another.
  s64 left = std::min(x0, x1), right = std::max(x0, x1);
  s64 first = floorDivide64(left - 1, 16), last = floorDivide64(right, 16);
  auto lights = [&](s64 column) {
    s64 middle = column * 16 + 8;
    if(left < middle - 8 && middle + 8 < right) return true;
    return leavesDiamond(x0, y0, x1, y1, middle, acrossAt(column) * 16 + 8);
  };
  while(first <= last && !lights(first)) first++;
  while(last >= first && !lights(last)) last--;
  if(first > last) return;
  //What it lights inside the scissor rectangle, for the GE's time: of its columns there, those whose rows are there
  //too. Its rows go one way along it, so those follow one after another, from the first column not short of the
  //rectangle's rows to the first past them.
  s64 lowEdge = steep ? pixel.top : pixel.left, highEdge = steep ? pixel.bottom : pixel.right;
  s64 lowAcross = steep ? pixel.left : pixel.top, highAcross = steep ? pixel.right : pixel.bottom;
  bool rising = (rise < 0) == (along < 0);
  auto search = [](s64 from, s64 to, auto holds) {  //the first column of from-to where holds() does, else to + 1
    to++;
    while(from < to) {
      s64 middle = from + (to - from) / 2;
      if(holds(middle)) to = middle;
      else from = middle + 1;
    }
    return from;
  };
  s64 low = std::max(first, lowEdge), high = std::min(last, highEdge);
  s64 start = search(low, high, [&](s64 column) {
    s64 row = acrossAt(column);
    return rising ? row >= lowAcross : row <= highAcross;
  });
  s64 end = search(start, high, [&](s64 column) {
    s64 row = acrossAt(column);
    return rising ? row > highAcross : row < lowAcross;
  });
  s64 lit = std::max<s64>(0, end - start);  //(its pixels inside: a column, or a row when steep, apiece)
  if(!ge.pspTiming) ge.owe(u64(lit));
  else ge.owePrimitive(pt, u64(lit), steep ? lit : 1, steep ? 1 : lit, 1, {}, 3);
  GE::Job job{};
  job.kind = GE::Job::Kind::Line;
  job.look = &look;
  job.line = {};
  auto& l = job.line;
  const GE::Vertex* ends[2] = {&from, &to};
  if(along < 0) std::swap(x0, x1), std::swap(y0, y1), std::swap(ends[0], ends[1]), along = -along, rise = -rise;
  l.x[0] = x0, l.x[1] = x1, l.y[0] = y0, l.y[1] = y1, l.along = along, l.rise = rise;
  l.steep = steep;
  l.smooth = (ge.commands[GE::AntiAliasEnable] & 1) && !pixel.clear;
  l.slope = rise * 65536 / along;  //(C++'s division cuts toward zero)
  l.first = s32(first), l.last = s32(last);
  s64 acrossFirst = acrossAt(first), acrossLast = acrossAt(last);
  s32 lowest = s32(std::min(acrossFirst, acrossLast)), highest = s32(std::max(acrossFirst, acrossLast));
  s32 firstX = steep ? lowest : l.first, lastX = steep ? highest : l.last;
  s32 firstY = steep ? l.first : lowest, lastY = steep ? l.last : highest;
  job.firstX = std::max(firstX, pixel.left), job.lastX = std::min(lastX, pixel.right);
  job.firstY = std::max(firstY, pixel.top), job.lastY = std::min(lastY, pixel.bottom);

  l.flat = !(ge.commands[GE::ShadeMode] & 1);
  l.flatColor = to.color, l.flatSpecular = to.specular;  //flat shading: the second vertex's
  l.shines = from.specular || to.specular;
  l.perspective = perspective;
  for(u32 k = 0; k < 2; k++) {
    auto& v = *ends[k];
    l.color[k] = v.color, l.specular[k] = v.specular;
    l.z[k] = v.z, l.u[k] = v.u, l.v[k] = v.v, l.q[k] = v.q, l.w[k] = v.clip[3];
    l.fog[k] = float(fogAmount(v.fog));  //0-255 at each end, then blended
  }
  if(look.textured) {
    float du = l.u[1] - l.u[0], dv = l.v[1] - l.v[0];
    job.linear = chooseFilter(ge.commands[GE::TextureFilter], std::sqrt(du * du + dv * dv) / (along / 16.0f));
    if(!perspective) {
      l.uStep = shortStep(16 * (f64(l.u[1]) - f64(l.u[0])) / f64(along));
      l.vStep = shortStep(16 * (f64(l.v[1]) - f64(l.v[0])) / f64(along));
    }
  }
  if(ge.hardware) {  //(the pixels it lights, each the hardware renderer's to draw as a square)
    if(job.firstX > job.lastX || job.firstY > job.lastY) return;
    ge.linePixels(job, job.firstY, job.lastY, ge.hardwareLine);
    return ge.renderer->line(job, ge.hardwareLine);
  }
  ge.submit(job);
}

auto GE::line(const Look& look, const Vertex& from, const Vertex& to, bool perspective) -> void {
  PrimTiming pt{};
  if(pspTiming) pt = primTiming(look);
  lineWithTiming(*this, look, pt, from, to, perspective);
}

//BOUNDING_BOX: whether the count vertices at the vertex address (or by the indices at the index address), the corners
//of a box around what follows in the list, are out of sight, for BJUMP to skip it (pspsdk's sceGuBeginObject and
//sceGuEndObject). As pspautotests' gpu/bounding programs recorded on a PSP (count, planes, viewport and vertexaddr,
//every case):
//  - Each vertex goes through the matrices and onto the screen as one drawn would (its distance from 2048 cut to the
//    sixteenth), its position held to the GE's 4096 pixels. Across, it's in sight from a pixel left of the left edge
//    of the scissor rectangle and drawing region to their right edge (one past their last column: the edges in
//    pixels, so a pixel's width past their last pixel's left edge); likewise down. With DEPTH_CLIP_ENABLE, its z
//    must also be between -w and w; without it, depth doesn't count, nor do MIN_Z and MAX_Z.
//  - The vertices are read as PRIM reads them, and the vertex (or index) address moves on past them the same way.
//  - No vertices (the count is 16 bits) are out of sight. Of more than 256, only those from 512 before the end to
//    256 before it count: every case of count's fits that, for a reason it doesn't show.
//Unmeasured: corners out of sight past different edges, which could be a box around the camera, so the box is taken
//to be out of sight only with every vertex past the same edge; vertices behind the camera (taken where dividing by
//w puts them); and through mode (positions taken as drawn: a vertex in sight was recorded in sight).
auto GE::boundingBox(u32 count) -> bool {
  auto format = vertexFormat();
  readVertices(count, format);
  if(!count) return true;
  enum : u32 { Left = 1, Right = 2, Top = 4, Bottom = 8, Near = 16, Far = 32 };
  auto pixel = pixelState();
  s64 left = (pixel.left - 1) * 16, right = (pixel.right + 1) * 16;
  s64 top = (pixel.top - 1) * 16, bottom = (pixel.bottom + 1) * 16;
  Transform& t = format.through ? keptTransform.transform : transformKept(format.weightFormat != 0);
  if(!format.through) t.weights = format.weightFormat ? format.weights : 0;
  //(on the screen in sixteenths, held to it: something not a number at its left or top edge)
  auto screen = [](float position) -> s64 {
    f64 cut = 32768 + std::trunc((f64(position) - 2048) * 16);
    return cut >= 0 ? s64(std::min(cut, 65535.0)) : 0;
  };
  u32 past = ~0u;  //the edges every vertex so far is past
  u32 from = count > 512 ? count - 512 : 0, to = count > 256 ? count - 256 : count;
  for(u32 n = from; n < to; n++) {
    auto& vertex = primitiveVertices[n];
    s64 x, y;
    u32 edges = 0;
    if(format.through) {
      x = fixed(vertex.x), y = fixed(vertex.y);
    } else {
      float clip[4];
      clipPosition(vertex, t, clip);
      float w = clip[3];
      x = screen(clip[0] * t.scale[0] / w + t.center[0]) - s64(t.offsetX);
      y = screen(clip[1] * t.scale[1] / w + t.center[1]) - s64(t.offsetY);
      if(t.depthClamp && clip[2] < -w) edges |= Near;
      if(t.depthClamp && clip[2] > w) edges |= Far;
    }
    if(x < left) edges |= Left;
    if(x > right) edges |= Right;
    if(y < top) edges |= Top;
    if(y > bottom) edges |= Bottom;
    past &= edges;
  }
  return past != 0;
}

//One sprite or triangle drawn by itself, with these settings and the commands' texture function: how the tests
//draw a single one (primitive() sets up one Look for all of its own).
auto GE::rectangle(PixelState& pixel, Sampler* texture, const Vertex& from, const Vertex& to, bool perspective)
  -> void {
  Look look = lookFor(pixel, texture);
  rectangle(look, from, to, perspective);
}

auto GE::triangle(PixelState& pixel, Sampler* texture, const Vertex& a, const Vertex& b, const Vertex& c,
                  s32 facing, bool perspective) -> void {
  Look look = lookFor(pixel, texture);
  triangle(look, a, b, c, facing, perspective);
}
