//Opt-in 1x byte-exact Vulkan renderer for the PlayStation GPU (Task 64 Tier 2 Phase 2a).
//
//The software renderer stays the exact reference and changes nothing in its maths. The Vulkan backend draws the
//same `GPU::Render` commands on the GPU: the CPU keeps the exact geometry, clipping, edge stepping and span setup
//(renderer.cpp feeds span records through GPU::vulkanCaptureSpan), while the fragment shader (shaders/draw.frag)
//performs the exact integer per-pixel PS1 work: Gouraud fixed-point interpolation, texture fetch through a shadow
//of software's texture cache and CLUT cache, texture window/error mask, modulate/raw, dithering, semi-transparency
//modes 0-3 and mask bits. VRAM is one 32-bit word per 16-bit pixel in a device-local storage buffer (R/W), so no
//optional 16-bit storage extensions are needed and neighbouring pixels never share a word.
//
//Dirty row tracking mirrors host VRAM <-> GPU device VRAM lazily: CPU writes upload before the next GPU use
//(and CPU code that reads VRAM synchronises it first); save-state serialization syncs VRAM and materialises the
//software cache shadow so the serialized wire format is byte-identical to Software mode and carries no Vulkan state.
//
//Draws that read their own destination (render-to-texture self overlap), or whose sequential texture-cache hits
//depend on stale cached entries that could be evicted mid-draw, or that run while a CPU fill is active, fall back to
//the software renderer for that primitive after materialising GPU state; all other primitives run on the GPU.
//
//This module has its own Vulkan function table and lifecycle (VK_NO_PROTOTYPES; nothing through volk or another
//core's globals). It mirrors the PSP core's proven backend (ares/psp/ge/gpu/vulkan.cpp) for loader/device selection,
//fallback, and direct ANativeWindow swapchain presentation.



//-------------------------------------------------------------------------------------------------------------------
//Draw data structures shared with renderer.cpp (renderer.cpp captures spans into GPU::RenderSpan records).

struct GPUSpan {
  s32 x = 0, y = 0, width = 0;
  s32 drx = 0, dgx = 0, dbx = 0;
  s32 dux = 0, dvx = 0;
  s32 rPoint = 0, gPoint = 0, bPoint = 0;
  s32 uPoint = 0, vPoint = 0;
};
static_assert(sizeof(GPUSpan) == 52);

struct GPUDrawPush {
  u32 flags = 0;
  u32 dithering = 0;
  u32 semi = 0;
  u32 textureDepth = 0;
  u32 pageBaseX = 0;
  u32 pageBaseY = 0;
  u32 paletteX = 0;
  u32 paletteY = 0;
  u32 texelMaskX = 0;
  u32 texelMaskY = 0;
  u32 texelOffsetX = 0;
  u32 texelOffsetY = 0;
  u32 texelErrorMask = 0;
  u32 flatColor = 0;
  u32 checkMask = 0;
  u32 forceMask = 0;
  u32 counterSlot = 0;
  u32 hiScale = 1;
  u32 metaOffset = 0;
};
static_assert(sizeof(GPUDrawPush) == 76);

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
  u32 srcX = 0, srcY = 0, srcWidth = 0, srcHeight = 0, extentWidth = 0, extentHeight = 0;
  u32 stretch = 0;
};
static_assert(sizeof(GPUPresentPush) == 28);

struct GPUCachePush {
  u32 metaOffset = 0;
  u32 updateTexture = 0;
  u32 updateClut = 0;
  u32 clutCount = 0;
  u32 paletteX = 0;
  u32 paletteY = 0;
  u32 keepData = 0;
};
static_assert(sizeof(GPUCachePush) == 28);

//-------------------------------------------------------------------------------------------------------------------
//Function table (VK_NO_PROTOTYPES: every entry comes from the host's or the system loader's vkGetInstanceProcAddr).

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
  F(vkCreateGraphicsPipelines) F(vkDestroyPipeline) F(vkCreatePipelineCache) F(vkDestroyPipelineCache) \
  F(vkCreateCommandPool) F(vkDestroyCommandPool) F(vkAllocateCommandBuffers) F(vkFreeCommandBuffers) \
  F(vkResetCommandBuffer) F(vkBeginCommandBuffer) F(vkEndCommandBuffer) F(vkCreateFence) \
  F(vkDestroyFence) F(vkWaitForFences) F(vkResetFences) F(vkQueueSubmit) F(vkCmdPipelineBarrier) \
  F(vkCmdCopyBuffer) F(vkCmdCopyBufferToImage) F(vkCmdCopyImageToBuffer) F(vkCmdCopyImage) \
  F(vkCmdBeginRenderPass) F(vkCmdEndRenderPass) F(vkCmdBindPipeline) F(vkCmdBindDescriptorSets) \
  F(vkCmdSetViewport) F(vkCmdSetScissor) F(vkCmdPushConstants) F(vkCmdDraw) F(vkCmdBlitImage) \
  F(vkCmdBindIndexBuffer) F(vkCmdDrawIndexed) F(vkCmdClearAttachments) F(vkCmdClearColorImage) \
  F(vkCreateSemaphore) F(vkDestroySemaphore)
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
  // PAL 480i interlaced scanout reaches 576*N rows (2*288*N), larger than the 512*N VRAM target.
  if(maxImageDim2D) limit = std::min(limit, maxImageDim2D / 576);
  if(maxFbHeight) limit = std::min(limit, maxFbHeight / 576);
  if(maxViewportHeight) limit = std::min(limit, maxViewportHeight / 576);
  return limit >= 2 ? limit : 1;
}

struct GPUVulkan {
  struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    u8* mapped = nullptr;
    VkDeviceSize size = 0;
    bool coherent = true;
  };
  struct Slot {
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool busy = false;
    Buffer staging;
    Buffer spans;
    Buffer meta;
    Buffer counters;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkDescriptorSet hiSet = VK_NULL_HANDLE;
    //pending textureBlendPixels records for sequences in this batch
    std::vector<std::pair<u32, u32>> pendingBlend;  //(sequence, counterSlot)
    bool hasPendingBlend = false;
  };
  struct Op {
    enum class Kind : u8 { Draw, Cache, HiDraw, HiPrepare };
    Kind kind = Kind::Draw;
    u32 firstSpan = 0;
    u32 spanCount = 0;
    GPUDrawPush draw{};
    GPUCachePush cache{};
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
  bool selfCheckPassed = false;
  std::atomic<bool> failed{false};
  std::atomic<bool> lost{false};
  std::atomic<bool> suspended{false};
  std::string error;
  std::string pendingNotice;
  bool runningOnCPU = false;

  //Persistent device buffers.
  Buffer vramDev;       //512*1024 u32 words (2 MiB)
  Buffer stateDev;      //cacheTags[256], cacheData[1024], clutData[256] (1536 u32)
  Buffer readback;      //host-visible 2 MiB + state readback
  Buffer transfer;      //host-visible transfer staging for sync/present
  VkImage dummyColor = VK_NULL_HANDLE;
  VkDeviceMemory dummyColorMemory = VK_NULL_HANDLE;
  VkImageView dummyColorView = VK_NULL_HANDLE;
  VkRenderPass renderPass = VK_NULL_HANDLE;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
  VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
  VkPipelineLayout drawLayout = VK_NULL_HANDLE;
  VkPipelineLayout cacheLayout = VK_NULL_HANDLE;
  VkPipelineLayout hiLayout = VK_NULL_HANDLE;
  VkPipeline drawPipeline = VK_NULL_HANDLE;
  VkPipeline cachePipeline = VK_NULL_HANDLE;
  VkPipeline hiPipeline = VK_NULL_HANDLE;
  VkPipeline preparePipeline = VK_NULL_HANDLE;
  VkShaderModule drawVert = VK_NULL_HANDLE, drawFrag = VK_NULL_HANDLE;
  VkShaderModule cacheVert = VK_NULL_HANDLE, cacheFrag = VK_NULL_HANDLE;
  VkShaderModule hiVert = VK_NULL_HANDLE, hiFrag = VK_NULL_HANDLE;
  VkShaderModule prepareVert = VK_NULL_HANDLE, prepareFrag = VK_NULL_HANDLE;
  VkDescriptorSetLayout hiSetLayout = VK_NULL_HANDLE;
  VkRenderPass hiResPass = VK_NULL_HANDLE;
  VkFormat hiColorFormat = VK_FORMAT_R8_UNORM;
  VkCommandPool commandPool = VK_NULL_HANDLE;
  VkCommandBuffer transferCommand = VK_NULL_HANDLE;
  VkFence transferFence = VK_NULL_HANDLE;
  static constexpr u32 Slots = 2;
  Slot slots[Slots];
  u32 activeSlot = ~0u;

  //Active batch CPU recording.
  struct ActiveBatch {
    bool open = false;
    Slot* slot = nullptr;
    std::vector<GPUSpan> spans;
    std::vector<u32> meta;
    u32 metaUsed = 0;
    std::vector<Op> ops;
    //full cache snapshot to upload with this batch (from CPU state when needed)
    bool uploadState = false;
    std::array<u32, 1536> stateSnapshot{};
    std::array<u32, 256> stateTags{};
  } active;

  //CPU mirror of GPU cache shadow state.
  std::array<u32, 256> gpuKnownTags{};
  std::array<bool, 256> gpuKnownValid{};
  std::array<bool, 256> entryStale{};
  bool gpuCacheShadowValid = false;
  bool hostStateFresh = true;     //CPU mirror/caches match GPU state (no pending GPU draws)
  bool gpuDiverged = false;       //GPU has state software hasn't materialised
  bool stateSnapshotPending = true;  //next GPU op must snapshot CPU caches into stateDev
  bool forceFullUpload = true;    //next GPU op must upload full CPU VRAM/state (after power/software)
  bool captureFailed = false;
  bool hiCaptureFailed = false;
  bool cpuCachesAuthoritative = false;
  std::vector<GPUSpan> captureSpans;
  std::vector<u32> captureGroups;
  std::vector<GPUSpan> captureHiSpans;
  std::vector<u32> captureHiGroups;
  std::array<u64, 4> hiResOwned{};  //256 64x32 tiles over 1024x512 1x VRAM
  u32 internalScale = 1;
  u32 desiredScale = 1;
  u32 maxInternalScale = 1;
  std::atomic<bool> testFailNextScanExtent{false};
  u32 maxImageDim2D = 0, maxFramebufferWidth = 0, maxFramebufferHeight = 0;
  u32 maxViewportW = 0, maxViewportH = 0;
  //High-resolution colour target (only allocated while internalScale>1).
  VkImage hiResImage = VK_NULL_HANDLE;
  VkDeviceMemory hiResImageMemory = VK_NULL_HANDLE;
  VkImageView hiResImageView = VK_NULL_HANDLE;
  VkImage hiDummyColor = VK_NULL_HANDLE;
  VkDeviceMemory hiDummyColorMemory = VK_NULL_HANDLE;
  VkImageView hiDummyColorView = VK_NULL_HANDLE;
  VkFramebuffer hiFramebuffer = VK_NULL_HANDLE;
  u32 hiExtentWidth = 0, hiExtentHeight = 0;
  VkImage placeholderImage = VK_NULL_HANDLE;
  VkDeviceMemory placeholderMemory = VK_NULL_HANDLE;
  VkImageView placeholderView = VK_NULL_HANDLE;
  //VRAM dirty tracking.
  std::array<u64, 8> cpuDirtyRows{};  //host -> device
  std::array<u64, 8> gpuDirtyRows{};  //device -> host
  bool allCpuDirty = false;

  //Run-Ahead gate / renderer availability.
  std::atomic<bool> gpuVramDirty{false};
  std::atomic<bool> resumeFullSync{false};
  std::atomic<bool> resetPending{false};

  //Synchronisation: backendMutex serialises GPU queue/staging/slot access; vramMutex is caller-owned for CPU mirror.
  std::recursive_mutex backendMutex;
  std::vector<std::pair<u32, u32>> completedBlend;  //collected counter values keyed by sequence

  //Window / swapchain state (filled in by present code).
  std::atomic<void*> nativeWindow{nullptr};   //ANativeWindow* on Android (owned reference)
  std::atomic<bool> presentingActive{false};
  std::atomic<bool> surfaceFailed{false};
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
    VkSemaphore rendered = VK_NULL_HANDLE;
  };
  std::vector<SwapImage> swapImages;
  //Offscreen GPU scanout target (screen-sized, e.g. 2812x576 or the view's size) and pipelines.
  VkFormat scanFormat = VK_FORMAT_UNDEFINED;
  VkImage scanImage = VK_NULL_HANDLE;
  VkDeviceMemory scanImageMemory = VK_NULL_HANDLE;
  VkImageView scanImageView = VK_NULL_HANDLE;
  VkFramebuffer scanFramebuffer = VK_NULL_HANDLE;
  u32 scanOutWidth = 2812, scanOutHeight = 576;
  VkRenderPass scanOutPass = VK_NULL_HANDLE;    //scan shader writes scanImage
  VkRenderPass presentPass = VK_NULL_HANDLE;    //present shader samples scanImage into swapchain
  VkDescriptorSetLayout presentSetLayout = VK_NULL_HANDLE;
  VkPipelineLayout scanLayout = VK_NULL_HANDLE;
  VkPipelineLayout presentLayout = VK_NULL_HANDLE;
  VkPipeline scanPipeline = VK_NULL_HANDLE;
  VkPipeline presentPipeline = VK_NULL_HANDLE;
  VkShaderModule scanVert = VK_NULL_HANDLE, scanFrag = VK_NULL_HANDLE, presentVert = VK_NULL_HANDLE,
    presentFrag = VK_NULL_HANDLE;
  VkSampler scanSampler = VK_NULL_HANDLE;
  VkDescriptorSet presentSet = VK_NULL_HANDLE;
  //Pending GPU scanout parameters latched from Scanout::queue().
  struct ScanParams {
    bool valid = false;
    u32 depth = 0;
    u32 dotclock = 10;
    u32 rangeY1 = 16, rangeY2 = 256;
    bool interlace = false, interleaved = false, pal = false, disabled = true;
    u32 rangeX1 = 0, rangeX2 = 0;
    u32 divider = 10;
    u32 startX = 0, startY = 0;
    bool field = false, displayField = false;
    bool compact = false;
    u32 compactDivider = 0;
    u32 viewWidth = 0, viewHeight = 0, viewportX = 0, viewportY = 0;
    u32 activeWidth = 0, activeHeight = 0;
    u32 activeX1 = 488, activeX2 = 3288, activeY1 = 16, activeY2 = 256;
    u32 viewX1 = 488, viewX2 = 3288, viewY1 = 16, viewY2 = 256;
    u32 hiScale = 1;
    u32 hiOutWidth = 0, hiOutHeight = 0;
  } scanParams;
  std::atomic<bool> lastShotValid{false};
  u32 lastShotWidth = 0, lastShotHeight = 0;
  std::vector<u32> lastShotPixels;  //PNG-ready RGBA bytes in u32 (memory R,G,B,A)
  std::atomic<bool> scanUnsupported{false};
  bool scanResourcesReady = false;
  Buffer scanStaging;
  VkDescriptorSetLayout scanSetLayout = VK_NULL_HANDLE;
  VkDescriptorSet scanSet = VK_NULL_HANDLE;
  VkCommandBuffer presentCommand = VK_NULL_HANDLE;
  VkFence presentFence = VK_NULL_HANDLE;
  VkSemaphore acquireSemaphore = VK_NULL_HANDLE;
  std::vector<VkSemaphore> retiredAcquireSemaphores;
  bool presentFenceInFlight = false;
  std::atomic<bool> pendingSwapRebuild{false};
  ScanParams lastScanParams;
  static constexpr VkDeviceSize VramBytes = 1024u * 512u * 4u;
  static constexpr VkDeviceSize StateBytes = 1536u * 4u;
  static constexpr VkDeviceSize SpansBytes = 4u * 1024u * 1024u;
  static constexpr VkDeviceSize MetaBytes = 1u * 1024u * 1024u;
  static constexpr VkDeviceSize StagingBytes = 8u * 1024u * 1024u;
  static constexpr VkDeviceSize TransferBytes = VramBytes + 8u * 1024u;

  explicit GPUVulkan(GPU& gpu) : gpu(gpu) {}
  ~GPUVulkan() { destroy(); }

  auto create(void* getInstanceProcAddr, std::string& errorOut) -> bool;
  auto destroy() -> void;
  auto selfCheck() -> bool;
  auto resetFromCpu() -> void;
  auto prepareForSoftware() -> void;
  auto noteSoftwareRender() -> void;
  std::atomic<bool> testFailNextRecord{false};
  std::atomic<u32> testRecordFailures{0};
  auto noteHostWriteLocked() -> void;
  auto markHostWrite() -> void;
  auto markHostWriteLocked() -> void;
  auto syncToHostLocked() -> void;
  auto syncToHost() -> void;
  auto materialiseCachesLocked() -> void;
  auto collectBlend(u32 sequence) -> u32;

  //Draw path.
  auto tryExecute(GPU::Render& render) -> bool;
  auto recordDraw(GPU::Render& render, const GPUDrawPush& push,
                  const std::vector<GPUSpan>& groups, const std::vector<u32>& groupOffsets) -> bool;
  auto ensureSlotLocked() -> bool;
  auto flushLocked() -> bool;
  auto waitSlotLocked(Slot& slot) -> bool;
  auto reapSlotLocked(Slot& slot) -> void;
  auto emitBarrier(VkCommandBuffer command) -> void;
  auto createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible, bool hostCoherent,
                    Buffer& out) -> bool;
  auto destroyBuffer(Buffer& buffer) -> void;
  auto mapBuffer(Buffer& buffer) -> bool;
  auto flushBuffer(Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) -> void;
  auto invalidateBuffer(Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) -> void;
  auto appendCacheClutOnlyLocked(u32 clutCount, u32 paletteX, u32 paletteY) -> bool;
  auto waitAllSubmittedLocked() -> bool;
  auto appendCacheUpdateLocked(const std::array<u32, 256>& newTags,
                               const std::array<u32, 8>& dirtyMask, bool updateClut,
                               u32 clutCount, u32 paletteX, u32 paletteY, bool keepData = false) -> bool;
  auto appendStateUploadLocked() -> bool;
  auto readbackGpuVramLocked(const std::array<u64, 8>& rows) -> bool;

  //Presentation / scanout (vulkan_scanout.cpp or below).
  auto createPresentResources() -> bool;
  auto setInternalResolution(u32 scale) -> bool;
  auto releaseHiResTargetLocked() -> void;
  auto failDevice(bool deviceLost, const char* notice = nullptr) -> void;
  auto ensureHiTarget(u32 scale) -> bool;
  auto destroyHiTarget() -> void;
  auto updateHiResDescriptors() -> void;
  auto invalidateHiResRect(s32 x, s32 y, u32 width, u32 height) -> void;
  auto ensureScanExtent(u32 width, u32 height) -> bool;
  auto destroySwapchain() -> void;
  auto destroyPresentResourcesOnly() -> void;
  auto destroySurface() -> void;
  auto makeSurface() -> bool;
  auto makeSwapchain() -> s32;
  auto staleSwapchain() -> bool;
  auto acquireImage(u32& image) -> bool;
  auto retireAcquireSemaphoreLocked() -> bool;
  auto presentScan(const ScanParams& params) -> bool;
  auto encodeScanout(VkCommandBuffer command, const ScanParams& params) -> bool;
  auto readShot() -> bool;
  auto ensureScanResources() -> bool;
  auto buildScanParams() -> ScanParams;
  auto encodeScanPass(VkCommandBuffer command, const ScanParams& params) -> void;
  auto renderScanOffscreen(const ScanParams& params) -> bool;
  auto clearScanImage(u32 rawColor) -> bool;
  auto readScanPixels(std::vector<u32>& pixels) -> bool;
  auto uploadDirtyVramToDeviceLocked(VkCommandBuffer command, VkDeviceSize& stagingBytes) -> bool;
  auto settleForShot() -> void;
  auto shotPixels(std::vector<u32>& pixels, u32& width, u32& height) -> bool;
  auto window(void* next) -> void;
  auto canPresent() const -> bool {
    return hasSurface && nativeWindow.load(std::memory_order_acquire) &&
           !surfaceFailed.load(std::memory_order_acquire) && !lost.load(std::memory_order_acquire) &&
           !failed.load(std::memory_order_acquire) &&
           !suspended.load(std::memory_order_acquire) && !scanUnsupported.load(std::memory_order_acquire);
  }
};


//-------------------------------------------------------------------------------------------------------------------
//Backend lifecycle and memory.

static auto memoryType(const VkPhysicalDeviceMemoryProperties& props, u32 bits, VkMemoryPropertyFlags wanted) -> u32 {
  for(u32 index = 0; index < props.memoryTypeCount; index++) {
    if((bits & (1u << index)) && (props.memoryTypes[index].propertyFlags & wanted) == wanted) return index;
  }
  return ~0u;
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
  VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, buffer.memory, offset, size};
  vk.vkFlushMappedMemoryRanges(device, 1, &range);
}

