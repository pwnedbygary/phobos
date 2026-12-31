// tests/n64-scissor-clamp: Clamp RDP Scissor to VI policy (rdp/scissor_clamp.hpp):
// the VI-derived Yhi cap for NTSC/PAL progressive/interlace/hi-res modes, the
// gating rules (VI inactive, no width/scale, offscreen RTT width mismatch), and
// the SET_SCISSOR word clamping (including the F-Zero ZX Overdrive overflow and
// vanilla F-Zero X no-ops, degenerate/boundary scissors and bit preservation).
#include "scissor_clamp.hpp"

#include <cstdint>
#include <cstdio>

namespace {

using ares::Nintendo64::ScissorClampViState;
using ares::Nintendo64::clampSetScissorWords;
using ares::Nintendo64::computeViScissorYhiCap;

int checks = 0;
int failures = 0;

auto check(bool passed, const char* what, int line) -> void {
  checks++;
  if(passed) return;
  failures++;
  std::printf("n64-scissor-clamp.cpp:%d: %s\n", line, what);
}

#define CHECK(condition) check((condition), #condition, __LINE__)

// SET_SCISSOR opcode word prefix (bits 29-24 = 0x2d).
constexpr uint32_t scissorOpcode = 0x2du << 24;

auto viState(bool isNtsc, uint32_t colorDepth, uint32_t width, uint32_t vstart,
             uint32_t vend, uint32_t yscale, bool serrate, uint32_t colorImageWidth)
    -> ScissorClampViState {
  ScissorClampViState state;
  state.isNtsc = isNtsc;
  state.colorDepth = colorDepth;
  state.width = width;
  state.vstart = vstart;
  state.vend = vend;
  state.yscale = yscale;
  state.serrate = serrate;
  state.colorImageWidth = colorImageWidth;
  return state;
}

// The VI's active scanout height in RDP pixels (4x lines) per mode.
auto capComputations() -> void {
  // NTSC 240p with libultra's 237-line overscan window: the computed window
  // (238 lines) is below the nominal 240, so the cap stays 240*4 = 960.
  CHECK(computeViScissorYhiCap(viState(true, 2, 320, 37, 511, 1024, false, 320)) == 960u);

  // NTSC 480i: serrate doubles the nominal window to 480 lines -> 1920.
  CHECK(computeViScissorYhiCap(viState(true, 2, 640, 37, 511, 1024, true, 640)) == 1920u);

  // NTSC hi-res (yscale > 1024 doubles the nominal window as well) -> 1920.
  CHECK(computeViScissorYhiCap(viState(true, 2, 640, 37, 511, 2048, false, 640)) == 1920u);

  // PAL 288p: 288*4 = 1152 (computed window 288 does not exceed nominal).
  CHECK(computeViScissorYhiCap(viState(false, 2, 320, 0, 576, 1024, false, 320)) == 1152u);

  // PAL 576i: serrate -> 576*4 = 2304.
  CHECK(computeViScissorYhiCap(viState(false, 2, 640, 0, 1023, 1024, true, 640)) == 2304u);

  // A computed window taller than nominal replaces it (948 lines -> 3792).
  CHECK(computeViScissorYhiCap(viState(true, 2, 320, 37, 511, 4095, false, 320)) == 3792u);

  // Extreme windows clamp activeLines at 1023 -> 4092 (the 4095 cap is the
  // outer bound; 1023*4 is the largest reachable value).
  CHECK(computeViScissorYhiCap(viState(true, 2, 320, 0, 1023, 4095, false, 320)) == 4092u);

  // 64-bit intermediate: (2^32-1)^2 + 2047 >> 11 overflows 32 bits; a wrapped
  // 32-bit product would yield 960 instead of the clamped 4092.
  CHECK(computeViScissorYhiCap(viState(true, 2, 320, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, false, 320)) == 4092u);

  // vend < vstart falls back to the region's vscan stop (NTSC 514, PAL 620).
  CHECK(computeViScissorYhiCap(viState(true, 2, 320, 500, 100, 1024, false, 320)) == 960u);
  CHECK(computeViScissorYhiCap(viState(false, 2, 320, 600, 10, 1024, false, 320)) == 1152u);
}

auto gating() -> void {
  // VI inactive / no color depth.
  CHECK(computeViScissorYhiCap(viState(true, 1, 320, 37, 511, 1024, false, 320)) == 0u);
  CHECK(computeViScissorYhiCap(viState(true, 0, 320, 37, 511, 1024, false, 0u)) == 0u);
  // No VI width, no vertical scale.
  CHECK(computeViScissorYhiCap(viState(true, 2, 0, 37, 511, 1024, false, 0u)) == 0u);
  CHECK(computeViScissorYhiCap(viState(true, 2, 320, 37, 511, 0, false, 320)) == 0u);
  // Offscreen RTT whose width differs from the VI's: leave it alone.
  CHECK(computeViScissorYhiCap(viState(true, 2, 320, 37, 511, 1024, false, 512)) == 0u);
  CHECK(computeViScissorYhiCap(viState(true, 2, 320, 37, 511, 1024, false, 1024)) == 0u);
  // colorImageWidth == 0 ("no SET_COLOR_IMAGE seen yet") is allowed through.
  CHECK(computeViScissorYhiCap(viState(true, 2, 320, 37, 511, 1024, false, 0u)) == 960u);
  // Matching color-image width passes the gate.
  CHECK(computeViScissorYhiCap(viState(true, 2, 320, 37, 511, 1024, false, 320)) == 960u);
}

auto wordClamping() -> void {
  // F-Zero ZX Overdrive's overflowing scissor: x=0..1280, y=0..1024 clamps to
  // y=0..960 with opcode, Xlo, Xhi, field and odd bits preserved.
  {
    uint32_t w0 = scissorOpcode | (0u << 12) | 0u;
    uint32_t w1 = (0u << 25) | (0u << 24) | (1280u << 12) | 1024u;
    CHECK(clampSetScissorWords(w0, w1, 960u));
    CHECK(w0 == scissorOpcode);
    CHECK(w1 == ((1280u << 12) | 960u));
  }

  // End-to-end: the cap computed from the VI state clamps the same word pair.
  {
    const uint32_t cap = computeViScissorYhiCap(viState(true, 2, 320, 37, 511, 1024, false, 320));
    CHECK(cap == 960u);
    uint32_t w0 = scissorOpcode | 0u;
    uint32_t w1 = (1280u << 12) | 1024u;
    CHECK(clampSetScissorWords(w0, w1, cap));
    CHECK((w0 & 0xfff) == 0u);
    CHECK((w1 & 0xfff) == 960u);
  }

  // Vanilla F-Zero X fits inside the cap: untouched, and reports no clamp.
  {
    uint32_t w0 = scissorOpcode | 0u;
    uint32_t w1 = 960u;
    CHECK(!clampSetScissorWords(w0, w1, 960u));
    CHECK(w0 == scissorOpcode);
    CHECK(w1 == 960u);

    uint32_t b0 = scissorOpcode | 32u;
    uint32_t b1 = 928u;
    CHECK(!clampSetScissorWords(b0, b1, 960u));
    CHECK(b0 == (scissorOpcode | 32u));
    CHECK(b1 == 928u);
  }

  // capYhi == 0 (gated off) is a no-op even for an oversized scissor.
  {
    uint32_t w0 = scissorOpcode | 100u;
    uint32_t w1 = 1024u;
    CHECK(!clampSetScissorWords(w0, w1, 0u));
    CHECK(w0 == (scissorOpcode | 100u));
    CHECK(w1 == 1024u);
  }

  // Degenerate Ylo > capYhi folds to capYhi: empty but ordered, never inverted.
  {
    uint32_t w0 = scissorOpcode | 1000u;
    uint32_t w1 = 1024u;
    CHECK(clampSetScissorWords(w0, w1, 960u));
    CHECK((w0 & 0xfff) == 960u);
    CHECK((w1 & 0xfff) == 960u);
    CHECK((w0 & 0xfff) <= (w1 & 0xfff));
  }

  // Boundary Ylo == capYhi: Ylo stays, Yhi clamps onto it.
  {
    uint32_t w0 = scissorOpcode | 960u;
    uint32_t w1 = 1024u;
    CHECK(clampSetScissorWords(w0, w1, 960u));
    CHECK((w0 & 0xfff) == 960u);
    CHECK((w1 & 0xfff) == 960u);
  }

  // field=1, odd=1, Xlo=0xabc, Xhi=0xdef survive the clamp bit-exactly.
  {
    uint32_t w0 = scissorOpcode | (0xabcu << 12) | 500u;
    uint32_t w1 = (1u << 25) | (1u << 24) | (0xdefu << 12) | 1024u;
    CHECK(clampSetScissorWords(w0, w1, 960u));
    CHECK((w0 & ~0xfff) == (scissorOpcode | (0xabcu << 12)));
    CHECK((w0 & 0xfff) == 500u);
    CHECK((w1 & ~0xfff) == ((1u << 25) | (1u << 24) | (0xdefu << 12)));
    CHECK((w1 & 0xfff) == 960u);
  }
}

}  // namespace

auto main() -> int {
  capComputations();
  gating();
  wordClamping();
  std::printf("n64-scissor-clamp: %d checks, %d failures\n", checks, failures);
  return failures != 0;
}
