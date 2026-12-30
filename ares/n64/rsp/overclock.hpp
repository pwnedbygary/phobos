#pragma once

#include <cstdint>

namespace ares::Nintendo64 {

inline constexpr int32_t RspOverclockMin = 1;
inline constexpr int32_t RspOverclockMax = 4;

inline constexpr auto normalizeRspOverclock(int32_t factor) -> int32_t {
  if(factor < RspOverclockMin) return RspOverclockMin;
  if(factor > RspOverclockMax) return RspOverclockMax;
  return factor;
}

inline constexpr auto scaleRspClocks(int64_t peripheralClocks, int32_t factor) -> int64_t {
  return peripheralClocks * normalizeRspOverclock(factor);
}

}  // namespace ares::Nintendo64
