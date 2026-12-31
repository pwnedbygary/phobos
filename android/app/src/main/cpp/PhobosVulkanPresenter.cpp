#include "PhobosVulkanPresenter.hpp"

#if defined(__ANDROID__)

#include "PhobosHost.hpp"
#include "PhobosVulkanPresenterPolicy.hpp"

#if !defined(VK_NO_PROTOTYPES)
#define VK_NO_PROTOTYPES
#endif
#if !defined(VK_USE_PLATFORM_ANDROID_KHR)
#define VK_USE_PLATFORM_ANDROID_KHR
#endif
#include <vulkan/vulkan.h>

#include <android/log.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <sys/system_properties.h>
#include <time.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <initializer_list>
#include <utility>
#include <vector>

#define LOG_TAG "PhobosCore"

#if defined(VK_GOOGLE_display_timing) && defined(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)
#define PHOBOS_HOST_HAVE_DISPLAY_TIMING 1
#endif

#define PHOBOS_HOST_VK_INSTANCE_FUNCS(F) \
  F(vkDestroyInstance) F(vkEnumeratePhysicalDevices) F(vkGetPhysicalDeviceProperties) \
  F(vkGetPhysicalDeviceQueueFamilyProperties) F(vkGetPhysicalDeviceMemoryProperties) \
  F(vkGetPhysicalDeviceFormatProperties) F(vkEnumerateDeviceExtensionProperties) \
  F(vkCreateDevice) F(vkGetDeviceProcAddr) F(vkDestroySurfaceKHR) \
  F(vkGetPhysicalDeviceSurfaceSupportKHR) F(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
  F(vkGetPhysicalDeviceSurfaceFormatsKHR) F(vkGetPhysicalDeviceSurfacePresentModesKHR)

#define PHOBOS_HOST_VK_ANDROID_FUNCS(F) F(vkCreateAndroidSurfaceKHR)

#define PHOBOS_HOST_VK_DEVICE_FUNCS(F) \
  F(vkDestroyDevice) F(vkGetDeviceQueue) F(vkDeviceWaitIdle) \
  F(vkCreateBuffer) F(vkDestroyBuffer) F(vkGetBufferMemoryRequirements) \
  F(vkCreateImage) F(vkDestroyImage) F(vkGetImageMemoryRequirements) \
  F(vkAllocateMemory) F(vkFreeMemory) F(vkBindBufferMemory) F(vkBindImageMemory) \
  F(vkMapMemory) F(vkUnmapMemory) F(vkFlushMappedMemoryRanges) \
  F(vkCreateCommandPool) F(vkDestroyCommandPool) F(vkAllocateCommandBuffers) \
  F(vkResetCommandBuffer) F(vkBeginCommandBuffer) F(vkEndCommandBuffer) \
  F(vkCreateFence) F(vkDestroyFence) F(vkWaitForFences) F(vkResetFences) \
  F(vkCreateSemaphore) F(vkDestroySemaphore) F(vkQueueSubmit) \
  F(vkCmdPipelineBarrier) F(vkCmdCopyBufferToImage) F(vkCmdBlitImage) \
  F(vkCreateSwapchainKHR) F(vkDestroySwapchainKHR) F(vkGetSwapchainImagesKHR) \
  F(vkAcquireNextImageKHR) F(vkQueuePresentKHR)

namespace phobos::host {

namespace {

struct VulkanApi {
  PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
  PFN_vkCreateInstance vkCreateInstance = nullptr;
  PFN_vkEnumerateInstanceExtensionProperties vkEnumerateInstanceExtensionProperties = nullptr;
#define F(name) PFN_##name name = nullptr;
  PHOBOS_HOST_VK_INSTANCE_FUNCS(F)
  PHOBOS_HOST_VK_ANDROID_FUNCS(F)
  PHOBOS_HOST_VK_DEVICE_FUNCS(F)
#undef F
};

template <typename T>
auto made(VkStructureType type) -> T {
  T value{};
  value.sType = type;
  return value;
}

auto presentModeName(VkPresentModeKHR mode) -> const char* {
  switch (mode) {
    case VK_PRESENT_MODE_IMMEDIATE_KHR: return "IMMEDIATE";
    case VK_PRESENT_MODE_MAILBOX_KHR: return "MAILBOX";
    case VK_PRESENT_MODE_FIFO_KHR: return "FIFO";
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
    default: return "OTHER";
  }
}

using Clock = std::chrono::steady_clock;

auto elapsedNs(Clock::time_point start) -> std::uint64_t {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
}

}  // namespace

struct PhobosVulkanPresenter::Impl {
  struct Slot {
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquireSem = VK_NULL_HANDLE;
    bool acquireSemPending = false;
    VkBuffer stagingBuffer = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    std::uint64_t capacity = 0;
    std::uint64_t allocSize = 0;
    bool coherent = true;
    VkImage uploadImage = VK_NULL_HANDLE;
    VkDeviceMemory uploadMemory = VK_NULL_HANDLE;
    std::uint32_t uploadWidth = 0;
    std::uint32_t uploadHeight = 0;
  };

  enum class SwapchainOutcome { Ok, Retry, Fatal };

  struct SwapchainPlan {
    VkSurfaceFormatKHR format{};
    VkExtent2D extent{};
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    VkSurfaceTransformFlagBitsKHR preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    VkCompositeAlphaFlagBitsKHR compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    std::uint32_t imageCount = 3;
  };

  // Properties, refreshed on window/surface attach and lazy initialization.
  bool enabled = true;
  bool displayTimingPreferred = true;
  bool statsEnabled = false;
  bool displayTimingEnabled = false;
  bool displayTimingActive = false;
  std::uint32_t presentTimingId = 0;

  // Loader: activeGipa is the host-provided loader (kept across device teardown); dlHandle is only
  // owned when the system loader was opened as a fallback.
  void* activeGipa = nullptr;
  void* dlHandle = nullptr;
  PFN_vkGetInstanceProcAddr loaderFn = nullptr;

  // Vulkan objects.
  VulkanApi api{};
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  std::uint32_t family = 0;
  VkPhysicalDeviceMemoryProperties memoryProperties{};
  VkDeviceSize nonCoherentAtomSize = 64;
  VkCommandPool commandPool = VK_NULL_HANDLE;

  // Window/surface/swapchain.
  ANativeWindow* boundWindow = nullptr;
  std::int64_t boundGeneration = 0;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  std::vector<VkImage> swapImages;
  std::vector<VkSemaphore> imageRenderedSems;
  VkExtent2D swapExtent{};
  VkFormat swapFormat = VK_FORMAT_UNDEFINED;
  VkPresentModeKHR swapPresentMode = VK_PRESENT_MODE_FIFO_KHR;
  std::uint32_t swapImageCount = 0;
  bool swapchainDirty = false;
  bool failedForWindow = false;
  bool deviceLost = false;

  // Triple-buffered staging ring (with per-slot optimal upload images) and pending host frame.
  std::array<Slot, HostMaxFramesInFlight> slots{};
  std::vector<VkSemaphore> retiredAcquireSems;
  std::uint32_t frameIdx = 0;
  bool pending = false;
  std::uint32_t pendingSlot = 0;
  std::uint32_t pendingWidth = 0;
  std::uint32_t pendingHeight = 0;
  HostSuboptimalPolicy suboptimalPolicy;

  // Optional 1-second statistics window.
  Clock::time_point statsWindowStart{};
  std::uint64_t statsPresents = 0;
  std::uint64_t statsUploadNs = 0;
  std::uint64_t statsSubmitNs = 0;
  std::uint64_t statsQueuePresentNs = 0;
  std::uint64_t statsMaxQueuePresentNs = 0;
  std::uint64_t statsAcquireNs = 0;
  std::uint64_t statsSwapRebuilds = 0;

  Impl() {
    statsWindowStart = Clock::now();
    refreshProps();
  }

  auto resetStatsWindow() -> void {
    statsPresents = 0;
    statsUploadNs = 0;
    statsSubmitNs = 0;
    statsQueuePresentNs = 0;
    statsMaxQueuePresentNs = 0;
    statsAcquireNs = 0;
    statsSwapRebuilds = 0;
  }

  auto refreshProps() -> void {
    char value[PROP_VALUE_MAX] = {};
    auto readProp = [&](const char* name) -> const char* {
      value[0] = 0;
      return __system_property_get(name, value) > 0 ? value : nullptr;
    };
    const bool wasStats = statsEnabled;
    enabled = hostVkBoolFromProp(readProp("debug.phobos.host_vk_present"), true);
    displayTimingPreferred = hostVkBoolFromProp(readProp("debug.phobos.host_vk_display_timing"), true);
    statsEnabled = hostVkBoolFromProp(readProp("debug.phobos.host_vk_stats"), false);
    displayTimingActive = displayTimingEnabled && displayTimingPreferred;
    if (statsEnabled && !wasStats) {
      statsWindowStart = Clock::now();
      resetStatsWindow();
    }
  }

  auto closeOwnedLoader() -> void {
    if (dlHandle) {
      dlclose(dlHandle);
      dlHandle = nullptr;
    }
    loaderFn = nullptr;
  }

  auto waitIdle() -> bool {
    if (!device || deviceLost || !api.vkDeviceWaitIdle) return !deviceLost;
    VkResult result = api.vkDeviceWaitIdle(device);
    if (result == VK_ERROR_DEVICE_LOST) {
      deviceLost = true;
      return false;
    }
    return result == VK_SUCCESS;
  }

  auto destroySlotStaging(Slot& slot) -> void {
    if (device) {
      if (slot.stagingMemory) {
        if (slot.mapped && api.vkUnmapMemory) api.vkUnmapMemory(device, slot.stagingMemory);
        slot.mapped = nullptr;
        if (api.vkFreeMemory) api.vkFreeMemory(device, slot.stagingMemory, nullptr);
        slot.stagingMemory = VK_NULL_HANDLE;
      }
      if (slot.stagingBuffer) {
        if (api.vkDestroyBuffer) api.vkDestroyBuffer(device, slot.stagingBuffer, nullptr);
        slot.stagingBuffer = VK_NULL_HANDLE;
      }
    }
    slot.mapped = nullptr;
    slot.stagingMemory = VK_NULL_HANDLE;
    slot.stagingBuffer = VK_NULL_HANDLE;
    slot.capacity = 0;
    slot.allocSize = 0;
    slot.coherent = true;
  }

  auto destroySlots() -> void {
    for (auto& slot : slots) {
      destroySlotStaging(slot);
      destroySlotUploadImage(slot);
      if (device) {
        if (slot.fence && api.vkDestroyFence) api.vkDestroyFence(device, slot.fence, nullptr);
        if (slot.acquireSem && api.vkDestroySemaphore) api.vkDestroySemaphore(device, slot.acquireSem, nullptr);
      }
      slot.fence = VK_NULL_HANDLE;
      slot.acquireSem = VK_NULL_HANDLE;
      slot.acquireSemPending = false;
      slot.command = VK_NULL_HANDLE;
    }
    retiredAcquireSems.clear();
  }

  auto destroyRetiredAcquireSems() -> void {
    if (device && api.vkDestroySemaphore) {
      for (auto semaphore : retiredAcquireSems) {
        if (semaphore) api.vkDestroySemaphore(device, semaphore, nullptr);
      }
    }
    retiredAcquireSems.clear();
  }

  auto destroySlotUploadImage(Slot& slot) -> void {
    if (slot.uploadImage && device && api.vkDestroyImage) api.vkDestroyImage(device, slot.uploadImage, nullptr);
    slot.uploadImage = VK_NULL_HANDLE;
    if (slot.uploadMemory && device && api.vkFreeMemory) api.vkFreeMemory(device, slot.uploadMemory, nullptr);
    slot.uploadMemory = VK_NULL_HANDLE;
    slot.uploadWidth = 0;
    slot.uploadHeight = 0;
  }

  auto destroySwapchainObjects() -> void {
    if (device && api.vkDestroySemaphore) {
      for (auto semaphore : imageRenderedSems) {
        if (semaphore) api.vkDestroySemaphore(device, semaphore, nullptr);
      }
    }
    imageRenderedSems.clear();
    swapImages.clear();
    if (swapchain && device && api.vkDestroySwapchainKHR) api.vkDestroySwapchainKHR(device, swapchain, nullptr);
    swapchain = VK_NULL_HANDLE;
    swapExtent = {};
    swapFormat = VK_FORMAT_UNDEFINED;
    swapImageCount = 0;
  }

  auto releaseSurface() -> void {
    if (device && !deviceLost) waitIdle();
    destroySwapchainObjects();
    destroyRetiredAcquireSems();
    for (auto& slot : slots) {
      if (!slot.acquireSemPending) continue;
      slot.acquireSemPending = false;
      if (device && !deviceLost && api.vkDestroySemaphore && api.vkCreateSemaphore) {
        if (slot.acquireSem) {
          api.vkDestroySemaphore(device, slot.acquireSem, nullptr);
          slot.acquireSem = VK_NULL_HANDLE;
        }
        VkSemaphoreCreateInfo semaphoreInfo = made<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
        VkSemaphore replacement = VK_NULL_HANDLE;
        if (api.vkCreateSemaphore(device, &semaphoreInfo, nullptr, &replacement) != VK_SUCCESS || !replacement) {
          slot.acquireSem = VK_NULL_HANDLE;
          deviceLost = true;
        } else {
          slot.acquireSem = replacement;
        }
      }
    }
    for (auto& slot : slots) destroySlotUploadImage(slot);
    if (surface && instance && api.vkDestroySurfaceKHR) api.vkDestroySurfaceKHR(instance, surface, nullptr);
    surface = VK_NULL_HANDLE;
    boundWindow = nullptr;
    boundGeneration = 0;
    pending = false;
    swapchainDirty = false;
    suboptimalPolicy.onWindowChange();
  }

  auto shutdownDevice() -> void {
    releaseSurface();
    if (device) {
      destroySlots();
      if (commandPool && api.vkDestroyCommandPool) api.vkDestroyCommandPool(device, commandPool, nullptr);
      commandPool = VK_NULL_HANDLE;
      if (api.vkDestroyDevice) api.vkDestroyDevice(device, nullptr);
      device = VK_NULL_HANDLE;
    }
    for (auto& slot : slots) {
      slot.fence = VK_NULL_HANDLE;
      slot.acquireSem = VK_NULL_HANDLE;
      slot.acquireSemPending = false;
      slot.command = VK_NULL_HANDLE;
      slot.stagingBuffer = VK_NULL_HANDLE;
      slot.stagingMemory = VK_NULL_HANDLE;
      slot.mapped = nullptr;
      slot.capacity = 0;
      slot.allocSize = 0;
      slot.coherent = true;
      slot.uploadImage = VK_NULL_HANDLE;
      slot.uploadMemory = VK_NULL_HANDLE;
      slot.uploadWidth = 0;
      slot.uploadHeight = 0;
    }
    retiredAcquireSems.clear();
    if (instance) {
      if (api.vkDestroyInstance) api.vkDestroyInstance(instance, nullptr);
      instance = VK_NULL_HANDLE;
    }
    closeOwnedLoader();
    api = {};
    physical = VK_NULL_HANDLE;
    queue = VK_NULL_HANDLE;
    family = 0;
    displayTimingEnabled = false;
    displayTimingActive = false;
    presentTimingId = 0;
    frameIdx = 0;
    deviceLost = false;
  }

  auto failWindow(bool lost) -> bool {
    const bool firstFailure = !failedForWindow;
    failedForWindow = true;
    if (lost) deviceLost = true;
    releaseSurface();
    if (deviceLost) shutdownDevice();
    if (firstFailure) {
      __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
          "Host Vulkan: %s; falling back to the CPU window path", lost ? "device lost" : "presentation failed");
    }
    return false;
  }

  auto onWindowChanged() -> void {
    refreshProps();
    if (deviceLost) {
      shutdownDevice();
    } else {
      releaseSurface();
      if (deviceLost) shutdownDevice();
    }
    failedForWindow = false;
  }

  auto onWindowResized() -> void {
    suboptimalPolicy.onWindowChange();
    if (swapchain && swapchainIsStale()) swapchainDirty = true;
  }

  auto allocateMemory(VkDeviceSize size, std::uint32_t typeBits,
                      std::initializer_list<VkMemoryPropertyFlags> priorities, VkDeviceMemory& memory,
                      VkMemoryPropertyFlags* gotFlags = nullptr) -> bool {
    memory = VK_NULL_HANDLE;
    for (auto wanted : priorities) {
      for (std::uint32_t type = 0; type < memoryProperties.memoryTypeCount; ++type) {
        if (!(typeBits & (1u << type))) continue;
        const VkMemoryPropertyFlags flags = memoryProperties.memoryTypes[type].propertyFlags;
        if ((flags & wanted) != wanted) continue;
        VkMemoryAllocateInfo info = made<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        info.allocationSize = size;
        info.memoryTypeIndex = type;
        if (api.vkAllocateMemory(device, &info, nullptr, &memory) == VK_SUCCESS && memory) {
          if (gotFlags) *gotFlags = flags;
          return true;
        }
      }
    }
    memory = VK_NULL_HANDLE;
    return false;
  }

  auto initInstance() -> bool {
    if (!loaderFn) {
      if (activeGipa) {
        loaderFn = reinterpret_cast<PFN_vkGetInstanceProcAddr>(activeGipa);
      } else {
        if (!dlHandle) dlHandle = dlopen("libvulkan.so", RTLD_NOW);
        if (!dlHandle) return false;
        loaderFn = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(dlHandle, "vkGetInstanceProcAddr"));
        if (!loaderFn) {
          dlclose(dlHandle);
          dlHandle = nullptr;
          return false;
        }
      }
    }
    if (!loaderFn) return false;
    api.vkGetInstanceProcAddr = loaderFn;
    api.vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(loaderFn(nullptr, "vkCreateInstance"));
    api.vkEnumerateInstanceExtensionProperties =
        reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
            loaderFn(nullptr, "vkEnumerateInstanceExtensionProperties"));
    if (!api.vkCreateInstance || !api.vkEnumerateInstanceExtensionProperties) {
      closeOwnedLoader();
      api = {};
      return false;
    }

    std::uint32_t extensionCount = 0;
    if (api.vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr) != VK_SUCCESS) {
      closeOwnedLoader();
      api = {};
      return false;
    }
    std::vector<VkExtensionProperties> available(extensionCount);
    if (extensionCount &&
        api.vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, available.data()) != VK_SUCCESS) {
      closeOwnedLoader();
      api = {};
      return false;
    }
    bool hasSurface = false, hasAndroidSurface = false;
    for (const auto& extension : available) {
      if (!std::strcmp(extension.extensionName, VK_KHR_SURFACE_EXTENSION_NAME)) hasSurface = true;
      if (!std::strcmp(extension.extensionName, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME)) hasAndroidSurface = true;
    }
    if (!hasSurface || !hasAndroidSurface) {
      closeOwnedLoader();
      api = {};
      return false;
    }

    VkApplicationInfo application = made<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    application.pApplicationName = "Phobos";
    application.applicationVersion = 1;
    application.pEngineName = "Phobos";
    application.engineVersion = 1;
    auto enumerateVersion =
        reinterpret_cast<PFN_vkEnumerateInstanceVersion>(loaderFn(nullptr, "vkEnumerateInstanceVersion"));
    std::uint32_t version = VK_API_VERSION_1_0;
    if (enumerateVersion && enumerateVersion(&version) != VK_SUCCESS) version = VK_API_VERSION_1_0;
    application.apiVersion = version >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0;

    const char* instanceExtensions[2] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
    VkInstanceCreateInfo instanceInfo = made<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    instanceInfo.pApplicationInfo = &application;
    instanceInfo.enabledExtensionCount = 2;
    instanceInfo.ppEnabledExtensionNames = instanceExtensions;
    VkInstance created = VK_NULL_HANDLE;
    if (api.vkCreateInstance(&instanceInfo, nullptr, &created) != VK_SUCCESS || !created) {
      closeOwnedLoader();
      api = {};
      return false;
    }
    instance = created;

    bool ok = true;