auto GPUVulkan::invalidateBuffer(Buffer& buffer, VkDeviceSize offset, VkDeviceSize size) -> void {
  if(!buffer.memory || buffer.coherent || !buffer.mapped) return;
  VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, buffer.memory, offset, size};
  vk.vkInvalidateMappedMemoryRanges(device, 1, &range);
}

auto GPUVulkan::create(void* getInstanceProcAddr, std::string& errorOut) -> bool {
  if(!getInstanceProcAddr) {
    //The host's loader (libadrenotools custom driver included) or the system loader.
    const char* names[] = {
      #if defined(__ANDROID__)
      "libvulkan.so",
      #else
      "libvulkan.so.1", "libvulkan.so",
      #endif
      nullptr
    };
    for(u32 index = 0; names[index] && !library; index++) library = dlopen(names[index], RTLD_NOW | RTLD_LOCAL);
    if(library) getInstanceProcAddr = (void*)dlsym(library, "vkGetInstanceProcAddr");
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
  if(portability) instanceInfo.flags = 0x00000001;  //VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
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
    VkPhysicalDeviceFeatures features{};
    vk.vkGetPhysicalDeviceFeatures(candidate, &features);
    if(!features.fragmentStoresAndAtomics) continue;
    u32 familyCount = 0;
    vk.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vk.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
    for(u32 index = 0; index < familyCount && !physical; index++) {
      if(!(families[index].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
      if(!(families[index].queueFlags & VK_QUEUE_TRANSFER_BIT)) continue;
      bool surface = true;
      if(hasSurface) {
        VkBool32 supported = VK_FALSE;
        //No surface yet: only require the family to be able to present in general (surface is created later).
        //The Android surface is created on the first present; graphics families always present there.
        supported = VK_TRUE;
        surface = supported;
      }
      if(surface) { physical = candidate; family = index; deviceName = properties.deviceName; }
    }
    if(physical) break;
  }
  if(!physical) { errorOut = "no Vulkan GPU"; return false; }
  vk.vkGetPhysicalDeviceMemoryProperties(physical, &memoryProperties);
  {
    VkPhysicalDeviceProperties props{};
    vk.vkGetPhysicalDeviceProperties(physical, &props);
    maxImageDim2D = props.limits.maxImageDimension2D;
    maxFramebufferWidth = props.limits.maxFramebufferWidth;
    maxFramebufferHeight = props.limits.maxFramebufferHeight;
    maxViewportW = props.limits.maxViewportDimensions[0];
    maxViewportH = props.limits.maxViewportDimensions[1];
    u32 limit = ps1MaxInternalScaleForLimits(maxImageDim2D, maxFramebufferWidth, maxFramebufferHeight,
                                              maxViewportW, maxViewportH);
    VkFormatProperties r32{}, r8{};
    vk.vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R32_UINT, &r32);
    vk.vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R8_UNORM, &r8);
    VkFormatFeatureFlags r32Need = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
                                   VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    if((r32.optimalTilingFeatures & r32Need) != r32Need) limit = 1;
    if(!(r8.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) limit = 1;
    maxInternalScale = limit >= 2 ? limit : 1;
  }

  //No optional device extensions are required: 1x parity uses core storage buffers only.
  u32 extensionCount = 0;
  vk.vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, nullptr);
  std::vector<VkExtensionProperties> deviceExtensions(extensionCount);
  vk.vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, deviceExtensions.data());

  float priority = 1.0f;
  auto queueInfo = made<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
  queueInfo.queueFamilyIndex = family;
  queueInfo.queueCount = 1;
  queueInfo.pQueuePriorities = &priority;
  VkPhysicalDeviceFeatures enabledFeatures{};
  enabledFeatures.fragmentStoresAndAtomics = VK_TRUE;
  auto deviceInfo = made<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
  deviceInfo.queueCreateInfoCount = 1;
  deviceInfo.pQueueCreateInfos = &queueInfo;
  deviceInfo.pEnabledFeatures = &enabledFeatures;
  const char* deviceExtensionNames[1] = {"VK_KHR_swapchain"};
  if(hasSurface) {
    for(auto& extension : deviceExtensions) {
      if(!std::strcmp(extension.extensionName, "VK_KHR_swapchain")) {
        deviceInfo.enabledExtensionCount = 1;
        deviceInfo.ppEnabledExtensionNames = deviceExtensionNames;
        break;
      }
    }
  }
  if(vk.vkCreateDevice(physical, &deviceInfo, nullptr, &device) != VK_SUCCESS) {
    errorOut = "no Vulkan device";
    return false;
  }
  //Load device functions with the right member names.
  #define LOAD(name) vk.name = (PFN_##name)vk.vkGetDeviceProcAddr(device, #name); \
    if(!vk.name) { errorOut = "the Vulkan driver lacks " #name; return false; }
  #define F(name) LOAD(name)
  PS1_VULKAN_DEVICE(F)
  #undef F
  #undef LOAD
  if(hasSurface) {
    #define F(name) vk.name = (PFN_##name)vk.vkGetDeviceProcAddr(device, #name);       if(!vk.name) hasSurface = false;
    PS1_VULKAN_SWAPCHAIN(F)
    #undef F
  }
  vk.vkGetDeviceQueue(device, family, 0, &queue);
  if(!queue) { errorOut = "no Vulkan queue"; return false; }

  //Command pool and transfer command/fence.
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

  const VkBufferUsageFlags storageUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                          VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  if(!createBuffer(VramBytes, storageUsage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, false, vramDev)) {
    errorOut = "no VRAM buffer";
    return false;
  }
  if(!createBuffer(StateBytes, storageUsage, false, false, stateDev)) {
    errorOut = "no cache state buffer";
    return false;
  }
  if(!createBuffer(TransferBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, true,
                   transfer)) {
    errorOut = "no transfer buffer";
    return false;
  }
  for(u32 index = 0; index < Slots; index++) {
    auto& slot = slots[index];
    if(!createBuffer(SpansBytes, storageUsage, false, false, slot.spans) ||
       !createBuffer(MetaBytes, storageUsage, false, false, slot.meta) ||
       !createBuffer(256u * 4u, storageUsage, true, true, slot.counters) ||
       !createBuffer(StagingBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, true, slot.staging)) {
      errorOut = "no batch buffers";
      return false;
    }
    if(vk.vkAllocateCommandBuffers(device, &allocateBuffer, &slot.command) != VK_SUCCESS ||
       vk.vkCreateFence(device, &fenceInfo, nullptr, &slot.fence) != VK_SUCCESS) {
      errorOut = "no batch command/fence";
      return false;
    }
  }

  //Dummy 1024x1024 color attachment (color writes disabled; it only gives the draw/cache passes a render pass).
  auto imageInfo = made<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
  imageInfo.imageType = VK_IMAGE_TYPE_2D;
  imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
  imageInfo.extent = {1024, 1024, 1};
  imageInfo.mipLevels = 1;
  imageInfo.arrayLayers = 1;
  imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if(vk.vkCreateImage(device, &imageInfo, nullptr, &dummyColor) != VK_SUCCESS) {
    errorOut = "no dummy image";
    return false;
  }
  VkMemoryRequirements imageRequirements{};
  vk.vkGetImageMemoryRequirements(device, dummyColor, &imageRequirements);
  u32 type = memoryType(memoryProperties, imageRequirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if(type == ~0u) { errorOut = "no dummy image memory"; return false; }
  auto imageAllocate = made<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
  imageAllocate.allocationSize = imageRequirements.size;
  imageAllocate.memoryTypeIndex = type;
  if(vk.vkAllocateMemory(device, &imageAllocate, nullptr, &dummyColorMemory) != VK_SUCCESS ||
     vk.vkBindImageMemory(device, dummyColor, dummyColorMemory, 0) != VK_SUCCESS) {
    errorOut = "no dummy image memory";
    return false;
  }
  auto viewInfo = made<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
  viewInfo.image = dummyColor;
  viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
  viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if(vk.vkCreateImageView(device, &viewInfo, nullptr, &dummyColorView) != VK_SUCCESS) {
    errorOut = "no dummy image view";
    return false;
  }

  //Render pass: one attachment, color writes disabled by pipeline state.
  VkAttachmentDescription attachment{};
  attachment.format = VK_FORMAT_R8G8B8A8_UNORM;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  VkAttachmentReference attachmentRef{};
  attachmentRef.attachment = 0;
  attachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &attachmentRef;
  VkSubpassDependency dependencies[2]{};
  dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
  dependencies[0].dstSubpass = 0;
  dependencies[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dependencies[0].srcAccessMask = 0;
  dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  //Self-dependency for intra-pass SSBO barriers (emitBarrier): fragment shader writes become visible to
  //fragment shader reads/writes later in the same subpass. Not BY_REGION: texture/cache reads span arbitrary pixels.
  dependencies[1].srcSubpass = 0;
  dependencies[1].dstSubpass = 0;
  dependencies[1].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  dependencies[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  dependencies[1].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  dependencies[1].dependencyFlags = 0;
  auto renderPassInfo = made<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
  renderPassInfo.attachmentCount = 1;
  renderPassInfo.pAttachments = &attachment;
  renderPassInfo.subpassCount = 1;
  renderPassInfo.pSubpasses = &subpass;
  renderPassInfo.dependencyCount = 2;
  renderPassInfo.pDependencies = dependencies;
  if(vk.vkCreateRenderPass(device, &renderPassInfo, nullptr, &renderPass) != VK_SUCCESS) {
    errorOut = "no render pass";
    return false;
  }
  auto framebufferInfo = made<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
  framebufferInfo.renderPass = renderPass;
  framebufferInfo.attachmentCount = 1;
  framebufferInfo.pAttachments = &dummyColorView;
  framebufferInfo.width = 1024;
  framebufferInfo.height = 1024;
  framebufferInfo.layers = 1;
  if(vk.vkCreateFramebuffer(device, &framebufferInfo, nullptr, &framebuffer) != VK_SUCCESS) {
    errorOut = "no framebuffer";
    return false;
  }

  //Descriptor set layout: spans, VRAM, cache state, per-batch meta, per-batch counters.
  VkDescriptorSetLayoutBinding bindings[5]{};
  for(u32 index = 0; index < 5; index++) {
    bindings[index].binding = index;
    bindings[index].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[index].descriptorCount = 1;
    bindings[index].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | (index == 0 ? VK_SHADER_STAGE_VERTEX_BIT : 0);
  }
  auto setLayoutInfo = made<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
  setLayoutInfo.bindingCount = 5;
  setLayoutInfo.pBindings = bindings;
  if(vk.vkCreateDescriptorSetLayout(device, &setLayoutInfo, nullptr, &setLayout) != VK_SUCCESS) {
    errorOut = "no descriptor set layout";
    return false;
  }
  VkDescriptorPoolSize poolSizes[3] = {
    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 32},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8},
    {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4},
  };
  auto descriptorPoolInfo = made<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
  descriptorPoolInfo.maxSets = 16;
  descriptorPoolInfo.poolSizeCount = 3;
  descriptorPoolInfo.pPoolSizes = poolSizes;
  if(vk.vkCreateDescriptorPool(device, &descriptorPoolInfo, nullptr, &descriptorPool) != VK_SUCCESS) {
    errorOut = "no descriptor pool";
    return false;
  }
  //1x1 placeholder storage image so hi descriptor bindings are always valid; the real hi-res target is allocated
  //only while internalScale>1 (1x allocates no hi-res target).
  auto makePlaceholder = [&]() -> bool {
    auto info = made<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R32_UINT;
    info.extent = {1, 1, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if(vk.vkCreateImage(device, &info, nullptr, &placeholderImage) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vk.vkGetImageMemoryRequirements(device, placeholderImage, &req);
    u32 type = memoryType(memoryProperties, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if(type == ~0u) return false;
    auto alloc = made<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = type;
    if(vk.vkAllocateMemory(device, &alloc, nullptr, &placeholderMemory) != VK_SUCCESS) return false;
    if(vk.vkBindImageMemory(device, placeholderImage, placeholderMemory, 0) != VK_SUCCESS) return false;
    auto viewInfo = made<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    viewInfo.image = placeholderImage;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = VK_FORMAT_R32_UINT;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if(vk.vkCreateImageView(device, &viewInfo, nullptr, &placeholderView) != VK_SUCCESS) return false;
    vk.vkResetCommandBuffer(transferCommand, 0);
    auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.vkBeginCommandBuffer(transferCommand, &begin);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, 0,
      VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
      placeholderImage, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vk.vkCmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    vk.vkEndCommandBuffer(transferCommand);
    vk.vkResetFences(device, 1, &transferFence);
    auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &transferCommand;
    if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) return false;
    if(vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull) != VK_SUCCESS) return false;
    vk.vkResetFences(device, 1, &transferFence);
    return true;
  };
  if(!makePlaceholder()) { errorOut = "no placeholder image"; return false; }

  //Hi-res descriptor layout: the 1x bindings plus the hi-res storage image (binding 5).
  VkDescriptorSetLayoutBinding hiBindings[6]{};
  for(u32 index = 0; index < 5; index++) {
    hiBindings[index].binding = index;
    hiBindings[index].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    hiBindings[index].descriptorCount = 1;
    hiBindings[index].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT |
      ((index == 0 || index == 3) ? VK_SHADER_STAGE_VERTEX_BIT : 0);
  }
  hiBindings[5].binding = 5;
  hiBindings[5].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  hiBindings[5].descriptorCount = 1;
  hiBindings[5].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  auto hiLayoutInfo = made<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
  hiLayoutInfo.bindingCount = 6;
  hiLayoutInfo.pBindings = hiBindings;
  if(vk.vkCreateDescriptorSetLayout(device, &hiLayoutInfo, nullptr, &hiSetLayout) != VK_SUCCESS) {
    errorOut = "no hi-res descriptor set layout";
    return false;
  }

  auto setAllocate = made<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
  setAllocate.descriptorPool = descriptorPool;
  setAllocate.descriptorSetCount = 1;
  setAllocate.pSetLayouts = &setLayout;
  for(u32 index = 0; index < Slots; index++) {
    if(vk.vkAllocateDescriptorSets(device, &setAllocate, &slots[index].set) != VK_SUCCESS) {
      errorOut = "no descriptor set";
      return false;
    }
    VkDescriptorBufferInfo bufferInfo[5] = {
      {slots[index].spans.buffer, 0, VK_WHOLE_SIZE},
      {vramDev.buffer, 0, VK_WHOLE_SIZE},
      {stateDev.buffer, 0, VK_WHOLE_SIZE},
      {slots[index].meta.buffer, 0, VK_WHOLE_SIZE},
      {slots[index].counters.buffer, 0, VK_WHOLE_SIZE},
    };
    VkWriteDescriptorSet writes[5]{};
    for(u32 binding = 0; binding < 5; binding++) {
      writes[binding] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
      writes[binding].dstSet = slots[index].set;
      writes[binding].dstBinding = binding;
      writes[binding].descriptorCount = 1;
      writes[binding].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      writes[binding].pBufferInfo = &bufferInfo[binding];
    }
    vk.vkUpdateDescriptorSets(device, 5, writes, 0, nullptr);
  }
  auto hiSetAllocate = made<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
  hiSetAllocate.descriptorPool = descriptorPool;
  hiSetAllocate.descriptorSetCount = 1;
  hiSetAllocate.pSetLayouts = &hiSetLayout;
  for(u32 index = 0; index < Slots; index++) {
    if(vk.vkAllocateDescriptorSets(device, &hiSetAllocate, &slots[index].hiSet) != VK_SUCCESS) {
      errorOut = "no hi-res descriptor set";
      return false;
    }
    VkDescriptorBufferInfo bufferInfo[5] = {
      {slots[index].spans.buffer, 0, VK_WHOLE_SIZE},
      {vramDev.buffer, 0, VK_WHOLE_SIZE},
      {stateDev.buffer, 0, VK_WHOLE_SIZE},
      {slots[index].meta.buffer, 0, VK_WHOLE_SIZE},
      {slots[index].counters.buffer, 0, VK_WHOLE_SIZE},
    };
    VkDescriptorImageInfo imageInfo{nullptr, placeholderView, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet writes[6]{};
    for(u32 binding = 0; binding < 6; binding++) {
      writes[binding] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
      writes[binding].dstSet = slots[index].hiSet;
      writes[binding].dstBinding = binding;
      writes[binding].descriptorCount = 1;
      writes[binding].descriptorType = binding == 5 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                     : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      if(binding == 5) writes[binding].pImageInfo = &imageInfo;
      else writes[binding].pBufferInfo = &bufferInfo[binding];
    }
    vk.vkUpdateDescriptorSets(device, 6, writes, 0, nullptr);
  }

  auto pushRange = [](VkShaderStageFlags stage, u32 offset, u32 size) {
    VkPushConstantRange range{stage, offset, size};
    return range;
  };
  auto drawRange = pushRange(VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPUDrawPush));
  auto cacheRange = pushRange(VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPUCachePush));
  auto layoutInfo = made<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
  layoutInfo.setLayoutCount = 1;
  layoutInfo.pSetLayouts = &setLayout;
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &drawRange;
  if(vk.vkCreatePipelineLayout(device, &layoutInfo, nullptr, &drawLayout) != VK_SUCCESS) {
    errorOut = "no draw pipeline layout";
    return false;
  }
  layoutInfo.pPushConstantRanges = &cacheRange;
  if(vk.vkCreatePipelineLayout(device, &layoutInfo, nullptr, &cacheLayout) != VK_SUCCESS) {
    errorOut = "no cache pipeline layout";
    return false;
  }
  auto hiRange = pushRange(VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPUDrawPush));
  layoutInfo.pSetLayouts = &hiSetLayout;
  layoutInfo.pPushConstantRanges = &hiRange;
  if(vk.vkCreatePipelineLayout(device, &layoutInfo, nullptr, &hiLayout) != VK_SUCCESS) {
    errorOut = "no hi-res pipeline layout";
    return false;
  }

  auto makeShader = [&](const u32* words, size_t size, VkShaderModule& module) -> bool {
    auto info = made<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    info.codeSize = size;
    info.pCode = words;
    return vk.vkCreateShaderModule(device, &info, nullptr, &module) == VK_SUCCESS;
  };
  if(!makeShader(GPUShaders::drawVertexSPIRV, sizeof(GPUShaders::drawVertexSPIRV), drawVert) ||
     !makeShader(GPUShaders::drawFragmentSPIRV, sizeof(GPUShaders::drawFragmentSPIRV), drawFrag) ||
     !makeShader(GPUShaders::cacheVertexSPIRV, sizeof(GPUShaders::cacheVertexSPIRV), cacheVert) ||
     !makeShader(GPUShaders::cacheFragmentSPIRV, sizeof(GPUShaders::cacheFragmentSPIRV), cacheFrag) ||
     !makeShader(GPUShaders::hiresVertexSPIRV, sizeof(GPUShaders::hiresVertexSPIRV), hiVert) ||
     !makeShader(GPUShaders::hiresFragmentSPIRV, sizeof(GPUShaders::hiresFragmentSPIRV), hiFrag) ||
     !makeShader(GPUShaders::prepareVertexSPIRV, sizeof(GPUShaders::prepareVertexSPIRV), prepareVert) ||
     !makeShader(GPUShaders::prepareFragmentSPIRV, sizeof(GPUShaders::prepareFragmentSPIRV), prepareFrag)) {
    errorOut = "no shader modules";
    return false;
  }

  //Hi-res pass: one R8_UNORM dummy attachment (color writes disabled; shaders write the storage image).
  {
    VkAttachmentDescription attachment{};
    attachment.format = hiColorFormat;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference attachmentRef{};
    attachmentRef.attachment = 0;
    attachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &attachmentRef;
    VkSubpassDependency dependencies[2]{};
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = 0;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    dependencies[1].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    auto passInfo = made<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
    passInfo.attachmentCount = 1;
    passInfo.pAttachments = &attachment;
    passInfo.subpassCount = 1;
    passInfo.pSubpasses = &subpass;
    passInfo.dependencyCount = 2;
    passInfo.pDependencies = dependencies;
    if(vk.vkCreateRenderPass(device, &passInfo, nullptr, &hiResPass) != VK_SUCCESS) {
      errorOut = "no hi-res render pass";
      return false;
    }
  }

  auto makePipeline = [&](VkPipelineLayout layout, VkShaderModule vertex, VkShaderModule fragment,
                          VkRenderPass pass, VkPipeline& pipeline) -> bool {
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
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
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
    VkPipelineColorBlendAttachmentState blended{};
    blended.blendEnable = VK_FALSE;
    blended.colorWriteMask = 0;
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
    info.layout = layout;
    info.renderPass = pass;
    info.subpass = 0;
    return vk.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) == VK_SUCCESS;
  };
  if(!makePipeline(drawLayout, drawVert, drawFrag, renderPass, drawPipeline) ||
     !makePipeline(cacheLayout, cacheVert, cacheFrag, renderPass, cachePipeline) ||
     !makePipeline(hiLayout, hiVert, hiFrag, hiResPass, hiPipeline) ||
     !makePipeline(hiLayout, prepareVert, prepareFrag, hiResPass, preparePipeline)) {
    errorOut = "no graphics pipelines";
    return false;
  }

  //Zero VRAM and state once so self-check and early use never read uninitialised device memory.
  std::memset(transfer.mapped, 0, TransferBytes);
  flushBuffer(transfer, 0, VramBytes > StateBytes ? VramBytes : StateBytes);
  {
    //upload zero vram + zero state with a single transfer submit
    auto& slot = slots[0];
    auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.vkBeginCommandBuffer(transferCommand, &begin);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_HOST_WRITE_BIT,
                            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vk.vkCmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1,
                            &barrier, 0, nullptr, 0, nullptr);
    VkBufferCopy vramCopy{0, 0, VramBytes};
    vk.vkCmdCopyBuffer(transferCommand, transfer.buffer, vramDev.buffer, 1, &vramCopy);
    VkBufferCopy stateCopy{0, 0, StateBytes};
    vk.vkCmdCopyBuffer(transferCommand, transfer.buffer, stateDev.buffer, 1, &stateCopy);
    vk.vkEndCommandBuffer(transferCommand);
    auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &transferCommand;
    if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) { errorOut = "initial upload failed"; return false; }
    if(vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull) != VK_SUCCESS) {
      errorOut = "initial upload timed out";
      return false;
    }
    vk.vkResetFences(device, 1, &transferFence);
    (void)slot;
  }
  //stateDev cleared state; mark the CPU cache shadow invalid accordingly.
  for(u32 i = 0; i < 256; i++) {
    gpuKnownTags[i] = 0;
    gpuKnownValid[i] = true;
    entryStale[i] = false;
  }
  gpuCacheShadowValid = true;
  stateSnapshotPending = false;
  forceFullUpload = true;
  allCpuDirty = true;
  cpuDirtyRows.fill(0);
  gpuDirtyRows.fill(0);
  hostStateFresh = true;
  gpuDiverged = false;
  errorOut.clear();
  return true;
}

