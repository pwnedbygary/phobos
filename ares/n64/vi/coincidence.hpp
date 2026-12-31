#pragma once

#include <cstdint>

namespace ares::Nintendo64 {

struct UpcomingViCounter {
  uint32_t vcounter;
  uint32_t field;
  uint32_t halfline;
};

constexpr auto computeUpcomingViCounter(
    uint32_t vcounter, uint32_t field, uint32_t halfLinesPerField) -> UpcomingViCounter {
  uint32_t nextVcounter = vcounter + 1;
  uint32_t nextField = field & 1u;
  if(((nextVcounter << 1) | nextField) >= halfLinesPerField + 1) {
    nextVcounter = 0;
    nextField = (nextField + ((halfLinesPerField & 1u) ^ 1u)) & 1u;
  }
  return {nextVcounter, nextField, (nextVcounter << 1) | nextField};
}

constexpr auto shouldRaiseViCoincidenceIrq(
    uint32_t upcomingVcounter,
    uint32_t upcomingField,
    uint32_t halfLinesPerField,
    uint32_t coincidence) -> bool {
  if(halfLinesPerField & 1u) { // progressive
    return upcomingVcounter == (coincidence >> 1);
  }
  // interlaced
  if(coincidence & 1u) {
    return upcomingVcounter == (coincidence >> 1);
  }
  const uint32_t upcomingHalfline = (upcomingVcounter << 1) | (upcomingField & 1u);
  if(!upcomingField && upcomingHalfline == coincidence) return true;
  if(upcomingField && upcomingHalfline + 1 == coincidence) return true;
  if(!upcomingField && upcomingHalfline == halfLinesPerField && coincidence == 0) return true;
  return false;
}

}