#define PHOBOS_LOAD_INSTANCE(name) \
  api.name = reinterpret_cast<PFN_##name>(loaderFn(instance, #name)); \
  if (!api.name) ok = false;
    PHOBOS_HOST_VK_INSTANCE_FUNCS(PHOBOS_LOAD_INSTANCE)
    PHOBOS_HOST_VK_ANDROID_FUNCS(PHOBOS_LOAD_INSTANCE)
#undef PHOBOS_LOAD_INSTANCE
    if (!ok) {
      if (api.vkDestroyInstance) api.vkDestroyInstance(instance, nullptr);
      instance = VK_NULL_HANDLE;
      closeOwnedLoader();
      api = {};
      return false;
    }
    return true;
  }

  auto createSurface(ANativeWindow* win) -> bool {
    if (!instance || !win || !api.vkCreateAndroidSurfaceKHR) return false;
    VkAndroidSurfaceCreateInfoKHR info = made<VkAndroidSurfaceCreateInfoKHR>(VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR);
    info.window = win;
    VkSurfaceKHR created = VK_NULL_HANDLE;
    if (api.vkCreateAndroidSurfaceKHR(instance, &info, nullptr, &created) != VK_SUCCESS || !created) return false;
    surface = created;
    if (physical && api.vkGetPhysicalDeviceSurfaceSupportKHR) {
      VkBool32 supported = VK_FALSE;
      if (api.vkGetPhysicalDeviceSurfaceSupportKHR(physical, family, surface, &supported) != VK_SUCCESS ||
          !supported) {
        if (api.vkDestroySurfaceKHR) api.vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
        return false;
      }
    }
    return true;
  }

  auto createSlots() -> bool {
    for (auto& slot : slots) {
      VkCommandBuffer command = VK_NULL_HANDLE;
      VkCommandBufferAllocateInfo alloc = made<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
      alloc.commandPool = commandPool;
      alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      alloc.commandBufferCount = 1;
      if (api.vkAllocateCommandBuffers(device, &alloc, &command) != VK_SUCCESS || !command) return false;
      slot.command = command;

      VkFence fence = VK_NULL_HANDLE;
      VkFenceCreateInfo fenceInfo = made<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
      fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
      if (api.vkCreateFence(device, &fenceInfo, nullptr, &fence) != VK_SUCCESS || !fence) return false;
      slot.fence = fence;

      VkSemaphore semaphore = VK_NULL_HANDLE;
      VkSemaphoreCreateInfo semaphoreInfo = made<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
      if (api.vkCreateSemaphore(device, &semaphoreInfo, nullptr, &semaphore) != VK_SUCCESS || !semaphore) {
        return false;
      }
      slot.acquireSem = semaphore;
    }
    return true;
  }

  auto initDevice() -> bool {
    if (!instance || !surface) return false;
    std::uint32_t deviceCount = 0;
    if (api.vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr) != VK_SUCCESS || deviceCount == 0) {
      return false;
    }
    std::vector<VkPhysicalDevice> devices(deviceCount);
    if (api.vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data()) != VK_SUCCESS) return false;

    VkPhysicalDevice bestPhysical = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties bestProps{};
    std::uint32_t bestFamily = 0;
    bool bestTiming = false;
    int bestScore = 0;
    for (auto candidate : devices) {
      VkPhysicalDeviceProperties props{};
      api.vkGetPhysicalDeviceProperties(candidate, &props);
      VkFormatProperties formatProps{};
      api.vkGetPhysicalDeviceFormatProperties(candidate, VK_FORMAT_R8G8B8A8_UNORM, &formatProps);
      const VkFormatFeatureFlags neededFeatures =
          VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
      if ((formatProps.optimalTilingFeatures & neededFeatures) != neededFeatures) continue;

      std::uint32_t extCount = 0;
      if (api.vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extCount, nullptr) != VK_SUCCESS ||
          extCount == 0) {
        continue;
      }
      std::vector<VkExtensionProperties> exts(extCount);
      if (api.vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extCount, exts.data()) != VK_SUCCESS) continue;
      bool hasSwapchain = false, hasTiming = false;
      for (const auto& ext : exts) {
        if (!std::strcmp(ext.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) hasSwapchain = true;
#ifdef PHOBOS_HOST_HAVE_DISPLAY_TIMING
        if (!std::strcmp(ext.extensionName, VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)) hasTiming = true;
#endif
      }
      if (!hasSwapchain) continue;

      std::uint32_t familyCount = 0;
      api.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
      if (!familyCount) continue;
      std::vector<VkQueueFamilyProperties> families(familyCount);
      api.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
      bool foundFamily = false;
      std::uint32_t chosenFamily = 0;
      for (std::uint32_t index = 0; index < familyCount; ++index) {
        const VkQueueFlags needed = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_TRANSFER_BIT;
        if ((families[index].queueFlags & needed) != needed) continue;
        VkBool32 supported = VK_FALSE;
        if (api.vkGetPhysicalDeviceSurfaceSupportKHR(candidate, index, surface, &supported) != VK_SUCCESS ||
            !supported) {
          continue;
        }
        foundFamily = true;
        chosenFamily = index;
        break;
      }
      if (!foundFamily) continue;

      int score = 1;
      if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score = 3;
      else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 2;
      if (score > bestScore) {
        bestScore = score;
        bestPhysical = candidate;
        bestProps = props;
        bestFamily = chosenFamily;
        bestTiming = hasTiming;
      }
    }
    if (!bestPhysical) return false;

    physical = bestPhysical;
    family = bestFamily;
    api.vkGetPhysicalDeviceMemoryProperties(physical, &memoryProperties);
    nonCoherentAtomSize = bestProps.limits.nonCoherentAtomSize ? bestProps.limits.nonCoherentAtomSize : 64;
    displayTimingEnabled = bestTiming;
    displayTimingActive = displayTimingEnabled && displayTimingPreferred;

    std::vector<const char*> deviceExtensions;
    deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