auto GPUVulkan::destroy() -> void {
  if(device && vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
  for(u32 index = 0; index < Slots && device; index++) {
    auto& slot = slots[index];
    if(slot.busy && slot.fence) vk.vkWaitForFences(device, 1, &slot.fence, VK_TRUE, 1000000000ull);
    if(slot.fence) vk.vkDestroyFence(device, slot.fence, nullptr);
    if(slot.command && commandPool) vk.vkFreeCommandBuffers(device, commandPool, 1, &slot.command);
    destroyBuffer(slot.staging);
    destroyBuffer(slot.spans);
    destroyBuffer(slot.meta);
    destroyBuffer(slot.counters);
  }
  destroySwapchain();
  destroyPresentResourcesOnly();
  destroySurface();
  destroyHiTarget();
  if(placeholderView) { vk.vkDestroyImageView(device, placeholderView, nullptr); placeholderView = VK_NULL_HANDLE; }
  if(placeholderImage) { vk.vkDestroyImage(device, placeholderImage, nullptr); placeholderImage = VK_NULL_HANDLE; }
  if(placeholderMemory) { vk.vkFreeMemory(device, placeholderMemory, nullptr); placeholderMemory = VK_NULL_HANDLE; }
  if(hiPipeline) { vk.vkDestroyPipeline(device, hiPipeline, nullptr); hiPipeline = VK_NULL_HANDLE; }
  if(preparePipeline) { vk.vkDestroyPipeline(device, preparePipeline, nullptr); preparePipeline = VK_NULL_HANDLE; }
  if(hiVert) { vk.vkDestroyShaderModule(device, hiVert, nullptr); hiVert = VK_NULL_HANDLE; }
  if(hiFrag) { vk.vkDestroyShaderModule(device, hiFrag, nullptr); hiFrag = VK_NULL_HANDLE; }
  if(prepareVert) { vk.vkDestroyShaderModule(device, prepareVert, nullptr); prepareVert = VK_NULL_HANDLE; }
  if(prepareFrag) { vk.vkDestroyShaderModule(device, prepareFrag, nullptr); prepareFrag = VK_NULL_HANDLE; }
  if(hiLayout) { vk.vkDestroyPipelineLayout(device, hiLayout, nullptr); hiLayout = VK_NULL_HANDLE; }
  if(hiSetLayout) { vk.vkDestroyDescriptorSetLayout(device, hiSetLayout, nullptr); hiSetLayout = VK_NULL_HANDLE; }
  if(hiResPass) { vk.vkDestroyRenderPass(device, hiResPass, nullptr); hiResPass = VK_NULL_HANDLE; }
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
  destroyBuffer(stateDev);
  destroyBuffer(vramDev);
  if(drawPipeline) { vk.vkDestroyPipeline(device, drawPipeline, nullptr); drawPipeline = VK_NULL_HANDLE; }
  if(cachePipeline) { vk.vkDestroyPipeline(device, cachePipeline, nullptr); cachePipeline = VK_NULL_HANDLE; }
  if(drawVert) { vk.vkDestroyShaderModule(device, drawVert, nullptr); drawVert = VK_NULL_HANDLE; }
  if(drawFrag) { vk.vkDestroyShaderModule(device, drawFrag, nullptr); drawFrag = VK_NULL_HANDLE; }
  if(cacheVert) { vk.vkDestroyShaderModule(device, cacheVert, nullptr); cacheVert = VK_NULL_HANDLE; }
  if(cacheFrag) { vk.vkDestroyShaderModule(device, cacheFrag, nullptr); cacheFrag = VK_NULL_HANDLE; }
  if(drawLayout) { vk.vkDestroyPipelineLayout(device, drawLayout, nullptr); drawLayout = VK_NULL_HANDLE; }
  if(cacheLayout) { vk.vkDestroyPipelineLayout(device, cacheLayout, nullptr); cacheLayout = VK_NULL_HANDLE; }
  if(descriptorPool) { vk.vkDestroyDescriptorPool(device, descriptorPool, nullptr); descriptorPool = VK_NULL_HANDLE; }
  if(setLayout) { vk.vkDestroyDescriptorSetLayout(device, setLayout, nullptr); setLayout = VK_NULL_HANDLE; }
  if(framebuffer) { vk.vkDestroyFramebuffer(device, framebuffer, nullptr); framebuffer = VK_NULL_HANDLE; }
  if(renderPass) { vk.vkDestroyRenderPass(device, renderPass, nullptr); renderPass = VK_NULL_HANDLE; }
  if(dummyColorView) { vk.vkDestroyImageView(device, dummyColorView, nullptr); dummyColorView = VK_NULL_HANDLE; }
  if(dummyColor) { vk.vkDestroyImage(device, dummyColor, nullptr); dummyColor = VK_NULL_HANDLE; }
  if(dummyColorMemory) { vk.vkFreeMemory(device, dummyColorMemory, nullptr); dummyColorMemory = VK_NULL_HANDLE; }
  if(device && vk.vkDestroyDevice) { vk.vkDestroyDevice(device, nullptr); device = VK_NULL_HANDLE; }
  if(instance) {
    if(surface && vk.vkDestroySurfaceKHR) vk.vkDestroySurfaceKHR(instance, surface, nullptr);
    if(vk.vkDestroyInstance) vk.vkDestroyInstance(instance, nullptr);
    instance = VK_NULL_HANDLE;
  }
  if(library) { dlclose(library); library = nullptr; }
  queue = VK_NULL_HANDLE;
  physical = VK_NULL_HANDLE;
  loader = nullptr;
  vk = {};
  surface = VK_NULL_HANDLE;
  swapImages.clear();
  retiredAcquireSemaphores.clear();
  active = {};
  for(u32 index = 0; index < Slots; index++) slots[index] = {};
  scanImage = VK_NULL_HANDLE;
  scanImageView = VK_NULL_HANDLE;
  scanImageMemory = VK_NULL_HANDLE;
  scanFramebuffer = VK_NULL_HANDLE;
  scanOutWidth = 2812;
  scanOutHeight = 576;
  internalScale = 1;
  hiResOwned = {};
}

auto GPUVulkan::invalidateHiResRect(s32 x, s32 y, u32 width, u32 height) -> void {
  if(!width || !height || hiResOwned[0] == 0 && hiResOwned[1] == 0 && hiResOwned[2] == 0 && hiResOwned[3] == 0)
    return;
  auto overlaps = [](int start, u32 span, int lo, int hi, int total) -> bool {
    if(span >= (u32)total) return true;
    int s = ((start % total) + total) % total;
    int e = s + (int)span;
    return (s < hi && e > lo) || (s < hi + total && e > lo + total);
  };
  for(u32 ty = 0; ty < 16; ty++) {
    if(!overlaps(y, height, int(ty * 32), int(ty * 32 + 32), 512)) continue;
    for(u32 tx = 0; tx < 16; tx++) {
      if(!overlaps(x, width, int(tx * 64), int(tx * 64 + 64), 1024)) continue;
      u32 tile = ty * 16 + tx;
      hiResOwned[tile >> 6] &= ~(1ull << (tile & 63));
    }
  }
}

auto GPUVulkan::updateHiResDescriptors() -> void {
  if(!device || !descriptorPool) return;
  VkImageView view = hiResImageView ? hiResImageView : placeholderView;
  if(!view) return;
  VkDescriptorImageInfo imageInfo{nullptr, view, VK_IMAGE_LAYOUT_GENERAL};
  VkWriteDescriptorSet writes[Slots + 1]{};
  u32 count = 0;
  for(u32 index = 0; index < Slots; index++) {
    if(!slots[index].hiSet) continue;
    auto& write = writes[count++];
    write = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = slots[index].hiSet;
    write.dstBinding = 5;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    write.pImageInfo = &imageInfo;
  }
  if(scanSetLayout && scanSet) {
    auto& write = writes[count++];
    write = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = scanSet;
    write.dstBinding = 1;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    write.pImageInfo = &imageInfo;
  }
  if(count) vk.vkUpdateDescriptorSets(device, count, writes, 0, nullptr);
}

auto GPUVulkan::releaseHiResTargetLocked() -> void {
  if(device && hiResImage) {
    if(!lost.load()) {
      if(presentFenceInFlight) {
        vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 5000000000ull);
        presentFenceInFlight = false;
      }
      if(vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
    }
    destroyHiTarget();
  }
  internalScale = 1;
  hiResOwned.fill(0);
}

auto GPUVulkan::failDevice(bool deviceLost, const char* notice) -> void {
  if(deviceLost) lost.store(true, std::memory_order_release);
  failed.store(true, std::memory_order_release);
  presentingActive.store(false, std::memory_order_release);
  if(notice && *notice) pendingNotice = notice;
  //A failed/lost Vulkan backend must let go of the shared ANativeWindow producer so Software can lock it.
  destroySurface();
  releaseHiResTargetLocked();
}

auto GPUVulkan::destroyHiTarget() -> void {
  if(!device) return;
  if(hiFramebuffer) { vk.vkDestroyFramebuffer(device, hiFramebuffer, nullptr); hiFramebuffer = VK_NULL_HANDLE; }
  if(hiDummyColorView) { vk.vkDestroyImageView(device, hiDummyColorView, nullptr); hiDummyColorView = VK_NULL_HANDLE; }
  if(hiDummyColor) { vk.vkDestroyImage(device, hiDummyColor, nullptr); hiDummyColor = VK_NULL_HANDLE; }
  if(hiDummyColorMemory) { vk.vkFreeMemory(device, hiDummyColorMemory, nullptr); hiDummyColorMemory = VK_NULL_HANDLE; }
  if(hiResImageView) { vk.vkDestroyImageView(device, hiResImageView, nullptr); hiResImageView = VK_NULL_HANDLE; }
  if(hiResImage) { vk.vkDestroyImage(device, hiResImage, nullptr); hiResImage = VK_NULL_HANDLE; }
  if(hiResImageMemory) { vk.vkFreeMemory(device, hiResImageMemory, nullptr); hiResImageMemory = VK_NULL_HANDLE; }
  hiExtentWidth = 0;
  hiExtentHeight = 0;
  hiResOwned.fill(0);
  updateHiResDescriptors();
}

auto GPUVulkan::ensureHiTarget(u32 scale) -> bool {
  if(!device || scale < 2 || scale > 4) return false;
  u32 width = 1024 * scale, height = 512 * scale;
  auto imageInfo = made<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
  imageInfo.imageType = VK_IMAGE_TYPE_2D;
  imageInfo.format = VK_FORMAT_R32_UINT;
  imageInfo.extent = {width, height, 1};
  imageInfo.mipLevels = 1;
  imageInfo.arrayLayers = 1;
  imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if(vk.vkCreateImage(device, &imageInfo, nullptr, &hiResImage) != VK_SUCCESS) return false;
  VkMemoryRequirements req{};
  vk.vkGetImageMemoryRequirements(device, hiResImage, &req);
  u32 type = memoryType(memoryProperties, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if(type == ~0u) { destroyHiTarget(); return false; }
  auto alloc = made<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = type;
  if(vk.vkAllocateMemory(device, &alloc, nullptr, &hiResImageMemory) != VK_SUCCESS) {
    destroyHiTarget();
    return false;
  }
  if(vk.vkBindImageMemory(device, hiResImage, hiResImageMemory, 0) != VK_SUCCESS) {
    destroyHiTarget();
    return false;
  }
  auto viewInfo = made<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
  viewInfo.image = hiResImage;
  viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = VK_FORMAT_R32_UINT;
  viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if(vk.vkCreateImageView(device, &viewInfo, nullptr, &hiResImageView) != VK_SUCCESS) {
    destroyHiTarget();
    return false;
  }
  auto dummyInfo = made<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
  dummyInfo.imageType = VK_IMAGE_TYPE_2D;
  dummyInfo.format = hiColorFormat;
  dummyInfo.extent = {width, height, 1};
  dummyInfo.mipLevels = 1;
  dummyInfo.arrayLayers = 1;
  dummyInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  dummyInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  dummyInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  dummyInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  dummyInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if(vk.vkCreateImage(device, &dummyInfo, nullptr, &hiDummyColor) != VK_SUCCESS) {
    destroyHiTarget();
    return false;
  }
  VkMemoryRequirements dummyReq{};
  vk.vkGetImageMemoryRequirements(device, hiDummyColor, &dummyReq);
  u32 dummyType = memoryType(memoryProperties, dummyReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if(dummyType == ~0u) { destroyHiTarget(); return false; }
  auto dummyAlloc = made<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
  dummyAlloc.allocationSize = dummyReq.size;
  dummyAlloc.memoryTypeIndex = dummyType;
  if(vk.vkAllocateMemory(device, &dummyAlloc, nullptr, &hiDummyColorMemory) != VK_SUCCESS ||
     vk.vkBindImageMemory(device, hiDummyColor, hiDummyColorMemory, 0) != VK_SUCCESS) {
    destroyHiTarget();
    return false;
  }
  viewInfo.image = hiDummyColor;
  viewInfo.format = hiColorFormat;
  if(vk.vkCreateImageView(device, &viewInfo, nullptr, &hiDummyColorView) != VK_SUCCESS) {
    destroyHiTarget();
    return false;
  }
  auto fbInfo = made<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
  fbInfo.renderPass = hiResPass;
  fbInfo.attachmentCount = 1;
  fbInfo.pAttachments = &hiDummyColorView;
  fbInfo.width = width;
  fbInfo.height = height;
  fbInfo.layers = 1;
  if(vk.vkCreateFramebuffer(device, &fbInfo, nullptr, &hiFramebuffer) != VK_SUCCESS) {
    destroyHiTarget();
    return false;
  }
  hiExtentWidth = width;
  hiExtentHeight = height;
  hiResOwned.fill(0);
  updateHiResDescriptors();
  //Put the storage image in GENERAL layout and zero it once.
  vk.vkResetCommandBuffer(transferCommand, 0);
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(transferCommand, &begin) != VK_SUCCESS) { destroyHiTarget(); return false; }
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
    hiResImage, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
  vk.vkCmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                          0, nullptr, 0, nullptr, 1, &barrier);
  VkClearColorValue clear{{0, 0, 0, 0}};
  VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vk.vkCmdClearColorImage(transferCommand, hiResImage, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  vk.vkCmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, 0,
                          0, nullptr, 0, nullptr, 1, &barrier);
  if(vk.vkEndCommandBuffer(transferCommand) != VK_SUCCESS) { destroyHiTarget(); return false; }
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) { destroyHiTarget(); return false; }
  if(vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull) != VK_SUCCESS) {
    destroyHiTarget();
    return false;
  }
  vk.vkResetFences(device, 1, &transferFence);
  return true;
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
  //Do not allocate or retain the hi-res target while Software is selected or Run-Ahead suspends Vulkan.
  bool activeVulkan = gpu.rendererRequestVulkan && !suspended.load(std::memory_order_acquire);
  if(!activeVulkan) {
    if(hiResImage) releaseHiResTargetLocked();
    else {
      internalScale = 1;
      hiResOwned.fill(0);
    }
    return true;
  }
  if(active.open) flushLocked();
  if(!waitAllSubmittedLocked()) { internalScale = 1; hiResOwned.fill(0); return false; }
  if(presentFenceInFlight) {
    if(!lost.load()) vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 5000000000ull);
    presentFenceInFlight = false;
  }
  if(!lost.load() && !failed && vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
  u32 target = desired;
  if(target == internalScale && (target == 1 ? hiResImage == VK_NULL_HANDLE : hiResImage != VK_NULL_HANDLE))
    return true;
  destroyHiTarget();
  if(target > 1) {
    if(!ensureHiTarget(target)) {
      pendingNotice = "the Vulkan renderer's high-resolution target couldn't be allocated: staying at 1x";
      target = 1;
    }
  }
  internalScale = target;
  if(target == 1) hiResOwned.fill(0);
  return true;
}

auto GPUVulkan::selfCheck() -> bool {
  if(lost.load() || failed || !device) return false;
  std::lock_guard lock(backendMutex);
  //Reset cache shadow to invalid for the check.
  for(u32 index = 0; index < 256; index++) {
    gpuKnownTags[index] = 0xffffffffu;
    gpu.textureCache[index].tag = 0xffffffffu;
    for(u32 k = 0; k < 4; k++) gpu.textureCache[index].data[k] = 0;
    gpu.clutCache[index] = 0;
    entryStale[index] = false;
  }
  gpu.clutCacheTag4 = gpu.clutCacheTag8 = 0xffffffffu;
  stateSnapshotPending = true;
  forceFullUpload = true;
  allCpuDirty = true;
  //Draw one flat span through the real shader into a scratch VRAM pattern and verify the exact pixels.
  GPUSpan span{};
  span.x = 3; span.y = 2; span.width = 4;
  GPUDrawPush push{};
  push.flags = 128;  //Rectangle, untextured flat
  push.flatColor = 0x40 | (0x80 << 8) | (0xc0 << 16);
  if(!ensureSlotLocked()) return false;
  u32 firstSpan = (u32)active.spans.size();
  active.spans.push_back(span);
  Op op;
  op.kind = Op::Kind::Draw;
  op.firstSpan = firstSpan;
  op.spanCount = 1;
  op.draw = push;
  active.ops.push_back(op);
  if(!flushLocked()) return false;
  if(!waitAllSubmittedLocked()) return false;
  //Copy row 2 straight into the transfer mapping and inspect it.
  vk.vkResetCommandBuffer(transferCommand, 0);
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk.vkBeginCommandBuffer(transferCommand, &begin);
  VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT};
  vk.vkCmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                          1, &barrier, 0, nullptr, 0, nullptr);
  VkBufferCopy region{2ull * 4096, 0, 4096};
  vk.vkCmdCopyBuffer(transferCommand, vramDev.buffer, transfer.buffer, 1, &region);
  vk.vkEndCommandBuffer(transferCommand);
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) return false;
  if(vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull) != VK_SUCCESS) return false;
  invalidateBuffer(transfer, 0, 4096);
  const u32* row = (const u32*)transfer.mapped;
  u16 want = (u16)(0x40 >> 3) | (u16)((0x80 >> 3) << 5) | (u16)((0xc0 >> 3) << 10);
  for(u32 x = 3; x < 7; x++) if((row[x] & 0xffffu) != want) return false;
  //Leave the backend ready for real game state; GPU::power's resetFromCpu uploads it.
  stateSnapshotPending = true;
  forceFullUpload = true;
  allCpuDirty = true;
  gpuDirtyRows.fill(0);
  gpuVramDirty.store(false, std::memory_order_release);
  return true;
}

