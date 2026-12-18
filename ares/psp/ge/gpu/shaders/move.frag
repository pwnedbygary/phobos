//A frame buffer's pixels moved from one target into another whose rows are the same bytes (docs/psp-gpu-renderers.md,
//"Owned until needed"): what putting them back in memory and filling the other from memory would leave there, done
//on the GPU. The source's rectangle comes as two full-resolution pictures, each PSP pixel scale x scale of them: the
//colors, and the stencils (all the source's rows). Each of the target's pixels at each of its subpixels is the
//source's at its bytes (its rows may be another number of bytes than the target's: the same memory as frame buffers
//of two widths), at the source pixel's own subpixel (g / scale pixel, g % scale subpixel: the same at scale 1, the
//middle subpixel scale / 2 where a PSP pixel is narrowed to one for memory and for 1x read backs): where it's the
//rectangle's, narrowed to the source's format as memory keeps it (the stencil its alpha), the bytes taken as the
//target's format, and widened as a fill widens them (gpu.cpp's narrowTarget() and widenTarget()). Elsewhere the
//target's pixel stays as it is.
//
//The colors are written as they are; the stencil, which a shader can't write, a bit at a time as copy.frag does, or
//with them where the GPU lets a shader give the stencil's value (EXPORT: VK_EXT_shader_stencil_export).
//
//Built again to put the source's pixels into the target's depth instead, as its depth filled from memory after a
//finish would have them (DEPTH: gpu.cpp's moveIntoDepth()): each of the target's pixels is its depth buffer's depth at
//the same place, whose two bytes, in the order the copy of VRAM its format keeps its depth in has them (memory.cpp's
//vramOffset(): the fourth for 8888, else the second), are the source's pixel's there, or half of an 8888 one's, where
//they're the rectangle's and among the bytes from low to high (the pages the source owns). Elsewhere the depth stays
//as it is.
#if defined(EXPORT)
#extension GL_ARB_shader_stencil_export : require
#endif

layout(constant_id = 0) const uint MODE = 0u;  //0 the colors (EXPORT: and the stencil), 1 a bit of the stencil

layout(push_constant) uniform Push {
  ivec2 origin;          //where the target's rectangle starts, in its own pixels
  uint scale;            //the targets' resolution
  uint bit;              //MODE 1: the stencil's bit
  uint formats;          //the source's GE format, and in bits 8-15 the target's
  int delta;             //the target's rectangle's first pixel's byte, from the source's first (DEPTH: its depth's
                         //byte in VRAM, as the copy shows it)
  uint rowBytes;         //the bytes of a row of the target's (DEPTH: of its depth buffer's)
  uint sourceRowBytes;   //and of the source's
  ivec4 box;             //the source's rectangle (left, top, right, bottom in its pixels), whose pictures these are
  uint reciprocal;       //ceil(65536 / scale), for exact division of coordinates below 65536
  uint rowMagic;         //ceil(2^32 / sourceRowBytes), the high 32 bits of offset times it
#if defined(DEPTH)
  uint address;          //the source's first byte in VRAM
  uint low, high;        //the bytes of VRAM its pixels are taken from (inclusive)
#endif
} push;

layout(set = 0, binding = 0) uniform sampler2D colors;
layout(set = 0, binding = 1) uniform usampler2D stencils;

layout(location = 0) out vec4 outColor;

//The source's pixel (the rectangle's column and row) at subpixel sub, as memory keeps it
uint narrowed(int column, int row, ivec2 sub) {
  ivec2 p = ivec2(column, row) * int(push.scale) + sub;
  uvec4 c = uvec4(texelFetch(colors, p, 0) * 255.0 + 0.5);
  uint s = texelFetch(stencils, p, 0).r;
  uint format = push.formats & 255u;
  if(format == 0u) return c.r >> 3 | c.g >> 2 << 5 | c.b >> 3 << 11;
  if(format == 1u) return c.r >> 3 | c.g >> 3 << 5 | c.b >> 3 << 10 | s >> 7 << 15;
  if(format == 2u) return c.r >> 4 | c.g >> 4 << 4 | c.b >> 4 << 8 | s >> 4 << 12;
  return c.r | c.g << 8 | c.b << 16 | s << 24;
}