#ifdef PHOBOS_HOST_HAVE_DISPLAY_TIMING
    if (bestTiming) deviceExtensions.push_back(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
#endif

    float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo = made<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
    queueInfo.queueFamilyIndex = family;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    VkDeviceCreateInfo deviceInfo = made<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = static_cast<std::uint32_t>(deviceExtensions.size());
    deviceInfo.ppEnabledExtensionNames = deviceExtensions.data();
    VkDevice created = VK_NULL_HANDLE;
    if (api.vkCreateDevice(physical, &deviceInfo, nullptr, &created) != VK_SUCCESS || !created) {
      physical = VK_NULL_HANDLE;
      displayTimingEnabled = false;
      displayTimingActive = false;
      return false;
    }
    device = created;

    bool ok = true;
#define PHOBOS_LOAD_DEVICE(name) \
  api.name = reinterpret_cast<PFN_##name>(api.vkGetDeviceProcAddr(device, #name)); \
  if (!api.name) ok = false;
    PHOBOS_HOST_VK_DEVICE_FUNCS(PHOBOS_LOAD_DEVICE)
#undef PHOBOS_LOAD_DEVICE
    auto cleanupPartial = [&]() -> bool {
      destroySlots();
      if (commandPool && api.vkDestroyCommandPool) api.vkDestroyCommandPool(device, commandPool, nullptr);
      commandPool = VK_NULL_HANDLE;
      if (api.vkDestroyDevice) api.vkDestroyDevice(device, nullptr);
      device = VK_NULL_HANDLE;
      queue = VK_NULL_HANDLE;
      physical = VK_NULL_HANDLE;
      displayTimingEnabled = false;
      displayTimingActive = false;
      return false;
    };
    if (!ok) return cleanupPartial();

    api.vkGetDeviceQueue(device, family, 0, &queue);
    if (!queue) return cleanupPartial();

    VkCommandPoolCreateInfo poolInfo = made<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = family;
    VkCommandPool pool = VK_NULL_HANDLE;
    if (api.vkCreateCommandPool(device, &poolInfo, nullptr, &pool) != VK_SUCCESS || !pool) return cleanupPartial();
    commandPool = pool;
    if (!createSlots()) return cleanupPartial();
    frameIdx = 0;
    return true;
  }

  auto computeExtent(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D& extent) const -> bool {
    if (caps.currentExtent.width != 0xFFFFFFFFu) {
      extent = caps.currentExtent;
    } else {
      const int rawW = boundWindow ? ANativeWindow_getWidth(boundWindow) : 0;
      const int rawH = boundWindow ? ANativeWindow_getHeight(boundWindow) : 0;
      std::uint32_t width = rawW > 0 ? static_cast<std::uint32_t>(rawW) : 0;
      std::uint32_t height = rawH > 0 ? static_cast<std::uint32_t>(rawH) : 0;
      width = std::max<std::uint32_t>(caps.minImageExtent.width,
                                      std::min<std::uint32_t>(width, caps.maxImageExtent.width));
      height = std::max<std::uint32_t>(caps.minImageExtent.height,
                                       std::min<std::uint32_t>(height, caps.maxImageExtent.height));
      extent = {width, height};
    }
    return extent.width != 0 && extent.height != 0;
  }

  auto formatSupportsBlitDst(VkFormat format) const -> bool {
    VkFormatProperties props{};
    api.vkGetPhysicalDeviceFormatProperties(physical, format, &props);
    return (props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) != 0;
  }

  auto planSwapchain(SwapchainPlan& plan) -> SwapchainOutcome {
    if (!surface || !physical) return SwapchainOutcome::Fatal;
    VkSurfaceCapabilitiesKHR caps{};
    if (api.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps) != VK_SUCCESS) {
      return SwapchainOutcome::Fatal;
    }
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return SwapchainOutcome::Fatal;
    VkExtent2D extent{};
    if (!computeExtent(caps, extent)) return SwapchainOutcome::Retry;

    std::uint32_t formatCount = 0;
    if (api.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatCount, nullptr) != VK_SUCCESS ||
        formatCount == 0) {
      return SwapchainOutcome::Fatal;
    }
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    if (api.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatCount, formats.data()) != VK_SUCCESS) {
      return SwapchainOutcome::Fatal;
    }
    if (formats.empty()) return SwapchainOutcome::Fatal;

    const bool singleUndefined = formats.size() == 1 && formats[0].format == VK_FORMAT_UNDEFINED;
    auto chooseFormat = [&](VkFormat target, VkSurfaceFormatKHR& chosen) -> bool {
      if (!formatSupportsBlitDst(target)) return false;
      if (singleUndefined) {
        chosen.format = target;
        chosen.colorSpace = formats[0].colorSpace;
        return true;
      }
      bool found = false;
      VkSurfaceFormatKHR fallback{};
      for (const auto& format : formats) {
        if (format.format != target) continue;
        if (format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
          chosen = format;
          return true;
        }
        if (!found) {
          fallback = format;
          found = true;
        }
      }
      if (found) chosen = fallback;
      return found;
    };
    VkSurfaceFormatKHR surfaceFormat{};
    if (!chooseFormat(VK_FORMAT_R8G8B8A8_UNORM, surfaceFormat) &&
        !chooseFormat(VK_FORMAT_B8G8R8A8_UNORM, surfaceFormat)) {
      return SwapchainOutcome::Fatal;
    }

    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    std::uint32_t modeCount = 0;
    if (api.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &modeCount, nullptr) == VK_SUCCESS &&
        modeCount > 0) {
      std::vector<VkPresentModeKHR> modes(modeCount);
      if (api.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &modeCount, modes.data()) == VK_SUCCESS) {
        for (auto mode : modes) {
          if (mode == VK_PRESENT_MODE_MAILBOX_KHR) {
            presentMode = mode;
            break;
          }
        }
      }
    }

    plan.format = surfaceFormat;
    plan.extent = extent;
    plan.presentMode = presentMode;
    plan.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                            ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                            : caps.currentTransform;
    if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) {
      plan.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    } else if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) {
      plan.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    } else {
      plan.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
      for (std::uint32_t bit = 1; bit <= 8; bit <<= 1) {
        if (caps.supportedCompositeAlpha & bit) {
          plan.compositeAlpha = static_cast<VkCompositeAlphaFlagBitsKHR>(bit);
          break;
        }
      }
    }
    plan.imageCount = hostSelectSwapchainImageCount(caps.minImageCount, caps.maxImageCount);
    return SwapchainOutcome::Ok;
  }

  auto installSwapchain(const SwapchainPlan& plan) -> SwapchainOutcome {
    VkSwapchainCreateInfoKHR info = made<VkSwapchainCreateInfoKHR>(VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR);
    info.surface = surface;
    info.minImageCount = plan.imageCount;
    info.imageFormat = plan.format.format;
    info.imageColorSpace = plan.format.colorSpace;
    info.imageExtent = plan.extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = plan.preTransform;
    info.compositeAlpha = plan.compositeAlpha;
    info.presentMode = plan.presentMode;
    info.clipped = VK_TRUE;
    info.oldSwapchain = VK_NULL_HANDLE;
    VkSwapchainKHR created = VK_NULL_HANDLE;
    if (api.vkCreateSwapchainKHR(device, &info, nullptr, &created) != VK_SUCCESS || !created) {
      return SwapchainOutcome::Fatal;
    }
    std::uint32_t imageCount = 0;
    if (api.vkGetSwapchainImagesKHR(device, created, &imageCount, nullptr) != VK_SUCCESS || imageCount == 0) {
      if (api.vkDestroySwapchainKHR) api.vkDestroySwapchainKHR(device, created, nullptr);
      return SwapchainOutcome::Fatal;
    }
    std::vector<VkImage> images(imageCount);
    if (api.vkGetSwapchainImagesKHR(device, created, &imageCount, images.data()) != VK_SUCCESS) {
      if (api.vkDestroySwapchainKHR) api.vkDestroySwapchainKHR(device, created, nullptr);
      return SwapchainOutcome::Fatal;
    }
    images.resize(imageCount);
    std::vector<VkSemaphore> renderedSems;
    renderedSems.reserve(imageCount);
    for (std::uint32_t i = 0; i < imageCount; ++i) {
      VkSemaphore semaphore = VK_NULL_HANDLE;
      VkSemaphoreCreateInfo semaphoreInfo = made<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
      if (api.vkCreateSemaphore(device, &semaphoreInfo, nullptr, &semaphore) != VK_SUCCESS || !semaphore) {
        for (auto createdSem : renderedSems) api.vkDestroySemaphore(device, createdSem, nullptr);
        api.vkDestroySwapchainKHR(device, created, nullptr);
        return SwapchainOutcome::Fatal;
      }
      renderedSems.push_back(semaphore);
    }

    swapchain = created;
    swapImages = std::move(images);
    imageRenderedSems = std::move(renderedSems);
    swapExtent = plan.extent;
    swapFormat = plan.format.format;
    swapPresentMode = plan.presentMode;
    swapImageCount = imageCount;
    swapchainDirty = false;
    suboptimalPolicy.onSwapchainChange();
    statsSwapRebuilds++;
    __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
        "Host Vulkan: VK_GOOGLE_display_timing=%s displayTimingTimestamp=%s presentMode=%s images=%u extent=%ux%u format=%u",
        displayTimingEnabled ? "enabled" : "disabled", displayTimingActive ? "active" : "inactive",
        presentModeName(plan.presentMode), static_cast<unsigned>(imageCount),
        static_cast<unsigned>(plan.extent.width), static_cast<unsigned>(plan.extent.height),
        static_cast<unsigned>(plan.format.format));
    return SwapchainOutcome::Ok;
  }

  auto createSwapchain() -> SwapchainOutcome {
    SwapchainPlan plan{};
    const SwapchainOutcome planned = planSwapchain(plan);
    if (planned != SwapchainOutcome::Ok) return planned;
    if (device && !deviceLost) {
      if (!waitIdle()) return SwapchainOutcome::Fatal;
    }
    destroySwapchainObjects();
    destroyRetiredAcquireSems();
    return installSwapchain(plan);
  }

  auto swapchainIsStale() const -> bool {
    if (!surface || !swapchain || !physical) return true;
    VkSurfaceCapabilitiesKHR caps{};
    if (api.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps) != VK_SUCCESS) return true;
    VkExtent2D extent{};
    if (!computeExtent(caps, extent)) return true;
    if (extent.width != swapExtent.width || extent.height != swapExtent.height) return true;
    std::uint32_t formatCount = 0;
    if (api.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatCount, nullptr) != VK_SUCCESS ||
        formatCount == 0) {
      return true;
    }
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    if (api.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &formatCount, formats.data()) != VK_SUCCESS) {
      return true;
    }
    if (formats.empty()) return true;
    if (formats.size() == 1 && formats[0].format == VK_FORMAT_UNDEFINED) return false;
    for (const auto& format : formats) {
      if (format.format == swapFormat) return false;
    }
    return true;
  }

  auto ensureReady() -> bool {
    if (!instance && !initInstance()) return failWindow(false);
    if (!boundWindow) return false;
    if (!surface && !createSurface(boundWindow)) return failWindow(false);
    if (!device && !initDevice()) return failWindow(false);
    if (!swapchain) {
      const SwapchainOutcome outcome = createSwapchain();
      if (outcome == SwapchainOutcome::Fatal) return failWindow(deviceLost);
      if (outcome == SwapchainOutcome::Retry) {
        // Zero-sized window: let go of the surface so the CPU fallback can safely lock the window.
        releaseSurface();
        return false;
      }
    }
    return true;
  }

  auto ensureSlotStaging(Slot& slot, std::uint64_t needed) -> bool {
    if (slot.stagingBuffer && slot.capacity >= needed && !hostShouldShrinkStaging(slot.capacity, needed)) return true;
    destroySlotStaging(slot);

    VkBuffer buffer = VK_NULL_HANDLE;
    VkBufferCreateInfo bufferInfo = made<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    bufferInfo.size = static_cast<VkDeviceSize>(needed);
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (api.vkCreateBuffer(device, &bufferInfo, nullptr, &buffer) != VK_SUCCESS || !buffer) {
      destroySlotStaging(slot);
      return false;
    }
    VkMemoryRequirements requirements{};
    api.vkGetBufferMemoryRequirements(device, buffer, &requirements);
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkMemoryPropertyFlags flags{};
    if (!allocateMemory(requirements.size, requirements.memoryTypeBits,
                        {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT |
                             VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT},
                        memory, &flags)) {
      if (api.vkDestroyBuffer) api.vkDestroyBuffer(device, buffer, nullptr);
      destroySlotStaging(slot);
      return false;
    }
    if (api.vkBindBufferMemory(device, buffer, memory, 0) != VK_SUCCESS) {
      if (api.vkFreeMemory) api.vkFreeMemory(device, memory, nullptr);
      if (api.vkDestroyBuffer) api.vkDestroyBuffer(device, buffer, nullptr);
      destroySlotStaging(slot);
      return false;
    }
    void* mapped = nullptr;
    if (api.vkMapMemory(device, memory, 0, requirements.size, 0, &mapped) != VK_SUCCESS || !mapped) {
      if (api.vkFreeMemory) api.vkFreeMemory(device, memory, nullptr);
      if (api.vkDestroyBuffer) api.vkDestroyBuffer(device, buffer, nullptr);
      destroySlotStaging(slot);
      return false;
    }
    slot.stagingBuffer = buffer;
    slot.stagingMemory = memory;
    slot.mapped = mapped;
    slot.capacity = needed;
    slot.allocSize = static_cast<std::uint64_t>(requirements.size);
    slot.coherent = (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
    return true;
  }

  auto flushStaging(Slot& slot, std::uint64_t needed) -> bool {
    if (slot.coherent) return true;
    if (!api.vkFlushMappedMemoryRanges || !slot.stagingMemory) return false;
    const VkDeviceSize atom = nonCoherentAtomSize ? nonCoherentAtomSize : 64;
    const VkDeviceSize aligned = ((static_cast<VkDeviceSize>(needed) + atom - 1) / atom) * atom;
    VkMappedMemoryRange range = made<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
    range.memory = slot.stagingMemory;
    range.offset = 0;
    if (aligned >= slot.allocSize) {
      range.size = VK_WHOLE_SIZE;
    } else {
      range.size = aligned;
    }
    return api.vkFlushMappedMemoryRanges(device, 1, &range) == VK_SUCCESS;
  }

  auto ensureSlotUploadImage(Slot& slot, std::uint32_t width, std::uint32_t height) -> bool {
    if (slot.uploadImage && slot.uploadWidth == width && slot.uploadHeight == height) return true;
    // tryLockFrame() already waited on slot.fence, which is not reset until submit, so the slot's
    // previous image use is already retired.
    destroySlotUploadImage(slot);
    VkImage image = VK_NULL_HANDLE;
    VkImageCreateInfo imageInfo = made<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
    imageInfo.extent = {width, height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (api.vkCreateImage(device, &imageInfo, nullptr, &image) != VK_SUCCESS || !image) return false;
    VkMemoryRequirements requirements{};
    api.vkGetImageMemoryRequirements(device, image, &requirements);
    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (!allocateMemory(requirements.size, requirements.memoryTypeBits,
                        {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0}, memory)) {
      api.vkDestroyImage(device, image, nullptr);
      return false;
    }
    if (api.vkBindImageMemory(device, image, memory, 0) != VK_SUCCESS) {
      api.vkFreeMemory(device, memory, nullptr);
      api.vkDestroyImage(device, image, nullptr);
      return false;
    }
    slot.uploadImage = image;
    slot.uploadMemory = memory;
    slot.uploadWidth = width;
    slot.uploadHeight = height;
    return true;
  }

  auto recordBarrier(VkCommandBuffer command, VkImage image, VkImageLayout oldLayout, VkImageLayout newLayout,
                     VkPipelineStageFlags srcStage, VkAccessFlags srcAccess, VkPipelineStageFlags dstStage,
                     VkAccessFlags dstAccess) -> void {
    VkImageMemoryBarrier barrier = made<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
    barrier.srcAccessMask = srcAccess;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    api.vkCmdPipelineBarrier(command, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
  }

  auto retireAcquireSemaphore(Slot& slot) -> bool {
    if (!device || !api.vkCreateSemaphore) return false;
    VkSemaphore replacement = VK_NULL_HANDLE;
    VkSemaphoreCreateInfo info = made<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
    if (api.vkCreateSemaphore(device, &info, nullptr, &replacement) != VK_SUCCESS || !replacement) return false;
    if (slot.acquireSem) retiredAcquireSems.push_back(slot.acquireSem);
    slot.acquireSem = replacement;
    slot.acquireSemPending = false;
    return true;
  }

  auto acquireImage(Slot& slot, std::uint32_t& imageIndex) -> VkResult {
    const auto start = statsEnabled ? Clock::now() : Clock::time_point{};
    VkResult result = api.vkAcquireNextImageKHR(device, swapchain, 200'000'000ull, slot.acquireSem,
                                                VK_NULL_HANDLE, &imageIndex);
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) slot.acquireSemPending = true;
    if (statsEnabled) statsAcquireNs += elapsedNs(start);
    return result;
  }

  auto tryLockFrame(ANativeWindow* win, std::int64_t gen, std::uint32_t width, std::uint32_t height,
                    Frame& frame) -> bool {
    if (failedForWindow || !win || width == 0 || height == 0) return false;
    const std::uint64_t needed = hostStagingBytesNeeded(width, height);
    if (needed == 0) return false;
    if (win != boundWindow || gen != boundGeneration) {
      refreshProps();
      if (deviceLost) {
        shutdownDevice();
      } else {
        releaseSurface();
        if (deviceLost) shutdownDevice();
      }
      boundWindow = win;
      boundGeneration = gen;
    }
    if (!enabled) return false;
    if (deviceLost) shutdownDevice();
    if (pending) return false;
    if (!ensureReady()) return false;

    auto& slot = slots[frameIdx];
    const VkResult waitResult = api.vkWaitForFences(device, 1, &slot.fence, VK_TRUE, 200'000'000ull);
    if (waitResult != VK_SUCCESS) return failWindow(waitResult == VK_ERROR_DEVICE_LOST);
    if (!ensureSlotStaging(slot, needed)) return failWindow(false);

    pending = true;
    pendingSlot = frameIdx;
    pendingWidth = width;
    pendingHeight = height;
    frame.pixels = static_cast<std::uint32_t*>(slot.mapped);
    frame.stride = width;
    return true;
  }

  auto maybeLogStats() -> void {
    if (!statsEnabled) return;
    const auto now = Clock::now();
    if (statsWindowStart.time_since_epoch().count() == 0) {
      statsWindowStart = now;
      return;
    }
    if (now - statsWindowStart < std::chrono::seconds(1)) return;
    statsWindowStart = now;
    __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
        "Host VK stats: presents=%u uploadUs=%llu submitUs=%llu queuePresentUs=%llu maxQueuePresentUs=%llu acquireUs=%llu swapRebuilds=%u",
        static_cast<unsigned>(statsPresents), static_cast<unsigned long long>(statsUploadNs / 1000),
        static_cast<unsigned long long>(statsSubmitNs / 1000),
        static_cast<unsigned long long>(statsQueuePresentNs / 1000),
        static_cast<unsigned long long>(statsMaxQueuePresentNs / 1000),
        static_cast<unsigned long long>(statsAcquireNs / 1000), static_cast<unsigned>(statsSwapRebuilds));
    resetStatsWindow();
  }

  auto unlockFrame() -> void {
    if (!pending) return;
    pending = false;
    if (!device || !queue) return;
    auto& slot = slots[pendingSlot];
    const std::uint32_t width = pendingWidth;
    const std::uint32_t height = pendingHeight;
    const std::uint64_t needed = hostStagingBytesNeeded(width, height);
    if (needed == 0 || !slot.mapped) return;

    if (!slot.coherent && !flushStaging(slot, needed)) {
      failWindow(false);
      return;
    }

    if (swapchainDirty || !swapchain) {
      const SwapchainOutcome outcome = createSwapchain();
      if (outcome == SwapchainOutcome::Retry) {
        swapchainDirty = true;
        return;  // zero-sized window: leave the fence untouched
      }
      if (outcome == SwapchainOutcome::Fatal) {
        failWindow(deviceLost);
        return;
      }
    }

    if (!ensureSlotUploadImage(slot, width, height)) {
      failWindow(deviceLost);
      return;
    }

    std::uint32_t imageIndex = 0;
    VkResult acquireResult = acquireImage(slot, imageIndex);
    if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR) {
      suboptimalPolicy.onOutOfDate();
      swapchainDirty = true;
      const SwapchainOutcome outcome = createSwapchain();
      if (outcome == SwapchainOutcome::Retry) {
        swapchainDirty = true;
        return;
      }
      if (outcome == SwapchainOutcome::Fatal) {
        failWindow(deviceLost);
        return;
      }
      acquireResult = acquireImage(slot, imageIndex);
    } else if (acquireResult == VK_SUBOPTIMAL_KHR) {
      if (suboptimalPolicy.needsStaleQuery()) {
        const bool stale = swapchainIsStale();
        if (suboptimalPolicy.observe(stale)) {
          if (!retireAcquireSemaphore(slot)) {
            failWindow(false);
            return;
          }
          swapchainDirty = true;
          const SwapchainOutcome outcome = createSwapchain();
          if (outcome == SwapchainOutcome::Retry) {
            swapchainDirty = true;
            return;
          }
          if (outcome == SwapchainOutcome::Fatal) {
            failWindow(deviceLost);
            return;
          }
          acquireResult = acquireImage(slot, imageIndex);
        }
      }
    }
    if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR) {
      suboptimalPolicy.onOutOfDate();
      swapchainDirty = true;
      return;
    }
    if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR) {
      failWindow(acquireResult == VK_ERROR_DEVICE_LOST);
      return;
    }
    if (!swapchain || imageIndex >= swapImages.size() || imageIndex >= imageRenderedSems.size() ||
        !imageRenderedSems[imageIndex]) {
      failWindow(false);
      return;
    }

    const auto recordStart = statsEnabled ? Clock::now() : Clock::time_point{};
    if (api.vkResetCommandBuffer(slot.command, 0) != VK_SUCCESS) {
      failWindow(false);
      return;
    }
    VkCommandBufferBeginInfo beginInfo = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (api.vkBeginCommandBuffer(slot.command, &beginInfo) != VK_SUCCESS) {
      failWindow(false);
      return;
    }
    recordBarrier(slot.command, slot.uploadImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = 0;
    copy.bufferRowLength = 0;
    copy.bufferImageHeight = 0;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {0, 0, 0};
    copy.imageExtent = {width, height, 1};
    api.vkCmdCopyBufferToImage(slot.command, slot.stagingBuffer, slot.uploadImage,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    recordBarrier(slot.command, slot.uploadImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_ACCESS_TRANSFER_READ_BIT);
    const VkImage swapImage = swapImages[imageIndex];
    recordBarrier(slot.command, swapImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[0] = {0, 0, 0};
    blit.srcOffsets[1] = {static_cast<std::int32_t>(width), static_cast<std::int32_t>(height), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[0] = {0, 0, 0};
    blit.dstOffsets[1] = {static_cast<std::int32_t>(swapExtent.width),
                          static_cast<std::int32_t>(swapExtent.height), 1};
    api.vkCmdBlitImage(slot.command, slot.uploadImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swapImage,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    recordBarrier(slot.command, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
    if (api.vkEndCommandBuffer(slot.command) != VK_SUCCESS) {
      failWindow(false);
      return;
    }
    if (statsEnabled) statsUploadNs += elapsedNs(recordStart);

    if (api.vkResetFences(device, 1, &slot.fence) != VK_SUCCESS) {
      failWindow(true);
      return;
    }
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &slot.acquireSem;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &slot.command;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &imageRenderedSems[imageIndex];
    const auto submitStart = statsEnabled ? Clock::now() : Clock::time_point{};
    const VkResult submitResult = api.vkQueueSubmit(queue, 1, &submit, slot.fence);
    if (statsEnabled) statsSubmitNs += elapsedNs(submitStart);
    if (submitResult != VK_SUCCESS) {
      // A failed submit leaves the reset fence unsignalled; tear the device down for a clean next session.
      failWindow(true);
      return;
    }
    slot.acquireSemPending = false;

    VkPresentInfoKHR presentInfo = made<VkPresentInfoKHR>(VK_STRUCTURE_TYPE_PRESENT_INFO_KHR);
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &imageRenderedSems[imageIndex];
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &swapchain;
    presentInfo.pImageIndices = &imageIndex;
#ifdef PHOBOS_HOST_HAVE_DISPLAY_TIMING
    VkPresentTimeGOOGLE presentTime{};
    VkPresentTimesInfoGOOGLE presentTimes{};
    if (displayTimingEnabled && displayTimingActive) {
      timespec ts{};
      if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        const std::uint64_t nowNs =
            static_cast<std::uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<std::uint64_t>(ts.tv_nsec);
        presentTime.presentID = hostNextDisplayTimingPresentId(presentTimingId);
        presentTime.desiredPresentTime = hostDisplayTimingDesiredPresentTimeNs(nowNs, displayTimingActive);
        presentTimes.sType = VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE;
        presentTimes.swapchainCount = 1;
        presentTimes.pTimes = &presentTime;
        presentInfo.pNext = &presentTimes;
      }
    }
#endif
    const auto presentStart = statsEnabled ? Clock::now() : Clock::time_point{};
    const VkResult presentResult = api.vkQueuePresentKHR(queue, &presentInfo);
    if (statsEnabled) {
      const std::uint64_t presentNs = elapsedNs(presentStart);
      statsQueuePresentNs += presentNs;
      if (presentNs > statsMaxQueuePresentNs) statsMaxQueuePresentNs = presentNs;
    }

    frameIdx = (frameIdx + 1) % HostMaxFramesInFlight;
    if (presentResult == VK_ERROR_OUT_OF_DATE_KHR) {
      suboptimalPolicy.onOutOfDate();
      swapchainDirty = true;
    } else if (presentResult == VK_SUCCESS) {
      suboptimalPolicy.onSuccess();
      statsPresents++;
    } else if (presentResult == VK_SUBOPTIMAL_KHR) {
      statsPresents++;
      if (suboptimalPolicy.needsStaleQuery()) {
        const bool stale = swapchainIsStale();
        if (suboptimalPolicy.observe(stale)) swapchainDirty = true;
      }
    } else {
      maybeLogStats();
      failWindow(presentResult == VK_ERROR_DEVICE_LOST);
      return;
    }
    maybeLogStats();
  }

  auto onLoaderChanged(void* newGipa) -> void {
    if (newGipa == activeGipa) return;
    shutdownDevice();
    activeGipa = newGipa;
  }
};

PhobosVulkanPresenter::PhobosVulkanPresenter() : impl_(new Impl) {}

PhobosVulkanPresenter::~PhobosVulkanPresenter() {
  if (impl_) {
    impl_->shutdownDevice();
    delete impl_;
    impl_ = nullptr;
  }
}

auto PhobosVulkanPresenter::onWindowChanged() -> void { impl_->onWindowChanged(); }
auto PhobosVulkanPresenter::onWindowResized() -> void { impl_->onWindowResized(); }
auto PhobosVulkanPresenter::releaseSurface() -> void { impl_->releaseSurface(); }
auto PhobosVulkanPresenter::tryLockFrame(ANativeWindow* win, std::int64_t gen, std::uint32_t width,
                                         std::uint32_t height, Frame& frame) -> bool {
  return impl_->tryLockFrame(win, gen, width, height, frame);
}
auto PhobosVulkanPresenter::unlockFrame() -> void { impl_->unlockFrame(); }
auto PhobosVulkanPresenter::onLoaderChanged(void* newGipa) -> void { impl_->onLoaderChanged(newGipa); }
auto PhobosVulkanPresenter::shutdownDevice() -> void { impl_->shutdownDevice(); }

}  // namespace phobos::host

#endif  // defined(__ANDROID__)