//-------------------------------------------------------------------------------------------------------------------
//Synchronisation, dirty rows, cache shadow materialisation.

static auto alignUp(VkDeviceSize value, VkDeviceSize alignment) -> VkDeviceSize {
  return (value + alignment - 1) & ~(alignment - 1);
}

auto GPUVulkan::emitBarrier(VkCommandBuffer command) -> void {
  //Matches the render pass's global (not BY_REGION) subpass self-dependency: fragment shaders read texture/cache
  //shadow data written for arbitrary pixels, so all-command no-region scopes are used. ALL_COMMANDS is a valid
  //superset under Vulkan's self-dependency rule (VUID-VkSubpassDependency-srcSubpass-02243 rejects an explicit
  //FRAGMENT_SHADER self-dependency without BY_REGION).
  VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
    VK_ACCESS_SHADER_WRITE_BIT,
    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
  vk.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                          0, 1, &barrier, 0, nullptr, 0, nullptr);
}

auto GPUVulkan::reapSlotLocked(Slot& slot) -> void {
  if(!slot.busy) return;
  if(slot.fence) {
    VkResult result = vk.vkWaitForFences(device, 1, &slot.fence, VK_TRUE, 5000000000ull);
    if(result == VK_TIMEOUT || result == VK_ERROR_DEVICE_LOST) {
      failDevice(true, "the Vulkan device stopped answering");
      return;
    }
  }
  invalidateBuffer(slot.counters, 0, slot.counters.size);
  for(auto& item : slot.pendingBlend) {
    u32 sequence = item.first;
    u32 offset = item.second;
    u32 value = (offset < 64 && slot.counters.mapped) ? ((u32*)slot.counters.mapped)[offset] : 0;
    completedBlend.emplace_back(sequence, value);
  }
  slot.pendingBlend.clear();
  slot.hasPendingBlend = false;
  slot.busy = false;
}

auto GPUVulkan::waitSlotLocked(Slot& slot) -> bool {
  if(!slot.busy) return true;
  reapSlotLocked(slot);
  return !slot.busy && !lost.load();
}

auto GPUVulkan::waitAllSubmittedLocked() -> bool {
  for(u32 index = 0; index < Slots; index++) {
    if(slots[index].busy && !waitSlotLocked(slots[index])) return false;
  }
  return !lost.load();
}

auto GPUVulkan::ensureSlotLocked() -> bool {
  if(active.open) return true;
  if(lost.load() || failed) return false;
  static thread_local u32 cursor = 0;
  for(u32 attempt = 0; attempt < Slots; attempt++) {
    u32 index = cursor;
    cursor = (cursor + 1) % Slots;
    auto& slot = slots[index];
    if(slot.busy) {
      if(!waitSlotLocked(slot)) continue;
    }
    //Reset per-batch state.
    active = {};
    active.open = true;
    active.slot = &slot;
    active.uploadState = false;
    slot.pendingBlend.clear();
    slot.hasPendingBlend = false;
    if(slot.counters.mapped) std::memset(slot.counters.mapped, 0, slot.counters.size);
    flushBuffer(slot.counters, 0, slot.counters.size);
    if(forceFullUpload) {
      allCpuDirty = true;
      forceFullUpload = false;
    }
    if(stateSnapshotPending) {
      //Snapshot the CPU caches exactly as they are before the first GPU op after a software/power/restore boundary.
      for(u32 index = 0; index < 256; index++) {
        u32 tag = gpu.textureCache[index].tag;
        active.stateTags[index] = tag;
        active.stateSnapshot[index] = tag;
        for(u32 k = 0; k < 4; k++) {
          active.stateSnapshot[256 + index * 4 + k] = gpu.textureCache[index].data[k] & 0xffffu;
        }
        active.stateSnapshot[1280 + index] = gpu.clutCache[index] & 0xffffu;
        gpuKnownTags[index] = tag;
        gpuKnownValid[index] = true;
        entryStale[index] = (tag != ~0u);
      }
      active.uploadState = true;
      stateSnapshotPending = false;
      cpuCachesAuthoritative = false;
    }
    return true;
  }
  return false;
}

auto GPUVulkan::appendStateUploadLocked() -> bool {
  if(!ensureSlotLocked()) return false;
  for(u32 index = 0; index < 256; index++) {
    u32 tag = gpu.textureCache[index].tag;
    active.stateTags[index] = tag;
    active.stateSnapshot[index] = tag;
    for(u32 k = 0; k < 4; k++) active.stateSnapshot[256 + index * 4 + k] = gpu.textureCache[index].data[k] & 0xffffu;
    active.stateSnapshot[1280 + index] = gpu.clutCache[index] & 0xffffu;
    gpuKnownTags[index] = tag;
    gpuKnownValid[index] = true;
    entryStale[index] = (tag != ~0u);
  }
  active.uploadState = true;
  stateSnapshotPending = false;
  cpuCachesAuthoritative = false;
  return true;
}

auto GPUVulkan::appendCacheUpdateLocked(const std::array<u32, 256>& newTags,
                                        const std::array<u32, 8>& dirtyMask, bool updateClut,
                                        u32 clutCount, u32 paletteX, u32 paletteY, bool keepData) -> bool {
  if(!ensureSlotLocked()) return false;
  if(active.meta.size() + 264 > MetaBytes / 4) {
    if(!flushLocked()) return false;
    if(!ensureSlotLocked()) return false;
  }
  GPUCachePush push{};
  push.metaOffset = (u32)active.meta.size();
  push.updateTexture = 1;
  push.updateClut = updateClut ? 1 : 0;
  push.clutCount = clutCount;
  push.paletteX = paletteX;
  push.paletteY = paletteY;
  push.keepData = keepData ? 1 : 0;
  for(u32 value : newTags) active.meta.push_back(value);
  for(u32 value : dirtyMask) active.meta.push_back(value);
  Op op;
  op.kind = Op::Kind::Cache;
  op.cache = push;
  active.ops.push_back(op);
  return true;
}

auto GPUVulkan::appendCacheClutOnlyLocked(u32 clutCount, u32 paletteX, u32 paletteY) -> bool {
  if(!ensureSlotLocked()) return false;
  GPUCachePush push{};
  push.metaOffset = 0;
  push.updateTexture = 0;
  push.updateClut = 1;
  push.clutCount = clutCount;
  push.paletteX = paletteX;
  push.paletteY = paletteY;
  Op op;
  op.kind = Op::Kind::Cache;
  op.cache = push;
  active.ops.push_back(op);
  return true;
}

auto GPUVulkan::flushLocked() -> bool {
  if(!active.open) return true;
  if(active.ops.empty()) {
    active.open = false;
    active.slot = nullptr;
    active.spans.clear();
    active.meta.clear();
    active.ops.clear();
    active.uploadState = false;
    return true;
  }
  if(lost.load() || failed) return false;
  auto& slot = *active.slot;
  if(slot.busy && !waitSlotLocked(slot)) return false;

  VkDeviceSize stagingUsed = 0;
  auto reserve = [&](VkDeviceSize bytes, VkDeviceSize alignment, VkDeviceSize& offset) -> bool {
    offset = alignUp(stagingUsed, alignment);
    if(offset + bytes > slot.staging.size) return false;
    stagingUsed = offset + bytes;
    return true;
  };

  struct Copy { VkBuffer dst; VkDeviceSize dstOffset; VkDeviceSize srcOffset; VkDeviceSize size; };
  std::vector<Copy> copies;
  auto stageData = [&](const void* data, VkDeviceSize bytes, VkBuffer dst, VkDeviceSize dstOffset) -> bool {
    VkDeviceSize offset;
    if(!reserve(bytes, 16, offset)) return false;
    std::memcpy(slot.staging.mapped + offset, data, (size_t)bytes);
    copies.push_back({dst, dstOffset, offset, bytes});
    return true;
  };

  std::array<u64, 8> uploadedRows{};
  bool uploadedAll = allCpuDirty;
  if(allCpuDirty) {
    uploadedRows.fill(~0ull);
    //Expanded 32-bit VRAM (u16 pixel in low half) is 2 MiB; upload in one copy.
    VkDeviceSize offset;
    if(!reserve(VramBytes, 16, offset)) {
      pendingNotice = "staging buffer overflow (VRAM upload)";
      return false;
    }
    const u16* source = (const u16*)gpu.vram.data;
    u32* destination = (u32*)(slot.staging.mapped + offset);
    for(u32 i = 0; i < 512u * 1024u; i++) destination[i] = source[i];
    copies.push_back({vramDev.buffer, 0, offset, VramBytes});
    allCpuDirty = false;
    cpuDirtyRows.fill(0);
  } else {
    for(u32 row = 0; row < 512; row++) {
      u32 word = row >> 6, bit = row & 63;
      if(!(cpuDirtyRows[word] & (1ull << bit))) continue;
      u32 end = row + 1;
      while(end < 512 && (cpuDirtyRows[end >> 6] & (1ull << (end & 63))) && (end - row) * 4096 + alignUp(stagingUsed, 16) <= slot.staging.size) end++;
      VkDeviceSize bytes = (VkDeviceSize)(end - row) * 4096;
      VkDeviceSize offset;
      if(!reserve(bytes, 16, offset)) { pendingNotice = "staging buffer overflow (row upload)"; return false; }
      const u16* source = (const u16*)gpu.vram.data + row * 1024;
      u32* destination = (u32*)(slot.staging.mapped + offset);
      for(u32 i = 0; i < (end - row) * 1024; i++) destination[i] = source[i];
      copies.push_back({vramDev.buffer, (VkDeviceSize)row * 4096, offset, bytes});
      for(u32 r = row; r < end; r++) {
        uploadedRows[r >> 6] |= 1ull << (r & 63);
        cpuDirtyRows[r >> 6] &= ~(1ull << (r & 63));
      }
      row = end - 1;
    }
  }
  if(active.uploadState) {
    if(!stageData(active.stateSnapshot.data(), StateBytes, stateDev.buffer, 0)) {
      pendingNotice = "staging buffer overflow (state upload)";
      return false;
    }
    active.uploadState = false;
  }
  if(!active.spans.empty()) {
    VkDeviceSize bytes = (VkDeviceSize)active.spans.size() * sizeof(GPUSpan);
    if(!stageData(active.spans.data(), bytes, slot.spans.buffer, 0)) {
      pendingNotice = "staging buffer overflow (spans)";
      return false;
    }
  }
  if(!active.meta.empty()) {
    VkDeviceSize bytes = (VkDeviceSize)active.meta.size() * sizeof(u32);
    if(!stageData(active.meta.data(), bytes, slot.meta.buffer, 0)) {
      pendingNotice = "staging buffer overflow (meta)";
      return false;
    }
  }
  flushBuffer(slot.staging, 0, stagingUsed);
  if(slot.counters.mapped) {
    //Zero counters before the batch executes; host-coherent memory is visible at submit.
    std::memset(slot.counters.mapped, 0, slot.counters.size);
    flushBuffer(slot.counters, 0, slot.counters.size);
  }

  vk.vkResetCommandBuffer(slot.command, 0);
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(slot.command, &begin) != VK_SUCCESS) { failDevice(false); return false; }
  auto command = slot.command;
  for(auto& copy : copies) {
    VkBufferCopy region{copy.srcOffset, copy.dstOffset, copy.size};
    vk.vkCmdCopyBuffer(command, slot.staging.buffer, copy.dst, 1, &region);
  }
  {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
    vk.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            0, 1, &barrier, 0, nullptr, 0, nullptr);
  }
  bool inPass = false;
  bool passHi = false;
  bool first = true;
  auto beginPass = [&](bool hi) -> bool {
    auto passInfo = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
    if(hi) {
      if(!hiResPass || !hiFramebuffer) return false;
      passInfo.renderPass = hiResPass;
      passInfo.framebuffer = hiFramebuffer;
      passInfo.renderArea = {{0, 0}, {hiExtentWidth, hiExtentHeight}};
    } else {
      passInfo.renderPass = renderPass;
      passInfo.framebuffer = framebuffer;
      passInfo.renderArea = {{0, 0}, {1024, 1024}};
    }
    vk.vkCmdBeginRenderPass(command, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
    inPass = true;
    passHi = hi;
    first = true;
    return true;
  };
  auto switchPass = [&](bool hi) -> bool {
    if(inPass) {
      vk.vkCmdEndRenderPass(command);
      inPass = false;
      VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
        VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
      vk.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
                              1, &barrier, 0, nullptr, 0, nullptr);
    }
    return beginPass(hi);
  };
  for(auto& op : active.ops) {
    bool opHi = op.kind == Op::Kind::HiDraw || op.kind == Op::Kind::HiPrepare;
    if(!inPass || opHi != passHi) {
      if(!switchPass(opHi)) { failDevice(false); return false; }
    } else if(!first) {
      emitBarrier(command);
    }
    first = false;
    if(op.kind == Op::Kind::Draw) {
      VkViewport viewport{0.0f, 0.0f, 1024.0f, 1024.0f, 0.0f, 1.0f};
      VkRect2D scissor{{0, 0}, {1024, 1024}};
      vk.vkCmdSetViewport(command, 0, 1, &viewport);
      vk.vkCmdSetScissor(command, 0, 1, &scissor);
      vk.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, drawPipeline);
      vk.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, drawLayout, 0, 1, &slot.set, 0, nullptr);
      vk.vkCmdPushConstants(command, drawLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPUDrawPush), &op.draw);
      vk.vkCmdDraw(command, 4, op.spanCount, 0, op.firstSpan);
    } else if(op.kind == Op::Kind::Cache) {
      VkViewport viewport{0.0f, 0.0f, 256.0f, 1.0f, 0.0f, 1.0f};
      VkRect2D scissor{{0, 0}, {256, 1}};
      vk.vkCmdSetViewport(command, 0, 1, &viewport);
      vk.vkCmdSetScissor(command, 0, 1, &scissor);
      vk.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, cachePipeline);
      vk.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, cacheLayout, 0, 1, &slot.set, 0,
                                 nullptr);
      vk.vkCmdPushConstants(command, cacheLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPUCachePush), &op.cache);
      vk.vkCmdDraw(command, 4, 1, 0, 0);
    } else if(op.kind == Op::Kind::HiPrepare) {
      VkViewport viewport{0.0f, 0.0f, (f32)hiExtentWidth, (f32)hiExtentHeight, 0.0f, 1.0f};
      VkRect2D scissor{{0, 0}, {hiExtentWidth, hiExtentHeight}};
      vk.vkCmdSetViewport(command, 0, 1, &viewport);
      vk.vkCmdSetScissor(command, 0, 1, &scissor);
      vk.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, preparePipeline);
      vk.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, hiLayout, 0, 1, &slot.hiSet, 0, nullptr);
      vk.vkCmdPushConstants(command, hiLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(GPUDrawPush), &op.draw);
      vk.vkCmdDraw(command, 4, op.spanCount, 0, 0);
    } else {
      VkViewport viewport{0.0f, 0.0f, (f32)hiExtentWidth, (f32)hiExtentHeight, 0.0f, 1.0f};
      VkRect2D scissor{{0, 0}, {hiExtentWidth, hiExtentHeight}};
      vk.vkCmdSetViewport(command, 0, 1, &viewport);
      vk.vkCmdSetScissor(command, 0, 1, &scissor);
      vk.vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, hiPipeline);
      vk.vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, hiLayout, 0, 1, &slot.hiSet, 0, nullptr);
      vk.vkCmdPushConstants(command, hiLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(GPUDrawPush), &op.draw);
      vk.vkCmdDraw(command, 4, op.spanCount, 0, op.firstSpan);
    }
  }
  if(inPass) vk.vkCmdEndRenderPass(command);
  if(vk.vkEndCommandBuffer(command) != VK_SUCCESS) { failDevice(false); return false; }

  vk.vkResetFences(device, 1, &slot.fence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &command;
  if(vk.vkQueueSubmit(queue, 1, &submit, slot.fence) != VK_SUCCESS) {
    failDevice(true, "the Vulkan queue rejected a batch");
    return false;
  }
  slot.busy = true;
  slot.hasPendingBlend = !slot.pendingBlend.empty();
  gpuDiverged = true;
  active.open = false;
  active.slot = nullptr;
  active.spans.clear();
  active.meta.clear();
  active.ops.clear();
  active.uploadState = false;
  return true;
}

auto GPUVulkan::syncToHostLocked() -> void {
  bool any = false;
  for(auto bits : gpuDirtyRows) any |= bits != 0;
  if(!any || lost.load() || failed || !device) return;
  std::lock_guard lock(backendMutex);
  //Coalesce dirty row runs.
  std::vector<std::pair<u32, u32>> runs;
  for(u32 row = 0; row < 512; row++) {
    if(!(gpuDirtyRows[row >> 6] & (1ull << (row & 63)))) continue;
    u32 end = row + 1;
    while(end < 512 && (gpuDirtyRows[end >> 6] & (1ull << (end & 63)))) end++;
    runs.emplace_back(row, end);
    row = end - 1;
  }
  VkResult result = vk.vkResetCommandBuffer(transferCommand, 0);
  if(result != VK_SUCCESS) return;
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk.vkBeginCommandBuffer(transferCommand, &begin);
  {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
      VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
      VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vk.vkCmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                            1, &barrier, 0, nullptr, 0, nullptr);
  }
  for(auto [rowStart, rowEnd] : runs) {
    VkBufferCopy region{(VkDeviceSize)rowStart * 4096, (VkDeviceSize)rowStart * 4096,
                        (VkDeviceSize)(rowEnd - rowStart) * 4096};
    vk.vkCmdCopyBuffer(transferCommand, vramDev.buffer, transfer.buffer, 1, &region);
  }
  vk.vkEndCommandBuffer(transferCommand);
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) { failDevice(true); return; }
  result = vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull);
  if(result != VK_SUCCESS) { failDevice(true); return; }
  invalidateBuffer(transfer, 0, VramBytes);
  for(auto [rowStart, rowEnd] : runs) {
    for(u32 row = rowStart; row < rowEnd; row++) {
      const u32* source = (const u32*)(transfer.mapped + (VkDeviceSize)row * 4096);
      u16* destination = (u16*)(gpu.vram.data + (VkDeviceSize)row * 2048);
      for(u32 x = 0; x < 1024; x++) destination[x] = (u16)(source[x] & 0xffffu);
    }
  }
  gpuDirtyRows.fill(0);
  gpuVramDirty.store(false, std::memory_order_release);
}

auto GPUVulkan::materialiseCachesLocked() -> void {
  if(lost.load() || failed || !device) return;
  std::lock_guard lock(backendMutex);
  vk.vkResetCommandBuffer(transferCommand, 0);
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk.vkBeginCommandBuffer(transferCommand, &begin);
  {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
      VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
      VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vk.vkCmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                            1, &barrier, 0, nullptr, 0, nullptr);
  }
  VkBufferCopy region{0, VramBytes, StateBytes};  //(stateDev -> transfer at offset VramBytes)
  vk.vkCmdCopyBuffer(transferCommand, stateDev.buffer, transfer.buffer, 1, &region);
  vk.vkEndCommandBuffer(transferCommand);
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) { failDevice(true); return; }
  VkResult result = vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull);
  if(result != VK_SUCCESS) { failDevice(true); return; }
  invalidateBuffer(transfer, VramBytes, StateBytes);
  const u32* words = (const u32*)(transfer.mapped + VramBytes);
  for(u32 index = 0; index < 256; index++) {
    gpu.textureCache[index].tag = words[index];
    for(u32 k = 0; k < 4; k++) gpu.textureCache[index].data[k] = (u16)(words[256 + index * 4 + k] & 0xffffu);
    gpu.clutCache[index] = (u16)(words[1280 + index] & 0xffffu);
    gpuKnownTags[index] = words[index];
    gpuKnownValid[index] = true;
  }
  gpuCacheShadowValid = true;
}

auto GPUVulkan::prepareForSoftware() -> void {
  std::lock_guard lock(backendMutex);
  if(lost.load() || failed) {
    gpuDiverged = false;
    return;
  }
  if(active.open) flushLocked();
  if(!waitAllSubmittedLocked()) return;
  syncToHostLocked();
  if(!cpuCachesAuthoritative) materialiseCachesLocked();
  gpuDiverged = false;
  hostStateFresh = true;
  stateSnapshotPending = true;
  forceFullUpload = true;
  allCpuDirty = true;
  hiResOwned.fill(0);
  for(u32 index = 0; index < 256; index++) entryStale[index] = gpu.textureCache[index].tag != ~0u;
}

auto GPUVulkan::noteSoftwareRender() -> void {
  std::lock_guard lock(backendMutex);
  cpuCachesAuthoritative = true;
  allCpuDirty = true;
  stateSnapshotPending = true;
  forceFullUpload = true;
  gpuDiverged = false;
  hostStateFresh = true;
  hiResOwned.fill(0);
  for(u32 index = 0; index < 256; index++) entryStale[index] = gpu.textureCache[index].tag != ~0u;
}

