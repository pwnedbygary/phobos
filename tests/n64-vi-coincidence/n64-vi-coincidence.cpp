// tests/n64-vi-coincidence: VI coincidence IRQ policy (vi/coincidence.hpp):
// progressive NTSC/PAL firing, interlaced even/odd coincidences across both
// fields, the Conker 0 and libdragon/Junkrunner 2 cases, late-screen even
// coincidences, out-of-range values, the pre-boot hlpf == 0 edge, and the
// simulated libdragon vi_wait_vblank() state machine.
#include "coincidence.hpp"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using ares::Nintendo64::UpcomingViCounter;
using ares::Nintendo64::computeUpcomingViCounter;
using ares::Nintendo64::shouldRaiseViCoincidenceIrq;

int checks = 0;
int failures = 0;

auto check(bool passed, const char* what, int line) -> void {
  checks++;
  if(passed) return;
  failures++;
  std::printf("n64-vi-coincidence.cpp:%d: %s\n", line, what);
}

#define CHECK(condition) check((condition), #condition, __LINE__)

struct Fire {
  uint32_t vcounter;
  uint32_t field;
  uint32_t halfline;
};

auto fireEq(const Fire& a, const Fire& b) -> bool {
  return a.vcounter == b.vcounter && a.field == b.field && a.halfline == b.halfline;
}

struct Collected {
  std::vector<Fire> fires;     // shouldRaiseViCoincidenceIrq hits
  std::vector<Fire> oldFires;  // broken upcomingVcounter == coincidence hits
  bool allFieldsZero = true;   // every upcoming field was 0
  int steps = 0;               // steps taken to return to (0, 0)
};

// Simulate one full cycle starting at (0, 0) until returning to (0, 0):
// progressive cycles are (hlpf + 1) / 2 steps, interlaced cycles are
// hlpf + 1 steps (two fields), hlpf == 0 is a 2-step cycle.
auto collect(uint32_t hlpf, uint32_t coincidence) -> Collected {
  Collected result;
  uint32_t curV = 0;
  uint32_t curField = 0;
  do {
    const UpcomingViCounter up = computeUpcomingViCounter(curV, curField, hlpf);
    if(up.field != 0) result.allFieldsZero = false;
    if(shouldRaiseViCoincidenceIrq(up.vcounter, up.field, hlpf, coincidence))
      result.fires.push_back(Fire{up.vcounter, up.field, up.halfline});
    if(up.vcounter == coincidence)
      result.oldFires.push_back(Fire{up.vcounter, up.field, up.halfline});
    curV = up.vcounter;
    curField = up.field;
    result.steps++;
    if(result.steps > 10000) break;
  } while(curV != 0 || curField != 0);
  return result;
}

auto hasFire(const std::vector<Fire>& fires, Fire want) -> bool {
  for(const Fire& f : fires) if(fireEq(f, want)) return true;
  return false;
}

// Exactly the two expected fires, in either order.
auto exactlyTwo(const std::vector<Fire>& fires, Fire a, Fire b) -> bool {
  return fires.size() == 2 &&
         ((fireEq(fires[0], a) && fireEq(fires[1], b)) ||
          (fireEq(fires[0], b) && fireEq(fires[1], a)));
}

auto progressive() -> void {
  // NTSC progressive: hlpf=525, 263 steps per field, field stays 0.
  // PAL progressive: hlpf=625, 313 steps per field, field stays 0.
  for(const uint32_t hlpf : {525u, 625u}) {
    const int expectedSteps = (int)((hlpf + 1) / 2);
    for(uint32_t c = 0; c <= hlpf; c++) {
      const Collected r = collect(hlpf, c);
      CHECK(r.steps == expectedSteps);
      CHECK(r.allFieldsZero);
      CHECK(r.fires.size() == 1);
      if(r.fires.size() == 1) {
        CHECK(r.fires[0].vcounter == (c >> 1));
        CHECK(r.fires[0].field == 0);
        CHECK(r.fires[0].halfline == ((c >> 1) << 1));
      }
    }
    for(const uint32_t c : {526u, 626u, 1023u}) {
      if(c > hlpf) {
        const Collected r = collect(hlpf, c);
        CHECK(r.fires.empty());
      }
    }
  }
}

