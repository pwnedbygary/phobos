#pragma once

#include <cstdint>

#if defined(__ANDROID__)
#include "PhobosHost.hpp"

struct ANativeWindow;

namespace phobos::host {

// Shared Android Vulkan blit presenter: presents the RGBA frames written through lockFrame()/unlockFrame()
// with a Vulkan swapchain (mailbox where available, VK_GOOGLE_display_timing when advertised) instead of
// ANativeWindow_lock. The CPU still owns the pixels; a staging buffer is copied to an optimal image and
// blitted to the swapchain image, scaled to the window. Every Vulkan entry point is resolved at runtime.
class PhobosVulkanPresenter {
 public:
  PhobosVulkanPresenter();
  ~PhobosVulkanPresenter();
  PhobosVulkanPresenter(const PhobosVulkanPresenter&) = delete;
  auto operator=(const PhobosVulkanPresenter&) -> PhobosVulkanPresenter& = delete;

  // A fresh window/generation: refresh debug.phobos.host_vk_* properties, let go of the old surface
  // (before the host releases the ANativeWindow), and allow presentation to try again.
  auto onWindowChanged() -> void;
  // The same window/gen was re-reported by a surfaceChanged (resize/rotation): refresh the suboptimal
  // policy and rebuild the swapchain if it no longer matches the surface.
  auto onWindowResized() -> void;
  // Let go of the surface/swapchain/upload images and disconnect from the window. Waits for the device
  // when it exists and is not lost; keeps the instance/device/staging ring for the next window.
  auto releaseSurface() -> void;
  auto tryLockFrame(ANativeWindow* win, std::int64_t gen, std::uint32_t width, std::uint32_t height, Frame& frame) -> bool;
  auto unlockFrame() -> void;
  // The host's Vulkan loader changed (another driver or the system loader): tear the device down if so.
  auto onLoaderChanged(void* newGipa) -> void;
  auto shutdownDevice() -> void;

 private:
  struct Impl;
  Impl* impl_ = nullptr;
};

}  // namespace phobos::host

#endif