auto GPUVulkan::resetFromCpu() -> void {
  std::lock_guard lock(backendMutex);
  if(device && !lost.load()) {
    if(active.open) { active.open = false; active.slot = nullptr; active.spans.clear(); active.meta.clear(); active.ops.clear(); }
    vk.vkQueueWaitIdle(queue);
    for(u32 index = 0; index < Slots; index++) {
      auto& slot = slots[index];
      if(slot.busy) {
        //Any completed GPU work from before a power-on is discarded with the old game state.
        slot.busy = false;
        slot.pendingBlend.clear();
        slot.hasPendingBlend = false;
      }
    }
  }
  gpuDirtyRows.fill(0);
  gpuVramDirty.store(false, std::memory_order_release);
  cpuDirtyRows.fill(0);
  allCpuDirty = true;
  forceFullUpload = true;
  stateSnapshotPending = true;
  gpuDiverged = false;
  hostStateFresh = true;
  gpuCacheShadowValid = false;
  for(u32 index = 0; index < 256; index++) entryStale[index] = false;
  completedBlend.clear();
  active = {};
  scanParams.valid = false;
  lastShotValid = false;
  lastShotPixels.clear();
  hiResOwned.fill(0);
}

auto GPUVulkan::collectBlend(u32 sequence) -> u32 {
  std::lock_guard lock(backendMutex);
  for(auto it = completedBlend.begin(); it != completedBlend.end(); ++it) {
    if(it->first == sequence) {
      u32 value = it->second;
      completedBlend.erase(it);
      return value;
    }
  }
  //The batch may still be in flight; find the slot holding it and wait for its fence.
  for(u32 index = 0; index < Slots; index++) {
    auto& slot = slots[index];
    if(!slot.busy) continue;
    bool holds = false;
    for(auto& item : slot.pendingBlend) if(item.first == sequence) { holds = true; break; }
    if(!holds) continue;
    reapSlotLocked(slot);
    if(lost.load()) return 0;
    for(auto it = completedBlend.begin(); it != completedBlend.end(); ++it) {
      if(it->first == sequence) {
        u32 value = it->second;
        completedBlend.erase(it);
        return value;
      }
    }
  }
  return 0;
}


//-------------------------------------------------------------------------------------------------------------------
//Exact 1x draw recording (CPU span setup, software cache simulation, GPU batch ops).

static constexpr s32 IntMin = -2147483647 - 1;
static constexpr s32 IntMax = 2147483647;

static alwaysinline auto arshift12(const s32 value) -> s32 {
  if(value >= 0) return (s32)((u32)value >> 12);
  return ~((s32)((u32)(~value) >> 12));
}

static alwaysinline auto spanValue(s32 start, s32 delta, s32 offset) -> s32 {
  return (s32)((u32)start + (u32)offset * (u32)delta);
}

static alwaysinline auto fitsSpan(s32 start, s32 delta, s32 width) -> bool {
  if(width <= 0) return true;
  s64 last = (s64)start + (s64)delta * (width - 1);
  return (s64)start >= IntMin && (s64)start <= IntMax && last >= IntMin && last <= IntMax;
}

auto GPU::vulkanBeginCapture() -> void {
  if(!vulkan) return;
  vulkan->captureSpans.clear();
  vulkan->captureGroups.clear();
  vulkan->captureHiSpans.clear();
  vulkan->captureHiGroups.clear();
  vulkan->captureFailed = false;
  vulkan->hiCaptureFailed = false;
  vulkanCapturing = true;
}

auto GPU::vulkanBeginGroup() -> void {
  if(!vulkan || !vulkanCapturing) return;
  if(vulkanCapturingHi) vulkan->captureHiGroups.push_back((u32)vulkan->captureHiSpans.size());
  else vulkan->captureGroups.push_back((u32)vulkan->captureSpans.size());
}

auto GPU::vulkanCaptureSpan(u32 flags, s32 x, s32 y, s32 width, s32 drx, s32 dgx, s32 dbx,
                            s32 dux, s32 dvx, s32 rPoint, s32 gPoint, s32 bPoint, s32 uPoint, s32 vPoint) -> void {
  (void)flags;
  if(!vulkan || !vulkanCapturing) return;
  if(width <= 0) return;
  GPUSpan span;
  span.x = x; span.y = y; span.width = width;
  span.drx = drx; span.dgx = dgx; span.dbx = dbx; span.dux = dux; span.dvx = dvx;
  span.rPoint = rPoint; span.gPoint = gPoint; span.bPoint = bPoint;
  span.uPoint = uPoint; span.vPoint = vPoint;
  vulkan->captureSpans.push_back(span);
}

auto GPU::vulkanCaptureHiSpan(u32 flags, s32 x, s32 y, s32 width, s32 drx, s32 dgx, s32 dbx,
                              s32 dux, s32 dvx, s32 rPoint, s32 gPoint, s32 bPoint, s32 uPoint, s32 vPoint) -> void {
  (void)flags;
  if(!vulkan || !vulkanCapturing || !vulkanCapturingHi) return;
  if(width <= 0) return;
  GPUSpan span;
  span.x = x; span.y = y; span.width = width;
  span.drx = drx; span.dgx = dgx; span.dbx = dbx; span.dux = dux; span.dvx = dvx;
  span.rPoint = rPoint; span.gPoint = gPoint; span.bPoint = bPoint;
  span.uPoint = uPoint; span.vPoint = vPoint;
  vulkan->captureHiSpans.push_back(span);
}

auto GPU::vulkanCaptureFail() -> void {
  if(vulkan) {
    if(vulkanCapturingHi) vulkan->hiCaptureFailed = true;
    else vulkan->captureFailed = true;
  }
}

auto GPUVulkan::tryExecute(GPU::Render& render) -> bool {
  std::lock_guard lock(backendMutex);
  const u32 command = render.command;
  if(lost.load() || failed) {
    if(gpuDiverged) prepareForSoftware();
    return false;
  }
  if(suspended.load()) {
    if(gpuDiverged || active.open) prepareForSoftware();
    return false;
  }
  if(resumeFullSync.exchange(false)) {
    stateSnapshotPending = true;
    forceFullUpload = true;
    allCpuDirty = true;
    cpuCachesAuthoritative = true;
    for(u32 index = 0; index < 256; index++) entryStale[index] = gpu.textureCache[index].tag != ~0u;
  }
  if(gpu.fill.active) {
    if(gpuDiverged || active.open) prepareForSoftware();
    return false;
  }
  if(command == 0x102 || command == 0x103) {
    if(command == 0x102) gpu.invalidateTextureCache();
    else gpu.invalidateCache();
    //Keep the GPU texture cache data words intact (software invalidateCache() clears tags only); emit a
    //tags-only cache shadow update in stream order.
    std::array<u32, 256> newTags;
    for(u32 i = 0; i < 256; i++) { newTags[i] = gpu.textureCache[i].tag; entryStale[i] = false; }
    if(!ensureSlotLocked()) return false;
    std::array<u32, 8> zero{};
    if(!appendCacheUpdateLocked(newTags, zero, false, 0, 0, 0, true)) return false;
    for(u32 i = 0; i < 256; i++) gpuKnownTags[i] = newTags[i];
    cpuCachesAuthoritative = false;
    return true;
  }
  if(command < 0x20 || command > 0x7f) {
    if(gpuDiverged || active.open) prepareForSoftware();
    return false;
  }

  //Capture the exact spans the software geometry would draw (renderer.cpp checks gpu.vulkanCapturing).
  gpu.vulkanBeginCapture();
  gpu.vulkanCapturing = true;
  render.execute();
  gpu.vulkanCapturing = false;
  bool failedCapture = captureFailed;
  const u32 totalSpans = (u32)captureSpans.size();
  const auto& groups = captureGroups;
  captureFailed = false;

  const bool hiWanted = internalScale > 1 && hiResImage != VK_NULL_HANDLE && hiResPass && hiFramebuffer;
  const s32 hiScale = hiWanted ? (s32)internalScale : 1;
  bool hiCaptured = false;
  if(hiWanted) {
    captureHiSpans.clear();
    captureHiGroups.clear();
    this->hiCaptureFailed = false;
    GPU::Render hi = render;
    hi.v0.x *= hiScale; hi.v0.y *= hiScale;
    hi.v1.x *= hiScale; hi.v1.y *= hiScale;
    hi.v2.x *= hiScale; hi.v2.y *= hiScale;
    hi.v3.x *= hiScale; hi.v3.y *= hiScale;
    hi.drawingAreaOriginX1 *= hiScale;
    hi.drawingAreaOriginY1 *= hiScale;
    hi.drawingAreaOriginX2 = (hi.drawingAreaOriginX2 + 1) * hiScale - 1;
    hi.drawingAreaOriginY2 = (hi.drawingAreaOriginY2 + 1) * hiScale - 1;
    hi.drawingAreaOffsetX *= hiScale;
    hi.drawingAreaOffsetY *= hiScale;
    if(command >= 0x60 && command <= 0x7f) {
      hi.size.w *= hiScale;
      hi.size.h *= hiScale;
    }
    gpu.vulkanCapturing = true;
    gpu.vulkanCapturingHi = true;
    gpu.vulkanCaptureScale = (u32)hiScale;
    hi.execute();
    gpu.vulkanCapturingHi = false;
    gpu.vulkanCaptureScale = 1;
    gpu.vulkanCapturing = false;
    hiCaptured = true;
  }

  //Effective flags matching Render::execute's template arguments.
  u32 flags = 0;
  bool textured = false;
  if(command >= 0x20 && command <= 0x3f) {
    u32 base = (command & 1u) | (command & 2u) | (command & 4u) | (command & 0x10u ? 8u : 0u);
    bool shade = (base & 8u) != 0, texture = (base & 4u) != 0, raw = (base & 1u) != 0;
    u32 ditherBit = ((shade && !(texture && raw)) || (texture && !raw)) ? 16u : 0u;
    flags = base | ditherBit;
  } else if(command >= 0x40 && command <= 0x5f) {
    flags = (command & 0x02 ? 2u : 0u) | (command & 0x10 ? 8u : 0u) | 16u | 8u | 64u;
  } else {
    flags = (command & 0x07) | 128u;
  }
  textured = (flags & 4) != 0;

  GPUDrawPush push{};
  push.flags = flags;
  push.dithering = render.dithering ? 1u : 0u;
  push.semi = render.semiTransparency;
  push.textureDepth = render.textureDepth;
  push.pageBaseX = render.texturePageBaseX;
  push.pageBaseY = render.texturePageBaseY;
  push.paletteX = render.texturePaletteX;
  push.paletteY = render.texturePaletteY;
  push.texelMaskX = render.texelMaskX;
  push.texelMaskY = render.texelMaskY;
  push.texelOffsetX = render.texelOffsetX;
  push.texelOffsetY = render.texelOffsetY;
  push.texelErrorMask = ((flags & 128u) && textured)
    ? ((!render.textureFlipX && (render.v0.u & 1)) ? (render.textureDepth < 2 ? 0x07u : 0x03u) : 0u)
    : 0u;
  push.flatColor = (u32)render.v0.r | ((u32)render.v0.g << 8) | ((u32)render.v0.b << 16);
  push.checkMask = render.checkMaskBit ? 1u : 0u;
  push.forceMask = render.forceMaskBit ? 1u : 0u;
  push.counterSlot = 0;
  push.hiScale = 1;
  push.metaOffset = 0;

  if(totalSpans > SpansBytes / sizeof(GPUSpan)) failedCapture = true;
  for(auto& span : captureSpans) {
    if(span.x < 0 || span.y < 0 || span.x > 1023 || span.y > 1023 || span.width <= 0 ||
       span.x + span.width > 1024) { failedCapture = true; break; }
    if(flags & 8u) {
      if(!fitsSpan(span.rPoint, span.drx, span.width) ||
         !fitsSpan(span.gPoint, span.dgx, span.width) ||
         !fitsSpan(span.bPoint, span.dbx, span.width)) { failedCapture = true; break; }
    }
    if(textured) {
      if(!fitsSpan(span.uPoint, span.dux, span.width) ||
         !fitsSpan(span.vPoint, span.dvx, span.width)) { failedCapture = true; break; }
    }
  }
  const u32 totalHiSpans = hiCaptured ? (u32)captureHiSpans.size() : 0;
  std::array<u64, 4> drawTiles{};
  if(hiCaptured) {
    if(this->hiCaptureFailed) failedCapture = true;
    this->hiCaptureFailed = false;
    if(captureHiGroups.size() != groups.size()) failedCapture = true;
    if(totalHiSpans > SpansBytes / sizeof(GPUSpan)) failedCapture = true;
    const s32 limitX = 1024 * hiScale;
    const s32 limitY = 1024 * hiScale;
    for(auto& span : captureHiSpans) {
      if(span.x < 0 || span.y < 0 || span.x >= limitX || span.y >= limitY || span.width <= 0 ||
         span.x + span.width > limitX) { failedCapture = true; break; }
      if(flags & 8u) {
        if(!fitsSpan(span.rPoint, span.drx, span.width) ||
           !fitsSpan(span.gPoint, span.dgx, span.width) ||
           !fitsSpan(span.bPoint, span.dbx, span.width)) { failedCapture = true; break; }
      }
      if(textured && !(flags & 128u)) {
        if(!fitsSpan(span.uPoint, span.dux, span.width) ||
           !fitsSpan(span.vPoint, span.dvx, span.width)) { failedCapture = true; break; }
      }
      s32 srcX0 = span.x / hiScale;
      s32 srcX1 = (span.x + span.width - 1) / hiScale;
      s32 srcY = ((span.y % (512 * hiScale)) + 512 * hiScale) % (512 * hiScale) / hiScale;
      u32 ty = (u32)((srcY / 32) & 15);
      s32 tx0 = std::clamp(srcX0 / 64, 0, 15);
      s32 tx1 = std::clamp(srcX1 / 64, 0, 15);
      for(s32 tx = tx0; tx <= tx1; tx++) {
        u32 tile = ty * 16 + (u32)tx;
        drawTiles[tile >> 6] |= 1ull << (tile & 63);
      }
    }
  }
  if(failedCapture) {
    prepareForSoftware();
    return false;
  }

  //Destination row coverage (VRAM row = screen y & 511).
  std::array<s32, 512> rowMin;
  std::array<s32, 512> rowMax;
  rowMin.fill(0x40000000);
  rowMax.fill(-1);
  for(auto& span : captureSpans) {
    u32 row = (u32)span.y & 511u;
    if(span.x < rowMin[row]) rowMin[row] = span.x;
    if(span.x + span.width - 1 > rowMax[row]) rowMax[row] = span.x + span.width - 1;
  }

  //Snapshot software cache state before this draw.
  std::array<u32, 256> preTags;
  std::array<bool, 256> preStale;
  for(u32 i = 0; i < 256; i++) {
    preTags[i] = gpu.textureCache[i].tag;
    preStale[i] = entryStale[i];
  }
  std::array<u32, 256> tags = preTags;
  std::array<u32, 8> dirtyMask{};
  u32 tag4 = gpu.clutCacheTag4, tag8 = gpu.clutCacheTag8;
  u64 cyclesDelta = 0;
  bool clutLoad = false;
  u32 clutCount = 0;
  bool overlap = false;
  bool staleEvicted = false;

  if(textured && render.textureDepth < 2) {
    u32 tag = ((render.texturePaletteY << 6) | (render.texturePaletteX >> 4)) & 0x7fff;
    if(render.textureDepth == 0) {
      if(tag4 != tag) {
        tag4 = tag;
        cyclesDelta += (u32)(16 * CpuToGpuClocks);
        clutLoad = true;
        clutCount = 16;
      }
    } else {
      if(tag8 != tag) {
        tag8 = tag;
        tag4 = tag;
        cyclesDelta += (u32)(256 * CpuToGpuClocks);
        clutLoad = true;
        clutCount = 256;
      } else if(tag4 != tag) {
        tag4 = tag;
        cyclesDelta += (u32)(16 * CpuToGpuClocks);
        clutLoad = true;
        clutCount = 16;
      }
    }
  }

  if(textured) {
    const u32 depth = render.textureDepth;
    const u32 errorMask = push.texelErrorMask;
    for(auto& span : captureSpans) {
      for(s32 k = 0; k < span.width; k++) {
        if(overlap && staleEvicted) break;
        u32 ux = (u32)arshift12(spanValue(span.uPoint, span.dux, k));
        u32 uy = (u32)arshift12(spanValue(span.vPoint, span.dvx, k));
        u32 tx = ux & 0xff;
        u32 ty = ((uy & 0xff) & render.texelMaskY) | render.texelOffsetY;
        ty &= 0xff;
        if((flags & 128u) && errorMask && (tx & errorMask) == 0) {
          tx = (tx - 1) & 0xff;
          tx = (tx & render.texelMaskX | render.texelOffsetX) & 0xff;
          if(depth == 0 && !(tx & 8)) tx = (tx + 1) & 0xff;
        } else {
          tx = (tx & render.texelMaskX | render.texelOffsetX) & 0xff;
        }
        u32 byteX;
        if(depth == 0) byteX = (tx >> 1) + (render.texturePageBaseX << 1);
        else if(depth == 1) byteX = tx + (render.texturePageBaseX << 1);
        else byteX = (tx + render.texturePageBaseX) << 1;
        u32 rowY = ty + render.texturePageBaseY;
        u32 bX = byteX & 2047;
        u32 cacheIndex = depth == 0
          ? (((bX >> 3) & 3) | ((rowY << 2) & 0xfc))
          : (((bX >> 3) & 7) | ((rowY << 3) & 0xf8));
        u32 tag = (rowY << 11) | (bX & 0x7f8);
        u32 localTag = tags[cacheIndex];
        if(preStale[cacheIndex] && preTags[cacheIndex] == tag && localTag != preTags[cacheIndex])
          staleEvicted = true;
        if(localTag != tag) {
          cyclesDelta += 13;
          tags[cacheIndex] = tag;
          dirtyMask[cacheIndex >> 5] |= 1u << (cacheIndex & 31);
        }
        if(tag < 0x100000) {
          u32 row = tag >> 11;
          u32 base = ((tag & 0x7f8) >> 1) & 0x3fcu;
          if(rowMin[row] <= (s32)base + 3 && rowMax[row] >= (s32)base) overlap = true;
        }
      }
    }
  }

  if(overlap || staleEvicted) {
    prepareForSoftware();
    return false;
  }

  //Decide whether there is any GPU state change to record.
  bool tagsChanged = false;
  bool dirtyAny = false;
  for(u32 i = 0; i < 256; i++) if(tags[i] != preTags[i]) tagsChanged = true;
  for(u32 i = 0; i < 8; i++) if(dirtyMask[i]) dirtyAny = true;
  bool hasDraw = totalSpans > 0 && !groups.empty();
  bool hasClut = clutLoad;
  bool alphaRect = textured && (flags & 2u) && (flags & 128u);
  bool hiDrawActive = hasDraw && hiCaptured && totalHiSpans > 0;
  std::vector<u32> newTileList;
  if(hiDrawActive) {
    for(u32 tile = 0; tile < 256; tile++) {
      bool marked = (drawTiles[tile >> 6] >> (tile & 63)) & 1ull;
      bool owned = (hiResOwned[tile >> 6] >> (tile & 63)) & 1ull;
      if(marked && !owned) newTileList.push_back(tile);
    }
  }

  //Update staleness flags for the next draw's conservative eviction check.
  std::array<bool, 256> postStale = preStale;
  for(u32 i = 0; i < 256; i++) {
    bool loaded = (tags[i] != preTags[i]) || ((dirtyMask[i >> 5] >> (i & 31)) & 1u);
    if(loaded) postStale[i] = false;
    else if(tags[i] != ~0u && tags[i] < 0x100000) {
      u32 row = tags[i] >> 11;
      u32 base = ((tags[i] & 0x7f8) >> 1) & 0x3fcu;
      if(rowMin[row] <= (s32)base + 3 && rowMax[row] >= (s32)base) postStale[i] = true;
    }
  }

  if(!hasDraw && !tagsChanged && !dirtyAny && !hasClut) {
    //No GPU ops recorded; still commit timing and cache tag state.
    gpu.renderer.textureCycles += (u32)cyclesDelta;
    for(u32 i = 0; i < 256; i++) gpu.textureCache[i].tag = tags[i];
    gpu.clutCacheTag4 = tag4;
    gpu.clutCacheTag8 = tag8;
    for(u32 i = 0; i < 256; i++) entryStale[i] = postStale[i];
    return true;
  }

  if(alphaRect && active.open) {
    if(!flushLocked()) return false;
  }
  //Flush if the batch cannot fit this draw's spans/meta.
  u32 neededMeta = (u32)(tagsChanged || dirtyAny ? 264 : (hasClut ? 0 : 0));
  u32 hiSpansNeeded = hiDrawActive ? totalHiSpans : 0;
  u32 tileMetaNeeded = hiDrawActive ? (u32)newTileList.size() : 0;
  if(alphaRect || (active.open &&
     (active.spans.size() + totalSpans + hiSpansNeeded > SpansBytes / sizeof(GPUSpan) ||
      active.meta.size() + neededMeta + tileMetaNeeded + 264 > MetaBytes / 4))) {
    if(active.open && !flushLocked()) return false;
  }

  //Snapshot all state this draw can mutate BEFORE acquiring/opening the batch or committing cache tags/timing.
  //Every fallible GPU append/flush restores this snapshot on failure so the software fallback neither double-counts
  //textureCycles nor corrupts cache tags, and partial ops/pendingBlend from this draw are discarded.
  const u32 savedTextureCycles = gpu.renderer.textureCycles;
  const u32 savedClutTag4 = gpu.clutCacheTag4;
  const u32 savedClutTag8 = gpu.clutCacheTag8;
  const auto savedGpuKnownTags = gpuKnownTags;
  const auto savedGpuKnownValid = gpuKnownValid;
  const bool savedCpuCachesAuthoritative = cpuCachesAuthoritative;
  const bool savedStateSnapshotPending = stateSnapshotPending;
  const bool savedForceFullUpload = forceFullUpload;
  const bool savedAllCpuDirty = allCpuDirty;
  const auto savedCpuDirtyRows = cpuDirtyRows;
  const auto savedGpuDirtyRows = gpuDirtyRows;
  const bool savedGpuVramDirty = gpuVramDirty.load(std::memory_order_acquire);
  const bool savedGpuDiverged = gpuDiverged;
  const bool savedHostStateFresh = hostStateFresh;
  const auto savedHiResOwned = hiResOwned;
  const bool savedActiveOpen = active.open;
  Slot* const savedActiveSlot = active.slot;
  const size_t savedSpansSize = active.spans.size();
  const size_t savedMetaSize = active.meta.size();
  const size_t savedOpsSize = active.ops.size();
  const bool savedUploadState = active.uploadState;
  const size_t savedPendingBlendSize = savedActiveSlot ? savedActiveSlot->pendingBlend.size() : 0;
  const bool savedHasPendingBlend = savedActiveSlot ? savedActiveSlot->hasPendingBlend : false;
  const bool copyActiveSnapshot = savedActiveOpen && stateSnapshotPending;
  std::array<u32, 1536> savedStateSnapshot{};
  std::array<u32, 256> savedStateTags{};
  if(copyActiveSnapshot) {
    savedStateSnapshot = active.stateSnapshot;
    savedStateTags = active.stateTags;
  }
  auto rollback = [&]() -> void {
    gpu.renderer.textureCycles = savedTextureCycles;
    for(u32 i = 0; i < 256; i++) {
      gpu.textureCache[i].tag = preTags[i];
      entryStale[i] = preStale[i];
      gpuKnownTags[i] = savedGpuKnownTags[i];
      gpuKnownValid[i] = savedGpuKnownValid[i];
    }
    gpu.clutCacheTag4 = savedClutTag4;
    gpu.clutCacheTag8 = savedClutTag8;
    cpuCachesAuthoritative = savedCpuCachesAuthoritative;
    stateSnapshotPending = savedStateSnapshotPending;
    forceFullUpload = savedForceFullUpload;
    allCpuDirty = savedAllCpuDirty;
    cpuDirtyRows = savedCpuDirtyRows;
    gpuDirtyRows = savedGpuDirtyRows;
    gpuVramDirty.store(savedGpuVramDirty, std::memory_order_release);
    gpuDiverged = savedGpuDiverged;
    hostStateFresh = savedHostStateFresh;
    hiResOwned = savedHiResOwned;
    if(savedActiveOpen) {
      active.open = true;
      active.slot = savedActiveSlot;
      active.spans.resize(savedSpansSize);
      active.meta.resize(savedMetaSize);
      active.ops.resize(savedOpsSize);
      active.uploadState = savedUploadState;
      if(copyActiveSnapshot) {
        active.stateSnapshot = savedStateSnapshot;
        active.stateTags = savedStateTags;
      }
      if(savedActiveSlot) {
        savedActiveSlot->pendingBlend.resize(savedPendingBlendSize);
        savedActiveSlot->hasPendingBlend = savedHasPendingBlend;
      }
    } else {
      if(active.slot) {
        active.slot->pendingBlend.clear();
        active.slot->hasPendingBlend = false;
      }
      active = {};
    }
  };
  auto failRecording = [&]() -> bool {
    rollback();
    prepareForSoftware();
    return false;
  };

  //Acquire the batch/snapshot CPU cache state BEFORE committing this draw's simulated tags, so the snapshot
  //holds the pre-draw cache state the shader reads.
  if(!ensureSlotLocked()) return failRecording();
  if(stateSnapshotPending) {
    if(!appendStateUploadLocked()) return failRecording();
  }

  //Pre-draw sync of the GPU cache shadow tags/CLUT snapshot.
  bool preSync = false;
  for(u32 i = 0; i < 256; i++) if(gpuKnownTags[i] != preTags[i]) preSync = true;
  if(preSync) {
    std::array<u32, 8> zero{};
    if(!appendCacheUpdateLocked(preTags, zero, false, 0, 0, 0)) return failRecording();
    for(u32 i = 0; i < 256; i++) gpuKnownTags[i] = preTags[i];
  }
  if(hasClut) {
    if(!appendCacheClutOnlyLocked(clutCount, render.texturePaletteX, render.texturePaletteY)) return failRecording();
  }
  if(hasDraw) {
    if(tileMetaNeeded) {
      u32 offset = (u32)active.meta.size();
      for(u32 tile : newTileList) active.meta.push_back(tile);
      Op prepare;
      prepare.kind = Op::Kind::HiPrepare;
      prepare.firstSpan = offset;
      prepare.spanCount = tileMetaNeeded;
      prepare.draw = push;
      prepare.draw.hiScale = (u32)hiScale;
      prepare.draw.metaOffset = offset;
      active.ops.push_back(prepare);
    }
    u32 groupCount = (u32)groups.size();
    for(u32 gi = 0; gi < groupCount; gi++) {
      u32 start = groups[gi];
      u32 end = gi + 1 < groupCount ? groups[gi + 1] : totalSpans;
      if(end <= start) continue;
      u32 firstSpan = (u32)active.spans.size();
      active.spans.insert(active.spans.end(), captureSpans.begin() + start, captureSpans.begin() + end);
      Op op;
      op.kind = Op::Kind::Draw;
      op.firstSpan = firstSpan;
      op.spanCount = end - start;
      op.draw = push;
      active.ops.push_back(op);
      if(hiDrawActive) {
        u32 hiStart = captureHiGroups[gi];
        u32 hiEnd = gi + 1 < groupCount ? captureHiGroups[gi + 1] : totalHiSpans;
        if(hiEnd > hiStart) {
          u32 firstHiSpan = (u32)active.spans.size();
          active.spans.insert(active.spans.end(), captureHiSpans.begin() + hiStart,
                              captureHiSpans.begin() + hiEnd);
          Op hiOp;
          hiOp.kind = Op::Kind::HiDraw;
          hiOp.firstSpan = firstHiSpan;
          hiOp.spanCount = hiEnd - hiStart;
          hiOp.draw = push;
          hiOp.draw.hiScale = (u32)hiScale;
          active.ops.push_back(hiOp);
        }
      }
    }
  }
  //Post-draw cache shadow refresh (tags and reloaded dirty entries).
  if(tagsChanged || dirtyAny) {
    if(!appendCacheUpdateLocked(tags, dirtyMask, false, 0, 0, 0)) return failRecording();
    for(u32 i = 0; i < 256; i++) gpuKnownTags[i] = tags[i];
  }
  if(alphaRect) {
    u32 sequence = gpu.renderer.completedSequence.load(std::memory_order_relaxed) + 1;
    active.slot->pendingBlend.emplace_back(sequence, 0);
  }
  //Test hook: simulate a fallible recording failure at the point just before the final flush/commit.
  if(testFailNextRecord.exchange(false, std::memory_order_acq_rel)) {
    testRecordFailures.fetch_add(1, std::memory_order_relaxed);
    return failRecording();
  }
  if(alphaRect) {
    if(!flushLocked()) return failRecording();
  }

  //All fallible calls succeeded: now commit CPU cache tags, staleness, timing and dirty-row bookkeeping.
  gpu.renderer.textureCycles += (u32)cyclesDelta;
  for(u32 i = 0; i < 256; i++) gpu.textureCache[i].tag = tags[i];
  gpu.clutCacheTag4 = tag4;
  gpu.clutCacheTag8 = tag8;
  for(u32 i = 0; i < 256; i++) entryStale[i] = postStale[i];
  if(hasDraw) {
    //Mark GPU-written rows for later CPU readback.
    for(u32 row = 0; row < 512; row++) {
      if(rowMax[row] >= 0) gpuDirtyRows[row >> 6] |= 1ull << (row & 63);
    }
    gpuVramDirty.store(true, std::memory_order_release);
    if(hiDrawActive) {
      for(u32 index = 0; index < 4; index++) hiResOwned[index] |= drawTiles[index];
    }
  }
  cpuCachesAuthoritative = false;
  return true;
}