auto interlacedEven() -> void {
  // NTSC hlpf=524 (525-halfline, 2 fields) and PAL hlpf=624 (625-halfline,
  // 2 fields): every even coincidence fires exactly twice, once per field.
  for(const uint32_t hlpf : {524u, 624u}) {
    for(uint32_t c = 0; c <= hlpf; c += 2) {
      const Collected r = collect(hlpf, c);
      CHECK(r.steps == (int)(hlpf + 1));
      CHECK(r.fires.size() == 2);
      if(c == 0) {
        CHECK(exactlyTwo(r.fires, Fire{0, 0, 0}, Fire{hlpf / 2, 0, hlpf}));
      } else {
        CHECK(exactlyTwo(r.fires, Fire{c / 2, 0, c}, Fire{(c - 1) / 2, 1, c - 1}));
      }
    }
  }
}

auto interlacedExplicit() -> void {
  // Conker coincidence == 0: both fields, at the frame start and at the
  // last halfline of Field 0.
  {
    const Collected ntsc = collect(524u, 0u);
    CHECK(exactlyTwo(ntsc.fires, Fire{0, 0, 0}, Fire{262, 0, 524}));
  }
  {
    const Collected pal = collect(624u, 0u);
    CHECK(exactlyTwo(pal.fires, Fire{0, 0, 0}, Fire{312, 0, 624}));
  }
  // libdragon / Junkrunner coincidence == 2: Field 0 at (1,0,2) and
  // Field 1 at (0,1,1). The old broken upcomingVcounter == coincidence
  // check misses (1,0,2) and fires late at (2,0,4).
  {
    const Collected r = collect(524u, 2u);
    CHECK(exactlyTwo(r.fires, Fire{1, 0, 2}, Fire{0, 1, 1}));
    CHECK(!hasFire(r.oldFires, Fire{1, 0, 2}));
    CHECK(hasFire(r.oldFires, Fire{2, 0, 4}));
    CHECK(r.oldFires.size() == 2);
  }
  // Late-screen even coincidences: two fires per 2-field frame, where the
  // old upcomingVcounter == coincidence check fires 0 times.
  for(const uint32_t c : {264u, 480u, 512u, 524u}) {
    const Collected r = collect(524u, c);
    CHECK(r.fires.size() == 2);
    CHECK(r.oldFires.empty());
  }
  {
    const Collected r = collect(624u, 624u);
    CHECK(r.fires.size() == 2);
    CHECK(r.oldFires.empty());
  }
  // Odd coincidences: exactly two fires per 2-field frame, each with
  // upcomingVcounter == coincidence >> 1.
  for(const uint32_t hlpf : {524u, 624u}) {
    for(uint32_t c = 1; c < hlpf; c += 2) {
      const Collected r = collect(hlpf, c);
      CHECK(r.fires.size() == 2);
      for(const Fire& f : r.fires) CHECK(f.vcounter == (c >> 1));
    }
  }
  // Out-of-range coincidences fire never (526 is out of range for NTSC
  // only -- it is in range for PAL; 1023 is out of range for both).
  for(const uint32_t hlpf : {524u, 624u}) {
    for(const uint32_t c : {526u, 1023u}) {
      if(c > hlpf) CHECK(collect(hlpf, c).fires.empty());
    }
  }
  // Pre-boot edge: hlpf == 0, coincidence == 0 -- a clean 2-step cycle
  // with exactly one fire, no UB.
  {
    const Collected r = collect(0u, 0u);
    CHECK(r.steps == 2);
    CHECK(r.fires.size() == 1);
    if(r.fires.size() == 1) CHECK(fireEq(r.fires[0], Fire{0, 0, 0}));
  }
}