uint widened(uint value, uint bits) { return value << (8u - bits) | value >> (2u * bits - 8u); }

//(the high 32 bits of a * b, in 16-bit pieces)
uint highMultiply(uint a, uint b) {
  uint aLow = a & 0xffffu, aHigh = a >> 16, bLow = b & 0xffffu, bHigh = b >> 16;
  uint low = aLow * bLow;
  uint crossLow = aLow * bHigh, crossHigh = aHigh * bLow;
  uint mid = (low >> 16) + (crossLow & 0xffffu) + (crossHigh & 0xffffu);
  return aHigh * bHigh + (crossLow >> 16) + (crossHigh >> 16) + (mid >> 16);
}

void main() {
  ivec2 g = ivec2(gl_FragCoord.xy - vec2(push.origin));
  ivec2 at = ivec2(int(uint(g.x) * push.reciprocal >> 16), int(uint(g.y) * push.reciprocal >> 16));
  ivec2 sub = g - at * int(push.scale);
  uint from = push.formats & 255u, to = push.formats >> 8;
  int bytes = to == 3u ? 4 : 2, sourceBytes = from == 3u ? 4 : 2;
#if defined(DEPTH)
  //(the depth's bytes, as the copy shows them, where VRAM keeps them: each 32-byte piece moved whole in its 16 KiB)
  uint seen = (uint(push.delta) + uint(at.y) * push.rowBytes + uint(at.x) * 2u) & 0x1fffffu;
  if(to == 3u) seen = (seen & ~0x3e0u) | (seen >> 9 & 1u) << 5 | (seen >> 5 & 15u) << 6;
  uint kept = seen ^ 0x2040u;
  if(kept < push.low || kept > push.high || kept < push.address) discard;
  int offset = int(kept - push.address);
#else
  //(the source's row and column at the pixel's bytes: an 8888 pixel is two of a 16-bit source's, a 16-bit one half
  //of an 8888 source's)
  int offset = push.delta + at.y * int(push.rowBytes) + at.x * bytes;
  if(offset < 0) discard;
#endif
  uint offsetU = uint(offset), sourceRow = push.sourceRowBytes;
  uint rowU = sourceRow > 1u ? highMultiply(offsetU, push.rowMagic) : offsetU;
  if(rowU * sourceRow > offsetU) rowU--;
  int row = int(rowU), inRow = offset - int(rowU * sourceRow);
  int column = inRow >> (sourceBytes == 4 ? 2 : 1);
  if(column < push.box.x || column > push.box.z || row < push.box.y || row > push.box.w) discard;
  column -= push.box.x, row -= push.box.y;
#if defined(DEPTH)
  uint depth = narrowed(column, row, sub);
  if(sourceBytes == 4) depth = depth >> uint(inRow & 2) * 8u & 0xffffu;  //(half of one)
  gl_FragDepth = float(depth) * (1.0 / 65536.0);                          //(as draw.frag's DEPTHS has them)
#else
  uint p;
  if(bytes == sourceBytes) p = narrowed(column, row, sub);                                 //(a pixel for a pixel)
  else if(bytes == 4) p = narrowed(column, row, sub) | narrowed(column + 1, row, sub) << 16; //(two for one)
  else p = narrowed(column, row, sub) >> uint(inRow & 2) * 8u & 0xffffu;                    //(half of one)
  uvec4 c;
  if(to == 0u) c = uvec4(widened(p & 31u, 5u), widened(p >> 5 & 63u, 6u), widened(p >> 11 & 31u, 5u), 0u);
  else if(to == 1u) c = uvec4(widened(p & 31u, 5u), widened(p >> 5 & 31u, 5u), widened(p >> 10 & 31u, 5u),
                              p >> 15 != 0u ? 255u : 0u);
  else if(to == 2u) c = uvec4(widened(p & 15u, 4u), widened(p >> 4 & 15u, 4u), widened(p >> 8 & 15u, 4u),
                              widened(p >> 12, 4u));
  else c = uvec4(p & 255u, p >> 8 & 255u, p >> 16 & 255u, p >> 24);
  outColor = vec4(c) / 255.0;
  if(MODE == 1u && (c.a & push.bit) == 0u) discard;
#if defined(EXPORT)
  gl_FragStencilRefARB = int(c.a);
#endif
#endif
}