auto GPUVulkan::noteHostWriteLocked() -> void {
  allCpuDirty = true;
  forceFullUpload = true;
  gpuDiverged = false;
  hostStateFresh = true;
  for(u32 index = 0; index < 256; index++) entryStale[index] = gpu.textureCache[index].tag != ~0u;
}


//-------------------------------------------------------------------------------------------------------------------
//GPU wrapper methods (renderer.cpp, gp0.cpp, serialization.cpp, scanout.cpp and system.cpp call these).

auto GPU::initializeVulkan() -> bool {
  if(vulkan) return true;
  if(!rendererRequestVulkan) return false;
  u32 requestedScale = std::clamp<u32>(internalScale, 1, 4);
  std::string failure;
  auto* backend = new GPUVulkan(*this);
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
  //Window might have been handed over before the backend existed; keep the system's retained window alive under
  //windowMutex while the backend acquires its own reference and swaps to it.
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

auto GPU::rendererVulkanLost() const -> bool {
  return vulkan && vulkan->lost.load();
}

auto GPU::rendererVulkanNotice() -> string {
  if(!vulkan) return rendererLastNotice;
  if(!vulkan->pendingNotice.empty()) {
    rendererLastNotice = vulkan->pendingNotice.c_str();
    vulkan->pendingNotice.clear();
  }
  return rendererLastNotice;
}

auto GPU::executeRender(Render& render) -> void {
  if(vulkan) {
    if(vulkan->tryExecute(render)) return;
    render.execute();
    vulkan->noteSoftwareRender();
    return;
  }
  render.execute();
}

auto GPU::vulkanRunAhead(u32 frames) -> void {
  system.runAheadFrames = frames;
  if(!vulkan) return;
  if(frames > 0 && !vulkan->suspended.load(std::memory_order_acquire)) {
    //Leaving the GPU path for Run-Ahead: sync VRAM back to the CPU mirror, free the hi-res target and
    //unconditionally disconnect the Android swapchain/surface before the next software frame locks the window.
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
    //Re-enable: next GPU draw uploads the current software state cleanly; restore the configured hi-res target.
    vulkan->resumeFullSync.store(true);
    vulkan->stateSnapshotPending = true;
    vulkan->forceFullUpload = true;
    vulkan->allCpuDirty = true;
    vulkan->cpuCachesAuthoritative = true;
    vulkan->hiResOwned.fill(0);
    vulkan->presentingActive = false;  //presenting resumes once the surface is shown again
    if(vulkan->desiredScale > 1) vulkan->setInternalResolution(vulkan->desiredScale);
  }
  if(!wasSuspended && nowSuspended) {
    vulkan->releaseHiResTargetLocked();
    vulkan->destroySurface();
    vulkan->presentingActive = false;
  }
}

auto GPU::vulkanCollectBlend(u32 sequence) -> u32 {
  if(!vulkan) return 0;
  return vulkan->collectBlend(sequence);
}

auto GPU::vramSyncToHostIfDirty() -> void {
  if(!vulkan) return;
  if(!vulkan->gpuVramDirty.load(std::memory_order_acquire)) return;
  vramSyncToHost();
}

auto GPU::vulkanCaptureCachesBeforeReset() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  if(vulkan->active.open) vulkan->flushLocked();
  if(vulkan->lost.load() || vulkan->failed) return;
  if(!vulkan->waitAllSubmittedLocked()) return;
  vulkan->materialiseCachesLocked();
  vulkan->cpuCachesAuthoritative = false;
  vulkan->gpuDiverged = false;
}

auto GPU::vulkanBeforeSerialize() -> void {
  if(!vulkan) return;
  renderer.synchronize();
  vramSyncToHost();
  std::lock_guard lock(vulkan->backendMutex);
  if(!vulkan->active.open) {
    if(!vulkan->cpuCachesAuthoritative) vulkan->materialiseCachesLocked();
  }
}

auto GPU::vulkanAfterRestore() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  vulkan->active = {};
  vulkan->gpuDirtyRows.fill(0);
  vulkan->gpuVramDirty.store(false, std::memory_order_release);
  vulkan->cpuDirtyRows.fill(0);
  vulkan->allCpuDirty = true;
  vulkan->forceFullUpload = true;
  vulkan->stateSnapshotPending = true;
  vulkan->cpuCachesAuthoritative = true;
  vulkan->gpuDiverged = false;
  vulkan->hostStateFresh = true;
  vulkan->hiResOwned.fill(0);
  for(u32 i = 0; i < 256; i++) vulkan->entryStale[i] = gpu.textureCache[i].tag != ~0u;
}

auto GPU::vulkanPrepareFillStart() -> void {
  if(!vulkan) return;
  vramHostPrepareWrite();
  vulkan->allCpuDirty = true;
}

auto GPU::vulkanFillFinished() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  vulkan->invalidateHiResRect(fill.x, fill.y, fill.width, fill.height);
  vulkan->noteHostWriteLocked();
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
    vulkan->stateSnapshotPending = true;
    vulkan->forceFullUpload = true;
    vulkan->allCpuDirty = true;
    vulkan->cpuCachesAuthoritative = true;
    vulkan->hiResOwned.fill(0);
    vulkan->presentingActive = false;
    if(vulkan->desiredScale > 1) vulkan->setInternalResolution(vulkan->desiredScale);
  }
  if(nowSuspended) vulkan->presentingActive.store(false, std::memory_order_release);
}

auto GPU::vulkanSuspendForSoftware() -> void {
  if(!vulkan) return;
  renderer.synchronize();
  std::lock_guard lock(vulkan->backendMutex);
  if(!vulkan->lost.load() && !vulkan->failed) {
    if(vulkan->active.open) vulkan->flushLocked();
    if(vulkan->waitAllSubmittedLocked()) {
      //Sync canonical VRAM back to the CPU mirror before any software frame locks the shared ANativeWindow.
      vulkan->prepareForSoftware();
    }
  }
  //Unconditionally release the hi-res target and disconnect the VkSurface/VkSwapchain, including on a lost/failed
  //device, so Software can always take the shared ANativeWindow BufferQueue producer.
  vulkan->releaseHiResTargetLocked();
  vulkan->destroySurface();
  vulkan->suspended.store(true, std::memory_order_release);
  vulkan->presentingActive.store(false, std::memory_order_release);
}

auto GPU::vulkanSetWindow(void* window) -> void {
  if(vulkan) vulkan->window(window);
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
  return v->hiResImage != VK_NULL_HANDLE;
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
  if(v.lost.load() || v.failed || !v.hiResImage || !v.device) return false;
  if(v.active.open) v.flushLocked();
  if(!v.waitAllSubmittedLocked()) return false;
  u32 width = v.hiExtentWidth, height = v.hiExtentHeight;
  if(!width || !height) return false;
  VkDeviceSize bytes = (VkDeviceSize)width * height * 4ull;
  GPUVulkan::Buffer temp{};
  if(!v.createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, true, temp)) return false;
  v.vk.vkResetCommandBuffer(v.transferCommand, 0);
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  v.vk.vkBeginCommandBuffer(v.transferCommand, &begin);
  VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT};
  v.vk.vkCmdPipelineBarrier(v.transferCommand, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                            1, &barrier, 0, nullptr, 0, nullptr);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {width, height, 1};
  v.vk.vkCmdCopyImageToBuffer(v.transferCommand, v.hiResImage, VK_IMAGE_LAYOUT_GENERAL, temp.buffer, 1, &copy);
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
  const u32* source = (const u32*)temp.mapped;
  pixels.assign(source, source + (size_t)width * height);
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
    //Only safe when the worker is idle (renderer synchronised by the caller).
    if(!vulkan->flushLocked()) return;
  }
  vulkan->syncToHostLocked();
}

auto GPU::vramHostPrepareWrite() -> void {
  renderer.synchronize();
  std::lock_guard lock(vram.mutex);
  if(!vulkan) return;
  std::lock_guard backendLock(vulkan->backendMutex);
  if(vulkan->active.open) vulkan->flushLocked();
  if(vulkan->lost.load() || vulkan->failed) return;
  vulkan->waitAllSubmittedLocked();
  vulkan->syncToHostLocked();
}

auto GPU::vramHostModified() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  vulkan->hiResOwned.fill(0);
  vulkan->noteHostWriteLocked();
}

auto GPU::vramHostModifiedRect(s32 x, s32 y, u32 width, u32 height) -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  vulkan->invalidateHiResRect(x, y, width, height);
  vulkan->noteHostWriteLocked();
}

auto GPU::vulkanMaterialiseCachesLocked() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  if(vulkan->cpuCachesAuthoritative) return;
  vulkan->materialiseCachesLocked();
}

auto GPU::vulkanNoteHostStateDirty() -> void {
  if(!vulkan) return;
  std::lock_guard lock(vulkan->backendMutex);
  vulkan->noteHostWriteLocked();
  vulkan->cpuCachesAuthoritative = true;
}

auto GPUVulkan::window(void* next) -> void {
  std::lock_guard lock(backendMutex);
  auto current = nativeWindow.load(std::memory_order_relaxed);
  if(next == current) {
    if(next && surfaceFailed.load(std::memory_order_acquire)) {
      destroySurface();
      surfaceFailed.store(false, std::memory_order_release);
    }
    return;
  }
  #if defined(__ANDROID__)
  if(next) ANativeWindow_acquire((ANativeWindow*)next);
  #endif
  //Destroy the VkSurfaceKHR/VkSwapchainKHR and wait for GPU idle BEFORE dropping the old ANativeWindow reference.
  destroySurface();
  #if defined(__ANDROID__)
  if(current) ANativeWindow_release((ANativeWindow*)current);
  #endif
  nativeWindow.store(next, std::memory_order_release);
  surfaceFailed.store(false, std::memory_order_release);
  presentingActive.store(false, std::memory_order_release);
  lastShotValid.store(false, std::memory_order_release);
}

