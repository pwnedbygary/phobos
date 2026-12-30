// tests/n64-rsp-overclock: RSP-only overclock factor normalization and clock scaling.
#include "overclock.hpp"

#include <cstdint>
#include <cstdio>
#include <limits>

namespace {

using ares::Nintendo64::normalizeRspOverclock;
using ares::Nintendo64::scaleRspClocks;

int checks = 0;
int failures = 0;

auto check(bool passed, const char* what, int line) -> void {
  checks++;
  if(passed) return;
  failures++;
  std::printf("n64-rsp-overclock.cpp:%d: %s\n", line, what);
}

#define CHECK(condition) check((condition), #condition, __LINE__)

auto normalization() -> void {
  struct Case {
    int32_t input;
    int32_t expected;
  };
  const Case cases[] = {
    {std::numeric_limits<int32_t>::min(), 1},
    {-7, 1},
    {0, 1},
    {1, 1},
    {2, 2},
    {3, 3},
    {4, 4},
    {5, 4},
    {std::numeric_limits<int32_t>::max(), 4},
  };
  for(const auto& test : cases) {
    CHECK(normalizeRspOverclock(test.input) == test.expected);
  }
}

auto scaling() -> void {
  constexpr int64_t clocks = 12345;
  for(int32_t factor = 1; factor <= 4; factor++) {
    CHECK(scaleRspClocks(clocks, factor) == clocks * factor);
  }

  CHECK(scaleRspClocks(clocks, -7) == clocks);
  CHECK(scaleRspClocks(clocks, 0) == clocks);
  CHECK(scaleRspClocks(clocks, 5) == clocks * 4);
  CHECK(scaleRspClocks(clocks, std::numeric_limits<int32_t>::min()) == clocks);
  CHECK(scaleRspClocks(clocks, std::numeric_limits<int32_t>::max()) == clocks * 4);

  CHECK(scaleRspClocks(0, 1) == 0);
  CHECK(scaleRspClocks(0, 4) == 0);
  CHECK(scaleRspClocks(-123, 3) == -369);
  CHECK(scaleRspClocks(-123, -1) == -123);
  CHECK(scaleRspClocks(-123, 9) == -492);

  constexpr int64_t largeClocks = (int64_t{1} << 40) + 123;
  for(int32_t factor = 1; factor <= 4; factor++) {
    CHECK(scaleRspClocks(largeClocks, factor) == largeClocks * factor);
  }
}

}  // namespace

auto main() -> int {
  normalization();
  scaling();
  std::printf("n64-rsp-overclock: %d checks, %d failures\n", checks, failures);
  return failures != 0;
}
