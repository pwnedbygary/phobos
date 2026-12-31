// [Phobos] Clamp RDP Scissor to VI — pure policy header (no ares/nall/Vulkan
// dependencies, so the host test suite compiles it standalone).
//
// Some ROM hacks (e.g. F-Zero ZX Overdrive) issue RDP SET_SCISSOR commands
// whose Y range exceeds the VI's active scanout, overflowing the game's own
// Z/color buffer layout. When the user opts in, Vulkan::render() clamps the
// scissor's Yhi to the VI-derived cap below before enqueueing the command.
//
// SET_SCISSOR word layout as consumed by parallel-RDP (op_set_scissor):
//   w0 (first word):  [unused:31-30][opcode:29-24][Xlo:23-12][Ylo:11-0]
//   w1 (second word): [unused:31-26][field:25][odd:24][Xhi:23-12][Yhi:11-0]

#pragma once

#include <algorithm>
#include <cstdint>

namespace ares::Nintendo64 {

struct ScissorClampViState {
  bool isNtsc = true;
  uint32_t colorDepth = 0;
  uint32_t width = 0;
  uint32_t vstart = 0;
  uint32_t vend = 0;
  uint32_t yscale = 0;
  bool serrate = false;
  uint32_t colorImageWidth = 0;
};

// Cap for SET_SCISSOR Yhi in RDP pixels (4x the VI's active line count), or 0
// when the clamp must not apply: VI inactive (colorDepth < 2), no VI width,
// no vertical scale, or the last SET_COLOR_IMAGE targeted an offscreen RTT
// whose width differs from the VI's (colorImageWidth == 0 means "no
// SET_COLOR_IMAGE seen yet" and is allowed through).
inline constexpr auto computeViScissorYhiCap(const ScissorClampViState& vi) -> uint32_t {
  if(!(vi.colorDepth >= 2u && vi.width > 0u && vi.yscale > 0u &&
       (vi.colorImageWidth == 0u || vi.colorImageWidth == vi.width))) {
    return 0u;
  }

  uint32_t nominalLines = vi.isNtsc ? 240u : 288u;
  if(vi.serrate || vi.yscale > 1024u) nominalLines *= 2u;

  const uint32_t vscanStop = vi.isNtsc ? 514u : 620u;
  const uint32_t vend = (vi.vend < vi.vstart) ? vscanStop : vi.vend;

  uint32_t activeLines = nominalLines;
  if(vend > vi.vstart) {
    // VI vertical scale is 11.11 fixed point: lines = yscale * (vend - vstart) / 2048,
    // rounded up. 64-bit product so synthetic/extreme inputs cannot overflow.
    const uint64_t computed =
        (static_cast<uint64_t>(vi.yscale) * static_cast<uint64_t>(vend - vi.vstart) + 2047u) >> 11;
    if(computed > activeLines) {
      activeLines = static_cast<uint32_t>(std::min<uint64_t>(computed, 1023u));
    }
  }

  return std::min<uint32_t>(activeLines * 4u, 4095u);
}

// Clamp one SET_SCISSOR command's two words to capYhi. w0 is the first word
// (Ylo in bits 11-0), w1 the second (Yhi in bits 11-0); opcode, Xlo, Xhi,
// field and odd bits are preserved. Returns false (words untouched, bit-
// identical) when no clamp is needed. Degenerate Ylo > capYhi is folded to
// capYhi so the scissor stays empty-but-ordered (Ylo <= Yhi), never inverted.
inline constexpr auto clampSetScissorWords(uint32_t& w0, uint32_t& w1, uint32_t capYhi) -> bool {
  const uint32_t origYlo = w0 & 0xfffu;
  const uint32_t origYhi = w1 & 0xfffu;
  if(capYhi == 0u || origYhi <= capYhi) return false;

  const uint32_t newYhi = capYhi;
  const uint32_t newYlo = (origYlo > capYhi) ? capYhi : origYlo;

  w0 = (w0 & ~0xfffu) | newYlo;
  w1 = (w1 & ~0xfffu) | newYhi;
  return true;
}

}
