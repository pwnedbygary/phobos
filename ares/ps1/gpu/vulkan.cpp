//Opt-in hardware Vulkan renderer for the PlayStation GPU (Track 5).
//
//A DuckStation-style hardware triangle + colour-attachment renderer:
//  * vramColorImage: RGBA8_UNORM colour target at 1024*N x 512*N storing exact 5-bit RGB levels
//    (c5/31) and the PS1 mask bit in alpha. All draws render directly into it through a batched
//    vertex-buffer TRIANGLE_LIST pipeline with hardware blending and stencil mask-bit handling.
//  * vramRawImage: R16_UINT authoritative 1x 16-bit VRAM image for texture/CLUT sampling, 24bpp
//    FMV scanout, CPU readbacks, save states and Software switches. GPU-written pages are resolved
//    lazily from the colour target only on genuine render-to-texture overlaps, readbacks or saves.
//  * At internalScale>1 the single colour target is N-times and keeps true subpixel triangle edges;
//    subpixel (0,0) of every Nx block is exact canonical 1x, so resolving down to rawImage is exact.
//
//The renderer has its own VK_NO_PROTOTYPES function table and lifecycle (nothing through volk or
//another core's globals), mirroring the PSP core's proven loader/device/swapchain handling.

//-------------------------------------------------------------------------------------------------------------------
//Hardware vertex/draw structures shared with the shaders (draw.vert / draw.frag).

struct HwVertex {
  f32 pos[2];
  s32 state[4];
  s32 colorBase[4];
  s32 colorDelta[4];
  s32 colorDelta2[4];
  s32 uvBase[4];
  s32 uvDelta[4];
  s32 tex0[4];
  s32 tex1[4];
  s32 tex2[4];
  s32 part0[4];
  s32 part1[4];
  s32 part2[4];
  s32 tri[6];   //raw 1x triangle vertices (v0,v1,v2) for Nx subpixel coverage
};
static_assert(sizeof(HwVertex) == 224);

struct HwDrawPush {
  u32 targetScale = 1;
  u32 hiMode = 0;
  u32 passFilter = 0;
  u32 filterParams = 0;  //bits 0..1 mode (0 nearest,1 bilinear,2 bilinear 3D only), bits 4..8 aniso cap
  f32 canvasW = 1024.0f;
  f32 canvasH = 512.0f;
};
static_assert(sizeof(HwDrawPush) == 24);

struct HwUnpackPush {
  u32 targetScale = 1;
  u32 rowBase = 0;
  u32 rows = 0;
  u32 width = 1024;
};
static_assert(sizeof(HwUnpackPush) == 16);

struct GPUScanPush {
  u32 depth = 0, divider = 0, displayStartX = 0, displayStartY = 0;
  u32 rangeX1 = 0, rangeX2 = 0, rangeY1 = 0, rangeY2 = 0;
  u32 pal = 0, disabled = 0, field = 0, interlace = 0, interleaved = 0;
  u32 activeX1 = 0, activeX2 = 0, activeY1 = 0, activeY2 = 0;
  u32 hiScale = 1, hiOutWidth = 0, hiOutHeight = 0;
  u32 viewX1 = 0, viewX2 = 0, viewY1 = 0, viewY2 = 0;
  u32 tileBits[8] = {};
};
static_assert(sizeof(GPUScanPush) == 128);

struct GPUPresentPush {
  u32 dstX = 0, dstY = 0, dstWidth = 0, dstHeight = 0;
  u32 extentWidth = 0, extentHeight = 0;
  u32 srcWidth = 0, srcHeight = 0;
  u32 depth = 0, divider = 1, displayStartX = 0, displayStartY = 0;
  u32 rangeX1 = 0, rangeY1 = 0, rangeX2 = 0, rangeY2 = 0;
  u32 pal = 0, disabled = 0, field = 0, interlace = 0, interleaved = 0;
  u32 activeX1 = 488, activeY1 = 16, activeY2 = 256;
  u32 viewX1 = 488, viewX2 = 3288, viewY1 = 16, viewY2 = 256;
  u32 hiScale = 1, pad = 0;
};
static_assert(sizeof(GPUPresentPush) == 120);

//-------------------------------------------------------------------------------------------------------------------
//Function table.

#define PS1_VULKAN_INSTANCE(F) \
  F(vkDestroyInstance) F(vkEnumeratePhysicalDevices) F(vkGetPhysicalDeviceProperties) \
  F(vkGetPhysicalDeviceFeatures) F(vkGetPhysicalDeviceQueueFamilyProperties) \
  F(vkGetPhysicalDeviceMemoryProperties) F(vkGetPhysicalDeviceFormatProperties) \
  F(vkEnumerateDeviceExtensionProperties) F(vkCreateDevice) F(vkGetDeviceProcAddr)
#define PS1_VULKAN_DEVICE(F) \
  F(vkDestroyDevice) F(vkGetDeviceQueue) F(vkDeviceWaitIdle) F(vkQueueWaitIdle) F(vkCreateBuffer) \
  F(vkDestroyBuffer) F(vkGetBufferMemoryRequirements) F(vkCreateImage) F(vkDestroyImage) \
  F(vkGetImageMemoryRequirements) F(vkAllocateMemory) F(vkFreeMemory) F(vkBindBufferMemory) \
  F(vkBindImageMemory) F(vkMapMemory) F(vkUnmapMemory) F(vkFlushMappedMemoryRanges) \
  F(vkInvalidateMappedMemoryRanges) F(vkCreateImageView) F(vkDestroyImageView) F(vkCreateSampler) \
  F(vkDestroySampler) F(vkCreateRenderPass) F(vkDestroyRenderPass) F(vkCreateFramebuffer) \
  F(vkDestroyFramebuffer) F(vkCreateShaderModule) F(vkDestroyShaderModule) \
  F(vkCreateDescriptorSetLayout) F(vkDestroyDescriptorSetLayout) F(vkCreatePipelineLayout) \
  F(vkDestroyPipelineLayout) F(vkCreateDescriptorPool) F(vkDestroyDescriptorPool) \
  F(vkAllocateDescriptorSets) F(vkFreeDescriptorSets) F(vkResetDescriptorPool) F(vkUpdateDescriptorSets) \
  F(vkCreateGraphicsPipelines) F(vkCreateComputePipelines) F(vkDestroyPipeline) F(vkCreatePipelineCache) F(vkDestroyPipelineCache) \
  F(vkGetPipelineCacheData) \
  F(vkCreateCommandPool) F(vkDestroyCommandPool) F(vkAllocateCommandBuffers) F(vkFreeCommandBuffers) \
  F(vkResetCommandBuffer) F(vkBeginCommandBuffer) F(vkEndCommandBuffer) F(vkCreateFence) \
  F(vkDestroyFence) F(vkWaitForFences) F(vkResetFences) F(vkQueueSubmit) F(vkCmdPipelineBarrier) \
  F(vkCmdCopyBuffer) F(vkCmdCopyBufferToImage) F(vkCmdCopyImageToBuffer) F(vkCmdCopyImage) \
  F(vkCmdBeginRenderPass) F(vkCmdEndRenderPass) F(vkCmdBindPipeline) F(vkCmdBindDescriptorSets) \
  F(vkCmdSetViewport) F(vkCmdSetScissor) F(vkCmdPushConstants) F(vkCmdDraw) F(vkCmdDispatch) F(vkCmdBlitImage) \
  F(vkCmdBindIndexBuffer) F(vkCmdBindVertexBuffers) F(vkCmdDrawIndexed) F(vkCmdClearAttachments) \
  F(vkCmdClearColorImage) F(vkCreateSemaphore) F(vkDestroySemaphore)
#define PS1_VULKAN_SURFACE(F) \
  F(vkDestroySurfaceKHR) F(vkGetPhysicalDeviceSurfaceSupportKHR) F(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
  F(vkGetPhysicalDeviceSurfaceFormatsKHR) F(vkGetPhysicalDeviceSurfacePresentModesKHR)
#define PS1_VULKAN_SWAPCHAIN(F) \
  F(vkCreateSwapchainKHR) F(vkDestroySwapchainKHR) F(vkGetSwapchainImagesKHR) F(vkAcquireNextImageKHR) \
  F(vkQueuePresentKHR) F(vkGetFenceStatus)

struct VulkanFunctions {
  PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
  PFN_vkCreateInstance vkCreateInstance = nullptr;
  PFN_vkEnumerateInstanceExtensionProperties vkEnumerateInstanceExtensionProperties = nullptr;
  #define F(name) PFN_##name name = nullptr;
  PS1_VULKAN_INSTANCE(F)
  PS1_VULKAN_DEVICE(F)
  PS1_VULKAN_SURFACE(F)
  PS1_VULKAN_SWAPCHAIN(F)
  #undef F
  #if defined(__ANDROID__)
  PFN_vkCreateAndroidSurfaceKHR vkCreateAndroidSurfaceKHR = nullptr;
  #endif
};

auto ps1SwapchainIsStale(const Ps1SwapchainStaleInfo& info) -> bool {
  if(!info.swapchainValid || !info.surfaceValid) return true;
  if(!info.capabilitiesValid) return true;
  if(!info.currentExtentWidth || !info.currentExtentHeight) return true;
  if(info.currentExtentWidth != info.swapExtentWidth || info.currentExtentHeight != info.swapExtentHeight) return true;
  if(info.singleUndefinedFormat) return false;
  return !info.formatMatches;
}

auto ps1SuboptimalSwapchainRebuild(bool stale, u32 rebuilds, u32 limit) -> bool {
  return stale && rebuilds < limit;
}

static auto ps1AsciiEqualIgnoreCase(const char* a, const char* b) -> bool {
  if(!a || !b) return false;
  while(*a && *b) {
    char ca = (*a >= 'A' && *a <= 'Z') ? *a + ('a' - 'A') : *a;
    char cb = (*b >= 'A' && *b <= 'Z') ? *b + ('a' - 'A') : *b;
    if(ca != cb) return false;
    a++;
    b++;
  }
  return *a == *b;
}

auto ps1DisplayTimingModeFromEnv(const char* value) -> u32 {
  if(!value || !value[0]) return 1;
  if(!std::strcmp(value, "0") || ps1AsciiEqualIgnoreCase(value, "off") ||
     ps1AsciiEqualIgnoreCase(value, "false")) return 0;
  return 1;
}

auto ps1DisplayTimingDesiredPresentTimeNs(u64 nowNs, bool enabled) -> u64 {
  return enabled ? nowNs + Ps1DisplayTimingMinLookaheadNs : 0;
}

auto ps1NextDisplayTimingPresentId(u32& current) -> u32 {
  current++;
  if(current == 0) current = 1;
  return current;
}

template<typename T> static auto made(VkStructureType type) -> T {
  T value{};
  value.sType = type;
  return value;
}

static auto ps1MaxInternalScaleForLimits(u32 maxImageDim2D, u32 maxFbWidth, u32 maxFbHeight,
                                         u32 maxViewportWidth, u32 maxViewportHeight) -> u32 {
  u32 limit = 4;
  if(maxImageDim2D) limit = std::min(limit, maxImageDim2D / 1024);
  if(maxFbWidth) limit = std::min(limit, maxFbWidth / 1024);
  if(maxFbHeight) limit = std::min(limit, maxFbHeight / 512);
  if(maxViewportWidth) limit = std::min(limit, maxViewportWidth / 1024);
  if(maxViewportHeight) limit = std::min(limit, maxViewportHeight / 512);
  if(maxImageDim2D) limit = std::min(limit, maxImageDim2D / 576);
  if(maxFbHeight) limit = std::min(limit, maxFbHeight / 576);
  if(maxViewportHeight) limit = std::min(limit, maxViewportHeight / 576);
  return limit >= 2 ? limit : 1;
}

using HwTileMask = std::array<u64, 64>;  //16x8-pixel VRAM tiles: 64x64 = 4096 bits

enum HwBlendKind : u8 {
  HwBlendNone = 0,
  HwBlendHalf = 1,
  HwBlendAdd = 2,
  HwBlendSub = 3,
  HwBlendDualHalf = 4,
  HwBlendDualAdd = 5,
  HwBlendCount = 6,
};
enum HwStencilKind : u8 {
  HwStencilOff = 0,
  HwStencilKeep = 1,
  HwStencilInc = 2,
  HwStencilCount = 3,
};

struct HwDraw {
  u32 first = 0, count = 0;
  s32 scissor[4]{};   // 1x pixel rectangle [x0,x1) x [y0,y1)
  s32 bbox[4]{};      // 1x clipped write bounding box [x0,x1) x [y0,y1)
  HwTileMask texPages{};  // 16x8-pixel VRAM tiles read as textures / copy source
  u32 texFlags = 0;
  bool textured = false;
  bool alpha = false;
  bool forceMask = false;
  bool checkMask = false;
  bool copy = false;
  bool fill = false;
  bool copyRawFast = false;
  bool rect = false;
  bool filterError = false;
  u8 semi = 0;
  u8 texDepth = 0;
  s32 drawOffsetX = 0, drawOffsetY = 0;
  u32 rawColor = 0;
  u32 copySrcX = 0, copySrcY = 0;
  u32 copyWidth = 0, copyHeight = 0;
  u32 copyDstX = 0, copyDstY = 0;
};

struct GPUVulkan;

struct GPUVulkan {
  struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    u8* mapped = nullptr;
    VkDeviceSize size = 0;
    bool coherent = true;
  };
  static constexpr u32 Slots = 2;
  struct Slot {
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool busy = false;
    Buffer vertices;
    Buffer upload;
  };
  struct ActiveBatch {
    bool open = false;
    Slot* slot = nullptr;
    std::vector<HwVertex> vertices;
    std::vector<HwDraw> draws;
  };

  GPU& gpu;
  VulkanFunctions vk;
  void* library = nullptr;
  PFN_vkGetInstanceProcAddr loader = nullptr;
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkPhysicalDeviceMemoryProperties memoryProperties{};
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  u32 family = 0;
  std::string deviceName;
  bool hasSurface = false;
  bool dualSrcBlend = false;
  bool familyCompute = false;
  bool computeUnpackSupported = false;
  bool selfCheckPassed = false;
  std::atomic<bool> failed{false};
  std::atomic<bool> lost{false};
  std::atomic<bool> suspended{false};
  std::string error;
  std::string pendingNotice;
  std::mutex noticeMutex;
  auto setPendingNotice(const char* text) -> void {
    if(!text || !*text) return;
    std::lock_guard lock(noticeMutex);
    pendingNotice = text;
  }

  //Persistent buffers.
  Buffer transfer;      //host-visible raw readback / command staging
  VkCommandPool commandPool = VK_NULL_HANDLE;
  VkCommandBuffer transferCommand = VK_NULL_HANDLE;
  VkFence transferFence = VK_NULL_HANDLE;
  Slot slots[Slots];
  u32 activeSlot = ~0u;
  ActiveBatch active;

  //Images.
  VkImage rawImage = VK_NULL_HANDLE;
  VkDeviceMemory rawMemory = VK_NULL_HANDLE;
  VkImageView rawView = VK_NULL_HANDLE;
  VkImage colorImage = VK_NULL_HANDLE;        //single colour target (N-times; 1x at N=1)
  VkDeviceMemory colorMemory = VK_NULL_HANDLE;
  VkImageView colorView = VK_NULL_HANDLE;
  u32 colorWidth = 1024, colorHeight = 512;
  VkImage stencilImage = VK_NULL_HANDLE;
  VkDeviceMemory stencilMemory = VK_NULL_HANDLE;
  VkImageView stencilView = VK_NULL_HANDLE;
  VkFormat dsFormat = VK_FORMAT_UNDEFINED;
  //Lazy optional bilateral/anisotropic display-filter target (Track 7): allocated only when the
  //filter mode is non-Nearest, never for the default exact path.
  VkImage colorFilterImage = VK_NULL_HANDLE;
  VkDeviceMemory colorFilterMemory = VK_NULL_HANDLE;
  VkImageView colorFilterView = VK_NULL_HANDLE;
  bool filterTargetActive = false;
  u32 textureFilterMode = 0;  //0 nearest, 1 bilinear, 2 bilinear 3D only
  u32 anisotropyCap = 1;      //1, 2, 4, 8 or 16

  //Render passes / framebuffers / pipelines.
  VkRenderPass drawPass = VK_NULL_HANDLE;
  VkRenderPass drawFilterPass = VK_NULL_HANDLE;
  VkRenderPass unpackPass = VK_NULL_HANDLE;
  VkRenderPass resolvePass = VK_NULL_HANDLE;
  VkRenderPass stencilPass = VK_NULL_HANDLE;
  VkFramebuffer fbDraw = VK_NULL_HANDLE;
  VkFramebuffer fbDrawFiltered = VK_NULL_HANDLE;
  VkFramebuffer fbUnpack = VK_NULL_HANDLE;
  VkFramebuffer fbStencil = VK_NULL_HANDLE;
  VkFramebuffer fbResolve = VK_NULL_HANDLE;
  VkDescriptorSetLayout drawSetLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout unpackSetLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout unpackComputeSetLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout resolveSetLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout stencilSetLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout scanSetLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout presentSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
  VkDescriptorSet drawSet = VK_NULL_HANDLE;
  VkDescriptorSet unpackSet = VK_NULL_HANDLE;
  VkDescriptorSet unpackComputeSet = VK_NULL_HANDLE;
  VkDescriptorSet resolveSet = VK_NULL_HANDLE;
  VkDescriptorSet stencilSet = VK_NULL_HANDLE;
  VkDescriptorSet scanSet = VK_NULL_HANDLE;
  VkDescriptorSet presentSet = VK_NULL_HANDLE;
  VkPipelineLayout drawLayout = VK_NULL_HANDLE;
  VkPipelineLayout unpackLayout = VK_NULL_HANDLE;
  VkPipelineLayout unpackComputeLayout = VK_NULL_HANDLE;
  VkPipelineLayout resolveLayout = VK_NULL_HANDLE;
  VkPipelineLayout stencilLayout = VK_NULL_HANDLE;
  VkPipelineLayout scanLayout = VK_NULL_HANDLE;
  VkPipelineLayout presentLayout = VK_NULL_HANDLE;
  VkSampler nearestSampler = VK_NULL_HANDLE;
  VkSampler linearSampler = VK_NULL_HANDLE;
  VkPipeline drawPipeline[HwBlendCount][HwStencilCount]{};
  VkPipeline drawDualPipeline[HwBlendCount][HwStencilCount]{};
  VkPipeline drawFilteredPipeline[HwBlendCount][HwStencilCount]{};
  VkPipeline drawFilteredPassthroughPipeline[HwBlendCount][HwStencilCount]{};
  u32 builtFilterMode = 0;
  u32 builtAnisoCap = 1;
  VkPipeline unpackPipeline = VK_NULL_HANDLE;
  VkPipeline unpackComputePipeline = VK_NULL_HANDLE;
  VkPipeline resolvePipeline = VK_NULL_HANDLE;
  VkPipeline stencilPipeline = VK_NULL_HANDLE;
  VkShaderModule drawVert = VK_NULL_HANDLE, drawFrag = VK_NULL_HANDLE, drawDualFrag = VK_NULL_HANDLE;
  VkShaderModule drawFilteredFrag = VK_NULL_HANDLE;
  VkShaderModule unpackVert = VK_NULL_HANDLE, unpackFrag = VK_NULL_HANDLE, unpackComp = VK_NULL_HANDLE;
  VkShaderModule resolveVert = VK_NULL_HANDLE, resolveFrag = VK_NULL_HANDLE;
  VkShaderModule stencilVert = VK_NULL_HANDLE, stencilFrag = VK_NULL_HANDLE;
  VkShaderModule scanVert = VK_NULL_HANDLE, scanFrag = VK_NULL_HANDLE;
  VkShaderModule presentVert = VK_NULL_HANDLE, presentFrag = VK_NULL_HANDLE;

  //Dirty tracking.
  std::array<u64, 8> cpuDirtyRows{};
  std::array<u64, 8> gpuDirtyRows{};
  HwTileMask gpuDirtyPages{};
  bool allCpuDirty = true;
  bool forceFullUpload = true;
  std::atomic<bool> gpuVramDirty{false};
  HwTileMask stencilDirtyPages{};  //pages whose stencil bits must be resynced from colour alpha
  bool cpuCachesAuthoritative = true;
  bool hostStateNeedsReset = false;

  //Statistics.
  struct Stats {
    std::atomic<bool> enabled{false};
    u64 submits = 0, passes = 0, barriers = 0, draws = 0;
    u64 fenceWaitNs = 0, presentWaitNs = 0, acquireNs = 0;
    u64 hostSyncs = 0, hostSyncNs = 0, hostSyncBytes = 0;
    u64 fullUploads = 0, rowUploads = 0, uploadBytes = 0;
    u64 alphaFlushes = 0, swFallbacks = 0, tryExecNs = 0;
    u64 recordNs = 0, submitNs = 0, presentSubmitNs = 0, syncWaitNs = 0;
    u64 queueSubmitNs = 0, queuePresentNs = 0;
    u64 maxQueueSubmitNs = 0, maxQueuePresentNs = 0;
    u64 presentSubmits = 0;
    u64 scanoutSkip = 0, presentSkip = 0;
    u64 swapRebuilds = 0;
    std::chrono::steady_clock::time_point windowStart;
  } stats;

  //Resolution and resources.
  u32 internalScale = 1;
  u32 desiredScale = 1;
  u32 maxInternalScale = 1;
  u32 maxImageDim2D = 0, maxFramebufferWidth = 0, maxFramebufferHeight = 0;
  u32 maxViewportW = 0, maxViewportH = 0;
  std::array<u64, 4> hiResOwned{};  //compat ownership bitmap (tiles claimed by hi draws)
  std::atomic<bool> testFailNextScanExtent{false};
  std::atomic<bool> testFailNextRecord{false};
  std::atomic<u32> testRecordFailures{0};
  std::atomic<bool> resumeFullSync{false};
  std::atomic<bool> resetPending{false};

  //Synchronisation.
  std::recursive_mutex backendMutex;
  std::atomic<bool> lastShotValid{false};
  u32 lastShotWidth = 0, lastShotHeight = 0;
  std::vector<u32> lastShotPixels;
  std::atomic<bool> scanUnsupported{false};
  bool scanResourcesReady = false;
  VkRenderPass scanOutPass = VK_NULL_HANDLE;
  VkPipeline scanPipeline = VK_NULL_HANDLE;
  VkFormat scanFormat = VK_FORMAT_UNDEFINED;
  u32 scanOutWidth = 2812, scanOutHeight = 576;
  VkRenderPass presentPass = VK_NULL_HANDLE;
  VkPipeline presentPipeline = VK_NULL_HANDLE;
  //Persistent pipeline cache.
  VkPipelineCache pipelineCache = VK_NULL_HANDLE;
  std::string pipelineCachePath;
  u32 pipelineCacheVendor = 0, pipelineCacheDevice = 0, pipelineCacheDriver = 0;
  u8 pipelineCacheUUID[VK_UUID_SIZE] = {};
  u64 pipelineCacheLoadedBytes = 0;
  u64 pipelineCacheSavedBytes = 0;

  //Window / swapchain.
  std::atomic<void*> nativeWindow{nullptr};
  std::atomic<bool> presentingActive{false};
  std::atomic<bool> surfaceFailed{false};
  std::atomic<bool> surfaceOwned{false};
  u64 windowGeneration = 0;
  Ps1SuboptimalPolicy suboptimal;
  u32 presentFailureCount = 0;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  VkFormat swapFormat = VK_FORMAT_UNDEFINED;
  VkExtent2D swapExtent{};
  VkPresentModeKHR swapPresentMode = VK_PRESENT_MODE_FIFO_KHR;
  u32 swapImageCount = 0;
  struct SwapImage {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
  };
  std::vector<SwapImage> swapImages;
  struct HwScanParams {
    bool valid = false;
    u32 depth = 0;
    u32 dotclock = 10;
    u32 rangeY1 = 16, rangeY2 = 256;
    bool interlace = false, interleaved = false, pal = false, disabled = true;
    u32 rangeX1 = 0, rangeX2 = 0;
    u32 divider = 10;
    u32 startX = 0, startY = 0;
    bool field = false, displayField = false;
    u32 viewWidth = 0, viewHeight = 0, viewportX = 0, viewportY = 0;
    u32 activeWidth = 0, activeHeight = 0;
    u32 activeX1 = 488, activeX2 = 3288, activeY1 = 16, activeY2 = 256;
    u32 viewX1 = 488, viewX2 = 3288, viewY1 = 16, viewY2 = 256;
    u32 hiScale = 1;
    u32 hiOutWidth = 0, hiOutHeight = 0;
  } scanParams;
  HwScanParams lastScanParams;
  HwScanParams lastPresentParams;
  bool presentPending = true;
  struct HwPresentParams {
    u32 srcX = 0, srcY = 0, srcWidth = 0, srcHeight = 0;
    u32 dstX = 0, dstY = 0, dstWidth = 0, dstHeight = 0;
    u32 extentWidth = 0, extentHeight = 0;
    u32 stretch = 0;
  };
  struct PresentFrame {
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquire = VK_NULL_HANDLE;
    VkSemaphore rendered = VK_NULL_HANDLE;
    VkImage scanImage = VK_NULL_HANDLE;
    VkDeviceMemory scanMemory = VK_NULL_HANDLE;
    VkImageView scanView = VK_NULL_HANDLE;
    VkFramebuffer scanFramebuffer = VK_NULL_HANDLE;
    Buffer staging;
    Buffer vertices;
    bool inFlight = false;
  };
  static constexpr u32 PresentFrames = 2;
  PresentFrame presentFrames[PresentFrames];
  u32 presentFrameIndex = 0;
  u32 latestPresentFrame = 0;
  //Texture/CLUT timing-cache mirror used only for direct renderer.queue() calls where the GPU
  //thread did not precompute analytical timing (timingPrecomputed == false).
  u32 workerTimingClutTag4 = ~0u;
  u32 workerTimingClutTag8 = ~0u;
  //Android VK_GOOGLE_display_timing: extension enabled on the device when advertised, and the
  //future-timestamp present path active unless PHOBOS_PS1_VK_DISPLAY_TIMING=0/off/false (or the
  //Android debug property) turns it off for an A/B run. desiredPresentTime is always
  //CLOCK_MONOTONIC now + 0.5 ms.
  bool displayTimingEnabled = false;
  bool displayTimingActive = false;
  u32 presentTimingId = 0;
  std::vector<VkSemaphore> retiredAcquireSemaphores;
  std::atomic<bool> pendingSwapRebuild{false};

  static constexpr VkDeviceSize RawBytes = 1024ull * 512ull * 2ull;
  static constexpr VkDeviceSize VertexBytes = 8ull * 1024ull * 1024ull;
  static constexpr VkDeviceSize UploadBytes = RawBytes + 64ull;
  static constexpr VkDeviceSize TransferBytes = RawBytes + 8ull * 1024ull;

  explicit GPUVulkan(GPU& gpu) : gpu(gpu) { stencilDirtyPages.fill(~0ull); }
  ~GPUVulkan() { destroy(); }

  auto create(void* getInstanceProcAddr, std::string& errorOut) -> bool;
  auto destroy() -> void;
  auto selfCheck() -> bool;
  auto resetFromCpu() -> void;
  auto prepareForSoftware() -> void;
  auto noteSoftwareRender() -> void;
  auto noteHostWriteLocked() -> void;
  auto markHostWriteLockedRect(s32 x, s32 y, u32 width, u32 height) -> void;
  auto syncToHostLocked() -> void;
  auto syncToHost() -> void;
  auto materialiseCachesLocked() -> void;

  //Resources/pipelines.
  auto createResources() -> bool;
  auto destroyResources() -> void;
  auto createTargets(u32 scale, bool initial) -> bool;
  auto destroyTargets() -> void;
  auto updateImageDescriptors() -> void;
  auto createRenderPasses() -> bool;
  auto createPipelines() -> bool;
  auto createHwDrawPipeline(VkPipelineLayout layout, VkShaderModule frag, VkRenderPass pass,
                            HwBlendKind blendKind, HwStencilKind stencilKind, bool mrt,
                            VkPipeline& pipeline,
                            const VkSpecializationInfo* fragSpec = nullptr) -> bool;
  auto createFilterResourcesLocked() -> bool;
  auto destroyFilteredActivePipelinesLocked() -> void;
  auto rebuildFilteredActivePipelinesLocked(u32 mode, u32 cap) -> bool;
  auto destroyFilterResourcesLocked() -> void;
  auto mirrorColorToFilterLocked(VkCommandBuffer command) -> void;
  auto mirrorColorRunsToFilterLocked(VkCommandBuffer command,
                                     const std::vector<std::pair<u32, u32>>& runs) -> void;
  auto setTextureFiltering(u32 mode, u32 aniso) -> bool;
  auto createDescriptorLayoutsAndSets() -> bool;
  auto createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible, bool hostCoherent,
                    Buffer& out) -> bool;
  auto destroyBuffer(Buffer& buffer) -> void;
  auto flushBuffer(Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) -> void;
  auto invalidateBuffer(Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) -> void;
  auto createImage(VkImage& image, VkDeviceMemory& memory, VkImageView& view, VkFormat format,
                   VkImageUsageFlags usage, u32 width, u32 height, VkImageAspectFlags aspect) -> bool;
  auto destroyImage(VkImage& image, VkDeviceMemory& memory, VkImageView& view) -> void;
  auto createFramebuffer(VkRenderPass pass, VkFramebuffer& fb, VkImageView* views, u32 viewCount,
                         u32 width, u32 height) -> bool;
  auto destroyFramebuffer(VkFramebuffer& fb) -> void;

  //Draw path.
  auto tryExecute(GPU::Render& render) -> bool;
  auto accountTexturedTiming(const GPU::Render& render, u32 command) -> void;
  auto invalidateWorkerTimingClut() -> void;
  auto appendPrimitiveDraws(const GPU::Render& render, u32 command) -> bool;
  auto appendTriangle(HwDraw& draw, const GPU::Render& render, const GPU::Vertex& a, const GPU::Vertex& b,
                      const GPU::Vertex& c, bool hiWanted, bool textured, bool shade, bool raw, bool alpha,
                      bool forceMask, bool checkMask, u32 semi, u32 depth, bool rect, bool hiGeometry) -> void;
  auto appendRect(HwDraw& draw, const GPU::Render& render, bool hiWanted, bool textured, bool shade, bool raw,
                  bool alpha, bool forceMask, bool checkMask, u32 semi, u32 depth, bool hiGeometry) -> void;
  auto appendLine(HwDraw& draw, const GPU::Render& render, bool hiWanted, bool shade, bool alpha,
                  bool forceMask, bool checkMask, u32 semi, bool hiGeometry) -> void;
  auto emitVertex(std::vector<HwVertex>& stream, const HwVertex& v) -> u32;
  auto makeTriangleAttrs(HwVertex& v, const GPU::Render& render, const GPU::Vertex& v0, const GPU::Vertex& v1,
                         const GPU::Vertex& v2, bool textured, bool shade, bool raw, bool alpha, bool forceMask,
                         u32 semi, u32 depth, bool hiMode, u32 scale, bool wantParts,
                         double& outA0x, double& outA0y, double& outA1x, double& outA1y, double& outA2x,
                         double& outA2y) -> bool;
  auto appendQuad(const HwDraw& draw, std::vector<HwVertex>& stream, const HwVertex& attrs, f32 x0, f32 y0,
                  f32 x1, f32 y1, s32 canvasW, s32 canvasH) -> void;
  auto appendCopyOpLocked(s32 sourceX, s32 sourceY, s32 targetX, s32 targetY, u32 width, u32 height) -> bool;
  auto appendFillOpLocked(s32 x, s32 y, u32 width, u32 height, u32 color, bool restricted, bool parity) -> bool;
  auto ensureSlotLocked() -> bool;
  auto canAppendLocked(u64 incomingVertices) -> bool;
  auto maybeFlushForCapacityLocked(u64 incomingVertices) -> bool;
  auto flushLocked() -> bool;
  auto recordBatchLocked(VkCommandBuffer command, Buffer& vertexBuffer, Buffer& stagingBuffer) -> bool;
  auto waitSlotLocked(Slot& slot) -> bool;
  auto waitAllSubmittedLocked() -> bool;
  auto flushPendingActiveLocked() -> bool;
  auto emitBarrier(VkCommandBuffer command, VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage,
                   VkAccessFlags srcAccess, VkAccessFlags dstAccess) -> void;

  //Dirty pages / host sync.
  auto markWriteRect(s32 x, s32 y, u32 width, u32 height, bool markRows) -> void;
  auto pageMaskForRect(s32 x, s32 y, u32 width, u32 height) const -> HwTileMask;
  auto pageMaskForRows(const std::array<u64, 8>& rows) const -> HwTileMask;
  auto pageRectFromMask(const HwTileMask& mask, s32& x0, s32& y0, s32& x1, s32& y1) const -> bool;
  auto dirtyPagesAny() const -> bool;
  auto dirtyRowsAny() const -> bool;
  auto hostDirtyRowsAny() const -> bool;
  auto invalidateAllStencilDirty() -> void;
  auto markStencilDirtyRect(s32 x, s32 y, u32 width, u32 height) -> void;
  auto recordResolvePagesLocked(VkCommandBuffer command, const HwTileMask& pages) -> bool;
  auto recordResolveAllLocked(VkCommandBuffer command) -> bool;
  auto recordStencilSyncLocked(VkCommandBuffer command, const HwTileMask& pages) -> bool;
  auto recordHostUploadLocked(VkCommandBuffer command, Buffer& staging, bool& unpackedAny) -> bool;
  auto readbackRowsLocked(const std::array<u64, 8>& rowMask, bool countSync) -> bool;
  auto readbackAllLocked(bool countSync) -> bool;
  auto dirtyRowsForRect(s32 x, s32 y, u32 width, u32 height) const -> std::array<u64, 8>;
  auto dirtyRowsForRectWrapped(s32 x, s32 y, u32 width, u32 height) const -> std::array<u64, 8>;

  //Readiness for other threads.
  auto ensureSerializedStateLocked() -> bool;

  //Presentation / scanout.
  auto createPresentResources() -> bool;
  auto setInternalResolution(u32 scale) -> bool;
  auto failDevice(bool deviceLost, const char* notice = nullptr) -> void;
  auto suspendForSurfaceFailure(const char* notice) -> void;
  auto loadPipelineCacheFile() -> std::vector<u8>;
  auto savePipelineCache() -> void;
  auto releaseHiResTargetLocked() -> void;
  auto ensureScanExtent(u32 width, u32 height) -> bool;
  auto destroySwapchain() -> void;
  auto destroyPresentResourcesOnly() -> void;
  auto destroySurface() -> void;
  auto makeSurface() -> bool;
  auto makeSwapchain() -> s32;
  auto staleSwapchain() -> bool;
  auto acquireImage(VkSemaphore& semaphore, u32& image) -> bool;
  auto retireAcquireSemaphoreLocked(VkSemaphore& semaphore) -> bool;
  auto presentScan(const HwScanParams& params) -> bool;
  auto encodeScanPass(VkCommandBuffer command, const HwScanParams& params, VkFramebuffer target) -> void;
  auto readShot() -> bool;
  auto ensureScanResources() -> bool;
  auto buildScanParams() -> HwScanParams;
  auto buildPresentParams(const HwScanParams& params, u32 extentWidth, u32 extentHeight) const -> HwPresentParams;
  auto makePresentPush(const HwScanParams& params, const HwPresentParams& geometry,
                       u32 extentWidth, u32 extentHeight) const -> GPUPresentPush;
  auto createPresentPipeline(VkFormat format, VkImageLayout finalLayout, VkRenderPass& pass,
                             VkPipeline& pipeline) -> bool;
  auto renderPresentOffscreen(u32 width, u32 height, std::vector<u32>& pixels) -> bool;
  auto renderScanOffscreen(const HwScanParams& params) -> bool;
  auto clearScanImage(u32 rawColor) -> bool;
  auto readScanPixels(std::vector<u32>& pixels) -> bool;
  auto waitPresentFrame(u32 index) -> bool;
  auto waitAllPresentFrames() -> void;
  auto settleForShot() -> void;
  auto shotPixels(std::vector<u32>& pixels, u32& width, u32& height) -> bool;
  auto window(void* next, u64 generation = 0) -> void;
  auto cmdPipelineBarrier(VkCommandBuffer command, VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage,
                          VkDependencyFlags flags, u32 memoryBarrierCount,
                          const VkMemoryBarrier* memoryBarriers, u32 bufferMemoryBarrierCount,
                          const VkBufferMemoryBarrier* bufferMemoryBarriers, u32 imageMemoryBarrierCount,
                          const VkImageMemoryBarrier* imageMemoryBarriers) -> void;
  auto statsTimeStart() -> std::chrono::steady_clock::time_point;
  auto statsAddTime(u64& field, std::chrono::steady_clock::time_point start) -> void;
  auto maybeReportStatsLocked() -> void;
  auto activeVerticesEstimateLocked() const -> u64;
  auto canPresent() const -> bool {
    return hasSurface && nativeWindow.load(std::memory_order_acquire) &&
           !surfaceFailed.load(std::memory_order_acquire) && !lost.load(std::memory_order_acquire) &&
           !failed.load(std::memory_order_acquire) &&
           !suspended.load(std::memory_order_acquire) && !scanUnsupported.load(std::memory_order_acquire);
  }
};

#if !defined(__ANDROID__)
static auto sameScanParams(const GPUVulkan::HwScanParams& a, const GPUVulkan::HwScanParams& b) -> bool {
  if(!a.valid || !b.valid) return false;
  return a.depth == b.depth && a.dotclock == b.dotclock && a.rangeY1 == b.rangeY1 && a.rangeY2 == b.rangeY2 &&
         a.interlace == b.interlace && a.interleaved == b.interleaved && a.pal == b.pal &&
         a.disabled == b.disabled && a.rangeX1 == b.rangeX1 && a.rangeX2 == b.rangeX2 &&
         a.divider == b.divider && a.startX == b.startX && a.startY == b.startY &&
         a.field == b.field && a.displayField == b.displayField && a.viewWidth == b.viewWidth &&
         a.viewHeight == b.viewHeight && a.viewportX == b.viewportX && a.viewportY == b.viewportY &&
         a.activeWidth == b.activeWidth && a.activeHeight == b.activeHeight &&
         a.activeX1 == b.activeX1 && a.activeX2 == b.activeX2 && a.activeY1 == b.activeY1 &&
         a.activeY2 == b.activeY2 && a.viewX1 == b.viewX1 && a.viewX2 == b.viewX2 &&
         a.viewY1 == b.viewY1 && a.viewY2 == b.viewY2 && a.hiScale == b.hiScale &&
         a.hiOutWidth == b.hiOutWidth && a.hiOutHeight == b.hiOutHeight;
}
#endif

//-------------------------------------------------------------------------------------------------------------------
//Backend lifecycle and memory.

static auto memoryType(const VkPhysicalDeviceMemoryProperties& props, u32 bits, VkMemoryPropertyFlags wanted) -> u32 {
  for(u32 index = 0; index < props.memoryTypeCount; index++) {
    if((bits & (1u << index)) && (props.memoryTypes[index].propertyFlags & wanted) == wanted) return index;
  }
  return ~0u;
}

auto GPUVulkan::cmdPipelineBarrier(VkCommandBuffer command, VkPipelineStageFlags srcStage,
                                   VkPipelineStageFlags dstStage, VkDependencyFlags flags,
                                   u32 memoryBarrierCount, const VkMemoryBarrier* memoryBarriers,
                                   u32 bufferMemoryBarrierCount,
                                   const VkBufferMemoryBarrier* bufferMemoryBarriers, u32 imageMemoryBarrierCount,
                                   const VkImageMemoryBarrier* imageMemoryBarriers) -> void {
  if(stats.enabled.load(std::memory_order_relaxed)) stats.barriers++;
  vk.vkCmdPipelineBarrier(command, srcStage, dstStage, flags, memoryBarrierCount, memoryBarriers,
                          bufferMemoryBarrierCount, bufferMemoryBarriers, imageMemoryBarrierCount,
                          imageMemoryBarriers);
}

auto GPUVulkan::emitBarrier(VkCommandBuffer command, VkPipelineStageFlags srcStage,
                            VkPipelineStageFlags dstStage, VkAccessFlags srcAccess,
                            VkAccessFlags dstAccess) -> void {
  VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, srcAccess, dstAccess};
  cmdPipelineBarrier(command, srcStage, dstStage, 0, 1, &barrier, 0, nullptr, 0, nullptr);
}

auto GPUVulkan::statsTimeStart() -> std::chrono::steady_clock::time_point {
  return stats.enabled.load(std::memory_order_relaxed) ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
}

auto GPUVulkan::statsAddTime(u64& field, std::chrono::steady_clock::time_point start) -> void {
  if(!stats.enabled.load(std::memory_order_relaxed)) return;
  field += (u64)std::chrono::duration_cast<std::chrono::nanoseconds>(
    std::chrono::steady_clock::now() - start).count();
}

auto GPUVulkan::maybeReportStatsLocked() -> void {
  if(!stats.enabled.load(std::memory_order_relaxed)) return;
  auto now = std::chrono::steady_clock::now();
  auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now - stats.windowStart).count();
  if(elapsed < 1'000'000'000ll) return;
  stats.windowStart = now;
  const u64 fenceWaitUs = stats.fenceWaitNs / 1000;
  const u64 presentWaitUs = stats.presentWaitNs / 1000;
  const u64 acquireUs = stats.acquireNs / 1000;
  const u64 hostSyncUs = stats.hostSyncNs / 1000;
  const u64 uploadKB = stats.uploadBytes / 1024;
  const u64 tryExecUs = stats.tryExecNs / 1000;
  #if defined(__ANDROID__)
  __android_log_print(ANDROID_LOG_INFO, "PhobosCore",
    "PS1 VK stats: submits=%llu passes=%llu draws=%llu barriers=%llu fenceWaitUs=%llu presentWaitUs=%llu acquireUs=%llu "
    "hostSyncs=%llu hostSyncUs=%llu fullUploads=%llu rowUploads=%llu uploadKB=%llu alphaFlushes=%llu "
    "swFallbacks=%llu tryExecUs=%llu recordUs=%llu submitUs=%llu presentSubmitUs=%llu queueSubmitUs=%llu "
    "queuePresentUs=%llu maxQueueSubmitUs=%llu maxQueuePresentUs=%llu presentSubmits=%llu syncWaitUs=%llu scanoutSkip=%llu "
    "presentSkip=%llu swapRebuilds=%llu",
    (unsigned long long)stats.submits, (unsigned long long)stats.passes,
    (unsigned long long)stats.draws, (unsigned long long)stats.barriers,
    (unsigned long long)fenceWaitUs, (unsigned long long)presentWaitUs, (unsigned long long)acquireUs,
    (unsigned long long)stats.hostSyncs, (unsigned long long)hostSyncUs,
    (unsigned long long)stats.fullUploads, (unsigned long long)stats.rowUploads,
    (unsigned long long)uploadKB, (unsigned long long)stats.alphaFlushes,
    (unsigned long long)stats.swFallbacks, (unsigned long long)tryExecUs,
    (unsigned long long)(stats.recordNs / 1000), (unsigned long long)(stats.submitNs / 1000),
    (unsigned long long)(stats.presentSubmitNs / 1000), (unsigned long long)(stats.queueSubmitNs / 1000),
    (unsigned long long)(stats.queuePresentNs / 1000), (unsigned long long)(stats.maxQueueSubmitNs / 1000),
    (unsigned long long)(stats.maxQueuePresentNs / 1000), (unsigned long long)stats.presentSubmits,
    (unsigned long long)(stats.syncWaitNs / 1000),
    (unsigned long long)stats.scanoutSkip, (unsigned long long)stats.presentSkip,
    (unsigned long long)stats.swapRebuilds);
  #else
  std::fprintf(stderr,
    "PHOBOS_PS1_VK_STATS: submits=%llu passes=%llu draws=%llu barriers=%llu fenceWaitUs=%llu presentWaitUs=%llu "
    "acquireUs=%llu hostSyncs=%llu hostSyncUs=%llu fullUploads=%llu rowUploads=%llu uploadKB=%llu "
    "alphaFlushes=%llu swFallbacks=%llu tryExecUs=%llu recordUs=%llu submitUs=%llu presentSubmitUs=%llu "
    "queueSubmitUs=%llu queuePresentUs=%llu maxQueueSubmitUs=%llu maxQueuePresentUs=%llu presentSubmits=%llu "
    "syncWaitUs=%llu scanoutSkip=%llu presentSkip=%llu swapRebuilds=%llu\n",
    (unsigned long long)stats.submits, (unsigned long long)stats.passes,
    (unsigned long long)stats.draws, (unsigned long long)stats.barriers,
    (unsigned long long)fenceWaitUs, (unsigned long long)presentWaitUs, (unsigned long long)acquireUs,
    (unsigned long long)stats.hostSyncs, (unsigned long long)hostSyncUs,
    (unsigned long long)stats.fullUploads, (unsigned long long)stats.rowUploads,
    (unsigned long long)uploadKB, (unsigned long long)stats.alphaFlushes,
    (unsigned long long)stats.swFallbacks, (unsigned long long)tryExecUs,
    (unsigned long long)(stats.recordNs / 1000), (unsigned long long)(stats.submitNs / 1000),
    (unsigned long long)(stats.presentSubmitNs / 1000), (unsigned long long)(stats.queueSubmitNs / 1000),
    (unsigned long long)(stats.queuePresentNs / 1000), (unsigned long long)(stats.maxQueueSubmitNs / 1000),
    (unsigned long long)(stats.maxQueuePresentNs / 1000), (unsigned long long)stats.presentSubmits,
    (unsigned long long)(stats.syncWaitNs / 1000),
    (unsigned long long)stats.scanoutSkip, (unsigned long long)stats.presentSkip,
    (unsigned long long)stats.swapRebuilds);
  #endif
  stats.submits = stats.passes = stats.draws = stats.barriers = 0;
  stats.fenceWaitNs = stats.presentWaitNs = stats.acquireNs = 0;
  stats.hostSyncs = stats.hostSyncNs = stats.hostSyncBytes = 0;
  stats.fullUploads = stats.rowUploads = stats.uploadBytes = 0;
  stats.alphaFlushes = stats.swFallbacks = stats.tryExecNs = 0;
  stats.recordNs = stats.submitNs = stats.presentSubmitNs = stats.syncWaitNs = 0;
  stats.queueSubmitNs = stats.queuePresentNs = 0;
  stats.maxQueueSubmitNs = stats.maxQueuePresentNs = 0;
  stats.presentSubmits = 0;
  stats.scanoutSkip = 0;
  stats.presentSkip = 0;
  stats.swapRebuilds = 0;
}

auto GPUVulkan::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible, bool hostCoherent,
                             Buffer& out) -> bool {
  out = {};
  auto info = made<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
  info.size = size;
  info.usage = usage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if(vk.vkCreateBuffer(device, &info, nullptr, &out.buffer) != VK_SUCCESS) return false;
  VkMemoryRequirements requirements{};
  vk.vkGetBufferMemoryRequirements(device, out.buffer, &requirements);
  VkMemoryPropertyFlags wanted = hostVisible
    ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | (hostCoherent ? VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : 0))
    : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  u32 type = memoryType(memoryProperties, requirements.memoryTypeBits, wanted);
  if(type == ~0u && hostVisible) {
    type = memoryType(memoryProperties, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    if(type != ~0u) hostCoherent = false;
  }
  if(type == ~0u) { destroyBuffer(out); return false; }
  auto allocate = made<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
  allocate.allocationSize = requirements.size;
  allocate.memoryTypeIndex = type;
  if(vk.vkAllocateMemory(device, &allocate, nullptr, &out.memory) != VK_SUCCESS) { destroyBuffer(out); return false; }
  if(vk.vkBindBufferMemory(device, out.buffer, out.memory, 0) != VK_SUCCESS) { destroyBuffer(out); return false; }
  out.size = requirements.size;
  out.coherent = hostCoherent || !hostVisible;
  if(hostVisible) {
    if(vk.vkMapMemory(device, out.memory, 0, VK_WHOLE_SIZE, 0, (void**)&out.mapped) != VK_SUCCESS) {
      destroyBuffer(out);
      return false;
    }
  }
  return true;
}

auto GPUVulkan::destroyBuffer(Buffer& buffer) -> void {
  if(buffer.mapped && buffer.memory) vk.vkUnmapMemory(device, buffer.memory);
  buffer.mapped = nullptr;
  if(buffer.buffer) vk.vkDestroyBuffer(device, buffer.buffer, nullptr);
  if(buffer.memory) vk.vkFreeMemory(device, buffer.memory, nullptr);
  buffer = {};
}

auto GPUVulkan::flushBuffer(Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) -> void {
  if(!buffer.memory || buffer.coherent || !buffer.mapped) return;
  if(size == VK_WHOLE_SIZE) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, buffer.memory, 0, VK_WHOLE_SIZE};
    vk.vkFlushMappedMemoryRanges(device, 1, &range);
  } else {
    VkDeviceSize alignedOffset = offset & ~(VkDeviceSize)63;
    VkDeviceSize end = std::min(buffer.size, offset + size);
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, buffer.memory, alignedOffset,
                              end - alignedOffset};
    vk.vkFlushMappedMemoryRanges(device, 1, &range);
  }
}

auto GPUVulkan::invalidateBuffer(Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) -> void {
  if(!buffer.memory || buffer.coherent || !buffer.mapped) return;
  VkDeviceSize alignedOffset = offset & ~(VkDeviceSize)63;
  VkDeviceSize end = std::min(buffer.size, offset + size);
  VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, buffer.memory, alignedOffset,
                            end - alignedOffset};
  vk.vkInvalidateMappedMemoryRanges(device, 1, &range);
}

auto GPUVulkan::destroyImage(VkImage& image, VkDeviceMemory& memory, VkImageView& view) -> void {
  if(view) { vk.vkDestroyImageView(device, view, nullptr); view = VK_NULL_HANDLE; }
  if(image) { vk.vkDestroyImage(device, image, nullptr); image = VK_NULL_HANDLE; }
  if(memory) { vk.vkFreeMemory(device, memory, nullptr); memory = VK_NULL_HANDLE; }
}

auto GPUVulkan::createImage(VkImage& image, VkDeviceMemory& memory, VkImageView& view, VkFormat format,
                            VkImageUsageFlags usage, u32 width, u32 height, VkImageAspectFlags aspect) -> bool {
  auto imageInfo = made<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
  imageInfo.imageType = VK_IMAGE_TYPE_2D;
  imageInfo.format = format;
  imageInfo.extent = {width, height, 1};
  imageInfo.mipLevels = 1;
  imageInfo.arrayLayers = 1;
  imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.usage = usage;
  imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if(vk.vkCreateImage(device, &imageInfo, nullptr, &image) != VK_SUCCESS) return false;
  VkMemoryRequirements req{};
  vk.vkGetImageMemoryRequirements(device, image, &req);
  u32 type = memoryType(memoryProperties, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if(type == ~0u) { destroyImage(image, memory, view); return false; }
  auto alloc = made<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = type;
  if(vk.vkAllocateMemory(device, &alloc, nullptr, &memory) != VK_SUCCESS) {
    destroyImage(image, memory, view);
    return false;
  }
  if(vk.vkBindImageMemory(device, image, memory, 0) != VK_SUCCESS) {
    destroyImage(image, memory, view);
    return false;
  }
  auto viewInfo = made<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
  viewInfo.image = image;
  viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = format;
  viewInfo.subresourceRange = {aspect, 0, 1, 0, 1};
  if(vk.vkCreateImageView(device, &viewInfo, nullptr, &view) != VK_SUCCESS) {
    destroyImage(image, memory, view);
    return false;
  }
  return true;
}

auto GPUVulkan::createFramebuffer(VkRenderPass pass, VkFramebuffer& fb, VkImageView* views, u32 viewCount,
                                  u32 width, u32 height) -> bool {
  auto info = made<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
  info.renderPass = pass;
  info.attachmentCount = viewCount;
  info.pAttachments = views;
  info.width = width;
  info.height = height;
  info.layers = 1;
  return vk.vkCreateFramebuffer(device, &info, nullptr, &fb) == VK_SUCCESS;
}

auto GPUVulkan::destroyFramebuffer(VkFramebuffer& fb) -> void {
  if(fb) { vk.vkDestroyFramebuffer(device, fb, nullptr); fb = VK_NULL_HANDLE; }
}

auto GPUVulkan::destroyFilteredActivePipelinesLocked() -> void {
  if(!device) {
    for(u32 b = 0; b < HwBlendCount; b++)
      for(u32 s = 0; s < HwStencilCount; s++) drawFilteredPipeline[b][s] = VK_NULL_HANDLE;
    builtFilterMode = 0;
    builtAnisoCap = 1;
    return;
  }
  for(u32 b = 0; b < HwBlendCount; b++) {
    for(u32 s = 0; s < HwStencilCount; s++) {
      if(drawFilteredPipeline[b][s]) {
        vk.vkDestroyPipeline(device, drawFilteredPipeline[b][s], nullptr);
        drawFilteredPipeline[b][s] = VK_NULL_HANDLE;
      }
    }
  }
  builtFilterMode = 0;
  builtAnisoCap = 1;
}

auto GPUVulkan::rebuildFilteredActivePipelinesLocked(u32 mode, u32 cap) -> bool {
  if(!device || !drawFilteredFrag || !drawFilterPass || mode == 0) return false;
  u32 normCap = 1u;
  if(cap == 2u || cap == 4u || cap == 8u || cap == 16u) normCap = cap;
  destroyFilteredActivePipelinesLocked();
  struct FilterSpecData { u32 mode; u32 anisoCap; };
  static constexpr VkSpecializationMapEntry entries[2] = {
    {0, (u32)offsetof(FilterSpecData, mode), sizeof(u32)},
    {1, (u32)offsetof(FilterSpecData, anisoCap), sizeof(u32)},
  };
  FilterSpecData specData{mode, normCap};
  VkSpecializationInfo spec{};
  spec.mapEntryCount = 2;
  spec.pMapEntries = entries;
  spec.dataSize = sizeof(specData);
  spec.pData = &specData;
  for(u32 blend = 0; blend < HwBlendCount; blend++) {
    HwBlendKind kind = (HwBlendKind)blend;
    if(kind == HwBlendDualHalf || kind == HwBlendDualAdd) continue;
    for(u32 stencil = 0; stencil < HwStencilCount; stencil++) {
      if(!createHwDrawPipeline(drawLayout, drawFilteredFrag, drawFilterPass, kind, (HwStencilKind)stencil, true,
                               drawFilteredPipeline[blend][stencil], &spec)) {
        destroyFilteredActivePipelinesLocked();
        return false;
      }
    }
  }
  builtFilterMode = mode;
  builtAnisoCap = normCap;
  return true;
}

auto GPUVulkan::destroyFilterResourcesLocked() -> void {
  filterTargetActive = false;
  destroyFilteredActivePipelinesLocked();
  if(!device) {
    colorFilterImage = VK_NULL_HANDLE;
    colorFilterMemory = VK_NULL_HANDLE;
    colorFilterView = VK_NULL_HANDLE;
    drawFilterPass = VK_NULL_HANDLE;
    fbDrawFiltered = VK_NULL_HANDLE;
    drawFilteredFrag = VK_NULL_HANDLE;
    for(u32 b = 0; b < HwBlendCount; b++)
      for(u32 s = 0; s < HwStencilCount; s++) drawFilteredPassthroughPipeline[b][s] = VK_NULL_HANDLE;
    return;
  }
  for(u32 b = 0; b < HwBlendCount; b++) {
    for(u32 s = 0; s < HwStencilCount; s++) {
      if(drawFilteredPassthroughPipeline[b][s]) {
        vk.vkDestroyPipeline(device, drawFilteredPassthroughPipeline[b][s], nullptr);
        drawFilteredPassthroughPipeline[b][s] = VK_NULL_HANDLE;
      }
    }
  }
  if(drawFilteredFrag) { vk.vkDestroyShaderModule(device, drawFilteredFrag, nullptr); drawFilteredFrag = VK_NULL_HANDLE; }
  destroyFramebuffer(fbDrawFiltered);
  destroyImage(colorFilterImage, colorFilterMemory, colorFilterView);
  if(drawFilterPass) { vk.vkDestroyRenderPass(device, drawFilterPass, nullptr); drawFilterPass = VK_NULL_HANDLE; }
}

auto GPUVulkan::destroyTargets() -> void {
  if(!device) return;
  invalidateAllStencilDirty();
  destroyFilterResourcesLocked();
  destroyFramebuffer(fbDraw);
  destroyFramebuffer(fbUnpack);
  destroyFramebuffer(fbStencil);
  destroyImage(stencilImage, stencilMemory, stencilView);
  destroyImage(colorImage, colorMemory, colorView);
  colorWidth = 1024;
  colorHeight = 512;
}

auto GPUVulkan::updateImageDescriptors() -> void {
  if(!device || !descriptorPool) return;
  VkImageView cView = colorView ? colorView : VK_NULL_HANDLE;
  //Present and scanout read the filtered target when active; resolve and hi-res readbacks stay
  //strictly on the canonical colour target.
  VkImageView scanPresentView = (filterTargetActive && colorFilterView) ? colorFilterView : cView;
  auto writeImage = [&](VkDescriptorSet set, u32 binding, VkImageView view) {
    if(!set || !view) return;
    VkDescriptorImageInfo info{nearestSampler, view, VK_IMAGE_LAYOUT_GENERAL};
    auto write = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &info;
    vk.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
  };
  writeImage(resolveSet, 0, cView);
  writeImage(stencilSet, 0, cView);
  if(computeUnpackSupported && rawView) {
    VkDescriptorImageInfo rawInfo{nearestSampler, rawView, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo outInfo{nullptr, cView, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet writes[2]{};
    writes[0] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    writes[0].dstSet = unpackComputeSet;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo = &rawInfo;
    writes[1] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    writes[1].dstSet = unpackComputeSet;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[1].pImageInfo = &outInfo;
    vk.vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
  }
  if(scanSet && rawView) {
    VkDescriptorImageInfo rawInfo{nearestSampler, rawView, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo colInfo{nearestSampler, scanPresentView, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet writes[2]{};
    writes[0] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    writes[0].dstSet = scanSet;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo = &rawInfo;
    writes[1] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    writes[1].dstSet = scanSet;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].pImageInfo = &colInfo;
    vk.vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
  }
  if(presentSet && rawView && cView) {
    VkDescriptorImageInfo colInfo{linearSampler ? linearSampler : nearestSampler, scanPresentView, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo rawInfo{nearestSampler, rawView, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet writes[2]{};
    writes[0] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    writes[0].dstSet = presentSet;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo = &colInfo;
    writes[1] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    writes[1].dstSet = presentSet;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].pImageInfo = &rawInfo;
    vk.vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
  }
}

auto GPUVulkan::createFilterResourcesLocked() -> bool {
  if(filterTargetActive && colorFilterImage && colorFilterView && fbDrawFiltered && drawFilterPass && drawFilteredFrag)
    return true;
  if(!device || lost.load() || failed) return false;
  destroyFilterResourcesLocked();
  //MRT draw render pass: attachment 0 exact canonical colour, attachment 1 filtered 8-bit colour,
  //attachment 2 stencil mask. Attachment 1 is only ever written alongside attachment 0.
  {
    VkAttachmentDescription attachments[3]{};
    for(u32 i = 0; i < 2; i++) {
      attachments[i].format = VK_FORMAT_R8G8B8A8_UNORM;
      attachments[i].samples = VK_SAMPLE_COUNT_1_BIT;
      attachments[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      attachments[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      attachments[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      attachments[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
      attachments[i].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
      attachments[i].finalLayout = VK_IMAGE_LAYOUT_GENERAL;
    }
    attachments[2].format = dsFormat;
    attachments[2].samples = VK_SAMPLE_COUNT_1_BIT;
    //Depth test/write are always disabled; only the stencil aspect carries mask-bit state.
    attachments[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[2].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[2].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    attachments[2].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference colorRefs[2]{};
    colorRefs[0].attachment = 0;
    colorRefs[0].layout = VK_IMAGE_LAYOUT_GENERAL;
    colorRefs[1].attachment = 1;
    colorRefs[1].layout = VK_IMAGE_LAYOUT_GENERAL;
    VkAttachmentReference stencilRef{};
    stencilRef.attachment = 2;
    stencilRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 2;
    subpass.pColorAttachments = colorRefs;
    subpass.pDepthStencilAttachment = &stencilRef;
    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                       VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                       VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                       VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                        VK_ACCESS_TRANSFER_READ_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_SHADER_READ_BIT;
    auto info = made<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
    info.attachmentCount = 3;
    info.pAttachments = attachments;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &dep;
    if(vk.vkCreateRenderPass(device, &info, nullptr, &drawFilterPass) != VK_SUCCESS) {
      destroyFilterResourcesLocked();
      return false;
    }
  }
  const VkImageUsageFlags filterUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if(!createImage(colorFilterImage, colorFilterMemory, colorFilterView, VK_FORMAT_R8G8B8A8_UNORM, filterUsage,
                  colorWidth, colorHeight, VK_IMAGE_ASPECT_COLOR_BIT)) {
    destroyFilterResourcesLocked();
    return false;
  }
  VkImageView filterViews[3] = {colorView, colorFilterView, stencilView};
  if(!createFramebuffer(drawFilterPass, fbDrawFiltered, filterViews, 3, colorWidth, colorHeight)) {
    destroyFilterResourcesLocked();
    return false;
  }
  {
    auto shaderInfo = made<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    shaderInfo.codeSize = sizeof(GPUShaders::drawFilteredFragmentSPIRV);
    shaderInfo.pCode = GPUShaders::drawFilteredFragmentSPIRV;
    if(vk.vkCreateShaderModule(device, &shaderInfo, nullptr, &drawFilteredFrag) != VK_SUCCESS) {
      destroyFilterResourcesLocked();
      return false;
    }
  }
  //Passthrough MRT pipelines (SPEC_FILTER_MODE = 0) strip all filter/aniso math for fills,
  //copies, untextured draws, F_ERROR draws, and rectangles under Bilinear (3D Only).
  {
    struct FilterSpecData { u32 mode; u32 anisoCap; };
    static constexpr VkSpecializationMapEntry entries[2] = {
      {0, (u32)offsetof(FilterSpecData, mode), sizeof(u32)},
      {1, (u32)offsetof(FilterSpecData, anisoCap), sizeof(u32)},
    };
    FilterSpecData passSpecData{0u, 1u};
    VkSpecializationInfo passSpec{};
    passSpec.mapEntryCount = 2;
    passSpec.pMapEntries = entries;
    passSpec.dataSize = sizeof(passSpecData);
    passSpec.pData = &passSpecData;
    for(u32 blend = 0; blend < HwBlendCount; blend++) {
      HwBlendKind kind = (HwBlendKind)blend;
      //Filtered mode never uses dual-source blending (choosePasses uses two-pass alpha).
      if(kind == HwBlendDualHalf || kind == HwBlendDualAdd) continue;
      for(u32 stencil = 0; stencil < HwStencilCount; stencil++) {
        if(!createHwDrawPipeline(drawLayout, drawFilteredFrag, drawFilterPass, kind, (HwStencilKind)stencil, true,
                                 drawFilteredPassthroughPipeline[blend][stencil], &passSpec)) {
          destroyFilterResourcesLocked();
          return false;
        }
      }
    }
  }
  if(!rebuildFilteredActivePipelinesLocked(textureFilterMode ? textureFilterMode : 1u, anisotropyCap)) {
    destroyFilterResourcesLocked();
    return false;
  }
  //Copy the current canonical target once into the freshly allocated filtered target.
  if(!transferCommand || !transferFence) { destroyFilterResourcesLocked(); return false; }
  if(vk.vkResetCommandBuffer(transferCommand, 0) != VK_SUCCESS) { destroyFilterResourcesLocked(); return false; }
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(transferCommand, &begin) != VK_SUCCESS) { destroyFilterResourcesLocked(); return false; }
  {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0,
      VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
      VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, colorFilterImage,
      {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    cmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                       0, nullptr, 0, nullptr, 1, &barrier);
  }
  emitBarrier(transferCommand,
              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
              VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT,
              VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
  VkImageCopy region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.extent = {colorWidth, colorHeight, 1};
  vk.vkCmdCopyImage(transferCommand, colorImage, VK_IMAGE_LAYOUT_GENERAL, colorFilterImage,
                    VK_IMAGE_LAYOUT_GENERAL, 1, &region);
  emitBarrier(transferCommand, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
              VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
  if(vk.vkEndCommandBuffer(transferCommand) != VK_SUCCESS) { destroyFilterResourcesLocked(); return false; }
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) {
    destroyFilterResourcesLocked();
    return false;
  }
  if(vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull) != VK_SUCCESS) {
    destroyFilterResourcesLocked();
    failDevice(true, "the Vulkan device stopped answering during filter target setup");
    return false;
  }
  vk.vkResetFences(device, 1, &transferFence);
  filterTargetActive = true;
  updateImageDescriptors();
  return true;
}

auto GPUVulkan::mirrorColorToFilterLocked(VkCommandBuffer command) -> void {
  if(!filterTargetActive || !colorFilterImage || !colorImage) return;
  emitBarrier(command,
              VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
              VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT,
              VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
  VkImageCopy region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.extent = {colorWidth, colorHeight, 1};
  vk.vkCmdCopyImage(command, colorImage, VK_IMAGE_LAYOUT_GENERAL, colorFilterImage,
                    VK_IMAGE_LAYOUT_GENERAL, 1, &region);
  emitBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
              VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
}

auto GPUVulkan::mirrorColorRunsToFilterLocked(VkCommandBuffer command,
                                             const std::vector<std::pair<u32, u32>>& runs) -> void {
  if(!filterTargetActive || !colorFilterImage || !colorImage || runs.empty()) return;
  const u32 scale = internalScale > 1 ? internalScale : 1u;
  std::vector<VkImageCopy> regions;
  regions.reserve(runs.size());
  for(auto [start, end] : runs) {
    if(start >= end || start >= 512) continue;
    end = std::min<u32>(end, 512);
    VkImageCopy copy{};
    copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.srcOffset = {0, (s32)(start * scale), 0};
    copy.dstOffset = {0, (s32)(start * scale), 0};
    copy.extent = {colorWidth, (end - start) * scale, 1};
    regions.push_back(copy);
  }
  if(regions.empty()) return;
  //Tight dependency for the uploaded row runs only: cover the unpack output writes (color/
  //compute), prior filtered-target copies/draws, and previous present/scan fragment reads.
  emitBarrier(command,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
              VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT |
              VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
              VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
  vk.vkCmdCopyImage(command, colorImage, VK_IMAGE_LAYOUT_GENERAL, colorFilterImage,
                    VK_IMAGE_LAYOUT_GENERAL, (u32)regions.size(), regions.data());
  //The following drawFilterPass external dependency, scan/present barriers and readback
  //barriers cover the copy's TRANSFER_WRITE against their reads/writes, so no extra barrier is
  //needed here (keeps the uploaded-row mirror to one barrier).
}

auto GPUVulkan::createTargets(u32 scale, bool initial) -> bool {
  destroyTargets();
  scale = std::clamp<u32>(scale, 1, 4);
  colorWidth = 1024 * scale;
  colorHeight = 512 * scale;
  VkImageUsageFlags colorUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if(computeUnpackSupported) colorUsage |= VK_IMAGE_USAGE_STORAGE_BIT;
  if(!createImage(colorImage, colorMemory, colorView, VK_FORMAT_R8G8B8A8_UNORM, colorUsage, colorWidth, colorHeight,
                  VK_IMAGE_ASPECT_COLOR_BIT)) {
    destroyTargets();
    return false;
  }
  const VkImageUsageFlags stencilUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
  if(!createImage(stencilImage, stencilMemory, stencilView, dsFormat, stencilUsage, colorWidth, colorHeight,
                  VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) {
    destroyTargets();
    return false;
  }
  VkImageView drawViews[2] = {colorView, stencilView};
  if(!createFramebuffer(drawPass, fbDraw, drawViews, 2, colorWidth, colorHeight)) { destroyTargets(); return false; }
  VkImageView unpackViews[1] = {colorView};
  if(!createFramebuffer(unpackPass, fbUnpack, unpackViews, 1, colorWidth, colorHeight)) { destroyTargets(); return false; }
  VkImageView stencilViews[1] = {stencilView};
  if(!createFramebuffer(stencilPass, fbStencil, stencilViews, 1, colorWidth, colorHeight)) { destroyTargets(); return false; }
  internalScale = scale;
  updateImageDescriptors();
  //Initialise the newly created colour target to a known zero state (layout GENERAL for colour/raw;
  //DEPTH_STENCIL_ATTACHMENT_OPTIMAL for stencil) and make it ready for render passes.
  if(!transferCommand) return true;
  if(vk.vkResetCommandBuffer(transferCommand, 0) != VK_SUCCESS) { destroyTargets(); return false; }
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(transferCommand, &begin) != VK_SUCCESS) { destroyTargets(); return false; }
  VkClearColorValue clearZero{};
  VkImageSubresourceRange colorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0,
      VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
      VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, colorImage, colorRange};
    cmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                       0, nullptr, 0, nullptr, 1, &barrier);
  }
  vk.vkCmdClearColorImage(transferCommand, colorImage, VK_IMAGE_LAYOUT_GENERAL, &clearZero, 1, &colorRange);
  {
    VkImageSubresourceRange stencilRange{VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0,
      VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
      VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
      VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, stencilImage, stencilRange};
    cmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                       VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, 0,
                       0, nullptr, 0, nullptr, 1, &barrier);
  }
  {
    const VkAccessFlags dstAccess = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                                    VK_ACCESS_TRANSFER_WRITE_BIT;
    emitBarrier(transferCommand, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, dstAccess);
  }
  if(vk.vkEndCommandBuffer(transferCommand) != VK_SUCCESS) { destroyTargets(); return false; }
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) { destroyTargets(); return false; }
  if(vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull) != VK_SUCCESS) {
    destroyTargets();
    failDevice(true, "the Vulkan device stopped answering during target setup");
    return false;
  }
  vk.vkResetFences(device, 1, &transferFence);
  invalidateAllStencilDirty();
  lastPresentParams.valid = false;
  presentPending = true;
  (void)initial;
  return true;
}

auto GPUVulkan::createRenderPasses() -> bool {
  auto makeSimpleColorPass = [&](VkFormat format, VkAttachmentLoadOp loadOp, VkImageLayout initialLayout,
                                 VkImageLayout finalLayout, VkRenderPass& out) -> bool {
    VkAttachmentDescription attachment{};
    attachment.format = format;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = loadOp;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = initialLayout;
    attachment.finalLayout = finalLayout;
    VkAttachmentReference ref{};
    ref.attachment = 0;
    ref.layout = initialLayout;
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &ref;
    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                       VK_PIPELINE_STAGE_TRANSFER_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT |
                        VK_ACCESS_TRANSFER_WRITE_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_SHADER_READ_BIT;
    auto info = made<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
    info.attachmentCount = 1;
    info.pAttachments = &attachment;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &dep;
    return vk.vkCreateRenderPass(device, &info, nullptr, &out) == VK_SUCCESS;
  };

  //Draw pass: colour attachment + stencil attachment (mask bit).
  {
    VkAttachmentDescription attachments[2]{};
    attachments[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_GENERAL;
    attachments[1].format = dsFormat;
    attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
    //Depth test/write are always disabled; only the stencil aspect carries mask-bit state.
    attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference colorRef{};
    colorRef.attachment = 0;
    colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference stencilRef{};
    stencilRef.attachment = 1;
    stencilRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;
    subpass.pDepthStencilAttachment = &stencilRef;
    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                       VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                       VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                       VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_SHADER_READ_BIT;
    auto info = made<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
    info.attachmentCount = 2;
    info.pAttachments = attachments;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &dep;
    if(vk.vkCreateRenderPass(device, &info, nullptr, &drawPass) != VK_SUCCESS) return false;
  }
  if(!makeSimpleColorPass(VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_LOAD, VK_IMAGE_LAYOUT_GENERAL,
                          VK_IMAGE_LAYOUT_GENERAL, unpackPass)) return false;
  if(!makeSimpleColorPass(VK_FORMAT_R16_UINT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_IMAGE_LAYOUT_GENERAL,
                          VK_IMAGE_LAYOUT_GENERAL, resolvePass)) return false;

  //Stencil sync pass: stencil attachment only (cleared to 0; mask=1 pixels write 1 via REPLACE).
  {
    VkAttachmentDescription attachment{};
    attachment.format = dsFormat;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    attachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference stencilRef{};
    stencilRef.attachment = 0;
    stencilRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 0;
    subpass.pDepthStencilAttachment = &stencilRef;
    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                       VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                       VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT |
                        VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    auto info = made<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
    info.attachmentCount = 1;
    info.pAttachments = &attachment;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &dep;
    if(vk.vkCreateRenderPass(device, &info, nullptr, &stencilPass) != VK_SUCCESS) return false;
  }
  return true;
}

auto GPUVulkan::createDescriptorLayoutsAndSets() -> bool {
  auto makeLayout = [&](u32 bindingCount, u32* bindings, VkDescriptorSetLayout& layout) -> bool {
    VkDescriptorSetLayoutBinding b[2]{};
    for(u32 i = 0; i < bindingCount; i++) {
      b[i].binding = bindings[i];
      b[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      b[i].descriptorCount = 1;
      b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    auto info = made<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    info.bindingCount = bindingCount;
    info.pBindings = b;
    return vk.vkCreateDescriptorSetLayout(device, &info, nullptr, &layout) == VK_SUCCESS;
  };
  u32 single[1] = {0};
  u32 two[2] = {0, 1};
  if(!makeLayout(1, single, drawSetLayout) || !makeLayout(1, single, unpackSetLayout) ||
     !makeLayout(1, single, resolveSetLayout) || !makeLayout(1, single, stencilSetLayout) ||
     !makeLayout(2, two, scanSetLayout) || !makeLayout(2, two, presentSetLayout)) return false;
  if(computeUnpackSupported) {
    VkDescriptorSetLayoutBinding b[2]{};
    b[0].binding = 0;
    b[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    b[0].descriptorCount = 1;
    b[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    b[1].binding = 1;
    b[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    b[1].descriptorCount = 1;
    b[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    auto info = made<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    info.bindingCount = 2;
    info.pBindings = b;
    if(vk.vkCreateDescriptorSetLayout(device, &info, nullptr, &unpackComputeSetLayout) != VK_SUCCESS) return false;
  }

  auto pushRange = [](VkShaderStageFlags stage, u32 offset, u32 size) {
    return VkPushConstantRange{stage, offset, size};
  };
  auto drawRange = pushRange(VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(HwDrawPush));
  auto unpackRange = pushRange(VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(HwUnpackPush));
  auto unpackComputeRange = pushRange(VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(HwUnpackPush));
  VkPushConstantRange resolveRange{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4};
  VkPushConstantRange scanRange{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPUScanPush)};
  VkPushConstantRange presentRange{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPUPresentPush)};
  auto makePipelineLayout = [&](VkDescriptorSetLayout setLayout, bool hasPush, const VkPushConstantRange* range,
                                VkPipelineLayout& layout) -> bool {
    auto info = made<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    info.setLayoutCount = 1;
    info.pSetLayouts = &setLayout;
    info.pushConstantRangeCount = hasPush ? 1 : 0;
    info.pPushConstantRanges = hasPush ? range : nullptr;
    return vk.vkCreatePipelineLayout(device, &info, nullptr, &layout) == VK_SUCCESS;
  };
  if(!makePipelineLayout(drawSetLayout, true, &drawRange, drawLayout) ||
     !makePipelineLayout(unpackSetLayout, true, &unpackRange, unpackLayout) ||
     !makePipelineLayout(resolveSetLayout, true, &resolveRange, resolveLayout) ||
     !makePipelineLayout(stencilSetLayout, false, nullptr, stencilLayout) ||
     !makePipelineLayout(scanSetLayout, true, &scanRange, scanLayout) ||
     !makePipelineLayout(presentSetLayout, true, &presentRange, presentLayout)) return false;
  if(computeUnpackSupported) {
    auto info = made<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    info.setLayoutCount = 1;
    info.pSetLayouts = &unpackComputeSetLayout;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &unpackComputeRange;
    if(vk.vkCreatePipelineLayout(device, &info, nullptr, &unpackComputeLayout) != VK_SUCCESS) return false;
  }

  VkDescriptorPoolSize poolSizes[3] = {
    {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 24},
    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8},
  };
  auto poolInfo = made<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
  poolInfo.maxSets = 16;
  poolInfo.poolSizeCount = 3;
  poolInfo.pPoolSizes = poolSizes;
  if(vk.vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptorPool) != VK_SUCCESS) return false;
  auto allocOne = [&](VkDescriptorSetLayout layout, VkDescriptorSet& set) -> bool {
    auto info = made<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
    info.descriptorPool = descriptorPool;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;
    return vk.vkAllocateDescriptorSets(device, &info, &set) == VK_SUCCESS;
  };
  if(!allocOne(drawSetLayout, drawSet) || !allocOne(unpackSetLayout, unpackSet) ||
     !allocOne(resolveSetLayout, resolveSet) || !allocOne(stencilSetLayout, stencilSet) ||
     !allocOne(scanSetLayout, scanSet) || !allocOne(presentSetLayout, presentSet)) return false;
  if(computeUnpackSupported) {
    if(!allocOne(unpackComputeSetLayout, unpackComputeSet)) return false;
  }
  return true;
}

auto GPUVulkan::createHwDrawPipeline(VkPipelineLayout layout, VkShaderModule frag, VkRenderPass pass,
                                         HwBlendKind blendKind, HwStencilKind stencilKind, bool mrt,
                                         VkPipeline& pipeline,
                                         const VkSpecializationInfo* fragSpec) -> bool {
  auto stencilOps = [&](VkStencilOpState& op, HwStencilKind kind, VkStencilOp passOp, u32 reference) {
    op.failOp = VK_STENCIL_OP_KEEP;
    op.passOp = passOp;
    op.depthFailOp = VK_STENCIL_OP_KEEP;
    op.compareOp = VK_COMPARE_OP_EQUAL;
    op.compareMask = 0xFF;
    op.writeMask = 0xFF;
    op.reference = reference;
    (void)kind;
  };
  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0] = made<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = drawVert;
  stages[0].pName = "main";
  stages[1] = made<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = frag;
  stages[1].pName = "main";
  stages[1].pSpecializationInfo = fragSpec;

  VkVertexInputBindingDescription binding{};
  binding.binding = 0;
  binding.stride = sizeof(HwVertex);
  binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
  VkVertexInputAttributeDescription attributes[15]{};
  attributes[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, (u32)offsetof(HwVertex, pos)};
  const VkFormat int4 = VK_FORMAT_R32G32B32A32_SINT;
  attributes[1] = {1, 0, int4, (u32)offsetof(HwVertex, state)};
  attributes[2] = {2, 0, int4, (u32)offsetof(HwVertex, colorBase)};
  attributes[3] = {3, 0, int4, (u32)offsetof(HwVertex, colorDelta)};
  attributes[4] = {4, 0, int4, (u32)offsetof(HwVertex, colorDelta2)};
  attributes[5] = {5, 0, int4, (u32)offsetof(HwVertex, uvBase)};
  attributes[6] = {6, 0, int4, (u32)offsetof(HwVertex, uvDelta)};
  attributes[7] = {7, 0, int4, (u32)offsetof(HwVertex, tex0)};
  attributes[8] = {8, 0, int4, (u32)offsetof(HwVertex, tex1)};
  attributes[9] = {9, 0, int4, (u32)offsetof(HwVertex, tex2)};
  attributes[10] = {10, 0, int4, (u32)offsetof(HwVertex, part0)};
  attributes[11] = {11, 0, int4, (u32)offsetof(HwVertex, part1)};
  attributes[12] = {12, 0, int4, (u32)offsetof(HwVertex, part2)};
  attributes[13] = {13, 0, int4, (u32)offsetof(HwVertex, tri)};
  attributes[14] = {14, 0, VK_FORMAT_R32G32_SINT, (u32)offsetof(HwVertex, tri[4])};
  auto input = made<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
  input.vertexBindingDescriptionCount = 1;
  input.pVertexBindingDescriptions = &binding;
  input.vertexAttributeDescriptionCount = 15;
  input.pVertexAttributeDescriptions = attributes;

  auto assembly = made<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  assembly.primitiveRestartEnable = VK_FALSE;
  auto viewport = made<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
  viewport.viewportCount = 1;
  viewport.scissorCount = 1;
  auto raster = made<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  raster.lineWidth = 1.0f;
  auto multisample = made<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

  VkPipelineColorBlendAttachmentState blendAttachment[2]{};
  for(u32 i = 0; i < 2; i++) {
    blendAttachment[i].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    blendAttachment[i].blendEnable = VK_FALSE;
    blendAttachment[i].colorBlendOp = VK_BLEND_OP_ADD;
    blendAttachment[i].alphaBlendOp = VK_BLEND_OP_ADD;
    blendAttachment[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blendAttachment[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
  }
  auto configureBlend = [&](VkPipelineColorBlendAttachmentState& state) {
    switch(blendKind) {
    case HwBlendNone: state.blendEnable = VK_FALSE; break;
    case HwBlendHalf:
      state.blendEnable = VK_TRUE;
      state.srcColorBlendFactor = VK_BLEND_FACTOR_CONSTANT_COLOR;
      state.dstColorBlendFactor = VK_BLEND_FACTOR_CONSTANT_COLOR;
      break;
    case HwBlendAdd:
      state.blendEnable = VK_TRUE;
      state.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
      state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
      break;
    case HwBlendSub:
      state.blendEnable = VK_TRUE;
      state.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
      state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
      state.colorBlendOp = VK_BLEND_OP_REVERSE_SUBTRACT;
      break;
    case HwBlendDualHalf:
      state.blendEnable = VK_TRUE;
      state.srcColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
      state.dstColorBlendFactor = VK_BLEND_FACTOR_SRC1_COLOR;
      break;
    case HwBlendDualAdd:
      state.blendEnable = VK_TRUE;
      state.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
      state.dstColorBlendFactor = VK_BLEND_FACTOR_SRC1_COLOR;
      break;
    default: break;
    }
  };
  configureBlend(blendAttachment[0]);
  blendAttachment[1] = blendAttachment[0];
  VkPipelineColorBlendStateCreateInfo blend = made<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
  blend.attachmentCount = mrt ? 2u : 1u;
  blend.pAttachments = blendAttachment;
  blend.blendConstants[0] = blend.blendConstants[1] = blend.blendConstants[2] = blend.blendConstants[3] = 0.5f;

  VkPipelineDepthStencilStateCreateInfo depthStencil =
    made<VkPipelineDepthStencilStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
  depthStencil.depthTestEnable = VK_FALSE;
  depthStencil.depthWriteEnable = VK_FALSE;
  depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
  depthStencil.stencilTestEnable = stencilKind != HwStencilOff ? VK_TRUE : VK_FALSE;
  if(stencilKind == HwStencilKeep) {
    stencilOps(depthStencil.front, stencilKind, VK_STENCIL_OP_KEEP, 0);
    stencilOps(depthStencil.back, stencilKind, VK_STENCIL_OP_KEEP, 0);
  } else if(stencilKind == HwStencilInc) {
    stencilOps(depthStencil.front, stencilKind, VK_STENCIL_OP_INCREMENT_AND_CLAMP, 0);
    stencilOps(depthStencil.back, stencilKind, VK_STENCIL_OP_INCREMENT_AND_CLAMP, 0);
  }

  VkDynamicState dynamics[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  auto dynamic = made<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = dynamics;
  auto info = made<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
  info.stageCount = 2;
  info.pStages = stages;
  info.pVertexInputState = &input;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &depthStencil;
  info.pColorBlendState = &blend;
  info.pDynamicState = &dynamic;
  info.layout = layout;
  info.renderPass = pass;
  info.subpass = 0;
  return vk.vkCreateGraphicsPipelines(device, pipelineCache, 1, &info, nullptr, &pipeline) == VK_SUCCESS;
}

auto GPUVulkan::createPipelines() -> bool {
  auto makeShader = [&](const u32* words, size_t size, VkShaderModule& module) -> bool {
    auto info = made<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    info.codeSize = size;
    info.pCode = words;
    return vk.vkCreateShaderModule(device, &info, nullptr, &module) == VK_SUCCESS;
  };
  if(!makeShader(GPUShaders::drawVertexSPIRV, sizeof(GPUShaders::drawVertexSPIRV), drawVert) ||
     !makeShader(GPUShaders::drawFragmentSPIRV, sizeof(GPUShaders::drawFragmentSPIRV), drawFrag) ||
     !makeShader(GPUShaders::unpackVertexSPIRV, sizeof(GPUShaders::unpackVertexSPIRV), unpackVert) ||
     !makeShader(GPUShaders::unpackFragmentSPIRV, sizeof(GPUShaders::unpackFragmentSPIRV), unpackFrag) ||
     !makeShader(GPUShaders::unpackComputeSPIRV, sizeof(GPUShaders::unpackComputeSPIRV), unpackComp) ||
     !makeShader(GPUShaders::resolveVertexSPIRV, sizeof(GPUShaders::resolveVertexSPIRV), resolveVert) ||
     !makeShader(GPUShaders::resolveFragmentSPIRV, sizeof(GPUShaders::resolveFragmentSPIRV), resolveFrag) ||
     !makeShader(GPUShaders::stencilVertexSPIRV, sizeof(GPUShaders::stencilVertexSPIRV), stencilVert) ||
     !makeShader(GPUShaders::stencilFragmentSPIRV, sizeof(GPUShaders::stencilFragmentSPIRV), stencilFrag) ||
     !makeShader(GPUShaders::scanVertexSPIRV, sizeof(GPUShaders::scanVertexSPIRV), scanVert) ||
     !makeShader(GPUShaders::scanFragmentSPIRV, sizeof(GPUShaders::scanFragmentSPIRV), scanFrag) ||
     !makeShader(GPUShaders::presentVertexSPIRV, sizeof(GPUShaders::presentVertexSPIRV), presentVert) ||
     !makeShader(GPUShaders::presentFragmentSPIRV, sizeof(GPUShaders::presentFragmentSPIRV), presentFrag)) {
    return false;
  }
  if(dualSrcBlend) {
    if(!makeShader(GPUShaders::drawDualFragmentSPIRV, sizeof(GPUShaders::drawDualFragmentSPIRV), drawDualFrag))
      return false;
  }
  for(u32 blend = 0; blend < HwBlendCount; blend++) {
    //Dual-source blend factors require the two-output dual fragment shader and the dualSrcBlend
    //device feature. Never create them with the single-output drawFrag shader.
    bool dualKind = (blend == HwBlendDualHalf || blend == HwBlendDualAdd);
    if(dualKind && !dualSrcBlend) continue;
    for(u32 stencil = 0; stencil < HwStencilCount; stencil++) {
      if(dualKind) {
        if(!createHwDrawPipeline(drawLayout, drawDualFrag, drawPass, (HwBlendKind)blend, (HwStencilKind)stencil,
                                 false, drawDualPipeline[blend][stencil])) return false;
      } else {
        if(!createHwDrawPipeline(drawLayout, drawFrag, drawPass, (HwBlendKind)blend, (HwStencilKind)stencil,
                                 false, drawPipeline[blend][stencil])) return false;
      }
    }
  }

  auto makeSimplePipeline = [&](VkPipelineLayout layout, VkShaderModule vertex, VkShaderModule fragment,
                                VkRenderPass pass, bool hasColorAttachment, bool stencilSync,
                                VkPipeline& pipeline) -> bool {
    auto stencilOps = [&](VkStencilOpState& op, HwStencilKind, VkStencilOp passOp, u32 reference) {
      op.failOp = VK_STENCIL_OP_KEEP;
      op.passOp = passOp;
      op.depthFailOp = VK_STENCIL_OP_KEEP;
      op.compareOp = VK_COMPARE_OP_EQUAL;
      op.compareMask = 0xFF;
      op.writeMask = 0xFF;
      op.reference = reference;
    };
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = made<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex;
    stages[0].pName = "main";
    stages[1] = made<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment;
    stages[1].pName = "main";
    auto input = made<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    auto assembly = made<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    auto viewport = made<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    auto raster = made<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1.0f;
    auto multisample = made<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.blendEnable = VK_FALSE;
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    auto blend = made<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    if(hasColorAttachment) {
      blend.attachmentCount = 1;
      blend.pAttachments = &blendAttachment;
    }
    VkPipelineDepthStencilStateCreateInfo depthStencil =
      made<VkPipelineDepthStencilStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
    depthStencil.depthTestEnable = VK_FALSE;
    depthStencil.depthWriteEnable = VK_FALSE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    depthStencil.stencilTestEnable = stencilSync ? VK_TRUE : VK_FALSE;
    if(stencilSync) {
      stencilOps(depthStencil.front, HwStencilInc, VK_STENCIL_OP_REPLACE, 1);
      depthStencil.front.compareOp = VK_COMPARE_OP_ALWAYS;
      stencilOps(depthStencil.back, HwStencilInc, VK_STENCIL_OP_REPLACE, 1);
      depthStencil.back.compareOp = VK_COMPARE_OP_ALWAYS;
    }
    VkDynamicState dynamics[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    auto dynamic = made<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamics;
    auto info = made<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depthStencil;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout;
    info.renderPass = pass;
    info.subpass = 0;
    return vk.vkCreateGraphicsPipelines(device, pipelineCache, 1, &info, nullptr, &pipeline) == VK_SUCCESS;
  };
  if(!makeSimplePipeline(resolveLayout, resolveVert, resolveFrag, resolvePass, true, false, resolvePipeline) ||
     !makeSimplePipeline(unpackLayout, unpackVert, unpackFrag, unpackPass, true, false, unpackPipeline) ||
     !makeSimplePipeline(stencilLayout, stencilVert, stencilFrag, stencilPass, false, true, stencilPipeline))
    return false;
  if(computeUnpackSupported) {
    VkPipelineShaderStageCreateInfo stage{};
    stage = made<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
    stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stage.module = unpackComp;
    stage.pName = "main";
    auto info = made<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
    info.stage = stage;
    info.layout = unpackComputeLayout;
    if(vk.vkCreateComputePipelines(device, pipelineCache, 1, &info, nullptr, &unpackComputePipeline) != VK_SUCCESS)
      return false;
  }
  return true;
}

auto GPUVulkan::createResources() -> bool {
  if(!createRenderPasses()) { error = "no render passes"; return false; }
  if(!createDescriptorLayoutsAndSets()) { error = "no descriptor layout/pool"; return false; }
  if(!createPipelines()) { error = "no graphics pipelines"; return false; }

  auto samplerInfo = made<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
  samplerInfo.magFilter = VK_FILTER_NEAREST;
  samplerInfo.minFilter = VK_FILTER_NEAREST;
  samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  if(vk.vkCreateSampler(device, &samplerInfo, nullptr, &nearestSampler) != VK_SUCCESS) {
    error = "no sampler";
    return false;
  }
  auto linearInfo = samplerInfo;
  linearInfo.magFilter = VK_FILTER_LINEAR;
  linearInfo.minFilter = VK_FILTER_LINEAR;
  linearInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  linearInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  linearInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  if(vk.vkCreateSampler(device, &linearInfo, nullptr, &linearSampler) != VK_SUCCESS) {
    error = "no linear sampler";
    return false;
  }
  VkImageUsageFlags rawUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  if(!createImage(rawImage, rawMemory, rawView, VK_FORMAT_R16_UINT, rawUsage, 1024, 512, VK_IMAGE_ASPECT_COLOR_BIT)) {
    error = "no raw VRAM image";
    return false;
  }
  //Put raw in GENERAL layout and zero it once.
  if(vk.vkResetCommandBuffer(transferCommand, 0) != VK_SUCCESS) { error = "transfer reset"; return false; }
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(transferCommand, &begin) != VK_SUCCESS) { error = "transfer begin"; return false; }
  VkImageMemoryBarrier rawBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0,
    VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
    VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, rawImage,
    {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
  cmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                     0, nullptr, 0, nullptr, 1, &rawBarrier);
  {
    VkClearColorValue clear{};
    clear.uint32[0] = 0;
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk.vkCmdClearColorImage(transferCommand, rawImage, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
  }
  rawBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  rawBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                             VK_ACCESS_TRANSFER_WRITE_BIT;
  rawBarrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
  rawBarrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
  cmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_TRANSFER_BIT,
                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &rawBarrier);
  if(vk.vkEndCommandBuffer(transferCommand) != VK_SUCCESS) { error = "transfer end"; return false; }
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) { error = "raw init submit"; return false; }
  if(vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull) != VK_SUCCESS) {
    error = "raw init wait";
    return false;
  }
  vk.vkResetFences(device, 1, &transferFence);

  //Resolve framebuffer uses the persistent raw image.
  VkImageView rawViews[1] = {rawView};
  if(!createFramebuffer(resolvePass, fbResolve, rawViews, 1, 1024, 512)) { error = "no resolve framebuffer"; return false; }

  //Bind persistent raw descriptors for draw/unpack sets.
  {
    auto writeRaw = [&](VkDescriptorSet set) {
      if(!set) return;
      VkDescriptorImageInfo info{nearestSampler, rawView, VK_IMAGE_LAYOUT_GENERAL};
      auto write = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
      write.dstSet = set;
      write.dstBinding = 0;
      write.descriptorCount = 1;
      write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      write.pImageInfo = &info;
      vk.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    };
    writeRaw(drawSet);
    writeRaw(unpackSet);
  }
  if(!createTargets(1, true)) { error = "no 1x colour/stencil targets"; return false; }
  error.clear();
  return true;
}

struct PipelineCacheHeader {
  u32 magic = 0x31565350;  //"PSV1"
  u32 version = 2;  //bumped for the present.frag smooth-8bit / interlace-footY shader change

  u32 payloadSize = 0;
  u32 checksum = 0;
  u32 vendor = 0, device = 0, driver = 0, pointerSize = sizeof(void*);
  u8 uuid[VK_UUID_SIZE] = {};
};

static auto pipelineCacheChecksum(const u8* data, size_t size) -> u32 {
  u32 hash = 2166136261u;
  for(size_t i = 0; i < size; i++) {
    hash ^= data[i];
    hash *= 16777619u;
  }
  return hash;
}

auto GPUVulkan::loadPipelineCacheFile() -> std::vector<u8> {
  if(pipelineCachePath.empty()) return {};
  static constexpr u64 MostCacheBytes = 64ull * 1024ull * 1024ull;
  std::error_code ec;
  auto path = std::filesystem::path{pipelineCachePath};
  if(!std::filesystem::exists(path, ec) || ec) return {};
  auto fileSize = std::filesystem::file_size(path, ec);
  if(ec || fileSize <= sizeof(PipelineCacheHeader) || fileSize > MostCacheBytes) return {};
  std::ifstream file(path, std::ios::binary);
  if(!file) return {};
  PipelineCacheHeader header{};
  file.read((char*)&header, sizeof(header));
  if(!file) return {};
  if(header.magic != 0x31565350 || header.version != 2 || header.pointerSize != sizeof(void*)) return {};
  if(header.vendor != pipelineCacheVendor || header.device != pipelineCacheDevice ||
     header.driver != pipelineCacheDriver || std::memcmp(header.uuid, pipelineCacheUUID, VK_UUID_SIZE) != 0) return {};
  if(header.payloadSize == 0 || header.payloadSize > MostCacheBytes ||
     (u64)header.payloadSize + sizeof(header) != fileSize) return {};
  std::vector<u8> payload(header.payloadSize);
  file.read((char*)payload.data(), (std::streamsize)payload.size());
  if(!file || file.gcount() != (std::streamsize)payload.size()) return {};
  if(pipelineCacheChecksum(payload.data(), payload.size()) != header.checksum) return {};
  return payload;
}

auto GPUVulkan::savePipelineCache() -> void {
  if(pipelineCachePath.empty() || !pipelineCache || !device || lost.load() || !vk.vkGetPipelineCacheData) return;
  static constexpr u64 MostCacheBytes = 64ull * 1024ull * 1024ull;
  size_t size = 0;
  if(vk.vkGetPipelineCacheData(device, pipelineCache, &size, nullptr) != VK_SUCCESS || !size) return;
  if(size > MostCacheBytes) return;
  std::vector<u8> payload(size);
  if(vk.vkGetPipelineCacheData(device, pipelineCache, &size, payload.data()) != VK_SUCCESS || !size) return;
  payload.resize(size);
  PipelineCacheHeader header{};
  header.payloadSize = (u32)payload.size();
  header.checksum = pipelineCacheChecksum(payload.data(), payload.size());
  header.vendor = pipelineCacheVendor;
  header.device = pipelineCacheDevice;
  header.driver = pipelineCacheDriver;
  header.pointerSize = sizeof(void*);
  std::memcpy(header.uuid, pipelineCacheUUID, VK_UUID_SIZE);
  std::error_code ec;
  auto path = std::filesystem::path{pipelineCachePath};
  if(path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
  auto temporary = std::filesystem::path{pipelineCachePath + ".new"};
  {
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    if(!file) return;
    file.write((const char*)&header, sizeof(header));
    file.write((const char*)payload.data(), (std::streamsize)payload.size());
    file.close();
    if(!file) { std::filesystem::remove(temporary, ec); return; }
  }
  std::filesystem::rename(temporary, path, ec);
  if(ec) {
    std::error_code removeError;
    std::filesystem::remove(temporary, removeError);
    return;
  }
  pipelineCacheSavedBytes = payload.size();
}

auto GPUVulkan::create(void* getInstanceProcAddr, std::string& errorOut) -> bool {
  stats.enabled.store(false, std::memory_order_relaxed);
  if(const char* statSetting = std::getenv("PHOBOS_PS1_VK_STATS")) {
    stats.enabled.store(statSetting[0] && statSetting[0] != '0', std::memory_order_relaxed);
  }
  stats.windowStart = std::chrono::steady_clock::now();
  if(!getInstanceProcAddr) {
    #if !defined(_WIN32)
    const char* names[] = {
      #if defined(__APPLE__)
      "libvulkan.1.dylib", "libvulkan.dylib", "libMoltenVK.dylib",
      #elif defined(__ANDROID__)
      "libvulkan.so",
      #else
      "libvulkan.so.1", "libvulkan.so",
      #endif
      nullptr
    };
    for(u32 index = 0; names[index] && !library; index++) library = dlopen(names[index], RTLD_NOW | RTLD_LOCAL);
    if(library) getInstanceProcAddr = (void*)dlsym(library, "vkGetInstanceProcAddr");
    #endif
    if(!getInstanceProcAddr) { errorOut = "no Vulkan loader"; return false; }
  }
  loader = (PFN_vkGetInstanceProcAddr)getInstanceProcAddr;
  vk.vkGetInstanceProcAddr = loader;
  vk.vkCreateInstance = (PFN_vkCreateInstance)loader(nullptr, "vkCreateInstance");
  vk.vkEnumerateInstanceExtensionProperties =
    (PFN_vkEnumerateInstanceExtensionProperties)loader(nullptr, "vkEnumerateInstanceExtensionProperties");
  if(!vk.vkCreateInstance || !vk.vkEnumerateInstanceExtensionProperties) {
    errorOut = "no Vulkan loader";
    return false;
  }

  u32 count = 0;
  vk.vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> extensions(count);
  vk.vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data());
  bool portability = false, surfaceExt = false, androidSurface = false;
  for(auto& extension : extensions) {
    portability |= !std::strcmp(extension.extensionName, "VK_KHR_portability_enumeration");
    surfaceExt |= !std::strcmp(extension.extensionName, "VK_KHR_surface");
    androidSurface |= !std::strcmp(extension.extensionName, "VK_KHR_android_surface");
  }
  std::vector<const char*> instanceExtensions;
  if(portability) instanceExtensions.push_back("VK_KHR_portability_enumeration");
  #if defined(__ANDROID__)
  surfaceExt = surfaceExt && androidSurface;
  if(surfaceExt) {
    instanceExtensions.push_back("VK_KHR_surface");
    instanceExtensions.push_back("VK_KHR_android_surface");
  }
  #else
  surfaceExt = androidSurface = false;
  #endif
  hasSurface = surfaceExt;

  auto application = made<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
  application.pApplicationName = "Phobos PlayStation GPU renderer";
  application.applicationVersion = 1;
  auto enumerateVersion = (PFN_vkEnumerateInstanceVersion)loader(nullptr, "vkEnumerateInstanceVersion");
  u32 version = VK_API_VERSION_1_0;
  if(enumerateVersion && enumerateVersion(&version) != VK_SUCCESS) version = VK_API_VERSION_1_0;
  application.apiVersion = version >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0;

  auto instanceInfo = made<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
  instanceInfo.pApplicationInfo = &application;
  if(portability) instanceInfo.flags = 0x00000001;
  instanceInfo.enabledExtensionCount = (u32)instanceExtensions.size();
  instanceInfo.ppEnabledExtensionNames = instanceExtensions.data();
  if(vk.vkCreateInstance(&instanceInfo, nullptr, &instance) != VK_SUCCESS) {
    errorOut = "no Vulkan instance";
    return false;
  }
  #define F(name) vk.name = (PFN_##name)loader(instance, #name); \
    if(!vk.name) { errorOut = "the Vulkan driver lacks " #name; return false; }
  PS1_VULKAN_INSTANCE(F)
  #undef F
  if(hasSurface) {
    #define F(name) vk.name = (PFN_##name)loader(instance, #name); hasSurface = hasSurface && vk.name;
    PS1_VULKAN_SURFACE(F)
    #if defined(__ANDROID__)
    F(vkCreateAndroidSurfaceKHR)
    #endif
    #undef F
  }

  count = 0;
  vk.vkEnumeratePhysicalDevices(instance, &count, nullptr);
  std::vector<VkPhysicalDevice> devices(count);
  vk.vkEnumeratePhysicalDevices(instance, &count, devices.data());
  const bool onCPU = std::getenv("PS1_GPU_ON_CPU") && *std::getenv("PS1_GPU_ON_CPU");
  for(auto candidate : devices) {
    if(lost.load()) break;
    VkPhysicalDeviceProperties properties{};
    vk.vkGetPhysicalDeviceProperties(candidate, &properties);
    if(properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU && !onCPU) continue;
    u32 familyCount = 0;
    vk.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vk.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
    for(u32 index = 0; index < familyCount && !physical; index++) {
      if(!(families[index].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
      if(!(families[index].queueFlags & VK_QUEUE_TRANSFER_BIT)) continue;
      physical = candidate;
      family = index;
      familyCompute = (families[index].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0;
      deviceName = properties.deviceName;
    }
    if(physical) break;
  }
  if(!physical) { errorOut = "no Vulkan GPU"; return false; }
  vk.vkGetPhysicalDeviceMemoryProperties(physical, &memoryProperties);
  {
    VkPhysicalDeviceProperties props{};
    vk.vkGetPhysicalDeviceProperties(physical, &props);
    pipelineCacheVendor = props.vendorID;
    pipelineCacheDevice = props.deviceID;
    pipelineCacheDriver = props.driverVersion;
    std::memcpy(pipelineCacheUUID, props.pipelineCacheUUID, VK_UUID_SIZE);
    maxImageDim2D = props.limits.maxImageDimension2D;
    maxFramebufferWidth = props.limits.maxFramebufferWidth;
    maxFramebufferHeight = props.limits.maxFramebufferHeight;
    maxViewportW = props.limits.maxViewportDimensions[0];
    maxViewportH = props.limits.maxViewportDimensions[1];
    u32 limit = ps1MaxInternalScaleForLimits(maxImageDim2D, maxFramebufferWidth, maxFramebufferHeight,
                                              maxViewportW, maxViewportH);
    VkFormatProperties colorProps{}, rawProps{}, stencilProps{};
    vk.vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R8G8B8A8_UNORM, &colorProps);
    vk.vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R16_UINT, &rawProps);
    VkFormatFeatureFlags colorNeed = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                     VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    VkFormatFeatureFlags rawNeed = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                   VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if((colorProps.optimalTilingFeatures & colorNeed) != colorNeed ||
       (rawProps.optimalTilingFeatures & rawNeed) != rawNeed) limit = 1;
    computeUnpackSupported = familyCompute &&
      (colorProps.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) == VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    VkFormat dsCandidates[] = {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT};
    for(VkFormat format : dsCandidates) {
      vk.vkGetPhysicalDeviceFormatProperties(physical, format, &stencilProps);
      if((stencilProps.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) ==
         VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
        dsFormat = format;
        break;
      }
    }
    if(dsFormat == VK_FORMAT_UNDEFINED) {
      errorOut = "no depth/stencil attachment format";
      return false;
    }
    maxInternalScale = limit >= 2 ? limit : 1;
  }
  VkPhysicalDeviceFeatures deviceFeatures{};
  vk.vkGetPhysicalDeviceFeatures(physical, &deviceFeatures);
  const char* noDualSrc = std::getenv("PHOBOS_PS1_VK_NO_DUAL_SRC");
  bool forceNoDualSrc = noDualSrc && !std::strcmp(noDualSrc, "1");
  dualSrcBlend = deviceFeatures.dualSrcBlend == VK_TRUE && !forceNoDualSrc;

  u32 extensionCount = 0;
  vk.vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, nullptr);
  std::vector<VkExtensionProperties> deviceExtensions(extensionCount);
  vk.vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, deviceExtensions.data());
  std::vector<const char*> enabledDeviceExtensions;
  bool swapchainExtension = false;
  if(hasSurface) {
    for(auto& extension : deviceExtensions) {
      if(!std::strcmp(extension.extensionName, "VK_KHR_swapchain")) {
        enabledDeviceExtensions.push_back("VK_KHR_swapchain");
        swapchainExtension = true;
        break;
      }
    }
  }
  #if defined(__ANDROID__) && defined(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)
  {
    bool advertised = false;
    for(auto& extension : deviceExtensions) {
      if(!std::strcmp(extension.extensionName, VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)) {
        advertised = true;
        break;
      }
    }
    displayTimingEnabled = advertised && swapchainExtension;
    u32 requestedMode = ps1DisplayTimingModeFromEnv(std::getenv("PHOBOS_PS1_VK_DISPLAY_TIMING"));
    displayTimingActive = displayTimingEnabled && requestedMode != 0;
    if(displayTimingEnabled) {
      enabledDeviceExtensions.push_back(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
    }
  }
  #endif
  float priority = 1.0f;
  auto queueInfo = made<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
  queueInfo.queueFamilyIndex = family;
  queueInfo.queueCount = 1;
  queueInfo.pQueuePriorities = &priority;
  VkPhysicalDeviceFeatures enabledFeatures{};
  if(dualSrcBlend) enabledFeatures.dualSrcBlend = VK_TRUE;
  auto deviceInfo = made<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
  deviceInfo.queueCreateInfoCount = 1;
  deviceInfo.pQueueCreateInfos = &queueInfo;
  deviceInfo.pEnabledFeatures = &enabledFeatures;
  deviceInfo.enabledExtensionCount = (u32)enabledDeviceExtensions.size();
  deviceInfo.ppEnabledExtensionNames = enabledDeviceExtensions.data();
  if(vk.vkCreateDevice(physical, &deviceInfo, nullptr, &device) != VK_SUCCESS) {
    errorOut = "no Vulkan device";
    return false;
  }
  #define LOAD(name) vk.name = (PFN_##name)vk.vkGetDeviceProcAddr(device, #name); \
    if(!vk.name) { errorOut = "the Vulkan driver lacks " #name; return false; }
  #define F(name) LOAD(name)
  PS1_VULKAN_DEVICE(F)
  #undef F
  #undef LOAD
  if(hasSurface) {
    #define F(name) vk.name = (PFN_##name)vk.vkGetDeviceProcAddr(device, #name); \
      if(!vk.name) hasSurface = false;
    PS1_VULKAN_SWAPCHAIN(F)
    #undef F
  }
  vk.vkGetDeviceQueue(device, family, 0, &queue);
  if(!queue) { errorOut = "no Vulkan queue"; return false; }
  #if defined(__ANDROID__)
  {
    __android_log_print(ANDROID_LOG_INFO, "PhobosCore",
      "PS1 Vulkan display timing: VK_GOOGLE_display_timing=%s displayTimingTimestamp=%s",
      displayTimingEnabled ? "enabled" : "disabled",
      displayTimingActive ? "active" : "inactive");
  }
  #endif

  {
    auto cached = loadPipelineCacheFile();
    auto cacheInfo = made<VkPipelineCacheCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO);
    if(!cached.empty()) {
      cacheInfo.initialDataSize = cached.size();
      cacheInfo.pInitialData = cached.data();
    }
    if(vk.vkCreatePipelineCache(device, &cacheInfo, nullptr, &pipelineCache) != VK_SUCCESS) {
      cacheInfo.initialDataSize = 0;
      cacheInfo.pInitialData = nullptr;
      if(vk.vkCreatePipelineCache(device, &cacheInfo, nullptr, &pipelineCache) != VK_SUCCESS) {
        pipelineCache = VK_NULL_HANDLE;
        cached.clear();
      }
    }
    pipelineCacheLoadedBytes = pipelineCache ? cached.size() : 0;
  }

  auto poolInfo = made<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
  poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  poolInfo.queueFamilyIndex = family;
  if(vk.vkCreateCommandPool(device, &poolInfo, nullptr, &commandPool) != VK_SUCCESS) {
    errorOut = "no command pool";
    return false;
  }
  auto allocateBuffer = made<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
  allocateBuffer.commandPool = commandPool;
  allocateBuffer.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocateBuffer.commandBufferCount = 1;
  if(vk.vkAllocateCommandBuffers(device, &allocateBuffer, &transferCommand) != VK_SUCCESS) {
    errorOut = "no transfer command buffer";
    return false;
  }
  auto fenceInfo = made<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
  if(vk.vkCreateFence(device, &fenceInfo, nullptr, &transferFence) != VK_SUCCESS) {
    errorOut = "no transfer fence";
    return false;
  }
  if(!createBuffer(TransferBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, true,
                   transfer)) {
    errorOut = "no transfer buffer";
    return false;
  }
  for(u32 index = 0; index < Slots; index++) {
    auto& slot = slots[index];
    if(!createBuffer(VertexBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, true, true, slot.vertices) ||
       !createBuffer(UploadBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, true, slot.upload)) {
      errorOut = "no slot buffers";
      return false;
    }
    if(vk.vkAllocateCommandBuffers(device, &allocateBuffer, &slot.command) != VK_SUCCESS ||
       vk.vkCreateFence(device, &fenceInfo, nullptr, &slot.fence) != VK_SUCCESS) {
      errorOut = "no slot command/fence";
      return false;
    }
  }
  if(!createResources()) {
    errorOut = error.empty() ? "no renderer resources" : error;
    return false;
  }
  active = {};
  allCpuDirty = true;
  forceFullUpload = true;
  cpuDirtyRows.fill(0);
  gpuDirtyRows.fill(0);
  gpuDirtyPages.fill(0);
  invalidateAllStencilDirty();
  gpuVramDirty.store(false, std::memory_order_release);
  cpuCachesAuthoritative = true;
  errorOut.clear();
  return true;
}

auto GPUVulkan::destroy() -> void {
  if(device && vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
  savePipelineCache();
  if(pipelineCache && device && vk.vkDestroyPipelineCache) {
    vk.vkDestroyPipelineCache(device, pipelineCache, nullptr);
    pipelineCache = VK_NULL_HANDLE;
  }
  for(u32 index = 0; index < Slots && device; index++) {
    auto& slot = slots[index];
    if(slot.busy && slot.fence) vk.vkWaitForFences(device, 1, &slot.fence, VK_TRUE, 1000000000ull);
    if(slot.fence) { vk.vkDestroyFence(device, slot.fence, nullptr); slot.fence = VK_NULL_HANDLE; }
    if(slot.command && commandPool) {
      vk.vkFreeCommandBuffers(device, commandPool, 1, &slot.command);
      slot.command = VK_NULL_HANDLE;
    }
    destroyBuffer(slot.vertices);
    destroyBuffer(slot.upload);
    slot = {};
  }
  destroySwapchain();
  destroyPresentResourcesOnly();
  destroySurface();
  destroyFilterResourcesLocked();
  //Pipelines and shader modules.
  for(u32 b = 0; b < HwBlendCount; b++) {
    for(u32 s = 0; s < HwStencilCount; s++) {
      if(drawPipeline[b][s]) { vk.vkDestroyPipeline(device, drawPipeline[b][s], nullptr); drawPipeline[b][s] = VK_NULL_HANDLE; }
      if(drawDualPipeline[b][s]) { vk.vkDestroyPipeline(device, drawDualPipeline[b][s], nullptr); drawDualPipeline[b][s] = VK_NULL_HANDLE; }
    }
  }
  if(unpackPipeline) { vk.vkDestroyPipeline(device, unpackPipeline, nullptr); unpackPipeline = VK_NULL_HANDLE; }
  if(unpackComputePipeline) { vk.vkDestroyPipeline(device, unpackComputePipeline, nullptr); unpackComputePipeline = VK_NULL_HANDLE; }
  if(resolvePipeline) { vk.vkDestroyPipeline(device, resolvePipeline, nullptr); resolvePipeline = VK_NULL_HANDLE; }
  if(stencilPipeline) { vk.vkDestroyPipeline(device, stencilPipeline, nullptr); stencilPipeline = VK_NULL_HANDLE; }
  if(drawVert) { vk.vkDestroyShaderModule(device, drawVert, nullptr); drawVert = VK_NULL_HANDLE; }
  if(drawFrag) { vk.vkDestroyShaderModule(device, drawFrag, nullptr); drawFrag = VK_NULL_HANDLE; }
  if(drawDualFrag) { vk.vkDestroyShaderModule(device, drawDualFrag, nullptr); drawDualFrag = VK_NULL_HANDLE; }
  if(unpackVert) { vk.vkDestroyShaderModule(device, unpackVert, nullptr); unpackVert = VK_NULL_HANDLE; }
  if(unpackFrag) { vk.vkDestroyShaderModule(device, unpackFrag, nullptr); unpackFrag = VK_NULL_HANDLE; }
  if(unpackComp) { vk.vkDestroyShaderModule(device, unpackComp, nullptr); unpackComp = VK_NULL_HANDLE; }
  if(resolveVert) { vk.vkDestroyShaderModule(device, resolveVert, nullptr); resolveVert = VK_NULL_HANDLE; }
  if(resolveFrag) { vk.vkDestroyShaderModule(device, resolveFrag, nullptr); resolveFrag = VK_NULL_HANDLE; }
  if(stencilVert) { vk.vkDestroyShaderModule(device, stencilVert, nullptr); stencilVert = VK_NULL_HANDLE; }
  if(stencilFrag) { vk.vkDestroyShaderModule(device, stencilFrag, nullptr); stencilFrag = VK_NULL_HANDLE; }
  if(drawLayout) { vk.vkDestroyPipelineLayout(device, drawLayout, nullptr); drawLayout = VK_NULL_HANDLE; }
  if(unpackLayout) { vk.vkDestroyPipelineLayout(device, unpackLayout, nullptr); unpackLayout = VK_NULL_HANDLE; }
  if(unpackComputeLayout) { vk.vkDestroyPipelineLayout(device, unpackComputeLayout, nullptr); unpackComputeLayout = VK_NULL_HANDLE; }
  if(resolveLayout) { vk.vkDestroyPipelineLayout(device, resolveLayout, nullptr); resolveLayout = VK_NULL_HANDLE; }
  if(stencilLayout) { vk.vkDestroyPipelineLayout(device, stencilLayout, nullptr); stencilLayout = VK_NULL_HANDLE; }
  if(descriptorPool) { vk.vkDestroyDescriptorPool(device, descriptorPool, nullptr); descriptorPool = VK_NULL_HANDLE; }
  if(drawSetLayout) { vk.vkDestroyDescriptorSetLayout(device, drawSetLayout, nullptr); drawSetLayout = VK_NULL_HANDLE; }
  if(unpackSetLayout) { vk.vkDestroyDescriptorSetLayout(device, unpackSetLayout, nullptr); unpackSetLayout = VK_NULL_HANDLE; }
  if(unpackComputeSetLayout) { vk.vkDestroyDescriptorSetLayout(device, unpackComputeSetLayout, nullptr); unpackComputeSetLayout = VK_NULL_HANDLE; }
  if(resolveSetLayout) { vk.vkDestroyDescriptorSetLayout(device, resolveSetLayout, nullptr); resolveSetLayout = VK_NULL_HANDLE; }
  if(stencilSetLayout) { vk.vkDestroyDescriptorSetLayout(device, stencilSetLayout, nullptr); stencilSetLayout = VK_NULL_HANDLE; }
  if(scanSetLayout) { vk.vkDestroyDescriptorSetLayout(device, scanSetLayout, nullptr); scanSetLayout = VK_NULL_HANDLE; }
  if(presentSetLayout) { vk.vkDestroyDescriptorSetLayout(device, presentSetLayout, nullptr); presentSetLayout = VK_NULL_HANDLE; }
  if(nearestSampler) { vk.vkDestroySampler(device, nearestSampler, nullptr); nearestSampler = VK_NULL_HANDLE; }
  if(linearSampler) { vk.vkDestroySampler(device, linearSampler, nullptr); linearSampler = VK_NULL_HANDLE; }
  destroyTargets();
  destroyFramebuffer(fbResolve);
  destroyImage(rawImage, rawMemory, rawView);
  if(drawPass) { vk.vkDestroyRenderPass(device, drawPass, nullptr); drawPass = VK_NULL_HANDLE; }
  if(unpackPass) { vk.vkDestroyRenderPass(device, unpackPass, nullptr); unpackPass = VK_NULL_HANDLE; }
  if(resolvePass) { vk.vkDestroyRenderPass(device, resolvePass, nullptr); resolvePass = VK_NULL_HANDLE; }
  if(stencilPass) { vk.vkDestroyRenderPass(device, stencilPass, nullptr); stencilPass = VK_NULL_HANDLE; }
  #if defined(__ANDROID__)
  if(auto window = nativeWindow.exchange(nullptr, std::memory_order_acq_rel)) {
    ANativeWindow_release((ANativeWindow*)window);
  }
  #else
  nativeWindow.store(nullptr, std::memory_order_release);
  #endif
  if(transferFence && device) vk.vkDestroyFence(device, transferFence, nullptr);
  if(transferCommand && commandPool && device) vk.vkFreeCommandBuffers(device, commandPool, 1, &transferCommand);
  if(commandPool && device) vk.vkDestroyCommandPool(device, commandPool, nullptr);
  destroyBuffer(transfer);
  if(device && vk.vkDestroyDevice) { vk.vkDestroyDevice(device, nullptr); device = VK_NULL_HANDLE; }
  if(instance) {
    if(surface && vk.vkDestroySurfaceKHR) vk.vkDestroySurfaceKHR(instance, surface, nullptr);
    if(vk.vkDestroyInstance) vk.vkDestroyInstance(instance, nullptr);
    instance = VK_NULL_HANDLE;
  }
  #if !defined(_WIN32)
  if(library) { dlclose(library); library = nullptr; }
  #else
  library = nullptr;
  #endif
  queue = VK_NULL_HANDLE;
  physical = VK_NULL_HANDLE;
  loader = nullptr;
  vk = {};
  surface = VK_NULL_HANDLE;
  swapImages.clear();
  retiredAcquireSemaphores.clear();
  active = {};
  drawSet = unpackSet = resolveSet = stencilSet = scanSet = presentSet = VK_NULL_HANDLE;
  unpackComputeSet = VK_NULL_HANDLE;
  for(u32 index = 0; index < PresentFrames; index++) presentFrames[index] = {};
  scanPipeline = VK_NULL_HANDLE;
  scanResourcesReady = false;
  scanOutWidth = 2812;
  scanOutHeight = 576;
  internalScale = 1;
  hiResOwned = {};
  filterTargetActive = false;
  colorFilterImage = VK_NULL_HANDLE;
  colorFilterMemory = VK_NULL_HANDLE;
  colorFilterView = VK_NULL_HANDLE;
  drawFilterPass = VK_NULL_HANDLE;
  fbDrawFiltered = VK_NULL_HANDLE;
  drawFilteredFrag = VK_NULL_HANDLE;
  for(u32 b = 0; b < HwBlendCount; b++)
    for(u32 s = 0; s < HwStencilCount; s++) drawFilteredPipeline[b][s] = VK_NULL_HANDLE;
  pipelineCache = VK_NULL_HANDLE;
  pipelineCacheLoadedBytes = 0;
  pipelineCacheSavedBytes = 0;
  surfaceOwned.store(false, std::memory_order_release);
  windowGeneration = 0;
  suboptimal = {};
  presentFailureCount = 0;
}

auto GPUVulkan::selfCheck() -> bool {
  if(lost.load() || failed || !device) return false;
  std::lock_guard lock(backendMutex);
  //Draw one flat 1x1 rectangle through the real hardware pipeline and verify its raw VRAM value.
  active = {};
  allCpuDirty = true;
  forceFullUpload = true;
  cpuCachesAuthoritative = true;
  gpuDirtyPages.fill(0);
  gpuDirtyRows.fill(0);
  gpuVramDirty.store(false, std::memory_order_release);
  //Clear via a full upload of the CPU mirror.
  GPU::Render render{};
  render.command = 0x60;
  render.dithering = 0;
  render.interlacedRendering = false;
  render.activeLineLSB = 0;
  render.semiTransparency = 0;
  render.checkMaskBit = false;
  render.forceMaskBit = false;
  render.drawingAreaOriginX1 = 0; render.drawingAreaOriginY1 = 0;
  render.drawingAreaOriginX2 = 1023; render.drawingAreaOriginY2 = 511;
  render.drawingAreaOffsetX = 0; render.drawingAreaOffsetY = 0;
  render.textureDepth = 0;
  render.texturePageBaseX = 0; render.texturePageBaseY = 0;
  render.texturePaletteX = 0; render.texturePaletteY = 0;
  render.texelMaskX = 0xffffffffu; render.texelMaskY = 0xffffffffu;
  render.texelOffsetX = 0; render.texelOffsetY = 0;
  render.textureFlipX = false; render.textureFlipY = false;
  render.v0.r = 0x40; render.v0.g = 0x80; render.v0.b = 0xc0;
  render.v0.x = 3; render.v0.y = 2;
  render.size.w = 1; render.size.h = 1;
  //Initial upload/unpack of the host mirror.
  const u16 savedPixel = gpu.vram2D[2][3];
  if(!ensureSlotLocked()) return false;
  if(!appendPrimitiveDraws(render, 0x60)) return false;
  if(!flushLocked()) return false;
  if(!waitAllSubmittedLocked()) return false;
  if(!readbackAllLocked(false)) return false;
  const u16 want = (u16)((0x40 >> 3) | ((0x80 >> 3) << 5) | ((0xc0 >> 3) << 10));
  u16 got = gpu.vram2D[2][3];
  bool ok = got == want;
  gpu.vram2D[2][3] = savedPixel;
  //Leave the backend ready for the caller's resetFromCpu() upload.
  allCpuDirty = true;
  forceFullUpload = true;
  cpuDirtyRows.fill(0);
  gpuDirtyRows.fill(0);
  gpuDirtyPages.fill(0);
  gpuVramDirty.store(false, std::memory_order_release);
  invalidateAllStencilDirty();
  active = {};
  return ok;
}

//-------------------------------------------------------------------------------------------------------------------
//CPU geometry, PS1 exact scanline setup, dirty page tracking and draw recording.

static auto alignUp(VkDeviceSize value, VkDeviceSize alignment) -> VkDeviceSize {
  return (value + alignment - 1) & ~(alignment - 1);
}

static alwaysinline auto ps1I11(s32 value) -> s32 {
  value &= 0x7ff;
  return (value & 0x400) ? value - 0x800 : value;
}

static alwaysinline auto ps1Weight(s32 ax, s32 ay, s32 bx, s32 by, s32 cx, s32 cy) -> s32 {
  return (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
}

static alwaysinline auto ps1DrawableArea(const GPU::Vertex& a, const GPU::Vertex& b, const GPU::Vertex& c) -> s32 {
  s32 minX = std::min({a.x, b.x, c.x}), maxX = std::max({a.x, b.x, c.x});
  s32 minY = std::min({a.y, b.y, c.y}), maxY = std::max({a.y, b.y, c.y});
  if(maxX - minX >= 1024 || maxY - minY >= 512) return 0;
  return ps1Weight(a.x, a.y, b.x, b.y, c.x, c.y);
}

static alwaysinline auto ps1Delta(const GPU::Vertex& a, const GPU::Vertex& b, const GPU::Vertex& c,
                                  const s32 d[3], s32 area, int shift) -> GPU::Delta {
  s64 x = s64(b.y - c.y) * d[0] + s64(c.y - a.y) * d[1] + s64(a.y - b.y) * d[2];
  s64 y = s64(c.x - b.x) * d[0] + s64(a.x - c.x) * d[1] + s64(b.x - a.x) * d[2];
  return {(s32)((x << shift) / area), (s32)((y << shift) / area)};
}

struct PsEdge {
  s32 y0 = 0, y1 = 0;
  s64 x = 0;
  s64 step = 0;
  bool active = false;
};

static auto makePsEdge(const GPU::Vertex& from, const GPU::Vertex& to) -> PsEdge {
  PsEdge edge;
  if(from.y == to.y) return edge;
  constexpr s32 EdgeBits = 20;
  constexpr s64 EdgeFraction = (1ll << EdgeBits) - 1;
  s32 height = abs(to.y - from.y);
  edge.y0 = from.y;
  edge.y1 = to.y;
  edge.x = (s64(from.x) << EdgeBits) | EdgeFraction;
  edge.step = (s64(to.x - from.x) << EdgeBits) / height;
  if(edge.step < 0) edge.step--;
  if(to.y < from.y) edge.step = -edge.step;
  edge.active = true;
  return edge;
}

static auto packHsRows(s32 lo, s32 hi) -> s32 {
  return s32((u32(lo & 0xffff)) | (u32(hi & 0xffff) << 16));
}

static auto ps1DrawableArea1x(const GPU::Render& render) -> s32 {
  return ps1DrawableArea(render.v0, render.v1, render.v2);
}

auto GPUVulkan::emitVertex(std::vector<HwVertex>& stream, const HwVertex& v) -> u32 {
  u32 index = (u32)stream.size();
  stream.push_back(v);
  return index;
}

auto GPUVulkan::appendQuad(const HwDraw&, std::vector<HwVertex>& stream, const HwVertex& attrs, f32 x0, f32 y0,
                           f32 x1, f32 y1, s32, s32) -> void {
  HwVertex a = attrs, b = attrs, c = attrs, d = attrs, e = attrs, f = attrs;
  a.pos[0] = x0; a.pos[1] = y0;
  b.pos[0] = x1; b.pos[1] = y0;
  c.pos[0] = x0; c.pos[1] = y1;
  d.pos[0] = x1; d.pos[1] = y0;
  e.pos[0] = x1; e.pos[1] = y1;
  f.pos[0] = x0; f.pos[1] = y1;
  stream.push_back(a); stream.push_back(b); stream.push_back(c);
  stream.push_back(d); stream.push_back(e); stream.push_back(f);
}

//Conservative 16x8-pixel tile mask read by a textured draw.
static auto computeTexPages(const GPU::Render& render, bool textured, u32 texDepth, bool rectMode,
                            bool isLine) -> HwTileMask {
  HwTileMask mask{};
  if(!textured || isLine) return mask;
  auto markRectPages = [&](s32 x, s32 y, u32 width, u32 height) {
    if(!width || !height) return;
    auto expandX = [&](s32 start, u32 span, auto&& fn) {
      if(span >= 1024) { fn(0u, 64u); return; }
      s32 s = ((start % 1024) + 1024) % 1024;
      u32 end = (u32)s + span;
      if(end <= 1024) fn((u32)s >> 4, ((end - 1) >> 4) + 1);
      else {
        fn((u32)s >> 4, 64u);
        u32 e2 = end - 1024;
        fn(0u, ((e2 - 1) >> 4) + 1);
      }
    };
    auto expandY = [&](s32 start, u32 span, auto&& fn) {
      if(span >= 512) { fn(0u, 64u); return; }
      s32 s = ((start % 512) + 512) % 512;
      u32 end = (u32)s + span;
      if(end <= 512) fn((u32)s >> 3, ((end - 1) >> 3) + 1);
      else {
        fn((u32)s >> 3, 64u);
        u32 e2 = end - 512;
        fn(0u, ((e2 - 1) >> 3) + 1);
      }
    };
    expandY(y, height, [&](u32 r0, u32 r1) {
      expandX(x, width, [&](u32 c0, u32 c1) {
        for(u32 r = r0; r < r1 && r < 64; r++) {
          for(u32 c = c0; c < c1 && c < 64; c++) {
            u32 page = r * 64 + c;
            mask[page >> 6] |= 1ull << (page & 63);
          }
        }
      });
    });
  };
  //Conservative UV ranges in [0,255].
  s32 uMin = 0, uMax = 255, vMin = 0, vMax = 255;
  bool fullUV = false;
  u32 maskX = (u32)render.texelMaskX, maskY = (u32)render.texelMaskY;
  bool identityWindow = (maskX == 0xffffffffu) && (maskY == 0xffffffffu) &&
                        render.texelOffsetX == 0 && render.texelOffsetY == 0;
  if(!identityWindow) {
    fullUV = true;
  } else if(rectMode) {
    s32 u = render.v0.u, v = render.v0.v, uinc = 1, vinc = 1;
    if(render.textureFlipX) { u = render.v0.u | 1; uinc = -1; }
    if(render.textureFlipY) { vinc = -1; }
    u32 width = std::min<u32>(render.size.w, 1024u), height = std::min<u32>(render.size.h, 512u);
    if(render.size.w == 0 || render.size.h == 0) return mask;
    if(width >= 256 || height >= 256) fullUV = true;
    else {
      s32 uEnd = u + (s32)(width - 1) * uinc;
      s32 vEnd = v + (s32)(height - 1) * vinc;
      uMin = std::min(u, uEnd); uMax = std::max(u, uEnd);
      vMin = std::min(v, vEnd); vMax = std::max(v, vEnd);
    }
  } else {
    s32 us[4], vs[4];
    u32 n = render.command >= 0x20 && render.command <= 0x3f && (render.command & 8) ? 4u : 3u;
    us[0] = render.v0.u; vs[0] = render.v0.v;
    us[1] = render.v1.u; vs[1] = render.v1.v;
    us[2] = render.v2.u; vs[2] = render.v2.v;
    if(n == 4) { us[3] = render.v3.u; vs[3] = render.v3.v; }
    uMin = uMax = us[0]; vMin = vMax = vs[0];
    for(u32 i = 1; i < n; i++) {
      uMin = std::min(uMin, us[i]); uMax = std::max(uMax, us[i]);
      vMin = std::min(vMin, vs[i]); vMax = std::max(vMax, vs[i]);
    }
    if(uMax - uMin + 2 >= 256 || vMax - vMin + 2 >= 256) fullUV = true;
  }
  auto modIntervals = [](s32 lo, s32 hi) -> std::vector<std::pair<s32, s32>> {
    std::vector<std::pair<s32, s32>> out;
    if(hi - lo >= 255) { out.emplace_back(0, 255); return out; }
    if(hi < lo) std::swap(lo, hi);
    s32 s = ((lo % 256) + 256) % 256;
    s32 len = (hi - lo) + 1;
    if(s + len <= 256) out.emplace_back(s, s + len - 1);
    else {
      out.emplace_back(s, 255);
      out.emplace_back(0, s + len - 1 - 256);
    }
    return out;
  };
  if(fullUV) {
    uMin = 0; uMax = 255; vMin = 0; vMax = 255;
  }
  auto uInts = fullUV ? std::vector<std::pair<s32, s32>>{{0, 255}} : modIntervals(uMin, uMax);
  auto vInts = fullUV ? std::vector<std::pair<s32, s32>>{{0, 255}} : modIntervals(vMin, vMax);
  u32 pageX = (u32)render.texturePageBaseX;
  u32 pageY = (u32)render.texturePageBaseY;
  for(auto [va, vb] : vInts) {
    s32 yStart = (s32)pageY + va;
    s32 yEnd = (s32)pageY + vb;
    //Rows >= 512 read the PS1 open-bus constant 0x7fff rather than VRAM.
    s32 cy0 = std::max<s32>(0, yStart);
    s32 cy1 = std::min<s32>(511, yEnd);
    if(cy0 > cy1) continue;
    for(auto [ua, ub] : uInts) {
      s32 wordStart, wordEnd;
      if(texDepth == 0) {
        wordStart = (s32)pageX + (ua >> 2);
        wordEnd = (s32)pageX + (ub >> 2);
      } else if(texDepth == 1) {
        wordStart = (s32)pageX + (ua >> 1);
        wordEnd = (s32)pageX + (ub >> 1);
      } else {
        wordStart = (s32)pageX + ua;
        wordEnd = (s32)pageX + ub;
      }
      if(wordEnd < wordStart) std::swap(wordStart, wordEnd);
      markRectPages(wordStart, cy0, (u32)(wordEnd - wordStart + 1), (u32)(cy1 - cy0 + 1));
    }
  }
  //CLUT reads for 4/8bpp.
  if(texDepth < 2) {
    u32 clutCount = texDepth == 0 ? 16u : 256u;
    markRectPages((s32)render.texturePaletteX, (s32)(render.texturePaletteY & 511u), clutCount, 1);
  }
  return mask;
}

enum : u32 {
  HwFlagTexture = 1u << 0,
  HwFlagRaw = 1u << 1,
  HwFlagShade = 1u << 2,
  HwFlagDither = 1u << 3,
  HwFlagRect = 1u << 4,
  HwFlagAlpha = 1u << 5,
  HwFlagForce = 1u << 6,
  HwFlagError = 1u << 11,
  HwFlagFill = 1u << 12,
  HwFlagInterlace = 1u << 13,
  HwFlagCopy = 1u << 14,
};

static auto expandTrianglePoints(double p[3][2], double margin) -> void {
  double cross = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) -
                 (p[2][0] - p[0][0]) * (p[1][1] - p[0][1]);
  if(std::fabs(cross) < 1e-6) return;
  double cx = (p[0][0] + p[1][0] + p[2][0]) / 3.0;
  double cy = (p[0][1] + p[1][1] + p[2][1]) / 3.0;
  struct Line { double px, py, dx, dy; };
  Line lines[3]{};
  for(u32 i = 0; i < 3; i++) {
    const auto& A = p[i];
    const auto& B = p[(i + 1) % 3];
    double dx = B[0] - A[0], dy = B[1] - A[1];
    double len = std::sqrt(dx * dx + dy * dy);
    if(len < 1e-9) { lines[i] = {A[0], A[1], dx, dy}; continue; }
    double nx = -dy / len, ny = dx / len;
    if(nx * (cx - A[0]) + ny * (cy - A[1]) > 0.0) { nx = -nx; ny = -ny; }
    lines[i] = {A[0] + nx * margin, A[1] + ny * margin, dx, dy};
  }
  double q[3][2];
  for(u32 i = 0; i < 3; i++) {
    const Line& l1 = lines[(i + 2) % 3];
    const Line& l2 = lines[i];
    double denom = l1.dx * l2.dy - l1.dy * l2.dx;
    if(std::fabs(denom) < 1e-9) {
      q[i][0] = p[i][0]; q[i][1] = p[i][1];
      continue;
    }
    double rx = l2.px - l1.px, ry = l2.py - l1.py;
    double t = (rx * l2.dy - ry * l2.dx) / denom;
    q[i][0] = l1.px + t * l1.dx;
    q[i][1] = l1.py + t * l1.dy;
  }
  for(u32 i = 0; i < 3; i++) { p[i][0] = q[i][0]; p[i][1] = q[i][1]; }
}

auto GPUVulkan::makeTriangleAttrs(HwVertex& out, const GPU::Render& render, const GPU::Vertex& v0,
                                  const GPU::Vertex& v1, const GPU::Vertex& v2, bool textured, bool shade,
                                  bool raw, bool alpha, bool forceMask, u32 semi, u32 depth, bool hiMode,
                                  u32 scale, bool wantParts, double& outA0x, double& outA0y, double& outA1x,
                                  double& outA1y, double& outA2x, double& outA2y) -> bool {
  s32 signedArea = ps1DrawableArea(v0, v1, v2);
  if(signedArea == 0) return false;
  s32 area = signedArea;
  GPU::Vertex g0 = v0, g1 = v1, g2 = v2;
  if(area < 0) { std::swap(g1, g2); area = -area; }
  s32 scaleI = hiMode ? (s32)scale : 1;
  int shift = 12;
  GPU::Delta dr{}, dg{}, db{}, du{}, dv{};
  if(shade) {
    s32 r[3] = {g0.r, g1.r, g2.r};
    s32 g[3] = {g0.g, g1.g, g2.g};
    s32 b[3] = {g0.b, g1.b, g2.b};
    dr = ps1Delta(g0, g1, g2, r, area, 12);
    dg = ps1Delta(g0, g1, g2, g, area, 12);
    db = ps1Delta(g0, g1, g2, b, area, 12);
  }
  if(textured) {
    s32 u[3] = {g0.u, g1.u, g2.u};
    s32 v[3] = {g0.v, g1.v, g2.v};
    du = ps1Delta(g0, g1, g2, u, area, 12);
    dv = ps1Delta(g0, g1, g2, v, area, 12);
  }
  GPU::Vertex xs0 = v0, xs1 = v1, xs2 = v2;
  if(xs1.y < xs0.y) std::swap(xs0, xs1);
  if(xs2.y < xs1.y) std::swap(xs1, xs2);
  if(xs1.y < xs0.y) std::swap(xs0, xs1);
  if(signedArea < 0) std::swap(xs0, xs2);
  if(xs1.x < xs0.x) std::swap(xs0, xs1);
  if(xs2.x < xs1.x) std::swap(xs1, xs2);
  if(xs1.x < xs0.x) std::swap(xs0, xs1);

  s32 offsetX = ps1I11((s32)render.drawingAreaOffsetX);
  s32 offsetY = ps1I11((s32)render.drawingAreaOffsetY);
  s32 baseX = ps1I11(xs0.x + offsetX);
  s32 baseY = ps1I11(xs0.y + offsetY);
  s32 rBase = 0, gBase = 0, bBase = 0;
  s64 half = 1ll << (shift - 1);
  if(shade) {
    rBase = (s32)((s64(xs0.r) << shift) + half);
    gBase = (s32)((s64(xs0.g) << shift) + half);
    bBase = (s32)((s64(xs0.b) << shift) + half);
  }
  s32 uBase = 0, vBase = 0;
  if(textured) {
    uBase = (s32)((s64(xs0.u) << shift) + half);
    vBase = (s32)((s64(xs0.v) << shift) + half);
  }

  u32 flags = 0;
  if(textured) flags |= HwFlagTexture;
  if(raw) flags |= HwFlagRaw;
  if(shade) flags |= HwFlagShade;
  bool ditherTemplate = (shade && !(textured && raw)) || (textured && !raw);
  if(render.dithering && ditherTemplate) flags |= HwFlagDither;
  if(alpha) flags |= HwFlagAlpha;
  if(forceMask) flags |= HwFlagForce;
  flags |= (semi & 3u) << 7;
  flags |= (depth & 3u) << 9;
  if(render.interlacedRendering) flags |= HwFlagInterlace;

  //Exact PS1 scanline parts (two parts at most), built identically to the software rasterizer.
  HwVertex base{};
  base.state[0] = (s32)flags;
  base.state[1] = (s32)render.v0.r | ((s32)render.v0.g << 8) | ((s32)render.v0.b << 16);
  if(render.command >= 0x20 && render.command <= 0x3f && (render.command & 8)) {
    //For the second triangle of a quadrilateral the caller passes the triangle's own first vertex.
    base.state[1] = (s32)v0.r | ((s32)v0.g << 8) | ((s32)v0.b << 16);
  }
  base.state[2] = baseX;
  base.state[3] = baseY;
  base.colorBase[0] = rBase;
  base.colorBase[1] = gBase;
  base.colorBase[2] = bBase;
  base.colorBase[3] = offsetX;
  base.colorDelta[0] = dr.x;
  base.colorDelta[1] = dr.y;
  base.colorDelta[2] = dg.x;
  base.colorDelta[3] = dg.y;
  base.colorDelta2[0] = db.x;
  base.colorDelta2[1] = db.y;
  base.colorDelta2[2] = offsetY;
  base.colorDelta2[3] = 0;
  base.uvBase[0] = uBase;
  base.uvBase[1] = vBase;
  base.uvBase[2] = du.x;
  base.uvBase[3] = du.y;
  base.uvDelta[0] = dv.x;
  base.uvDelta[1] = dv.y;
  base.uvDelta[2] = 0;
  base.uvDelta[3] = 0;
  base.tex0[0] = (s32)render.texturePageBaseX;
  base.tex0[1] = (s32)render.texturePageBaseY;
  base.tex0[2] = (s32)render.texturePaletteX;
  base.tex0[3] = (s32)render.texturePaletteY;
  base.tex1[0] = render.texelMaskX;
  base.tex1[1] = render.texelMaskY;
  base.tex1[2] = render.texelOffsetX;
  base.tex1[3] = render.texelOffsetY;
  base.tex2[0] = 0;
  base.tex2[1] = render.interlacedRendering ? (s32)render.activeLineLSB : 0;
  if(textured) {
    s32 minU = std::min({v0.u, v1.u, v2.u});
    s32 maxU = std::max({v0.u, v1.u, v2.u});
    s32 minV = std::min({v0.v, v1.v, v2.v});
    s32 maxV = std::max({v0.v, v1.v, v2.v});
    base.tex2[2] = packHsRows(minU, maxU);
    base.tex2[3] = packHsRows(minV, maxV);
  } else {
    base.tex2[2] = 0;
    base.tex2[3] = 0;
  }
  base.tri[0] = v0.x; base.tri[1] = v0.y;
  base.tri[2] = v1.x; base.tri[3] = v1.y;
  base.tri[4] = v2.x; base.tri[5] = v2.y;

  if(wantParts) {
    s32 partCount = 0;
    struct Part { s32 rowLo = 0, rowHi = 0, lx = 0, ls = 0, rx = 0, rs = 0; } parts[2]{};
    auto addPart = [&](s32 start, s32 end, PsEdge minor, PsEdge major, bool minorLeft) {
      if(start == end || partCount >= 2) return;
      PsEdge L = minorLeft ? minor : major;
      PsEdge R = minorLeft ? major : minor;
      //drawPart's span rows are its y variable (start..end-1 down, or start-1..end up).
      s32 rowLo = std::min(start, end), rowHi = std::max(start, end);
      s64 evalY = s64(rowLo);
      s64 lx = L.x + L.step * (evalY - L.y0);
      s64 rx = R.x + R.step * (evalY - R.y0);
      Part& p = parts[partCount++];
      p.rowLo = rowLo; p.rowHi = rowHi;
      p.lx = (s32)lx; p.ls = (s32)L.step;
      p.rx = (s32)rx; p.rs = (s32)R.step;
    };
    auto t0 = g0, t1 = g1, t2 = g2;
    if(t1.y < t0.y) std::swap(t0, t1);
    if(t2.y < t1.y) std::swap(t1, t2);
    if(t1.y < t0.y) std::swap(t0, t1);
    if(t0.y != t2.y) {
      bool minorLeft = ps1Weight(t0.x, t0.y, t1.x, t1.y, t2.x, t2.y) < 0;
      auto part = [&](s32 start, s32 end, PsEdge minor, PsEdge major) {
        addPart(start, end, minor, major, minorLeft);
      };
      if(xs0.y == t0.y) {
        auto major = makePsEdge(t0, t2);
        part(t0.y, t1.y, makePsEdge(t0, t1), major);
        part(t1.y, t2.y, makePsEdge(t1, t2), major);
      } else if(xs0.y == t2.y) {
        auto major = makePsEdge(t2, t0);
        part(t2.y, t1.y, makePsEdge(t2, t1), major);
        part(t1.y, t0.y, makePsEdge(t1, t0), major);
      } else {
        auto major = makePsEdge(t0, t2);
        part(t1.y, t2.y, makePsEdge(t1, t2), major);
        part(t1.y, t0.y, makePsEdge(t1, t0), major);
      }
    }
    for(s32 i = 0; i < 2; i++) {
      if(parts[i].rowHi > parts[i].rowLo) {
        if(i == 0) {
          base.part0[0] = packHsRows(parts[0].rowLo, parts[0].rowHi);
          base.part0[1] = parts[0].lx;
          base.part0[2] = parts[0].ls;
          base.part0[3] = parts[0].rx;
          base.part1[0] = parts[0].rs;
        } else {
          base.part1[1] = packHsRows(parts[1].rowLo, parts[1].rowHi);
          base.part1[2] = parts[1].lx;
          base.part1[3] = parts[1].ls;
          base.part2[0] = parts[1].rx;
          base.part2[1] = parts[1].rs;
        }
      }
    }
  }

  double rawPts[3][2] = {
    {(double)v0.x, (double)v0.y},
    {(double)v1.x, (double)v1.y},
    {(double)v2.x, (double)v2.y},
  };
  double geom[3][2];
  if(hiMode) {
    for(u32 i = 0; i < 3; i++) {
      geom[i][0] = (rawPts[i][0] + offsetX) * (double)scaleI;
      geom[i][1] = (rawPts[i][1] + offsetY) * (double)scaleI;
    }
  } else {
    for(u32 i = 0; i < 3; i++) {
      geom[i][0] = rawPts[i][0] + offsetX;
      geom[i][1] = rawPts[i][1] + offsetY - 0.5;
    }
  }
  outA0x = geom[0][0]; outA0y = geom[0][1];
  outA1x = geom[1][0]; outA1y = geom[1][1];
  outA2x = geom[2][0]; outA2y = geom[2][1];
  out = base;
  return true;
}

auto GPUVulkan::appendTriangle(HwDraw&, const GPU::Render& render, const GPU::Vertex& a, const GPU::Vertex& b,
                               const GPU::Vertex& c, bool, bool textured, bool shade, bool raw, bool alpha,
                               bool forceMask, bool checkMask, u32 semi, u32 depth, bool rect,
                               bool hiGeometry) -> void {
  (void)checkMask; (void)rect;
  HwVertex attrs{};
  double ax, ay, bx, by, cx, cy;
  bool hiMode = hiGeometry;
  if(!makeTriangleAttrs(attrs, render, a, b, c, textured, shade, raw, alpha, forceMask, semi, depth, hiMode,
                        internalScale, true, ax, ay, bx, by, cx, cy)) return;
  double pts[3][2] = {{ax, ay}, {bx, by}, {cx, cy}};
  //Conservative hardware triangle superset; draw.frag enforces exact PS1 coverage at 1x and at
  //hi-res subpixel (0,0), and true N-times triangle edges at the other hi-res subpixels.
  expandTrianglePoints(pts, hiMode ? 3.0 * (double)internalScale + 1.0 : 3.0);
  for(u32 i = 0; i < 3; i++) {
    HwVertex v = attrs;
    v.pos[0] = (f32)pts[i][0];
    v.pos[1] = (f32)pts[i][1];
    active.vertices.push_back(v);
  }
}

auto GPUVulkan::appendRect(HwDraw& draw, const GPU::Render& render, bool, bool textured, bool, bool raw, bool alpha,
                           bool forceMask, bool checkMask, u32 semi, u32 depth, bool hiGeometry) -> void {
  (void)checkMask;
  draw.rect = true;
  draw.filterError = false;
  s32 offsetX = ps1I11((s32)render.drawingAreaOffsetX);
  s32 offsetY = ps1I11((s32)render.drawingAreaOffsetY);
  bool hiMode = hiGeometry;
  s32 scale = hiMode ? (s32)internalScale : 1;
  s32 areaX1 = (s32)render.drawingAreaOriginX1;
  s32 areaY1 = (s32)render.drawingAreaOriginY1;
  s32 areaX2 = (s32)render.drawingAreaOriginX2 + 1;
  s32 areaY2 = (s32)render.drawingAreaOriginY2 + 1;
  s32 x0 = ps1I11((s32)render.v0.x + offsetX);
  s32 y0 = ps1I11((s32)render.v0.y + offsetY);
  s32 sizeW = (s32)render.size.w;
  s32 sizeH = (s32)render.size.h;
  if(render.size.w == 0 || render.size.h == 0) return;
  s32 x1 = x0 + sizeW, y1 = y0 + sizeH;
  if(x1 <= areaX1 || y1 <= areaY1) return;
  if(x0 > areaX2 - 1 || y0 > areaY2 - 1) return;
  s32 xStart = std::max(x0, areaX1);
  s32 yStart = std::max(y0, areaY1);
  s32 xEnd = std::min(x1, areaX2);
  s32 yEnd = std::min(y1, areaY2);
  if(xStart >= xEnd || yStart >= yEnd) return;

  s32 u = render.v0.u, v = render.v0.v, uinc = 1, vinc = 1;
  if(textured) {
    if(render.textureFlipX) { u = render.v0.u | 1; uinc = -1; }
    if(render.textureFlipY) vinc = -1;
    u += (xStart - x0) * uinc;
    v += (yStart - y0) * vinc;
  }
  u32 errorMask = textured ? ((!render.textureFlipX && (render.v0.u & 1)) ? (depth < 2 ? 0x07u : 0x03u) : 0u) : 0u;
  draw.filterError = textured && errorMask != 0u;
  u32 flags = HwFlagRect;
  if(textured) flags |= HwFlagTexture;
  if(raw) flags |= HwFlagRaw;
  if(alpha) flags |= HwFlagAlpha;
  if(forceMask) flags |= HwFlagForce;
  if(textured && errorMask) flags |= HwFlagError;
  if(render.interlacedRendering) flags |= HwFlagInterlace;
  flags |= (semi & 3u) << 7;
  flags |= (depth & 3u) << 9;

  HwVertex attrs{};
  attrs.state[0] = (s32)flags;
  attrs.state[1] = (s32)render.v0.r | ((s32)render.v0.g << 8) | ((s32)render.v0.b << 16);
  attrs.state[2] = xStart;
  attrs.state[3] = yStart;
  attrs.colorBase[3] = 0;
  attrs.colorDelta2[2] = 0;
  if(textured) {
    attrs.uvBase[0] = (s32)(s64((u32)u & 0xffu) << 12);
    attrs.uvBase[1] = (s32)(s64((u32)v & 0xffu) << 12);
    attrs.uvBase[2] = uinc << 12;
    attrs.uvBase[3] = 0;
    attrs.uvDelta[0] = 0;
    attrs.uvDelta[1] = vinc << 12;
  }
  attrs.tex0[0] = (s32)render.texturePageBaseX;
  attrs.tex0[1] = (s32)render.texturePageBaseY;
  attrs.tex0[2] = (s32)render.texturePaletteX;
  attrs.tex0[3] = (s32)render.texturePaletteY;
  attrs.tex1[0] = render.texelMaskX;
  attrs.tex1[1] = render.texelMaskY;
  attrs.tex1[2] = render.texelOffsetX;
  attrs.tex1[3] = render.texelOffsetY;
  attrs.tex2[0] = (s32)errorMask;
  attrs.tex2[1] = render.interlacedRendering ? (s32)render.activeLineLSB : 0;
  if(textured) {
    //Unwrapped rectangle parameter-space bounds (the shader checks bounds before & 0xff/window).
    s32 baseU = (s32)((u32)u & 0xffu);
    s32 baseV = (s32)((u32)v & 0xffu);
    s32 spanW = xEnd - xStart;
    s32 spanH = yEnd - yStart;
    s32 endU = baseU + (spanW - 1) * uinc;
    s32 endV = baseV + (spanH - 1) * vinc;
    attrs.tex2[2] = packHsRows(std::min(baseU, endU), std::max(baseU, endU));
    attrs.tex2[3] = packHsRows(std::min(baseV, endV), std::max(baseV, endV));
  }
  const HwDraw unusedDraw{};
  appendQuad(unusedDraw, active.vertices, attrs, (f32)(xStart * scale), (f32)(yStart * scale),
             (f32)(xEnd * scale), (f32)(yEnd * scale), 0, 0);
}

auto GPUVulkan::appendPrimitiveDraws(const GPU::Render& render, u32 command) -> bool {
  u32 first = (u32)active.vertices.size();
  HwDraw draw{};
  HwDraw draw2{};
  bool splitQuad = false;
  u32 count0 = 0, count1 = 0;
  s32 offsetX = ps1I11((s32)render.drawingAreaOffsetX);
  s32 offsetY = ps1I11((s32)render.drawingAreaOffsetY);
  s32 areaX1 = (s32)render.drawingAreaOriginX1;
  s32 areaY1 = (s32)render.drawingAreaOriginY1;
  s32 areaX2 = (s32)render.drawingAreaOriginX2;
  s32 areaY2 = (s32)render.drawingAreaOriginY2;
  if(areaX1 > areaX2 || areaY1 > areaY2) return true;
  draw.scissor[0] = std::clamp(areaX1, 0, 1024);
  draw.scissor[1] = std::clamp(areaY1, 0, 512);
  draw.scissor[2] = std::clamp(areaX2 + 1, 0, 1024);
  draw.scissor[3] = std::clamp(areaY2 + 1, 0, 512);
  if(draw.scissor[0] >= draw.scissor[2] || draw.scissor[1] >= draw.scissor[3]) return true;
  bool hiWanted = internalScale > 1 && colorImage != VK_NULL_HANDLE;
  bool checkMask = render.checkMaskBit;
  bool forceMask = render.forceMaskBit;
  u32 semi = render.semiTransparency;

  if(command >= 0x20 && command <= 0x3f) {
    bool textured = (command & 4u) != 0;
    bool quad = (command & 8u) != 0;
    bool shade = (command & 0x10u) != 0;
    bool raw = (command & 1u) != 0;
    bool alpha = (command & 2u) != 0;
    draw.textured = textured; draw.alpha = alpha; draw.forceMask = forceMask; draw.checkMask = checkMask;
    draw.semi = (u8)semi; draw.texDepth = (u8)render.textureDepth;
    draw.drawOffsetX = offsetX; draw.drawOffsetY = offsetY;
    draw.texFlags = (textured ? 1u : 0u) | (quad ? 2u : 0u);
    if(textured) draw.texPages = computeTexPages(render, textured, render.textureDepth, false, false);
    if(!quad) {
      u32 c0 = (u32)active.vertices.size();
      appendTriangle(draw, render, render.v0, render.v1, render.v2, false, textured, shade, raw, alpha,
                     forceMask, checkMask, semi, render.textureDepth, false, hiWanted);
      count0 = (u32)active.vertices.size() - c0;
    } else {
      u32 c0 = (u32)active.vertices.size();
      appendTriangle(draw, render, render.v0, render.v1, render.v2, false, textured, shade, raw, alpha,
                     forceMask, checkMask, semi, render.textureDepth, false, hiWanted);
      count0 = (u32)active.vertices.size() - c0;
      u32 c1 = (u32)active.vertices.size();
      appendTriangle(draw, render, render.v1, render.v2, render.v3, false, textured, shade, raw, alpha,
                     forceMask, checkMask, semi, render.textureDepth, false, hiWanted);
      count1 = (u32)active.vertices.size() - c1;
    }
    //Bounding box of screen vertices clipped to the draw area / canvas.
    s32 minX = 0x40000000, maxX = -0x40000000, minY = 0x40000000, maxY = -0x40000000;
    s32 nVerts = quad ? 4 : 3;
    const GPU::Vertex* verts[4] = {&render.v0, &render.v1, &render.v2, &render.v3};
    for(s32 i = 0; i < nVerts; i++) {
      s32 sx = ps1I11(verts[i]->x + offsetX);
      s32 sy = verts[i]->y + offsetY;
      minX = std::min(minX, sx); maxX = std::max(maxX, sx);
      minY = std::min(minY, sy); maxY = std::max(maxY, sy);
    }
    s32 bx0 = std::max(draw.scissor[0], minX);
    s32 bx1 = std::min(draw.scissor[2], maxX + 1);
    s32 by0 = std::max(draw.scissor[1], minY);
    s32 by1 = std::min(draw.scissor[3], maxY + 1);
    if(bx0 >= bx1 || by0 >= by1) return true;
    draw.bbox[0] = bx0; draw.bbox[1] = by0; draw.bbox[2] = bx1; draw.bbox[3] = by1;
  } else if(command >= 0x60 && command <= 0x7f) {
    bool textured = (command & 4u) != 0;
    bool raw = (command & 1u) != 0;
    bool alpha = (command & 2u) != 0;
    draw.textured = textured; draw.alpha = alpha; draw.forceMask = forceMask; draw.checkMask = checkMask;
    draw.rect = true;
    draw.semi = (u8)semi; draw.texDepth = (u8)render.textureDepth;
    draw.drawOffsetX = offsetX; draw.drawOffsetY = offsetY;
    draw.texFlags = textured ? 1u : 0u;
    if(textured) draw.texPages = computeTexPages(render, textured, render.textureDepth, true, false);
    appendRect(draw, render, false, textured, false, raw, alpha, forceMask, checkMask, semi, render.textureDepth,
               hiWanted);
    u32 c0 = (u32)active.vertices.size() - first;
    count0 = c0;
    s32 x0 = ps1I11(render.v0.x + offsetX), y0 = ps1I11(render.v0.y + offsetY);
    s32 x1 = x0 + (s32)render.size.w, y1 = y0 + (s32)render.size.h;
    s32 bx0 = std::max(draw.scissor[0], x0);
    s32 bx1 = std::min(draw.scissor[2], x1);
    s32 by0 = std::max(draw.scissor[1], y0);
    s32 by1 = std::min(draw.scissor[3], y1);
    if(bx0 >= bx1 || by0 >= by1) return true;
    draw.bbox[0] = bx0; draw.bbox[1] = by0; draw.bbox[2] = bx1; draw.bbox[3] = by1;
  } else if(command >= 0x40 && command <= 0x5f) {
    bool shade = (command & 0x10u) != 0;
    bool alpha = (command & 2u) != 0;
    draw.textured = false; draw.alpha = alpha; draw.forceMask = forceMask; draw.checkMask = checkMask;
    draw.semi = (u8)semi; draw.texDepth = 0;
    draw.drawOffsetX = offsetX; draw.drawOffsetY = offsetY;
    GPU::Vertex lv0 = render.v0, lv1 = render.v1;
    if(lv0.x > lv1.x || (lv0.x == lv1.x && lv0.y != lv1.y)) std::swap(lv0, lv1);
    s32 dx0 = lv1.x - lv0.x, dy0 = lv1.y - lv0.y;
    if(abs(dx0) >= 1024 || abs(dy0) >= 512) return true;
    s32 steps = abs(dx0) > abs(dy0) ? abs(dx0) : abs(dy0);
    struct LinePoint { s32 x, y, r, g, b; };
    std::vector<LinePoint> points;
    points.reserve((size_t)steps + 1);
    if(steps == 0) {
      LinePoint p;
      p.x = ps1I11(lv0.x + offsetX);
      p.y = ps1I11(lv0.y + offsetY);
      p.r = lv0.r; p.g = lv0.g; p.b = lv0.b;
      if(p.x >= areaX1 && p.x <= areaX2 && p.y >= areaY1 && p.y <= areaY2) points.push_back(p);
    } else {
      static constexpr s32 VertexBits = 32;
      static constexpr s64 VertexHalf = 1ll << (VertexBits - 1);
      static constexpr s64 VertexBias = 1024;
      static constexpr s64 VertexFixedMask = (1ll << (11 + VertexBits)) - 1;
      static constexpr s64 VertexFixedSign = 1ll << (10 + VertexBits);
      auto divide = [](s64 delta, s32 n) -> s64 {
        return delta / n + (delta % n ? (delta > 0 ? 1 : -1) : 0);
      };
      s64 dx = divide(s64(dx0) << VertexBits, steps);
      s64 dy = divide(s64(dy0) << VertexBits, steps);
      s64 x = (s64(lv0.x) << VertexBits) + VertexHalf - VertexBias;
      s64 y = (s64(lv0.y) << VertexBits) + VertexHalf - (dy < 0 ? VertexBias : 0);
      x += s64(offsetX) << VertexBits;
      y += s64(offsetY) << VertexBits;
      auto clipFixed = [](s64 value) -> s64 {
        value &= VertexFixedMask;
        if(value & VertexFixedSign) value |= ~VertexFixedMask;
        return value;
      };
      x = clipFixed(x);
      y = clipFixed(y);
      const int shift = 12;
      s32 r = (lv0.r << shift) | (1 << (shift - 1));
      s32 g = (lv0.g << shift) | (1 << (shift - 1));
      s32 b = (lv0.b << shift) | (1 << (shift - 1));
      s32 dr = 0, dg = 0, db = 0;
      if(shade) {
        dr = ((lv1.r - lv0.r) << shift) / steps;
        dg = ((lv1.g - lv0.g) << shift) / steps;
        db = ((lv1.b - lv0.b) << shift) / steps;
      }
      for(u32 stepIndex = 0; stepIndex <= (u32)steps; stepIndex++) {
        LinePoint p;
        p.x = s32(x >> VertexBits);
        p.y = s32(y >> VertexBits);
        p.r = r >> shift; p.g = g >> shift; p.b = b >> shift;
        if(p.x >= areaX1 && p.x <= areaX2 && p.y >= areaY1 && p.y <= areaY2) points.push_back(p);
        x += dx; y += dy;
        if(shade) { r += dr; g += dg; b += db; }
      }
    }
    if(points.empty()) return true;
    auto makeLineAttrs = [&](const LinePoint& p) -> HwVertex {
      u32 flags = HwFlagRect;
      if(alpha) flags |= HwFlagAlpha;
      if(forceMask) flags |= HwFlagForce;
      if(render.dithering) flags |= HwFlagDither;
      if(render.interlacedRendering) flags |= HwFlagInterlace;
      flags |= (semi & 3u) << 7;
      HwVertex v{};
      v.state[0] = (s32)flags;
      v.state[1] = (s32)p.r | ((s32)p.g << 8) | ((s32)p.b << 16);
      v.tex1[0] = 0xffffffff; v.tex1[1] = 0xffffffff;
      v.tex2[1] = render.interlacedRendering ? (s32)render.activeLineLSB : 0;
      return v;
    };
    s32 scale = hiWanted ? (s32)internalScale : 1;
    s32 minX = 0x40000000, maxX = -0x40000000, minY = 0x40000000, maxY = -0x40000000;
    for(const auto& p : points) {
      HwVertex attrs = makeLineAttrs(p);
      appendQuad(draw, active.vertices, attrs, (f32)(p.x * scale), (f32)(p.y * scale),
                 (f32)((p.x + 1) * scale), (f32)((p.y + 1) * scale), 0, 0);
      minX = std::min(minX, p.x); maxX = std::max(maxX, p.x + 1);
      minY = std::min(minY, p.y); maxY = std::max(maxY, p.y + 1);
    }
    draw.bbox[0] = std::clamp(minX, draw.scissor[0], draw.scissor[2]);
    draw.bbox[1] = std::clamp(minY, draw.scissor[1], draw.scissor[3]);
    draw.bbox[2] = std::clamp(maxX, draw.scissor[0], draw.scissor[2]);
    draw.bbox[3] = std::clamp(maxY, draw.scissor[1], draw.scissor[3]);
    if(draw.bbox[0] >= draw.bbox[2] || draw.bbox[1] >= draw.bbox[3]) return true;
    count0 = (u32)active.vertices.size() - first;
  } else {
    return false;
  }

  if(command >= 0x20 && command <= 0x3f && (command & 8u)) {
    draw2 = draw;
    draw.first = first;
    draw.count = count0;
    draw2.first = first + count0;
    draw2.count = count1;
    splitQuad = true;
  } else {
    draw.first = first;
    draw.count = (u32)active.vertices.size() - first;
  }
  if(draw.count == 0 && !splitQuad) return true;
  if(draw.count == 0 && splitQuad) { /* still push draw2 below */ }
  if(draw.count || splitQuad) active.draws.push_back(draw);
  if(splitQuad && draw2.count) active.draws.push_back(draw2);
  return true;
}

auto GPUVulkan::ensureSlotLocked() -> bool {
  if(active.open) return true;
  if(lost.load() || failed) return false;
  static thread_local u32 cursor = 0;
  for(u32 attempt = 0; attempt < Slots; attempt++) {
    u32 index = cursor;
    cursor = (cursor + 1) % Slots;
    auto& slot = slots[index];
    if(slot.busy && !waitSlotLocked(slot)) continue;
    active = {};
    active.open = true;
    active.slot = &slot;
    activeSlot = index;
    return true;
  }
  return false;
}

auto GPUVulkan::maybeFlushForCapacityLocked(u64 incomingVertices) -> bool {
  if(!active.open) return true;
  u64 limit = VertexBytes / sizeof(HwVertex);
  u64 current = (u64)active.vertices.size();
  if(current + incomingVertices >= (limit * 3) / 4 || active.draws.size() >= 4096) {
    return flushLocked();
  }
  return true;
}

auto GPUVulkan::tryExecute(GPU::Render& render) -> bool {
  std::lock_guard lock(backendMutex);
  auto tryStart = statsTimeStart();
  struct TryTimer {
    GPUVulkan* self;
    std::chrono::steady_clock::time_point start;
    ~TryTimer() { self->statsAddTime(self->stats.tryExecNs, start); }
  } tryTimer{this, tryStart};
  const u32 command = render.command;
  if(lost.load() || failed) {
    if(!cpuCachesAuthoritative) prepareForSoftware();
    return false;
  }
  if(suspended.load()) {
    if(!cpuCachesAuthoritative || active.open) prepareForSoftware();
    return false;
  }
  if(resumeFullSync.exchange(false)) {
    forceFullUpload = true;
    allCpuDirty = true;
    cpuCachesAuthoritative = true;
  }
  if(gpu.fill.active) {
    if(!cpuCachesAuthoritative || active.open) prepareForSoftware();
    return false;
  }
  if(command == 0x102 || command == 0x103) {
    //Software texture/CLUT cache invalidation is irrelevant to the hardware renderer; keep the CPU cache
    //arrays invalid for software-state compatibility without any per-pixel simulation work.
    if(command == 0x102) gpu.invalidateTextureCache();
    else {
      gpu.invalidateCache();
      invalidateWorkerTimingClut();
    }
    cpuCachesAuthoritative = false;
    return true;
  }
  if(command < 0x20 || command > 0x7f) {
    if(!cpuCachesAuthoritative || active.open) prepareForSoftware();
    return false;
  }
  //Discard degenerate draw areas and allocate a batch slot before appending vertices.
  s32 areaX1 = (s32)render.drawingAreaOriginX1, areaX2 = (s32)render.drawingAreaOriginX2;
  s32 areaY1 = (s32)render.drawingAreaOriginY1, areaY2 = (s32)render.drawingAreaOriginY2;
  if(areaX1 > areaX2 || areaY1 > areaY2) {
    //Software still calls Render::loadCLUTCache() for these clipped textured draws.
    if(!render.timingPrecomputed) accountTexturedTiming(render, command);
    return true;
  }
  if(!ensureSlotLocked()) return false;
  if(!maybeFlushForCapacityLocked(16)) return false;
  if(!ensureSlotLocked()) return false;
  u32 drawsBefore = (u32)active.draws.size();
  if(!appendPrimitiveDraws(render, command)) return false;
  if(testFailNextRecord.exchange(false, std::memory_order_acq_rel)) {
    testRecordFailures.fetch_add(1, std::memory_order_relaxed);
    if(active.draws.size() > drawsBefore) active.draws.resize(drawsBefore);
    prepareForSoftware();
    return false;
  }
  if(active.draws.size() > drawsBefore) {
    cpuCachesAuthoritative = false;
    if(internalScale > 1) {
      //Mark hi-res ownership tile bitmap for compatibility queries.
      for(u32 i = drawsBefore; i < active.draws.size(); i++) {
        const auto& draw = active.draws[i];
        if(draw.bbox[0] >= draw.bbox[2] || draw.bbox[1] >= draw.bbox[3]) continue;
        u32 tx0 = (u32)draw.bbox[0] / 64, tx1 = (u32)(draw.bbox[2] - 1) / 64;
        u32 ty0 = (u32)draw.bbox[1] / 32, ty1 = (u32)(draw.bbox[3] - 1) / 32;
        for(u32 ty = ty0; ty <= ty1 && ty < 16; ty++)
          for(u32 tx = tx0; tx <= tx1 && tx < 16; tx++) {
            u32 tile = ty * 16 + tx;
            hiResOwned[tile >> 6] |= 1ull << (tile & 63);
          }
      }
    }
  }
  //Even when the primitive was clipped/degenerate and no draw was appended, Software's
  //loadCLUTCache() ran and charged/updated the CLUT state; mirror that timing here for direct
  //renderer.queue() callers that did not precompute timing on the GPU thread.
  if(!render.timingPrecomputed) accountTexturedTiming(render, command);
  return true;
}

auto GPUVulkan::invalidateWorkerTimingClut() -> void {
  workerTimingClutTag4 = ~0u;
  workerTimingClutTag8 = ~0u;
}

auto GPUVulkan::accountTexturedTiming(const GPU::Render& render, u32 command) -> void {
  u32 cycles = 0, blend = 0;
  GPU::computeVulkanTexturedTiming(render, command, workerTimingClutTag4, workerTimingClutTag8,
                                   cycles, blend);
  gpu.renderer.textureCycles += cycles;
  gpu.renderer.textureBlendPixels += blend;
}

//-------------------------------------------------------------------------------------------------------------------
//Dirty pages, host uploads, resolve/stencil passes and batch execution.

auto GPUVulkan::dirtyRowsForRect(s32, s32 y, u32, u32 height) const -> std::array<u64, 8> {
  std::array<u64, 8> rows{};
  if(!height) return rows;
  if(height >= 512) { rows.fill(~0ull); return rows; }
  u32 start = (u32)y & 511u;
  for(u32 i = 0; i < height; i++) {
    u32 row = (start + i) & 511u;
    rows[row >> 6] |= 1ull << (row & 63);
  }
  return rows;
}

auto GPUVulkan::dirtyRowsForRectWrapped(s32 x, s32 y, u32 width, u32 height) const -> std::array<u64, 8> {
  return dirtyRowsForRect(x, y, width, height);
}

auto GPUVulkan::pageMaskForRect(s32 x, s32 y, u32 width, u32 height) const -> HwTileMask {
  HwTileMask mask{};
  if(!width || !height) return mask;
  auto markColRange = [&](u32 c0, u32 c1) {
    if(c0 > 63) c0 = 63;
    if(c1 > 64) c1 = 64;
    if(c0 >= c1) return;
    auto markRows = [&](u32 r0, u32 r1) {
      if(r0 > 63) r0 = 63;
      if(r1 > 64) r1 = 64;
      for(u32 r = r0; r < r1 && r < 64; r++) {
        for(u32 c = c0; c < c1 && c < 64; c++) {
          u32 page = r * 64 + c;
          mask[page >> 6] |= 1ull << (page & 63);
        }
      }
    };
    if(height >= 512) { markRows(0, 64); return; }
    u32 ys = (u32)y & 511u;
    if(ys + height <= 512) markRows(ys >> 3, ((ys + height - 1) >> 3) + 1);
    else {
      markRows(ys >> 3, 64);
      u32 rest = ys + height - 512;
      markRows(0, ((rest - 1) >> 3) + 1);
    }
  };
  if(width >= 1024) { markColRange(0, 64); return mask; }
  u32 xs = (u32)x & 1023u;
  if(xs + width <= 1024) markColRange(xs >> 4, ((xs + width - 1) >> 4) + 1);
  else {
    markColRange(xs >> 4, 64);
    u32 rest = xs + width - 1024;
    markColRange(0, ((rest - 1) >> 4) + 1);
  }
  return mask;
}

auto GPUVulkan::pageMaskForRows(const std::array<u64, 8>& rows) const -> HwTileMask {
  HwTileMask mask{};
  u64 tileRows = 0;
  for(u32 row = 0; row < 512; row++) {
    if(rows[row >> 6] & (1ull << (row & 63))) tileRows |= 1ull << (row >> 3);
  }
  if(!tileRows) return mask;
  for(u32 r = 0; r < 64; r++) {
    if(!(tileRows & (1ull << r))) continue;
    for(u32 c = 0; c < 64; c++) {
      u32 page = r * 64 + c;
      mask[page >> 6] |= 1ull << (page & 63);
    }
  }
  return mask;
}

auto GPUVulkan::pageRectFromMask(const HwTileMask& mask, s32& x0, s32& y0, s32& x1, s32& y1) const -> bool {
  s32 minC = 64, maxC = -1, minR = 64, maxR = -1;
  for(u32 page = 0; page < 4096; page++) {
    if(!(mask[page >> 6] & (1ull << (page & 63)))) continue;
    u32 r = page >> 6, c = page & 63;
    minC = std::min<s32>(minC, (s32)c); maxC = std::max<s32>(maxC, (s32)c);
    minR = std::min<s32>(minR, (s32)r); maxR = std::max<s32>(maxR, (s32)r);
  }
  if(maxC < 0) return false;
  x0 = minC * 16; y0 = minR * 8;
  x1 = std::min(1024, (maxC + 1) * 16);
  y1 = std::min(512, (maxR + 1) * 8);
  return true;
}

auto GPUVulkan::dirtyPagesAny() const -> bool {
  for(u64 bits : gpuDirtyPages) if(bits) return true;
  return false;
}

auto GPUVulkan::dirtyRowsAny() const -> bool {
  for(u64 bits : gpuDirtyRows) if(bits) return true;
  return false;
}

auto GPUVulkan::hostDirtyRowsAny() const -> bool {
  for(u64 bits : cpuDirtyRows) if(bits) return true;
  return false;
}

auto GPUVulkan::invalidateAllStencilDirty() -> void {
  stencilDirtyPages.fill(~0ull);
}

auto GPUVulkan::markStencilDirtyRect(s32 x, s32 y, u32 width, u32 height) -> void {
  if(!width || !height) return;
  auto pages = pageMaskForRect(x, y, width, height);
  for(u32 i = 0; i < 64; i++) stencilDirtyPages[i] |= pages[i];
}

auto GPUVulkan::markWriteRect(s32 x, s32 y, u32 width, u32 height, bool markRows) -> void {
  if(!width || !height) return;
  auto pages = pageMaskForRect(x, y, width, height);
  auto rows = markRows ? dirtyRowsForRect(x, y, width, height) : std::array<u64, 8>{};
  bool any = false;
  for(u32 i = 0; i < 64; i++) {
    gpuDirtyPages[i] |= pages[i];
    if(markRows && i < 8) gpuDirtyRows[i] |= rows[i];
    any |= gpuDirtyPages[i] != 0 || (i < 8 && gpuDirtyRows[i] != 0);
  }
  if(any) gpuVramDirty.store(true, std::memory_order_release);
}

auto GPUVulkan::recordResolvePagesLocked(VkCommandBuffer command, const HwTileMask& pages) -> bool {
  s32 rx0, ry0, rx1, ry1;
  if(!pageRectFromMask(pages, rx0, ry0, rx1, ry1)) return true;
  //The page bounding rect may include clean pages between dirty ones; re-resolving them is safe
  //because the colour target's 5-bit decode/encode round-trips exactly.
  auto passInfo = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
  passInfo.renderPass = resolvePass;
  passInfo.framebuffer = fbResolve;
  passInfo.renderArea = {{rx0, ry0}, {(u32)(rx1 - rx0), (u32)(ry1 - ry0)}};
  vk.vkCmdBeginRenderPass(command, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
  stats.passes++;
  VkViewport viewport{0.0f, 0.0f, 1024.0f, 512.0f, 0.0f, 1.0f};
  VkRect2D scissor{{rx0, ry0}, {(u32)(rx1 - rx0), (u32)(ry1 - ry0)}};
  vk.vkCmdSetViewport(command, 0, 1, &viewport);
  vk.vkCmdSetScissor(command, 0, 1, &scissor);
  vk.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, resolvePipeline);
  vk.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, resolveLayout, 0, 1, &resolveSet, 0, nullptr);
  u32 scale = internalScale > 1 ? internalScale : 1u;
  vk.vkCmdPushConstants(command, resolveLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(scale), &scale);
  vk.vkCmdDraw(command, 3, 1, 0, 0);
  vk.vkCmdEndRenderPass(command);
  for(u32 i = 0; i < 64; i++) gpuDirtyPages[i] &= ~pages[i];
  return true;
}

auto GPUVulkan::recordResolveAllLocked(VkCommandBuffer command) -> bool {
  if(!dirtyPagesAny()) return true;
  auto pages = gpuDirtyPages;
  return recordResolvePagesLocked(command, pages);
}

auto GPUVulkan::recordStencilSyncLocked(VkCommandBuffer command, const HwTileMask& pages) -> bool {
  if(!fbStencil || !stencilSet) return false;
  s32 rx0, ry0, rx1, ry1;
  if(!pageRectFromMask(pages, rx0, ry0, rx1, ry1)) return true;
  const u32 scale = internalScale > 1 ? internalScale : 1u;
  const s32 x0 = rx0 * (s32)scale, y0 = ry0 * (s32)scale;
  const u32 width = (u32)(rx1 - rx0) * scale, height = (u32)(ry1 - ry0) * scale;
  if(!width || !height) return true;
  emitBarrier(command,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
              VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
              VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
  auto passInfo = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
  passInfo.renderPass = stencilPass;
  passInfo.framebuffer = fbStencil;
  passInfo.renderArea = {{x0, y0}, {width, height}};
  VkClearValue stencilClear{};
  passInfo.clearValueCount = 1;
  passInfo.pClearValues = &stencilClear;
  vk.vkCmdBeginRenderPass(command, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
  stats.passes++;
  VkViewport viewport{0.0f, 0.0f, (f32)colorWidth, (f32)colorHeight, 0.0f, 1.0f};
  VkRect2D scissor{{x0, y0}, {width, height}};
  vk.vkCmdSetViewport(command, 0, 1, &viewport);
  vk.vkCmdSetScissor(command, 0, 1, &scissor);
  vk.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, stencilPipeline);
  vk.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, stencilLayout, 0, 1, &stencilSet, 0, nullptr);
  vk.vkCmdDraw(command, 3, 1, 0, 0);
  vk.vkCmdEndRenderPass(command);
  emitBarrier(command, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
              VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
              VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
  for(u32 i = 0; i < 64; i++) stencilDirtyPages[i] &= ~pages[i];
  return true;
}

auto GPUVulkan::recordHostUploadLocked(VkCommandBuffer command, Buffer& staging, bool& unpackedAny) -> bool {
  unpackedAny = false;
  bool haveDirty = allCpuDirty || hostDirtyRowsAny();
  if(!haveDirty) return true;
  presentPending = true;
  if(!staging.mapped || staging.size < RawBytes) return false;

  struct Run { u32 start, end; };
  std::vector<Run> runs;
  if(allCpuDirty) {
    runs.push_back({0, 512});
  } else {
    for(u32 row = 0; row < 512; row++) {
      if(!(cpuDirtyRows[row >> 6] & (1ull << (row & 63)))) continue;
      u32 end = row + 1;
      while(end < 512 && (cpuDirtyRows[end >> 6] & (1ull << (end & 63)))) end++;
      runs.push_back({row, end});
      row = end - 1;
    }
  }
  if(runs.empty()) return true;
  //Host uploads change colour alpha (the canonical mask bit), so their stencil pages must resync.
  if(allCpuDirty) invalidateAllStencilDirty();
  else {
    for(auto run : runs) markStencilDirtyRect(0, (s32)run.start, 1024, run.end - run.start);
  }

  //Stage all host rows into the host-visible staging buffer.
  VkDeviceSize stageOffset = 0;
  struct Staged { VkDeviceSize bufferOffset; u32 rowStart; u32 rowCount; };
  std::vector<Staged> staged;
  staged.reserve(runs.size());
  for(auto run : runs) {
    VkDeviceSize bytes = (VkDeviceSize)(run.end - run.start) * 2048ull;
    if(stageOffset + bytes > staging.size) return false;
    std::memcpy(staging.mapped + stageOffset, gpu.vram.data + (size_t)run.start * 2048u, (size_t)bytes);
    staged.push_back({stageOffset, run.start, run.end - run.start});
    stageOffset += bytes;
  }
  flushBuffer(staging, 0, stageOffset);
  emitBarrier(command,
              VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
              VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
  for(auto& s : staged) {
    VkBufferImageCopy copy{};
    copy.bufferOffset = s.bufferOffset;
    copy.bufferRowLength = 1024;
    copy.bufferImageHeight = 0;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {0, (s32)s.rowStart, 0};
    copy.imageExtent = {1024, s.rowCount, 1};
    vk.vkCmdCopyBufferToImage(command, staging.buffer, rawImage, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
  }
  stats.uploadBytes += stageOffset;
  const bool fullUpload = allCpuDirty;
  if(fullUpload) stats.fullUploads++;
  else stats.rowUploads += (u32)runs.size();
  const u32 scale = internalScale > 1 ? internalScale : 1u;
  if(fullUpload) {
    allCpuDirty = false;
    cpuDirtyRows.fill(0);
  } else {
    for(auto run : runs) {
      for(u32 row = run.start; row < run.end; row++) cpuDirtyRows[row >> 6] &= ~(1ull << (row & 63));
    }
  }
  if(computeUnpackSupported && unpackComputePipeline) {
    //rawImage was written by the transfer copy both this shader samples; the colour target may also
    //have pending colour-attachment writes from earlier slots that unpack.comp overwrites.
    emitBarrier(command,
                VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    vk.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, unpackComputePipeline);
    vk.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, unpackComputeLayout, 0, 1,
                               &unpackComputeSet, 0, nullptr);
    for(auto run : runs) {
      u32 rows = run.end - run.start;
      u32 y0 = run.start * scale, rowsHi = rows * scale;
      HwUnpackPush push{scale, y0, rowsHi, colorWidth};
      vk.vkCmdPushConstants(command, unpackComputeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
      vk.vkCmdDispatch(command, (colorWidth + 15u) / 16u, (rowsHi + 15u) / 16u, 1);
    }
    unpackedAny = true;
    if(fullUpload) {
      mirrorColorToFilterLocked(command);
    } else {
      std::vector<std::pair<u32, u32>> runRanges;
      runRanges.reserve(runs.size());
      for(auto run : runs) runRanges.emplace_back(run.start, run.end);
      mirrorColorRunsToFilterLocked(command, runRanges);
    }
    return true;
  }
  emitBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
  for(auto run : runs) {
    u32 y0 = run.start * scale;
    u32 rowsHi = (run.end - run.start) * scale;
    auto passInfo = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
    passInfo.renderPass = unpackPass;
    passInfo.framebuffer = fbUnpack;
    passInfo.renderArea = {{0, (s32)y0}, {colorWidth, rowsHi}};
    vk.vkCmdBeginRenderPass(command, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
    stats.passes++;
    VkViewport viewport{0.0f, 0.0f, (f32)colorWidth, (f32)colorHeight, 0.0f, 1.0f};
    VkRect2D scissor{{0, (s32)y0}, {colorWidth, rowsHi}};
    vk.vkCmdSetViewport(command, 0, 1, &viewport);
    vk.vkCmdSetScissor(command, 0, 1, &scissor);
    vk.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, unpackPipeline);
    vk.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, unpackLayout, 0, 1, &unpackSet, 0, nullptr);
    HwUnpackPush push{scale, 0u, 0u, colorWidth};
    vk.vkCmdPushConstants(command, unpackLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
    vk.vkCmdDraw(command, 3, 1, 0, 0);
    vk.vkCmdEndRenderPass(command);
  }
  unpackedAny = true;
  if(fullUpload) {
    mirrorColorToFilterLocked(command);
  } else {
    std::vector<std::pair<u32, u32>> runRanges;
    runRanges.reserve(runs.size());
    for(auto run : runs) runRanges.emplace_back(run.start, run.end);
    mirrorColorRunsToFilterLocked(command, runRanges);
  }
  return true;
}

auto GPUVulkan::appendCopyOpLocked(s32 sourceX, s32 sourceY, s32 targetX, s32 targetY, u32 width,
                                    u32 height) -> bool {
  if(!ensureSlotLocked()) return false;
  if(!maybeFlushForCapacityLocked(64)) return false;
  if(!ensureSlotLocked()) return false;
  HwDraw draw{};
  bool forceMask = gpu.io.forceMaskBit != 0;
  bool checkMask = gpu.io.checkMaskBit != 0;
  draw.copy = true; draw.forceMask = forceMask; draw.checkMask = checkMask;
  draw.copyDstX = ((u32)targetX) & 1023u; draw.copyDstY = ((u32)targetY) & 511u;
  draw.copyWidth = width; draw.copyHeight = height;
  draw.copySrcX = ((u32)sourceX) & 1023u; draw.copySrcY = ((u32)sourceY) & 511u;
  draw.scissor[0] = 0; draw.scissor[1] = 0; draw.scissor[2] = 1024; draw.scissor[3] = 512;
  draw.texPages = pageMaskForRect(sourceX, sourceY, width, height);
  u32 srcX = ((u32)sourceX) & 1023u, srcY = ((u32)sourceY) & 511u;
  u32 dstX = ((u32)targetX) & 1023u, dstY = ((u32)targetY) & 511u;
  u32 first = (u32)active.vertices.size();
  s32 scale = internalScale > 1 ? (s32)internalScale : 1;
  auto emitSubrect = [&](u32 destX, u32 destY, u32 w, u32 h, u32 srcStartX, u32 srcStartY) {
    u32 flags = HwFlagRect | HwFlagCopy | (forceMask ? HwFlagForce : 0u);
    HwVertex attrs{};
    attrs.state[0] = (s32)flags;
    attrs.state[2] = (s32)destX;
    attrs.state[3] = (s32)destY;
    attrs.uvBase[0] = (s32)srcStartX;
    attrs.uvBase[1] = (s32)srcStartY;
    appendQuad(draw, active.vertices, attrs, (f32)(destX * scale), (f32)(destY * scale),
               (f32)((destX + w) * scale), (f32)((destY + h) * scale), 0, 0);
  };
  //Split wrapped destination into at most 4 axis-aligned subrects.
  u32 xParts[2][3] = {}; u32 xCount = 0;
  u32 firstW = std::min(width, 1024u - dstX);
  if(firstW) { xParts[xCount][0] = dstX; xParts[xCount][1] = firstW; xParts[xCount][2] = 0; xCount++; }
  if(width > firstW) {
    xParts[xCount][0] = 0; xParts[xCount][1] = width - firstW; xParts[xCount][2] = firstW; xCount++;
  }
  u32 yParts[2][3] = {}; u32 yCount = 0;
  u32 firstH = std::min(height, 512u - dstY);
  if(firstH) { yParts[yCount][0] = dstY; yParts[yCount][1] = firstH; yParts[yCount][2] = 0; yCount++; }
  if(height > firstH) {
    yParts[yCount][0] = 0; yParts[yCount][1] = height - firstH; yParts[yCount][2] = firstH; yCount++;
  }
  s32 minX = 1024, maxX = -1, minY = 512, maxY = -1;
  for(u32 yi = 0; yi < yCount; yi++) {
    for(u32 xi = 0; xi < xCount; xi++) {
      u32 w = xParts[xi][1], h = yParts[yi][1];
      if(!w || !h) continue;
      u32 offX = xParts[xi][2], offY = yParts[yi][2];
      u32 srcStartX = (srcX + offX) & 1023u;
      u32 srcStartY = (srcY + offY) & 511u;
      emitSubrect(xParts[xi][0], yParts[yi][0], w, h, srcStartX, srcStartY);
      minX = std::min<s32>(minX, (s32)xParts[xi][0]);
      maxX = std::max<s32>(maxX, (s32)(xParts[xi][0] + w));
      minY = std::min<s32>(minY, (s32)yParts[yi][0]);
      maxY = std::max<s32>(maxY, (s32)(yParts[yi][0] + h));
    }
  }
  if(xCount == 0 || yCount == 0) return true;
  draw.first = first;
  draw.count = (u32)active.vertices.size() - first;
  draw.bbox[0] = minX; draw.bbox[1] = minY; draw.bbox[2] = maxX; draw.bbox[3] = maxY;
  active.draws.push_back(draw);
  gpuVramDirty.store(true, std::memory_order_release);
  cpuCachesAuthoritative = false;
  return true;
}

auto GPUVulkan::appendFillOpLocked(s32 x, s32 y, u32 width, u32 height, u32 color, bool restricted,
                                   bool parity) -> bool {
  if(!width || !height) return true;
  if(!ensureSlotLocked()) return false;
  if(!maybeFlushForCapacityLocked(64)) return false;
  if(!ensureSlotLocked()) return false;
  HwDraw draw{};
  draw.fill = true;
  draw.copyDstX = ((u32)x) & 1023u; draw.copyDstY = ((u32)y) & 511u;
  draw.copyWidth = width; draw.copyHeight = height;
  draw.scissor[0] = 0; draw.scissor[1] = 0; draw.scissor[2] = 1024; draw.scissor[3] = 512;
  u32 r5 = color & 31u, g5 = (color >> 5) & 31u, b5 = (color >> 10) & 31u;
  u32 r8 = (r5 << 3) | (r5 >> 2), g8 = (g5 << 3) | (g5 >> 2), b8 = (b5 << 3) | (b5 >> 2);
  u32 flags = HwFlagRect | HwFlagFill | (restricted ? HwFlagInterlace : 0u);
  u32 first = (u32)active.vertices.size();
  s32 scale = internalScale > 1 ? (s32)internalScale : 1;
  u32 x0 = ((u32)x) & 1023u, y0 = ((u32)y) & 511u;
  u32 firstW = std::min(width, 1024u - x0);
  u32 firstH = std::min(height, 512u - y0);
  auto emitSub = [&](u32 destX, u32 destY, u32 w, u32 h) {
    HwVertex attrs{};
    attrs.state[0] = (s32)flags;
    attrs.state[1] = (s32)r8 | ((s32)g8 << 8) | ((s32)b8 << 16);
    attrs.tex2[1] = restricted ? (s32)(parity ? 1 : 0) : 0;
    appendQuad(draw, active.vertices, attrs, (f32)(destX * scale), (f32)(destY * scale),
               (f32)((destX + w) * scale), (f32)((destY + h) * scale), 0, 0);
  };
  if(firstW && firstH) emitSub(x0, y0, firstW, firstH);
  if(width > firstW && firstH) emitSub(0, y0, width - firstW, firstH);
  if(firstW && height > firstH) emitSub(x0, 0, firstW, height - firstH);
  if(width > firstW && height > firstH) emitSub(0, 0, width - firstW, height - firstH);
  draw.first = first;
  draw.count = (u32)active.vertices.size() - first;
  draw.bbox[0] = 0; draw.bbox[1] = 0; draw.bbox[2] = 1024; draw.bbox[3] = 512;
  draw.rawColor = color;
  active.draws.push_back(draw);
  gpuVramDirty.store(true, std::memory_order_release);
  //Stencil dirty pages are marked when this fill draw is recorded (recordBatchLocked), in exact
  //command order with later draws; no early consumer reads stencilDirtyPages before then.
  cpuCachesAuthoritative = false;
  return true;
}

auto GPUVulkan::activeVerticesEstimateLocked() const -> u64 {
  return (u64)active.vertices.size();
}

auto GPUVulkan::waitSlotLocked(Slot& slot) -> bool {
  if(!slot.busy) return true;
  if(slot.fence) {
    auto waitStart = statsTimeStart();
    VkResult result = vk.vkWaitForFences(device, 1, &slot.fence, VK_TRUE, 5000000000ull);
    statsAddTime(stats.fenceWaitNs, waitStart);
    if(result == VK_TIMEOUT || result == VK_ERROR_DEVICE_LOST) {
      slot.busy = false;
      failDevice(true, "the Vulkan device stopped answering");
      return false;
    }
  }
  slot.busy = false;
  maybeReportStatsLocked();
  return !lost.load();
}

auto GPUVulkan::waitAllSubmittedLocked() -> bool {
  for(u32 index = 0; index < Slots; index++) {
    if(slots[index].busy && !waitSlotLocked(slots[index])) return false;
  }
  return !lost.load();
}

auto GPUVulkan::flushPendingActiveLocked() -> bool {
  if(!active.open) return true;
  return flushLocked();
}

auto GPUVulkan::recordBatchLocked(VkCommandBuffer command, Buffer& vertexBuffer, Buffer& stagingBuffer) -> bool {
  presentPending = true;
  VkDeviceSize verticesBytes = (VkDeviceSize)active.vertices.size() * sizeof(HwVertex);
  if(verticesBytes > vertexBuffer.size) {
    setPendingNotice("the Vulkan renderer's vertex buffer is full");
    return false;
  }
  if(verticesBytes) {
    if(!vertexBuffer.mapped) return false;
    std::memcpy(vertexBuffer.mapped, active.vertices.data(), (size_t)verticesBytes);
    flushBuffer(vertexBuffer, 0, verticesBytes);
  }

  bool unpackedAny = false;
  if(!recordHostUploadLocked(command, stagingBuffer, unpackedAny)) return false;

  bool drawPassOpen = false;
  bool drawSetBound = false;
  VkPipeline lastPipeline = VK_NULL_HANDLE;
  u32 lastPushKey = ~0u;
  VkRect2D lastScissor{};
  bool lastScissorValid = false;
  const s32 scale = (s32)(internalScale > 1 ? internalScale : 1u);
  const VkRect2D fullTargetArea{{0, 0}, {colorWidth, colorHeight}};
  //Conservative draw renderArea from the pending batch's clipped 1x write bounds. Any invalid,
  //empty, full-screen, wrapped or out-of-bounds operation falls back to the full target.
  //draw.frag discards fragments outside exact PS1 coverage, so the clipped vertex/write bbox union
  //is a safe superset of every written pixel.
  VkRect2D drawRenderArea = fullTargetArea;
  {
    s32 minX = 1024, minY = 512, maxX = 0, maxY = 0;
    bool any = false, fallback = false;
    for(const auto& d : active.draws) {
      if(!d.count) continue;
      s32 x0, y0, x1, y1;
      if(d.fill || d.copy) {
        if(!d.copyWidth || !d.copyHeight) { fallback = true; break; }
        const u64 xe = (u64)d.copyDstX + d.copyWidth;
        const u64 ye = (u64)d.copyDstY + d.copyHeight;
        if(xe > 1024 || ye > 512) { fallback = true; break; }
        x0 = (s32)d.copyDstX; y0 = (s32)d.copyDstY;
        x1 = (s32)xe; y1 = (s32)ye;
      } else {
        x0 = d.bbox[0]; y0 = d.bbox[1]; x1 = d.bbox[2]; y1 = d.bbox[3];
      }
      if(x0 < 0 || y0 < 0 || x1 > 1024 || y1 > 512 || x0 >= x1 || y0 >= y1) {
        fallback = true;
        break;
      }
      if(x0 == 0 && y0 == 0 && x1 == 1024 && y1 == 512) { fallback = true; break; }
      any = true;
      minX = std::min(minX, x0); minY = std::min(minY, y0);
      maxX = std::max(maxX, x1); maxY = std::max(maxY, y1);
    }
    if(!fallback && any) {
      s64 sx0 = s64(minX) * scale, sy0 = s64(minY) * scale;
      s64 sx1 = s64(maxX) * scale, sy1 = s64(maxY) * scale;
      sx0 = std::clamp<s64>(sx0, 0, colorWidth); sy0 = std::clamp<s64>(sy0, 0, colorHeight);
      sx1 = std::clamp<s64>(sx1, 0, colorWidth); sy1 = std::clamp<s64>(sy1, 0, colorHeight);
      if(sx0 < sx1 && sy0 < sy1 && !(sx0 == 0 && sy0 == 0 && sx1 == colorWidth && sy1 == colorHeight)) {
        drawRenderArea = {{(s32)sx0, (s32)sy0}, {(u32)(sx1 - sx0), (u32)(sy1 - sy0)}};
      }
    }
  }

  auto endDrawPass = [&]() {
    if(drawPassOpen) {
      vk.vkCmdEndRenderPass(command);
      drawPassOpen = false;
      drawSetBound = false;
      lastPipeline = VK_NULL_HANDLE;
      lastPushKey = ~0u;
      lastScissorValid = false;
    }
  };
  auto beginDrawPass = [&]() -> bool {
    if(drawPassOpen) return true;
    const bool useFilterPass = filterTargetActive && drawFilterPass && fbDrawFiltered;
    if(useFilterPass ? !fbDrawFiltered : !fbDraw) return false;
    auto passInfo = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
    passInfo.renderPass = useFilterPass ? drawFilterPass : drawPass;
    passInfo.framebuffer = useFilterPass ? fbDrawFiltered : fbDraw;
    passInfo.renderArea = drawRenderArea;
    vk.vkCmdBeginRenderPass(command, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
    stats.passes++;
    VkViewport viewport{0.0f, 0.0f, (f32)colorWidth, (f32)colorHeight, 0.0f, 1.0f};
    vk.vkCmdSetViewport(command, 0, 1, &viewport);
    drawPassOpen = true;
    drawSetBound = false;
    lastPipeline = VK_NULL_HANDLE;
    lastPushKey = ~0u;
    lastScissorValid = false;
    return true;
  };

  struct PassSpec {
    HwBlendKind blend = HwBlendNone;
    HwStencilKind stencil = HwStencilOff;
    u32 filter = 0;
    bool dual = false;
    bool filtered = false;
  };
  auto drawNeedsFilter = [&](const HwDraw& d) -> bool {
    return filterTargetActive && d.textured && !d.fill && !d.copy && !d.filterError &&
           !(textureFilterMode == 2u && d.rect);
  };
  auto choosePasses = [&](const HwDraw& d, PassSpec& a, PassSpec& b, bool& twoPass) {
    twoPass = false;
    const bool needFilter = drawNeedsFilter(d);
    if(d.fill) {
      a = {HwBlendNone, HwStencilOff, 0, false, false};
      return;
    }
    bool check = d.checkMask;
    bool force = d.forceMask;
    if(d.copy) {
      if(check && !force) {
        a = {HwBlendNone, HwStencilKeep, 1, false, false};
        b = {HwBlendNone, HwStencilInc, 2, false, false};
        twoPass = true;
      } else {
        HwStencilKind sk = !check ? HwStencilOff : HwStencilInc;
        a = {HwBlendNone, sk, 0, false, false};
      }
      return;
    }
    u8 semi = d.semi;
    if(!d.textured) {
      HwStencilKind sk = !check ? HwStencilOff : (force ? HwStencilInc : HwStencilKeep);
      HwBlendKind bk = HwBlendNone;
      if(d.alpha) bk = semi == 0 ? HwBlendHalf : (semi == 2 ? HwBlendSub : HwBlendAdd);
      a = {bk, sk, 0, false, false};
      return;
    }
    bool maskVar = !force;
    bool needStencilSplit = check && maskVar;
    //Filtered mode has the additive MRT attachment but no dual-source output: use the 2-pass
    //alpha path so binary STP/mask remains exact and NO_DUAL_SRC stays clean.
    bool needBlendSplit = d.alpha && (semi == 2 || !dualSrcBlend || filterTargetActive);
    if(needStencilSplit || needBlendSplit) {
      HwStencilKind skA = !check ? HwStencilOff : (force ? HwStencilInc : HwStencilKeep);
      a = {HwBlendNone, skA, 1, false, needFilter};
      HwStencilKind skB = !check ? HwStencilOff : HwStencilInc;
      HwBlendKind bkB = HwBlendNone;
      if(d.alpha) bkB = semi == 0 ? HwBlendHalf : (semi == 2 ? HwBlendSub : HwBlendAdd);
      b = {bkB, skB, 2, false, needFilter};
      twoPass = true;
    } else {
      HwStencilKind sk = !check ? HwStencilOff : HwStencilInc;
      if(d.alpha) {
        HwBlendKind bk = semi == 0 ? HwBlendDualHalf : HwBlendDualAdd;
        a = {bk, sk, 0, true, needFilter};
      } else {
        a = {HwBlendNone, sk, 0, false, needFilter};
      }
    }
  };
  auto computeScissor = [&](const HwDraw& d, VkRect2D& out) -> bool {
    s32 sx0 = std::clamp(d.scissor[0] * scale, 0, (s32)colorWidth);
    s32 sy0 = std::clamp(d.scissor[1] * scale, 0, (s32)colorHeight);
    s32 sx1 = std::clamp(d.scissor[2] * scale, 0, (s32)colorWidth);
    s32 sy1 = std::clamp(d.scissor[3] * scale, 0, (s32)colorHeight);
    //Every pixel in the scissor must lie inside the bounded render area.
    s32 ax0 = drawRenderArea.offset.x, ay0 = drawRenderArea.offset.y;
    s32 ax1 = ax0 + (s32)drawRenderArea.extent.width;
    s32 ay1 = ay0 + (s32)drawRenderArea.extent.height;
    sx0 = std::max(sx0, ax0); sy0 = std::max(sy0, ay0);
    sx1 = std::min(sx1, ax1); sy1 = std::min(sy1, ay1);
    if(sx0 >= sx1 || sy0 >= sy1) return false;
    out = {{sx0, sy0}, {(u32)(sx1 - sx0), (u32)(sy1 - sy0)}};
    return true;
  };
  auto stencilPagesForDraw = [&](const HwDraw& d) -> HwTileMask {
    if(d.fill || d.copy)
      return pageMaskForRect((s32)d.copyDstX, (s32)d.copyDstY, d.copyWidth, d.copyHeight);
    if(d.bbox[0] < d.bbox[2] && d.bbox[1] < d.bbox[3])
      return pageMaskForRect(d.bbox[0], d.bbox[1], (u32)(d.bbox[2] - d.bbox[0]),
                             (u32)(d.bbox[3] - d.bbox[1]));
    return pageMaskForRect(d.scissor[0], d.scissor[1], (u32)std::max(0, d.scissor[2] - d.scissor[0]),
                           (u32)std::max(0, d.scissor[3] - d.scissor[1]));
  };
  auto runPass = [&](u32 first, u32 count, const PassSpec& spec, const VkRect2D& scissor) {
    if(!drawSetBound) {
      vk.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, drawLayout, 0, 1, &drawSet, 0, nullptr);
      drawSetBound = true;
    }
    if(!lastScissorValid || scissor.offset.x != lastScissor.offset.x || scissor.offset.y != lastScissor.offset.y ||
       scissor.extent.width != lastScissor.extent.width || scissor.extent.height != lastScissor.extent.height) {
      vk.vkCmdSetScissor(command, 0, 1, &scissor);
      lastScissor = scissor;
      lastScissorValid = true;
    }
    VkPipeline pipeline = VK_NULL_HANDLE;
    if(spec.dual) {
      if(!dualSrcBlend || filterTargetActive) return;
      pipeline = drawDualPipeline[spec.blend][spec.stencil];
    } else if(filterTargetActive) {
      if(spec.blend == HwBlendDualHalf || spec.blend == HwBlendDualAdd) return;
      pipeline = spec.filtered ? drawFilteredPipeline[spec.blend][spec.stencil]
                               : drawFilteredPassthroughPipeline[spec.blend][spec.stencil];
    } else {
      if(spec.blend == HwBlendDualHalf || spec.blend == HwBlendDualAdd) return;
      pipeline = drawPipeline[spec.blend][spec.stencil];
    }
    if(!pipeline) return;
    if(pipeline != lastPipeline) {
      vk.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
      lastPipeline = pipeline;
    }
    const u32 filterParams = (textureFilterMode & 3u) | (((anisotropyCap <= 1u ? 0u : anisotropyCap) & 31u) << 4u);
    //Collision-free push key: bits 0..8 filterParams, bits 12..13 passFilter, bits 16.. scale.
    u32 pushKey = (u32(scale) << 16u) | ((spec.filter & 3u) << 12u) | filterParams;
    if(pushKey != lastPushKey) {
      HwDrawPush push{};
      push.targetScale = (u32)scale;
      push.hiMode = internalScale > 1 ? 1u : 0u;
      push.passFilter = spec.filter;
      push.filterParams = filterParams;
      push.canvasW = (f32)colorWidth;
      push.canvasH = (f32)colorHeight;
      vk.vkCmdPushConstants(command, drawLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(push), &push);
      lastPushKey = pushKey;
    }
    vk.vkCmdDraw(command, count, 1, first, 0);
    if(stats.enabled.load(std::memory_order_relaxed)) stats.draws++;
  };

  struct PendingRun {
    bool active = false;
    u32 first = 0, count = 0;
    PassSpec spec{};
    VkRect2D scissor{};
  } pending;
  auto flushPending = [&]() {
    if(!pending.active) return;
    if(drawPassOpen) runPass(pending.first, pending.count, pending.spec, pending.scissor);
    pending.active = false;
  };

  if(!active.draws.empty()) {
    VkDeviceSize vertexOffset = 0;
    vk.vkCmdBindVertexBuffers(command, 0, 1, &vertexBuffer.buffer, &vertexOffset);
    for(u32 di = 0; di < active.draws.size(); di++) {
      const auto& d = active.draws[di];
      if(!d.count) continue;
      VkRect2D scissor{};
      if(!computeScissor(d, scissor)) continue;
      PassSpec passA{}, passB{};
      bool twoPass = false;
      choosePasses(d, passA, passB, twoPass);
      //Textured/copy draws sample rawImage; resolve any GPU-dirty pages they touch first.
      if(d.textured || d.copy) {
        HwTileMask overlap{};
        bool any = false;
        for(u32 i = 0; i < 64; i++) {
          overlap[i] = d.texPages[i] & gpuDirtyPages[i];
          any |= overlap[i] != 0;
        }
        if(any) {
          flushPending();
          endDrawPass();
          if(!recordResolvePagesLocked(command, overlap)) return false;
          if(lost.load() || failed) return false;
        }
      }
      if(d.checkMask && !d.fill) {
        auto drawPages = stencilPagesForDraw(d);
        HwTileMask need{};
        bool any = false;
        for(u32 i = 0; i < 64; i++) {
          need[i] = drawPages[i] & stencilDirtyPages[i];
          any |= need[i] != 0;
        }
        if(any) {
          flushPending();
          endDrawPass();
          if(!recordStencilSyncLocked(command, need)) return false;
        }
      }
      if(!beginDrawPass()) return false;
      if(twoPass) {
        flushPending();
        runPass(d.first, d.count, passA, scissor);
        runPass(d.first, d.count, passB, scissor);
      } else {
        if(pending.active && pending.spec.blend == passA.blend && pending.spec.stencil == passA.stencil &&
           pending.spec.filter == passA.filter && pending.spec.dual == passA.dual &&
           pending.spec.filtered == passA.filtered &&
           pending.scissor.offset.x == scissor.offset.x && pending.scissor.offset.y == scissor.offset.y &&
           pending.scissor.extent.width == scissor.extent.width &&
           pending.scissor.extent.height == scissor.extent.height &&
           d.first == pending.first + pending.count) {
          pending.count += d.count;
        } else {
          flushPending();
          pending = {true, d.first, d.count, passA, scissor};
        }
      }
      if(d.fill) {
        markWriteRect((s32)d.copyDstX, (s32)d.copyDstY, d.copyWidth, d.copyHeight, true);
        markStencilDirtyRect((s32)d.copyDstX, (s32)d.copyDstY, d.copyWidth, d.copyHeight);
      } else if(d.copy) {
        markWriteRect((s32)d.copyDstX, (s32)d.copyDstY, d.copyWidth, d.copyHeight, true);
        if(!d.checkMask)
          markStencilDirtyRect((s32)d.copyDstX, (s32)d.copyDstY, d.copyWidth, d.copyHeight);
      } else if(d.bbox[0] < d.bbox[2] && d.bbox[1] < d.bbox[3]) {
        markWriteRect(d.bbox[0], d.bbox[1], (u32)(d.bbox[2] - d.bbox[0]),
                      (u32)(d.bbox[3] - d.bbox[1]), true);
        if(!d.checkMask)
          markStencilDirtyRect(d.bbox[0], d.bbox[1], (u32)(d.bbox[2] - d.bbox[0]),
                               (u32)(d.bbox[3] - d.bbox[1]));
      } else if(!d.checkMask) {
        invalidateAllStencilDirty();
      }
    }
    flushPending();
    endDrawPass();
  }
  return true;
}

auto GPUVulkan::flushLocked() -> bool {
  if(!active.open) return true;
  auto* slotPtr = active.slot;
  bool haveDraws = !active.draws.empty();
  bool haveUploads = allCpuDirty || hostDirtyRowsAny();
  if(!haveDraws && !haveUploads) {
    active = {};
    return true;
  }
  if(lost.load() || failed) {
    active = {};
    return false;
  }
  if(!slotPtr) { active = {}; return false; }
  auto& slot = *slotPtr;
  if(slot.busy && !waitSlotLocked(slot)) { active = {}; return false; }

  if(vk.vkResetCommandBuffer(slot.command, 0) != VK_SUCCESS) { failDevice(false); active = {}; return false; }
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(slot.command, &begin) != VK_SUCCESS) { failDevice(false); active = {}; return false; }
  VkCommandBuffer command = slot.command;

  auto recordStart = statsTimeStart();
  bool recorded = recordBatchLocked(command, slot.vertices, slot.upload);
  statsAddTime(stats.recordNs, recordStart);
  if(!recorded) {
    vk.vkEndCommandBuffer(command);
    failDevice(false);
    active = {};
    return false;
  }

  if(vk.vkEndCommandBuffer(command) != VK_SUCCESS) {
    failDevice(false);
    active = {};
    return false;
  }
  vk.vkResetFences(device, 1, &slot.fence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &command;
  auto submitStart = statsTimeStart();
  VkResult submitResult = vk.vkQueueSubmit(queue, 1, &submit, slot.fence);
  statsAddTime(stats.submitNs, submitStart);
  if(submitResult != VK_SUCCESS) {
    failDevice(true, "the Vulkan queue rejected a draw batch");
    active = {};
    return false;
  }
  stats.submits++;
  slot.busy = true;
  active = {};
  {
    u32 completed = gpu.renderer.completedSequence.load(std::memory_order_acquire);
    if(s32(completed - gpu.renderer.flushedSequence.load(std::memory_order_acquire)) > 0) {
      gpu.renderer.flushedSequence.store(completed, std::memory_order_release);
      gpu.renderer.flushedSequence.notify_all();
    }
  }
  maybeReportStatsLocked();
  return true;
}

//Reapplies the in-progress GP0(02h) fill's already-written pixels onto the host VRAM mirror after
//a GPU->host readback (which carries only pre-fill GPU state while the fill runs). stepFill keeps
//the host mirror exact on its own; this keeps it exact across save-state/readback syncs.
static auto applyPartialFillToHost(GPU& gpu, bool force = false) -> void {
  const auto& fill = gpu.fill;
  if((!force && !fill.active) || !fill.width || !fill.height) return;
  const u64 total = (u64)fill.width * fill.height;
  u64 written = std::min<u64>(fill.written, total);
  if(!written) return;
  const u32 fullRows = (u32)(written / fill.width);
  const u32 rem = (u32)(written % fill.width);
  const u32 rows = fullRows + (rem ? 1u : 0u);
  const u16 color = (u16)fill.color;
  for(u32 y = 0; y < rows; y++) {
    if(fill.restricted && (((fill.y + y) & 1) == fill.parity)) continue;
    const u32 count = y < fullRows ? fill.width : rem;
    if(!count) continue;
    u16* row = gpu.vram2D[(fill.y + y) & 511];
    const u32 start = fill.x & 1023;
    if(start + count <= 1024) {
      memory::fill<u16>(row + start, count, color);
    } else {
      const u32 first = 1024 - start;
      memory::fill<u16>(row + start, first, color);
      memory::fill<u16>(row, count - first, color);
    }
  }
}

auto GPUVulkan::readbackRowsLocked(const std::array<u64, 8>& rowMask, bool countSync) -> bool {
  std::array<u64, 8> rowsMask{};
  bool any = false;
  for(u32 i = 0; i < 8; i++) { rowsMask[i] = rowMask[i] & gpuDirtyRows[i]; any |= rowsMask[i] != 0; }
  if(!any) return true;
  if(lost.load() || failed || !device) return false;
  auto startTime = statsTimeStart();
  if(active.open && !flushLocked()) return false;
  if(!waitAllSubmittedLocked()) return false;
  std::vector<std::pair<u32, u32>> runs;
  for(u32 row = 0; row < 512; row++) {
    if(!(rowsMask[row >> 6] & (1ull << (row & 63)))) continue;
    u32 end = row + 1;
    while(end < 512 && (rowsMask[end >> 6] & (1ull << (end & 63)))) end++;
    runs.emplace_back(row, end);
    row = end - 1;
  }
  auto pages = pageMaskForRows(rowsMask);
  bool havePages = false;
  for(u32 i = 0; i < 64; i++) { pages[i] &= gpuDirtyPages[i]; havePages |= pages[i] != 0; }
  if(vk.vkResetCommandBuffer(transferCommand, 0) != VK_SUCCESS) return false;
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(transferCommand, &begin) != VK_SUCCESS) return false;
  if(havePages) {
    if(!recordResolvePagesLocked(transferCommand, pages)) {
      vk.vkEndCommandBuffer(transferCommand);
      return false;
    }
  }
  emitBarrier(transferCommand,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
              VK_ACCESS_TRANSFER_READ_BIT);
  VkDeviceSize bytes = 0;
  for(auto [rowStart, rowEnd] : runs) {
    VkBufferImageCopy copy{};
    copy.bufferOffset = (VkDeviceSize)rowStart * 2048ull;
    copy.bufferRowLength = 1024;
    copy.bufferImageHeight = 0;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {0, (s32)rowStart, 0};
    copy.imageExtent = {1024, rowEnd - rowStart, 1};
    vk.vkCmdCopyImageToBuffer(transferCommand, rawImage, VK_IMAGE_LAYOUT_GENERAL, transfer.buffer, 1, &copy);
    bytes += (VkDeviceSize)(rowEnd - rowStart) * 2048ull;
  }
  if(vk.vkEndCommandBuffer(transferCommand) != VK_SUCCESS) return false;
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) { failDevice(true); return false; }
  auto waitStart = statsTimeStart();
  VkResult result = vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull);
  statsAddTime(stats.fenceWaitNs, waitStart);
  if(result != VK_SUCCESS) { failDevice(true); return false; }
  vk.vkResetFences(device, 1, &transferFence);
  for(auto [rowStart, rowEnd] : runs) {
    VkDeviceSize offset = (VkDeviceSize)rowStart * 2048ull;
    VkDeviceSize length = (VkDeviceSize)(rowEnd - rowStart) * 2048ull;
    invalidateBuffer(transfer, offset, length);
    std::memcpy(gpu.vram.data + (size_t)rowStart * 2048u, transfer.mapped + offset, (size_t)length);
  }
  bool remainingRows = false;
  for(u32 i = 0; i < 8; i++) {
    gpuDirtyRows[i] &= ~rowsMask[i];
    remainingRows |= gpuDirtyRows[i] != 0;
  }
  gpuVramDirty.store(remainingRows || dirtyPagesAny(), std::memory_order_release);
  if(gpu.fill.active) applyPartialFillToHost(gpu);
  if(countSync) {
    stats.hostSyncs++;
    stats.hostSyncBytes += (u64)bytes;
    statsAddTime(stats.hostSyncNs, startTime);
    maybeReportStatsLocked();
  }
  return true;
}

auto GPUVulkan::readbackAllLocked(bool countSync) -> bool {
  std::array<u64, 8> all{};
  all.fill(~0ull);
  return readbackRowsLocked(all, countSync);
}

auto GPUVulkan::syncToHostLocked() -> void {
  if(lost.load() || failed || !device) return;
  if(active.open && !flushLocked()) return;
  if(!waitAllSubmittedLocked()) return;
  if(dirtyPagesAny()) {
    //Resolve all pending pages into raw before host readback / save-state / Software switch.
    if(vk.vkResetCommandBuffer(transferCommand, 0) == VK_SUCCESS) {
      auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
      begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      if(vk.vkBeginCommandBuffer(transferCommand, &begin) == VK_SUCCESS) {
        auto pages = gpuDirtyPages;
        if(recordResolvePagesLocked(transferCommand, pages) &&
           vk.vkEndCommandBuffer(transferCommand) == VK_SUCCESS) {
          vk.vkResetFences(device, 1, &transferFence);
          auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
          submit.commandBufferCount = 1;
          submit.pCommandBuffers = &transferCommand;
          if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) == VK_SUCCESS) {
            VkResult result = vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull);
            vk.vkResetFences(device, 1, &transferFence);
            if(result != VK_SUCCESS) { failDevice(true); return; }
          }
        } else {
          vk.vkEndCommandBuffer(transferCommand);
        }
      }
    }
  }
  if(dirtyRowsAny()) readbackAllLocked(true);
  if(gpu.fill.active) applyPartialFillToHost(gpu);
  bool remaining = dirtyRowsAny() || dirtyPagesAny();
  gpuVramDirty.store(remaining, std::memory_order_release);
}

auto GPUVulkan::syncToHost() -> void {
  std::lock_guard lock(backendMutex);
  syncToHostLocked();
}

auto GPUVulkan::materialiseCachesLocked() -> void {
  //The hardware renderer does not maintain the Software renderer's texture/CLUT cache simulation.
  //Invalidating the CPU cache tags makes Software reload any touched texels from the synced VRAM.
  gpu.invalidateCache();
  invalidateWorkerTimingClut();
  gpu.vulkanTimingClutResetPending.store(true, std::memory_order_release);
  cpuCachesAuthoritative = true;
}

auto GPUVulkan::noteHostWriteLocked() -> void {
  presentPending = true;
  allCpuDirty = true;
  forceFullUpload = true;
  gpuDirtyRows.fill(0);
  gpuDirtyPages.fill(0);
  gpuVramDirty.store(false, std::memory_order_release);
  invalidateAllStencilDirty();
}

auto GPUVulkan::markHostWriteLockedRect(s32 x, s32 y, u32 width, u32 height) -> void {
  if(!width || !height) return;
  presentPending = true;
  auto rows = dirtyRowsForRect(x, y, width, height);
  for(u32 i = 0; i < 8; i++) {
    cpuDirtyRows[i] |= rows[i];
    gpuDirtyRows[i] &= ~rows[i];
  }
  bool remaining = dirtyRowsAny() || dirtyPagesAny();
  gpuVramDirty.store(remaining, std::memory_order_release);
  markStencilDirtyRect(x, y, width, height);
}

auto GPUVulkan::prepareForSoftware() -> void {
  std::lock_guard lock(backendMutex);
  if(lost.load() || failed) {
    cpuCachesAuthoritative = true;
    return;
  }
  if(active.open) flushLocked();
  if(!waitAllSubmittedLocked()) return;
  syncToHostLocked();
  if(!cpuCachesAuthoritative) materialiseCachesLocked();
  else {
    gpu.invalidateCache();
    invalidateWorkerTimingClut();
    gpu.vulkanTimingClutResetPending.store(true, std::memory_order_release);
  }
  cpuCachesAuthoritative = true;
  allCpuDirty = true;
  forceFullUpload = true;
  cpuDirtyRows.fill(0);
  gpuDirtyRows.fill(0);
  gpuDirtyPages.fill(0);
  gpuVramDirty.store(false, std::memory_order_release);
  invalidateAllStencilDirty();
  hiResOwned.fill(0);
  presentPending = true;
}

auto GPUVulkan::noteSoftwareRender() -> void {
  std::lock_guard lock(backendMutex);
  presentPending = true;
  workerTimingClutTag4 = gpu.clutCacheTag4;
  workerTimingClutTag8 = gpu.clutCacheTag8;
  cpuCachesAuthoritative = true;
  allCpuDirty = true;
  forceFullUpload = true;
  cpuDirtyRows.fill(0);
  gpuDirtyRows.fill(0);
  gpuDirtyPages.fill(0);
  gpuVramDirty.store(false, std::memory_order_release);
  invalidateAllStencilDirty();
  hiResOwned.fill(0);
}

auto GPUVulkan::resetFromCpu() -> void {
  std::lock_guard lock(backendMutex);
  presentPending = true;
  if(device && !lost.load()) {
    vk.vkQueueWaitIdle(queue);
    for(auto& slot : slots) { slot.busy = false; }
  }
  active = {};
  activeSlot = ~0u;
  invalidateWorkerTimingClut();
  gpu.invalidateVulkanTimingClut();
  allCpuDirty = true;
  forceFullUpload = true;
  cpuDirtyRows.fill(0);
  gpuDirtyRows.fill(0);
  gpuDirtyPages.fill(0);
  gpuVramDirty.store(false, std::memory_order_release);
  invalidateAllStencilDirty();
  cpuCachesAuthoritative = true;
  hiResOwned.fill(0);
  scanParams.valid = false;
  lastScanParams.valid = false;
  lastPresentParams.valid = false;
  presentPending = true;
  lastShotValid.store(false, std::memory_order_release);
  lastShotPixels.clear();
  waitAllPresentFrames();
}

auto GPUVulkan::ensureSerializedStateLocked() -> bool {
  if(lost.load() || failed) return false;
  if(active.open && !flushLocked()) return false;
  if(!waitAllSubmittedLocked()) return false;
  syncToHostLocked();
  if(!cpuCachesAuthoritative) {
    materialiseCachesLocked();
    gpu.invalidateVulkanTimingClut();
  }
  return true;
}

//-------------------------------------------------------------------------------------------------------------------
//Scanout, swapchain and presentation.

auto GPUVulkan::ensureScanResources() -> bool {
  if(scanResourcesReady) return true;
  if(scanUnsupported || lost.load() || failed || !device) return false;
  //Scan render pass: R32_UINT canvas kept in GENERAL layout for sampling and readback.
  auto attachment = VkAttachmentDescription{};
  attachment.format = VK_FORMAT_R32_UINT;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
  attachment.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
  auto attachmentRef = VkAttachmentReference{};
  attachmentRef.attachment = 0;
  attachmentRef.layout = VK_IMAGE_LAYOUT_GENERAL;
  auto subpass = VkSubpassDescription{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &attachmentRef;
  auto dependency = VkSubpassDependency{};
  dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
  dependency.dstSubpass = 0;
  dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
  dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                              VK_ACCESS_TRANSFER_WRITE_BIT;
  dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
  auto passInfo = made<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
  passInfo.attachmentCount = 1;
  passInfo.pAttachments = &attachment;
  passInfo.subpassCount = 1;
  passInfo.pSubpasses = &subpass;
  passInfo.dependencyCount = 1;
  passInfo.pDependencies = &dependency;
  if(vk.vkCreateRenderPass(device, &passInfo, nullptr, &scanOutPass) != VK_SUCCESS) {
    scanUnsupported = true;
    return false;
  }
  {
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = made<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = scanVert;
    stages[0].pName = "main";
    stages[1] = made<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = scanFrag;
    stages[1].pName = "main";
    auto input = made<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    auto assembly = made<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    auto viewport = made<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    auto raster = made<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1.0f;
    auto multisample = made<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blended{};
    blended.blendEnable = VK_FALSE;
    blended.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                             VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    auto blend = made<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    blend.attachmentCount = 1;
    blend.pAttachments = &blended;
    VkDynamicState dynamics[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    auto dynamic = made<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamics;
    auto info = made<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = scanLayout;
    info.renderPass = scanOutPass;
    info.subpass = 0;
    if(vk.vkCreateGraphicsPipelines(device, pipelineCache, 1, &info, nullptr, &scanPipeline) != VK_SUCCESS) {
      scanUnsupported = true;
      return false;
    }
  }
  auto allocateBuffer = made<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
  allocateBuffer.commandPool = commandPool;
  allocateBuffer.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocateBuffer.commandBufferCount = 1;
  auto fenceInfo = made<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
  auto semaphoreInfo = made<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
  for(u32 index = 0; index < PresentFrames; index++) {
    auto& frame = presentFrames[index];
    if(vk.vkAllocateCommandBuffers(device, &allocateBuffer, &frame.command) != VK_SUCCESS ||
       vk.vkCreateFence(device, &fenceInfo, nullptr, &frame.fence) != VK_SUCCESS ||
       vk.vkCreateSemaphore(device, &semaphoreInfo, nullptr, &frame.acquire) != VK_SUCCESS ||
       vk.vkCreateSemaphore(device, &semaphoreInfo, nullptr, &frame.rendered) != VK_SUCCESS ||
       !createBuffer(VertexBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, true, true, frame.vertices)) {
      scanUnsupported = true;
      return false;
    }
  }
  if(!ensureScanExtent(2812, 576)) { scanUnsupported = true; return false; }
  scanResourcesReady = true;
  return true;
}

auto GPUVulkan::ensureScanExtent(u32 width, u32 height) -> bool {
  if(!device) return false;
  width = std::max<u32>(1, width);
  height = std::max<u32>(1, height);
  bool hasAll = scanOutWidth == width && scanOutHeight == height;
  for(u32 i = 0; i < PresentFrames && hasAll; i++) {
    auto& frame = presentFrames[i];
    hasAll = frame.scanImage && frame.scanView && frame.scanFramebuffer && frame.staging.mapped;
  }
  if(hasAll) return true;
  waitAllPresentFrames();
  struct NewTarget {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    Buffer staging;
  } created[PresentFrames];
  auto cleanupNew = [&]() -> void {
    for(u32 i = 0; i < PresentFrames; i++) {
      auto& n = created[i];
      if(n.framebuffer) { vk.vkDestroyFramebuffer(device, n.framebuffer, nullptr); n.framebuffer = VK_NULL_HANDLE; }
      if(n.view) { vk.vkDestroyImageView(device, n.view, nullptr); n.view = VK_NULL_HANDLE; }
      if(n.image) { vk.vkDestroyImage(device, n.image, nullptr); n.image = VK_NULL_HANDLE; }
      if(n.memory) { vk.vkFreeMemory(device, n.memory, nullptr); n.memory = VK_NULL_HANDLE; }
      if(n.staging.buffer) destroyBuffer(n.staging);
      n.staging = {};
    }
  };
  VkDeviceSize stagingBytes = RawBytes + (VkDeviceSize)width * height * 4ull;
  for(u32 index = 0; index < PresentFrames; index++) {
    auto& n = created[index];
    auto imageInfo = made<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_R32_UINT;
    imageInfo.extent = {width, height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if(vk.vkCreateImage(device, &imageInfo, nullptr, &n.image) != VK_SUCCESS) { cleanupNew(); return false; }
    VkMemoryRequirements requirements{};
    vk.vkGetImageMemoryRequirements(device, n.image, &requirements);
    u32 type = memoryType(memoryProperties, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if(type == ~0u) { cleanupNew(); return false; }
    auto allocate = made<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = type;
    if(vk.vkAllocateMemory(device, &allocate, nullptr, &n.memory) != VK_SUCCESS ||
       vk.vkBindImageMemory(device, n.image, n.memory, 0) != VK_SUCCESS) { cleanupNew(); return false; }
    auto viewInfo = made<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    viewInfo.image = n.image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = VK_FORMAT_R32_UINT;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if(vk.vkCreateImageView(device, &viewInfo, nullptr, &n.view) != VK_SUCCESS) { cleanupNew(); return false; }
    if(!createBuffer(stagingBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, true,
                     n.staging)) { cleanupNew(); return false; }
    auto framebufferInfo = made<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
    framebufferInfo.renderPass = scanOutPass;
    framebufferInfo.attachmentCount = 1;
    framebufferInfo.pAttachments = &n.view;
    framebufferInfo.width = width;
    framebufferInfo.height = height;
    framebufferInfo.layers = 1;
    if(vk.vkCreateFramebuffer(device, &framebufferInfo, nullptr, &n.framebuffer) != VK_SUCCESS) {
      cleanupNew();
      return false;
    }
  }
  if(testFailNextScanExtent.exchange(false, std::memory_order_acq_rel)) {
    cleanupNew();
    return false;
  }
  if(vk.vkResetCommandBuffer(transferCommand, 0) != VK_SUCCESS) { cleanupNew(); return false; }
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(transferCommand, &begin) != VK_SUCCESS) { cleanupNew(); return false; }
  for(u32 i = 0; i < PresentFrames; i++) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
      VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
      created[i].image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    cmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                       0, nullptr, 0, nullptr, 1, &barrier);
  }
  VkClearColorValue clear{{0, 0, 0, 0}};
  VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  for(u32 i = 0; i < PresentFrames; i++)
    vk.vkCmdClearColorImage(transferCommand, created[i].image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
  for(u32 i = 0; i < PresentFrames; i++) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
      VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
      created[i].image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    cmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
  }
  if(vk.vkEndCommandBuffer(transferCommand) != VK_SUCCESS) { cleanupNew(); return false; }
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  VkResult submitResult = vk.vkQueueSubmit(queue, 1, &submit, transferFence);
  if(submitResult != VK_SUCCESS) {
    cleanupNew();
    if(submitResult == VK_ERROR_DEVICE_LOST)
      failDevice(true, "the Vulkan device was lost: the software renderer draws from now on");
    return false;
  }
  VkResult waitResult = vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull);
  if(waitResult != VK_SUCCESS) {
    cleanupNew();
    if(waitResult == VK_ERROR_DEVICE_LOST)
      failDevice(true, "the Vulkan device was lost: the software renderer draws from now on");
    return false;
  }
  vk.vkResetFences(device, 1, &transferFence);
  for(u32 i = 0; i < PresentFrames; i++) {
    auto& frame = presentFrames[i];
    if(frame.scanFramebuffer) { vk.vkDestroyFramebuffer(device, frame.scanFramebuffer, nullptr); frame.scanFramebuffer = VK_NULL_HANDLE; }
    if(frame.scanView) { vk.vkDestroyImageView(device, frame.scanView, nullptr); frame.scanView = VK_NULL_HANDLE; }
    if(frame.scanImage) { vk.vkDestroyImage(device, frame.scanImage, nullptr); frame.scanImage = VK_NULL_HANDLE; }
    if(frame.scanMemory) { vk.vkFreeMemory(device, frame.scanMemory, nullptr); frame.scanMemory = VK_NULL_HANDLE; }
    if(frame.staging.buffer) destroyBuffer(frame.staging);
    frame.scanImage = created[i].image;
    frame.scanMemory = created[i].memory;
    frame.scanView = created[i].view;
    frame.scanFramebuffer = created[i].framebuffer;
    frame.staging = created[i].staging;
    created[i] = {};
  }
  scanOutWidth = width;
  scanOutHeight = height;
  return true;
}

auto GPUVulkan::encodeScanPass(VkCommandBuffer command, const HwScanParams& params,
                               VkFramebuffer target) -> void {
  GPUScanPush push{};
  push.depth = params.depth;
  push.divider = params.divider;
  push.displayStartX = params.startX;
  push.displayStartY = params.startY;
  push.rangeX1 = params.rangeX1;
  push.rangeX2 = params.rangeX2;
  push.rangeY1 = params.rangeY1;
  push.rangeY2 = params.rangeY2;
  push.pal = params.pal ? 1 : 0;
  push.disabled = params.disabled ? 1 : 0;
  push.field = params.field ? 1 : 0;
  push.interlace = params.interlace ? 1 : 0;
  push.interleaved = params.interleaved ? 1 : 0;
  push.activeX1 = params.activeX1;
  push.activeX2 = params.activeX2;
  push.activeY1 = params.activeY1;
  push.activeY2 = params.activeY2;
  push.hiScale = params.hiScale > 1 ? params.hiScale : 1;
  push.hiOutWidth = params.hiScale > 1 ? params.hiOutWidth : 0;
  push.hiOutHeight = params.hiScale > 1 ? params.hiOutHeight : 0;
  push.viewX1 = params.viewX1;
  push.viewX2 = params.viewX2;
  push.viewY1 = params.viewY1;
  push.viewY2 = params.viewY2;
  auto passInfo = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
  passInfo.renderPass = scanOutPass;
  passInfo.framebuffer = target;
  passInfo.renderArea = {{0, 0}, {scanOutWidth, scanOutHeight}};
  vk.vkCmdBeginRenderPass(command, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
  stats.passes++;
  VkViewport viewport{0.0f, 0.0f, (f32)scanOutWidth, (f32)scanOutHeight, 0.0f, 1.0f};
  VkRect2D scissor{{0, 0}, {scanOutWidth, scanOutHeight}};
  vk.vkCmdSetViewport(command, 0, 1, &viewport);
  vk.vkCmdSetScissor(command, 0, 1, &scissor);
  vk.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, scanPipeline);
  vk.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, scanLayout, 0, 1, &scanSet, 0, nullptr);
  vk.vkCmdPushConstants(command, scanLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPUScanPush), &push);
  vk.vkCmdDraw(command, 3, 1, 0, 0);
  vk.vkCmdEndRenderPass(command);
}

auto GPUVulkan::createPresentPipeline(VkFormat format, VkImageLayout finalLayout, VkRenderPass& pass,
                                      VkPipeline& pipeline) -> bool {
  pass = VK_NULL_HANDLE;
  pipeline = VK_NULL_HANDLE;
  auto attachment = VkAttachmentDescription{};
  attachment.format = format;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  attachment.finalLayout = finalLayout;
  auto attachmentRef = VkAttachmentReference{};
  attachmentRef.attachment = 0;
  attachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  auto subpass = VkSubpassDescription{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &attachmentRef;
  auto dependency = VkSubpassDependency{};
  dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
  dependency.dstSubpass = 0;
  dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  auto passInfo = made<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
  passInfo.attachmentCount = 1;
  passInfo.pAttachments = &attachment;
  passInfo.subpassCount = 1;
  passInfo.pSubpasses = &subpass;
  passInfo.dependencyCount = 1;
  passInfo.pDependencies = &dependency;
  if(vk.vkCreateRenderPass(device, &passInfo, nullptr, &pass) != VK_SUCCESS) {
    pass = VK_NULL_HANDLE;
    return false;
  }
  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0] = made<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = presentVert;
  stages[0].pName = "main";
  stages[1] = made<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = presentFrag;
  stages[1].pName = "main";
  auto input = made<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
  auto assembly = made<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  auto viewport = made<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
  viewport.viewportCount = 1;
  viewport.scissorCount = 1;
  auto raster = made<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.lineWidth = 1.0f;
  auto multisample = made<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState blended{};
  blended.blendEnable = VK_FALSE;
  blended.colorWriteMask = 15;
  auto blend = made<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
  blend.attachmentCount = 1;
  blend.pAttachments = &blended;
  VkDynamicState dynamics[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  auto dynamic = made<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = dynamics;
  auto pipelineInfo = made<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
  pipelineInfo.stageCount = 2;
  pipelineInfo.pStages = stages;
  pipelineInfo.pVertexInputState = &input;
  pipelineInfo.pInputAssemblyState = &assembly;
  pipelineInfo.pViewportState = &viewport;
  pipelineInfo.pRasterizationState = &raster;
  pipelineInfo.pMultisampleState = &multisample;
  pipelineInfo.pColorBlendState = &blend;
  pipelineInfo.pDynamicState = &dynamic;
  pipelineInfo.layout = presentLayout;
  pipelineInfo.renderPass = pass;
  pipelineInfo.subpass = 0;
  if(vk.vkCreateGraphicsPipelines(device, pipelineCache, 1, &pipelineInfo, nullptr, &pipeline) != VK_SUCCESS) {
    vk.vkDestroyRenderPass(device, pass, nullptr);
    pass = VK_NULL_HANDLE;
    pipeline = VK_NULL_HANDLE;
    return false;
  }
  return true;
}

auto GPUVulkan::makePresentPush(const HwScanParams& params, const HwPresentParams& geometry,
                                u32 extentWidth, u32 extentHeight) const -> GPUPresentPush {
  GPUPresentPush push{};
  push.dstX = geometry.dstX;
  push.dstY = geometry.dstY;
  push.dstWidth = geometry.dstWidth;
  push.dstHeight = geometry.dstHeight;
  push.extentWidth = extentWidth;
  push.extentHeight = extentHeight;
  push.srcWidth = params.hiScale > 1 ? params.hiOutWidth : (params.viewX2 - params.viewX1);
  push.srcHeight = params.hiScale > 1 ? params.hiOutHeight : (params.viewY2 - params.viewY1) * 2;
  push.depth = params.depth;
  push.divider = params.divider ? params.divider : 1;
  push.displayStartX = params.startX;
  push.displayStartY = params.startY;
  push.rangeX1 = params.rangeX1;
  push.rangeY1 = params.rangeY1;
  push.rangeX2 = params.rangeX2;
  push.rangeY2 = params.rangeY2;
  push.pal = params.pal ? 1u : 0u;
  push.disabled = params.disabled ? 1u : 0u;
  push.field = params.field ? 1u : 0u;
  push.interlace = params.interlace ? 1u : 0u;
  push.interleaved = params.interleaved ? 1u : 0u;
  push.activeX1 = params.activeX1;
  push.activeY1 = params.activeY1;
  push.activeY2 = params.activeY2;
  push.viewX1 = params.viewX1;
  push.viewX2 = params.viewX2;
  push.viewY1 = params.viewY1;
  push.viewY2 = params.viewY2;
  push.hiScale = params.hiScale > 1 ? params.hiScale : 1;
  //Bit 0 tells present.frag the display target is the 8-bit filtered attachment (bypass 5-bit decode).
  push.pad = filterTargetActive ? 1u : 0u;
  return push;
}

auto GPUVulkan::buildPresentParams(const HwScanParams& params, u32 extentWidth, u32 extentHeight) const
  -> HwPresentParams {
  HwPresentParams out{};
  out.extentWidth = extentWidth;
  out.extentHeight = extentHeight;
  if(params.hiScale > 1) {
    out.srcX = 0;
    out.srcY = 0;
    out.srcWidth = params.hiOutWidth ? params.hiOutWidth : scanOutWidth;
    out.srcHeight = params.hiOutHeight ? params.hiOutHeight : scanOutHeight;
  } else {
    out.srcX = params.viewX1 - params.activeX1;
    out.srcY = (params.viewY1 - params.activeY1) * 2;
    out.srcWidth = params.viewX2 - params.viewX1;
    out.srcHeight = (params.viewY2 - params.viewY1) * 2;
  }
  out.stretch = 0;
  //Preserve the 4:3 display aspect at every internal resolution: pillarbox/letterbox into the
  //surface extent instead of stretching 2x/4x content across a 16:9 swapchain.
  if(extentWidth && extentHeight && out.srcWidth && out.srcHeight) {
    u32 dstW, dstH;
    if((u64)extentWidth * 3ull <= (u64)extentHeight * 4ull) {
      dstW = extentWidth;
      dstH = (u32)std::llround((double)extentWidth * 3.0 / 4.0);
    } else {
      dstH = extentHeight;
      dstW = (u32)std::llround((double)extentHeight * 4.0 / 3.0);
    }
    dstW = std::clamp(dstW, 1u, extentWidth);
    dstH = std::clamp(dstH, 1u, extentHeight);
    out.dstX = (extentWidth - dstW) / 2;
    out.dstY = (extentHeight - dstH) / 2;
    out.dstWidth = dstW;
    out.dstHeight = dstH;
  }
  return out;
}

auto GPUVulkan::renderPresentOffscreen(u32 width, u32 height, std::vector<u32>& pixels) -> bool {
  std::lock_guard lock(backendMutex);
  if(lost.load() || failed || !device || !width || !height) return false;
  if(active.open && !flushLocked()) return false;
  if(!waitAllSubmittedLocked()) return false;
  if(!ensureScanResources()) return false;
  VkRenderPass pass = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  if(!createPresentPipeline(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_LAYOUT_GENERAL, pass, pipeline))
    return false;
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  Buffer readback{};
  auto cleanup = [&]() {
    destroyFramebuffer(framebuffer);
    destroyImage(image, memory, view);
    destroyBuffer(readback);
    if(pipeline) { vk.vkDestroyPipeline(device, pipeline, nullptr); pipeline = VK_NULL_HANDLE; }
    if(pass) { vk.vkDestroyRenderPass(device, pass, nullptr); pass = VK_NULL_HANDLE; }
  };
  if(!createImage(image, memory, view, VK_FORMAT_R8G8B8A8_UNORM,
                  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                  width, height, VK_IMAGE_ASPECT_COLOR_BIT)) {
    cleanup();
    return false;
  }
  if(!createFramebuffer(pass, framebuffer, &view, 1, width, height)) { cleanup(); return false; }
  VkDeviceSize bytes = (VkDeviceSize)width * height * 4ull;
  if(!createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, true, readback)) { cleanup(); return false; }
  const u32 slotIndex = 0;
  if(!waitPresentFrame(slotIndex)) { cleanup(); return false; }
  auto& frame = presentFrames[slotIndex];
  if(!frame.command || !frame.fence || !frame.staging.mapped) { cleanup(); return false; }
  if(vk.vkResetCommandBuffer(frame.command, 0) != VK_SUCCESS) { cleanup(); return false; }
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(frame.command, &begin) != VK_SUCCESS) { cleanup(); return false; }
  bool ok = true;
  bool unpacked = false;
  ok = recordHostUploadLocked(frame.command, frame.staging, unpacked);
  auto params = buildScanParams();
  if(ok && params.depth == 1 && dirtyPagesAny()) ok = recordResolveAllLocked(frame.command);
  if(ok) {
    emitBarrier(frame.command,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT);
    auto passInfo = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
    passInfo.renderPass = pass;
    passInfo.framebuffer = framebuffer;
    passInfo.renderArea = {{0, 0}, {width, height}};
    vk.vkCmdBeginRenderPass(frame.command, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport viewport{0.0f, 0.0f, (f32)width, (f32)height, 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {width, height}};
    vk.vkCmdSetViewport(frame.command, 0, 1, &viewport);
    vk.vkCmdSetScissor(frame.command, 0, 1, &scissor);
    vk.vkCmdBindPipeline(frame.command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vk.vkCmdBindDescriptorSets(frame.command, VK_PIPELINE_BIND_POINT_GRAPHICS, presentLayout, 0, 1,
                               &presentSet, 0, nullptr);
    auto geometry = buildPresentParams(params, width, height);
    auto push = makePresentPush(params, geometry, width, height);
    vk.vkCmdPushConstants(frame.command, presentLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
    vk.vkCmdDraw(frame.command, 3, 1, 0, 0);
    vk.vkCmdEndRenderPass(frame.command);
    emitBarrier(frame.command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {width, height, 1};
    vk.vkCmdCopyImageToBuffer(frame.command, image, VK_IMAGE_LAYOUT_GENERAL,
                              readback.buffer, 1, &copy);
  }
  if(!ok) {
    vk.vkEndCommandBuffer(frame.command);
    cleanup();
    return false;
  }
  if(vk.vkEndCommandBuffer(frame.command) != VK_SUCCESS) { cleanup(); return false; }
  vk.vkResetFences(device, 1, &frame.fence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &frame.command;
  if(vk.vkQueueSubmit(queue, 1, &submit, frame.fence) != VK_SUCCESS) {
    failDevice(true);
    cleanup();
    return false;
  }
  frame.inFlight = true;
  if(!waitPresentFrame(slotIndex)) { cleanup(); return false; }
  invalidateBuffer(readback, 0, bytes);
  const u8* source = (const u8*)readback.mapped;
  pixels.resize((size_t)width * height);
  for(size_t i = 0; i < pixels.size(); i++) {
    pixels[i] = u32(source[i * 4 + 0]) | (u32(source[i * 4 + 1]) << 8) |
                (u32(source[i * 4 + 2]) << 16);
  }
  cleanup();
  return true;
}

auto GPUVulkan::renderScanOffscreen(const HwScanParams& params) -> bool {
  std::lock_guard lock(backendMutex);
  if(lost.load() || failed) return false;
  if(!ensureScanResources()) return false;
  if(active.open && !flushLocked()) return false;
  if(!waitAllSubmittedLocked()) return false;
  u32 wantWidth = params.hiScale > 1 ? params.hiOutWidth : 2812;
  u32 wantHeight = params.hiScale > 1 ? params.hiOutHeight : 576;
  if(!ensureScanExtent(wantWidth, wantHeight)) return false;
  u32 slotIndex = 0;
  if(!waitPresentFrame(slotIndex)) return false;
  auto& frame = presentFrames[slotIndex];
  if(!frame.command || !frame.staging.mapped) return false;
  if(vk.vkResetCommandBuffer(frame.command, 0) != VK_SUCCESS) return false;
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(frame.command, &begin) != VK_SUCCESS) return false;
  bool unpacked = false;
  if(!recordHostUploadLocked(frame.command, frame.staging, unpacked)) {
    vk.vkEndCommandBuffer(frame.command);
    return false;
  }
  if(params.depth == 1 && dirtyPagesAny()) {
    if(!recordResolveAllLocked(frame.command)) { vk.vkEndCommandBuffer(frame.command); return false; }
  }
  emitBarrier(frame.command,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
              VK_ACCESS_SHADER_READ_BIT);
  encodeScanPass(frame.command, params, frame.scanFramebuffer);
  emitBarrier(frame.command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy copy{};
  copy.bufferOffset = RawBytes;
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {scanOutWidth, scanOutHeight, 1};
  vk.vkCmdCopyImageToBuffer(frame.command, frame.scanImage, VK_IMAGE_LAYOUT_GENERAL, frame.staging.buffer, 1, &copy);
  if(vk.vkEndCommandBuffer(frame.command) != VK_SUCCESS) return false;
  vk.vkResetFences(device, 1, &frame.fence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &frame.command;
  if(vk.vkQueueSubmit(queue, 1, &submit, frame.fence) != VK_SUCCESS) { failDevice(true); return false; }
  frame.inFlight = true;
  if(!waitPresentFrame(slotIndex)) return false;
  invalidateBuffer(frame.staging, RawBytes, (VkDeviceSize)scanOutWidth * scanOutHeight * 4ull);
  latestPresentFrame = slotIndex;
  lastScanParams = params;
  lastShotValid.store(false, std::memory_order_release);
  return true;
}

auto GPUVulkan::clearScanImage(u32 rawColor) -> bool {
  std::lock_guard lock(backendMutex);
  if(lost.load() || failed) return false;
  if(!ensureScanResources()) return false;
  auto params = buildScanParams();
  u32 wantWidth = params.hiScale > 1 ? params.hiOutWidth : 2812;
  u32 wantHeight = params.hiScale > 1 ? params.hiOutHeight : 576;
  if(!ensureScanExtent(wantWidth, wantHeight)) return false;
  waitAllPresentFrames();
  if(vk.vkResetCommandBuffer(transferCommand, 0) != VK_SUCCESS) return false;
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(transferCommand, &begin) != VK_SUCCESS) return false;
  VkClearColorValue clear{};
  clear.uint32[0] = rawColor;
  clear.uint32[1] = rawColor;
  clear.uint32[2] = rawColor;
  clear.uint32[3] = rawColor;
  VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  for(u32 i = 0; i < PresentFrames; i++)
    vk.vkCmdClearColorImage(transferCommand, presentFrames[i].scanImage, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
  emitBarrier(transferCommand, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
              VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
  if(vk.vkEndCommandBuffer(transferCommand) != VK_SUCCESS) return false;
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) { failDevice(true); return false; }
  VkResult result = vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull);
  if(result != VK_SUCCESS) { failDevice(true); return false; }
  vk.vkResetFences(device, 1, &transferFence);
  return true;
}

auto GPUVulkan::readScanPixels(std::vector<u32>& pixels) -> bool {
  std::lock_guard lock(backendMutex);
  if(!scanResourcesReady) return false;
  auto& frame = presentFrames[latestPresentFrame];
  if(!frame.staging.mapped) return false;
  const u32* source = (const u32*)(frame.staging.mapped + RawBytes);
  pixels.assign(source, source + (size_t)scanOutWidth * scanOutHeight);
  return true;
}

auto GPUVulkan::buildScanParams() -> HwScanParams {
  HwScanParams p{};
  p.valid = true;
  p.depth = gpu.io.colorDepth;
  p.dotclock = gpu.display.dotclock;
  p.divider = gpu.dotclockDivider();
  p.rangeY1 = gpu.io.displayRangeY1;
  p.rangeY2 = gpu.io.displayRangeY2;
  p.interlace = gpu.io.interlace;
  p.interleaved = gpu.io.verticalResolution && gpu.io.interlace;
  p.pal = gpu.io.videoMode;
  p.disabled = gpu.io.displayDisable;
  p.rangeX1 = gpu.io.displayRangeX1;
  p.rangeX2 = gpu.io.displayRangeX2;
  p.startX = gpu.io.displayStartX;
  p.startY = gpu.io.displayStartY;
  p.field = gpu.io.field;
  p.activeX1 = 488;
  p.activeX2 = p.pal ? 3300 : 3288;
  p.activeY1 = p.pal ? 20 : 16;
  p.activeY2 = p.pal ? 308 : 256;
  u32 viewX1 = p.activeX1, viewX2 = p.activeX2;
  u32 viewY1 = p.activeY1, viewY2 = p.activeY2;
  if(gpu.screen && !gpu.screen->overscan()) {
    viewX1 = 608;
    viewX2 = 3168;
    viewY1 = p.pal ? 31 : 24;
    viewY2 = p.pal ? 295 : 248;
  }
  p.viewX1 = viewX1;
  p.viewX2 = viewX2;
  p.viewY1 = viewY1;
  p.viewY2 = viewY2;
  p.activeWidth = p.activeX2 - p.activeX1;
  p.activeHeight = (p.activeY2 - p.activeY1) * 2;
  p.viewWidth = viewX2 - viewX1;
  p.viewHeight = (viewY2 - viewY1) * 2;
  p.viewportX = viewX1 - p.activeX1;
  p.viewportY = (viewY1 - p.activeY1) * 2;
  p.hiScale = internalScale > 1 ? internalScale : 1;
  if(p.hiScale > 1) {
    u32 divider = p.divider ? p.divider : 1;
    double outW = (double)(p.viewX2 - p.viewX1) * p.hiScale / divider;
    p.hiOutWidth = std::max<u32>(1, (u32)std::llround(outW));
    u32 lines = p.viewY2 > p.viewY1 ? p.viewY2 - p.viewY1 : 0;
    p.hiOutHeight = std::max<u32>(1, lines * p.hiScale * (p.interlace ? 2u : 1u));
  } else {
    p.hiOutWidth = 0;
    p.hiOutHeight = 0;
  }
  return p;
}

auto GPUVulkan::window(void* next, u64 generation) -> void {
  std::lock_guard lock(backendMutex);
  auto current = nativeWindow.load(std::memory_order_relaxed);
  if(next == current && generation == windowGeneration) {
    //Same logical surface refreshed (surfaceChanged/resize): clear the transform-only latch so a
    //real extent change is checked again.
    suboptimal.onWindowChange();
    if(next && surfaceFailed.load(std::memory_order_acquire)) {
      destroySurface();
      surfaceFailed.store(false, std::memory_order_release);
    }
    return;
  }
  #if defined(__ANDROID__)
  if(next) ANativeWindow_acquire((ANativeWindow*)next);
  #endif
  destroySurface();
  #if defined(__ANDROID__)
  if(current) ANativeWindow_release((ANativeWindow*)current);
  #endif
  nativeWindow.store(next, std::memory_order_release);
  windowGeneration = generation;
  surfaceFailed.store(false, std::memory_order_release);
  presentingActive.store(false, std::memory_order_release);
  suboptimal.onWindowChange();
  presentFailureCount = 0;
  pendingSwapRebuild.store(false, std::memory_order_release);
  lastShotValid.store(false, std::memory_order_release);
  lastPresentParams.valid = false;
  presentPending = true;
}

auto GPUVulkan::waitPresentFrame(u32 index) -> bool {
  auto& frame = presentFrames[index];
  if(!frame.inFlight) return true;
  if(frame.fence && !lost.load() && !failed.load()) {
    auto waitStart = statsTimeStart();
    VkResult result = vk.vkWaitForFences(device, 1, &frame.fence, VK_TRUE, 5000000000ull);
    statsAddTime(stats.presentWaitNs, waitStart);
    if(result != VK_SUCCESS) {
      frame.inFlight = false;
      failDevice(true, "the Vulkan device was lost: the software renderer draws from now on");
      return false;
    }
  }
  frame.inFlight = false;
  maybeReportStatsLocked();
  return !lost.load();
}

auto GPUVulkan::waitAllPresentFrames() -> void {
  for(u32 i = 0; i < PresentFrames; i++) waitPresentFrame(i);
}

auto GPUVulkan::readShot() -> bool {
  std::lock_guard lock(backendMutex);
  if(lost.load() || failed) return false;
  if(!ensureScanResources()) return false;
  const HwScanParams& p = lastScanParams;
  if(!p.valid) return false;
  if(p.hiScale > 1) {
    if(!ensureScanExtent(p.hiOutWidth, p.hiOutHeight)) return false;
  } else if(scanOutWidth != 2812 || scanOutHeight != 576) {
    if(!ensureScanExtent(2812, 576)) return false;
  }
  u32 frameIndex = latestPresentFrame;
  if(!waitPresentFrame(frameIndex)) return false;
  auto& frame = presentFrames[frameIndex];
  if(!frame.staging.mapped || !frame.scanImage) return false;
  vk.vkResetCommandBuffer(transferCommand, 0);
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk.vkBeginCommandBuffer(transferCommand, &begin);
  emitBarrier(transferCommand,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
              VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy copy{};
  copy.bufferOffset = RawBytes;
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {scanOutWidth, scanOutHeight, 1};
  vk.vkCmdCopyImageToBuffer(transferCommand, frame.scanImage, VK_IMAGE_LAYOUT_GENERAL, frame.staging.buffer, 1, &copy);
  vk.vkEndCommandBuffer(transferCommand);
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) { failDevice(true); return false; }
  auto waitStart = statsTimeStart();
  VkResult waitResult = vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull);
  statsAddTime(stats.fenceWaitNs, waitStart);
  if(waitResult != VK_SUCCESS) { failDevice(true); return false; }
  vk.vkResetFences(device, 1, &transferFence);
  invalidateBuffer(frame.staging, RawBytes, (VkDeviceSize)scanOutWidth * scanOutHeight * 4ull);
  const u32* canvas = (const u32*)(frame.staging.mapped + RawBytes);
  u32 srcX, srcY, width, height;
  if(p.hiScale > 1) {
    srcX = 0; srcY = 0;
    width = scanOutWidth; height = scanOutHeight;
  } else {
    srcX = (p.viewX1 - p.activeX1);
    srcY = (p.viewY1 - p.activeY1) * 2;
    width = std::min<u32>(p.viewX2 - p.viewX1, 2812 - srcX);
    height = std::min<u32>((p.viewY2 - p.viewY1) * 2, 576 - srcY);
  }
  if(!width || !height) return false;
  lastShotPixels.resize((size_t)width * height);
  for(u32 y = 0; y < height; y++) {
    const u32* row = canvas + (size_t)(srcY + y) * scanOutWidth + srcX;
    u32* out = lastShotPixels.data() + (size_t)y * width;
    for(u32 x = 0; x < width; x++) {
      u32 raw = row[x];
      u32 r, g, b;
      if(raw < (1u << 24)) { r = raw & 0xff; g = (raw >> 8) & 0xff; b = (raw >> 16) & 0xff; }
      else {
        u32 r5 = raw & 31, g5 = (raw >> 5) & 31, b5 = (raw >> 10) & 31;
        r = (r5 << 3) | (r5 >> 2);
        g = (g5 << 3) | (g5 >> 2);
        b = (b5 << 3) | (b5 >> 2);
      }
      out[x] = 0xFF000000u | (b << 16) | (g << 8) | r;
    }
  }
  lastShotWidth = width;
  lastShotHeight = height;
  lastShotValid = true;
  return true;
}

auto GPUVulkan::settleForShot() -> void {
  if(!lastShotValid) readShot();
}

auto GPUVulkan::shotPixels(std::vector<u32>& pixels, u32& width, u32& height) -> bool {
  if(!lastShotValid) {
    if(!readShot()) return false;
  }
  std::lock_guard lock(backendMutex);
  if(!lastShotValid) return false;
  pixels = lastShotPixels;
  width = lastShotWidth;
  height = lastShotHeight;
  return true;
}

auto GPUVulkan::makeSurface() -> bool {
  #if defined(__ANDROID__)
  auto window = (ANativeWindow*)nativeWindow.load(std::memory_order_acquire);
  if(!vk.vkCreateAndroidSurfaceKHR || !window) return false;
  auto info = made<VkAndroidSurfaceCreateInfoKHR>(VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR);
  info.window = window;
  if(vk.vkCreateAndroidSurfaceKHR(instance, &info, nullptr, &surface) != VK_SUCCESS) {
    surface = VK_NULL_HANDLE;
    return false;
  }
  VkBool32 supported = VK_FALSE;
  if(!vk.vkGetPhysicalDeviceSurfaceSupportKHR || vk.vkGetPhysicalDeviceSurfaceSupportKHR(physical, family, surface,
                                                                                         &supported) != VK_SUCCESS ||
     !supported) {
    vk.vkDestroySurfaceKHR(instance, surface, nullptr);
    surface = VK_NULL_HANDLE;
    return false;
  }
  surfaceOwned.store(true, std::memory_order_release);
  return true;
  #else
  return false;
  #endif
}

auto GPUVulkan::destroySwapchain() -> void {
  if(!device) return;
  waitAllPresentFrames();
  if(!swapImages.empty() || swapchain) {
    if(!lost.load() && vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
    for(auto& image : swapImages) {
      if(image.framebuffer) vk.vkDestroyFramebuffer(device, image.framebuffer, nullptr);
      if(image.view) vk.vkDestroyImageView(device, image.view, nullptr);
    }
    swapImages.clear();
    if(swapchain) vk.vkDestroySwapchainKHR(device, swapchain, nullptr);
    swapchain = VK_NULL_HANDLE;
  }
  if(!retiredAcquireSemaphores.empty()) {
    if(!lost.load() && vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
    for(auto semaphore : retiredAcquireSemaphores) {
      if(semaphore) vk.vkDestroySemaphore(device, semaphore, nullptr);
    }
    retiredAcquireSemaphores.clear();
  }
  swapImageCount = 0;
  suboptimal.onSwapchainChange();
  presentingActive.store(false, std::memory_order_release);
  lastPresentParams.valid = false;
  presentPending = true;
}

auto GPUVulkan::destroySurface() -> void {
  destroySwapchain();
  if(surface && instance && vk.vkDestroySurfaceKHR) {
    vk.vkDestroySurfaceKHR(instance, surface, nullptr);
    surface = VK_NULL_HANDLE;
  }
  surfaceOwned.store(false, std::memory_order_release);
  presentingActive.store(false, std::memory_order_release);
}

static auto presentModeName(VkPresentModeKHR mode) -> const char* {
  switch(mode) {
  case VK_PRESENT_MODE_IMMEDIATE_KHR: return "IMMEDIATE";
  case VK_PRESENT_MODE_MAILBOX_KHR: return "MAILBOX";
  case VK_PRESENT_MODE_FIFO_KHR: return "FIFO";
  case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
  default: return "OTHER";
  }
}

auto GPUVulkan::makeSwapchain() -> s32 {
  #if defined(__ANDROID__)
  if(!surface) return -1;
  VkSurfaceCapabilitiesKHR capabilities{};
  if(vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &capabilities) != VK_SUCCESS) return -1;
  VkExtent2D extent = capabilities.currentExtent;
  if(extent.width == 0xffff'ffffu) {
    auto window = (ANativeWindow*)nativeWindow.load(std::memory_order_acquire);
    if(!window) return -1;
    extent = {u32(ANativeWindow_getWidth(window)), u32(ANativeWindow_getHeight(window))};
  }
  if(!extent.width || !extent.height) return 0;
  u32 count = 0;
  vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr);
  std::vector<VkSurfaceFormatKHR> formats(count);
  vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data());
  if(formats.empty()) return -1;
  VkSurfaceFormatKHR chosen = formats[0];
  bool chosenUnorm = false;
  for(auto& f : formats) {
    if(f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM) {
      chosen = f; chosenUnorm = true; break;
    }
  }
  if(!chosenUnorm) {
    for(auto& f : formats) {
      if(f.format == VK_FORMAT_R8G8B8A8_SRGB || f.format == VK_FORMAT_B8G8R8A8_SRGB ||
         f.format == VK_FORMAT_A8B8G8R8_SRGB_PACK32) continue;
      chosen = f; break;
    }
  }
  vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, nullptr);
  std::vector<VkPresentModeKHR> modes(count);
  vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, modes.data());
  VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
  for(auto m : modes) if(m == VK_PRESENT_MODE_MAILBOX_KHR) mode = m;
  u32 images = std::max(capabilities.minImageCount, mode == VK_PRESENT_MODE_MAILBOX_KHR ? 3u : 2u);
  if(capabilities.maxImageCount && images > capabilities.maxImageCount) images = capabilities.maxImageCount;
  VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  if(!(capabilities.supportedCompositeAlpha & alpha)) {
    for(u32 bit = 1; bit <= 8; bit <<= 1) {
      if(capabilities.supportedCompositeAlpha & bit) { alpha = (VkCompositeAlphaFlagBitsKHR)bit; break; }
    }
  }
  auto info = made<VkSwapchainCreateInfoKHR>(VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR);
  info.surface = surface;
  info.minImageCount = images;
  info.imageFormat = chosen.format;
  info.imageColorSpace = chosen.colorSpace;
  info.imageExtent = extent;
  info.imageArrayLayers = 1;
  info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.preTransform = (capabilities.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
    ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : capabilities.currentTransform;
  info.compositeAlpha = alpha;
  info.presentMode = mode;
  info.clipped = VK_TRUE;
  if(vk.vkCreateSwapchainKHR(device, &info, nullptr, &swapchain) != VK_SUCCESS) {
    swapchain = VK_NULL_HANDLE;
    return -1;
  }
  swapExtent = extent;
  const bool formatChanged = swapFormat != chosen.format;
  swapFormat = chosen.format;
  swapPresentMode = mode;
  suboptimal.onSwapchainChange();
  if(formatChanged || !presentPass || !presentPipeline) {
    if(presentPipeline) { vk.vkDestroyPipeline(device, presentPipeline, nullptr); presentPipeline = VK_NULL_HANDLE; }
    if(presentPass) { vk.vkDestroyRenderPass(device, presentPass, nullptr); presentPass = VK_NULL_HANDLE; }
    if(!createPresentPipeline(swapFormat, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, presentPass, presentPipeline)) return -1;
  }
  count = 0;
  vk.vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr);
  std::vector<VkImage> chain(count);
  vk.vkGetSwapchainImagesKHR(device, swapchain, &count, chain.data());
  for(auto image : chain) {
    SwapImage swapped{};
    swapped.image = image;
    auto viewInfo = made<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    viewInfo.image = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = swapFormat;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if(vk.vkCreateImageView(device, &viewInfo, nullptr, &swapped.view) != VK_SUCCESS) return -1;
    auto fbInfo = made<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
    fbInfo.renderPass = presentPass;
    fbInfo.attachmentCount = 1;
    fbInfo.pAttachments = &swapped.view;
    fbInfo.width = extent.width;
    fbInfo.height = extent.height;
    fbInfo.layers = 1;
    if(vk.vkCreateFramebuffer(device, &fbInfo, nullptr, &swapped.framebuffer) != VK_SUCCESS) return -1;
    swapImages.push_back(swapped);
  }
  swapImageCount = count;
  swapExtent = extent;
  stats.swapRebuilds++;
  #if defined(__ANDROID__)
  __android_log_print(ANDROID_LOG_INFO, "PhobosCore",
    "PS1 Vulkan swapchain: presentMode=%s images=%u extent=%ux%u format=%d device=%s",
    presentModeName(mode), swapImageCount, extent.width, extent.height, (int)swapFormat,
    deviceName.c_str());
  #else
  std::fprintf(stderr, "PS1 Vulkan swapchain: presentMode=%s images=%u extent=%ux%u format=%d device=%s\n",
    presentModeName(mode), swapImageCount, extent.width, extent.height, (int)swapFormat,
    deviceName.c_str());
  #endif
  return 1;
  #else
  return -1;
  #endif
}

auto GPUVulkan::staleSwapchain() -> bool {
  #if defined(__ANDROID__)
  Ps1SwapchainStaleInfo info{};
  info.swapchainValid = swapchain != VK_NULL_HANDLE;
  info.surfaceValid = surface != VK_NULL_HANDLE;
  info.swapExtentWidth = swapExtent.width;
  info.swapExtentHeight = swapExtent.height;
  if(!info.swapchainValid || !info.surfaceValid) return true;
  VkSurfaceCapabilitiesKHR capabilities{};
  if(vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &capabilities) != VK_SUCCESS) return true;
  info.capabilitiesValid = true;
  info.currentTransform = capabilities.currentTransform;
  info.supportedTransforms = capabilities.supportedTransforms;
  VkExtent2D extent = capabilities.currentExtent;
  if(extent.width == 0xffff'ffffu) {
    auto window = (ANativeWindow*)nativeWindow.load(std::memory_order_acquire);
    if(!window) return true;
    extent = {u32(ANativeWindow_getWidth(window)), u32(ANativeWindow_getHeight(window))};
  }
  info.currentExtentWidth = extent.width;
  info.currentExtentHeight = extent.height;
  //Check the extent before querying formats and avoid a heap allocation for the usual small count.
  if(!extent.width || !extent.height) return true;
  if(extent.width != swapExtent.width || extent.height != swapExtent.height) return true;
  u32 count = 0;
  vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr);
  if(!count) return true;
  VkSurfaceFormatKHR stackFormats[16];
  std::vector<VkSurfaceFormatKHR> heapFormats;
  VkSurfaceFormatKHR* formats = stackFormats;
  if(count > 16) {
    heapFormats.resize(count);
    formats = heapFormats.data();
  }
  vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats);
  if(count == 1 && formats[0].format == VK_FORMAT_UNDEFINED) {
    info.singleUndefinedFormat = true;
  } else {
    for(u32 i = 0; i < count; i++) if(formats[i].format == swapFormat) info.formatMatches = true;
  }
  return ps1SwapchainIsStale(info);
  #else
  return false;
  #endif
}

auto GPUVulkan::retireAcquireSemaphoreLocked(VkSemaphore& semaphore) -> bool {
  if(!device || !vk.vkCreateSemaphore) return false;
  VkSemaphore replacement = VK_NULL_HANDLE;
  auto info = made<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
  if(vk.vkCreateSemaphore(device, &info, nullptr, &replacement) != VK_SUCCESS) {
    scanUnsupported.store(true, std::memory_order_release);
    presentingActive.store(false, std::memory_order_release);
    return false;
  }
  if(semaphore) retiredAcquireSemaphores.push_back(semaphore);
  semaphore = replacement;
  return true;
}

auto GPUVulkan::acquireImage(VkSemaphore& semaphore, u32& image) -> bool {
  #if defined(__ANDROID__)
  if(!nativeWindow.load(std::memory_order_acquire) || !vk.vkAcquireNextImageKHR || !semaphore) return false;
  for(u32 attempt = 0; attempt < 2; attempt++) {
    if(pendingSwapRebuild.exchange(false)) destroySwapchain();
    if(!surface) {
      if(!makeSurface()) {
        if(attempt == 1) {
          suspendForSurfaceFailure("the Vulkan renderer couldn't connect to the window: the software renderer draws instead");
          return false;
        }
        continue;
      }
    }
    if(!swapchain) {
      s32 outcome = makeSwapchain();
      if(outcome == 0) return false;
      if(outcome < 0) {
        destroySwapchain();
        if(attempt == 1) {
          suspendForSurfaceFailure("the Vulkan renderer couldn't create a swapchain: the software renderer draws instead");
          return false;
        }
        continue;
      }
    }
    if(!swapchain) return false;
    auto acquireStart = statsTimeStart();
    VkResult result = vk.vkAcquireNextImageKHR(device, swapchain, 100000000ull, semaphore, VK_NULL_HANDLE, &image);
    statsAddTime(stats.acquireNs, acquireStart);
    if(result == VK_SUCCESS) return true;
    if(result == VK_SUBOPTIMAL_KHR) {
      if(suboptimal.needsStaleQuery(8)) {
        bool stale = staleSwapchain();
        if(suboptimal.observe(stale, 8)) {
          destroySwapchain();
          if(!retireAcquireSemaphoreLocked(semaphore)) return false;
          continue;
        }
      }
      return true;
    }
    if(result == VK_ERROR_OUT_OF_DATE_KHR) {
      suboptimal.onOutOfDate();
      destroySwapchain();
      continue;
    }
    if(result == VK_ERROR_SURFACE_LOST_KHR) { destroySurface(); continue; }
    if(result == VK_ERROR_DEVICE_LOST) {
      failDevice(true, "the Vulkan device was lost: the software renderer draws from now on");
      return false;
    }
    if(attempt == 1) {
      suspendForSurfaceFailure("the Vulkan swapchain couldn't acquire an image: the software renderer draws instead");
      return false;
    }
  }
  return false;
  #else
  (void)semaphore;
  (void)image;
  return false;
  #endif
}

auto GPUVulkan::presentScan(const HwScanParams& params) -> bool {
  std::lock_guard lock(backendMutex);
  if(!canPresent()) return false;
  if(!ensureScanResources()) return false;
  #if !defined(__ANDROID__)
  //Desktop may skip presenting a duplicate display frame; Android must present every refresh so
  //the swapchain keeps a ~60 Hz cadence instead of dropping 30 FPS games to 30 presents/s, where
  //Qualcomm's penguinQueueBuffer sleeps 16-33 ms in vkQueuePresentKHR.
  const bool pendingBatch = active.open && (!active.draws.empty() || allCpuDirty || hostDirtyRowsAny());
  if(presentingActive.load(std::memory_order_acquire) && !presentPending && !pendingSwapRebuild.load() &&
     sameScanParams(params, lastPresentParams) && !pendingBatch) {
    //No new draw, upload or display state since the last present: keep the current swapchain image.
    stats.scanoutSkip++;
    stats.presentSkip++;
    return true;
  }
  #endif
  lastPresentParams.valid = false;
  const u32 slotIndex = presentFrameIndex;
  if(!waitPresentFrame(slotIndex)) { presentingActive.store(false, std::memory_order_release); return false; }
  auto& frame = presentFrames[slotIndex];
  if(!frame.command || !frame.staging.mapped || !frame.vertices.mapped) {
    presentingActive.store(false, std::memory_order_release);
    return false;
  }
  u32 imageIndex = 0;
  if(!acquireImage(frame.acquire, imageIndex)) {
    presentingActive.store(false, std::memory_order_release);
    return false;
  }
  const auto savedCpuDirtyRows = cpuDirtyRows;
  const bool savedAllCpuDirty = allCpuDirty;
  const auto savedGpuDirtyRows = gpuDirtyRows;
  const auto savedGpuDirtyPages = gpuDirtyPages;
  const auto savedStencilDirtyPages = stencilDirtyPages;
  const bool savedGpuVramDirty = gpuVramDirty.load(std::memory_order_acquire);
  bool recording = false;
  auto abortPresent = [&]() -> bool {
    if(recording) {
      vk.vkEndCommandBuffer(frame.command);
      recording = false;
    }
    vk.vkResetCommandBuffer(frame.command, 0);
    retireAcquireSemaphoreLocked(frame.acquire);
    allCpuDirty = savedAllCpuDirty;
    cpuDirtyRows = savedCpuDirtyRows;
    gpuDirtyRows = savedGpuDirtyRows;
    gpuDirtyPages = savedGpuDirtyPages;
    stencilDirtyPages = savedStencilDirtyPages;
    gpuVramDirty.store(savedGpuVramDirty, std::memory_order_release);
    presentingActive.store(false, std::memory_order_release);
    return false;
  };
  if(imageIndex >= swapImages.size()) return abortPresent();
  if(vk.vkResetCommandBuffer(frame.command, 0) != VK_SUCCESS) return abortPresent();
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(frame.command, &begin) != VK_SUCCESS) return abortPresent();
  recording = true;
  auto recordStart = statsTimeStart();
  const bool haveDraws = active.open && !active.draws.empty();
  const bool haveUploads = allCpuDirty || hostDirtyRowsAny();
  if(haveDraws || (active.open && haveUploads)) {
    //Record the pending draw batch and the present pass into one command buffer and one submit.
    if(!recordBatchLocked(frame.command, frame.vertices, frame.staging)) return abortPresent();
  } else {
    bool unpacked = false;
    if(!recordHostUploadLocked(frame.command, frame.staging, unpacked)) return abortPresent();
  }
  if(params.depth == 1 && dirtyPagesAny()) {
    if(!recordResolveAllLocked(frame.command)) return abortPresent();
  }
  emitBarrier(frame.command,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
              VK_ACCESS_SHADER_READ_BIT);
  auto passInfo = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
  passInfo.renderPass = presentPass;
  passInfo.framebuffer = swapImages[imageIndex].framebuffer;
  passInfo.renderArea = {{0, 0}, swapExtent};
  vk.vkCmdBeginRenderPass(frame.command, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
  stats.passes++;
  VkViewport viewport{0.0f, 0.0f, (f32)swapExtent.width, (f32)swapExtent.height, 0.0f, 1.0f};
  VkRect2D scissor{{0, 0}, swapExtent};
  vk.vkCmdSetViewport(frame.command, 0, 1, &viewport);
  vk.vkCmdSetScissor(frame.command, 0, 1, &scissor);
  vk.vkCmdBindPipeline(frame.command, VK_PIPELINE_BIND_POINT_GRAPHICS, presentPipeline);
  vk.vkCmdBindDescriptorSets(frame.command, VK_PIPELINE_BIND_POINT_GRAPHICS, presentLayout, 0, 1,
                             &presentSet, 0, nullptr);
  HwPresentParams geometry = buildPresentParams(params, swapExtent.width, swapExtent.height);
  GPUPresentPush push = makePresentPush(params, geometry, swapExtent.width, swapExtent.height);
  vk.vkCmdPushConstants(frame.command, presentLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
  vk.vkCmdDraw(frame.command, 3, 1, 0, 0);
  vk.vkCmdEndRenderPass(frame.command);
  if(vk.vkEndCommandBuffer(frame.command) != VK_SUCCESS) return abortPresent();
  recording = false;
  statsAddTime(stats.recordNs, recordStart);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
  submit.waitSemaphoreCount = 1;
  submit.pWaitSemaphores = &frame.acquire;
  submit.pWaitDstStageMask = waitStages;
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &frame.command;
  submit.signalSemaphoreCount = 1;
  submit.pSignalSemaphores = &frame.rendered;
  vk.vkResetFences(device, 1, &frame.fence);
  const bool statsNow = stats.enabled.load(std::memory_order_relaxed);
  auto submitStart = statsNow ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
  VkResult submitResult = vk.vkQueueSubmit(queue, 1, &submit, frame.fence);
  if(statsNow) {
    const u64 submitNs = (u64)std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now() - submitStart).count();
    stats.queueSubmitNs += submitNs;
    stats.presentSubmitNs += submitNs;
    if(submitNs > stats.maxQueueSubmitNs) stats.maxQueueSubmitNs = submitNs;
    stats.presentSubmits++;
  }
  if(submitResult != VK_SUCCESS) {
    failDevice(true, "the Vulkan queue rejected a present");
    return abortPresent();
  }
  frame.inFlight = true;
  //The submission owns the recorded batch now: commit it even if presentation errors below.
  if(active.open) {
    active = {};
    u32 completed = gpu.renderer.completedSequence.load(std::memory_order_acquire);
    if(s32(completed - gpu.renderer.flushedSequence.load(std::memory_order_acquire)) > 0) {
      gpu.renderer.flushedSequence.store(completed, std::memory_order_release);
      gpu.renderer.flushedSequence.notify_all();
    }
  }
  auto presentInfo = made<VkPresentInfoKHR>(VK_STRUCTURE_TYPE_PRESENT_INFO_KHR);
  presentInfo.waitSemaphoreCount = 1;
  presentInfo.pWaitSemaphores = &frame.rendered;
  presentInfo.swapchainCount = 1;
  presentInfo.pSwapchains = &swapchain;
  presentInfo.pImageIndices = &imageIndex;
  auto presentStart = statsNow ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
  #if defined(__ANDROID__) && defined(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)
  VkPresentTimeGOOGLE presentTime{};
  VkPresentTimesInfoGOOGLE presentTimes{};
  if(displayTimingEnabled && displayTimingActive) {
    //Raw immediate timestamp: now + 0.5 ms is a future desiredPresentTime, so Qualcomm's Penguin
    //frame pacer skips its 120 Hz queueBuffer sleep, without delaying the present to a future
    //VSync phase (the steady-deadline experiment only added latency).
    timespec ts{};
    if(clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
      u64 nowNs = (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
      presentTime.presentID = ps1NextDisplayTimingPresentId(presentTimingId);
      presentTime.desiredPresentTime = ps1DisplayTimingDesiredPresentTimeNs(nowNs, displayTimingActive);
      presentTimes = made<VkPresentTimesInfoGOOGLE>(VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE);
      presentTimes.swapchainCount = 1;
      presentTimes.pTimes = &presentTime;
      presentInfo.pNext = &presentTimes;
    }
  }
  #endif
  VkResult presentResult = vk.vkQueuePresentKHR(queue, &presentInfo);
  if(statsNow) {
    const u64 presentNs = (u64)std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now() - presentStart).count();
    stats.queuePresentNs += presentNs;
    stats.presentSubmitNs += presentNs;
    if(presentNs > stats.maxQueuePresentNs) stats.maxQueuePresentNs = presentNs;
  }
  if(presentResult == VK_ERROR_DEVICE_LOST) {
    failDevice(true, "the Vulkan device was lost: the software renderer draws from now on");
    return false;
  }
  if(presentResult == VK_ERROR_SURFACE_LOST_KHR) {
    retireAcquireSemaphoreLocked(frame.rendered);
    destroySurface();
    presentingActive.store(false, std::memory_order_release);
    return false;
  }
  if(presentResult == VK_ERROR_OUT_OF_DATE_KHR) {
    retireAcquireSemaphoreLocked(frame.rendered);
    suboptimal.onOutOfDate();
    pendingSwapRebuild.store(true, std::memory_order_release);
    presentingActive.store(false, std::memory_order_release);
    return false;
  }
  if(presentResult == VK_SUCCESS) {
    suboptimal.onSuccess();
    presentFailureCount = 0;
  } else if(presentResult == VK_SUBOPTIMAL_KHR) {
    //Turnip reports a present as suboptimal for a transform-only mismatch when the swapchain uses
    //preTransform IDENTITY; that is not a reason to remake the swapchain every frame. Only remake
    //for a real extent/format change, and bound consecutive suboptimal remakes. A transform-only
    //result latches suboptimal.transformOnly so later frames skip all surface queries.
    if(suboptimal.needsStaleQuery(8)) {
      bool stale = staleSwapchain();
      if(suboptimal.observe(stale, 8)) pendingSwapRebuild.store(true, std::memory_order_release);
    }
  } else {
    retireAcquireSemaphoreLocked(frame.rendered);
    presentingActive.store(false, std::memory_order_release);
    presentFailureCount++;
    if(presentFailureCount >= 2) {
      suspendForSurfaceFailure("the Vulkan present failed: the software renderer draws instead");
    } else {
      setPendingNotice("the Vulkan present failed");
    }
    return false;
  }
  stats.scanoutSkip++;
  presentPending = false;
  lastPresentParams = params;
  latestPresentFrame = slotIndex;
  presentFrameIndex = slotIndex ^ 1u;
  lastScanParams = params;
  lastShotValid.store(false, std::memory_order_release);
  presentingActive.store(true, std::memory_order_release);
  maybeReportStatsLocked();
  return true;
}

auto GPUVulkan::destroyPresentResourcesOnly() -> void {
  if(device) {
    waitAllPresentFrames();
    if(!lost.load() && vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
  }
  if(!retiredAcquireSemaphores.empty() && device) {
    if(!lost.load() && vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
    for(auto semaphore : retiredAcquireSemaphores) if(semaphore) vk.vkDestroySemaphore(device, semaphore, nullptr);
    retiredAcquireSemaphores.clear();
  }
  for(u32 i = 0; i < PresentFrames && device; i++) {
    auto& frame = presentFrames[i];
    if(frame.acquire) { vk.vkDestroySemaphore(device, frame.acquire, nullptr); frame.acquire = VK_NULL_HANDLE; }
    if(frame.rendered) { vk.vkDestroySemaphore(device, frame.rendered, nullptr); frame.rendered = VK_NULL_HANDLE; }
    if(frame.fence) { vk.vkDestroyFence(device, frame.fence, nullptr); frame.fence = VK_NULL_HANDLE; }
    if(frame.command && commandPool) {
      vk.vkFreeCommandBuffers(device, commandPool, 1, &frame.command);
      frame.command = VK_NULL_HANDLE;
    }
    if(frame.scanFramebuffer) { vk.vkDestroyFramebuffer(device, frame.scanFramebuffer, nullptr); frame.scanFramebuffer = VK_NULL_HANDLE; }
    if(frame.scanView) { vk.vkDestroyImageView(device, frame.scanView, nullptr); frame.scanView = VK_NULL_HANDLE; }
    if(frame.scanImage) { vk.vkDestroyImage(device, frame.scanImage, nullptr); frame.scanImage = VK_NULL_HANDLE; }
    if(frame.scanMemory) { vk.vkFreeMemory(device, frame.scanMemory, nullptr); frame.scanMemory = VK_NULL_HANDLE; }
    if(frame.staging.buffer) destroyBuffer(frame.staging);
    if(frame.vertices.buffer) destroyBuffer(frame.vertices);
    frame = {};
  }
  if(device) {
    if(presentPipeline && vk.vkDestroyPipeline) { vk.vkDestroyPipeline(device, presentPipeline, nullptr); presentPipeline = VK_NULL_HANDLE; }
    if(scanPipeline && vk.vkDestroyPipeline) { vk.vkDestroyPipeline(device, scanPipeline, nullptr); scanPipeline = VK_NULL_HANDLE; }
    if(presentPass && vk.vkDestroyRenderPass) { vk.vkDestroyRenderPass(device, presentPass, nullptr); presentPass = VK_NULL_HANDLE; }
    if(scanOutPass && vk.vkDestroyRenderPass) { vk.vkDestroyRenderPass(device, scanOutPass, nullptr); scanOutPass = VK_NULL_HANDLE; }
    if(scanVert && vk.vkDestroyShaderModule) { vk.vkDestroyShaderModule(device, scanVert, nullptr); scanVert = VK_NULL_HANDLE; }
    if(scanFrag && vk.vkDestroyShaderModule) { vk.vkDestroyShaderModule(device, scanFrag, nullptr); scanFrag = VK_NULL_HANDLE; }
    if(presentVert && vk.vkDestroyShaderModule) { vk.vkDestroyShaderModule(device, presentVert, nullptr); presentVert = VK_NULL_HANDLE; }
    if(presentFrag && vk.vkDestroyShaderModule) { vk.vkDestroyShaderModule(device, presentFrag, nullptr); presentFrag = VK_NULL_HANDLE; }
    if(scanLayout && vk.vkDestroyPipelineLayout) { vk.vkDestroyPipelineLayout(device, scanLayout, nullptr); scanLayout = VK_NULL_HANDLE; }
    if(presentLayout && vk.vkDestroyPipelineLayout) { vk.vkDestroyPipelineLayout(device, presentLayout, nullptr); presentLayout = VK_NULL_HANDLE; }
    if(scanSetLayout && vk.vkDestroyDescriptorSetLayout) { vk.vkDestroyDescriptorSetLayout(device, scanSetLayout, nullptr); scanSetLayout = VK_NULL_HANDLE; }
    if(presentSetLayout && vk.vkDestroyDescriptorSetLayout) { vk.vkDestroyDescriptorSetLayout(device, presentSetLayout, nullptr); presentSetLayout = VK_NULL_HANDLE; }
  }
  scanSet = VK_NULL_HANDLE;
  presentSet = VK_NULL_HANDLE;
  scanResourcesReady = false;
  scanOutWidth = 2812;
  scanOutHeight = 576;
  presentFrameIndex = 0;
  latestPresentFrame = 0;
}

//-------------------------------------------------------------------------------------------------------------------
//GPU-facing wrappers and resolution/device-loss handling.

auto GPUVulkan::failDevice(bool deviceLost, const char* notice) -> void {
  destroyFilterResourcesLocked();
  if(deviceLost) lost.store(true, std::memory_order_release);
  failed.store(true, std::memory_order_release);
  presentingActive.store(false, std::memory_order_release);
  if(notice && *notice) setPendingNotice(notice);
  internalScale = 1;
  hiResOwned.fill(0);
  active = {};
  presentPending = true;
  lastPresentParams.valid = false;
  destroySurface();
}

auto GPUVulkan::suspendForSurfaceFailure(const char* notice) -> void {
  if(lost.load() || failed.load()) return;
  //A surface that cannot be created or presented on is not left in a silent Vulkan-draw /
  //CPU-scanout hybrid: bring VRAM to the host once, release the window, then let the software
  //renderer draw and present it, telling the user.
  if(gpu.rendererVulkanActive()) prepareForSoftware();
  waitAllPresentFrames();
  destroySurface();
  presentingActive.store(false, std::memory_order_release);
  suspended.store(true, std::memory_order_release);
  surfaceFailed.store(false, std::memory_order_release);
  setPendingNotice(notice);
}

auto GPUVulkan::releaseHiResTargetLocked() -> void {
  if(!device || lost.load() || failed.load()) { internalScale = 1; hiResOwned.fill(0); return; }
  if(internalScale > 1) {
    if(active.open) flushLocked();
    waitAllSubmittedLocked();
    waitAllPresentFrames();
    if(!lost.load() && vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
    destroyTargets();
    if(!createTargets(1, false)) {
      setPendingNotice("the Vulkan renderer couldn't allocate its 1x target");
      failDevice(false);
      return;
    }
    if(textureFilterMode != 0 && !createFilterResourcesLocked()) {
      setPendingNotice("the Vulkan renderer couldn't allocate its filtered 1x target");
      textureFilterMode = 0;
      anisotropyCap = 1;
    }
    allCpuDirty = true;
    forceFullUpload = true;
    cpuDirtyRows.fill(0);
    gpuDirtyRows.fill(0);
    gpuDirtyPages.fill(0);
    gpuVramDirty.store(false, std::memory_order_release);
  }
  internalScale = 1;
  hiResOwned.fill(0);
}

auto GPUVulkan::setInternalResolution(u32 scale) -> bool {
  std::lock_guard lock(backendMutex);
  scale = std::clamp<u32>(scale, 1, 4);
  u32 desired = std::min(scale, std::max<u32>(1, maxInternalScale));
  desiredScale = desired;
  if(lost.load() || failed || !device) {
    internalScale = 1;
    hiResOwned.fill(0);
    return false;
  }
  bool activeVulkan = gpu.rendererRequestVulkan && !suspended.load(std::memory_order_acquire);
  if(!activeVulkan) {
    if(internalScale > 1) releaseHiResTargetLocked();
    internalScale = 1;
    hiResOwned.fill(0);
    return true;
  }
  if(active.open) flushLocked();
  if(!waitAllSubmittedLocked()) { internalScale = 1; hiResOwned.fill(0); return false; }
  waitAllPresentFrames();
  if(!lost.load() && !failed.load() && vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
  if(desired == internalScale) return true;
  //Bring host VRAM canonical with the current target before swapping targets.
  syncToHostLocked();
  allCpuDirty = true;
  forceFullUpload = true;
  cpuDirtyRows.fill(0);
  gpuDirtyRows.fill(0);
  gpuDirtyPages.fill(0);
  gpuVramDirty.store(false, std::memory_order_release);
  invalidateAllStencilDirty();
  destroyTargets();
  if(!createTargets(desired, false)) {
    setPendingNotice("the Vulkan renderer's high-resolution target couldn't be allocated: staying at 1x");
    desired = 1;
    if(!createTargets(1, false)) { failDevice(false); return false; }
  }
  internalScale = desired;
  if(textureFilterMode != 0 && !createFilterResourcesLocked()) {
    setPendingNotice("the Vulkan renderer couldn't allocate its filtered target");
    textureFilterMode = 0;
    anisotropyCap = 1;
  }
  hiResOwned.fill(0);
  allCpuDirty = true;
  forceFullUpload = true;
  cpuDirtyRows.fill(0);
  gpuDirtyRows.fill(0);
  gpuDirtyPages.fill(0);
  gpuVramDirty.store(false, std::memory_order_release);
  invalidateAllStencilDirty();
  return true;
}

auto GPUVulkan::setTextureFiltering(u32 mode, u32 aniso) -> bool {
  std::lock_guard lock(backendMutex);
  if(mode > 2) mode = 0;
  u32 cap = 1;
  if(aniso == 2 || aniso == 4 || aniso == 8 || aniso == 16) cap = aniso;
  textureFilterMode = mode;
  anisotropyCap = cap;
  if(lost.load() || failed || !device) return mode == 0;
  if(mode == 0) {
    if(filterTargetActive || colorFilterImage || colorFilterMemory || colorFilterView || fbDrawFiltered ||
       drawFilterPass || drawFilteredFrag) {
      if(active.open) flushLocked();
      if(!waitAllSubmittedLocked()) return false;
      waitAllPresentFrames();
      if(!lost.load() && !failed.load() && vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
      destroyFilterResourcesLocked();
      updateImageDescriptors();
      presentPending = true;
      lastPresentParams.valid = false;
    }
    return true;
  }
  if(filterTargetActive && colorFilterImage && fbDrawFiltered && drawFilterPass && drawFilteredFrag) {
    if(builtFilterMode == mode && builtAnisoCap == cap) {
      presentPending = true;
      lastPresentParams.valid = false;
      return true;
    }
    if(active.open) flushLocked();
    if(!waitAllSubmittedLocked()) return false;
    waitAllPresentFrames();
    if(lost.load() || failed.load()) return false;
    if(vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
    if(!rebuildFilteredActivePipelinesLocked(mode, cap)) {
      destroyFilterResourcesLocked();
      updateImageDescriptors();
      setPendingNotice("the Vulkan renderer couldn't rebuild its filtered pipelines: Nearest is used");
      textureFilterMode = 0;
      anisotropyCap = 1;
      return false;
    }
    presentPending = true;
    lastPresentParams.valid = false;
    return true;
  }
  if(active.open) flushLocked();
  if(!waitAllSubmittedLocked()) return false;
  waitAllPresentFrames();
  if(lost.load() || failed.load()) return false;
  if(vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
  if(!createFilterResourcesLocked()) {
    setPendingNotice("the Vulkan renderer couldn't allocate its filtered target: Nearest is used");
    textureFilterMode = 0;
    anisotropyCap = 1;
    return false;
  }
  presentPending = true;
  lastPresentParams.valid = false;
  return true;
}

auto GPU::setTextureFiltering(u32 mode, u32 aniso) -> bool {
  if(mode > 2) mode = 0;
  u32 cap = 1;
  if(aniso == 2 || aniso == 4 || aniso == 8 || aniso == 16) cap = aniso;
  textureFilterMode = mode;
  anisotropyCap = cap;
  if(vulkan && rendererVulkanActive()) return vulkan->setTextureFiltering(mode, cap);
  return true;
}

auto GPU::vulkanFilterTargetActive() const -> bool {
  if(!vulkan) return false;
  auto* v = const_cast<GPUVulkan*>(vulkan);
  std::lock_guard lock(v->backendMutex);
  return v->filterTargetActive && !v->lost.load() && !v->failed;
}

auto GPU::initializeVulkan() -> bool {
  if(vulkan) return true;
  if(!rendererRequestVulkan) return false;
  u32 requestedScale = std::clamp<u32>(internalScale, 1, 4);
  std::string failure;
  auto* backend = new GPUVulkan(*this);
  backend->pipelineCachePath = system.pipelineCache ? (const char*)system.pipelineCache : "";
  if(!backend->create(system.vulkanLoader, failure)) {
    {
      std::string message = "The Vulkan renderer couldn't start (" + failure + "): the software renderer draws instead";
      rendererLastNotice = message.c_str();
    }
    delete backend;
    vulkan = nullptr;
    rendererInitTried = true;
    return false;
  }
  vulkan = backend;
  rendererInitTried = true;
  if(system.rendererCheckFail || (std::getenv("PHOBOS_PS1_VULKAN_FAIL") && *std::getenv("PHOBOS_PS1_VULKAN_FAIL"))) {
    rendererLastNotice = "The Vulkan renderer's start-up check made to fail: the software renderer draws instead";
    delete backend;
    vulkan = nullptr;
    return false;
  }
  if(!vulkan->selfCheck()) {
    rendererLastNotice = "The Vulkan renderer's start-up check failed: the software renderer draws instead";
    delete backend;
    vulkan = nullptr;
    return false;
  }
  if(system.runAheadFrames > 0) vulkan->suspended.store(true);
  if(requestedScale > 1) vulkan->setInternalResolution(requestedScale);
  if(textureFilterMode != 0) vulkan->setTextureFiltering(textureFilterMode, anisotropyCap);
  system.syncHostWindow();
  return true;
}

auto GPU::shutdownVulkan() -> void {
  if(!vulkan) return;
  delete vulkan;
  vulkan = nullptr;
}

auto GPU::rendererVulkanActive() const -> bool {
  return vulkan && !vulkan->lost.load() && !vulkan->suspended.load() && !vulkan->failed;
}

auto GPU::rendererVulkanPresenting() const -> bool {
  return vulkan && vulkan->presentingActive && !vulkan->suspended.load() && !vulkan->lost.load() &&
         !pixelAccuracySetting->value();
}

auto GPU::rendererVulkanWantsWindow() const -> bool {
  if(!rendererRequestVulkan) return false;
  if(system.runAheadFrames > 0) return false;
  if(pixelAccuracySetting && pixelAccuracySetting->value()) return false;
  if(vulkan) {
    if(vulkan->suspended.load(std::memory_order_acquire) || vulkan->lost.load(std::memory_order_acquire) ||
       vulkan->failed.load(std::memory_order_acquire)) return false;
    return true;
  }
  return !rendererInitTried;
}

auto GPU::rendererVulkanOwnsWindow() const -> bool {
  return vulkan && vulkan->surfaceOwned.load(std::memory_order_acquire);
}

auto GPU::rendererVulkanPollNotice() -> string {
  if(!vulkan) return {};
  std::string text;
  {
    std::lock_guard lock(vulkan->noticeMutex);
    text = vulkan->pendingNotice;
    vulkan->pendingNotice.clear();
  }
  return text.empty() ? string{} : string{text.c_str()};
}

auto GPU::rendererVulkanLost() const -> bool {
  return vulkan && vulkan->lost.load();
}

auto GPU::rendererVulkanNotice() -> string {
  if(!vulkan) return rendererLastNotice;
  {
    std::lock_guard lock(vulkan->noticeMutex);
    if(!vulkan->pendingNotice.empty()) {
      rendererLastNotice = vulkan->pendingNotice.c_str();
      vulkan->pendingNotice.clear();
    }
  }
  return rendererLastNotice;
}

auto GPU::executeRender(Render& render) -> void {
  if(vulkan && rendererVulkanActive()) {
    if(vulkan->tryExecute(render)) return;
    if(vulkan->stats.enabled.load(std::memory_order_relaxed)) vulkan->stats.swFallbacks++;
    render.execute();
    vulkan->noteSoftwareRender();
    return;
  }
  //Software (exact), Run-Ahead, suspended or device-lost: zero Vulkan lock/atomic work in the draw hot path.
  render.execute();
}

auto GPU::vulkanHasOpenBatch() -> bool {
  if(!vulkan) return false;
  std::lock_guard lock(vulkan->backendMutex);
  return vulkan->active.open && !vulkan->lost.load() && !vulkan->failed.load();
}

auto GPU::vulkanWaitAllSubmitted() -> void {
  renderer.synchronize();
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  if(vulkan->active.open) vulkan->flushLocked();
  if(!vulkan->lost.load() && !vulkan->failed) vulkan->waitAllSubmittedLocked();
}

auto GPU::vulkanStats() const -> VulkanStats {
  VulkanStats out{};
  if(!vulkan) return out;
  auto* v = const_cast<GPUVulkan*>(vulkan);
  std::lock_guard lock(v->backendMutex);
  out.submits = v->stats.submits;
  out.renderPasses = v->stats.passes;
  out.draws = v->stats.draws;
  out.barriers = v->stats.barriers;
  out.fenceWaitUs = v->stats.fenceWaitNs / 1000;
  out.presentWaitUs = v->stats.presentWaitNs / 1000;
  out.acquireUs = v->stats.acquireNs / 1000;
  out.hostSyncs = v->stats.hostSyncs;
  out.hostSyncUs = v->stats.hostSyncNs / 1000;
  out.hostSyncKB = v->stats.hostSyncBytes / 1024;
  out.fullUploads = v->stats.fullUploads;
  out.rowUploads = v->stats.rowUploads;
  out.uploadKB = v->stats.uploadBytes / 1024;
  out.alphaFlushes = v->stats.alphaFlushes;
  out.swFallbacks = v->stats.swFallbacks;
  out.tryExecUs = v->stats.tryExecNs / 1000;
  out.recordUs = v->stats.recordNs / 1000;
  out.submitUs = v->stats.submitNs / 1000;
  out.presentSubmitUs = v->stats.presentSubmitNs / 1000;
  out.queueSubmitUs = v->stats.queueSubmitNs / 1000;
  out.queuePresentUs = v->stats.queuePresentNs / 1000;
  out.maxQueueSubmitUs = v->stats.maxQueueSubmitNs / 1000;
  out.maxQueuePresentUs = v->stats.maxQueuePresentNs / 1000;
  out.presentSubmits = v->stats.presentSubmits;
  out.syncWaitUs = v->stats.syncWaitNs / 1000;
  out.scanoutSkip = v->stats.scanoutSkip;
  out.presentSkip = v->stats.presentSkip;
  out.swapRebuilds = v->stats.swapRebuilds;
  return out;
}

auto GPU::vulkanResetStats() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  vulkan->stats.enabled.store(true, std::memory_order_relaxed);
  vulkan->stats.submits = vulkan->stats.passes = vulkan->stats.draws = vulkan->stats.barriers = 0;
  vulkan->stats.fenceWaitNs = vulkan->stats.presentWaitNs = vulkan->stats.acquireNs = 0;
  vulkan->stats.hostSyncs = vulkan->stats.hostSyncNs = vulkan->stats.hostSyncBytes = 0;
  vulkan->stats.fullUploads = vulkan->stats.rowUploads = vulkan->stats.uploadBytes = 0;
  vulkan->stats.alphaFlushes = vulkan->stats.swFallbacks = vulkan->stats.tryExecNs = 0;
  vulkan->stats.recordNs = vulkan->stats.submitNs = vulkan->stats.presentSubmitNs = vulkan->stats.syncWaitNs = 0;
  vulkan->stats.queueSubmitNs = vulkan->stats.queuePresentNs = 0;
  vulkan->stats.maxQueueSubmitNs = vulkan->stats.maxQueuePresentNs = 0;
  vulkan->stats.presentSubmits = 0;
  vulkan->stats.scanoutSkip = 0;
  vulkan->stats.presentSkip = 0;
  vulkan->stats.swapRebuilds = 0;
  vulkan->stats.windowStart = std::chrono::steady_clock::now();
}

auto GPU::vulkanDualSrcBlendActive() const -> bool {
  return vulkan && vulkan->dualSrcBlend;
}

auto GPU::vulkanPresentOffscreenPixels(std::vector<u32>& pixels, u32 extentWidth, u32 extentHeight) const -> bool {
  if(!vulkan) return false;
  auto& v = *const_cast<GPUVulkan*>(vulkan);
  return v.renderPresentOffscreen(extentWidth, extentHeight, pixels);
}

auto GPU::vulkanPresentGeometry(u32 extentWidth, u32 extentHeight) const -> VulkanPresentGeometry {
  VulkanPresentGeometry out{};
  if(!vulkan) return out;
  auto* v = const_cast<GPUVulkan*>(vulkan);
  std::lock_guard lock(v->backendMutex);
  auto params = v->buildScanParams();
  auto geometry = v->buildPresentParams(params, extentWidth, extentHeight);
  out.srcX = geometry.srcX; out.srcY = geometry.srcY;
  out.srcWidth = geometry.srcWidth; out.srcHeight = geometry.srcHeight;
  out.dstX = geometry.dstX; out.dstY = geometry.dstY;
  out.dstWidth = geometry.dstWidth; out.dstHeight = geometry.dstHeight;
  out.extentWidth = geometry.extentWidth; out.extentHeight = geometry.extentHeight;
  out.stretch = geometry.stretch;
  return out;
}

auto GPU::vulkanRunAhead(u32 frames) -> void {
  system.runAheadFrames = frames;
  if(!vulkan) return;
  if(frames > 0 && !vulkan->suspended.load(std::memory_order_acquire)) {
    renderer.synchronize();
    std::lock_guard lock(vulkan->backendMutex);
    if(!vulkan->lost.load() && !vulkan->failed) {
      if(vulkan->active.open) vulkan->flushLocked();
      if(vulkan->waitAllSubmittedLocked()) vulkan->prepareForSoftware();
    }
    vulkan->releaseHiResTargetLocked();
    vulkan->destroySurface();
    vulkan->suspended.store(true, std::memory_order_release);
    vulkan->presentingActive.store(false, std::memory_order_release);
    return;
  }
  std::lock_guard lock(vulkan->backendMutex);
  bool nowSuspended = frames > 0 || !gpu.rendererRequestVulkan;
  bool wasSuspended = vulkan->suspended.exchange(nowSuspended);
  if(wasSuspended && !nowSuspended) {
    vulkan->resumeFullSync.store(true);
    vulkan->forceFullUpload = true;
    vulkan->allCpuDirty = true;
    vulkan->invalidateAllStencilDirty();
    vulkan->cpuCachesAuthoritative = true;
    vulkan->hiResOwned.fill(0);
    vulkan->presentingActive = false;
    vulkan->presentPending = true;
    vulkan->lastPresentParams.valid = false;
    vulkanTimingClutTag4 = clutCacheTag4;
    vulkanTimingClutTag8 = clutCacheTag8;
    vulkanTimingClutResetPending.store(false, std::memory_order_relaxed);
    vulkan->workerTimingClutTag4 = clutCacheTag4;
    vulkan->workerTimingClutTag8 = clutCacheTag8;
    if(vulkan->desiredScale > 1) vulkan->setInternalResolution(vulkan->desiredScale);
    vulkan->setTextureFiltering(gpu.textureFilterMode, gpu.anisotropyCap);
  }
  if(!wasSuspended && nowSuspended) {
    vulkan->releaseHiResTargetLocked();
    vulkan->destroySurface();
    vulkan->presentingActive = false;
  }
}

auto GPU::vramSyncToHostIfDirty() -> void {
  if(!vulkan) return;
  bool open = false;
  {
    std::lock_guard lock(vulkan->backendMutex);
    open = vulkan->active.open;
  }
  if(!open && !vulkan->gpuVramDirty.load(std::memory_order_acquire)) return;
  vramSyncToHost();
}

auto GPU::vulkanCaptureCachesBeforeReset() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  vulkan->active = {};
  if(vulkan->lost.load() || vulkan->failed) {
    vulkan->gpuDirtyRows.fill(0);
    vulkan->gpuDirtyPages.fill(0);
    vulkan->gpuVramDirty.store(false, std::memory_order_release);
    vulkan->invalidateAllStencilDirty();
    return;
  }
  if(vulkan->device) vulkan->vk.vkQueueWaitIdle(vulkan->queue);
  for(auto& slot : vulkan->slots) slot.busy = false;
  vulkan->gpuDirtyRows.fill(0);
  vulkan->gpuDirtyPages.fill(0);
  vulkan->cpuDirtyRows.fill(0);
  vulkan->gpuVramDirty.store(false, std::memory_order_release);
  vulkan->invalidateAllStencilDirty();
}

auto GPU::vulkanBeforeSerialize() -> void {
  if(!vulkan) return;
  if(vulkan->suspended.load(std::memory_order_acquire)) return;
  vulkanBeforeSerializeCount++;
  renderer.synchronize();
  vramSyncToHost();
  std::lock_guard lock(vulkan->backendMutex);
  if(vulkan->lost.load() || vulkan->failed) return;
  if(vulkan->active.open && !vulkan->flushLocked()) return;
  if(!vulkan->waitAllSubmittedLocked()) return;
  vulkan->syncToHostLocked();
  if(!vulkan->cpuCachesAuthoritative) {
    vulkan->materialiseCachesLocked();
    invalidateVulkanTimingClut();
  }
}

auto GPU::vulkanAfterRestore() -> void {
  if(!vulkan) return;
  if(vulkan->suspended.load(std::memory_order_acquire)) return;
  vulkanAfterRestoreCount++;
  std::lock_guard lock(vulkan->backendMutex);
  if(vulkan->device && !vulkan->lost.load() && !vulkan->failed) vulkan->vk.vkQueueWaitIdle(vulkan->queue);
  for(auto& slot : vulkan->slots) slot.busy = false;
  vulkan->active = {};
  vulkanTimingClutTag4 = clutCacheTag4;
  vulkanTimingClutTag8 = clutCacheTag8;
  vulkanTimingClutResetPending.store(false, std::memory_order_relaxed);
  vulkan->workerTimingClutTag4 = clutCacheTag4;
  vulkan->workerTimingClutTag8 = clutCacheTag8;
  vulkan->allCpuDirty = true;
  vulkan->forceFullUpload = true;
  vulkan->cpuDirtyRows.fill(0);
  vulkan->gpuDirtyRows.fill(0);
  vulkan->gpuDirtyPages.fill(0);
  vulkan->gpuVramDirty.store(false, std::memory_order_release);
  vulkan->invalidateAllStencilDirty();
  vulkan->cpuCachesAuthoritative = true;
  vulkan->hiResOwned.fill(0);
  vulkan->presentPending = true;
  vulkan->lastPresentParams.valid = false;
}

auto GPU::vulkanPrepareFillStart(s32, s32, u32, u32) -> void {
  if(!vulkan || !rendererVulkanActive()) return;
  //gp0.cpp calls renderer.synchronizePending() immediately before this, so the worker is already
  //idle while vram.mutex is held across a dirty-upload flushLocked() (vram.mutex -> backendMutex
  //lock order without stalling active worker execution).
  std::lock_guard vramLock(vram.mutex);
  std::lock_guard lock(vulkan->backendMutex);
  if(vulkan->lost.load() || vulkan->failed) return;
  if(vulkan->allCpuDirty || vulkan->hostDirtyRowsAny()) {
    //Pending host uploads read vram2D at batch flush time; flush before stepFill()
    //mutates vram2D so earlier A0h rows (including disjoint-X/interlace-skipped rows) survive.
    if(vulkan->active.open) vulkan->flushLocked();
    else if(vulkan->ensureSlotLocked()) vulkan->flushLocked();
  }
}

auto GPU::vulkanFillFinished() -> void {
  if(!vulkan) return;
  bool complete = fill.width && fill.height && fill.written == (u64)fill.width * fill.height;
  if(!complete) {
    //Fill cancelled mid-way (GP1 reset/abort): the host mirror holds the partial fill, but prior
    //GPU-dirty rows in the touched area must be read back (and the partial progress reapplied)
    //before those rows become host-authoritative uploads.
    renderer.synchronize();
    std::lock_guard vramLock(vram.mutex);
    std::lock_guard lock(vulkan->backendMutex);
    if(!vulkan->lost.load() && !vulkan->failed) {
      u32 fullRows = fill.width ? (u32)(fill.written / fill.width) : 0;
      u32 rem = fill.width ? (u32)(fill.written % fill.width) : 0;
      u32 touchedRows = fullRows + (rem ? 1u : 0u);
      if(touchedRows) {
        auto rows = vulkan->dirtyRowsForRect(fill.x, fill.y, fill.width, touchedRows);
        if(!vulkan->readbackRowsLocked(rows, true)) return;
        applyPartialFillToHost(*this, true);
      }
    }
    u32 fullRows = fill.width ? (u32)(fill.written / fill.width) : 0;
    if(fullRows) vulkan->markHostWriteLockedRect(fill.x, fill.y, fill.width, fullRows);
    u32 rem = fill.width ? (u32)(fill.written % fill.width) : 0;
    if(rem) vulkan->markHostWriteLockedRect(fill.x, (s32)((fill.y + fullRows) & 511), rem, 1);
    vulkan->maybeReportStatsLocked();
    return;
  }
  std::lock_guard lock(vulkan->backendMutex);
  if(vulkan->lost.load() || vulkan->failed) return;
  if(rendererVulkanActive()) {
    if(!vulkan->appendFillOpLocked(fill.x, fill.y, fill.width, fill.height, fill.color, fill.restricted,
                                   fill.parity)) {
      //Fallback to host upload path if the batch could not accept the fill op.
      vulkan->markHostWriteLockedRect(fill.x, fill.y, fill.width, fill.height);
    }
    //Do not clear cpuDirtyRows here: pending GP0(A0h) host uploads on the same rows at a disjoint X
    //range (or on an interlace-skipped parity row) must still be uploaded with the batch, and
    //recordBatchLocked()/recordHostUploadLocked() runs before the fill draw in exact command order,
    //so the fill itself still wins inside its rect while disjoint uploads survive.
  } else {
    vulkan->markHostWriteLockedRect(fill.x, fill.y, fill.width, fill.height);
  }
  vulkan->maybeReportStatsLocked();
}

auto GPU::vulkanVramCopy(u16 sourceX, u16 sourceY, u16 targetX, u16 targetY, u16 width, u16 height) -> bool {
  if(!vulkan || !rendererVulkanActive()) return false;
  //Per-pixel wrap overlap check: if source and destination pixel sets intersect, keep the exact CPU
  //reference path (software's 128-pixel chunk order is observable for self-overlap).
  auto xSegments = [&](u32 start, u32 len, u32 segs[2][2]) -> u32 {
    if(len >= 1024) { segs[0][0] = 0; segs[0][1] = 1024; return 1; }
    u32 s = start & 1023u;
    if(!len) return 0;
    if(s + len <= 1024) { segs[0][0] = s; segs[0][1] = s + len; return 1; }
    segs[0][0] = s; segs[0][1] = 1024;
    segs[1][0] = 0; segs[1][1] = s + len - 1024;
    return 2;
  };
  auto ySegments = [&](u32 start, u32 len, u32 segs[2][2]) -> u32 {
    if(len >= 512) { segs[0][0] = 0; segs[0][1] = 512; return 1; }
    u32 s = start & 511u;
    if(!len) return 0;
    if(s + len <= 512) { segs[0][0] = s; segs[0][1] = s + len; return 1; }
    segs[0][0] = s; segs[0][1] = 512;
    segs[1][0] = 0; segs[1][1] = s + len - 512;
    return 2;
  };
  u32 sx[2][2], tx[2][2], sy[2][2], ty[2][2];
  u32 sxc = xSegments(sourceX, width, sx), txc = xSegments(targetX, width, tx);
  u32 syc = ySegments(sourceY, height, sy), tyc = ySegments(targetY, height, ty);
  bool overlap = false;
  for(u32 a = 0; a < sxc && !overlap; a++)
    for(u32 b = 0; b < txc && !overlap; b++) {
      u32 lo = std::max(sx[a][0], tx[b][0]), hi = std::min(sx[a][1], tx[b][1]);
      if(lo >= hi) continue;
      for(u32 c = 0; c < syc && !overlap; c++)
        for(u32 d = 0; d < tyc && !overlap; d++) {
          u32 ylo = std::max(sy[c][0], ty[d][0]), yhi = std::min(sy[c][1], ty[d][1]);
          if(ylo < yhi) overlap = true;
        }
    }
  if(overlap) return false;
  std::lock_guard lock(vulkan->backendMutex);
  if(vulkan->lost.load() || vulkan->failed || vulkan->suspended.load()) return false;
  if(!vulkan->appendCopyOpLocked(sourceX, sourceY, targetX, targetY, width, height)) return false;
  return true;
}

auto GPU::vulkanSimulateDeviceLost() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  vulkan->failDevice(true, "the Vulkan device was lost (simulated): the software renderer draws from now on");
}

auto GPU::vulkanSimulateRecordFailure() -> void {
  if(!vulkan) return;
  vulkan->testFailNextRecord.store(true, std::memory_order_release);
}

auto GPU::vulkanTestRecordFailureCount() const -> u32 {
  return vulkan ? vulkan->testRecordFailures.load(std::memory_order_acquire) : 0;
}

auto GPU::vulkanFlushWorker() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  if(vulkan->active.open) vulkan->flushLocked();
  if(vulkan->lost.load() && rendererLastNotice.size() == 0)
    rendererLastNotice = "The Vulkan renderer stopped (device lost): the software renderer draws from now on";
}

auto GPU::vulkanResumeForRenderer() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  bool nowSuspended = system.runAheadFrames > 0;
  bool wasSuspended = vulkan->suspended.exchange(nowSuspended);
  if(wasSuspended && !nowSuspended) {
    vulkan->resumeFullSync.store(true);
    vulkan->forceFullUpload = true;
    vulkan->allCpuDirty = true;
    vulkan->invalidateAllStencilDirty();
    vulkan->cpuCachesAuthoritative = true;
    vulkan->hiResOwned.fill(0);
    vulkan->presentingActive = false;
    vulkanTimingClutTag4 = clutCacheTag4;
    vulkanTimingClutTag8 = clutCacheTag8;
    vulkanTimingClutResetPending.store(false, std::memory_order_relaxed);
    vulkan->workerTimingClutTag4 = clutCacheTag4;
    vulkan->workerTimingClutTag8 = clutCacheTag8;
    if(vulkan->desiredScale > 1) vulkan->setInternalResolution(vulkan->desiredScale);
    vulkan->setTextureFiltering(gpu.textureFilterMode, gpu.anisotropyCap);
  }
  if(nowSuspended) vulkan->presentingActive.store(false, std::memory_order_release);
}

auto GPU::vulkanSuspendForSoftware() -> void {
  if(!vulkan) return;
  renderer.synchronize();
  std::lock_guard lock(vulkan->backendMutex);
  if(!vulkan->lost.load() && !vulkan->failed) {
    if(vulkan->active.open) vulkan->flushLocked();
    if(vulkan->waitAllSubmittedLocked()) vulkan->prepareForSoftware();
  }
  vulkan->releaseHiResTargetLocked();
  vulkan->destroySurface();
  vulkan->suspended.store(true, std::memory_order_release);
  vulkan->presentingActive.store(false, std::memory_order_release);
}

auto GPU::vulkanSetWindow(void* window, u64 generation) -> void {
  if(vulkan) vulkan->window(window, generation);
}

auto GPU::vulkanPipelineCacheLoadedBytes() const -> u64 {
  return vulkan ? vulkan->pipelineCacheLoadedBytes : 0;
}

auto GPU::vulkanSettle() -> void {
  if(!vulkan) return;
  renderer.synchronize();
  vulkan->settleForShot();
}

auto GPU::vulkanShot(std::vector<u32>& pixels, u32& width, u32& height) -> bool {
  if(!vulkan) return false;
  return vulkan->shotPixels(pixels, width, height);
}

auto GPU::vulkanSetInternalResolution(u32 scale) -> void {
  scale = std::clamp<u32>(scale, 1, 4);
  internalScale = scale;
  if(vulkan) vulkan->setInternalResolution(scale);
}

auto GPU::vulkanInternalScale() const -> u32 {
  if(!vulkan || vulkan->lost.load() || vulkan->failed) return 1;
  return vulkan->internalScale;
}

auto GPU::vulkanMaxInternalScale() const -> u32 {
  return vulkan ? vulkan->maxInternalScale : 1;
}

auto GPU::vulkanScanoutExtent(u32& width, u32& height) const -> void {
  if(!vulkan) { width = 2812; height = 576; return; }
  auto* v = const_cast<GPUVulkan*>(vulkan);
  std::lock_guard lock(v->backendMutex);
  width = v->scanOutWidth;
  height = v->scanOutHeight;
}

auto GPU::vulkanHiResOwnedAny() const -> bool {
  if(!vulkan) return false;
  auto* v = const_cast<GPUVulkan*>(vulkan);
  std::lock_guard lock(v->backendMutex);
  for(u64 bits : v->hiResOwned) if(bits) return true;
  return false;
}

auto GPU::vulkanHiResOwnedCount() const -> u32 {
  if(!vulkan) return 0;
  auto* v = const_cast<GPUVulkan*>(vulkan);
  std::lock_guard lock(v->backendMutex);
  u32 count = 0;
  for(u64 bits : v->hiResOwned) count += (u32)__builtin_popcountll(bits);
  return count;
}

auto GPU::vulkanHiResTargetActive() const -> bool {
  if(!vulkan) return false;
  auto* v = const_cast<GPUVulkan*>(vulkan);
  std::lock_guard lock(v->backendMutex);
  return v->colorImage != VK_NULL_HANDLE && v->internalScale > 1;
}

auto GPU::vulkanMaxInternalScaleForLimits(u32 maxImageDim2D, u32 maxFbWidth, u32 maxFbHeight,
                                          u32 maxViewportWidth, u32 maxViewportHeight) const -> u32 {
  return ps1MaxInternalScaleForLimits(maxImageDim2D, maxFbWidth, maxFbHeight, maxViewportWidth, maxViewportHeight);
}

auto GPU::vulkanSimulateScanExtentFailure() -> void {
  if(!vulkan) return;
  auto* v = const_cast<GPUVulkan*>(vulkan);
  std::lock_guard lock(v->backendMutex);
  v->testFailNextScanExtent.store(true, std::memory_order_release);
}

auto GPU::vulkanReadHiResPixels(std::vector<u32>& pixels) const -> bool {
  if(!vulkan) return false;
  auto& v = *const_cast<GPUVulkan*>(vulkan);
  std::lock_guard lock(v.backendMutex);
  if(v.lost.load() || v.failed || !v.colorImage || !v.device || v.internalScale < 2) return false;
  if(v.active.open && !v.flushLocked()) return false;
  if(!v.waitAllSubmittedLocked()) return false;
  u32 width = v.colorWidth, height = v.colorHeight;
  VkDeviceSize bytes = (VkDeviceSize)width * height * 4ull;
  GPUVulkan::Buffer temp{};
  if(!v.createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, true, temp)) return false;
  if(v.vk.vkResetCommandBuffer(v.transferCommand, 0) != VK_SUCCESS) { v.destroyBuffer(temp); return false; }
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(v.vk.vkBeginCommandBuffer(v.transferCommand, &begin) != VK_SUCCESS) { v.destroyBuffer(temp); return false; }
  bool unpacked = false;
  if(!v.recordHostUploadLocked(v.transferCommand, v.slots[0].upload, unpacked)) {
    v.vk.vkEndCommandBuffer(v.transferCommand);
    v.destroyBuffer(temp);
    return false;
  }
  v.emitBarrier(v.transferCommand,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {width, height, 1};
  v.vk.vkCmdCopyImageToBuffer(v.transferCommand, v.colorImage, VK_IMAGE_LAYOUT_GENERAL, temp.buffer, 1, &copy);
  v.vk.vkEndCommandBuffer(v.transferCommand);
  v.vk.vkResetFences(v.device, 1, &v.transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &v.transferCommand;
  if(v.vk.vkQueueSubmit(v.queue, 1, &submit, v.transferFence) != VK_SUCCESS) {
    v.destroyBuffer(temp);
    return false;
  }
  if(v.vk.vkWaitForFences(v.device, 1, &v.transferFence, VK_TRUE, 5000000000ull) != VK_SUCCESS) {
    v.destroyBuffer(temp);
    return false;
  }
  v.vk.vkResetFences(v.device, 1, &v.transferFence);
  v.invalidateBuffer(temp, 0, bytes);
  const u8* source = temp.mapped;
  pixels.resize((size_t)width * height);
  for(size_t i = 0; i < (size_t)width * height; i++) {
    float r = source[i * 4 + 0] / 255.0f, g = source[i * 4 + 1] / 255.0f;
    float b = source[i * 4 + 2] / 255.0f, a = source[i * 4 + 3] / 255.0f;
    int r5 = std::clamp((int)std::floor(r * 31.0f + 0.2f), 0, 31);
    int g5 = std::clamp((int)std::floor(g * 31.0f + 0.2f), 0, 31);
    int b5 = std::clamp((int)std::floor(b * 31.0f + 0.2f), 0, 31);
    u32 word = (u32)r5 | ((u32)g5 << 5) | ((u32)b5 << 10) | (a > 0.5f ? 0x8000u : 0u);
    pixels[i] = word;
  }
  v.destroyBuffer(temp);
  return true;
}

auto GPU::vulkanReadFilterPixels(std::vector<u32>& pixels) const -> bool {
  if(!vulkan) return false;
  auto& v = *const_cast<GPUVulkan*>(vulkan);
  std::lock_guard lock(v.backendMutex);
  if(v.lost.load() || v.failed || !v.colorImage || !v.device) return false;
  if(v.active.open && !v.flushLocked()) return false;
  if(!v.waitAllSubmittedLocked()) return false;
  VkImage source = (v.filterTargetActive && v.colorFilterImage) ? v.colorFilterImage : v.colorImage;
  u32 width = v.colorWidth, height = v.colorHeight;
  VkDeviceSize bytes = (VkDeviceSize)width * height * 4ull;
  GPUVulkan::Buffer temp{};
  if(!v.createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, true, temp)) return false;
  if(v.vk.vkResetCommandBuffer(v.transferCommand, 0) != VK_SUCCESS) { v.destroyBuffer(temp); return false; }
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(v.vk.vkBeginCommandBuffer(v.transferCommand, &begin) != VK_SUCCESS) { v.destroyBuffer(temp); return false; }
  bool unpacked = false;
  if(!v.recordHostUploadLocked(v.transferCommand, v.slots[0].upload, unpacked)) {
    v.vk.vkEndCommandBuffer(v.transferCommand);
    v.destroyBuffer(temp);
    return false;
  }
  v.emitBarrier(v.transferCommand,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {width, height, 1};
  v.vk.vkCmdCopyImageToBuffer(v.transferCommand, source, VK_IMAGE_LAYOUT_GENERAL, temp.buffer, 1, &copy);
  v.vk.vkEndCommandBuffer(v.transferCommand);
  v.vk.vkResetFences(v.device, 1, &v.transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &v.transferCommand;
  if(v.vk.vkQueueSubmit(v.queue, 1, &submit, v.transferFence) != VK_SUCCESS) {
    v.destroyBuffer(temp);
    return false;
  }
  if(v.vk.vkWaitForFences(v.device, 1, &v.transferFence, VK_TRUE, 5000000000ull) != VK_SUCCESS) {
    v.destroyBuffer(temp);
    return false;
  }
  v.vk.vkResetFences(v.device, 1, &v.transferFence);
  v.invalidateBuffer(temp, 0, bytes);
  const u8* src = temp.mapped;
  pixels.resize((size_t)width * height);
  for(size_t i = 0; i < pixels.size(); i++) {
    pixels[i] = (u32)src[i * 4 + 0] | ((u32)src[i * 4 + 1] << 8) |
                ((u32)src[i * 4 + 2] << 16) | ((u32)src[i * 4 + 3] << 24);
  }
  v.destroyBuffer(temp);
  return true;
}

auto GPU::vramSyncToHost() -> void {
  if(!vulkan) return;
  renderer.synchronize();
  std::lock_guard lock(vram.mutex);
  vramSyncToHostLocked();
}

auto GPU::vramSyncToHostLocked() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  if(vulkan->active.open) {
    if(!vulkan->flushLocked()) return;
  }
  if(vulkan->lost.load() || vulkan->failed.load()) return;
  vulkan->syncToHostLocked();
}

auto GPU::vramHostPrepareWrite() -> void {
  renderer.synchronize();
  std::lock_guard lock(vram.mutex);
  if(!vulkan) return;
  std::lock_guard backendLock(vulkan->backendMutex);
  if(vulkan->active.open) vulkan->flushLocked();
  if(vulkan->lost.load() || vulkan->failed) return;
  if(!vulkan->waitAllSubmittedLocked()) return;
  vulkan->syncToHostLocked();
  if(!vulkan->cpuCachesAuthoritative) {
    vulkan->materialiseCachesLocked();
    invalidateVulkanTimingClut();
  }
}

auto GPU::vramHostPrepareWrite(s32 x, s32 y, u32 width, u32 height) -> bool {
  if(!width || !height) return true;
  renderer.synchronize();
  if(!vulkan) return true;
  std::lock_guard lock(vram.mutex);
  std::lock_guard backendLock(vulkan->backendMutex);
  if(vulkan->active.open) vulkan->flushLocked();
  if(vulkan->lost.load() || vulkan->failed) return false;
  auto rows = vulkan->dirtyRowsForRect(x, y, width, height);
  bool intersects = false;
  for(u32 i = 0; i < 8; i++) intersects |= (rows[i] & vulkan->gpuDirtyRows[i]) != 0;
  if(intersects && !vulkan->readbackRowsLocked(rows, true)) return false;
  vulkan->maybeReportStatsLocked();
  return true;
}

auto GPU::vramHostModified() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  vulkan->hiResOwned.fill(0);
  vulkan->gpuDirtyRows.fill(0);
  vulkan->gpuDirtyPages.fill(0);
  vulkan->gpuVramDirty.store(false, std::memory_order_release);
  vulkan->cpuDirtyRows.fill(0);
  vulkan->noteHostWriteLocked();
  gpu.invalidateCache();
  invalidateVulkanTimingClut();
  vulkan->invalidateWorkerTimingClut();
  vulkan->cpuCachesAuthoritative = false;
}

auto GPU::vramHostModifiedRect(s32 x, s32 y, u32 width, u32 height) -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  vulkan->markHostWriteLockedRect(x, y, width, height);
  gpu.invalidateCache();
  invalidateVulkanTimingClut();
  vulkan->invalidateWorkerTimingClut();
  vulkan->cpuCachesAuthoritative = false;
}

auto GPU::vulkanMaterialiseCachesLocked() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  if(vulkan->cpuCachesAuthoritative) return;
  if(vulkan->lost.load() || vulkan->failed) return;
  if(vulkan->active.open) vulkan->flushLocked();
  if(!vulkan->waitAllSubmittedLocked()) return;
  vulkan->syncToHostLocked();
  vulkan->materialiseCachesLocked();
  invalidateVulkanTimingClut();
}

auto GPU::vulkanNoteHostStateDirty() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  vulkan->noteHostWriteLocked();
  gpu.invalidateCache();
  invalidateVulkanTimingClut();
  vulkan->invalidateWorkerTimingClut();
  vulkan->cpuCachesAuthoritative = false;
}

auto GPU::vulkanBeginCapture() -> void {}
auto GPU::vulkanBeginGroup() -> void {}
auto GPU::vulkanCaptureSpan(u32, s32, s32, s32, s32, s32, s32, s32, s32, s32, s32, s32, s32, s32) -> void {}
auto GPU::vulkanCaptureHiSpan(u32, s32, s32, s32, s32, s32, s32, s32, s32, s32, s32, s32, s32, s32) -> void {}
auto GPU::vulkanCaptureFail() -> void {}

auto GPU::vulkanCanPresent() const -> bool {
  return vulkan && vulkan->canPresent();
}

auto GPU::vulkanPresentSynchronize() -> void {
  if(!vulkan) return;
  auto start = vulkan->statsTimeStart();
  renderer.synchronizePending();
  vulkan->statsAddTime(vulkan->stats.syncWaitNs, start);
}

auto GPU::vulkanPresentScanoutFrame() -> bool {
  if(!vulkan) return false;
  auto params = vulkan->buildScanParams();
  bool ok = vulkan->presentScan(params);
  if(!ok && !vulkan->suspended.load()) vulkan->presentingActive = false;
  return ok;
}

auto GPU::vulkanRenderScanoutOffscreen() -> bool {
  if(!vulkan) return false;
  renderer.synchronize();
  auto params = vulkan->buildScanParams();
  return vulkan->renderScanOffscreen(params);
}

auto GPU::vulkanClearScanout(u32 rawColor) -> bool {
  return vulkan && vulkan->clearScanImage(rawColor);
}

auto GPU::vulkanReadScanoutPixels(std::vector<u32>& pixels) -> bool {
  if(!vulkan) return false;
  return vulkan->readScanPixels(pixels);
}