auto upcomingWraps() -> void {
  // Progressive wrap: field stays 0.
  const UpcomingViCounter p = computeUpcomingViCounter(262u, 0u, 525u);
  CHECK(p.vcounter == 0 && p.field == 0 && p.halfline == 0);
  // Interlaced wraps: field toggles at the end of each field.
  const UpcomingViCounter f0 = computeUpcomingViCounter(262u, 0u, 524u);
  CHECK(f0.vcounter == 0 && f0.field == 1 && f0.halfline == 1);
  const UpcomingViCounter f1 = computeUpcomingViCounter(261u, 1u, 524u);
  CHECK(f1.vcounter == 0 && f1.field == 0 && f1.halfline == 0);
  const UpcomingViCounter pal = computeUpcomingViCounter(312u, 0u, 624u);
  CHECK(pal.vcounter == 0 && pal.field == 1 && pal.halfline == 1);
  // Ordinary advance.
  const UpcomingViCounter mid = computeUpcomingViCounter(1u, 0u, 524u);
  CHECK(mid.vcounter == 2 && mid.field == 0 && mid.halfline == 4);
}

auto libdragonWaitVblank() -> void {
  // Simulated libdragon vi_wait_vblank() state machine, hlpf=524,
  // coincidence=2: for every active starting halfline (vcounter >= 2,
  // both fields), set cfg_pending = true, then advance through
  // while (scanline != 0) and while (scanline != 2), clearing
  // cfg_pending = false whenever the coincidence IRQ fires. The
  // pending flag must end false on 100% of starting halflines.
  // Real libdragon vi_get_scanline(NULL) returns *VI_V_CURRENT & ~1,
  // i.e. v << 1 (masking bit 0 off, not (v << 1) | (field & 1u)):
  // with bit 0 included, field == 1 never equals 0, so the Field 1
  // 0 -> 2 exit was never exercised. Field 0 starts run 2..262 and
  // Field 1 starts run 2..261 (every valid active scanline).
  // In parallel, the old broken formula clears oldCfgPending only
  // when (!up.field && up.vcounter == 2u) || (up.field &&
  // up.vcounter + 1 == 2u): on Field 1 starts (which wrap into
  // Field 0 0 -> 2, the exact G7B J3 crash) it never fires, so
  // oldCfgPending stays true while the fixed policy passes.
  auto advanceOne = [](uint32_t& curV, uint32_t& curField, bool& pending, bool& oldPending) -> void {
    const UpcomingViCounter up = computeUpcomingViCounter(curV, curField, 524u);
    if(shouldRaiseViCoincidenceIrq(up.vcounter, up.field, 524u, 2u)) pending = false;
    if((!up.field && up.vcounter == 2u) || (up.field && up.vcounter + 1 == 2u)) oldPending = false;
    curV = up.vcounter;
    curField = up.field;
  };
  auto scanlineOf = [](uint32_t v, uint32_t field) -> uint32_t {
    (void)field;
    return v << 1;
  };
  for(uint32_t field = 0; field <= 1; field++) {
    const uint32_t maxStartV = field == 0 ? 262u : 261u;
    for(uint32_t startV = 2; startV <= maxStartV; startV++) {
      uint32_t curV = startV;
      uint32_t curField = field;
      bool cfgPending = true;
      bool oldCfgPending = true;
      int guard = 0;
      while(scanlineOf(curV, curField) != 0 && guard++ < 1000) advanceOne(curV, curField, cfgPending, oldCfgPending);
      CHECK(guard < 1000);
      guard = 0;
      while(scanlineOf(curV, curField) != 2 && guard++ < 1000) advanceOne(curV, curField, cfgPending, oldCfgPending);
      CHECK(guard < 1000);
      CHECK(!cfgPending);
      if(field == 1) CHECK(oldCfgPending);
    }
  }
}

}  // namespace

auto main() -> int {
  progressive();
  interlacedEven();
  interlacedExplicit();
  upcomingWraps();
  libdragonWaitVblank();
  std::printf("n64-vi-coincidence: %d checks, %d failures\n", checks, failures);
  return failures != 0;
}