auto GPUVulkan::readShot() -> bool {
  std::lock_guard lock(backendMutex);
  if(lost.load() || failed) return false;
  if(!ensureScanResources()) return false;
  //Wait any in-flight present submission, then copy the scan canvas to the host staging buffer.
  if(presentFenceInFlight) {
    VkResult waitResult = vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 5000000000ull);
    presentFenceInFlight = false;
    if(waitResult != VK_SUCCESS) { failDevice(true); return false; }
  }
  const ScanParams& p = lastScanParams;
  if(p.hiScale > 1) {
    u32 wantWidth = p.hiOutWidth;
    u32 wantHeight = p.hiOutHeight;
    if(!ensureScanExtent(wantWidth, wantHeight)) return false;
  } else if(scanOutWidth != 2812 || scanOutHeight != 576) {
    if(!ensureScanExtent(2812, 576)) return false;
  }
  vk.vkResetCommandBuffer(transferCommand, 0);
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk.vkBeginCommandBuffer(transferCommand, &begin);
  {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
      VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
      VK_ACCESS_TRANSFER_READ_BIT};
    vk.vkCmdPipelineBarrier(transferCommand, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                            1, &barrier, 0, nullptr, 0, nullptr);
  }
  VkBufferImageCopy copy{};
  copy.bufferOffset = VramBytes;
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {scanOutWidth, scanOutHeight, 1};
  vk.vkCmdCopyImageToBuffer(transferCommand, scanImage, VK_IMAGE_LAYOUT_GENERAL, scanStaging.buffer, 1, &copy);
  vk.vkEndCommandBuffer(transferCommand);
  vk.vkResetFences(device, 1, &transferFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &transferCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, transferFence) != VK_SUCCESS) { failDevice(true); return false; }
  if(vk.vkWaitForFences(device, 1, &transferFence, VK_TRUE, 5000000000ull) != VK_SUCCESS) { failDevice(true); return false; }
  invalidateBuffer(scanStaging, VramBytes, (VkDeviceSize)scanOutWidth * scanOutHeight * 4ull);
  const u32* canvas = (const u32*)(scanStaging.mapped + VramBytes);
  if(!p.valid) return false;
  u32 srcX;
  u32 srcY;
  u32 width;
  u32 height;
  if(p.hiScale > 1) {
    //Hi-res scan image is already the view-only picture at N-times resolution.
    srcX = 0;
    srcY = 0;
    width = scanOutWidth;
    height = scanOutHeight;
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
      out[x] = 0xFF000000u | (b << 16) | (g << 8) | r;  //memory bytes R,G,B,A (PNG-ready)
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


//-------------------------------------------------------------------------------------------------------------------
//GPU scanout and direct Android Vulkan presentation.

auto GPUVulkan::ensureScanResources() -> bool {
  if(scanResourcesReady) return true;
  if(scanUnsupported || lost.load() || failed || !device) return false;
  VkFormatProperties formatProperties{};
  vk.vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R32_UINT, &formatProperties);
  VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
  if((formatProperties.optimalTilingFeatures & needed) != needed) {
    scanUnsupported = true;
    presentingActive = false;
    return false;
  }
  constexpr VkDeviceSize ScanImageBytes = 2812ull * 576ull * 4ull;
  constexpr VkDeviceSize ScanStagingBytes = VramBytes + ScanImageBytes;

  auto imageInfo = made<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
  imageInfo.imageType = VK_IMAGE_TYPE_2D;
  imageInfo.format = VK_FORMAT_R32_UINT;
  imageInfo.extent = {2812, 576, 1};
  imageInfo.mipLevels = 1;
  imageInfo.arrayLayers = 1;
  imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if(vk.vkCreateImage(device, &imageInfo, nullptr, &scanImage) != VK_SUCCESS) { scanUnsupported = true; return false; }
  VkMemoryRequirements requirements{};
  vk.vkGetImageMemoryRequirements(device, scanImage, &requirements);
  u32 type = memoryType(memoryProperties, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if(type == ~0u) { scanUnsupported = true; return false; }
  auto allocate = made<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
  allocate.allocationSize = requirements.size;
  allocate.memoryTypeIndex = type;
  if(vk.vkAllocateMemory(device, &allocate, nullptr, &scanImageMemory) != VK_SUCCESS) { scanUnsupported = true; return false; }
  if(vk.vkBindImageMemory(device, scanImage, scanImageMemory, 0) != VK_SUCCESS) { scanUnsupported = true; return false; }
  auto viewInfo = made<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
  viewInfo.image = scanImage;
  viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = VK_FORMAT_R32_UINT;
  viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if(vk.vkCreateImageView(device, &viewInfo, nullptr, &scanImageView) != VK_SUCCESS) { scanUnsupported = true; return false; }

  if(!createBuffer(ScanStagingBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, true,
                   scanStaging)) { scanUnsupported = true; return false; }

  auto attachment = VkAttachmentDescription{};
  attachment.format = VK_FORMAT_R32_UINT;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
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
  if(vk.vkCreateRenderPass(device, &passInfo, nullptr, &scanOutPass) != VK_SUCCESS) { scanUnsupported = true; return false; }
  auto framebufferInfo = made<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
  framebufferInfo.renderPass = scanOutPass;
  framebufferInfo.attachmentCount = 1;
  framebufferInfo.pAttachments = &scanImageView;
  framebufferInfo.width = 2812;
  framebufferInfo.height = 576;
  framebufferInfo.layers = 1;
  if(vk.vkCreateFramebuffer(device, &framebufferInfo, nullptr, &scanFramebuffer) != VK_SUCCESS) { scanUnsupported = true; return false; }
  scanOutWidth = 2812;
  scanOutHeight = 576;

  VkDescriptorSetLayoutBinding scanBindings[2]{};
  scanBindings[0].binding = 0;
  scanBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  scanBindings[0].descriptorCount = 1;
  scanBindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  scanBindings[1].binding = 1;
  scanBindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  scanBindings[1].descriptorCount = 1;
  scanBindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  auto scanSetLayoutInfo = made<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
  scanSetLayoutInfo.bindingCount = 2;
  scanSetLayoutInfo.pBindings = scanBindings;
  if(vk.vkCreateDescriptorSetLayout(device, &scanSetLayoutInfo, nullptr, &scanSetLayout) != VK_SUCCESS) { scanUnsupported = true; return false; }
  auto allocateSet = made<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
  allocateSet.descriptorPool = descriptorPool;
  allocateSet.descriptorSetCount = 1;
  allocateSet.pSetLayouts = &scanSetLayout;
  if(vk.vkAllocateDescriptorSets(device, &allocateSet, &scanSet) != VK_SUCCESS) { scanUnsupported = true; return false; }
  VkDescriptorBufferInfo vramInfo{vramDev.buffer, 0, VK_WHOLE_SIZE};
  VkDescriptorImageInfo hiInfo{nullptr, hiResImageView ? hiResImageView : placeholderView, VK_IMAGE_LAYOUT_GENERAL};
  VkWriteDescriptorSet writes[2]{};
  writes[0] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
  writes[0].dstSet = scanSet;
  writes[0].dstBinding = 0;
  writes[0].descriptorCount = 1;
  writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  writes[0].pBufferInfo = &vramInfo;
  writes[1] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
  writes[1].dstSet = scanSet;
  writes[1].dstBinding = 1;
  writes[1].descriptorCount = 1;
  writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  writes[1].pImageInfo = &hiInfo;
  vk.vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);

  auto makeShader = [&](const u32* words, size_t size, VkShaderModule& module) -> bool {
    auto info = made<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    info.codeSize = size;
    info.pCode = words;
    return vk.vkCreateShaderModule(device, &info, nullptr, &module) == VK_SUCCESS;
  };
  if(!makeShader(GPUShaders::scanVertexSPIRV, sizeof(GPUShaders::scanVertexSPIRV), scanVert) ||
     !makeShader(GPUShaders::scanFragmentSPIRV, sizeof(GPUShaders::scanFragmentSPIRV), scanFrag) ||
     !makeShader(GPUShaders::presentVertexSPIRV, sizeof(GPUShaders::presentVertexSPIRV), presentVert) ||
     !makeShader(GPUShaders::presentFragmentSPIRV, sizeof(GPUShaders::presentFragmentSPIRV), presentFrag)) {
    scanUnsupported = true;
    return false;
  }
  VkPushConstantRange scanRange{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPUScanPush)};
  auto layoutInfo = made<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
  layoutInfo.setLayoutCount = 1;
  layoutInfo.pSetLayouts = &scanSetLayout;
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &scanRange;
  if(vk.vkCreatePipelineLayout(device, &layoutInfo, nullptr, &scanLayout) != VK_SUCCESS) { scanUnsupported = true; return false; }

  auto makeGraphicsPipeline = [&](VkPipelineLayout layout, VkShaderModule vertex, VkShaderModule fragment,
                                  VkRenderPass pass, VkFormat format, VkPipeline& pipeline) -> bool {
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
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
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
    info.layout = layout;
    info.renderPass = pass;
    info.subpass = 0;
    return vk.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) == VK_SUCCESS;
  };
  if(!makeGraphicsPipeline(scanLayout, scanVert, scanFrag, scanOutPass, VK_FORMAT_R32_UINT, scanPipeline)) {
    scanUnsupported = true;
    return false;
  }

  //Present shader resources (used only on a window).
  VkDescriptorSetLayoutBinding presentBinding{};
  presentBinding.binding = 0;
  presentBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  presentBinding.descriptorCount = 1;
  presentBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  auto presentSetLayoutInfo = made<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
  presentSetLayoutInfo.bindingCount = 1;
  presentSetLayoutInfo.pBindings = &presentBinding;
  if(vk.vkCreateDescriptorSetLayout(device, &presentSetLayoutInfo, nullptr, &presentSetLayout) != VK_SUCCESS) {
    scanUnsupported = true;
    return false;
  }
  VkPushConstantRange presentRange{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPUPresentPush)};
  layoutInfo.setLayoutCount = 1;
  layoutInfo.pSetLayouts = &presentSetLayout;
  layoutInfo.pPushConstantRanges = &presentRange;
  if(vk.vkCreatePipelineLayout(device, &layoutInfo, nullptr, &presentLayout) != VK_SUCCESS) {
    scanUnsupported = true;
    return false;
  }
  auto samplerInfo = made<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
  samplerInfo.magFilter = VK_FILTER_NEAREST;
  samplerInfo.minFilter = VK_FILTER_NEAREST;
  samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  if(vk.vkCreateSampler(device, &samplerInfo, nullptr, &scanSampler) != VK_SUCCESS) { scanUnsupported = true; return false; }
  allocateSet.pSetLayouts = &presentSetLayout;
  if(vk.vkAllocateDescriptorSets(device, &allocateSet, &presentSet) != VK_SUCCESS) { scanUnsupported = true; return false; }
  VkDescriptorImageInfo imageInfo2{scanSampler, scanImageView, VK_IMAGE_LAYOUT_GENERAL};
  auto write = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
  write.dstSet = presentSet;
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &imageInfo2;
  vk.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);

  if(!presentCommand) {
    auto allocateBuffer = made<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
    allocateBuffer.commandPool = commandPool;
    allocateBuffer.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateBuffer.commandBufferCount = 1;
    if(vk.vkAllocateCommandBuffers(device, &allocateBuffer, &presentCommand) != VK_SUCCESS) {
      scanUnsupported = true;
      return false;
    }
  }
  if(!presentFence) {
    auto fenceInfo = made<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
    if(vk.vkCreateFence(device, &fenceInfo, nullptr, &presentFence) != VK_SUCCESS) { scanUnsupported = true; return false; }
  }
  if(!acquireSemaphore) {
    auto semaphoreInfo = made<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
    if(vk.vkCreateSemaphore(device, &semaphoreInfo, nullptr, &acquireSemaphore) != VK_SUCCESS) {
      scanUnsupported = true;
      return false;
    }
  }

  //Clear the persistent canvas to zero and put it in GENERAL layout.
  vk.vkResetCommandBuffer(presentCommand, 0);
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk.vkBeginCommandBuffer(presentCommand, &begin);
  {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, 0,
      VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
      scanImage, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                            0, nullptr, 0, nullptr, 1, &barrier);
  }
  VkClearColorValue clear{{0, 0, 0, 0}};
  VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vk.vkCmdClearColorImage(presentCommand, scanImage, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
  {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
      VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
      scanImage, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
  }
  vk.vkEndCommandBuffer(presentCommand);
  vk.vkResetFences(device, 1, &presentFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &presentCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, presentFence) != VK_SUCCESS) { scanUnsupported = true; return false; }
  if(vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 5000000000ull) != VK_SUCCESS) { scanUnsupported = true; return false; }
  vk.vkResetFences(device, 1, &presentFence);
  scanResourcesReady = true;
  return true;
}

auto GPUVulkan::ensureScanExtent(u32 width, u32 height) -> bool {
  if(!scanResourcesReady || !device) return false;
  width = std::max<u32>(1, width);
  height = std::max<u32>(1, height);
  if(scanImage && scanImageView && scanFramebuffer && scanStaging.mapped &&
     scanOutWidth == width && scanOutHeight == height) return true;

  //Build the replacement scan target into local handles first; only swap it in after every creation, clear and
  //descriptor update succeeds. A transient failure leaves the previous valid target intact (and never latches
  //scanUnsupported), so dropping back to 1x recovers cleanly.
  VkImage newImage = VK_NULL_HANDLE;
  VkDeviceMemory newMemory = VK_NULL_HANDLE;
  VkImageView newView = VK_NULL_HANDLE;
  VkFramebuffer newFramebuffer = VK_NULL_HANDLE;
  Buffer newStaging{};
  auto cleanupNew = [&]() -> void {
    if(newFramebuffer) { vk.vkDestroyFramebuffer(device, newFramebuffer, nullptr); newFramebuffer = VK_NULL_HANDLE; }
    if(newView) { vk.vkDestroyImageView(device, newView, nullptr); newView = VK_NULL_HANDLE; }
    if(newImage) { vk.vkDestroyImage(device, newImage, nullptr); newImage = VK_NULL_HANDLE; }
    if(newMemory) { vk.vkFreeMemory(device, newMemory, nullptr); newMemory = VK_NULL_HANDLE; }
    if(newStaging.buffer) destroyBuffer(newStaging);
    newStaging = {};
  };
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
  if(vk.vkCreateImage(device, &imageInfo, nullptr, &newImage) != VK_SUCCESS) {
    cleanupNew();
    return false;
  }
  VkMemoryRequirements requirements{};
  vk.vkGetImageMemoryRequirements(device, newImage, &requirements);
  u32 type = memoryType(memoryProperties, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if(type == ~0u) { cleanupNew(); return false; }
  auto allocate = made<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
  allocate.allocationSize = requirements.size;
  allocate.memoryTypeIndex = type;
  if(vk.vkAllocateMemory(device, &allocate, nullptr, &newMemory) != VK_SUCCESS ||
     vk.vkBindImageMemory(device, newImage, newMemory, 0) != VK_SUCCESS) {
    cleanupNew();
    return false;
  }
  auto viewInfo = made<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
  viewInfo.image = newImage;
  viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = VK_FORMAT_R32_UINT;
  viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if(vk.vkCreateImageView(device, &viewInfo, nullptr, &newView) != VK_SUCCESS) {
    cleanupNew();
    return false;
  }
  VkDeviceSize stagingBytes = VramBytes + (VkDeviceSize)width * height * 4ull;
  if(!createBuffer(stagingBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, true,
                   newStaging)) {
    cleanupNew();
    return false;
  }
  auto framebufferInfo = made<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
  framebufferInfo.renderPass = scanOutPass;
  framebufferInfo.attachmentCount = 1;
  framebufferInfo.pAttachments = &newView;
  framebufferInfo.width = width;
  framebufferInfo.height = height;
  framebufferInfo.layers = 1;
  if(vk.vkCreateFramebuffer(device, &framebufferInfo, nullptr, &newFramebuffer) != VK_SUCCESS) {
    cleanupNew();
    return false;
  }
  if(testFailNextScanExtent.exchange(false, std::memory_order_acq_rel)) {
    cleanupNew();
    return false;
  }
  if(!presentCommand) { cleanupNew(); return false; }
  //Clear and put the new canvas in GENERAL layout before swapping it in.
  vk.vkResetCommandBuffer(presentCommand, 0);
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(presentCommand, &begin) != VK_SUCCESS) { cleanupNew(); return false; }
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
    newImage, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
  vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                          0, nullptr, 0, nullptr, 1, &barrier);
  VkClearColorValue clear{{0, 0, 0, 0}};
  VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vk.vkCmdClearColorImage(presentCommand, newImage, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT |
                          VK_ACCESS_TRANSFER_READ_BIT;
  vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                          VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
  if(vk.vkEndCommandBuffer(presentCommand) != VK_SUCCESS) { cleanupNew(); return false; }
  vk.vkResetFences(device, 1, &presentFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &presentCommand;
  VkResult submitResult = vk.vkQueueSubmit(queue, 1, &submit, presentFence);
  if(submitResult != VK_SUCCESS) {
    cleanupNew();
    if(submitResult == VK_ERROR_DEVICE_LOST) failDevice(true, "the Vulkan device was lost: the software renderer draws from now on");
    return false;
  }
  VkResult waitResult = vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 5000000000ull);
  if(waitResult != VK_SUCCESS) {
    cleanupNew();
    if(waitResult == VK_ERROR_DEVICE_LOST) failDevice(true, "the Vulkan device was lost: the software renderer draws from now on");
    return false;
  }
  vk.vkResetFences(device, 1, &presentFence);
  //Descriptor update first, then destroy the old target and swap the new handles in.
  if(presentSet && presentSetLayout && scanSampler) {
    VkDescriptorImageInfo info{scanSampler, newView, VK_IMAGE_LAYOUT_GENERAL};
    auto write = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = presentSet;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &info;
    vk.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
  }
  if(scanFramebuffer) { vk.vkDestroyFramebuffer(device, scanFramebuffer, nullptr); scanFramebuffer = VK_NULL_HANDLE; }
  if(scanImageView) { vk.vkDestroyImageView(device, scanImageView, nullptr); scanImageView = VK_NULL_HANDLE; }
  if(scanImage) { vk.vkDestroyImage(device, scanImage, nullptr); scanImage = VK_NULL_HANDLE; }
  if(scanImageMemory) { vk.vkFreeMemory(device, scanImageMemory, nullptr); scanImageMemory = VK_NULL_HANDLE; }
  if(scanStaging.buffer) destroyBuffer(scanStaging);
  scanImage = newImage;
  scanImageMemory = newMemory;
  scanImageView = newView;
  scanFramebuffer = newFramebuffer;
  scanStaging = newStaging;
  newStaging = {};
  scanOutWidth = width;
  scanOutHeight = height;
  return true;
}

auto GPUVulkan::uploadDirtyVramToDeviceLocked(VkCommandBuffer command, VkDeviceSize& stagingBytes) -> bool {
  constexpr VkDeviceSize VramBytes = 1024u * 512u * 4u;
  std::vector<std::pair<u32, u32>> runs;
  if(allCpuDirty) {
    runs.emplace_back(0, 512);
  } else {
    for(u32 row = 0; row < 512; row++) {
      if(!(cpuDirtyRows[row >> 6] & (1ull << (row & 63)))) continue;
      u32 end = row + 1;
      while(end < 512 && (cpuDirtyRows[end >> 6] & (1ull << (end & 63)))) end++;
      runs.emplace_back(row, end);
      row = end - 1;
    }
  }
  if(runs.empty()) { stagingBytes = 0; return true; }
  VkDeviceSize offset = 0;
  for(auto [rowStart, rowEnd] : runs) {
    VkDeviceSize bytes = (VkDeviceSize)(rowEnd - rowStart) * 4096;
    if(offset + bytes > VramBytes) return false;
    const u16* source = (const u16*)gpu.vram.data + (size_t)rowStart * 1024;
    u32* destination = (u32*)(scanStaging.mapped + offset);
    for(u32 i = 0; i < (rowEnd - rowStart) * 1024; i++) destination[i] = source[i];
    VkBufferCopy copy{offset, (VkDeviceSize)rowStart * 4096, bytes};
    vk.vkCmdCopyBuffer(command, scanStaging.buffer, vramDev.buffer, 1, &copy);
    offset += bytes;
  }
  flushBuffer(scanStaging, 0, offset);
  if(allCpuDirty) {
    allCpuDirty = false;
    cpuDirtyRows.fill(0);
  } else {
    for(auto [rowStart, rowEnd] : runs) {
      for(u32 row = rowStart; row < rowEnd; row++) cpuDirtyRows[row >> 6] &= ~(1ull << (row & 63));
    }
  }
  stagingBytes = offset;
  return true;
}

auto GPUVulkan::encodeScanPass(VkCommandBuffer command, const ScanParams& params) -> void {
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
  for(u32 index = 0; index < 4; index++) {
    push.tileBits[index * 2 + 0] = (u32)(hiResOwned[index] & 0xffffffffull);
    push.tileBits[index * 2 + 1] = (u32)(hiResOwned[index] >> 32);
  }
  auto passInfo = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
  passInfo.renderPass = scanOutPass;
  passInfo.framebuffer = scanFramebuffer;
  passInfo.renderArea = {{0, 0}, {scanOutWidth, scanOutHeight}};
  vk.vkCmdBeginRenderPass(command, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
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

auto GPUVulkan::renderScanOffscreen(const ScanParams& params) -> bool {
  std::lock_guard lock(backendMutex);
  if(lost.load() || failed) return false;
  if(!ensureScanResources()) return false;
  if(!waitAllSubmittedLocked()) return false;
  if(presentFenceInFlight) {
    VkResult result = vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 5000000000ull);
    presentFenceInFlight = false;
    if(result != VK_SUCCESS) { failDevice(true); return false; }
  }
  u32 wantWidth = params.hiScale > 1 ? params.hiOutWidth : 2812;
  u32 wantHeight = params.hiScale > 1 ? params.hiOutHeight : 576;
  if(!ensureScanExtent(wantWidth, wantHeight)) return false;
  vk.vkResetCommandBuffer(presentCommand, 0);
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(presentCommand, &begin) != VK_SUCCESS) return false;
  {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
      VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
      VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                            1, &barrier, 0, nullptr, 0, nullptr);
  }
  VkDeviceSize uploaded = 0;
  if(!uploadDirtyVramToDeviceLocked(presentCommand, uploaded)) return false;
  if(uploaded) {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_ACCESS_SHADER_READ_BIT};
    vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            0, 1, &barrier, 0, nullptr, 0, nullptr);
  }
  //Always make prior fragment-shader SSBO writes (draw/cache batches) visible to the scan pass.
  {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                            VK_ACCESS_SHADER_READ_BIT};
    vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
  }
  encodeScanPass(presentCommand, params);
  {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                            VK_ACCESS_TRANSFER_READ_BIT};
    vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
  }
  VkBufferImageCopy copy{};
  copy.bufferOffset = VramBytes;
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {scanOutWidth, scanOutHeight, 1};
  vk.vkCmdCopyImageToBuffer(presentCommand, scanImage, VK_IMAGE_LAYOUT_GENERAL, scanStaging.buffer, 1, &copy);
  vk.vkEndCommandBuffer(presentCommand);
  vk.vkResetFences(device, 1, &presentFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &presentCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, presentFence) != VK_SUCCESS) { failDevice(true); return false; }
  VkResult result = vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 5000000000ull);
  if(result != VK_SUCCESS) { failDevice(true); return false; }
  vk.vkResetFences(device, 1, &presentFence);
  invalidateBuffer(scanStaging, VramBytes, (VkDeviceSize)scanOutWidth * scanOutHeight * 4ull);
  lastScanParams = params;
  lastShotValid.store(false, std::memory_order_release);
  return true;
}

