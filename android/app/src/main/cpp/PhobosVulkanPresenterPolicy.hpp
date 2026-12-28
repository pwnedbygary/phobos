#pragma once

// Pure host-Vulkan presenter policy shared by the Android presenter and its host test. No Android or
// NDK headers: every helper in here is testable on a Linux x64 host.

#include <cstdint>

namespace phobos::host {

inline constexpr std::uint64_t HostDisplayTimingMinLookaheadNs = 500'000ull;
inline constexpr std::uint32_t HostMaxFramesInFlight = 3;

inline auto hostAsciiEqualsIgnoreCase(const char* a, const char* b) -> bool {
  if (!a || !b) return false;
  while (*a && *b) {
    char ca = (*a >= 'A' && *a <= 'Z') ? static_cast<char>(*a + ('a' - 'A')) : *a;
    char cb = (*b >= 'A' && *b <= 'Z') ? static_cast<char>(*b + ('a' - 'A')) : *b;
    if (ca != cb) return false;
    ++a;
    ++b;
  }
  return *a == *b;
}

inline auto hostVkBoolFromProp(const char* value, bool defaultValue) -> bool {
  if (!value || !value[0]) return defaultValue;
  if (hostAsciiEqualsIgnoreCase(value, "0") || hostAsciiEqualsIgnoreCase(value, "off") ||
      hostAsciiEqualsIgnoreCase(value, "false")) {
    return false;
  }
  if (hostAsciiEqualsIgnoreCase(value, "1") || hostAsciiEqualsIgnoreCase(value, "on") ||
      hostAsciiEqualsIgnoreCase(value, "true")) {
    return true;
  }
  return defaultValue;
}

inline auto hostDisplayTimingDesiredPresentTimeNs(std::uint64_t nowNs, bool enabled) -> std::uint64_t {
  return enabled ? nowNs + HostDisplayTimingMinLookaheadNs : 0;
}

inline auto hostNextDisplayTimingPresentId(std::uint32_t& current) -> std::uint32_t {
  if (++current == 0) current = 1;
  return current;
}

struct HostSuboptimalPolicy {
  std::uint32_t rebuilds = 0;
  bool transformOnly = false;

  auto needsStaleQuery(std::uint32_t limit = 8) const -> bool { return !transformOnly && rebuilds < limit; }
  auto observe(bool stale, std::uint32_t limit = 8) -> bool {
    if (!needsStaleQuery(limit)) return false;
    if (stale) {
      ++rebuilds;
      return true;
    }
    transformOnly = true;
    return false;
  }
  auto onSuccess() -> void {
    rebuilds = 0;
    transformOnly = false;
  }
  auto onWindowChange() -> void {
    rebuilds = 0;
    transformOnly = false;
  }
  auto onSwapchainChange() -> void { transformOnly = false; }
  auto onOutOfDate() -> void { transformOnly = false; }
};

inline auto hostSelectSwapchainImageCount(std::uint32_t minImageCount, std::uint32_t maxImageCount) -> std::uint32_t {
  std::uint32_t count = minImageCount > 3u ? minImageCount : 3u;
  if (maxImageCount > 0 && count > maxImageCount) count = maxImageCount;
  return count;
}

inline auto hostStagingBytesNeeded(std::uint32_t width, std::uint32_t height) -> std::uint64_t {
  if (width == 0 || height == 0 || width > 16384u || height > 16384u) return 0;
  return std::uint64_t(width) * std::uint64_t(height) * 4ull;
}

inline auto hostShouldShrinkStaging(std::uint64_t currentCap, std::uint64_t neededBytes) -> bool {
  return currentCap > 4ull * 1024ull * 1024ull && neededBytes > 0 && currentCap / 4 >= neededBytes;
}

}  // namespace phobos::host
