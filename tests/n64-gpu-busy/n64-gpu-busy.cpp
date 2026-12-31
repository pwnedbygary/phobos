// tests/n64-gpu-busy: the N64 parallel-rdp deferred-SyncFull RDRAM hazard
// tracking ring (phobos_gpu_busy.hpp): exact 16-byte line boundaries, sub-line
// coverage, 8 MiB wrap-around, generation rotation/sealing/retirement and clear.
//
// usage: n64-gpu-busy
#include "phobos_gpu_busy.hpp"

#include <cstdint>
#include <cstdio>

namespace {

using RDP::PhobosBusyMap;
using RDP::PhobosGpuBusy;

int checks = 0;
int failures = 0;

#define CHECK(condition) check((condition), #condition, __LINE__)

auto check(bool passed, const char* what, int line) -> void {
  checks++;
  if (passed) return;
  failures++;
  std::printf("n64-gpu-busy.cpp:%d: %s\n", line, what);
}

constexpr std::uint32_t kTotal = 8u * 1024u * 1024u;

struct NotifyCounter {
  int calls = 0;
};

auto onNotify(void* user) -> void {
  static_cast<NotifyCounter*>(user)->calls++;
}

auto boundary16() -> void {
  PhobosGpuBusy& busy = *new PhobosGpuBusy();
  busy.clear();
  busy.markRange(PhobosBusyMap::WriteRdram, 0x000d7c10u, 0x800u, kTotal);
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x000d840fu, 1u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x000d8400u, 16u, kTotal));
  CHECK(!busy.rangeHit(PhobosBusyMap::WriteRdram, 0x000d8410u, 16u, kTotal));
  CHECK(!busy.rangeHit(PhobosBusyMap::WriteRdram, 0x000d7c00u, 16u, kTotal));
  CHECK(!busy.rangeHit(PhobosBusyMap::ReadRdram, 0x000d8400u, 16u, kTotal));
  delete &busy;
}

auto oddEndedLine() -> void {
  PhobosGpuBusy& busy = *new PhobosGpuBusy();
  busy.clear();
  // Mark [0x1003, 0x1008): all inside the 16-byte line [0x1000, 0x1010).
  busy.markRange(PhobosBusyMap::WriteRdram, 0x1003u, 5u, kTotal);
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x1000u, 1u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x100fu, 1u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x1008u, 8u, kTotal));
  CHECK(!busy.rangeHit(PhobosBusyMap::WriteRdram, 0x1010u, 1u, kTotal));
  CHECK(!busy.rangeHit(PhobosBusyMap::WriteRdram, 0x0ff0u, 16u, kTotal));
  delete &busy;
}

auto wrapAround() -> void {
  PhobosGpuBusy& busy = *new PhobosGpuBusy();
  busy.clear();
  // [0x7ffff0, 0x800010) touches the last line and wraps onto line 0.
  busy.markRange(PhobosBusyMap::WriteRdram, 0x7ffff0u, 0x20u, kTotal);
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x7ffff0u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x00000000u, 16u, kTotal));
  CHECK(!busy.rangeHit(PhobosBusyMap::WriteRdram, 0x00000010u, 16u, kTotal));
  CHECK(!busy.rangeHit(PhobosBusyMap::WriteRdram, 0x7fffe0u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x7ffff8u, 0x10u, kTotal));

  busy.clear();
  busy.markRange(PhobosBusyMap::WriteRdram, 0x00000000u, 16u, kTotal);
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x7ffff0u, 0x20u, kTotal));
  CHECK(!busy.rangeHit(PhobosBusyMap::WriteRdram, 0x7fffe0u, 16u, kTotal));
  delete &busy;
}

auto generations() -> void {
  PhobosGpuBusy& busy = *new PhobosGpuBusy();
  NotifyCounter notify;
  busy.setNotify(onNotify, &notify);
  busy.clear();

  busy.markRange(PhobosBusyMap::WriteRdram, 0x1000u, 16u, kTotal);  // bank 0
  busy.rotateGeneration();                                          // 0 Closed, 1 Writer
  busy.markRange(PhobosBusyMap::WriteRdram, 0x2000u, 16u, kTotal);  // bank 1
  busy.rotateGeneration();                                          // 1 Closed, 2 Writer
  busy.markRange(PhobosBusyMap::WriteRdram, 0x3000u, 16u, kTotal);  // bank 2
  busy.rotateGeneration();                                          // 2 Closed, 3 Writer
  busy.markRange(PhobosBusyMap::WriteRdram, 0x4000u, 16u, kTotal);  // bank 3
  CHECK(notify.calls == 4);

  busy.sealGeneration(10u, false);  // banks 0,1,2 Sealed; bank 3 Writer
  CHECK(busy.bankTimeline(0u) == 10u);
  CHECK(busy.bankTimeline(1u) == 10u);
  CHECK(busy.bankTimeline(2u) == 10u);
  CHECK(busy.bankTimeline(3u) == 0u);

  busy.rotateGeneration();                                          // 3 Closed, 4 Writer
  busy.markRange(PhobosBusyMap::WriteRdram, 0x5000u, 16u, kTotal);  // bank 4 Writer
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x1000u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x2000u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x3000u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x4000u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x5000u, 16u, kTotal));

  // Retiring sealing bank 0 clears only its stale mark.
  busy.retireBank(0u);
  CHECK(!busy.rangeHit(PhobosBusyMap::WriteRdram, 0x1000u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x2000u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x3000u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x4000u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x5000u, 16u, kTotal));
  CHECK(busy.bankTimeline(0u) == 0u);

  // Retiring a Closed bank is a no-op.
  busy.retireBank(3u);
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x4000u, 16u, kTotal));

  // Retiring bank 1 preserves sealed bank 2, Closed bank 3 and Writer bank 4.
  busy.retireBank(1u);
  CHECK(!busy.rangeHit(PhobosBusyMap::WriteRdram, 0x2000u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x3000u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x4000u, 16u, kTotal));
  CHECK(busy.rangeHit(PhobosBusyMap::WriteRdram, 0x5000u, 16u, kTotal));
  CHECK(busy.any());

  busy.setNotify(nullptr, nullptr);
  delete &busy;
}

auto clearAll() -> void {
  PhobosGpuBusy& busy = *new PhobosGpuBusy();
  busy.clear();
  busy.markRange(PhobosBusyMap::WriteRdram, 0x1000u, 16u, kTotal);
  busy.markRange(PhobosBusyMap::ReadRdram, 0x2000u, 16u, kTotal);
  busy.rotateGeneration();
  busy.sealGeneration(7u, false);
  CHECK(busy.any());
  busy.clear();
  CHECK(!busy.any());
  CHECK(!busy.rangeHit(PhobosBusyMap::WriteRdram, 0x1000u, 16u, kTotal));
  CHECK(!busy.rangeHit(PhobosBusyMap::ReadRdram, 0x2000u, 16u, kTotal));
  CHECK(busy.bankTimeline(0u) == 0u);
  CHECK(busy.bankTimeline(1u) == 0u);
  delete &busy;
}

}  // namespace

auto main() -> int {
  boundary16();
  oddEndedLine();
  wrapAround();
  generations();
  clearAll();
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures != 0;
}