auto GPUVulkan::clearScanImage(u32 rawColor) -> bool {
  std::lock_guard lock(backendMutex);
  if(lost.load() || failed) return false;
  if(!ensureScanResources()) return false;
  if(presentFenceInFlight) {
    VkResult waitResult = vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 5000000000ull);
    presentFenceInFlight = false;
    if(waitResult != VK_SUCCESS) { failDevice(true); return false; }
  }
  {
    auto params = buildScanParams();
    u32 wantWidth = params.hiScale > 1 ? params.hiOutWidth : 2812;
    u32 wantHeight = params.hiScale > 1 ? params.hiOutHeight : 576;
    if(!ensureScanExtent(wantWidth, wantHeight)) return false;
  }
  vk.vkResetCommandBuffer(presentCommand, 0);
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk.vkBeginCommandBuffer(presentCommand, &begin);
  VkClearColorValue clear{};
  clear.uint32[0] = rawColor;
  clear.uint32[1] = rawColor;
  clear.uint32[2] = rawColor;
  clear.uint32[3] = rawColor;
  VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vk.vkCmdClearColorImage(presentCommand, scanImage, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
  VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT};
  vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                          VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
  vk.vkEndCommandBuffer(presentCommand);
  vk.vkResetFences(device, 1, &presentFence);
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &presentCommand;
  if(vk.vkQueueSubmit(queue, 1, &submit, presentFence) != VK_SUCCESS) { failDevice(true); return false; }
  VkResult result = vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 5000000000ull);
  if(result != VK_SUCCESS) { failDevice(true); return false; }
  vk.vkResetFences(device, 1, &presentFence);
  return true;
}

auto GPUVulkan::readScanPixels(std::vector<u32>& pixels) -> bool {
  std::lock_guard lock(backendMutex);
  if(!scanResourcesReady || !scanStaging.mapped) return false;
  const u32* source = (const u32*)(scanStaging.mapped + VramBytes);
  pixels.assign(source, source + (size_t)scanOutWidth * scanOutHeight);
  return true;
}

auto GPUVulkan::buildScanParams() -> ScanParams {
  ScanParams p{};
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
  p.hiScale = (internalScale > 1 && hiResImage != VK_NULL_HANDLE) ? internalScale : 1;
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
  return true;
  #else
  return false;
  #endif
}

auto GPUVulkan::destroySwapchain() -> void {
  if(!device) return;
  if(presentFenceInFlight) {
    if(!lost.load()) vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 2000000000ull);
    presentFenceInFlight = false;
  }
  if(!swapImages.empty() || swapchain) {
    if(!lost.load() && vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
    for(auto& image : swapImages) {
      if(image.rendered) vk.vkDestroySemaphore(device, image.rendered, nullptr);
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
  presentingActive.store(false, std::memory_order_release);
}

auto GPUVulkan::destroySurface() -> void {
  destroySwapchain();
  if(surface && instance && vk.vkDestroySurfaceKHR) {
    vk.vkDestroySurfaceKHR(instance, surface, nullptr);
    surface = VK_NULL_HANDLE;
  }
  presentingActive.store(false, std::memory_order_release);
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
      chosen = f;
      chosenUnorm = true;
      break;
    }
  }
  if(!chosenUnorm) {
    //Prefer any non-sRGB surface format over formats[0] (a driver may put an sRGB format first).
    for(auto& f : formats) {
      if(f.format == VK_FORMAT_R8G8B8A8_SRGB || f.format == VK_FORMAT_B8G8R8A8_SRGB ||
         f.format == VK_FORMAT_A8B8G8R8_SRGB_PACK32) continue;
      chosen = f;
      break;
    }
  }
  vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, nullptr);
  std::vector<VkPresentModeKHR> modes(count);
  vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, modes.data());
  VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
  for(auto m : modes) if(m == VK_PRESENT_MODE_MAILBOX_KHR) mode = m;
  u32 images = std::max(capabilities.minImageCount, 2u);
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
  swapFormat = chosen.format;
  swapPresentMode = mode;
  //Create the present pass/pipeline for this swapchain format.
  if(presentPipeline) { vk.vkDestroyPipeline(device, presentPipeline, nullptr); presentPipeline = VK_NULL_HANDLE; }
  if(presentPass) { vk.vkDestroyRenderPass(device, presentPass, nullptr); presentPass = VK_NULL_HANDLE; }
  auto attachment = VkAttachmentDescription{};
  attachment.format = swapFormat;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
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
  if(vk.vkCreateRenderPass(device, &passInfo, nullptr, &presentPass) != VK_SUCCESS) return -1;
  {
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
    pipelineInfo.renderPass = presentPass;
    pipelineInfo.subpass = 0;
    if(vk.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &presentPipeline) !=
       VK_SUCCESS) return -1;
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
    auto semaphoreInfo = made<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
    if(vk.vkCreateSemaphore(device, &semaphoreInfo, nullptr, &swapped.rendered) != VK_SUCCESS) return -1;
    swapImages.push_back(swapped);
  }
  swapImageCount = count;
  swapExtent = extent;
  presentFenceInFlight = false;
  return 1;
  #else
  return -1;
  #endif
}

auto GPUVulkan::staleSwapchain() -> bool {
  #if defined(__ANDROID__)
  if(!swapchain || !surface) return true;
  VkSurfaceCapabilitiesKHR capabilities{};
  if(vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &capabilities) != VK_SUCCESS) return true;
  VkExtent2D extent = capabilities.currentExtent;
  if(extent.width == 0xffff'ffffu) {
    auto window = (ANativeWindow*)nativeWindow.load(std::memory_order_acquire);
    if(!window) return true;
    extent = {u32(ANativeWindow_getWidth(window)), u32(ANativeWindow_getHeight(window))};
  }
  if(extent.width != swapExtent.width || extent.height != swapExtent.height) return true;
  u32 count = 0;
  vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr);
  if(!count) return true;
  std::vector<VkSurfaceFormatKHR> formats(count);
  vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data());
  if(formats.size() == 1 && formats[0].format == VK_FORMAT_UNDEFINED) return false;
  for(auto& f : formats) if(f.format == swapFormat) return false;
  return true;
  #else
  return false;
  #endif
}

auto GPUVulkan::retireAcquireSemaphoreLocked() -> bool {
  if(!device || !vk.vkCreateSemaphore) return false;
  VkSemaphore replacement = VK_NULL_HANDLE;
  auto info = made<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
  if(vk.vkCreateSemaphore(device, &info, nullptr, &replacement) != VK_SUCCESS) {
    scanUnsupported.store(true, std::memory_order_release);
    presentingActive.store(false, std::memory_order_release);
    return false;
  }
  if(acquireSemaphore) retiredAcquireSemaphores.push_back(acquireSemaphore);
  acquireSemaphore = replacement;
  return true;
}

auto GPUVulkan::acquireImage(u32& image) -> bool {
  #if defined(__ANDROID__)
  if(!nativeWindow.load(std::memory_order_acquire) || !vk.vkAcquireNextImageKHR) return false;
  for(u32 attempt = 0; attempt < 2; attempt++) {
    if(pendingSwapRebuild.exchange(false)) destroySwapchain();
    if(!surface) {
      if(!makeSurface()) {
        if(attempt == 1) {
          surfaceFailed.store(true, std::memory_order_release);
          presentingActive.store(false, std::memory_order_release);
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
          surfaceFailed.store(true, std::memory_order_release);
          presentingActive.store(false, std::memory_order_release);
        }
        continue;
      }
    }
    if(!swapchain || !acquireSemaphore) return false;
    VkResult result = vk.vkAcquireNextImageKHR(device, swapchain, 100000000ull, acquireSemaphore, VK_NULL_HANDLE,
                                               &image);
    if(result == VK_SUCCESS) return true;
    if(result == VK_SUBOPTIMAL_KHR) {
      if(staleSwapchain()) {
        destroySwapchain();
        if(!retireAcquireSemaphoreLocked()) return false;
        continue;
      }
      return true;
    }
    if(result == VK_ERROR_OUT_OF_DATE_KHR) { destroySwapchain(); continue; }
    if(result == VK_ERROR_SURFACE_LOST_KHR) { destroySurface(); continue; }
    if(result == VK_ERROR_DEVICE_LOST) {
      failDevice(true, "the Vulkan device was lost: the software renderer draws from now on");
      return false;
    }
    return false;
  }
  return false;
  #else
  (void)image;
  return false;
  #endif
}

auto GPUVulkan::presentScan(const ScanParams& params) -> bool {
  std::lock_guard lock(backendMutex);
  if(!canPresent()) return false;
  if(!ensureScanResources()) return false;
  if(presentFenceInFlight) {
    VkResult result = vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 5000000000ull);
    presentFenceInFlight = false;
    if(result != VK_SUCCESS) {
      failDevice(true, "the Vulkan device was lost: the software renderer draws from now on");
      return false;
    }
  }
  {
    u32 wantWidth = params.hiScale > 1 ? params.hiOutWidth : 2812;
    u32 wantHeight = params.hiScale > 1 ? params.hiOutHeight : 576;
    if(!ensureScanExtent(wantWidth, wantHeight)) { presentingActive.store(false, std::memory_order_release); return false; }
  }
  u32 imageIndex = 0;
  if(!acquireImage(imageIndex)) {
    presentingActive.store(false, std::memory_order_release);
    return false;
  }
  const bool savedAllCpuDirty = allCpuDirty;
  const auto savedCpuDirtyRows = cpuDirtyRows;
  bool recording = false;
  auto abortPresent = [&]() -> bool {
    if(recording) {
      vk.vkEndCommandBuffer(presentCommand);
      recording = false;
    }
    vk.vkResetCommandBuffer(presentCommand, 0);
    //The acquire semaphore may already be signaled; never pass it back to vkAcquireNextImageKHR without a queue wait.
    if(!retireAcquireSemaphoreLocked()) {
      //retireAcquireSemaphoreLocked disables scan presentation on failure; still fall back cleanly below.
    }
    allCpuDirty = savedAllCpuDirty;
    cpuDirtyRows = savedCpuDirtyRows;
    presentingActive.store(false, std::memory_order_release);
    return false;
  };
  if(imageIndex >= swapImages.size()) return abortPresent();
  if(vk.vkResetCommandBuffer(presentCommand, 0) != VK_SUCCESS) return abortPresent();
  auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(vk.vkBeginCommandBuffer(presentCommand, &begin) != VK_SUCCESS) return abortPresent();
  recording = true;
  {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
      VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
      VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                            1, &barrier, 0, nullptr, 0, nullptr);
  }
  VkDeviceSize uploaded = 0;
  if(!uploadDirtyVramToDeviceLocked(presentCommand, uploaded)) return abortPresent();
  if(uploaded) {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_ACCESS_SHADER_READ_BIT};
    vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            0, 1, &barrier, 0, nullptr, 0, nullptr);
  }
  //Always make prior fragment-shader SSBO writes (draw/cache batches) visible to the scan pass, even when no CPU
  //VRAM rows were uploaded in this command buffer.
  {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                            VK_ACCESS_SHADER_READ_BIT};
    vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
  }
  encodeScanPass(presentCommand, params);
  {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                            VK_ACCESS_SHADER_READ_BIT};
    vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
  }
  auto passInfo = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
  passInfo.renderPass = presentPass;
  passInfo.framebuffer = swapImages[imageIndex].framebuffer;
  passInfo.renderArea = {{0, 0}, swapExtent};
  vk.vkCmdBeginRenderPass(presentCommand, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
  VkViewport viewport{0.0f, 0.0f, (f32)swapExtent.width, (f32)swapExtent.height, 0.0f, 1.0f};
  VkRect2D scissor{{0, 0}, swapExtent};
  vk.vkCmdSetViewport(presentCommand, 0, 1, &viewport);
  vk.vkCmdSetScissor(presentCommand, 0, 1, &scissor);
  vk.vkCmdBindPipeline(presentCommand, VK_PIPELINE_BIND_POINT_GRAPHICS, presentPipeline);
  vk.vkCmdBindDescriptorSets(presentCommand, VK_PIPELINE_BIND_POINT_GRAPHICS, presentLayout, 0, 1, &presentSet, 0,
                             nullptr);
  GPUPresentPush push{};
  if(params.hiScale > 1) {
    push.srcX = 0;
    push.srcY = 0;
    push.srcWidth = scanOutWidth;
    push.srcHeight = scanOutHeight;
    push.stretch = 1;
  } else {
    push.srcX = params.viewX1 - params.activeX1;
    push.srcY = (params.viewY1 - params.activeY1) * 2;
    push.srcWidth = params.viewX2 - params.viewX1;
    push.srcHeight = (params.viewY2 - params.viewY1) * 2;
    push.stretch = 0;
  }
  push.extentWidth = swapExtent.width;
  push.extentHeight = swapExtent.height;
  vk.vkCmdPushConstants(presentCommand, presentLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPUPresentPush),
                        &push);
  vk.vkCmdDraw(presentCommand, 3, 1, 0, 0);
  vk.vkCmdEndRenderPass(presentCommand);
  //Put the scan canvas back ready for the next scan render pass (GENERAL throughout, but the explicit dependency
  //orders the next frame's writes after this frame's present sampling).
  {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_READ_BIT,
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    vk.vkCmdPipelineBarrier(presentCommand, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
  }
  if(vk.vkEndCommandBuffer(presentCommand) != VK_SUCCESS) return abortPresent();
  recording = false;
  auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
  VkSemaphore waitSemaphores[] = {acquireSemaphore};
  VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
  submit.waitSemaphoreCount = 1;
  submit.pWaitSemaphores = waitSemaphores;
  submit.pWaitDstStageMask = waitStages;
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &presentCommand;
  VkSemaphore signalSemaphores[] = {swapImages[imageIndex].rendered};
  submit.signalSemaphoreCount = 1;
  submit.pSignalSemaphores = signalSemaphores;
  vk.vkResetFences(device, 1, &presentFence);
  if(vk.vkQueueSubmit(queue, 1, &submit, presentFence) != VK_SUCCESS) {
    failDevice(true, "the Vulkan queue rejected a present");
    return abortPresent();
  }
  presentFenceInFlight = true;
  auto presentInfo = made<VkPresentInfoKHR>(VK_STRUCTURE_TYPE_PRESENT_INFO_KHR);
  presentInfo.waitSemaphoreCount = 1;
  presentInfo.pWaitSemaphores = signalSemaphores;
  presentInfo.swapchainCount = 1;
  presentInfo.pSwapchains = &swapchain;
  presentInfo.pImageIndices = &imageIndex;
  VkResult presentResult = vk.vkQueuePresentKHR(queue, &presentInfo);
  if(presentResult == VK_ERROR_DEVICE_LOST) {
    failDevice(true, "the Vulkan device was lost: the software renderer draws from now on");
    return false;
  }
  if(presentResult == VK_ERROR_SURFACE_LOST_KHR) {
    pendingSwapRebuild.store(true, std::memory_order_release);
    surfaceFailed.store(true, std::memory_order_release);
    presentingActive.store(false, std::memory_order_release);
    return false;
  }
  if(presentResult == VK_ERROR_OUT_OF_DATE_KHR) {
    //The image submitted, but this swapchain did not present it; rebuild before presenting again.
    pendingSwapRebuild.store(true, std::memory_order_release);
    presentingActive.store(false, std::memory_order_release);
    return false;
  }
  if(presentResult == VK_SUBOPTIMAL_KHR) {
    pendingSwapRebuild.store(true, std::memory_order_release);
  } else if(presentResult != VK_SUCCESS) {
    pendingNotice = "the Vulkan present failed";
    presentingActive.store(false, std::memory_order_release);
    return false;
  }
  lastScanParams = params;
  lastShotValid.store(false, std::memory_order_release);
  presentingActive.store(true, std::memory_order_release);
  return true;
}

auto GPUVulkan::destroyPresentResourcesOnly() -> void {
  if(presentFenceInFlight && device) {
    vk.vkWaitForFences(device, 1, &presentFence, VK_TRUE, 2000000000ull);
    presentFenceInFlight = false;
  }
  if(!retiredAcquireSemaphores.empty() && device) {
    if(vk.vkDeviceWaitIdle) vk.vkDeviceWaitIdle(device);
    for(auto semaphore : retiredAcquireSemaphores) if(semaphore) vk.vkDestroySemaphore(device, semaphore, nullptr);
    retiredAcquireSemaphores.clear();
  }
  if(acquireSemaphore && device) { vk.vkDestroySemaphore(device, acquireSemaphore, nullptr); acquireSemaphore = VK_NULL_HANDLE; }
  if(presentFence && device) { vk.vkDestroyFence(device, presentFence, nullptr); presentFence = VK_NULL_HANDLE; }
  if(presentCommand && commandPool && device) {
    vk.vkFreeCommandBuffers(device, commandPool, 1, &presentCommand);
    presentCommand = VK_NULL_HANDLE;
  }
  if(presentSetLayout && device) { vk.vkDestroyDescriptorSetLayout(device, presentSetLayout, nullptr); presentSetLayout = VK_NULL_HANDLE; }
  if(presentLayout && device) { vk.vkDestroyPipelineLayout(device, presentLayout, nullptr); presentLayout = VK_NULL_HANDLE; }
  if(scanLayout && device) { vk.vkDestroyPipelineLayout(device, scanLayout, nullptr); scanLayout = VK_NULL_HANDLE; }
  if(presentPipeline && device) { vk.vkDestroyPipeline(device, presentPipeline, nullptr); presentPipeline = VK_NULL_HANDLE; }
  if(scanPipeline && device) { vk.vkDestroyPipeline(device, scanPipeline, nullptr); scanPipeline = VK_NULL_HANDLE; }
  if(scanSampler && device) { vk.vkDestroySampler(device, scanSampler, nullptr); scanSampler = VK_NULL_HANDLE; }
  if(scanVert && device) { vk.vkDestroyShaderModule(device, scanVert, nullptr); scanVert = VK_NULL_HANDLE; }
  if(scanFrag && device) { vk.vkDestroyShaderModule(device, scanFrag, nullptr); scanFrag = VK_NULL_HANDLE; }
  if(presentVert && device) { vk.vkDestroyShaderModule(device, presentVert, nullptr); presentVert = VK_NULL_HANDLE; }
  if(presentFrag && device) { vk.vkDestroyShaderModule(device, presentFrag, nullptr); presentFrag = VK_NULL_HANDLE; }
  if(scanSetLayout && device) { vk.vkDestroyDescriptorSetLayout(device, scanSetLayout, nullptr); scanSetLayout = VK_NULL_HANDLE; }
  if(scanFramebuffer && device) { vk.vkDestroyFramebuffer(device, scanFramebuffer, nullptr); scanFramebuffer = VK_NULL_HANDLE; }
  if(scanImageView && device) { vk.vkDestroyImageView(device, scanImageView, nullptr); scanImageView = VK_NULL_HANDLE; }
  if(scanImage && device) { vk.vkDestroyImage(device, scanImage, nullptr); scanImage = VK_NULL_HANDLE; }
  if(scanImageMemory && device) { vk.vkFreeMemory(device, scanImageMemory, nullptr); scanImageMemory = VK_NULL_HANDLE; }
  if(scanOutPass && device) { vk.vkDestroyRenderPass(device, scanOutPass, nullptr); scanOutPass = VK_NULL_HANDLE; }
  if(presentPass && device) { vk.vkDestroyRenderPass(device, presentPass, nullptr); presentPass = VK_NULL_HANDLE; }
  if(scanStaging.buffer) destroyBuffer(scanStaging);
  scanSet = VK_NULL_HANDLE;
  presentSet = VK_NULL_HANDLE;
  scanResourcesReady = false;
}

//GPU wrappers.
auto GPU::vulkanCanPresent() const -> bool {
  return vulkan && vulkan->canPresent();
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

