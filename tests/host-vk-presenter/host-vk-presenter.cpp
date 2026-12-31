// tests/host-vk-presenter: the Android host Vulkan blit presenter's pure policy
// (android/app/src/main/cpp/PhobosVulkanPresenterPolicy.hpp), checked on the host: the debug property
// parser, VK_GOOGLE_display_timing lookahead/presentID helpers, the suboptimal-swapchain rebuild
// policy, swapchain image-count selection, staging-buffer sizing and the staging shrink heuristic.
//
// usage: host-vk-presenter
#include "PhobosVulkanPresenterPolicy.hpp"

#include <cstdint>
#include <cstdio>
#include <limits>

using namespace phobos::host;

namespace {

int checks = 0;
int failures = 0;

#define CHECK(condition) check((condition), #condition, __LINE__)

auto check(bool passed, const char* what, int line) -> void {
  checks++;
  if (passed) return;
  failures++;
  std::printf("host-vk-presenter.cpp:%d: %s\n", line, what);
}

auto props() -> void {
  CHECK(hostVkBoolFromProp(nullptr, true) == true);
  CHECK(hostVkBoolFromProp(nullptr, false) == false);
  CHECK(hostVkBoolFromProp("", true) == true);
  CHECK(hostVkBoolFromProp("", false) == false);

  CHECK(hostVkBoolFromProp("0", true) == false);
  CHECK(hostVkBoolFromProp("1", false) == true);
  CHECK(hostVkBoolFromProp("off", true) == false);
  CHECK(hostVkBoolFromProp("OFF", true) == false);
  CHECK(hostVkBoolFromProp("False", true) == false);
  CHECK(hostVkBoolFromProp("false", true) == false);
  CHECK(hostVkBoolFromProp("FALSE", true) == false);
  CHECK(hostVkBoolFromProp("on", false) == true);
  CHECK(hostVkBoolFromProp("ON", false) == true);
  CHECK(hostVkBoolFromProp("true", false) == true);
  CHECK(hostVkBoolFromProp("TRUE", false) == true);
  CHECK(hostVkBoolFromProp("TrUe", false) == true);

  CHECK(hostVkBoolFromProp("unknown", true) == true);
  CHECK(hostVkBoolFromProp("unknown", false) == false);
  CHECK(hostVkBoolFromProp("2", true) == true);
  CHECK(hostVkBoolFromProp("2", false) == false);
  CHECK(hostVkBoolFromProp("false ", true) == true);
}

auto displayTiming() -> void {
  CHECK(hostDisplayTimingDesiredPresentTimeNs(123456789ull, true) == 123456789ull + 500000ull);
  CHECK(hostDisplayTimingDesiredPresentTimeNs(0ull, true) == 500000ull);
  CHECK(hostDisplayTimingDesiredPresentTimeNs(123456789ull, false) == 0ull);
  CHECK(hostDisplayTimingDesiredPresentTimeNs(0ull, false) == 0ull);

  std::uint32_t id = 0;
  CHECK(hostNextDisplayTimingPresentId(id) == 1);
  CHECK(id == 1);
  CHECK(hostNextDisplayTimingPresentId(id) == 2);
  CHECK(id == 2);
  id = 41;
  CHECK(hostNextDisplayTimingPresentId(id) == 42);
  id = std::numeric_limits<std::uint32_t>::max();
  CHECK(hostNextDisplayTimingPresentId(id) == 1);
  CHECK(id == 1);
  CHECK(hostNextDisplayTimingPresentId(id) == 2);
  id = std::numeric_limits<std::uint32_t>::max() - 1;
  CHECK(hostNextDisplayTimingPresentId(id) == std::numeric_limits<std::uint32_t>::max());
  CHECK(hostNextDisplayTimingPresentId(id) == 1);
}

auto suboptimalPolicy() -> void {
  HostSuboptimalPolicy policy;
  CHECK(policy.rebuilds == 0);
  CHECK(policy.transformOnly == false);
  CHECK(policy.needsStaleQuery());

  // Transform-only suboptimal latches transformOnly and stops further queries.
  CHECK(policy.observe(false) == false);
  CHECK(policy.transformOnly == true);
  CHECK(policy.rebuilds == 0);
  CHECK(policy.needsStaleQuery() == false);
  CHECK(policy.observe(true) == false);
  CHECK(policy.rebuilds == 0);

  policy.onSwapchainChange();
  CHECK(policy.transformOnly == false);
  CHECK(policy.rebuilds == 0);
  CHECK(policy.needsStaleQuery());

  // Stale extent/format rebuilds are bounded to `limit` (default 8).
  for (std::uint32_t i = 0; i < 8; i++) {
    CHECK(policy.needsStaleQuery());
    CHECK(policy.observe(true) == true);
    CHECK(policy.rebuilds == i + 1);
  }
  CHECK(policy.needsStaleQuery() == false);
  CHECK(policy.observe(true) == false);
  CHECK(policy.rebuilds == 8);
  CHECK(policy.observe(false) == false);
  CHECK(policy.transformOnly == false);

  // onOutOfDate resets only the transform-only latch.
  HostSuboptimalPolicy outOfDate;
  CHECK(outOfDate.observe(true) == true);
  CHECK(outOfDate.observe(false) == false);
  CHECK(outOfDate.transformOnly == true);
  outOfDate.onOutOfDate();
  CHECK(outOfDate.transformOnly == false);
  CHECK(outOfDate.rebuilds == 1);
  CHECK(outOfDate.needsStaleQuery());

  // onSwapchainChange resets only the transform-only latch.
  HostSuboptimalPolicy latch;
  CHECK(latch.observe(false) == false);
  CHECK(latch.transformOnly == true);
  latch.onSwapchainChange();
  CHECK(latch.transformOnly == false);
  CHECK(latch.needsStaleQuery());

  // onSuccess resets both.
  policy.onSuccess();
  CHECK(policy.rebuilds == 0);
  CHECK(policy.transformOnly == false);
  CHECK(policy.needsStaleQuery());
  CHECK(policy.observe(true) == true);
  CHECK(policy.rebuilds == 1);
  policy.onSuccess();
  CHECK(policy.rebuilds == 0);

  // onWindowChange resets both, even after a transform latch and rebuild count.
  HostSuboptimalPolicy window;
  CHECK(window.observe(true) == true);
  CHECK(window.rebuilds == 1);
  CHECK(window.observe(false) == false);
  CHECK(window.transformOnly == true);
  window.onWindowChange();
  CHECK(window.rebuilds == 0);
  CHECK(window.transformOnly == false);
  CHECK(window.needsStaleQuery());

  // A caller-supplied lower limit is honoured.
  HostSuboptimalPolicy limited;
  CHECK(limited.needsStaleQuery(2));
  CHECK(limited.observe(true, 2) == true);
  CHECK(limited.observe(true, 2) == true);
  CHECK(limited.needsStaleQuery(2) == false);
  CHECK(limited.observe(true, 2) == false);
  CHECK(limited.rebuilds == 2);
  limited.onWindowChange();
  CHECK(limited.needsStaleQuery(2));
}

auto swapchainImageCount() -> void {
  CHECK(hostSelectSwapchainImageCount(1, 0) == 3);
  CHECK(hostSelectSwapchainImageCount(2, 0) == 3);
  CHECK(hostSelectSwapchainImageCount(3, 0) == 3);
  CHECK(hostSelectSwapchainImageCount(4, 0) == 4);
  CHECK(hostSelectSwapchainImageCount(5, 0) == 5);

  CHECK(hostSelectSwapchainImageCount(1, 2) == 2);
  CHECK(hostSelectSwapchainImageCount(2, 2) == 2);
  CHECK(hostSelectSwapchainImageCount(3, 2) == 2);
  CHECK(hostSelectSwapchainImageCount(4, 2) == 2);
  CHECK(hostSelectSwapchainImageCount(1, 3) == 3);
  CHECK(hostSelectSwapchainImageCount(4, 3) == 3);
  CHECK(hostSelectSwapchainImageCount(1, 5) == 3);
  CHECK(hostSelectSwapchainImageCount(4, 5) == 4);
  CHECK(hostSelectSwapchainImageCount(6, 8) == 6);
}

auto stagingBytes() -> void {
  CHECK(hostStagingBytesNeeded(0, 240) == 0);
  CHECK(hostStagingBytesNeeded(320, 0) == 0);
  CHECK(hostStagingBytesNeeded(0, 0) == 0);
  CHECK(hostStagingBytesNeeded(320, 240) == 320ull * 240ull * 4ull);
  CHECK(hostStagingBytesNeeded(480, 272) == 480ull * 272ull * 4ull);
  CHECK(hostStagingBytesNeeded(2560, 960) == 2560ull * 960ull * 4ull);
  CHECK(hostStagingBytesNeeded(2560, 960) == 9830400ull);
  CHECK(hostStagingBytesNeeded(16384, 16384) == 16384ull * 16384ull * 4ull);
  CHECK(hostStagingBytesNeeded(16384, 16384) == 1073741824ull);
  CHECK(hostStagingBytesNeeded(16385, 1) == 0);
  CHECK(hostStagingBytesNeeded(1, 16385) == 0);
  CHECK(hostStagingBytesNeeded(40000, 40000) == 0);
  CHECK(hostStagingBytesNeeded(0xffffffffu, 1) == 0);
}

auto shrinkHeuristic() -> void {
  constexpr std::uint64_t mib = 1024ull * 1024ull;
  CHECK(hostShouldShrinkStaging(4 * mib, 1024) == false);
  CHECK(hostShouldShrinkStaging(4 * mib, mib) == false);
  CHECK(hostShouldShrinkStaging(4 * mib + 1, 1024) == true);
  CHECK(hostShouldShrinkStaging(16 * mib, 4 * mib) == true);
  CHECK(hostShouldShrinkStaging(16 * mib, 5 * mib) == false);
  CHECK(hostShouldShrinkStaging(12 * mib, 4 * mib) == false);
  CHECK(hostShouldShrinkStaging(12 * mib, 3 * mib) == true);
  CHECK(hostShouldShrinkStaging(16 * mib, 0) == false);
  CHECK(hostShouldShrinkStaging(1024, 1) == false);
  CHECK(hostShouldShrinkStaging(0, 1) == false);
  CHECK(hostShouldShrinkStaging(std::numeric_limits<std::uint64_t>::max(), std::numeric_limits<std::uint64_t>::max() / 2) ==
        false);
}

}  // namespace

auto main() -> int {
  props();
  displayTiming();
  suboptimalPolicy();
  swapchainImageCount();
  stagingBytes();
  shrinkHeuristic();
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures != 0;
}
