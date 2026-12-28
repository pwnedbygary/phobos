//The Vulkan backend: what the renderer recorded (GPU::Recorded) run on the GPU's rasterizer. Each target is a color
//picture (8888) and a depth and stencil one (32-bit float depth with 8-bit stencil, or 24-bit depth where that's
//all there is) in one render pass; each texture a picture sampled by texelFetch; each Pipeline key a graphics
//pipeline, its fragment shader specialized by the key's constants and kept. The vertices and the pictures to upload
//go in a staging buffer of the run's slot (eight, round: the CPU fills one while the GPU runs the others); read-backs
//go into a buffer the host reads once finish() has waited for everything.
//
//Vulkan's functions come from the vkGetInstanceProcAddr the host hands over (the loader or driver it chose: a
//custom one loaded by libadrenotools on Android included), into this backend's own tables; nothing goes through
//volk, whose globals paraLLEl-RDP (the N64's renderer) keeps for itself. With none handed over, the system's loader
//is opened here (tools and tests).
//
//A wait that lasts far longer than any run could (five seconds: a driver that never says the device is lost) marks
//the device lost, as VK_ERROR_DEVICE_LOST does, and the software renderer draws from then on (GPU::ready()).
//
//At a higher resolution (Backend::scale above 1: docs/psp-gpu-renderers.md, "Upscaling") each target's pictures are
//scale times the PSP's size each way, and every command's rectangle is scaled with them. What Vulkan's copies can't
//scale is drawn: memory's pixels are copied into pictures of the PSP's size and enlarged into the target by
//copy.frag (the colors, the depth, and the stencil with the colors or a bit at a time); read back for memory, a
//target is shrunk by a blit that takes one of each pixel's scale x scale (the one at its middle, or just right of
//and below it), and its stencil comes back a row of each pixel's at a time, the same one of each taken on the CPU.
//So memory's bytes the GPU didn't draw over come back as they went in, at any scale.
//
//Presenting (docs/psp-gpu-renderers.md, "Presenting"): given the host's window (Android's), the screen's picture is
//drawn over the whole of a swapchain image by present.frag and presented, in the run that has the Present, with
//nothing read back: from the frame buffer's target, or from memory's picture, uploaded. The swapchain is made as
//it's first shown on and again when it's out of date; where the window can't have one (no surface, no swapchain),
//presenting is given up and the host shows the frames.

#define PSP_VULKAN_INSTANCE(F) \
  F(vkDestroyInstance) F(vkEnumeratePhysicalDevices) F(vkGetPhysicalDeviceProperties) \
  F(vkGetPhysicalDeviceFeatures) F(vkGetPhysicalDeviceQueueFamilyProperties) \
  F(vkGetPhysicalDeviceMemoryProperties) F(vkGetPhysicalDeviceFormatProperties) \
  F(vkEnumerateDeviceExtensionProperties) F(vkCreateDevice) F(vkGetDeviceProcAddr)
#define PSP_VULKAN_DEVICE(F) \
  F(vkDestroyDevice) F(vkGetDeviceQueue) F(vkDeviceWaitIdle) F(vkCreateBuffer) F(vkDestroyBuffer) \
  F(vkGetBufferMemoryRequirements) F(vkCreateImage) F(vkDestroyImage) F(vkGetImageMemoryRequirements) \
  F(vkAllocateMemory) F(vkFreeMemory) F(vkBindBufferMemory) F(vkBindImageMemory) F(vkMapMemory) \
  F(vkInvalidateMappedMemoryRanges) F(vkCreateImageView) F(vkDestroyImageView) F(vkCreateSampler) \
  F(vkDestroySampler) F(vkCreateRenderPass) F(vkDestroyRenderPass) F(vkCreateFramebuffer) \
  F(vkDestroyFramebuffer) F(vkCreateShaderModule) F(vkDestroyShaderModule) F(vkCreateDescriptorSetLayout) \
  F(vkDestroyDescriptorSetLayout) F(vkCreatePipelineLayout) F(vkDestroyPipelineLayout) \
  F(vkCreateDescriptorPool) F(vkDestroyDescriptorPool) F(vkAllocateDescriptorSets) F(vkFreeDescriptorSets) \
  F(vkUpdateDescriptorSets) F(vkCreateGraphicsPipelines) F(vkDestroyPipeline) F(vkCreatePipelineCache) \
  F(vkGetPipelineCacheData) \
  F(vkDestroyPipelineCache) F(vkCreateCommandPool) F(vkDestroyCommandPool) F(vkAllocateCommandBuffers) \
  F(vkResetCommandBuffer) F(vkBeginCommandBuffer) F(vkEndCommandBuffer) F(vkCreateFence) F(vkDestroyFence) \
  F(vkWaitForFences) F(vkResetFences) F(vkQueueSubmit) F(vkCmdPipelineBarrier) F(vkCmdCopyBufferToImage) \
  F(vkCmdCopyImageToBuffer) F(vkCmdCopyImage) F(vkCmdBeginRenderPass) F(vkCmdEndRenderPass) F(vkCmdBindPipeline) \
  F(vkCmdBindDescriptorSets) F(vkCmdBindVertexBuffers) F(vkCmdSetViewport) F(vkCmdSetScissor) \
  F(vkCmdSetStencilReference) F(vkCmdSetStencilCompareMask) F(vkCmdSetStencilWriteMask) \
  F(vkCmdSetBlendConstants) F(vkCmdPushConstants) F(vkCmdDraw) F(vkCmdBlitImage) F(vkCmdClearAttachments) \
  F(vkCmdBindIndexBuffer) F(vkCmdDrawIndexed) \
  F(vkCreateQueryPool) F(vkDestroyQueryPool) F(vkCmdResetQueryPool) F(vkCmdWriteTimestamp) F(vkGetQueryPoolResults)
//Presenting's, where there's a window to show on: missing ones mean only that there's no presenting
#define PSP_VULKAN_SURFACE(F) \
  F(vkDestroySurfaceKHR) F(vkGetPhysicalDeviceSurfaceSupportKHR) F(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
  F(vkGetPhysicalDeviceSurfaceFormatsKHR) F(vkGetPhysicalDeviceSurfacePresentModesKHR)
#define PSP_VULKAN_SWAPCHAIN(F) \
  F(vkCreateSwapchainKHR) F(vkDestroySwapchainKHR) F(vkGetSwapchainImagesKHR) F(vkAcquireNextImageKHR) \
  F(vkQueuePresentKHR) F(vkCreateSemaphore) F(vkDestroySemaphore) F(vkGetFenceStatus)

struct VulkanFunctions {
  PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
  PFN_vkCreateInstance vkCreateInstance = nullptr;
  PFN_vkEnumerateInstanceExtensionProperties vkEnumerateInstanceExtensionProperties = nullptr;
  #define F(name) PFN_##name name = nullptr;
  PSP_VULKAN_INSTANCE(F)
  PSP_VULKAN_DEVICE(F)
  PSP_VULKAN_SURFACE(F)
  PSP_VULKAN_SWAPCHAIN(F)
  #undef F
  #if defined(__ANDROID__)
  PFN_vkCreateAndroidSurfaceKHR vkCreateAndroidSurfaceKHR = nullptr;
  #endif
};

//A Vulkan structure, zeroed, of its type.
template<typename T> static auto made(VkStructureType type) -> T {
  T value{};
  value.sType = type;
  return value;
}

//(a slow operation, for a device's log: the app routes stderr to logcat when debug.phobos.psp.slowlog is set; the
//threshold keeps it to what a frame would feel)
static auto slowOp(const char* what, s64 microseconds) -> void {
  if(microseconds < 5000) return;
  std::fprintf(stderr, "PSP GPU slow: %s %lld us\n", what, (long long)microseconds);
}

static auto pspAsciiEqualIgnoreCase(const char* a, const char* b) -> bool {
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

auto pspDisplayTimingModeFromEnv(const char* value) -> u32 {
  if(!value || !value[0]) return 1;
  if(!std::strcmp(value, "0") || pspAsciiEqualIgnoreCase(value, "off") ||
     pspAsciiEqualIgnoreCase(value, "false")) return 0;
  return 1;
}

auto pspDisplayTimingDesiredPresentTimeNs(u64 nowNs, bool enabled) -> u64 {
  return enabled ? nowNs + PspDisplayTimingMinLookaheadNs : 0;
}

auto pspNextDisplayTimingPresentId(u32& current) -> u32 {
  current++;
  if(current == 0) current = 1;
  return current;
}

struct VulkanBackend : GPU::Backend {
  struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    u8* mapped = nullptr;
    VkDeviceSize size = 0;
    bool coherent = true;
  };
  struct Image {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
  };
  struct Target {
    u32 width = 0, height = 0;  //the PSP's pixels it has room for
    u32 rows = 0;               //rows of them its pictures have (at a higher resolution, as many as reached: fit())
    u32 format = 3;             //its GE format (5650: no stencil)
    Image color, depth;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;  //(the no-reads pass: everything but shader blending's draws)
    VkFramebuffer readsFramebuffer = VK_NULL_HANDLE;  //(the reads pass, made when a pass first reads)
    VkFramebuffer depthFramebuffer = VK_NULL_HANDLE;  //(the depth-only pass: parts 2 moves into the depth)
    VkDescriptorSet set = VK_NULL_HANDLE;  //(its colors sampled, to be presented: made when first presented)
    VkDescriptorSet sampled = VK_NULL_HANDLE;  //(its colors sampled directly by draws into another target)
    VkDescriptorSet frame = VK_NULL_HANDLE;  //its colors as draw.frag's input attachment (shader blending)
    bool fresh = true;  //its pictures not yet in their layouts (the next run puts them there)
    bool undefined = false;  //(they were transitioned from UNDEFINED this run and nothing has written them)
    //(PHOBOS_GPU_STATS: whether its pixels were shown (Present or Shot on a window, or Readback for the host's
    //picture) or copied into a texture for draws to sample (Copy), for the shown-only and sampled areas)
    bool shown = false, copied = false;
  };
  //A picture the CPU fills for the GPU to read, at the PSP's size (a higher resolution's uploads: copy.frag), with
  //the descriptor set that samples it; made larger when a bigger one is wanted
  struct Staged {
    Image image;
    VkDescriptorSet set = VK_NULL_HANDLE;
    u32 width = 0, height = 0;
  };
  //Pictures and sets no longer used, destroyed once the runs that may use them are done
  struct Retired {
    u64 serial = 0;
    Image color = {}, depth = {};
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE, frame = VK_NULL_HANDLE;
    VkFramebuffer readsFramebuffer = VK_NULL_HANDLE;
    VkDescriptorSet sampled = VK_NULL_HANDLE;
    VkFramebuffer depthFramebuffer = VK_NULL_HANDLE;
  };
  struct Texture {
    u32 width = 0, height = 0;
    Image image;
    VkDescriptorSet set = VK_NULL_HANDLE;
    //Its texels, until the next run puts them on the GPU: the GE's decoded copy, kept alive till then by owner (a
    //decoded copy never changes: decoded again, it's another), or a copy of them where none is given. (Copied first,
    //the 7.6 new textures a frame of Killzone's menu cost the emulation thread 0.8 ms a frame in the kernel, the
    //copies' fresh pages faulted in.)
    const u32* pending = nullptr;
    std::shared_ptr<const void> owner;
    std::vector<u32> copied;
    bool fresh = true;  //never written yet (its layout undefined)
    //the texels pending, packed: those from column left and row top, partWidth x partHeight of them (makeTexturePart():
    //the rest are never taken), or all of them
    u32 left = 0, top = 0, partWidth = 0, partHeight = 0;
  };
  //A run's: its commands, the fence it signals, and the vertices and pictures it uploads; presenting's, the
  //semaphore the swapchain image's acquiring signals, and the shot of a picture it presents from a target (the
  //PSP's width x height of it, in the GE format, taken from the buffer once the run is done)
  struct Slot {
    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool busy = false;
    u64 serial = 0;
    Buffer staging;
    VkDescriptorSet transforms = VK_NULL_HANDLE;  //(fast mode's: the run's Transformed blocks, in its staging buffer)
    VkSemaphore acquired = VK_NULL_HANDLE;
    Buffer shot;
    bool shooting = false;
    u32 shotWidth = 0, shotHeight = 0, shotFormat = 3;
    //(PHOBOS_GPU_STATS: the timestamps written into this slot's run, the kinds they bound, and their pool)
    VkQueryPool queries = VK_NULL_HANDLE;
    u32 stamps = 0;
    GPU::Command::Kind stampKinds[512]{};
    //(PHOBOS_GPU_STATS=draws: the pairs of timestamps that bound a draw, and the one still open)
    u32 drawIndex[512]{};  //(the record each timestamp opened, for the pairing)
    u32 drawRecordOpen = ~0u, drawOpen = ~0u;  //(the record, and whether a draw's span is still open)
  };
  static constexpr u32 Slots = 8;
  static constexpr u32 MaxStamps = 512;  //(a run's timestamps: one a kind change, and one after its last command)
  //(PHOBOS_GPU_STATS, a benchmark's: "1" counts each command kind's commands and pixels and each target's shown and
  //copied areas, at no cost but a few adds; "time" also times each kind with a Vulkan timestamp, which costs about
  //3% of a 5x frame on llvmpipe (set every time the kind changes, and a sync point for the driver))
  bool stamping = false, poolStamps = false;
  static constexpr u64 Timeout = 5'000'000'000;
  //(general: a target's colors are its render pass's color attachment and input attachment at once, for shader
  //blending's draws to read)
  static constexpr VkImageLayout ColorLayout = VK_IMAGE_LAYOUT_GENERAL;
  static constexpr VkImageLayout DepthLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

  VulkanFunctions vk;
  void* library = nullptr;  //the system's loader, opened here (no vkGetInstanceProcAddr from the host)
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  u32 family = 0;
  VkPhysicalDeviceMemoryProperties memoryTypes{};
  std::string deviceName;
  VkPhysicalDeviceProperties chosen{};  //(the device's: a kept pipeline cache's owner, pipelineData())
  VkFormat depthFormat = VK_FORMAT_UNDEFINED;
  //(the render passes: [reads family][color loadOp DONT_CARE][depth loadOp DONT_CARE][stencil store STORE]; every
  //pass keeps its pixels stored, and a pass without reads has no input attachment, no rasterization-order flag and
  //no self-dependency. A 5650 target has no stencil to keep: its stencil load/store ops are DONT_CARE.)
  VkRenderPass renderPasses[2][2][2][2] = {};
  //(the depth-only passes for parts 2 moves (no color attachment, depth loaded and stored, stencil loaded and stored
  //where the target has it); the target's colors aren't an attachment and are neither loaded nor stored)
  VkRenderPass depthPasses[2] = {};
  bool fast = false;  //(Vulkan (fast): its depth is the rasterizer's, not draw.frag's: part 124)
  VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
  VkDescriptorSetLayout frameLayout = VK_NULL_HANDLE;  //(set 1 of draws: a target's Target::frame)
  VkDescriptorSetLayout transformLayout = VK_NULL_HANDLE;  //(set 2: fast mode's Transformed blocks, Slot::transforms)
  u32 storageAlignment = 256;  //(their place in the staging buffer)
  VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
  VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
  VkSampler stencilSampler = VK_NULL_HANDLE;  //(for the stencil's R8_UINT picture: an integer format's sampler must not filter)
  VkShaderModule vertexModule = VK_NULL_HANDLE, fragmentModule = VK_NULL_HANDLE;
  VkShaderModule fragmentDepthModule = VK_NULL_HANDLE;  //(draw.frag's DEPTHS build)
  VkShaderModule fragmentUndeclaredModule = VK_NULL_HANDLE;  //(and without its declaration: GPU::undeclared())
  //(draw.frag's NO_READS builds: no input attachment declared, for the no-reads render pass family)
  VkShaderModule fragmentNoReadsModule = VK_NULL_HANDLE, fragmentNoReadsDepthModule = VK_NULL_HANDLE;
  VkShaderModule fragmentNoReadsUndeclaredModule = VK_NULL_HANDLE;
  VkShaderModule transformModule = VK_NULL_HANDLE;  //(fast mode's: transform.vert)
  VkPipelineCache pipelineCache = VK_NULL_HANDLE;
  VkCommandPool commandPool = VK_NULL_HANDLE;
  //(a draw's pipeline is made against the render pass family its pass uses: the reads pass or the no-reads pass;
  //a reads==1 draw always takes the reads pass)
  struct PipelineKey {
    GPU::Pipeline pipeline;
    bool readsPass = false;
    auto operator==(const PipelineKey& other) const -> bool {
      return readsPass == other.readsPass && pipeline == other.pipeline;
    }
  };
  struct PipelineKeyHash {
    auto operator()(const PipelineKey& k) const -> size_t {
      return GPU::Pipeline::Hash{}(k.pipeline) ^ (k.readsPass ? size_t(0x9e37'79b9'7f4a'7c15ull) : size_t(0));
    }
  };
  std::unordered_map<PipelineKey, VkPipeline, PipelineKeyHash> pipelineCache_;  //(VK_NULL_HANDLE: it failed)
  std::unordered_map<GPU::Pipeline, u32, GPU::Pipeline::Hash> depthBuilds;  //(depthBuild()'s, as each was made)
  //(Pipelines made off the frame: a key met the first time is handed to a worker, and until it's made the PRIM is the
  //software renderer's that frame (drawable() false: the same path as a GPU that refuses a PRIM). A driver compiles a
  //pipeline when it is made, tens to hundreds of milliseconds on a phone's, so making them as a game first meets each
  //effect stalls its frame; the worker takes that out of the frame. The start-up check and the tests ask for them made
  //as they go (synchronousPipelines()), so their pictures and counts are the GPU's from the first draw.)
  bool synchronousPipelines_ = false;
  //(a direct-mapped cache of the last pipelineFor() answers, checked on this thread before pipelineMutex_; pipelines
  //are never destroyed until the device goes, and the cache is cleared there)
  static constexpr u32 PipelineFastSize = 64;
  struct PipelineFastEntry {
    PipelineKey key{};
    VkPipeline pipeline = VK_NULL_HANDLE;
    bool valid = false;
  } pipelineFast_[PipelineFastSize]{};
  std::mutex pipelineMutex_;  //(pipelineCache_, depthBuilds, the queue: any thread)
  std::mutex pipelineCreateMutex_;  //(the VkPipelineCache is used by one thread at a time)
  std::condition_variable pipelineReady_;
  std::unordered_set<PipelineKey, PipelineKeyHash> pipelineQueued_;  //(in hand: met, not yet in pipelineCache_)
  std::vector<PipelineKey> pipelineQueue_;
  std::thread pipelineThread_;
  bool pipelineQuit_ = false;
  u32 pipelineInFlight_ = 0;  //(the worker's: taken from the queue, not yet made)
  PipelineKey pipelineWorkingKey_{};  //(the key the worker is making now)
  bool pipelineWorking_ = false;
  std::condition_variable pipelineMade_;  //(the tests wait on it: nothing left in hand)
  bool pipelineHold_ = false;  //(a test's: the worker waits before making one, until released)
  std::condition_variable pipelineHeld_;
  std::unordered_map<u32, Target> targetImages;
  std::unordered_map<u32, Texture> textureImages;  //0: a blank one, bound for untextured draws
  //(direct-mapped lookups for run()'s target and texture ids: cleared whenever the maps insert or erase, so the
  //pointers can never be stale)
  static constexpr u32 LookupFastSize = 64;
  struct TargetFast { u32 id = 0; Target* target = nullptr; } targetFast_[LookupFastSize]{};
  struct TextureFast { u32 id = 0; Texture* texture = nullptr; } textureFast_[LookupFastSize]{};
  auto invalidateTargetFast() -> void { for(auto& e : targetFast_) e = {}; }
  auto invalidateTextureFast() -> void { for(auto& e : textureFast_) e = {}; }
  auto targetAt(u32 id) -> Target* {
    if(!id) return nullptr;
    auto& e = targetFast_[id & (LookupFastSize - 1)];
    if(e.id == id && e.target) return e.target;
    auto found = targetImages.find(id);
    if(found == targetImages.end()) {
      e = {};
      return nullptr;
    }
    e = {id, &found->second};
    return &found->second;
  }
  auto textureAt(u32 id) -> Texture* {
    auto& e = textureFast_[id & (LookupFastSize - 1)];
    if(e.id == id && e.texture) return e.texture;
    auto found = textureImages.find(id);
    if(found == textureImages.end()) {
      e = {};
      return nullptr;
    }
    e = {id, &found->second};
    return &found->second;
  }
  auto clearPipelineFast() -> void { for(auto& e : pipelineFast_) e = {}; }
  //Textures let go of, once their runs are done, kept for a texture of their size to take (makeTexture()), rather
  //than a picture, its memory, view and set made and destroyed for each (a movie's every frame; each a call into the
  //driver's kernel on Android). At most MostSpares, SpareBytes of pictures in all, the one kept longest destroyed
  //first.
  std::vector<Texture> spareTextures;
  static constexpr u32 MostSpares = 16;
  static constexpr u64 SpareBytes = 32 << 20;
  u32 nextId = 1;
  Slot slots[Slots];
  u32 next = 0;
  u64 showedLast = 0, showedBefore = 0;  //(the serials of the last two runs that showed a frame: run())
  u64 submitted = 0, completed = 0;  //runs' serials
  //Targets and textures let go of, destroyed once the runs that may use them are done
  struct Grave { u64 serial; u32 id; bool texture; };
  std::vector<Grave> graves;
  std::vector<u32> uploading;  //textures with texels for the next run to put on the GPU
  //Palettes (makePalette()): a picture of PaletteRows rows of 512 entries, each a palette's (its id, from 1), set 1's
  //binding 1 beside each target's colors; those made since the last run, put on the GPU before its draws; rows free,
  //and let go of, free once the runs that may use them are done
  static constexpr u32 PaletteRows = 256;
  Image paletteImage;
  bool paletteFresh = true;
  std::vector<std::pair<u32, std::array<u32, 512>>> pendingPalettes;
  std::vector<u32> freePalettes;
  std::vector<std::pair<u64, u32>> paletteGraves;
  Buffer readback;
  std::vector<std::pair<u64, u64>> readbacks;  //the last finish()'s: where each one's colors and stencils are
  std::vector<std::pair<u32, u32>> readbackSizes;
  //A run never finished: what it uses may still be in use, so nothing is destroyed (but presenting's surface and
  //swapchain, held till the runs have ended: releaseHeld())
  bool timedOut = false;
  //(a higher resolution's: memory's colors and depths for copy.frag, its pipelines (MODE 0-2) and their layout, the
  //picture targets are shrunk into to be read back, and the stencils read back a row of each pixel's at a time, each
  //made the PSP's size after the wait: readback n's, its width and height)
  Staged stagedColors, stagedDepths;
  VkShaderModule copyVertexModule = VK_NULL_HANDLE, copyFragmentModule = VK_NULL_HANDLE;
  VkPipelineLayout copyLayout = VK_NULL_HANDLE;
  VkPipeline copyPipelines[3] = {};
  //(where a shader can give the stencil's value, Backend::stencilExport: copy.frag's and move.frag's colors drawn with
  //the stencil at once, by their EXPORT modules' pipelines, in place of a draw for each of its bits)
  VkShaderModule copyExportModule = VK_NULL_HANDLE, moveExportModule = VK_NULL_HANDLE;
  VkPipeline copyExportPipeline = VK_NULL_HANDLE, moveExportPipeline = VK_NULL_HANDLE;
  //(a target's colors' alpha set from its stencil, Command::Alpha: copy.frag's ALPHA module's pipeline)
  VkShaderModule copyAlphaModule = VK_NULL_HANDLE;
  VkPipeline alphaPipeline = VK_NULL_HANDLE;
  //(moves' (Command::Move, move.frag): its set's layout (the source's colors and stencils), its pipelines (MODE 0
  //and 1) and their layout, its DEPTH module's pipeline (into a target's depth: Backend::depthMoves), and the pictures
  //the source's pixels are taken into, with the set that samples them, made larger as wanted)
  VkDescriptorSetLayout moveSetLayout = VK_NULL_HANDLE;
  VkShaderModule moveModule = VK_NULL_HANDLE, moveDepthModule = VK_NULL_HANDLE;
  VkPipelineLayout moveLayout = VK_NULL_HANDLE;
  VkPipeline movePipelines[2] = {}, moveDepthPipeline = VK_NULL_HANDLE;
  Image moveColors, moveStencils;
  u32 moveWidth = 0, moveHeight = 0, moveStencilWidth = 0;
  VkDescriptorSet moveSet = VK_NULL_HANDLE;
  Image shrunk;
  u32 shrunkWidth = 0, shrunkHeight = 0;
  struct Squeeze { u32 readback, width, height; };
  std::vector<Squeeze> squeezes;
  //(the last finish()'s read backs of depths alone, Readback's parts 2: readback n's, its width and height; and the
  //depths readDepth() made of one, the GE's 16-bit ones, or fast mode's rasterizer depths, part 124)
  std::vector<Squeeze> depthReads;
  std::vector<u16> depthsRead;
  std::vector<VkBufferImageCopy> rows;
  std::vector<Retired> retired;
  //Presenting: whether the instance and device can (canPresent); the window shown on (the host's, as handed over),
  //its surface and swapchain (made again when rebuild says it's out of date), and failed: presenting given up for
  //this window. The swapchain's images, each with its view, framebuffer and the semaphore its drawing signals for
  //the present; the render pass and present.frag's pipelines (FORMAT 0-3) for the swapchain's format; memory's
  //picture, uploaded to be presented; the newest shot (Slot), for shot().
  struct Swapped {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkSemaphore rendered = VK_NULL_HANDLE;
  };
  bool canPresent = false, failed = false, rebuild = false;
  //(VK_GOOGLE_display_timing on Android: enabled only when advertised beside swapchain, timestamp active unless
  //PHOBOS_PSP_VK_DISPLAY_TIMING is 0/off/false; presentID is a non-zero wrapping u32)
  bool displayTimingEnabled = false, displayTimingActive = false;
  u32 presentTimingId = 0;
  //(opt-in Vulkan timing counters: PHOBOS_PSP_VK_STATS=1, or PHOBOS_GPU_STATS for the existing gpustats path;
  //zero cost when off. Per-second log keeps queuePresentUs/maxQueuePresentUs measurable on a device)
  bool vkStats = false;
  std::chrono::steady_clock::time_point vkStatsWindowStart{};
  u64 vkSubmitCount = 0, vkPresentCount = 0;
  u64 vkQueueSubmitNs = 0, vkQueuePresentNs = 0;
  u64 vkMaxQueueSubmitNs = 0, vkMaxQueuePresentNs = 0;
  u64 vkPrevRecording = 0, vkPrevSubmitting = 0, vkPrevWaiting = 0;
  //The render pass's subpass, and so every pipeline, asks for rasterization order (readsInOrder as the device was
  //made: the renderer may stop counting on it later, splitting draws again, while the pass stays as it was)
  bool orderedPass = false;
  void* shownOn = nullptr;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  VkExtent2D swapExtent{};
  VkFormat swapFormat = VK_FORMAT_UNDEFINED;  //(its imageFormat, and the surface's formats changed: rebuild says so)
  u32 swapRebuilt = 0;  //(swapchains made since a frame was last presented without complaint: a surface that calls
                        //every present suboptimal is not remade forever, see stale())
  std::vector<Swapped> swapImages;
  //(swapchains, their images, and surfaces let go of after a run never ended, timedOut: held, the window still
  //connected to its surface, till every run has ended, then destroyed: releaseHeld())
  std::vector<Swapped> heldImages;
  std::vector<VkSwapchainKHR> heldSwapchains;
  std::vector<VkSurfaceKHR> heldSurfaces;
  VkFormat presentFormat = VK_FORMAT_UNDEFINED;
  VkRenderPass presentPass = VK_NULL_HANDLE;
  VkShaderModule presentModule = VK_NULL_HANDLE;
  VkPipelineLayout presentLayout = VK_NULL_HANDLE;
  VkPipeline presentPipelines[4] = {};
  Staged shownPicture;
  std::vector<u32> shotPixels;
  u32 shotWidth = 0, shotHeight = 0, shotFormat = 3;
  bool shotNew = false;
  static constexpr u64 AcquireTimeout = 100'000'000;  //(a tenth of a second: a frame not shown rather than stuck)

  ~VulkanBackend() override {
    {
      std::lock_guard lock{pipelineMutex_};
      pipelineQuit_ = true;
    }
    pipelineReady_.notify_all();
    pipelineHeld_.notify_all();
    if(pipelineThread_.joinable()) pipelineThread_.join();
    clearPipelineFast(), invalidateTargetFast(), invalidateTextureFast();
    if(!timedOut && device) {
      vk.vkDeviceWaitIdle(device);
      for(auto& [id, t] : targetImages) destroy(t);
      for(auto& [id, t] : textureImages) destroy(t);
      for(auto& t : spareTextures) destroy(t);
      for(auto& [key, pipeline] : pipelineCache_) if(pipeline) vk.vkDestroyPipeline(device, pipeline, nullptr);
      for(auto& r : retired) destroy(r);
      for(auto* staged : {&stagedColors, &stagedDepths}) {
        if(staged->set) vk.vkFreeDescriptorSets(device, descriptorPool, 1, &staged->set);
        destroy(staged->image);
      }
      destroy(shrunk), destroy(paletteImage);
      dropSurface();
      dropPresentPass();
      if(presentLayout) vk.vkDestroyPipelineLayout(device, presentLayout, nullptr);
      if(presentModule) vk.vkDestroyShaderModule(device, presentModule, nullptr);
      if(shownPicture.set) vk.vkFreeDescriptorSets(device, descriptorPool, 1, &shownPicture.set);
      destroy(shownPicture.image);
      for(auto pipeline : copyPipelines) if(pipeline) vk.vkDestroyPipeline(device, pipeline, nullptr);
      for(auto pipeline : {copyExportPipeline, moveExportPipeline, alphaPipeline, moveDepthPipeline}) {
        if(pipeline) vk.vkDestroyPipeline(device, pipeline, nullptr);
      }
      for(auto module : {copyExportModule, moveExportModule, copyAlphaModule, moveDepthModule}) {
        if(module) vk.vkDestroyShaderModule(device, module, nullptr);
      }
      if(copyLayout) vk.vkDestroyPipelineLayout(device, copyLayout, nullptr);
      for(auto pipeline : movePipelines) if(pipeline) vk.vkDestroyPipeline(device, pipeline, nullptr);
      if(moveSet) vk.vkFreeDescriptorSets(device, descriptorPool, 1, &moveSet);
      destroy(moveColors), destroy(moveStencils);
      if(moveLayout) vk.vkDestroyPipelineLayout(device, moveLayout, nullptr);
      if(moveSetLayout) vk.vkDestroyDescriptorSetLayout(device, moveSetLayout, nullptr);
      if(moveModule) vk.vkDestroyShaderModule(device, moveModule, nullptr);
      if(copyVertexModule) vk.vkDestroyShaderModule(device, copyVertexModule, nullptr);
      if(copyFragmentModule) vk.vkDestroyShaderModule(device, copyFragmentModule, nullptr);
      for(auto& slot : slots) {
        release(slot.staging), release(slot.shot);
        if(slot.fence) vk.vkDestroyFence(device, slot.fence, nullptr);
        if(slot.acquired) vk.vkDestroySemaphore(device, slot.acquired, nullptr);
        if(slot.queries) vk.vkDestroyQueryPool(device, slot.queries, nullptr);
      }
      release(readback);
      if(commandPool) vk.vkDestroyCommandPool(device, commandPool, nullptr);
      if(pipelineCache) vk.vkDestroyPipelineCache(device, pipelineCache, nullptr);
      if(vertexModule) vk.vkDestroyShaderModule(device, vertexModule, nullptr);
      if(transformModule) vk.vkDestroyShaderModule(device, transformModule, nullptr);
      if(fragmentModule) vk.vkDestroyShaderModule(device, fragmentModule, nullptr);
      if(fragmentDepthModule) vk.vkDestroyShaderModule(device, fragmentDepthModule, nullptr);
      if(fragmentUndeclaredModule) vk.vkDestroyShaderModule(device, fragmentUndeclaredModule, nullptr);
      if(fragmentNoReadsModule) vk.vkDestroyShaderModule(device, fragmentNoReadsModule, nullptr);
      if(fragmentNoReadsDepthModule) vk.vkDestroyShaderModule(device, fragmentNoReadsDepthModule, nullptr);
      if(fragmentNoReadsUndeclaredModule) {
        vk.vkDestroyShaderModule(device, fragmentNoReadsUndeclaredModule, nullptr);
      }
      if(sampler) vk.vkDestroySampler(device, sampler, nullptr);
      if(stencilSampler) vk.vkDestroySampler(device, stencilSampler, nullptr);
      if(descriptorPool) vk.vkDestroyDescriptorPool(device, descriptorPool, nullptr);
      if(pipelineLayout) vk.vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
      if(setLayout) vk.vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
      if(frameLayout) vk.vkDestroyDescriptorSetLayout(device, frameLayout, nullptr);
      if(transformLayout) vk.vkDestroyDescriptorSetLayout(device, transformLayout, nullptr);
      for(auto& family : renderPasses) {
        for(auto& color : family) for(auto& depth : color) for(auto& pass : depth) {
          if(pass) vk.vkDestroyRenderPass(device, pass, nullptr);
        }
      }
      for(auto& pass : depthPasses) if(pass) vk.vkDestroyRenderPass(device, pass, nullptr);
      vk.vkDestroyDevice(device, nullptr);
    } else if(device) {
      dropSurface(), releaseHeld();  //(the rest left as it is, but the window let go of where the runs have ended)
    }
    if(!timedOut && instance) vk.vkDestroyInstance(instance, nullptr);
    #if !defined(_WIN32)
    if(library) dlclose(library);
    #endif
  }

  auto name() const -> std::string override { return "Vulkan: " + deviceName; }

  //Memory of one of the wanted kinds, the first there is, for what needs it.
  auto allocate(const VkMemoryRequirements& needs, std::initializer_list<VkMemoryPropertyFlags> wanted,
                VkDeviceMemory& memory, VkMemoryPropertyFlags* got = nullptr) -> bool {
    for(auto flags : wanted) {
      for(u32 type = 0; type < memoryTypes.memoryTypeCount; type++) {
        auto has = memoryTypes.memoryTypes[type].propertyFlags;
        if(!(needs.memoryTypeBits >> type & 1) || (has & flags) != flags) continue;
        auto info = made<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        info.allocationSize = needs.size, info.memoryTypeIndex = type;
        if(vk.vkAllocateMemory(device, &info, nullptr, &memory) != VK_SUCCESS) continue;
        if(got) *got = has;
        return true;
      }
    }
    return false;
  }

  //A buffer the host writes (staging: coherent) or reads (read-backs: cached, the GPU's writes made visible by
  //invalidating), mapped for good.
  auto make(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage, bool reading) -> bool {
    release(buffer);
    auto info = made<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    info.size = size, info.usage = usage, info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if(vk.vkCreateBuffer(device, &info, nullptr, &buffer.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements needs;
    vk.vkGetBufferMemoryRequirements(device, buffer.buffer, &needs);
    constexpr auto Visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, Coherent = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    constexpr auto Cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    VkMemoryPropertyFlags got = 0;
    bool allocated = reading ? allocate(needs, {Visible | Cached | Coherent, Visible | Cached, Visible | Coherent},
                                        buffer.memory, &got)
                             : allocate(needs, {Visible | Coherent}, buffer.memory, &got);
    if(!allocated) return release(buffer), false;
    buffer.coherent = got & Coherent;
    void* mapped = nullptr;
    if(vk.vkBindBufferMemory(device, buffer.buffer, buffer.memory, 0) != VK_SUCCESS ||
       vk.vkMapMemory(device, buffer.memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
      return release(buffer), false;
    }
    buffer.mapped = (u8*)mapped, buffer.size = size;
    return true;
  }
  auto release(Buffer& buffer) -> void {
    if(buffer.buffer) vk.vkDestroyBuffer(device, buffer.buffer, nullptr);
    if(buffer.memory) vk.vkFreeMemory(device, buffer.memory, nullptr);  //(unmapped with it)
    buffer = {};
  }

  auto make(Image& image, u32 width, u32 height, VkFormat format, VkImageUsageFlags usage,
            VkImageAspectFlags aspect) -> bool {
    auto info = made<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    info.imageType = VK_IMAGE_TYPE_2D, info.format = format, info.extent = {width, height, 1};
    info.mipLevels = 1, info.arrayLayers = 1, info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL, info.usage = usage, info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if(vk.vkCreateImage(device, &info, nullptr, &image.image) != VK_SUCCESS) return false;
    VkMemoryRequirements needs;
    vk.vkGetImageMemoryRequirements(device, image.image, &needs);
    if(!allocate(needs, {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0}, image.memory)) return false;
    if(vk.vkBindImageMemory(device, image.image, image.memory, 0) != VK_SUCCESS) return false;
    auto view = made<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    view.image = image.image, view.viewType = VK_IMAGE_VIEW_TYPE_2D, view.format = format;
    view.subresourceRange = {aspect, 0, 1, 0, 1};
    return vk.vkCreateImageView(device, &view, nullptr, &image.view) == VK_SUCCESS;
  }
  auto destroy(Image& image) -> void {
    if(image.view) vk.vkDestroyImageView(device, image.view, nullptr);
    if(image.image) vk.vkDestroyImage(device, image.image, nullptr);
    if(image.memory) vk.vkFreeMemory(device, image.memory, nullptr);
    image = {};
  }
  auto destroy(Target& t) -> void {
    if(t.set) vk.vkFreeDescriptorSets(device, descriptorPool, 1, &t.set);
    if(t.sampled) vk.vkFreeDescriptorSets(device, descriptorPool, 1, &t.sampled);
    if(t.frame) vk.vkFreeDescriptorSets(device, descriptorPool, 1, &t.frame);
    if(t.framebuffer) vk.vkDestroyFramebuffer(device, t.framebuffer, nullptr);
    if(t.readsFramebuffer) vk.vkDestroyFramebuffer(device, t.readsFramebuffer, nullptr);
    if(t.depthFramebuffer) vk.vkDestroyFramebuffer(device, t.depthFramebuffer, nullptr);
    destroy(t.color), destroy(t.depth);
  }
  auto destroy(Texture& t) -> void {
    if(t.set) vk.vkFreeDescriptorSets(device, descriptorPool, 1, &t.set);
    destroy(t.image);
  }
  auto destroy(Retired& r) -> void {
    if(r.framebuffer) vk.vkDestroyFramebuffer(device, r.framebuffer, nullptr);
    if(r.readsFramebuffer) vk.vkDestroyFramebuffer(device, r.readsFramebuffer, nullptr);
    if(r.depthFramebuffer) vk.vkDestroyFramebuffer(device, r.depthFramebuffer, nullptr);
    if(r.set) vk.vkFreeDescriptorSets(device, descriptorPool, 1, &r.set);
    if(r.sampled) vk.vkFreeDescriptorSets(device, descriptorPool, 1, &r.sampled);
    if(r.frame) vk.vkFreeDescriptorSets(device, descriptorPool, 1, &r.frame);
    destroy(r.color), destroy(r.depth);
  }
  auto destroy(Swapped& image) -> void {
    if(image.framebuffer) vk.vkDestroyFramebuffer(device, image.framebuffer, nullptr);
    if(image.view) vk.vkDestroyImageView(device, image.view, nullptr);
    if(image.rendered) vk.vkDestroySemaphore(device, image.rendered, nullptr);
  }

  //(the render pass for a pass: with or without shader blending's input attachment, with each attachment's load op
  //LOAD or DONT_CARE, and with the stencil stored or DONT_CARE (5650: no stencil). The families' subpasses differ
  //(input attachment and dependency, rasterization order where the GPU has it), while within a family load/store ops
  //don't affect compatibility.)
  auto passFor(bool reads, bool colorDontCare, bool depthDontCare, bool stencilStore = true) -> VkRenderPass {
    auto& renderPass = renderPasses[reads][colorDontCare][depthDontCare][stencilStore];
    if(renderPass) return renderPass;
    VkAttachmentDescription attachments[2] = {
      {0, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT,
       colorDontCare ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE,
       VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, ColorLayout, ColorLayout},
      {0, depthFormat, VK_SAMPLE_COUNT_1_BIT,
       depthDontCare ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE,
       !stencilStore ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
                     : depthDontCare ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD,
       !stencilStore ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE,
       DepthLayout, DepthLayout}};
    VkAttachmentReference color{0, ColorLayout}, depth{1, DepthLayout};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1, subpass.pColorAttachments = &color, subpass.pDepthStencilAttachment = &depth;
    //(the colors its input attachment too, for shader blending, with the dependency on itself its barriers need)
    if(reads) {
      subpass.inputAttachmentCount = 1, subpass.pInputAttachments = &color;
      if(readsInOrder) subpass.flags = VK_SUBPASS_DESCRIPTION_RASTERIZATION_ORDER_ATTACHMENT_COLOR_ACCESS_BIT_EXT;
    }
    VkSubpassDependency dependencies[2] = {
      //(the pass's attachments: what wrote them before this pass (transfers, earlier passes' color writes and
      //depth/stencil writes) is made visible to its loads, stores, tests, blending and input reads)
      {VK_SUBPASS_EXTERNAL, 0,
       VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
       VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
         VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
       VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
       VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
       0},
      {0, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT}};
    auto passInfo = made<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
    passInfo.attachmentCount = 2, passInfo.pAttachments = attachments;
    passInfo.subpassCount = 1, passInfo.pSubpasses = &subpass;
    passInfo.dependencyCount = reads ? 2 : 1, passInfo.pDependencies = dependencies;
    if(vk.vkCreateRenderPass(device, &passInfo, nullptr, &renderPass) != VK_SUCCESS) renderPass = VK_NULL_HANDLE;
    return renderPass;
  }

  //(the depth-only render pass for parts 2 moves: no color attachment, the depth loaded and stored, its stencil loaded
  //and stored where the target keeps one (a 5650 target's is DONT_CARE))
  auto depthPassFor(bool stencilStore) -> VkRenderPass {
    auto& renderPass = depthPasses[stencilStore];
    if(renderPass) return renderPass;
    VkAttachmentDescription depth{0, depthFormat, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD,
                                  VK_ATTACHMENT_STORE_OP_STORE,
                                  stencilStore ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                  stencilStore ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                  DepthLayout, DepthLayout};
    VkAttachmentReference depthRef{0, DepthLayout};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 0, subpass.pColorAttachments = nullptr;
    subpass.pDepthStencilAttachment = &depthRef;
    VkSubpassDependency dependency{
      VK_SUBPASS_EXTERNAL, 0,
      VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
      VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
      VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0};
    auto passInfo = made<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
    passInfo.attachmentCount = 1, passInfo.pAttachments = &depth;
    passInfo.subpassCount = 1, passInfo.pSubpasses = &subpass;
    passInfo.dependencyCount = 1, passInfo.pDependencies = &dependency;
    if(vk.vkCreateRenderPass(device, &passInfo, nullptr, &renderPass) != VK_SUCCESS) renderPass = VK_NULL_HANDLE;
    return renderPass;
  }

  auto makeTargetFramebuffer(Target& t, bool reads, u32 width, u32 height) -> bool {
    auto renderPass = passFor(reads, false, false);
    if(!renderPass) return false;
    VkImageView views[2] = {t.color.view, t.depth.view};
    auto info = made<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
    info.renderPass = renderPass, info.attachmentCount = 2, info.pAttachments = views;
    info.width = width, info.height = height, info.layers = 1;
    return vk.vkCreateFramebuffer(device, &info, nullptr,
                                  reads ? &t.readsFramebuffer : &t.framebuffer) == VK_SUCCESS;
  }

  //(a target's depth-only framebuffer, made when a parts 2 move first draws into its depth and remade after fit())
  auto makeDepthFramebuffer(Target& t) -> bool {
    if(t.depthFramebuffer) return true;
    //(depthPassFor(true) and depthPassFor(false) differ only in stencil load/store ops, so they're render-pass
    //compatible; one framebuffer serves both, as passFor()'s variants do for the full passes)
    auto renderPass = depthPassFor(true);
    if(!renderPass) return false;
    auto info = made<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
    info.renderPass = renderPass, info.attachmentCount = 1, info.pAttachments = &t.depth.view;
    info.width = t.width * scale, info.height = t.rows * scale, info.layers = 1;
    if(vk.vkCreateFramebuffer(device, &info, nullptr, &t.depthFramebuffer) != VK_SUCCESS) {
      t.depthFramebuffer = VK_NULL_HANDLE;
      return false;
    }
    return true;
  }

  //A target's pictures, rows of the PSP's tall (and its width), at the scale: the colors (sampled too, to be shown,
  //and read by shader blending's draws: Target::frame) and the depth and stencil, and the framebuffer that draws
  //into them
  auto makePictures(Target& t, u32 rows) -> bool {
    constexpr auto Transfers = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    u32 width = t.width * scale, height = rows * scale;
    bool ok = make(t.color, width, height, VK_FORMAT_R8G8B8A8_UNORM,
                   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                   VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | Transfers,
                   VK_IMAGE_ASPECT_COLOR_BIT) &&
              make(t.depth, width, height, depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | Transfers,
                   VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    if(ok) ok = makeTargetFramebuffer(t, false, width, height);
    if(ok) {
      auto setInfo = made<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
      setInfo.descriptorPool = descriptorPool, setInfo.descriptorSetCount = 1, setInfo.pSetLayouts = &frameLayout;
      ok = vk.vkAllocateDescriptorSets(device, &setInfo, &t.frame) == VK_SUCCESS;
      if(!ok) t.frame = VK_NULL_HANDLE;
    }
    if(ok && targetTextures) {
      auto setInfo = made<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
      setInfo.descriptorPool = descriptorPool, setInfo.descriptorSetCount = 1, setInfo.pSetLayouts = &setLayout;
      ok = vk.vkAllocateDescriptorSets(device, &setInfo, &t.sampled) == VK_SUCCESS;
      if(!ok) t.sampled = VK_NULL_HANDLE;
      if(ok) {
        VkDescriptorImageInfo picture{sampler, t.color.view, ColorLayout};
        auto write = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
        write.dstSet = t.sampled, write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, write.pImageInfo = &picture;
        vk.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
      }
    }
    if(ok) {  //(and the palettes beside it)
      VkDescriptorImageInfo picture{VK_NULL_HANDLE, t.color.view, ColorLayout};
      VkDescriptorImageInfo palette{sampler, paletteImage.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      VkWriteDescriptorSet writes[2];
      for(u32 n = 0; n < 2; n++) {
        writes[n] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
        writes[n].dstSet = t.frame, writes[n].dstBinding = n, writes[n].descriptorCount = 1;
      }
      writes[0].descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, writes[0].pImageInfo = &picture;
      writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, writes[1].pImageInfo = &palette;
      vk.vkUpdateDescriptorSets(device, paletteImage.view ? 2 : 1, writes, 0, nullptr);
    }
    t.rows = rows;
    return ok;
  }

  //(at a higher resolution, a target starts as tall as a PSP's screen, 288 rows, and grows as it's
  //reached: 512 rows of 512 pixels at 10 times the PSP's size would be 300 MiB, a screen's 160)
  auto makeTarget(u32 width, u32 height) -> u32 override {
    if(lost) return 0;
    Target t;
    t.width = width, t.height = height;
    if(!makePictures(t, scale == 1 ? height : std::min(height, 288u))) return destroy(t), 0;
    u32 id = nextId++;
    targetImages[id] = t;
    invalidateTargetFast();
    if(stamping) {
      targetsMade++;
      if(targetStatsCount < 64) targetStats[targetStatsCount++] = {width, height, id};
    }
    return id;
  }

  //A target at a higher resolution made taller, before a command reaches rows past its pictures' (doubling its rows
  //rounded up to 32, at most its height: 288 to 512 in one copy at 5x): its pixels, colors, depth and stencil,
  //copied into the taller pictures, and the shorter ones destroyed once the runs that use them are done. False
  //where the GPU has no room.
  auto fit(VkCommandBuffer commands, Target& t, u32 rows) -> bool {
    if(rows <= t.rows) return true;
    Target grown;
    grown.width = t.width, grown.height = t.height;
    u32 grownRows = std::min(t.height, std::max((rows + 31) & ~31u, t.rows * 2));
    if(!makePictures(grown, grownRows)) return destroy(grown), false;
    constexpr auto DepthStencil = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    constexpr auto Source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, Destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    transition(commands, grown.color.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, Destination);
    transition(commands, grown.depth.image, DepthStencil, VK_IMAGE_LAYOUT_UNDEFINED, Destination);
    transition(commands, t.color.image, VK_IMAGE_ASPECT_COLOR_BIT, ColorLayout, Source);
    transition(commands, t.depth.image, DepthStencil, DepthLayout, Source);
    VkExtent3D extent{t.width * scale, t.rows * scale, 1};
    VkImageCopy color{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, extent};
    VkImageCopy depth{{DepthStencil, 0, 0, 1}, {}, {DepthStencil, 0, 0, 1}, {}, extent};
    vk.vkCmdCopyImage(commands, t.color.image, Source, grown.color.image, Destination, 1, &color);
    vk.vkCmdCopyImage(commands, t.depth.image, Source, grown.depth.image, Destination, 1, &depth);
    transition(commands, grown.color.image, VK_IMAGE_ASPECT_COLOR_BIT, Destination, ColorLayout);
    transition(commands, grown.depth.image, DepthStencil, Destination, DepthLayout);
    retired.push_back({submitted + 1, t.color, t.depth, t.framebuffer, t.set, t.frame, t.readsFramebuffer,
                       t.sampled, t.depthFramebuffer});
    t.color = grown.color, t.depth = grown.depth, t.framebuffer = grown.framebuffer;
    t.readsFramebuffer = grown.readsFramebuffer, t.rows = grown.rows;
    t.set = VK_NULL_HANDLE, t.frame = grown.frame, t.sampled = grown.sampled;
    t.depthFramebuffer = VK_NULL_HANDLE;
    return true;
  }

  //A Staged picture at least width x height (made afresh, the old one destroyed once its runs are done)
  auto stage(Staged& staged, u32 width, u32 height) -> bool {
    if(width <= staged.width && height <= staged.height && staged.set) return true;
    if(staged.set || staged.image.image) {
      retired.push_back({submitted + 1, staged.image, {}, VK_NULL_HANDLE, staged.set});
    }
    staged = {};
    width = std::max(width, 512u), height = std::max(height, 512u);
    if(!make(staged.image, width, height, VK_FORMAT_R8G8B8A8_UNORM,
             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) {
      return destroy(staged.image), false;
    }
    auto setInfo = made<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
    setInfo.descriptorPool = descriptorPool, setInfo.descriptorSetCount = 1, setInfo.pSetLayouts = &setLayout;
    if(vk.vkAllocateDescriptorSets(device, &setInfo, &staged.set) != VK_SUCCESS) {
      return staged.set = VK_NULL_HANDLE, destroy(staged.image), false;
    }
    VkDescriptorImageInfo image{sampler, staged.image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    auto write = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = staged.set, write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, write.pImageInfo = &image;
    vk.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    staged.width = width, staged.height = height;
    return true;
  }

  //The picture a target is shrunk into to be read back, at least width x height
  auto shrink(u32 width, u32 height) -> bool {
    if(width <= shrunkWidth && height <= shrunkHeight) return true;
    if(shrunk.image) retired.push_back({submitted + 1, shrunk});
    shrunk = {};
    shrunkWidth = std::max(width, 512u), shrunkHeight = std::max(height, 512u);
    if(make(shrunk, shrunkWidth, shrunkHeight, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) {
      return true;
    }
    destroy(shrunk), shrunkWidth = shrunkHeight = 0;
    return false;
  }
  auto dropTarget(u32 id) -> void override { graves.push_back({submitted + 1, id, false}); }
  auto setTargetFormat(u32 id, u32 format) -> void override {
    auto found = targetImages.find(id);
    if(found != targetImages.end()) found->second.format = format;
  }

  auto makeTexture(u32 width, u32 height, const u32* texels, std::shared_ptr<const void> owner) -> u32 override {
    if(lost || !width || !height) return 0;
    Texture t;
    auto kept = std::find_if(spareTextures.begin(), spareTextures.end(), [&](const Texture& s) {
      return s.width == width && s.height == height;
    });
    if(kept != spareTextures.end()) {  //(its layout undefined again, as a new one's)
      t = std::move(*kept), spareTextures.erase(kept);
      t.fresh = true, texturesKept++;
    } else {
      t.width = width, t.height = height;
      if(!make(t.image, width, height, VK_FORMAT_R8G8B8A8_UNORM,
               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) {
        return destroy(t), 0;
      }
      auto setInfo = made<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
      setInfo.descriptorPool = descriptorPool, setInfo.descriptorSetCount = 1, setInfo.pSetLayouts = &setLayout;
      if(vk.vkAllocateDescriptorSets(device, &setInfo, &t.set) != VK_SUCCESS) {
        return t.set = VK_NULL_HANDLE, destroy(t), 0;
      }
      VkDescriptorImageInfo image{sampler, t.image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      auto write = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
      write.dstSet = t.set, write.descriptorCount = 1;
      write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, write.pImageInfo = &image;
      vk.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    }
    u32 id = nextId++;
    t.left = 0, t.top = 0, t.partWidth = width, t.partHeight = height;  //(a spare may have been a part)
    if(texels) {
      if(owner) t.pending = texels, t.owner = std::move(owner);
      else t.copied.assign(texels, texels + width * height), t.pending = t.copied.data();
      uploading.push_back(id);
    }
    textureImages[id] = std::move(t);
    invalidateTextureFast();
    return id;
  }
  //(the part alone put on the GPU: its texels stay the owner's till then)
  auto makeTexturePart(u32 textureWidth, u32 textureHeight, const u32* texels, u32 left, u32 top, u32 width,
                       u32 height, std::shared_ptr<const void> owner) -> u32 override {
    if(u64(left) + width > textureWidth || u64(top) + height > textureHeight) return 0;
    if(!owner || !width || !height) {
      return Backend::makeTexturePart(textureWidth, textureHeight, texels, left, top, width, height, owner);
    }
    u32 id = makeTexture(textureWidth, textureHeight, nullptr, {});
    if(!id) return 0;
    Texture& t = textureImages[id];
    t.pending = texels, t.owner = std::move(owner);
    t.left = left, t.top = top, t.partWidth = width, t.partHeight = height;
    uploading.push_back(id);
    return id;
  }
  auto dropTexture(u32 id) -> void override { graves.push_back({submitted + 1, id, true}); }

  auto makePalette(const u32* entries) -> u32 override {
    if(lost || !palettes || freePalettes.empty()) return 0;
    u32 row = freePalettes.back();
    freePalettes.pop_back();
    auto& pending = pendingPalettes.emplace_back();
    pending.first = row, std::memcpy(pending.second.data(), entries, sizeof(pending.second));
    return row;
  }
  auto dropPalette(u32 id) -> void override { paletteGraves.push_back({submitted + 1, id}); }

  //A texture let go of, its run done, kept for another of its size (spareTextures), or destroyed.
  auto spare(Texture&& t) -> void {
    auto bytes = [](const Texture& t) { return u64(t.width) * t.height * 4; };
    t.pending = nullptr, t.owner.reset(), t.copied = {};
    if(bytes(t) > SpareBytes / 4) return destroy(t);
    u64 kept = bytes(t);
    for(auto& s : spareTextures) kept += bytes(s);
    while(!spareTextures.empty() && (spareTextures.size() >= MostSpares || kept > SpareBytes)) {
      kept -= bytes(spareTextures.front());
      destroy(spareTextures.front()), spareTextures.erase(spareTextures.begin());
    }
    spareTextures.push_back(std::move(t));
  }

  //Those let go of whose runs are done, destroyed (textures kept as spares).
  auto bury() -> void {
    for(auto grave = paletteGraves.begin(); grave != paletteGraves.end();) {
      if(grave->first > completed) { grave++; continue; }
      freePalettes.push_back(grave->second), grave = paletteGraves.erase(grave);
    }
    for(auto r = retired.begin(); r != retired.end();) {
      if(r->serial > completed) { r++; continue; }
      destroy(*r), r = retired.erase(r);
    }
    for(auto grave = graves.begin(); grave != graves.end();) {
      if(grave->serial > completed) { grave++; continue; }
      if(grave->texture) {
        auto t = textureImages.find(grave->id);
        if(t != textureImages.end()) spare(std::move(t->second)), textureImages.erase(t), invalidateTextureFast();
      } else {
        auto t = targetImages.find(grave->id);
        if(t != targetImages.end()) destroy(t->second), targetImages.erase(t), invalidateTargetFast();
      }
      grave = graves.erase(grave);
    }
  }

  auto wait(Slot& slot) -> bool {
    if(!slot.busy) return true;
    VkResult waited = vk.vkWaitForFences(device, 1, &slot.fence, VK_TRUE, Timeout);
    if(waited == VK_TIMEOUT) return lost = timedOut = true, false;  //(the fence still waited on: left as it is)
    if(waited != VK_SUCCESS) return lost = true, false;
    vk.vkResetFences(device, 1, &slot.fence);
    slot.busy = false;
    if((timing || drawTiming) && slot.stamps >= 2 && slot.queries) {  //(the run's timestamps: each kind's stretch, and its time)
      u64 times[MaxStamps]{};
      if(vk.vkGetQueryPoolResults(device, slot.queries, 0, slot.stamps, sizeof(times[0]) * slot.stamps, times,
                                  sizeof(times[0]), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        double period = chosen.limits.timestampPeriod ? chosen.limits.timestampPeriod : 1.0;  //(nanoseconds a tick)
        for(u32 n = 0; n + 1 < slot.stamps; n++) {
          if(times[n + 1] <= times[n]) continue;
          kindNanos[int(slot.stampKinds[n])] += u64(double(times[n + 1] - times[n]) * period);
          timedSpans++;
        }
        if(drawTiming) {  //(each draw's stretch — from its stamp to the next — into its bucket and its record)
          for(u32 n = 0; n + 1 < slot.stamps; n++) {
            u32 index = slot.drawIndex[n];
            if(index >= drawRecords.size()) continue;
            if(times[n + 1] <= times[n]) continue;
            double ns = double(times[n + 1] - times[n]) * period;
            int bucket = int(std::floor(std::log2(std::max(ns, 1.0)))) - 10;
            drawTimes[std::clamp(bucket, 0, 23)]++;
            drawRecords[index].ns = u64(ns);
          }
        }
      }
      slot.stamps = 0;
    }
    completed = std::max(completed, slot.serial);
    if(slot.shooting) keep(slot);
    return true;
  }

  //A done run's shot of what it presented, kept as the newest (shot())
  auto keep(Slot& slot) -> void {
    slot.shooting = false;
    if(!slot.shot.coherent) {
      auto range = made<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
      range.memory = slot.shot.memory, range.offset = 0, range.size = VK_WHOLE_SIZE;
      vk.vkInvalidateMappedMemoryRanges(device, 1, &range);
    }
    auto pixels = (const u32*)slot.shot.mapped;
    shotPixels.assign(pixels, pixels + u64(slot.shotWidth) * slot.shotHeight);
    shotWidth = slot.shotWidth, shotHeight = slot.shotHeight, shotFormat = slot.shotFormat, shotNew = true;
  }
  auto waitAll() -> bool {
    for(u32 n = 1; n <= Slots; n++) {  //(oldest first)
      if(!wait(slots[(next + n - 1) % Slots])) return false;
    }
    bury();
    return true;
  }

  static auto compare(u8 ge) -> VkCompareOp {
    static constexpr VkCompareOp ops[8] = {VK_COMPARE_OP_NEVER, VK_COMPARE_OP_ALWAYS, VK_COMPARE_OP_EQUAL,
      VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_LESS, VK_COMPARE_OP_LESS_OR_EQUAL, VK_COMPARE_OP_GREATER,
      VK_COMPARE_OP_GREATER_OR_EQUAL};
    return ops[ge & 7];
  }
  static auto factor(u8 f) -> VkBlendFactor {
    static constexpr VkBlendFactor factors[] = {VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE,
      VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_DST_COLOR,
      VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
      VK_BLEND_FACTOR_CONSTANT_COLOR, VK_BLEND_FACTOR_SRC1_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR,
      VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA};
    return f < std::size(factors) ? factors[f] : VK_BLEND_FACTOR_ONE;
  }
  static auto stencilOperation(u8 o) -> VkStencilOp {
    static constexpr VkStencilOp ops[6] = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_REPLACE,
      VK_STENCIL_OP_INVERT, VK_STENCIL_OP_INCREMENT_AND_CLAMP, VK_STENCIL_OP_DECREMENT_AND_CLAMP};
    return o < 6 ? ops[o] : VK_STENCIL_OP_KEEP;
  }

  auto synchronousPipelines(bool on) -> void override { synchronousPipelines_ = on; }
  auto synchronousPipelines() const -> bool override { return synchronousPipelines_; }
  auto holdPipelines(bool on) -> void override {
    {
      std::lock_guard lock{pipelineMutex_};
      pipelineHold_ = on;
    }
    pipelineHeld_.notify_all();
  }
  auto waitPipelines() -> void override {
    std::unique_lock lock{pipelineMutex_};
    pipelineMade_.wait(lock, [&] { return pipelineQueue_.empty() && pipelineInFlight_ == 0; });
  }

  //(the worker: takes the keys met, makes their pipelines, keeps them; asleep otherwise. A key stays in hand — in
  //pipelineQueued_ — until makePipeline() has put it in the cache, so a PRIM drawn with it while the driver makes it is
  //not handed over a second time.)
  auto pipelineWorker() -> void {
    for(;;) {
      PipelineKey k;
      {
        std::unique_lock lock{pipelineMutex_};
        pipelineReady_.wait(lock, [&] { return pipelineQuit_ || !pipelineQueue_.empty(); });
        if(pipelineQuit_) return;
        k = std::move(pipelineQueue_.back());
        pipelineQueue_.pop_back();
        pipelineInFlight_++;
      }
      bool canceled = false;
      if(!pipelineQuit_) {
        std::unique_lock hold{pipelineMutex_};
        pipelineHeld_.wait(hold, [&] { return pipelineQuit_ || !pipelineHold_; });
        if(!pipelineQuit_) {
          if(pipelineQueued_.find(k) == pipelineQueued_.end()) {
            canceled = true;  //(a synchronous call took it out of hand and made it)
          } else {
            pipelineWorkingKey_ = k, pipelineWorking_ = true;
          }
        }
      }
      if(pipelineQuit_ || canceled) {
        std::lock_guard lock{pipelineMutex_};
        if(pipelineWorking_ && pipelineWorkingKey_ == k) pipelineWorking_ = false;
        pipelineInFlight_--;
        pipelineMade_.notify_all();
        if(pipelineQuit_) return;
        continue;
      }
      makePipeline(k);
      {
        std::lock_guard lock{pipelineMutex_};
        pipelineWorking_ = false;
        pipelineInFlight_--;
        pipelineMade_.notify_all();
      }
    }
  }

  //The pipeline for a key: made the first time it's met (on the worker, or as asked), and kept (VK_NULL_HANDLE where
  //the driver wouldn't). VK_NULL_HANDLE too while the worker has it in hand and hasn't made it yet: that PRIM is the
  //software renderer's this frame.
  auto pipelineFor(const GPU::Pipeline& pipeline, bool readsPass, bool sync = false) -> VkPipeline {
    PipelineKey k{pipeline, readsPass};
    auto& fast = pipelineFast_[PipelineKeyHash{}(k) & (PipelineFastSize - 1)];
    if(fast.valid && fast.pipeline && fast.key == k) return fast.pipeline;
    {
      std::unique_lock lock{pipelineMutex_};
      if(auto found = pipelineCache_.find(k); found != pipelineCache_.end()) {
        if(found->second) fast = {k, found->second, true};
        return found->second;
      }
      if(!synchronousPipelines_) {
        if(pipeline.transformed && !transformModule) {
          pipelineCache_[k] = VK_NULL_HANDLE;
          fast.valid = false;
          return VK_NULL_HANDLE;
        }
        if(!sync) {
          if(pipelineQueued_.insert(k).second) {
            pipelineQueue_.push_back(k);
            if(!pipelineThread_.joinable()) pipelineThread_ = std::thread([this] { pipelineWorker(); });
            pipelineReady_.notify_one();
          }
          return VK_NULL_HANDLE;
        }
        //(sync: a draw that already passed drawable() must not be dropped in a mixed pass. If the worker is making
        //this key now, wait for it; if it is only waiting in hand, take it out so the worker skips it, and make it
        //here, so no key is made twice or raced with the worker)
        if(pipelineWorking_ && pipelineWorkingKey_ == k) {
          pipelineMade_.wait(lock, [&] {
            return !pipelineWorking_ || !(pipelineWorkingKey_ == k) || pipelineQuit_;
          });
          if(auto found = pipelineCache_.find(k); found != pipelineCache_.end()) {
            if(found->second) fast = {k, found->second, true};
            return found->second;
          }
          if(pipelineQuit_) return VK_NULL_HANDLE;
        } else if(pipelineQueued_.find(k) != pipelineQueued_.end()) {
          auto it = std::find(pipelineQueue_.begin(), pipelineQueue_.end(), k);
          if(it != pipelineQueue_.end()) pipelineQueue_.erase(it);
          pipelineQueued_.erase(k);
        }
      }
    }
    VkPipeline pipelineMade = makePipeline(k);
    if(pipelineMade) fast = {k, pipelineMade, true};
    else fast.valid = false;
    return pipelineMade;
  }

  //(the pipeline itself, with the driver's cache: one thread at a time)
  auto makePipeline(const PipelineKey& key) -> VkPipeline {
    const GPU::Pipeline& k = key.pipeline;
    if(k.transformed && !transformModule) {
      std::lock_guard lock{pipelineMutex_};
      return pipelineCache_[key] = VK_NULL_HANDLE;
    }
    //(the 21st, FASTFILTER: above 1x, the fast renderer samples a whole decoded texture with the GPU's own linear
    //filter, all of its draws alike so that a PRIM drawn among the GPU-transformed meshes and one drawn apart still
    //come out the same. The renderer's mode, not `transforms`: that can be turned off after the start-up check, and
    //a pipeline's constants cannot change.)
    u32 constants[21] = {k.textured, k.function, k.alphaTest, k.colorTest, k.fog, k.depthRange, k.clear, k.source,
                         k.destination, k.alphaOut, k.dither, k.quantize, k.logic, k.clamp, k.texels, k.reads,
                         k.blending, k.term, k.flat, k.indexed, filter ? 1u : 0u};
    VkSpecializationMapEntry entries[21];
    for(u32 n = 0; n < 21; n++) entries[n] = {n, n * 4, 4};
    VkSpecializationInfo specialization{21, entries, sizeof(constants), constants};
    //(the GE's whole-number depth, draw.frag's DEPTHS, where the depth decides the test or is written: declared never
    //above the depth rasterized, which is then a step and a half above the GE's (draw.vert's ABOVE), where the
    //device clamps the depth and the corners' depths are the GE's 0-65535, as 3D's are held; else undeclared, the
    //depth rasterized at the GE's: Backend::depthBuild())
    bool depths = k.depths(), declared = depths && depthClamp && !k.outside;
    //(fast mode's depth: draw.frag's DEPTHS build writes gl_FragDepth, and a shader that writes the depth may keep the
    //GPU from testing it before it runs, so every overdraw layer's shader runs. Fast mode takes the rasterizer's depth
    //instead, its pipelines still testing and writing it, and the early test with it: 13% of the frame at 5x on Ghost
    //of Sparta, with the GE's floored 16-bit depth's last fraction given up (2.8% of the title's pixels differ, 0.13%
    //by more than 8 levels).)
    bool shaderDepths = depths && !fast;
    u32 above = declared && shaderDepths;
    VkShaderModule fragment = key.readsPass
      ? (!shaderDepths ? fragmentModule : declared ? fragmentDepthModule : fragmentUndeclaredModule)
      : (!shaderDepths ? fragmentNoReadsModule
                       : declared ? fragmentNoReadsDepthModule : fragmentNoReadsUndeclaredModule);
    VkSpecializationMapEntry aboveEntry{0, 0, 4};
    VkSpecializationInfo vertexSpecialization{1, &aboveEntry, sizeof(above), &above};
    //(fast mode's 3D: transform.vert, taking the GE's vertices)
    VkPipelineShaderStageCreateInfo stages[2] = {
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT,
       k.transformed ? transformModule : vertexModule, "main", &vertexSpecialization},
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
       fragment, "main", &specialization}};
    using V = GPU::Vertex;
    using M = GPU::Model;
    VkVertexInputBindingDescription binding{0, k.transformed ? u32(sizeof(M)) : u32(sizeof(V)),
                                            VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[8] = {
      {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, u32(offsetof(V, x))},
      {1, 0, VK_FORMAT_R32G32B32_SFLOAT, u32(offsetof(V, u))},
      {2, 0, VK_FORMAT_R8G8B8A8_UNORM, u32(offsetof(V, color))},
      {3, 0, VK_FORMAT_R8G8B8A8_UNORM, u32(offsetof(V, specular))},
      {4, 0, VK_FORMAT_R32_SFLOAT, u32(offsetof(V, fog))},
      {5, 0, VK_FORMAT_R32_UINT, u32(offsetof(V, flags))},
      {6, 0, VK_FORMAT_R32G32B32A32_SFLOAT, u32(offsetof(V, columnFirst))},
      {7, 0, VK_FORMAT_R32G32_SINT, u32(offsetof(V, columnStart))}};
    //(and over the first two weights, a vertex the GE put on the screen's shine and flags: GPU::Model::OnScreen)
    VkVertexInputAttributeDescription models[9] = {
      {0, 0, VK_FORMAT_R32G32B32_SFLOAT, u32(offsetof(M, x))},
      {1, 0, VK_FORMAT_R32G32B32_SFLOAT, u32(offsetof(M, normal))},
      {2, 0, VK_FORMAT_R32G32_SFLOAT, u32(offsetof(M, u))},
      {3, 0, VK_FORMAT_R8G8B8A8_UNORM, u32(offsetof(M, color))},
      {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, u32(offsetof(M, weights))},
      {5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, u32(offsetof(M, weights) + 16)},
      {6, 0, VK_FORMAT_R32_UINT, u32(offsetof(M, transform))},
      {7, 0, VK_FORMAT_R8G8B8A8_UNORM, u32(offsetof(M, weights))},
      {8, 0, VK_FORMAT_R32_UINT, u32(offsetof(M, weights) + 4)}};
    auto input = made<VkPipelineVertexInputStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    input.vertexBindingDescriptionCount = 1, input.pVertexBindingDescriptions = &binding;
    input.vertexAttributeDescriptionCount = k.transformed ? 9 : 8;
    input.pVertexAttributeDescriptions = k.transformed ? models : attributes;
    auto assembly = made<VkPipelineInputAssemblyStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    auto viewport = made<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    viewport.viewportCount = 1, viewport.scissorCount = 1;
    auto raster = made<VkPipelineRasterizationStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    raster.depthClampEnable = depthClamp, raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE, raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, raster.lineWidth = 1;
    auto multisample = made<VkPipelineMultisampleStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    auto depth = made<VkPipelineDepthStencilStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
    depth.depthTestEnable = k.depthTest, depth.depthWriteEnable = k.depthWrite;
    depth.depthCompareOp = compare(k.depthCompare);
    depth.stencilTestEnable = k.stencilTest;
    depth.front = {stencilOperation(k.stencilFail), stencilOperation(k.stencilPass),
                   stencilOperation(k.stencilDepthFail), compare(k.stencilCompare), 0xff, 0xff, 0};
    depth.back = depth.front;
    VkPipelineColorBlendAttachmentState attachment{};
    GPU::Pipeline b = GPU::blendFor(k);  //(none where no color is written)
    attachment.blendEnable = b.blend;
    attachment.srcColorBlendFactor = factor(b.sourceFactor), attachment.dstColorBlendFactor = factor(
      b.destinationFactor);
    static constexpr VkBlendOp operations[5] = {VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT,
      VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_MIN, VK_BLEND_OP_MAX};
    attachment.colorBlendOp = operations[k.operation < 5 ? k.operation : 0];
    attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE, attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    attachment.alphaBlendOp = VK_BLEND_OP_ADD;
    attachment.colorWriteMask = k.colorMask & 15;
    auto blend = made<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    blend.logicOpEnable = k.logicOp, blend.logicOp = VkLogicOp(k.logicOperation & 15);
    //(shader blending's draws read the pixels the ones before wrote, in order, where the GPU can be asked to: every
    //pipeline of the subpass asks, so that the writes of draws that don't read are in that order too)
    if(key.readsPass && orderedPass) {
      blend.flags = VK_PIPELINE_COLOR_BLEND_STATE_CREATE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_BIT_EXT;
    }
    blend.attachmentCount = 1, blend.pAttachments = &attachment;
    VkDynamicState dynamics[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
      VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE,
      VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    auto dynamic = made<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dynamic.dynamicStateCount = std::size(dynamics), dynamic.pDynamicStates = dynamics;
    auto info = made<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    info.stageCount = 2, info.pStages = stages;
    info.pVertexInputState = &input, info.pInputAssemblyState = &assembly, info.pViewportState = &viewport;
    info.pRasterizationState = &raster, info.pMultisampleState = &multisample, info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend, info.pDynamicState = &dynamic;
    info.layout = pipelineLayout, info.renderPass = passFor(key.readsPass, false, false);
    VkPipeline pipeline = VK_NULL_HANDLE;
    {
      std::lock_guard lock{pipelineCreateMutex_};
      auto start = std::chrono::steady_clock::now();
      if(vk.vkCreateGraphicsPipelines(device, pipelineCache, 1, &info, nullptr, &pipeline) != VK_SUCCESS) {
        pipeline = VK_NULL_HANDLE;
      }
      auto madeNanos = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - start).count();
      pipelineMaking += madeNanos;
      pipelines++;
      slowOp("pipeline", (s64)(madeNanos / 1000));
    }
    std::lock_guard lock{pipelineMutex_};
    pipelineCache_[key] = pipeline;
    if(depths) {
      depthBuilds[k] = (stages[1].module == fragmentDepthModule ||
                        stages[1].module == fragmentNoReadsDepthModule) | (above ? 2 : 0);
    }
    pipelineQueued_.erase(key);  //(out of hand now that it's the cache's)
    return pipeline;
  }

  auto depthBuild(const GPU::Pipeline& k) -> u32 override {
    if(!k.depths() || !pipelineFor(k, k.reads != 0)) return 0;
    std::lock_guard lock{pipelineMutex_};
    auto found = depthBuilds.find(k);
    return found != depthBuilds.end() ? found->second : 0;
  }

  //copy.frag's pipeline for a MODE: the colors written as they are (0), the depth through gl_FragDepth (1), or the
  //stencil's bit the write mask has (2: replaced with the reference, 255, where the pixel's stencil has it). The
  //viewport is the rectangle copied into; nothing else is tested or blended. (move.frag's likewise, its MODE 0 the
  //colors, 1 the stencil's bit: writes 0 or 2, in its layout, and its DEPTH module's the depth: writes 1; and either's
  //EXPORT module's MODE 0, the colors and the stencil the shader gives, replaced under the write mask: writes 3.
  //copy.frag's ALPHA module's adds its alpha alone to the target's times the blend constant's alpha, where the stencil
  //under the compare mask is the reference, both dynamic: writes 4.)
  auto makeCopyPipeline(u32 mode, VkShaderModule fragment = VK_NULL_HANDLE, VkPipelineLayout layout = VK_NULL_HANDLE,
                        u32 writes = ~0u, VkRenderPass renderPass = VK_NULL_HANDLE, bool colorAttachment = true)
    -> VkPipeline {
    if(!fragment) fragment = copyFragmentModule, layout = copyLayout, writes = mode;
    VkSpecializationMapEntry entry{0, 0, 4};
    VkSpecializationInfo specialization{1, &entry, 4, &mode};
    VkPipelineShaderStageCreateInfo stages[2] = {
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT,
       copyVertexModule, "main", nullptr},
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
       fragment, "main", &specialization}};
    auto input = made<VkPipelineVertexInputStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    auto assembly = made<VkPipelineInputAssemblyStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    auto viewport = made<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    viewport.viewportCount = 1, viewport.scissorCount = 1;
    auto raster = made<VkPipelineRasterizationStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    raster.polygonMode = VK_POLYGON_MODE_FILL, raster.cullMode = VK_CULL_MODE_NONE, raster.lineWidth = 1;
    auto multisample = made<VkPipelineMultisampleStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    auto depth = made<VkPipelineDepthStencilStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
    depth.depthTestEnable = writes == 1, depth.depthWriteEnable = writes == 1;
    depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    depth.stencilTestEnable = writes >= 2;
    depth.front = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 0xff, 0xff,
                   0xff};
    if(writes == 4) {
      depth.front = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_EQUAL, 0, 0, 0};
    }
    depth.back = depth.front;
    VkPipelineColorBlendAttachmentState attachment{};
    attachment.colorWriteMask = writes == 0 || writes == 3 ? 15 : writes == 4 ? VK_COLOR_COMPONENT_A_BIT : 0;
    if(writes == 4) {
      attachment.blendEnable = VK_TRUE;
      attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE, attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
      attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_CONSTANT_ALPHA;
    }
    auto blend = made<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    blend.attachmentCount = colorAttachment ? 1 : 0, blend.pAttachments = colorAttachment ? &attachment : nullptr;
    VkDynamicState dynamics[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
      VK_DYNAMIC_STATE_STENCIL_WRITE_MASK};
    VkDynamicState alphas[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
      VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    auto dynamic = made<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dynamic.dynamicStateCount = writes == 4 ? std::size(alphas) : std::size(dynamics);
    dynamic.pDynamicStates = writes == 4 ? alphas : dynamics;
    auto info = made<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    info.stageCount = 2, info.pStages = stages;
    info.pVertexInputState = &input, info.pInputAssemblyState = &assembly, info.pViewportState = &viewport;
    info.pRasterizationState = &raster, info.pMultisampleState = &multisample, info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend, info.pDynamicState = &dynamic;
    info.layout = layout, info.renderPass = renderPass ? renderPass : passFor(false, false, false);
    VkPipeline pipeline = VK_NULL_HANDLE;
    if(vk.vkCreateGraphicsPipelines(device, pipelineCache, 1, &info, nullptr, &pipeline) != VK_SUCCESS) {
      return VK_NULL_HANDLE;
    }
    return pipeline;
  }

  //copy.frag's push constants, and move.frag's (address, low and high its DEPTH build's); reciprocal and rowMagic
  //are the shaders' exact integer divisors: 16 bits' reciprocal for the scale's coordinates (under 65536), and a
  //row's 32-bit magic (the high 32 bits of offset times it, corrected once if the reciprocal rounded over)
  static auto reciprocal16(u32 divisor) -> u32 { return (65536u + divisor - 1u) / divisor; }
  static auto magic32(u32 divisor) -> u32 {
    return divisor <= 1 ? 0xffffffffu : (0xffffffffu / divisor) + 1u;
  }
  struct CopyPush { s32 origin[2]; u32 scale, bit, reciprocal; };
  struct MovePush {
    s32 origin[2]; u32 scale, bit, formats; s32 delta; u32 rowBytes, sourceRowBytes; s32 box[4];
    u32 reciprocal, rowMagic, address, low, high;
  };

  //move.frag's layout and pipelines, for moves (Backend::moves): false where the driver won't take them, and a
  //target's pixels go to another through memory, a finish between.
  auto makeMoves() -> bool {
    VkDescriptorSetLayoutBinding bindings[2] = {
      {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
      {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    auto layoutInfo = made<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    layoutInfo.bindingCount = 2, layoutInfo.pBindings = bindings;
    if(vk.vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &moveSetLayout) != VK_SUCCESS) {
      return moveSetLayout = VK_NULL_HANDLE, false;
    }
    VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(MovePush)};
    auto info = made<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    info.setLayoutCount = 1, info.pSetLayouts = &moveSetLayout;
    info.pushConstantRangeCount = 1, info.pPushConstantRanges = &range;
    if(vk.vkCreatePipelineLayout(device, &info, nullptr, &moveLayout) != VK_SUCCESS) {
      return moveLayout = VK_NULL_HANDLE, false;
    }
    auto moduleInfo = made<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    moduleInfo.codeSize = sizeof(GPUShaders::moveSPIRV), moduleInfo.pCode = GPUShaders::moveSPIRV;
    if(vk.vkCreateShaderModule(device, &moduleInfo, nullptr, &moveModule) != VK_SUCCESS) {
      return moveModule = VK_NULL_HANDLE, false;
    }
    movePipelines[0] = makeCopyPipeline(0, moveModule, moveLayout, 0);
    movePipelines[1] = makeCopyPipeline(1, moveModule, moveLayout, 2);
    moveExportPipeline = exportPipeline(GPUShaders::moveExportSPIRV, sizeof(GPUShaders::moveExportSPIRV),
                                        moveExportModule, moveLayout);
    moduleInfo.codeSize = sizeof(GPUShaders::moveDepthSPIRV), moduleInfo.pCode = GPUShaders::moveDepthSPIRV;
    if(vk.vkCreateShaderModule(device, &moduleInfo, nullptr, &moveDepthModule) != VK_SUCCESS) {
      moveDepthModule = VK_NULL_HANDLE;
    } else {
      //(the depth-only pass: move.frag's DEPTH build writes gl_FragDepth alone)
      moveDepthPipeline = makeCopyPipeline(0, moveDepthModule, moveLayout, 1, depthPassFor(true), false);
    }
    return movePipelines[0] && movePipelines[1];
  }

  //An EXPORT module's pipeline (stencilExport's): none where there's no such extension or the driver won't take it,
  //and the stencil's bits are drawn one at a time
  auto exportPipeline(const u32* code, size_t size, VkShaderModule& module, VkPipelineLayout layout) -> VkPipeline {
    if(!stencilExport) return VK_NULL_HANDLE;
    auto moduleInfo = made<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    moduleInfo.codeSize = size, moduleInfo.pCode = code;
    if(vk.vkCreateShaderModule(device, &moduleInfo, nullptr, &module) != VK_SUCCESS) {
      return module = VK_NULL_HANDLE, VK_NULL_HANDLE;
    }
    return makeCopyPipeline(0, module, layout, 3);
  }

  //The pictures a move takes the source's pixels into (width x height of its colors, stencilWidth x height of its
  //stencils, in the GPU's pixels: the source's scale x scale above 1x), and the set that samples them: made afresh
  //where they're smaller, the old ones destroyed once the runs that use them are done
  auto moveStage(u32 width, u32 height, u32 stencilWidth) -> bool {
    if(width <= moveWidth && height <= moveHeight && stencilWidth <= moveStencilWidth && moveSet) return true;
    if(moveSet || moveColors.image || moveStencils.image) {
      retired.push_back({submitted + 1, moveColors, moveStencils, VK_NULL_HANDLE, moveSet});
    }
    moveColors = {}, moveStencils = {}, moveSet = VK_NULL_HANDLE;
    moveWidth = std::max({width, moveWidth, 256u}), moveHeight = std::max({height, moveHeight, 256u});
    moveStencilWidth = std::max({stencilWidth, moveStencilWidth, 256u});
    constexpr auto Usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if(!make(moveColors, moveWidth, moveHeight, VK_FORMAT_R8G8B8A8_UNORM, Usage, VK_IMAGE_ASPECT_COLOR_BIT) ||
       !make(moveStencils, moveStencilWidth, moveHeight, VK_FORMAT_R8_UINT, Usage, VK_IMAGE_ASPECT_COLOR_BIT)) {
      destroy(moveColors), destroy(moveStencils), moveWidth = moveHeight = moveStencilWidth = 0;
      return false;
    }
    auto setInfo = made<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
    setInfo.descriptorPool = descriptorPool, setInfo.descriptorSetCount = 1, setInfo.pSetLayouts = &moveSetLayout;
    if(vk.vkAllocateDescriptorSets(device, &setInfo, &moveSet) != VK_SUCCESS) {
      moveSet = VK_NULL_HANDLE, destroy(moveColors), destroy(moveStencils);
      moveWidth = moveHeight = moveStencilWidth = 0;
      return false;
    }
    VkDescriptorImageInfo images[2] = {{sampler, moveColors.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {stencilSampler, moveStencils.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet writes[2];
    for(u32 n = 0; n < 2; n++) {
      writes[n] = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
      writes[n].dstSet = moveSet, writes[n].dstBinding = n, writes[n].descriptorCount = 1;
      writes[n].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, writes[n].pImageInfo = &images[n];
    }
    vk.vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
    return true;
  }

  //(a Move's source's stencils' rows in the staging buffer: bytes of each, whole words; and of them all, each pixel's
  //scale rows)
  auto movedPitch(const GPU::Command& c) const -> u32 { return (c.sourceWidth * scale + 3) & ~3u; }
  auto movedBytes(const GPU::Command& c) const -> u64 { return u64(movedPitch(c)) * c.sourceHeight * scale; }
  //(a Move whose color and stencil can be copied image to image: same format and row width, same rectangle, and a
  // stencil aspect copy that leaves the depth alone where it needs one)
  auto directMovePossible(const GPU::Command& c) const -> bool {
    return c.parts != 2 && c.sourceFormat == c.format && c.rowBytes == c.sourceRowBytes &&
           c.width == c.sourceWidth && c.height == c.sourceHeight && (c.format == 0 || stencilAlone);
  }
  //(whether a Move's direct image copy can actually run for its targets: the same check sizes the staging buffer and
  //decides execution, so a move that can't copy directly reserves its stencil staging bytes)
  auto directMoveFits(const GPU::Command& c) -> bool {
    if(!directMovePossible(c) || c.x < 0 || c.y < 0) return false;
    Target* to = targetAt(c.target);
    Target* from = targetAt(c.source);
    if(!to || !from || to == from) return false;
    const Target& t = *to;
    const Target& src = *from;
    return u32(c.sourceX) + c.sourceWidth <= src.width &&
           u32(c.sourceY) + c.sourceHeight <= src.height &&
           u32(c.x) + c.width <= t.width && u32(c.y) + c.height <= t.height;
  }
  auto needStencil(const GPU::Command& c) -> bool {
    return c.sourceFormat != 0 && !directMoveFits(c);
  }

  //The target's stencil over area set from its pixels' alphas, after their colors are drawn, where no shader gives
  //it with them (stencilExport): cleared, then draw(bit, mask) for each bit its GE format keeps apart, a draw that
  //sets the stencil's bits in mask where the pixel's alpha has bit: a 5551 target's stencil is 0 or 255 (one draw), a
  //4444 one's its four bits twice over (four), an 8888 one's eight. A 5650 target's is left as it is: it has none,
  //which no draw tests (GPU::settings()), and which a read back for memory (narrowTarget()) and a move from it
  //(move.frag) leave out.
  template<typename Draw> auto stencilBits(VkCommandBuffer commands, u32 format, VkRect2D area, const Draw& draw)
    -> void {
    if(format == 0) return;
    VkClearAttachment clear{VK_IMAGE_ASPECT_STENCIL_BIT, 0, {}};
    VkClearRect rect{area, 0, 1};
    vk.vkCmdClearAttachments(commands, 1, &clear, 1, &rect);
    if(format == 1) return draw(0x80, 0xff);
    for(u32 bit = 0; bit < (format == 2 ? 4u : 8u); bit++) draw(1 << bit, (format == 2 ? 0x11 : 1) << bit);
  }

  //A Move (move.frag): the source's rectangle, all its colors and stencils at the GPU's resolution (scale x scale
  //texels a PSP pixel), taken into pictures of that size, through the slot's staging buffer at stencils for the
  //stencils (all their rows in one copy, which a driver may record as one blit each; none for a 5650 source, whose
  //colors are all it takes), then drawn
  //into the target's rectangle, each pixel the source's at its bytes (where they're the rectangle's): the colors
  //and the stencil at once (stencilExport), or the colors and then the stencil's bits (stencilBits()); or (parts 2)
  //into its depth, by the DEPTH module's pipeline, the depth alone written.
  auto move(VkCommandBuffer commands, Slot& slot, Target& t, Target& from, const GPU::Command& c, u64 stencils,
            bool stenciled) -> void {
    if(c.parts == 2 && !moveDepthPipeline) return;
    u32 width = c.sourceWidth, height = c.sourceHeight, pitch = movedPitch(c);
    if(!moveStage(width * scale, height * scale, pitch)) return void(lost = true);
    constexpr auto DepthStencil = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    constexpr auto Source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, Destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    constexpr auto Read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr auto Color = VK_IMAGE_ASPECT_COLOR_BIT;
    VkOffset3D offset{c.sourceX * s32(scale), c.sourceY * s32(scale), 0};
    if(stenciled) {
      transitions(commands, {{from.color.image, Color, ColorLayout, Source},
                             {moveColors.image, Color, VK_IMAGE_LAYOUT_UNDEFINED, Destination},
                             {from.depth.image, DepthStencil, DepthLayout, Source}});
    } else {
      transitions(commands, {{from.color.image, Color, ColorLayout, Source},
                             {moveColors.image, Color, VK_IMAGE_LAYOUT_UNDEFINED, Destination}});
    }
    VkImageCopy region{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, offset, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {},
                       {width * scale, height * scale, 1}};
    vk.vkCmdCopyImage(commands, from.color.image, Source, moveColors.image, Destination, 1, &region);
    if(!stenciled) {
      transitions(commands, {{from.color.image, Color, Source, ColorLayout},
                             {moveColors.image, Color, Destination, Read},
                             {moveStencils.image, Color, VK_IMAGE_LAYOUT_UNDEFINED, Read}});
    } else {
      VkBufferImageCopy all{stencils, pitch, 0, {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1}, offset,
                            {width * scale, height * scale, 1}};
      vk.vkCmdCopyImageToBuffer(commands, from.depth.image, Source, slot.staging.buffer, 1, &all);
      auto copied = made<VkBufferMemoryBarrier>(VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER);
      copied.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, copied.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      copied.srcQueueFamilyIndex = copied.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      copied.buffer = slot.staging.buffer, copied.offset = stencils, copied.size = movedBytes(c);
      transitions(commands, {{from.color.image, Color, Source, ColorLayout},
                             {moveColors.image, Color, Destination, Read},
                             {from.depth.image, DepthStencil, Source, DepthLayout},
                             {moveStencils.image, Color, VK_IMAGE_LAYOUT_UNDEFINED, Destination}}, &copied);
      //(all its rows, as they came from the source: one copy)
      VkBufferImageCopy stencilCopy{stencils, pitch, 0, {Color, 0, 0, 1}, {}, {width * scale, height * scale, 1}};
      vk.vkCmdCopyBufferToImage(commands, slot.staging.buffer, moveStencils.image, Destination, 1, &stencilCopy);
      transition(commands, moveStencils.image, Color, Destination, Read);
    }
    VkRect2D area = scaled(t, c.x, c.y, c.width, c.height);
    if(!area.extent.width || !area.extent.height) return;
    if(c.parts == 2) {
      //(depth alone: the depth-only pass loads and stores the target's depth, never touching its colors)
      if(!makeDepthFramebuffer(t)) return void(lost = true);
      beginPassDepth(commands, t, &area, t.format != 0);
    } else {
      beginPass(commands, t, false, false, false, &area, t.format != 0);
    }
    VkViewport viewport{f32(c.x * scale), f32(c.y * scale), f32(c.width * scale), f32(c.height * scale), 0, 1};
    vk.vkCmdSetViewport(commands, 0, 1, &viewport);
    vk.vkCmdSetScissor(commands, 0, 1, &area);
    MovePush push{{c.x * s32(scale), c.y * s32(scale)}, scale, 0, u32(c.sourceFormat) | u32(c.format) << 8, c.delta,
                  c.rowBytes, c.sourceRowBytes,
                  {c.sourceX, c.sourceY, c.sourceX + c.sourceWidth - 1, c.sourceY + c.sourceHeight - 1},
                  reciprocal16(scale), magic32(c.sourceRowBytes), c.address, c.low, c.high};
    //(everything bound again for each draw, as upload()'s are: the stencil's clearing may be a draw of the driver's
    //own, which MoltenVK leaves the set unbound after)
    auto draw = [&](VkPipeline pipeline) {
      vk.vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
      vk.vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, moveLayout, 0, 1, &moveSet, 0, nullptr);
      vk.vkCmdPushConstants(commands, moveLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
      vk.vkCmdDraw(commands, 3, 1, 0, 0);
    };
    if(c.parts == 2) {
      vk.vkCmdSetStencilWriteMask(commands, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
      draw(moveDepthPipeline);
    } else if(c.format && stencilExport && moveExportPipeline) {
      vk.vkCmdSetStencilWriteMask(commands, VK_STENCIL_FACE_FRONT_AND_BACK, 0xff);
      draw(moveExportPipeline);
    } else {
      draw(movePipelines[0]);
      stencilBits(commands, c.format, area, [&](u32 bit, u32 mask) {
        push.bit = bit;
        vk.vkCmdSetStencilWriteMask(commands, VK_STENCIL_FACE_FRONT_AND_BACK, mask);
        draw(movePipelines[1]);
      });
    }
    vk.vkCmdEndRenderPass(commands);
  }

  //A barrier for one image: what came before in from (any stage), done before what follows in to.
  auto transition(VkCommandBuffer commands, VkImage image, VkImageAspectFlags aspect, VkImageLayout from,
                  VkImageLayout to) -> void {
    auto barrier = made<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.oldLayout = from, barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image, barrier.subresourceRange = {aspect, 0, 1, 0, 1};
    vk.vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                            nullptr, 0, nullptr, 1, &barrier);
  }

  //Barriers for up to four images (and a buffer) at once, as transition()'s in one: a driver may wait for the GPU
  //to go idle at each.
  struct Layout { VkImage image; VkImageAspectFlags aspect; VkImageLayout from, to; };
  auto transitions(VkCommandBuffer commands, std::initializer_list<Layout> images,
                   const VkBufferMemoryBarrier* buffer = nullptr) -> void {
    VkImageMemoryBarrier barriers[4];
    u32 count = 0;
    for(auto& i : images) {
      if(count == 4) break;
      auto& barrier = barriers[count++];
      barrier = made<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
      barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
      barrier.oldLayout = i.from, barrier.newLayout = i.to;
      barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      barrier.image = i.image, barrier.subresourceRange = {i.aspect, 0, 1, 0, 1};
    }
    vk.vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                            nullptr, buffer ? 1 : 0, buffer, count, barriers);
  }

  static auto aligned(u64 offset) -> u64 { return (offset + 15) & ~u64(15); }

  //(opt-in Vulkan timing report: once a second while PHOBOS_PSP_VK_STATS or PHOBOS_GPU_STATS is set)
  auto reportVkStats() -> void {
    if(!vkStats) return;
    auto now = std::chrono::steady_clock::now();
    if(now - vkStatsWindowStart < std::chrono::seconds(1)) return;
    vkStatsWindowStart = now;
    const u64 recUs = (recording >= vkPrevRecording ? recording - vkPrevRecording : recording) / 1000;
    const u64 subUs = (submitting >= vkPrevSubmitting ? submitting - vkPrevSubmitting : submitting) / 1000;
    const u64 waitUs = (waiting >= vkPrevWaiting ? waiting - vkPrevWaiting : waiting) / 1000;
    vkPrevRecording = recording, vkPrevSubmitting = submitting, vkPrevWaiting = waiting;
    #if defined(__ANDROID__)
    __android_log_print(ANDROID_LOG_INFO, "PhobosCore",
      "PSP VK stats: submits=%llu presents=%llu queueSubmitUs=%llu queuePresentUs=%llu maxQueueSubmitUs=%llu "
      "maxQueuePresentUs=%llu recordingUs=%llu submittingUs=%llu waitingUs=%llu",
      (unsigned long long)vkSubmitCount, (unsigned long long)vkPresentCount,
      (unsigned long long)(vkQueueSubmitNs / 1000), (unsigned long long)(vkQueuePresentNs / 1000),
      (unsigned long long)(vkMaxQueueSubmitNs / 1000), (unsigned long long)(vkMaxQueuePresentNs / 1000),
      (unsigned long long)recUs, (unsigned long long)subUs, (unsigned long long)waitUs);
    #else
    std::fprintf(stderr,
      "PSP VK stats: submits=%llu presents=%llu queueSubmitUs=%llu queuePresentUs=%llu maxQueueSubmitUs=%llu "
      "maxQueuePresentUs=%llu recordingUs=%llu submittingUs=%llu waitingUs=%llu\n",
      (unsigned long long)vkSubmitCount, (unsigned long long)vkPresentCount,
      (unsigned long long)(vkQueueSubmitNs / 1000), (unsigned long long)(vkQueuePresentNs / 1000),
      (unsigned long long)(vkMaxQueueSubmitNs / 1000), (unsigned long long)(vkMaxQueuePresentNs / 1000),
      (unsigned long long)recUs, (unsigned long long)subUs, (unsigned long long)waitUs);
    #endif
    vkSubmitCount = vkPresentCount = 0;
    vkQueueSubmitNs = vkQueuePresentNs = 0;
    vkMaxQueueSubmitNs = vkMaxQueuePresentNs = 0;
  }

  //A run: the recorded commands in a slot's command buffer, submitted; with wait, waited for, its read-backs then
  //readable (read()).
  auto run(const GPU::Recorded& r, bool waits) -> bool {
    using Clock = std::chrono::steady_clock;
    auto nanoseconds = [](Clock::time_point from) {
      return u64(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - from).count());
    };
    if(lost) return false;
    auto began = Clock::now();
    Slot& slot = slots[next];
    if(!wait(slot)) return false;
    //(two frames in flight at most: a run that shows one waits first for the run that showed the one before the
    //last, so that where the GPU is the bound (upscaled) the frames shown, and the player's input with them, aren't
    //up to eight runs late)
    for(auto& c : r.commands) {
      if(c.kind != GPU::Command::Kind::Present && c.kind != GPU::Command::Kind::Shot) continue;
      for(auto& other : slots) if(other.busy && other.serial == showedBefore && !wait(other)) return false;
      showedBefore = showedLast, showedLast = submitted + 1;  //(this run's, once submitted; one in no slot is done)
      break;
    }
    bury();
    //what goes in the staging buffer: the vertices, fast mode's models, indices and Transformed blocks, the uploads
    //(their depths as the depth format's 32 bits), the new textures' texels
    u64 modelsAt = aligned(r.vertices.size() * sizeof(GPU::Vertex));
    u64 indicesAt = aligned(modelsAt + r.models.size() * sizeof(GPU::Model));
    u64 transformsAt = (indicesAt + r.indices.size() * 4 + storageAlignment - 1) / storageAlignment * storageAlignment;
    //(a run of meshes binds the blocks' set though its vertices may be only ones on the screen, which read none: one
    //block's room at least, so the set has something to name)
    u64 blocks = r.models.empty() ? 0 : std::max<u64>(r.transforms.size(), 1);
    u64 size = transformsAt + blocks * sizeof(GPU::Transformed);
    for(auto& c : r.commands) {
      if(c.kind == GPU::Command::Kind::Upload) size = aligned(size) + aligned(u64(c.width) * c.height * 4) * 2 +
                                                      aligned(u64(c.width) * c.height);
      if(c.kind == GPU::Command::Kind::Present && !c.target) size = aligned(size) + u64(c.width) * c.height * 4;
      if(c.kind == GPU::Command::Kind::Move && needStencil(c)) size = aligned(size) + movedBytes(c);
      if(c.kind == GPU::Command::Kind::Depth && !depthAlone) {
        size = aligned(size) + u64(c.width) * c.height * scale * scale * 4;
      }
    }
    for(u32 id : uploading) {
      Texture* found = textureAt(id);
      if(found && found->pending) {
        size = aligned(size) + u64(found->partWidth) * found->partHeight * 4;
      }
    }
    size += pendingPalettes.size() * (512 * 4 + 16);
    size = aligned(size) + 16;
    if(slot.staging.size < size) {
      constexpr auto Usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                             VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
      if(!make(slot.staging, std::max<u64>(size, slot.staging.size * 2), Usage, false)) return lost = true, false;
    }
    if(blocks) {  //(the slot's run before is done: its set isn't in use)
      VkDescriptorBufferInfo range{slot.staging.buffer, transformsAt, blocks * sizeof(GPU::Transformed)};
      auto write = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
      write.dstSet = slot.transforms, write.descriptorCount = 1;
      write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, write.pBufferInfo = &range;
      vk.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    }
    u64 readbackSize = 0;  //(the colors at the size asked for; the stencils, at a higher resolution, a row in scale)
    for(auto& c : r.commands) {
      if(c.kind != GPU::Command::Kind::Readback) continue;
      u64 pixels = u64(c.width) * c.height;
      if(c.parts == 2) readbackSize = aligned(readbackSize + pixels * scale * 4);  //(depths: a row of scale x each)
      else readbackSize = aligned(aligned(readbackSize + pixels * c.at * c.at * 4) + (c.at == 1 ? pixels * scale : 0));
    }
    if(readbackSize > readback.size) {
      if(!make(readback, std::max<u64>(readbackSize, readback.size * 2), VK_BUFFER_USAGE_TRANSFER_DST_BIT, true)) {
        return lost = true, false;
      }
    }
    u8* staging = slot.staging.mapped;
    //(a run of only read-backs has no vertices, and an empty list's data() may be null, which memcpy mustn't
    //be given even for no bytes)
    if(!r.vertices.empty()) std::memcpy(staging, r.vertices.data(), r.vertices.size() * sizeof(GPU::Vertex));
    if(!r.models.empty()) std::memcpy(staging + modelsAt, r.models.data(), r.models.size() * sizeof(GPU::Model));
    if(!r.indices.empty()) std::memcpy(staging + indicesAt, r.indices.data(), r.indices.size() * 4);
    if(!r.transforms.empty()) {
      std::memcpy(staging + transformsAt, r.transforms.data(), r.transforms.size() * sizeof(GPU::Transformed));
    }
    u64 at = transformsAt + blocks * sizeof(GPU::Transformed);

    //(a swapchain image for a Present, acquired before anything's recorded: none, nothing's presented)
    constexpr u32 NoImage = ~0u;
    u32 image = NoImage;
    presented = false;
    for(auto& c : r.commands) {
      if(c.kind == GPU::Command::Kind::Present && image == NoImage && !acquire(slot, image)) image = NoImage;
    }
    if(lost) return false;

    VkCommandBuffer commands = slot.commands;
    vk.vkResetCommandBuffer(commands, 0);
    auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk.vkBeginCommandBuffer(commands, &begin);
    if((timing || drawTiming) && slot.queries) vk.vkCmdResetQueryPool(commands, slot.queries, 0, MaxStamps);
    constexpr auto DepthStencil = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    for(auto& [id, t] : targetImages) {
      if(!t.fresh) continue;
      transition(commands, t.color.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, ColorLayout);
      transition(commands, t.depth.image, DepthStencil, VK_IMAGE_LAYOUT_UNDEFINED, DepthLayout);
      t.fresh = false, t.undefined = true;
    }
    for(u32 id : uploading) {
      Texture* found = textureAt(id);
      if(!found || !found->pending) continue;
      Texture& t = *found;
      u64 bytes = u64(t.partWidth) * t.partHeight * 4;
      at = aligned(at);
      std::memcpy(staging + at, t.pending, bytes);
      transition(commands, t.image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      VkBufferImageCopy copy{at, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {s32(t.left), s32(t.top), 0},
                             {t.partWidth, t.partHeight, 1}};
      vk.vkCmdCopyBufferToImage(commands, slot.staging.buffer, t.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                1, &copy);
      transition(commands, t.image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
      at += bytes;
      t.pending = nullptr, t.owner.reset(), t.copied = {};
      t.fresh = false;
    }
    uploading.clear();
    //(the palettes made since, each into its row; the picture into its layout the first time)
    if(paletteFresh || !pendingPalettes.empty()) {
      constexpr auto Read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      constexpr auto Destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      VkImageLayout was = paletteFresh ? VK_IMAGE_LAYOUT_UNDEFINED : Read;
      auto color = VK_IMAGE_ASPECT_COLOR_BIT;
      paletteFresh = false;
      transition(commands, paletteImage.image, color, was, pendingPalettes.empty() ? Read : Destination);
      for(auto& [row, entries] : pendingPalettes) {
        at = aligned(at);
        std::memcpy(staging + at, entries.data(), sizeof(entries));
        VkBufferImageCopy copy{at, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, s32(row), 0}, {512, 1, 1}};
        vk.vkCmdCopyBufferToImage(commands, slot.staging.buffer, paletteImage.image, Destination, 1, &copy);
        at += sizeof(entries);
      }
      if(!pendingPalettes.empty()) transition(commands, paletteImage.image, color, Destination, Read);
      pendingPalettes.clear();
    }
    VkDeviceSize zero = 0;
    vk.vkCmdBindVertexBuffers(commands, 0, 1, &slot.staging.buffer, &zero);
    if(!r.indices.empty()) vk.vkCmdBindIndexBuffer(commands, slot.staging.buffer, indicesAt, VK_INDEX_TYPE_UINT32);
    bool modelsBound = false;      //(the vertex buffer: fast mode's models, or the vertices)
    bool transformsBound = false;  //(set 2)

    Target* pass = nullptr;  //the target whose render pass is open
    bool passReads = false;  //(whether the open pass is the reads family's)
    u32 lastState = ~0u;
    bool owed = false;  //(a barrier a draw left out had, for the next that reads)
    VkPipeline boundPipeline = VK_NULL_HANDLE;
    VkDescriptorSet boundSet = VK_NULL_HANDLE;
    //(the dynamic state and push constants set in the open pass, which a draw with the same doesn't set again: every
    //draw pipeline has them dynamic, in one layout; forgotten as a pass begins, so nothing another layout's pipelines
    //bound in between, or a driver, may have left counts. God of War draws 2,200 times a frame in 140 passes.)
    struct Set { bool known = false; VkRect2D scissor; u32 reference, compareMask, writeMask, blend; GPU::Push push; };
    Set set;
    GPU::Pipeline lastKey{};  //(and the last state's pipeline, not looked up again for the next with the same)
    VkPipeline lastPipeline = VK_NULL_HANDLE;
    auto endPass = [&] {
      if(pass) vk.vkCmdEndRenderPass(commands), pass = nullptr;
    };
    readbacks.clear(), readbackSizes.clear(), squeezes.clear(), depthReads.clear();
    u64 readAt = 0;
    bool presenting = false;
    slot.stamps = 0, slot.drawRecordOpen = ~0u, slot.drawOpen = ~0u;
    i32 lastKind = -1;
    for(size_t ci = 0; ci < r.commands.size(); ci++) {
      auto& c = r.commands[ci];
      if(drawTiming && slot.queries) {  //(one timestamp a draw, to the next stamp; no pool, no records)
        if(slot.drawRecordOpen != ~0u && slot.drawRecordOpen < drawRecords.size()) {
          auto& previous = drawRecords[slot.drawRecordOpen];
          if(!previous.pass) previous.pass = passSerial;  //(only ever unset until now)
        }
        if(c.kind == GPU::Command::Kind::Draw || c.kind == GPU::Command::Kind::Mesh) {
          if(slot.stamps + 1 < MaxStamps && drawRecords.size() < 400000) {
            auto& key = r.states[c.state].pipeline;
            PlayStationPortable::GPU::Backend::DrawRecord record;
            record.prims = c.count / 3, record.target = c.target, record.scale = scale;
            Target* openFound = targetAt(c.target);
            bool beginsPass = !pass || !openFound || openFound != pass;
            record.pass = passSerial + (beginsPass ? 1 : 0);  //(a target change begins a pass, later in this iteration)
            record.pipeline = u64(key.depthTest) | u64(key.depthWrite) << 8 | u64(key.depthRange) << 16 |
                              u64(key.depthCompare) << 24 | u64(key.reads) << 32 | u64(key.blending) << 40 |
                              u64(key.textured) << 48 | u64(key.alphaTest) << 56 | u64(key.stencilTest) << 57 |
                              u64(key.blend) << 58;
            //(the DEPTHS shader's: fast mode's depth is the rasterizer's, its shader writing none, part 124)
            record.writesDepth = !fast && key.depths();
            Target* foundTarget = targetAt(c.target);
            if(foundTarget) {
              record.shown = foundTarget->shown, record.copied = foundTarget->copied;
            }
            drawRecords.push_back(record);
            slot.drawRecordOpen = u32(drawRecords.size() - 1), slot.drawOpen = slot.stamps;
            slot.drawIndex[slot.stamps] = slot.drawRecordOpen;
            vk.vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot.queries, slot.stamps);
            slot.stamps++;
          } else {
            slot.drawRecordOpen = ~0u;
          }
        } else if(slot.drawOpen != ~0u && slot.drawRecordOpen != ~0u && slot.stamps + 1 < MaxStamps) {
          //(the next command is not a draw: its span ends here, and the next draw opens its own)
          vk.vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot.queries, slot.stamps);
          slot.drawIndex[slot.stamps] = ~0u;
          slot.stamps++, slot.drawOpen = ~0u;
        }
      }
      if(stamping) {  //(PHOBOS_GPU_STATS, a benchmark's: each kind's pixels counted, and with "time" its stretch timed)
        if(timing && !drawTiming && slot.queries && int(c.kind) != lastKind && slot.stamps + 1 < MaxStamps) {
          lastKind = int(c.kind);
          slot.stampKinds[slot.stamps] = c.kind;
          vk.vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot.queries, slot.stamps);
          slot.stamps++;
        }
        auto kind = int(c.kind);
        kindCommands[kind]++;
        switch(c.kind) {
        case GPU::Command::Kind::Upload: case GPU::Command::Kind::Copy: case GPU::Command::Kind::Move:
        case GPU::Command::Kind::Depth: case GPU::Command::Kind::Alpha:
          kindPixels[kind] += u64(c.width) * c.height * scale * scale; break;
        case GPU::Command::Kind::Readback:  //(blitted at `at` times, not the scale)
          kindPixels[kind] += u64(c.width) * c.height * c.at * c.at; break;
        case GPU::Command::Kind::Present: case GPU::Command::Kind::Shot:
          kindPixels[kind] += u64(c.width) * c.height; break;
        default: break;  //(Draw and Mesh: what their triangles cover isn't known here)
        }
        //(a target's room at the scale: what filling it whole would cost, whether or not it has grown to it yet)
        auto area = [&](const Target& t) { return u64(t.width) * t.height * scale * scale; };
        //(a target's pixels shown: on a window (Present), or as the host's picture read back (Readback))
        if(c.kind == GPU::Command::Kind::Present || c.kind == GPU::Command::Kind::Shot ||
           c.kind == GPU::Command::Kind::Readback) {
          Target* found = targetAt(c.target);
          if(found && !found->shown) {
            found->shown = true, targetsShown++;
            for(u32 n = 0; n < targetStatsCount; n++) if(targetStats[n].id == c.target) targetStats[n].shown = true;
            shownArea += area(*found);
            if(!found->copied) shownOnlyArea += area(*found);
          }
        }
        if(c.kind == GPU::Command::Kind::Copy) {  //(the target copied for draws to sample)
          Target* found = targetAt(c.target);
          if(found && !found->copied) {
            found->copied = true, targetsCopied++;
            for(u32 n = 0; n < targetStatsCount; n++) if(targetStats[n].id == c.target) targetStats[n].copied = true;
            copiedArea += area(*found);
            if(found->shown) shownOnlyArea -= area(*found);
          }
        }
      }
      if(c.kind == GPU::Command::Kind::Present) {  //(the first alone, where an image was acquired)
        u64 from = 0;
        if(!c.target) {
          at = aligned(at), from = at;
          std::memcpy(staging + at, r.uploads.data() + c.colors, u64(c.width) * c.height * 4);
          at += u64(c.width) * c.height * 4;
        }
        if(image == NoImage || presenting) continue;
        endPass();
        Target* shown = targetAt(c.target);
        present(commands, slot, c, c.target ? shown : nullptr, from, image);
        presenting = true;
        continue;
      }
      Target* found = targetAt(c.target);
      if(!found) continue;
      Target& t = *found;
      if(c.kind == GPU::Command::Kind::Draw || c.kind == GPU::Command::Kind::Mesh) {
        const GPU::State& s = r.states[c.state];
        if(s.sampledTarget) {
          Target* sampled = targetAt(s.sampledTarget);
          if(sampled && s.sampledRows > sampled->rows) {
            endPass();
            if(!fit(commands, *sampled, s.sampledRows)) return lost = true, false;
          }
        }
        if(u32(s.scissor[1] + s.scissor[3]) > t.rows) {  //(past its pictures' rows, at a higher resolution)
          endPass();
          if(!fit(commands, t, s.scissor[1] + s.scissor[3])) return lost = true, false;
        }
        if(pass != &t) {
          //(the pass's family: any draw in it that reads the frame buffer needs the reads pass; a pass without one
          //has no input attachment, no rasterization order and no self-dependency. A target just transitioned from
          //UNDEFINED with nothing written yet can discard both attachments; else a full-target ClearMode sprite
          //first, whose actual two triangles cover the whole target, with all its channels written, can. Checking
          //the vertices too matters: a game may leave a full scissor around a smaller clear sprite.)
          bool fresh = t.undefined;
          t.undefined = false;
          bool reads = false;
          for(size_t j = ci; j < r.commands.size(); j++) {
            auto& q = r.commands[j];
            if((q.kind != GPU::Command::Kind::Draw && q.kind != GPU::Command::Kind::Mesh) || q.target != c.target) {
              break;
            }
            const auto& qs = r.states[q.state];
            if(u32(qs.scissor[1] + qs.scissor[3]) > t.rows) break;
            if(qs.pipeline.reads) reads = true;
          }
          const auto& ps = s.pipeline;
          bool full = s.scissor[0] == 0 && s.scissor[1] == 0 &&
                      s.scissor[2] >= s32(t.width) && s.scissor[3] >= s32(t.rows);
          bool clearRect = false;
          if(c.kind == GPU::Command::Kind::Draw && ps.clear && !ps.reads && full &&
             ps.alphaTest == 8 && ps.colorTest == 4 && !ps.depthRange && c.count == 6 &&
             size_t(c.first) + 6 <= r.vertices.size()) {
            const GPU::Vertex* v = r.vertices.data() + c.first;
            float minX = v[0].x, maxX = v[0].x, minY = v[0].y, maxY = v[0].y;
            bool clipOk = true;
            for(u32 n = 0; n < 6; n++) {
              minX = std::min(minX, v[n].x), maxX = std::max(maxX, v[n].x);
              minY = std::min(minY, v[n].y), maxY = std::max(maxY, v[n].y);
              clipOk = clipOk && v[n].w > 0.0f &&
                       (depthClamp || (v[n].z >= 0.0f && v[n].z <= 65535.0f));
            }
            auto corner = [&](const GPU::Vertex& p) -> int {
              if(p.x == minX && p.y == minY) return 0;
              if(p.x == maxX && p.y == minY) return 1;
              if(p.x == minX && p.y == maxY) return 2;
              if(p.x == maxX && p.y == maxY) return 3;
              return -1;
            };
            int id[6];
            bool corners = true;
            for(u32 n = 0; n < 6; n++) corners = corners && (id[n] = corner(v[n])) >= 0;
            if(corners && clipOk && minX <= 0 && minY <= 0 && maxX >= s32(t.width) && maxY >= s32(t.rows) &&
               maxX > minX && maxY > minY) {
              auto mask = [&](u32 at) {
                int a = id[at], b = id[at + 1], c2 = id[at + 2];
                if(a == b || b == c2 || a == c2) return 0u;
                return (1u << a) | (1u << b) | (1u << c2);
              };
              u32 m0 = mask(0), m1 = mask(3);
              clearRect = (m0 == 0x7 && m1 == 0xe) || (m0 == 0xe && m1 == 0x7) ||
                          (m0 == 0xb && m1 == 0xd) || (m0 == 0xd && m1 == 0xb);
            }
          }
          bool colorDontCare = fresh, depthDontCare = fresh;
          if(clearRect) {
            colorDontCare = colorDontCare || (ps.colorMask & 15) == 15;
            depthDontCare = depthDontCare ||
                            (ps.depthWrite && ps.depthCompare == 1 && ps.stencilTest && ps.stencilCompare == 1 &&
                             s.stencilCompareMask == 0xff && s.stencilWriteMask == 0xff);
          }
          endPass();
          if((colorDontCare || depthDontCare) && !pipelineFor(ps, reads, reads && !ps.reads)) {
            colorDontCare = depthDontCare = false;
          }
          if(reads && !t.readsFramebuffer &&
             !makeTargetFramebuffer(t, true, t.width * scale, t.rows * scale)) return lost = true, false;
          beginPass(commands, t, reads, colorDontCare, depthDontCare, nullptr, t.format != 0);
          VkViewport viewport{0, 0, f32(t.width * scale), f32(t.height * scale), 0, 1};
          vk.vkCmdSetViewport(commands, 0, 1, &viewport);
          pass = &t, passReads = reads, lastState = ~0u, set.known = false;
          lastPipeline = VK_NULL_HANDLE, lastKey = {};
          //(the sets bound again from 0 up, as a copy's layout may have been bound, which leaves this layout's sets
          //undefined, and binding a lower set after a higher one through another layout would too: set 0 the blank
          //texture's until a draw's own, set 1 the target's colors for shader blending and the palettes, set 2 at
          //the first mesh)
          Texture* blank = textureAt(0);
          VkDescriptorSet sets[2] = {blank ? blank->set : VK_NULL_HANDLE, t.frame};
          vk.vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 2, sets, 0,
                                     nullptr);
          boundSet = sets[0], transformsBound = false;
        }
        if(c.state != lastState) {
          if(!lastPipeline || !(s.pipeline == lastKey)) {
            lastPipeline = pipelineFor(s.pipeline, passReads, passReads && !s.pipeline.reads);
            lastKey = s.pipeline;
          }
          VkPipeline pipeline = lastPipeline;
          if(!pipeline) { owed |= c.barrier; continue; }
          if(pipeline != boundPipeline) {
            vk.vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline), boundPipeline = pipeline;
          }
          VkDescriptorSet wanted = VK_NULL_HANDLE;
          if(s.sampledTarget) {
            Target* sampled = targetAt(s.sampledTarget);
            if(sampled) wanted = sampled->sampled;
          } else {
            Texture* texture = textureAt(s.texture);
            if(!texture) texture = textureAt(0);
            if(texture) wanted = texture->set;
          }
          if(!wanted) { boundPipeline = VK_NULL_HANDLE; continue; }
          if(wanted != boundSet) {
            boundSet = wanted;
            vk.vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &boundSet,
                                       0, nullptr);
          }
          VkRect2D scissor = scaled(t, s.scissor[0], s.scissor[1], s.scissor[2], s.scissor[3]);
          bool known = set.known;
          if(!known || std::memcmp(&scissor, &set.scissor, sizeof(scissor))) {
            vk.vkCmdSetScissor(commands, 0, 1, &scissor);
          }
          if(!known || s.stencilReference != set.reference) {
            vk.vkCmdSetStencilReference(commands, VK_STENCIL_FACE_FRONT_AND_BACK, s.stencilReference);
          }
          if(!known || s.stencilCompareMask != set.compareMask) {
            vk.vkCmdSetStencilCompareMask(commands, VK_STENCIL_FACE_FRONT_AND_BACK, s.stencilCompareMask);
          }
          if(!known || s.stencilWriteMask != set.writeMask) {
            vk.vkCmdSetStencilWriteMask(commands, VK_STENCIL_FACE_FRONT_AND_BACK, s.stencilWriteMask);
          }
          if(!known || s.blendConstant != set.blend) {
            f32 constant[4];
            for(u32 n = 0; n < 4; n++) constant[n] = (s.blendConstant >> n * 8 & 0xff) / 255.0f;
            vk.vkCmdSetBlendConstants(commands, constant);
          }
          if(!known || !(s.push == set.push)) {
            vk.vkCmdPushConstants(commands, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                  0, sizeof(GPU::Push), &s.push);
          }
          set = {true, scissor, s.stencilReference, s.stencilCompareMask, s.stencilWriteMask, s.blendConstant, s.push};
          lastState = c.state;
        }
        //(what the draws before wrote, made visible to its reading, where the GPU doesn't keep the order and it
        //reads where they drew (GPU::emit()): in rasterization order every pipeline of the subpass asks for it, which
        //orders the draws before too)
        if((c.barrier || owed) && s.pipeline.reads && !(readsInOrder && orderedPass)) {
          owed = false;
          auto barrier = made<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
          barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
          barrier.dstAccessMask = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
          vk.vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1, &barrier, 0,
                                  nullptr, 0, nullptr);
        }
        bool mesh = c.kind == GPU::Command::Kind::Mesh;
        if(mesh != modelsBound) {
          VkDeviceSize offset = mesh ? modelsAt : 0;
          vk.vkCmdBindVertexBuffers(commands, 0, 1, &slot.staging.buffer, &offset);
          modelsBound = mesh;
        }
        if(!mesh) {
          vk.vkCmdDraw(commands, c.count, 1, c.first, 0);
          continue;
        }
        if(!transformsBound) {
          vk.vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 2, 1,
                                     &slot.transforms, 0, nullptr);
          transformsBound = true;
        }
        vk.vkCmdDrawIndexed(commands, c.count, 1, c.first, 0, 0);
        continue;
      }
      endPass();
      t.undefined = false;
      if(c.kind == GPU::Command::Kind::Shot) {  //(the slot's shot, kept once its run is done: shot())
        shoot(commands, slot, t, c);
        continue;
      }
      if(c.kind == GPU::Command::Kind::Alpha) {
        alphaFromStencil(commands, t, c);
        boundPipeline = VK_NULL_HANDLE, boundSet = VK_NULL_HANDLE, lastState = ~0u, transformsBound = false;
        continue;
      }
      if(c.kind == GPU::Command::Kind::Move) {
        Target* from = targetAt(c.source);
        if(!from || from == found) continue;
        if(!fit(commands, t, c.y + c.height) || !fit(commands, *from, c.sourceY + c.sourceHeight)) {
          return lost = true, false;
        }
        Target& src = *from;
        bool direct = directMoveFits(c);
        if(stamping) {
          if(direct) directCopies++;
          else if(c.parts == 2) depthPart2++;
          else if(c.sourceFormat != c.format || c.rowBytes != c.sourceRowBytes || c.width != c.sourceWidth ||
                  c.height != c.sourceHeight) fallbackFormatWidth++;
          else if(c.format != 0 && !stencilAlone) fallbackStencilAlone++;
          else fallbackFits++;
        }
        if(direct) {
          constexpr auto Source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
          constexpr auto Destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
          constexpr auto Color = VK_IMAGE_ASPECT_COLOR_BIT;
          VkOffset3D sourceOffset{c.sourceX * s32(scale), c.sourceY * s32(scale), 0};
          VkOffset3D targetOffset{c.x * s32(scale), c.y * s32(scale), 0};
          VkExtent3D extent{c.width * scale, c.height * scale, 1};
          VkImageCopy colorCopy{{Color, 0, 0, 1}, sourceOffset, {Color, 0, 0, 1}, targetOffset, extent};
          transitions(commands, {{src.color.image, Color, ColorLayout, Source},
                                 {t.color.image, Color, ColorLayout, Destination}});
          vk.vkCmdCopyImage(commands, src.color.image, Source, t.color.image, Destination, 1, &colorCopy);
          if(c.format != 0) {
            VkImageCopy stencilCopy{{VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1}, sourceOffset,
                                    {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1}, targetOffset, extent};
            transitions(commands, {{src.depth.image, DepthStencil, DepthLayout, Source},
                                   {t.depth.image, DepthStencil, DepthLayout, Destination}});
            vk.vkCmdCopyImage(commands, src.depth.image, Source, t.depth.image, Destination, 1, &stencilCopy);
            transitions(commands, {{src.depth.image, DepthStencil, Source, DepthLayout},
                                   {t.depth.image, DepthStencil, Destination, DepthLayout}});
          }
          transitions(commands, {{src.color.image, Color, Source, ColorLayout},
                                 {t.color.image, Color, Destination, ColorLayout}});
          boundPipeline = VK_NULL_HANDLE, boundSet = VK_NULL_HANDLE, lastState = ~0u, transformsBound = false;
          continue;
        }
        bool stenciled = c.sourceFormat != 0;
        u64 stencils = 0;
        if(stenciled) {
          stencils = aligned(at);
          at = stencils + movedBytes(c);
        }
        move(commands, slot, t, src, c, stencils, stenciled);
        if(lost) return false;
        boundPipeline = VK_NULL_HANDLE, boundSet = VK_NULL_HANDLE, lastState = ~0u, transformsBound = false;
        continue;
      }
      //(the depth alone, the stencil being each frame buffer's own: from image to image where such a copy leaves the
      //stencil (depthAlone: depthAloneProbe()), else through the slot's staging buffer)
      if(c.kind == GPU::Command::Kind::Depth) {
        Target* from = targetAt(c.source);
        if(!from || from == found) continue;
        if(!fit(commands, t, c.y + c.height) || !fit(commands, *from, c.y + c.height)) {
          return lost = true, false;
        }
        u64 depths = aligned(at);
        if(!depthAlone) at = depths + u64(c.width) * c.height * scale * scale * 4;
        constexpr auto Source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        constexpr auto Destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        //(the source's rectangle into the buffer and out into the target's; with runs, each of the target's from the
        //source's place, one after another in the buffer)
        std::vector<VkBufferImageCopy> outs, ins;
        u64 end = depths;
        auto place = [&](VkRect2D into, VkRect2D out) {
          u32 across = std::min(into.extent.width, out.extent.width);
          u32 down = std::min(into.extent.height, out.extent.height);
          if(!across || !down) return;
          outs.push_back({end, 0, 0, {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, {out.offset.x, out.offset.y, 0},
                          {across, down, 1}});
          ins.push_back({end, 0, 0, {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, {into.offset.x, into.offset.y, 0},
                         {across, down, 1}});
          end += u64(across) * down * 4;
        };
        if(!c.runs) place(scaled(t, c.x, c.y, c.width, c.height), scaled(*from, c.x, c.y, c.width, c.height));
        for(u32 n = 0; n < c.runs; n++) {
          auto& run = r.runs[c.firstRun + n];
          place(scaled(t, run.x, run.y, run.width, run.height),
                scaled(*from, run.sourceX, run.sourceY, run.width, run.height));
        }
        if(outs.empty()) continue;
        if(depthAlone) {
          std::vector<VkImageCopy> copies;
          for(size_t n = 0; n < outs.size(); n++) {
            copies.push_back({outs[n].imageSubresource, outs[n].imageOffset, ins[n].imageSubresource,
                              ins[n].imageOffset, outs[n].imageExtent});
            depthCopyAspects |= copies[n].srcSubresource.aspectMask | copies[n].dstSubresource.aspectMask;
          }
          depthCopies += copies.size();
          transition(commands, from->depth.image, DepthStencil, DepthLayout, Source);
          transition(commands, t.depth.image, DepthStencil, DepthLayout, Destination);
          vk.vkCmdCopyImage(commands, from->depth.image, Source, t.depth.image, Destination, copies.size(),
                            copies.data());
          transition(commands, from->depth.image, DepthStencil, Source, DepthLayout);
          transition(commands, t.depth.image, DepthStencil, Destination, DepthLayout);
          continue;
        }
        transition(commands, from->depth.image, DepthStencil, DepthLayout, Source);
        vk.vkCmdCopyImageToBuffer(commands, from->depth.image, Source, slot.staging.buffer, outs.size(),
                                  outs.data());
        transition(commands, from->depth.image, DepthStencil, Source, DepthLayout);
        auto copied = made<VkBufferMemoryBarrier>(VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER);
        copied.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, copied.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        copied.srcQueueFamilyIndex = copied.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        copied.buffer = slot.staging.buffer, copied.offset = depths, copied.size = end - depths;
        vk.vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                                1, &copied, 0, nullptr);
        transition(commands, t.depth.image, DepthStencil, DepthLayout, Destination);
        vk.vkCmdCopyBufferToImage(commands, slot.staging.buffer, t.depth.image, Destination, ins.size(), ins.data());
        transition(commands, t.depth.image, DepthStencil, Destination, DepthLayout);
        continue;
      }
      if(!fit(commands, t, c.y + c.height)) return lost = true, false;
      u32 count = c.width * c.height;
      VkOffset3D offset{c.x * s32(scale), c.y * s32(scale), 0};
      VkExtent3D extent{c.width * scale, c.height * scale, 1};
      constexpr auto Source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      constexpr auto Destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      if(c.kind == GPU::Command::Kind::Upload) {
        u64 colors = aligned(at), stencils = aligned(colors + count * 4), depths = aligned(stencils + count);
        at = depths + count * 4;
        const u8* in = r.uploads.data();
        bool colored = c.parts & 1, depthed = c.parts & 2;
        if(scale > 1) {
          upload(commands, slot, t, c, in, colors, depths);
          if(lost) return false;  //(no room for its picture: nothing half recorded is submitted)
          boundPipeline = VK_NULL_HANDLE, boundSet = VK_NULL_HANDLE, lastState = ~0u, transformsBound = false;
          continue;
        }
        if(colored) {
          std::memcpy(staging + colors, in + c.colors, count * 4);
          std::memcpy(staging + stencils, in + c.stencil, count);
        }
        u32* depth = (u32*)(staging + depths);
        for(u32 n = 0; n < count && depthed; n++) {
          u16 z;
          std::memcpy(&z, in + c.depth + n * 2, 2);
          if(depthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT) {  //(in 65,536ths, exactly as draw.frag writes them)
            f32 value = GPU::depthToFloat(z);
            std::memcpy(&depth[n], &value, 4);
          } else {  //(those rounded to 24 bits, as the GPU rounds to nearest)
            depth[n] = GPU::depthTo24(z);
          }
        }
        transition(commands, t.color.image, VK_IMAGE_ASPECT_COLOR_BIT, ColorLayout, Destination);
        transition(commands, t.depth.image, DepthStencil, DepthLayout, Destination);
        VkBufferImageCopy copies[3] = {
          {colors, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, offset, extent},
          {stencils, 0, 0, {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1}, offset, extent},
          {depths, 0, 0, {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, offset, extent}};
        //(the colors and the stencil, the depth, or both: the stencil is the depth image's)
        if(colored) {
          vk.vkCmdCopyBufferToImage(commands, slot.staging.buffer, t.color.image, Destination, 1, &copies[0]);
        }
        vk.vkCmdCopyBufferToImage(commands, slot.staging.buffer, t.depth.image, Destination,
                                  colored && depthed ? 2 : 1, &copies[colored ? 1 : 2]);
        transition(commands, t.color.image, VK_IMAGE_ASPECT_COLOR_BIT, Destination, ColorLayout);
        transition(commands, t.depth.image, DepthStencil, Destination, DepthLayout);
      } else if(c.kind == GPU::Command::Kind::Copy) {  //(a texture of the target's scale: GPU::textureFor())
        Texture* textureFound = textureAt(c.texture);
        if(!textureFound) continue;
        Texture& texture = *textureFound;
        VkImageLayout was = texture.fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        texture.fresh = false;
        transition(commands, t.color.image, VK_IMAGE_ASPECT_COLOR_BIT, ColorLayout, Source);
        transition(commands, texture.image.image, VK_IMAGE_ASPECT_COLOR_BIT, was, Destination);
        VkImageCopy region{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, offset, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                           {c.intoX * s32(scale), c.intoY * s32(scale), 0}, extent};
        vk.vkCmdCopyImage(commands, t.color.image, Source, texture.image.image, Destination, 1, &region);
        transition(commands, t.color.image, VK_IMAGE_ASPECT_COLOR_BIT, Source, ColorLayout);
        transition(commands, texture.image.image, VK_IMAGE_ASPECT_COLOR_BIT, Destination,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
      } else if(c.parts == 2) {  //(its depths alone, for memory: at a higher resolution, each pixel's middle row)
        u64 depths = readAt;
        readAt = aligned(depths + u64(count) * scale * 4);
        readbacks.push_back({depths, depths});
        depthReads.push_back({u32(readbacks.size() - 1), c.width, c.height});
        transition(commands, t.depth.image, DepthStencil, DepthLayout, Source);
        rows.resize(c.height);
        for(u32 y = 0; y < c.height; y++) {
          rows[y] = {depths + u64(y) * c.width * scale * 4, 0, 0, {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1},
                     {offset.x, s32((c.y + y) * scale + scale / 2), 0}, {extent.width, 1, 1}};
        }
        vk.vkCmdCopyImageToBuffer(commands, t.depth.image, Source, readback.buffer, rows.size(), rows.data());
        transition(commands, t.depth.image, DepthStencil, Source, DepthLayout);
      } else {
        u32 times = std::clamp<u32>(c.at, 1, scale);
        u64 colors = readAt, stencils = aligned(colors + u64(count) * times * times * 4);
        readAt = aligned(stencils + (times == 1 ? u64(count) * scale : 0));
        readbacks.push_back({colors, stencils});
        transition(commands, t.color.image, VK_IMAGE_ASPECT_COLOR_BIT, ColorLayout, Source);
        if(times == scale) {  //(the target's own pixels: the PSP's at 1, the screen's at the target's resolution)
          VkBufferImageCopy color{colors, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, offset, extent};
          vk.vkCmdCopyImageToBuffer(commands, t.color.image, Source, readback.buffer, 1, &color);
        } else {  //(shrunk first: for memory one of each pixel's, for the screen blended)
          if(!shrink(c.width * times, c.height * times)) return lost = true, false;
          transition(commands, shrunk.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, Destination);
          VkImageBlit blit{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                           {offset, {offset.x + s32(extent.width), offset.y + s32(extent.height), 1}},
                           {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                           {{0, 0, 0}, {s32(c.width * times), s32(c.height * times), 1}}};
          vk.vkCmdBlitImage(commands, t.color.image, Source, shrunk.image, Destination, 1, &blit,
                            times == 1 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
          transition(commands, shrunk.image, VK_IMAGE_ASPECT_COLOR_BIT, Destination, Source);
          VkBufferImageCopy color{colors, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {},
                                  {c.width * times, c.height * times, 1}};
          vk.vkCmdCopyImageToBuffer(commands, shrunk.image, Source, readback.buffer, 1, &color);
        }
        transition(commands, t.color.image, VK_IMAGE_ASPECT_COLOR_BIT, Source, ColorLayout);
        if(times == 1) {  //(the stencil for memory: at a higher resolution, the row of each pixel's the blit took)
          transition(commands, t.depth.image, DepthStencil, DepthLayout, Source);
          if(scale == 1) {
            VkBufferImageCopy stencil{stencils, 0, 0, {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1}, offset, extent};
            vk.vkCmdCopyImageToBuffer(commands, t.depth.image, Source, readback.buffer, 1, &stencil);
          } else {
            rows.resize(c.height);
            for(u32 y = 0; y < c.height; y++) {
              rows[y] = {stencils + u64(y) * c.width * scale, 0, 0, {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1},
                         {offset.x, s32((c.y + y) * scale + scale / 2), 0}, {extent.width, 1, 1}};
            }
            vk.vkCmdCopyImageToBuffer(commands, t.depth.image, Source, readback.buffer, rows.size(), rows.data());
            squeezes.push_back({u32(readbacks.size() - 1), c.width, c.height});
          }
          transition(commands, t.depth.image, DepthStencil, Source, DepthLayout);
        }
      }
    }
    endPass();
    if(image != NoImage && !presenting) {  //(acquired, so presented: black, where the Present couldn't be drawn)
      GPU::Command none{GPU::Command::Kind::Present, 0};
      present(commands, slot, none, nullptr, 0, image);
    }
    if(!readbacks.empty() || slot.shooting) {  //(what was copied, for the host)
      auto memory = made<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
      memory.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, memory.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
      vk.vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &memory,
                              0, nullptr, 0, nullptr);
    }
    if(drawTiming && slot.drawRecordOpen != ~0u && slot.drawRecordOpen < drawRecords.size()) {
      drawRecords[slot.drawRecordOpen].pass = passSerial;  //(the run's last draw: no next command to do it)
    }
    if((timing || drawTiming) && slot.queries && slot.stamps && slot.stamps < MaxStamps) {  //(the closing one: each kind's stretch is between its own and the next)
      vk.vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot.queries, slot.stamps);
      slot.stamps++;
    }
    vk.vkEndCommandBuffer(commands);
    recording += nanoseconds(began);
    began = Clock::now();
    auto submitInfo = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
    submitInfo.commandBufferCount = 1, submitInfo.pCommandBuffers = &commands;
    VkPipelineStageFlags drawn = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if(image != NoImage) {  //(the image's drawing waits for its acquiring, its present for the drawing)
      submitInfo.waitSemaphoreCount = 1, submitInfo.pWaitSemaphores = &slot.acquired;
      submitInfo.pWaitDstStageMask = &drawn;
      submitInfo.signalSemaphoreCount = 1, submitInfo.pSignalSemaphores = &swapImages[image].rendered;
    }
    auto submitStart = vkStats ? Clock::now() : Clock::time_point{};
    if(vk.vkQueueSubmit(queue, 1, &submitInfo, slot.fence) != VK_SUCCESS) return lost = true, false;
    if(vkStats) {
      const u64 ns = nanoseconds(submitStart);
      vkQueueSubmitNs += ns, vkSubmitCount++;
      if(ns > vkMaxQueueSubmitNs) vkMaxQueueSubmitNs = ns;
    }
    submitting += nanoseconds(began);
    slot.busy = true, slot.serial = ++submitted;
    next = (next + 1) % Slots;
    if(image != NoImage) {
      auto info = made<VkPresentInfoKHR>(VK_STRUCTURE_TYPE_PRESENT_INFO_KHR);
      info.waitSemaphoreCount = 1, info.pWaitSemaphores = &swapImages[image].rendered;
      info.swapchainCount = 1, info.pSwapchains = &swapchain, info.pImageIndices = &image;
      #if defined(__ANDROID__) && defined(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)
      VkPresentTimeGOOGLE presentTime{};
      VkPresentTimesInfoGOOGLE presentTimes{};
      if(displayTimingEnabled && displayTimingActive) {
        //Raw immediate timestamp: now + 0.5 ms is a future desiredPresentTime, so Qualcomm's Penguin
        //frame pacer skips its queueBuffer sleep, without delaying the present to a future VSync phase.
        timespec ts{};
        if(clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
          const u64 nowNs = (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
          presentTime.presentID = pspNextDisplayTimingPresentId(presentTimingId);
          presentTime.desiredPresentTime = pspDisplayTimingDesiredPresentTimeNs(nowNs, displayTimingActive);
          presentTimes = made<VkPresentTimesInfoGOOGLE>(VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE);
          presentTimes.swapchainCount = 1;
          presentTimes.pTimes = &presentTime;
          info.pNext = &presentTimes;
        }
      }
      #endif
      auto presentStart = vkStats ? Clock::now() : Clock::time_point{};
      VkResult shown = vk.vkQueuePresentKHR(queue, &info);
      if(vkStats) {
        const u64 ns = nanoseconds(presentStart);
        vkQueuePresentNs += ns, vkPresentCount++;
        if(ns > vkMaxQueuePresentNs) vkMaxQueuePresentNs = ns;
        reportVkStats();
      }
      presented = shown == VK_SUCCESS || shown == VK_SUBOPTIMAL_KHR;
      if(shown == VK_ERROR_OUT_OF_DATE_KHR) rebuild = true;  //(made again before the next run: it can't be shown)
      else if(shown == VK_ERROR_SURFACE_LOST_KHR) dropSurface();
      else if(shown == VK_ERROR_DEVICE_LOST) return lost = true, false;
      else if(shown == VK_SUCCESS) swapRebuilt = 0;  //(the frames before this one's presentation ended the last remake)
      else if(shown == VK_SUBOPTIMAL_KHR && swapRebuilt < 8 && stale()) rebuild = true;
    }
    if(!waits) return true;
    began = Clock::now();
    if(!waitAll()) return false;
    waiting += nanoseconds(began);
    slowOp("GPU wait", (s64)(nanoseconds(began) / 1000));
    if(!readback.coherent && readAt) {
      auto range = made<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
      range.memory = readback.memory, range.offset = 0, range.size = VK_WHOLE_SIZE;
      vk.vkInvalidateMappedMemoryRanges(device, 1, &range);
    }
    //(each stencil row of scale x the width: the byte of each pixel's the blit took, put where the PSP's goes)
    for(auto& squeeze : squeezes) {
      u8* stencil = readback.mapped + readbacks[squeeze.readback].second;
      for(u32 n = 0, y = 0; y < squeeze.height; y++) {
        const u8* row = stencil + u64(y) * squeeze.width * scale + scale / 2;
        for(u32 x = 0; x < squeeze.width; x++) stencil[n++] = row[x * scale];
      }
    }
    return true;
  }

  //A target's render pass begun, over the whole of its pictures, or a rectangle of them (each kept as it is around
  //it: its pictures are loaded and stored)
  auto beginPass(VkCommandBuffer commands, Target& t, bool reads, bool colorDontCare = false,
                 bool depthDontCare = false, const VkRect2D* area = nullptr, bool stencilStore = true) -> void {
    auto renderPass = passFor(reads, colorDontCare, depthDontCare, stencilStore);
    auto info = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
    info.renderPass = renderPass, info.framebuffer = reads ? t.readsFramebuffer : t.framebuffer;
    info.renderArea = area ? *area : VkRect2D{{0, 0}, {t.width * scale, t.rows * scale}};
    vk.vkCmdBeginRenderPass(commands, &info, VK_SUBPASS_CONTENTS_INLINE);
    passes++, passSerial++;
  }

  //(the depth-only render pass begun over the target's depth framebuffer; its colors aren't an attachment)
  auto beginPassDepth(VkCommandBuffer commands, Target& t, const VkRect2D* area, bool stencilStore) -> void {
    auto renderPass = depthPassFor(stencilStore);
    auto info = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
    info.renderPass = renderPass, info.framebuffer = t.depthFramebuffer;
    info.renderArea = area ? *area : VkRect2D{{0, 0}, {t.width * scale, t.rows * scale}};
    vk.vkCmdBeginRenderPass(commands, &info, VK_SUBPASS_CONTENTS_INLINE);
    passes++, passSerial++;
  }

  //A rectangle of the PSP's pixels as the target's, inside its pictures
  auto scaled(const Target& t, s32 x, s32 y, s32 width, s32 height) const -> VkRect2D {
    s32 right = std::min<s32>((x + width) * scale, t.width * scale);
    s32 bottom = std::min<s32>((y + height) * scale, t.rows * scale);
    x = std::max(x, 0) * scale, y = std::max(y, 0) * scale;
    return {{x, y}, {u32(std::max(right - x, 0)), u32(std::max(bottom - y, 0))}};
  }

  //Memory's pixels put into a target at a higher resolution (copy.frag): the colors (the stencil their alpha) and
  //the depths (two bytes of each, the low one first) copied into pictures of the PSP's size, then drawn into the
  //rectangle each of them covers: the colors as they are, and the stencil with them (stencilExport) or then a bit at
  //a time (stencilBits(): a draw for each bit the target's format keeps apart, each writing it where the pixel's
  //stencil has it), the depth through gl_FragDepth.
  auto upload(VkCommandBuffer commands, Slot& slot, Target& t, const GPU::Command& c, const u8* in, u64 colors,
              u64 depths) -> void {
    u32 count = c.width * c.height;
    bool colored = c.parts & 1, depthed = c.parts & 2;
    u8* staging = slot.staging.mapped;
    for(u32 n = 0; n < count && colored; n++) {
      u32 color;
      std::memcpy(&color, in + c.colors + n * 4, 4);
      color = (color & 0xff'ffff) | u32(in[c.stencil + n]) << 24;
      std::memcpy(staging + colors + n * 4, &color, 4);
    }
    for(u32 n = 0; n < count && depthed; n++) {
      u16 z;
      std::memcpy(&z, in + c.depth + n * 2, 2);
      u32 bytes = z;
      std::memcpy(staging + depths + n * 4, &bytes, 4);
    }
    constexpr auto Destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    constexpr auto Read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkRect2D area = scaled(t, c.x, c.y, c.width, c.height);
    if(!area.extent.width || !area.extent.height) return;
    using Part = std::tuple<bool, Staged*, u64>;
    for(auto [part, staged, from] : {Part{colored, &stagedColors, colors}, Part{depthed, &stagedDepths, depths}}) {
      if(!part) continue;
      if(!stage(*staged, c.width, c.height)) return void(lost = true);
      transition(commands, staged->image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, Destination);
      VkBufferImageCopy copy{from, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {c.width, c.height, 1}};
      vk.vkCmdCopyBufferToImage(commands, slot.staging.buffer, staged->image.image, Destination, 1, &copy);
      transition(commands, staged->image.image, VK_IMAGE_ASPECT_COLOR_BIT, Destination, Read);
    }
    beginPass(commands, t, false, false, false, nullptr, t.format != 0);
    VkViewport viewport{f32(c.x * scale), f32(c.y * scale), f32(c.width * scale), f32(c.height * scale), 0, 1};
    vk.vkCmdSetViewport(commands, 0, 1, &viewport);
    vk.vkCmdSetScissor(commands, 0, 1, &area);
    CopyPush push{{c.x * s32(scale), c.y * s32(scale)}, scale, 0, reciprocal16(scale)};
    auto draw = [&](VkPipeline pipeline, const Staged& staged) {
      vk.vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
      vk.vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, copyLayout, 0, 1, &staged.set, 0,
                                 nullptr);
      vk.vkCmdPushConstants(commands, copyLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
      vk.vkCmdDraw(commands, 3, 1, 0, 0);
    };
    if(colored && c.format && stencilExport && copyExportPipeline) {
      vk.vkCmdSetStencilWriteMask(commands, VK_STENCIL_FACE_FRONT_AND_BACK, 0xff);
      draw(copyExportPipeline, stagedColors);
    } else if(colored) {
      draw(copyPipelines[0], stagedColors);
      stencilBits(commands, c.format, area, [&](u32 bit, u32 mask) {
        push.bit = bit;
        vk.vkCmdSetStencilWriteMask(commands, VK_STENCIL_FACE_FRONT_AND_BACK, mask);
        draw(copyPipelines[2], stagedColors);
      });
    }
    if(depthed) draw(copyPipelines[1], stagedDepths);
    vk.vkCmdEndRenderPass(commands);
  }

  //An Alpha (GPU::catchAlpha()): the target's colors' alpha over the rectangle set from its stencil, by draws of
  //copy.frag's ALPHA pipeline in a render pass over the rectangle alone, each adding its alpha to the target's times
  //the blend constant's: 0 times 0 first, everywhere (a test of no bits passes), then for each bit of the stencil a
  //read back takes (GPU::finish()'s narrowTarget(), move.frag: a 5551 one's top bit, a 4444 one's top four, an 8888
  //one's eight) the alpha it reads as (255, the bit twice over, the bit), where the stencil has it.
  auto alphaFromStencil(VkCommandBuffer commands, Target& t, const GPU::Command& c) -> void {
    VkRect2D area = scaled(t, c.x, c.y, c.width, c.height);
    if(c.format == 0 || !area.extent.width || !area.extent.height) return;
    beginPass(commands, t, false, false, false, &area, t.format != 0);
    VkViewport viewport{f32(area.offset.x), f32(area.offset.y), f32(area.extent.width), f32(area.extent.height), 0,
                        1};
    vk.vkCmdSetViewport(commands, 0, 1, &viewport);
    vk.vkCmdSetScissor(commands, 0, 1, &area);
    vk.vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, alphaPipeline);
    auto draw = [&](u32 tested, u32 added, f32 kept) {
      CopyPush push{{0, 0}, scale, added, reciprocal16(scale)};
      f32 constant[4] = {0, 0, 0, kept};
      vk.vkCmdSetBlendConstants(commands, constant);
      vk.vkCmdSetStencilCompareMask(commands, VK_STENCIL_FACE_FRONT_AND_BACK, tested);
      vk.vkCmdSetStencilReference(commands, VK_STENCIL_FACE_FRONT_AND_BACK, tested);
      vk.vkCmdPushConstants(commands, copyLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
      vk.vkCmdDraw(commands, 3, 1, 0, 0);
    };
    draw(0, 0, 0);
    if(c.format == 1) {
      draw(0x80, 0xff, 1);
    } else if(c.format == 2) {
      for(u32 bit = 0; bit < 4; bit++) draw(0x10 << bit, 0x11 << bit, 1);
    } else {
      for(u32 bit = 0; bit < 8; bit++) draw(1 << bit, 1 << bit, 1);
    }
    vk.vkCmdEndRenderPass(commands);
  }

  //Presenting: a new window (none: let go of) dropped the surface of the one before, which disconnects from it so
  //that the host can draw on it; the same one again may have changed size. First, what a run that never ended kept
  //held is let go of once every run has ended (GPU::letGo() asks with no window each frame the GPU is lost).
  auto window(void* next) -> void override {
    releaseHeld();
    if(next == shownOn) return void(rebuild = rebuild || swapchain);
    dropSurface();
    shownOn = next, failed = false;
  }
  auto presents() const -> bool override { return canPresent && !failed && !lost; }
  auto shot(std::vector<u32>& pixels, u32& width, u32& height, u32& format) -> bool override {
    if(!shotNew) return false;
    std::swap(pixels, shotPixels);
    width = shotWidth, height = shotHeight, format = shotFormat, shotNew = false;
    return true;
  }

  //The swapchain's images and the swapchain let go of, once the GPU is done with them (where a run never ended,
  //held, as the GPU may still use them: releaseHeld())
  auto dropSwapchain() -> void {
    if(!swapchain && swapImages.empty()) return;
    if(!timedOut) waitAll();
    if(timedOut) {
      heldImages.insert(heldImages.end(), swapImages.begin(), swapImages.end());
      if(swapchain) heldSwapchains.push_back(swapchain);
    } else {
      vk.vkDeviceWaitIdle(device);  //(presents too)
      for(auto& image : swapImages) destroy(image);
      if(swapchain) vk.vkDestroySwapchainKHR(device, swapchain, nullptr);
    }
    swapImages.clear(), swapchain = VK_NULL_HANDLE, rebuild = false;
  }
  auto dropSurface() -> void {
    dropSwapchain();
    if(surface && timedOut) heldSurfaces.push_back(surface);
    else if(surface) vk.vkDestroySurfaceKHR(instance, surface, nullptr);
    surface = VK_NULL_HANDLE;
  }
  //What dropSwapchain() and dropSurface() held after a run never ended, destroyed once every run has: each busy
  //slot's fence signalled, or the device lost (which a fence polled again comes to say). Any other answer, from a
  //fence or from the wait for the device, leaves them held till the next call. The surfaces go last, and with them
  //the window's connection, so that the host can draw on it.
  auto releaseHeld() -> void {
    if(heldImages.empty() && heldSwapchains.empty() && heldSurfaces.empty()) return;
    for(auto& slot : slots) {
      if(!slot.busy) continue;
      VkResult status = vk.vkGetFenceStatus(device, slot.fence);
      if(status != VK_SUCCESS && status != VK_ERROR_DEVICE_LOST) return;
    }
    VkResult idle = vk.vkDeviceWaitIdle(device);  //(presents too)
    if(idle != VK_SUCCESS && idle != VK_ERROR_DEVICE_LOST) return;
    for(auto& image : heldImages) destroy(image);
    for(auto held : heldSwapchains) vk.vkDestroySwapchainKHR(device, held, nullptr);
    for(auto held : heldSurfaces) vk.vkDestroySurfaceKHR(instance, held, nullptr);
    heldImages.clear(), heldSwapchains.clear(), heldSurfaces.clear();
  }
  auto dropPresentPass() -> void {
    for(auto& pipeline : presentPipelines) {
      if(pipeline) vk.vkDestroyPipeline(device, pipeline, nullptr);
      pipeline = VK_NULL_HANDLE;
    }
    if(presentPass) vk.vkDestroyRenderPass(device, presentPass, nullptr);
    presentPass = VK_NULL_HANDLE, presentFormat = VK_FORMAT_UNDEFINED;
  }

  //The render pass that draws a swapchain image whole (cleared first: black where nothing's drawn) for presenting,
  //and present.frag's pipelines for it, one for each FORMAT; made again for another format.
  auto makePresentPass(VkFormat format) -> bool {
    if(presentPass && presentFormat == format) return true;
    dropPresentPass();
    VkAttachmentDescription attachment{0, format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR,
      VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
      VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1, subpass.pColorAttachments = &color;
    //(the image's acquiring waited for, where the semaphore's wait is: its color output)
    VkSubpassDependency dependency{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
    auto passInfo = made<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
    passInfo.attachmentCount = 1, passInfo.pAttachments = &attachment;
    passInfo.subpassCount = 1, passInfo.pSubpasses = &subpass;
    passInfo.dependencyCount = 1, passInfo.pDependencies = &dependency;
    if(vk.vkCreateRenderPass(device, &passInfo, nullptr, &presentPass) != VK_SUCCESS) {
      return presentPass = VK_NULL_HANDLE, false;
    }
    presentFormat = format;
    for(u32 n = 0; n < 4; n++) {
      VkSpecializationMapEntry entry{0, 0, 4};
      VkSpecializationInfo specialization{1, &entry, 4, &n};
      VkPipelineShaderStageCreateInfo stages[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT,
         copyVertexModule, "main", nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
         presentModule, "main", &specialization}};
      auto input = made<VkPipelineVertexInputStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
      auto assembly = made<VkPipelineInputAssemblyStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
      assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      auto viewport = made<VkPipelineViewportStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
      viewport.viewportCount = 1, viewport.scissorCount = 1;
      auto raster = made<VkPipelineRasterizationStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
      raster.polygonMode = VK_POLYGON_MODE_FILL, raster.cullMode = VK_CULL_MODE_NONE, raster.lineWidth = 1;
      auto multisample = made<VkPipelineMultisampleStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
      multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
      VkPipelineColorBlendAttachmentState blended{};
      blended.colorWriteMask = 15;
      auto blend = made<VkPipelineColorBlendStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
      blend.attachmentCount = 1, blend.pAttachments = &blended;
      VkDynamicState dynamics[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
      auto dynamic = made<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
      dynamic.dynamicStateCount = std::size(dynamics), dynamic.pDynamicStates = dynamics;
      auto info = made<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
      info.stageCount = 2, info.pStages = stages;
      info.pVertexInputState = &input, info.pInputAssemblyState = &assembly, info.pViewportState = &viewport;
      info.pRasterizationState = &raster, info.pMultisampleState = &multisample, info.pColorBlendState = &blend;
      info.pDynamicState = &dynamic, info.layout = presentLayout, info.renderPass = presentPass;
      if(vk.vkCreateGraphicsPipelines(device, pipelineCache, 1, &info, nullptr, &presentPipelines[n]) !=
         VK_SUCCESS) {
        presentPipelines[n] = VK_NULL_HANDLE;
        return dropPresentPass(), false;
      }
    }
    return true;
  }

  //The window's surface (Android's alone: elsewhere the host's own renderer has the window)
  auto makeSurface() -> bool {
    #if defined(__ANDROID__)
    auto info = made<VkAndroidSurfaceCreateInfoKHR>(VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR);
    info.window = (ANativeWindow*)shownOn;
    if(vk.vkCreateAndroidSurfaceKHR(instance, &info, nullptr, &surface) != VK_SUCCESS) {
      return surface = VK_NULL_HANDLE, false;
    }
    VkBool32 supported = VK_FALSE;
    vk.vkGetPhysicalDeviceSurfaceSupportKHR(physical, family, surface, &supported);
    return supported;
    #else
    return false;
    #endif
  }

  //The swapchain, as the window is now: 1 made; 0 not now (the window has no size: tried again at the next
  //present); -1 it can't be (another has the window, say: the host's drawing).
  auto makeSwapchain() -> s32 {
    VkSurfaceCapabilitiesKHR capabilities;
    if(vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &capabilities) != VK_SUCCESS) return -1;
    VkExtent2D extent = capabilities.currentExtent;
    #if defined(__ANDROID__)
    if(extent.width == 0xffff'ffff) {
      extent = {u32(ANativeWindow_getWidth((ANativeWindow*)shownOn)),
                u32(ANativeWindow_getHeight((ANativeWindow*)shownOn))};
    }
    #endif
    if(!extent.width || !extent.height || extent.width == 0xffff'ffff) return 0;
    u32 count = 0;
    vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data());
    if(formats.empty()) return -1;
    VkSurfaceFormatKHR format = formats[0];  //(8888 unorm preferred: the colors as they are, no sRGB curve)
    for(auto& f : formats) {
      if(f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM) { format = f; break; }
    }
    vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, modes.data());
    //(mailbox, the newest frame shown at the next refresh without waiting for one, where there is it; else FIFO,
    //which every surface has: the emulation keeps its own time, so a wait here is a refresh's at most)
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    for(auto m : modes) if(m == VK_PRESENT_MODE_MAILBOX_KHR) mode = m;
    u32 images = std::max(capabilities.minImageCount, 3u);
    if(capabilities.maxImageCount) images = std::min(images, capabilities.maxImageCount);
    auto alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if(!(capabilities.supportedCompositeAlpha & alpha)) {
      for(u32 bit = 1; bit <= 8; bit <<= 1) {
        if(capabilities.supportedCompositeAlpha & bit) { alpha = VkCompositeAlphaFlagBitsKHR(bit); break; }
      }
    }
    auto info = made<VkSwapchainCreateInfoKHR>(VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR);
    info.surface = surface, info.minImageCount = images;
    info.imageFormat = format.format, info.imageColorSpace = format.colorSpace, info.imageExtent = extent;
    info.imageArrayLayers = 1, info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    //(the picture as the window is, the compositor turning it where the screen is turned)
    info.preTransform = capabilities.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                      ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : capabilities.currentTransform;
    info.compositeAlpha = alpha, info.presentMode = mode, info.clipped = VK_TRUE;
    if(vk.vkCreateSwapchainKHR(device, &info, nullptr, &swapchain) != VK_SUCCESS) {
      return swapchain = VK_NULL_HANDLE, -1;
    }
    swapExtent = extent, swapFormat = format.format;
    if(!makePresentPass(format.format)) return -1;
    vk.vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr);
    std::vector<VkImage> chained(count);
    vk.vkGetSwapchainImagesKHR(device, swapchain, &count, chained.data());
    for(auto image : chained) {
      Swapped& swapped = swapImages.emplace_back();
      swapped.image = image;
      auto view = made<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
      view.image = image, view.viewType = VK_IMAGE_VIEW_TYPE_2D, view.format = format.format;
      view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      if(vk.vkCreateImageView(device, &view, nullptr, &swapped.view) != VK_SUCCESS) return -1;
      auto framebuffer = made<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
      framebuffer.renderPass = presentPass, framebuffer.attachmentCount = 1, framebuffer.pAttachments = &swapped.view;
      framebuffer.width = extent.width, framebuffer.height = extent.height, framebuffer.layers = 1;
      if(vk.vkCreateFramebuffer(device, &framebuffer, nullptr, &swapped.framebuffer) != VK_SUCCESS) return -1;
      auto semaphore = made<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
      if(vk.vkCreateSemaphore(device, &semaphore, nullptr, &swapped.rendered) != VK_SUCCESS) return -1;
    }
    return 1;
  }

  //Whether the surface no longer matches the swapchain: its size, or a format it offers that the swapchain's isn't.
  //(Not its transform: the swapchain is made with preTransform IDENTITY where the surface allows that, the compositor
  //turning the picture where the screen is turned, and some drivers call every present on such a swapchain suboptimal
  //because a rotation could be saved: that is no reason to make it again, and taking it for one made a swapchain a
  //frame, a tenth of a second of GPU time each, on the Android device this was found on.)
  auto stale() -> bool {
    if(!swapchain || !surface) return true;
    VkSurfaceCapabilitiesKHR capabilities;
    if(vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &capabilities) != VK_SUCCESS) return true;
    VkExtent2D extent = capabilities.currentExtent;
    #if defined(__ANDROID__)
    if(extent.width == 0xffff'ffff) {
      extent = {u32(ANativeWindow_getWidth((ANativeWindow*)shownOn)),
                u32(ANativeWindow_getHeight((ANativeWindow*)shownOn))};
    }
    #endif
    if(extent.width != swapExtent.width || extent.height != swapExtent.height) return true;
    u32 count = 0;
    vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr);
    if(!count) return true;
    std::vector<VkSurfaceFormatKHR> formats(count);
    vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data());
    //(a surface offering one format that is VK_FORMAT_UNDEFINED takes any: the swapchain's is one of them)
    if(formats.size() == 1 && formats[0].format == VK_FORMAT_UNDEFINED) return false;
    for(auto& format : formats) if(format.format == swapFormat) return false;
    return true;
  }

  //A swapchain image to present on, acquired for the slot's run (its semaphore signalled as it's ready): false
  //where there's none (no window, no size yet, a tenth of a second without one) or presenting has been given up.
  auto acquire(Slot& slot, u32& image) -> bool {
    if(!presents() || !shownOn) return false;
    for(u32 attempt = 0; attempt < 2; attempt++) {
      if(rebuild) swapRebuilt++, dropSwapchain();
      if(!surface && !makeSurface()) return giveUp();
      if(!swapchain) {
        s32 outcome = makeSwapchain();
        if(outcome < 0) return giveUp();
        if(outcome == 0) return dropSwapchain(), false;
      }
      auto acquiredAt = std::chrono::steady_clock::now();
      VkResult result = vk.vkAcquireNextImageKHR(device, swapchain, AcquireTimeout, slot.acquired, VK_NULL_HANDLE,
                                                 &image);
      slowOp("swapchain acquire", (s64)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - acquiredAt).count());
      if(result == VK_SUCCESS) return true;
      //(acquired: shown; made again only where the surface has really changed, or once in a while for one that keeps
      //saying so — stale() above says why its transform alone is not a change)
      if(result == VK_SUBOPTIMAL_KHR) {
        if(swapRebuilt < 8 && stale()) rebuild = true;
        return true;
      }
      if(result == VK_ERROR_OUT_OF_DATE_KHR) { rebuild = true; continue; }
      if(result == VK_ERROR_SURFACE_LOST_KHR) return dropSurface(), false;  //(made again at the next present)
      if(result == VK_ERROR_DEVICE_LOST) lost = true;
      return false;  //(a timeout: not shown this time)
    }
    return false;
  }
  //(presenting given up for this window, its surface dropped so that the host can draw on it)
  auto giveUp() -> bool {
    dropSurface();
    failed = true;
    return false;
  }

  //A Present recorded into the acquired swapchain image (present.frag over the whole of it): from the target, the
  //PSP's width x height of it at the scale, a shot of it taken at the PSP's size too (as a read-back for memory
  //takes it); or from memory's picture, put in shownPicture from the staging buffer (at from).
  auto present(VkCommandBuffer commands, Slot& slot, const GPU::Command& c, Target* t, u64 from, u32 image) -> void {
    constexpr auto Read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr auto Destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    VkDescriptorSet set = VK_NULL_HANDLE;
    f32 source[2] = {f32(c.width), f32(c.height)};
    if(t) {
      if(!t->set) {
        auto setInfo = made<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        setInfo.descriptorPool = descriptorPool, setInfo.descriptorSetCount = 1, setInfo.pSetLayouts = &setLayout;
        if(vk.vkAllocateDescriptorSets(device, &setInfo, &t->set) != VK_SUCCESS) t->set = VK_NULL_HANDLE;
        if(t->set) {
          VkDescriptorImageInfo picture{sampler, t->color.view, Read};
          auto write = made<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
          write.dstSet = t->set, write.descriptorCount = 1;
          write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, write.pImageInfo = &picture;
          vk.vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
      }
      shoot(commands, slot, *t, c);
      transition(commands, t->color.image, VK_IMAGE_ASPECT_COLOR_BIT, ColorLayout, Read);
      set = t->set, source[0] *= scale, source[1] *= scale;
    } else if(!c.target && c.width && c.height && stage(shownPicture, c.width, c.height)) {
      transition(commands, shownPicture.image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                 Destination);
      VkBufferImageCopy copy{from, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {c.width, c.height, 1}};
      vk.vkCmdCopyBufferToImage(commands, slot.staging.buffer, shownPicture.image.image, Destination, 1, &copy);
      transition(commands, shownPicture.image.image, VK_IMAGE_ASPECT_COLOR_BIT, Destination, Read);
      set = shownPicture.set;
    }
    auto info = made<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
    VkClearValue black{};
    info.renderPass = presentPass, info.framebuffer = swapImages[image].framebuffer;
    info.renderArea = {{0, 0}, swapExtent}, info.clearValueCount = 1, info.pClearValues = &black;
    vk.vkCmdBeginRenderPass(commands, &info, VK_SUBPASS_CONTENTS_INLINE);
    if(set) {
      VkViewport viewport{0, 0, f32(swapExtent.width), f32(swapExtent.height), 0, 1};
      VkRect2D scissor{{0, 0}, swapExtent};
      vk.vkCmdSetViewport(commands, 0, 1, &viewport);
      vk.vkCmdSetScissor(commands, 0, 1, &scissor);
      vk.vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, presentPipelines[t ? c.format & 3 : 3]);
      vk.vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, presentLayout, 0, 1, &set, 0, nullptr);
      f32 push[4] = {source[0], source[1], f32(swapExtent.width), f32(swapExtent.height)};
      vk.vkCmdPushConstants(commands, presentLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), push);
      vk.vkCmdDraw(commands, 3, 1, 0, 0);
    }
    vk.vkCmdEndRenderPass(commands);
    if(t) transition(commands, t->color.image, VK_IMAGE_ASPECT_COLOR_BIT, Read, ColorLayout);
  }

  //A shot of the target's picture as presented, at the PSP's size (one of each pixel's scale x scale, as a
  //read-back for memory takes it), into the slot's shot buffer, kept once the run is done (keep()).
  auto shoot(VkCommandBuffer commands, Slot& slot, Target& t, const GPU::Command& c) -> void {
    u64 bytes = u64(c.width) * c.height * 4;
    if(slot.shot.size < bytes && !make(slot.shot, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true)) return;
    constexpr auto Source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, Destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    VkBufferImageCopy copy{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {c.width, c.height, 1}};
    transition(commands, t.color.image, VK_IMAGE_ASPECT_COLOR_BIT, ColorLayout, Source);
    if(scale == 1) {
      vk.vkCmdCopyImageToBuffer(commands, t.color.image, Source, slot.shot.buffer, 1, &copy);
    } else if(shrink(c.width, c.height)) {
      transition(commands, shrunk.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, Destination);
      VkImageBlit blit{{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                       {{0, 0, 0}, {s32(c.width * scale), s32(c.height * scale), 1}},
                       {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {s32(c.width), s32(c.height), 1}}};
      vk.vkCmdBlitImage(commands, t.color.image, Source, shrunk.image, Destination, 1, &blit, VK_FILTER_NEAREST);
      transition(commands, shrunk.image, VK_IMAGE_ASPECT_COLOR_BIT, Destination, Source);
      vk.vkCmdCopyImageToBuffer(commands, shrunk.image, Source, slot.shot.buffer, 1, &copy);
    } else {
      return transition(commands, t.color.image, VK_IMAGE_ASPECT_COLOR_BIT, Source, ColorLayout);
    }
    transition(commands, t.color.image, VK_IMAGE_ASPECT_COLOR_BIT, Source, ColorLayout);
    slot.shooting = true, slot.shotWidth = c.width, slot.shotHeight = c.height, slot.shotFormat = c.format;
  }

  auto drawable(const GPU::Pipeline& k) -> bool override { return !lost && pipelineFor(k, k.reads != 0); }
  //A kept pipeline cache (pipelineData(), the next session's create()): the driver's data after a header of our own
  //saying whose it is (the device, the driver's version and cache UUID, a 64-bit build's or a 32-bit one's) and the
  //data's size and CRC-32, so that a file cut short, damaged or another driver's is left out before the driver sees
  //it (some crash on data they ought to refuse)
  struct Kept {
    u32 magic = 0x5650'5350, version = 1;  //("PSPV")
    u32 size = 0, crc = 0;
    u32 vendor = 0, device = 0, driver = 0, pointer = sizeof(void*);
    u8 uuid[VK_UUID_SIZE] = {};
  };
  auto kept(std::span<const u8> data) const -> Kept {
    Kept k;
    k.size = data.size(), k.crc = nall::Hash::CRC32(data).value();
    k.vendor = chosen.vendorID, k.device = chosen.deviceID, k.driver = chosen.driverVersion;
    std::memcpy(k.uuid, chosen.pipelineCacheUUID, VK_UUID_SIZE);
    return k;
  }
  auto pipelineData() -> std::vector<u8> override {
    //(the worker may be making one: the VkPipelineCache is the driver's to use by one thread at a time)
    auto dataBegan = std::chrono::steady_clock::now();
    std::lock_guard creating{pipelineCreateMutex_};
    size_t size = 0;
    if(lost || timedOut || !pipelineCache) return {};
    if(vk.vkGetPipelineCacheData(device, pipelineCache, &size, nullptr) != VK_SUCCESS || !size) return {};
    std::vector<u8> data(sizeof(Kept) + size);
    if(vk.vkGetPipelineCacheData(device, pipelineCache, &size, data.data() + sizeof(Kept)) != VK_SUCCESS) return {};
    data.resize(sizeof(Kept) + size);
    Kept header = kept({data.data() + sizeof(Kept), size});
    std::memcpy(data.data(), &header, sizeof(header));
    slowOp("pipeline cache snapshot", std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now() - dataBegan).count());
    return data;
  }
  auto submitEvery() const -> u32 override { return 128u; }
  auto submitEnough() const -> u32 override { return 32u; }
  auto submit(const GPU::Recorded& recorded) -> bool override { return run(recorded, false); }
  auto finish(const GPU::Recorded& recorded) -> bool override {
    if(recorded.empty()) return !lost && waitAll();
    return run(recorded, true);
  }
  auto read(u32 n, const u32*& colors, const u8*& stencil) -> bool override {
    if(n >= readbacks.size()) return false;
    colors = (const u32*)(readback.mapped + readbacks[n].first);
    stencil = readback.mapped + readbacks[n].second;
    return true;
  }
  //(at a higher resolution, each pixel's middle one)
  auto readDepth(u32 n, const u16*& depths, u32& width, u32& height) -> bool override {
    auto read = std::find_if(depthReads.begin(), depthReads.end(), [&](const Squeeze& s) { return s.readback == n; });
    if(n >= readbacks.size() || read == depthReads.end()) return false;
    const u8* in = readback.mapped + readbacks[n].first;
    depthsRead.resize(u64(read->width) * read->height);
    for(u32 y = 0, i = 0; y < read->height; y++) {
      for(u32 x = 0; x < read->width; x++, i++) {
        u32 word;
        std::memcpy(&word, in + (u64(y) * read->width * scale + x * scale + scale / 2) * 4, 4);
        if(depthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT) {
          f32 value;
          std::memcpy(&value, &word, 4);
          depthsRead[i] = GPU::depthFromFloat(value);
        } else {
          depthsRead[i] = GPU::depthFrom24(word);
        }
      }
    }
    depths = depthsRead.data(), width = read->width, height = read->height;
    return true;
  }

  //(fast: Vulkan (fast): the GPU's own blending and transform, with rasterization order asked for where the GPU has
  //it (its 16-bit shader blending reads in order); cached: the pipelines a session before made, as pipelineData() gave them)
  auto create(PFN_vkGetInstanceProcAddr getInstanceProcAddr, std::string& error, bool fast,
              const std::vector<u8>& cached) -> bool {
    this->fast = fast;
    if(!getInstanceProcAddr) {  //(none from the host: the system's loader)
      #if !defined(_WIN32)  //(Windows' host always hands its own over)
      #if defined(__APPLE__)
      const char* names[] = {"libvulkan.1.dylib", "libvulkan.dylib", "libMoltenVK.dylib"};
      #elif defined(__ANDROID__)
      const char* names[] = {"libvulkan.so"};
      #else
      const char* names[] = {"libvulkan.so.1", "libvulkan.so"};
      #endif
      for(auto name : names) if(!library) library = dlopen(name, RTLD_NOW | RTLD_LOCAL);
      if(library) getInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(library, "vkGetInstanceProcAddr");
      #endif
      if(!getInstanceProcAddr) return error = "no Vulkan loader", false;
    }
    vk.vkGetInstanceProcAddr = getInstanceProcAddr;
    vk.vkCreateInstance = (PFN_vkCreateInstance)getInstanceProcAddr(nullptr, "vkCreateInstance");
    vk.vkEnumerateInstanceExtensionProperties = (PFN_vkEnumerateInstanceExtensionProperties)getInstanceProcAddr(
      nullptr, "vkEnumerateInstanceExtensionProperties");
    if(!vk.vkCreateInstance || !vk.vkEnumerateInstanceExtensionProperties) return error = "no Vulkan loader", false;

    //MoltenVK (Vulkan on Apple's Metal) is a "portability" implementation, listed only to programs that ask
    u32 count = 0;
    vk.vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> extensions(count);
    vk.vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data());
    bool portability = false, surfaces = false, androidSurfaces = false;
    for(auto& extension : extensions) {
      portability |= !std::strcmp(extension.extensionName, "VK_KHR_portability_enumeration");
      surfaces |= !std::strcmp(extension.extensionName, "VK_KHR_surface");
      androidSurfaces |= !std::strcmp(extension.extensionName, "VK_KHR_android_surface");
    }
    //(and on Android, a window's surface, to present on: Presenting)
    std::vector<const char*> instanceExtensions;
    if(portability) instanceExtensions.push_back("VK_KHR_portability_enumeration");
    #if defined(__ANDROID__)
    surfaces = surfaces && androidSurfaces;
    if(surfaces) {
      instanceExtensions.push_back("VK_KHR_surface");
      instanceExtensions.push_back("VK_KHR_android_surface");
    }
    #else
    surfaces = androidSurfaces = false;  //(the host's own renderer has the window)
    #endif
    auto application = made<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    application.pApplicationName = "Phobos PSP GPU renderer";
    //(1.1 where the loader has it, for vkGetPhysicalDeviceFeatures2 and Properties2: shader blending's rasterization
    //order, and the driver's ID)
    auto instanceVersion = (PFN_vkEnumerateInstanceVersion)getInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion");
    u32 version = VK_API_VERSION_1_0;
    if(instanceVersion && instanceVersion(&version) != VK_SUCCESS) version = VK_API_VERSION_1_0;
    application.apiVersion = version >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0;
    auto instanceInfo = made<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    instanceInfo.pApplicationInfo = &application;
    if(portability) instanceInfo.flags = 0x00000001;  //VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
    instanceInfo.enabledExtensionCount = instanceExtensions.size();
    instanceInfo.ppEnabledExtensionNames = instanceExtensions.data();
    if(vk.vkCreateInstance(&instanceInfo, nullptr, &instance) != VK_SUCCESS) {
      return error = "no Vulkan instance", false;
    }
    #define F(name) vk.name = (PFN_##name)getInstanceProcAddr(instance, #name); \
      if(!vk.name) return error = "the Vulkan driver lacks " #name, false;
    PSP_VULKAN_INSTANCE(F)
    #undef F
    if(surfaces) {
      #define F(name) vk.name = (PFN_##name)getInstanceProcAddr(instance, #name); surfaces = surfaces && vk.name;
      PSP_VULKAN_SURFACE(F)
      #if defined(__ANDROID__)
      F(vkCreateAndroidSurfaceKHR)
      #endif
      #undef F
    }

    //The first GPU with a graphics queue; a GPU that's really the CPU (lavapipe, SwiftShader) only when asked for
    //(PSP_GPU_ON_CPU), as it's no faster than the software renderer.
    vk.vkEnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vk.vkEnumeratePhysicalDevices(instance, &count, devices.data());
    bool onCPU = std::getenv("PSP_GPU_ON_CPU") && *std::getenv("PSP_GPU_ON_CPU");
    for(auto candidate : devices) {
      VkPhysicalDeviceProperties properties;
      vk.vkGetPhysicalDeviceProperties(candidate, &properties);
      if(properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU && !onCPU) continue;
      vk.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
      std::vector<VkQueueFamilyProperties> families(count);
      vk.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
      for(u32 n = 0; n < count && !physical; n++) {
        if(families[n].queueFlags & VK_QUEUE_GRAPHICS_BIT) physical = candidate, family = n;
      }
      if(physical) { deviceName = properties.deviceName; break; }
    }
    if(!physical) return error = "no Vulkan GPU", false;
    vk.vkGetPhysicalDeviceMemoryProperties(physical, &memoryTypes);
    //The most scale its pictures, framebuffers and viewports allow for a target 512 of the PSP's pixels across (at
    //most 10, as the settings offer)
    vk.vkGetPhysicalDeviceProperties(physical, &chosen);
    auto& limits = chosen.limits;
    u32 largest = std::min({limits.maxImageDimension2D, limits.maxFramebufferWidth, limits.maxFramebufferHeight,
                            limits.maxViewportDimensions[0], limits.maxViewportDimensions[1]});
    mostScale = std::clamp<u32>(largest / 512, 1, 10);
    storageAlignment = std::max<u32>(16, limits.minStorageBufferOffsetAlignment);
    //The depth and stencil: 32-bit float depth holds the PSP's 16 bits exactly; 24 bits where that's missing
    for(VkFormat format : {VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT}) {
      VkFormatProperties properties;
      vk.vkGetPhysicalDeviceFormatProperties(physical, format, &properties);
      if(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
        depthFormat = format;
        break;
      }
    }
    if(!depthFormat) return error = "no depth and stencil format", false;
    VkFormatProperties colorProperties;
    vk.vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R8G8B8A8_UNORM, &colorProperties);
    targetTextures = (colorProperties.optimalTilingFeatures &
                      (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) ==
                     (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);

    VkPhysicalDeviceFeatures has{}, wanted{};
    vk.vkGetPhysicalDeviceFeatures(physical, &has);
    wanted.dualSrcBlend = dualSource = has.dualSrcBlend;
    wanted.logicOp = logicOps = has.logicOp;
    wanted.depthClamp = depthClamp = has.depthClamp;
    vk.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
    extensions.resize(count);
    vk.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, extensions.data());
    std::vector<const char*> deviceExtensions;
    for(auto& extension : extensions) {  //(a portability implementation's subset must be named when it has one)
      if(!std::strcmp(extension.extensionName, "VK_KHR_portability_subset")) {
        deviceExtensions.push_back("VK_KHR_portability_subset");
      }
      if(surfaces && !std::strcmp(extension.extensionName, "VK_KHR_swapchain")) {
        deviceExtensions.push_back("VK_KHR_swapchain"), canPresent = true;
      }
      if(!std::strcmp(extension.extensionName, "VK_EXT_shader_stencil_export")) {
        deviceExtensions.push_back("VK_EXT_shader_stencil_export"), stencilExport = true;
      }
    }
    #if defined(__ANDROID__) && defined(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)
    //Present-time timestamp (VK_GOOGLE_display_timing): enable the extension only where it's advertised beside a
    //swapchain surface, and gate the actual +0.5 ms timestamp with PHOBOS_PSP_VK_DISPLAY_TIMING.
    if(surfaces && canPresent) {
      for(auto& extension : extensions) {
        if(!std::strcmp(extension.extensionName, VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)) {
          deviceExtensions.push_back(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
          displayTimingEnabled = true;
          displayTimingActive = pspDisplayTimingModeFromEnv(std::getenv("PHOBOS_PSP_VK_DISPLAY_TIMING")) != 0;
          break;
        }
      }
    }
    #endif
    //Shader blending (docs/psp-gpu-renderers.md): the target's pixel read through an input attachment, which every
    //Vulkan GPU has. Where the GPU offers rasterization order (EXT's, or ARM's before it) every blend reads, in
    //order; else each draw that reads waits for the ones before (a barrier) and holds no overlapping primitives
    //(GPU::emit()), so only what the GPU's own units can't do reads (GPU::settings())
    reads = true;
    auto ordered = made<VkPhysicalDeviceRasterizationOrderAttachmentAccessFeaturesEXT>(
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_FEATURES_EXT);
    const char* orderedName = nullptr;
    for(auto& extension : extensions) {
      for(auto name : {"VK_EXT_rasterization_order_attachment_access",
                       "VK_ARM_rasterization_order_attachment_access"}) {
        if(!orderedName && !std::strcmp(extension.extensionName, name)) orderedName = name;
      }
    }
    auto features2 = (PFN_vkGetPhysicalDeviceFeatures2)getInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2");
    if(orderedName && features2 && application.apiVersion >= VK_API_VERSION_1_1 &&
       chosen.apiVersion >= VK_API_VERSION_1_1) {
      auto query = made<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
      query.pNext = &ordered;
      features2(physical, &query);
      readsInOrder = ordered.rasterizationOrderColorAttachmentAccess;
    }
    if(readsInOrder) {
      deviceExtensions.push_back(orderedName);
      ordered.rasterizationOrderDepthAttachmentAccess = ordered.rasterizationOrderStencilAttachmentAccess = false;
    }
    readsBlending = readsInOrder;
    //Qualcomm's own driver (the RP6's, of 2023) draws the start-up check's small pictures right, but in a game's
    //frame buffer, past some dozens of draws a pass, a draw that reads sees the pixels as they were before the
    //draws just before it, barrier or not, and not every time (docs/psp-gpu-renderers.md, "Without rasterization
    //order"): so without rasterization order nothing reads there, and the GPU's own units blend. (The check's
    //game-sized picture is for drivers not known, as it catches this one only some of the time.) Its ID comes from
    //VK_KHR_driver_properties, which a 1.1 instance and device may query without enabling it.
    auto properties2 = (PFN_vkGetPhysicalDeviceProperties2)getInstanceProcAddr(instance,
                                                                             "vkGetPhysicalDeviceProperties2");
    bool driverProperties = false;
    for(auto& extension : extensions) {
      driverProperties |= !std::strcmp(extension.extensionName, "VK_KHR_driver_properties");
    }
    if(properties2 && driverProperties && application.apiVersion >= VK_API_VERSION_1_1 &&
       chosen.apiVersion >= VK_API_VERSION_1_1) {
      auto driver = made<VkPhysicalDeviceDriverProperties>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES);
      auto query = made<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
      query.pNext = &driver;
      properties2(physical, &query);
      readsApart = driver.driverID != VK_DRIVER_ID_QUALCOMM_PROPRIETARY;
    }
    if((!readsInOrder && !readsApart) || fast) reads = false;
    float priority = 1.0f;
    auto queueInfo = made<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
    queueInfo.queueFamilyIndex = family, queueInfo.queueCount = 1, queueInfo.pQueuePriorities = &priority;
    auto deviceInfo = made<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    deviceInfo.queueCreateInfoCount = 1, deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = deviceExtensions.size();
    deviceInfo.ppEnabledExtensionNames = deviceExtensions.data();
    deviceInfo.pEnabledFeatures = &wanted;
    if(readsInOrder) deviceInfo.pNext = &ordered;
    if(vk.vkCreateDevice(physical, &deviceInfo, nullptr, &device) != VK_SUCCESS) {
      return error = "no Vulkan device", false;
    }
    #define F(name) vk.name = (PFN_##name)vk.vkGetDeviceProcAddr(device, #name); \
      if(!vk.name) return error = "the Vulkan driver lacks " #name, false;
    PSP_VULKAN_DEVICE(F)
    #undef F
    if(canPresent) {
      #define F(name) vk.name = (PFN_##name)vk.vkGetDeviceProcAddr(device, #name); canPresent = canPresent && vk.name;
      PSP_VULKAN_SWAPCHAIN(F)
      #undef F
    }
    vk.vkGetDeviceQueue(device, family, 0, &queue);
    #if defined(__ANDROID__) && defined(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME)
    displayTimingActive = displayTimingActive && canPresent;
    __android_log_print(ANDROID_LOG_INFO, "PhobosCore",
      "PSP Vulkan: VK_GOOGLE_display_timing=%s displayTimingTimestamp=%s",
      displayTimingEnabled ? "enabled" : "disabled",
      displayTimingActive ? "active" : "inactive");
    #endif

    //(the render passes: the reads family with shader blending's input attachment (and rasterization order where the
    //GPU has it), the no-reads family without; each with load ops LOAD or DONT_CARE (store is STORE throughout))
    orderedPass = readsInOrder;
    for(u32 reads = 0; reads < 2; reads++) {
      for(u32 colorDontCare = 0; colorDontCare < 2; colorDontCare++) {
        for(u32 depthDontCare = 0; depthDontCare < 2; depthDontCare++) {
          for(u32 stencilStore = 0; stencilStore < 2; stencilStore++) {
            if(!passFor(reads, colorDontCare, depthDontCare, stencilStore)) return error = "no render pass", false;
          }
        }
      }
    }
    for(u32 stencilStore = 0; stencilStore < 2; stencilStore++) {
      if(!depthPassFor(stencilStore)) return error = "no depth-only render pass", false;
    }

    VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                         VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    auto layoutInfo = made<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    layoutInfo.bindingCount = 1, layoutInfo.pBindings = &binding;
    if(vk.vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &setLayout) != VK_SUCCESS) {
      return error = "no descriptor set layout", false;
    }
    //(set 1: a target's colors for shader blending, and the palettes for textures of palette indices)
    VkDescriptorSetLayoutBinding frameBindings[2] = {
      {0, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
      {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    layoutInfo.bindingCount = 2, layoutInfo.pBindings = frameBindings;
    if(vk.vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &frameLayout) != VK_SUCCESS) {
      return error = "no descriptor set layout", false;
    }
    layoutInfo.bindingCount = 1;
    VkDescriptorSetLayoutBinding transformBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT,
                                                  nullptr};
    layoutInfo.pBindings = &transformBinding;
    if(vk.vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &transformLayout) != VK_SUCCESS) {
      return error = "no descriptor set layout", false;
    }
    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GPU::Push)};
    VkDescriptorSetLayout drawSets[3] = {setLayout, frameLayout, transformLayout};
    auto pipelineLayoutInfo = made<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    pipelineLayoutInfo.setLayoutCount = 3, pipelineLayoutInfo.pSetLayouts = drawSets;
    pipelineLayoutInfo.pushConstantRangeCount = 1, pipelineLayoutInfo.pPushConstantRanges = &range;
    if(vk.vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &pipelineLayout) != VK_SUCCESS) {
      return error = "no pipeline layout", false;
    }
    pipelineLayoutInfo.setLayoutCount = 1, pipelineLayoutInfo.pSetLayouts = &setLayout;  //(copies' and presenting's)
    VkDescriptorPoolSize poolSizes[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8192 + 1024},
                                         {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1024},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, Slots}};
    auto poolInfo = made<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.maxSets = 8192 + 1024 + Slots, poolInfo.poolSizeCount = 3, poolInfo.pPoolSizes = poolSizes;
    if(vk.vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptorPool) != VK_SUCCESS) {
      return error = "no descriptor pool", false;
    }
    //(texelFetch ignores the filter and the address mode, so the GE's own paths are as they were; fast mode's above 1x
    //samples a whole picture with this sampler (draw.frag's FASTFILTER), the GPU's linear filter, the shader holding
    //or wrapping the coordinates itself, so the address mode only ever has the four's own taps. The stencil's R8_UINT
    //picture takes stencilSampler, which an integer format's valid usage requires unfiltered.)
    auto samplerInfo = made<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
    samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW =
      VK_SAMPLER_ADDRESS_MODE_REPEAT;
    if(vk.vkCreateSampler(device, &samplerInfo, nullptr, &sampler) != VK_SUCCESS) return error = "no sampler", false;
    //(the stencil's picture is R8_UINT, which Vulkan's valid usage forbids any filter on (even where texelFetch ignores
    //it): its own sampler, nearest and held, as an integer image's must be)
    samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if(vk.vkCreateSampler(device, &samplerInfo, nullptr, &stencilSampler) != VK_SUCCESS) {
      return error = "no stencil sampler", false;
    }
    if(!make(paletteImage, 512, PaletteRows, VK_FORMAT_R8G8B8A8_UNORM,
             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) {
      return error = "no palettes' picture", false;
    }
    for(u32 row = PaletteRows - 1; row >= 1; row--) freePalettes.push_back(row);
    palettes = true;

    VkPushConstantRange copyRange{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(CopyPush)};
    pipelineLayoutInfo.pPushConstantRanges = &copyRange;
    if(vk.vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &copyLayout) != VK_SUCCESS) {
      return error = "no pipeline layout", false;
    }
    VkPushConstantRange presentRange{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4 * sizeof(f32)};  //(present.frag's)
    pipelineLayoutInfo.pPushConstantRanges = &presentRange;
    if(vk.vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &presentLayout) != VK_SUCCESS) {
      return error = "no pipeline layout", false;
    }

    struct Code { const u32* words; size_t size; };
    Code vertexCode{GPUShaders::vertexSPIRV, sizeof(GPUShaders::vertexSPIRV)};
    Code fragmentCode = dualSource ? Code{GPUShaders::fragmentSPIRV, sizeof(GPUShaders::fragmentSPIRV)}
                                   : Code{GPUShaders::fragmentSingleSPIRV, sizeof(GPUShaders::fragmentSingleSPIRV)};
    Code fragmentDepthCode = dualSource
      ? Code{GPUShaders::fragmentDepthSPIRV, sizeof(GPUShaders::fragmentDepthSPIRV)}
      : Code{GPUShaders::fragmentSingleDepthSPIRV, sizeof(GPUShaders::fragmentSingleDepthSPIRV)};
    Code fragmentNoReadsCode = dualSource
      ? Code{GPUShaders::fragmentNoReadsSPIRV, sizeof(GPUShaders::fragmentNoReadsSPIRV)}
      : Code{GPUShaders::fragmentSingleNoReadsSPIRV, sizeof(GPUShaders::fragmentSingleNoReadsSPIRV)};
    Code fragmentNoReadsDepthCode = dualSource
      ? Code{GPUShaders::fragmentDepthNoReadsSPIRV, sizeof(GPUShaders::fragmentDepthNoReadsSPIRV)}
      : Code{GPUShaders::fragmentSingleDepthNoReadsSPIRV,
             sizeof(GPUShaders::fragmentSingleDepthNoReadsSPIRV)};
    auto undeclared = GPU::undeclared(fragmentDepthCode.words, fragmentDepthCode.size);
    if(undeclared.empty()) return error = "the shaders weren't taken", false;
    Code fragmentUndeclaredCode{undeclared.data(), undeclared.size() * 4};
    auto undeclaredNoReads = GPU::undeclared(fragmentNoReadsDepthCode.words, fragmentNoReadsDepthCode.size);
    if(undeclaredNoReads.empty()) return error = "the shaders weren't taken", false;
    Code fragmentNoReadsUndeclaredCode{undeclaredNoReads.data(), undeclaredNoReads.size() * 4};
    Code copyVertexCode{GPUShaders::copyVertexSPIRV, sizeof(GPUShaders::copyVertexSPIRV)};
    Code copyFragmentCode{GPUShaders::copyFragmentSPIRV, sizeof(GPUShaders::copyFragmentSPIRV)};
    Code copyAlphaCode{GPUShaders::copyAlphaSPIRV, sizeof(GPUShaders::copyAlphaSPIRV)};
    Code presentCode{GPUShaders::presentSPIRV, sizeof(GPUShaders::presentSPIRV)};
    for(auto [code, module] : {std::pair{vertexCode, &vertexModule}, std::pair{fragmentCode, &fragmentModule},
                               std::pair{fragmentDepthCode, &fragmentDepthModule},
                               std::pair{fragmentUndeclaredCode, &fragmentUndeclaredModule},
                               std::pair{fragmentNoReadsCode, &fragmentNoReadsModule},
                               std::pair{fragmentNoReadsDepthCode, &fragmentNoReadsDepthModule},
                               std::pair{fragmentNoReadsUndeclaredCode, &fragmentNoReadsUndeclaredModule},
                               std::pair{copyVertexCode, &copyVertexModule},
                               std::pair{copyFragmentCode, &copyFragmentModule},
                               std::pair{copyAlphaCode, &copyAlphaModule},
                               std::pair{presentCode, &presentModule}}) {
      auto moduleInfo = made<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
      moduleInfo.codeSize = code.size, moduleInfo.pCode = code.words;
      if(vk.vkCreateShaderModule(device, &moduleInfo, nullptr, module) != VK_SUCCESS) {
        return error = "the shaders weren't taken", false;
      }
    }
    //(fast mode's transform.vert: one the driver won't take leaves the GE to transform 3D, as in the accurate mode)
    if(fast) {
      auto moduleInfo = made<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
      moduleInfo.codeSize = sizeof(GPUShaders::transformSPIRV), moduleInfo.pCode = GPUShaders::transformSPIRV;
      if(vk.vkCreateShaderModule(device, &moduleInfo, nullptr, &transformModule) != VK_SUCCESS) {
        transformModule = VK_NULL_HANDLE;
      }
      transforms = transformModule != VK_NULL_HANDLE;
    }
    filter = fast;
    auto cacheInfo = made<VkPipelineCacheCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO);
    //(a session before's pipelines, where they're whole and this device's and driver's: Kept, and the driver's own
    //header)
    if(cached.size() > sizeof(Kept) + sizeof(VkPipelineCacheHeaderVersionOne)) {
      std::span<const u8> data{cached.data() + sizeof(Kept), cached.size() - sizeof(Kept)};
      Kept header, wanted = kept(data);
      VkPipelineCacheHeaderVersionOne driver;
      std::memcpy(&header, cached.data(), sizeof(header)), std::memcpy(&driver, data.data(), sizeof(driver));
      bool ours = !std::memcmp(&header, &wanted, sizeof(header)) && driver.headerSize >= sizeof(driver) &&
                  driver.headerSize <= data.size() && driver.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE;
      if(ours) cacheInfo.initialDataSize = data.size(), cacheInfo.pInitialData = data.data();
    }
    if(vk.vkCreatePipelineCache(device, &cacheInfo, nullptr, &pipelineCache) != VK_SUCCESS) {
      //(a driver refusing the data rather than leaving it out: a cache of none)
      cacheInfo.initialDataSize = 0, cacheInfo.pInitialData = nullptr;
      if(vk.vkCreatePipelineCache(device, &cacheInfo, nullptr, &pipelineCache) != VK_SUCCESS) {
        pipelineCache = VK_NULL_HANDLE;
      }
    }
    for(u32 mode = 0; mode < 3; mode++) {
      if(!(copyPipelines[mode] = makeCopyPipeline(mode))) return error = "the copy pipelines weren't made", false;
    }
    if(!(alphaPipeline = makeCopyPipeline(0, copyAlphaModule, copyLayout, 4))) {
      return error = "the copy pipelines weren't made", false;
    }
    copyExportPipeline = exportPipeline(GPUShaders::copyExportSPIRV, sizeof(GPUShaders::copyExportSPIRV),
                                        copyExportModule, copyLayout);
    stencilExport = copyExportPipeline;
    moves = makeMoves();
    moveExport = moveExportPipeline != VK_NULL_HANDLE;
    depthMoves = moves && moveDepthPipeline;
    auto commandPoolInfo = made<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    commandPoolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    commandPoolInfo.queueFamilyIndex = family;
    if(vk.vkCreateCommandPool(device, &commandPoolInfo, nullptr, &commandPool) != VK_SUCCESS) {
      return error = "no command pool", false;
    }
    const char* stats = std::getenv("PHOBOS_GPU_STATS");
    stamping = stats && *stats;
    timing = stamping && std::string_view(stats) == "time";
    drawTiming = stamping && std::string_view(stats) == "draws";
    recordDraws = drawTiming;
    {
      const char* vkStatsSetting = std::getenv("PHOBOS_PSP_VK_STATS");
      vkStats = stamping || (vkStatsSetting && vkStatsSetting[0] && vkStatsSetting[0] != '0');
      if(vkStats) {
        vkStatsWindowStart = std::chrono::steady_clock::now();
        vkPrevRecording = recording, vkPrevSubmitting = submitting, vkPrevWaiting = waiting;
      }
    }
    if(recordDraws) drawRecords.reserve(200000);
    poolStamps = timing || drawTiming;  //(either needs the timestamp pool; only "time" makes the kinds' ms real)
    if(timing && !(chosen.limits.timestampPeriod > 0)) {  //(no timestamps' period: the times would be nonsense)
      std::fprintf(stderr, "PHOBOS_GPU_STATS=time: this device reports no timestamp period; timing is off\n");
      timing = false;
    }
    for(auto& slot : slots) {
      auto commandInfo = made<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
      commandInfo.commandPool = commandPool, commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      commandInfo.commandBufferCount = 1;
      if(vk.vkAllocateCommandBuffers(device, &commandInfo, &slot.commands) != VK_SUCCESS) {
        return error = "no command buffer", false;
      }
      if(poolStamps) {  //(a run's timestamps: off unless the environment asks, and no behaviour changes when on)
        auto queryInfo = made<VkQueryPoolCreateInfo>(VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO);
        queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP, queryInfo.queryCount = MaxStamps;
        if(vk.vkCreateQueryPool(device, &queryInfo, nullptr, &slot.queries) != VK_SUCCESS) {
          if(stamping) std::fprintf(stderr, "PHOBOS_GPU_STATS: no timestamp queries on this device; the breakdown is off\n");
          stamping = false;
        }
      }
      auto fenceInfo = made<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
      if(vk.vkCreateFence(device, &fenceInfo, nullptr, &slot.fence) != VK_SUCCESS) return error = "no fence", false;
      auto setInfo = made<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
      setInfo.descriptorPool = descriptorPool, setInfo.descriptorSetCount = 1, setInfo.pSetLayouts = &transformLayout;
      if(vk.vkAllocateDescriptorSets(device, &setInfo, &slot.transforms) != VK_SUCCESS) {
        return error = "no descriptor set", false;
      }
      auto semaphoreInfo = made<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
      if(canPresent && vk.vkCreateSemaphore(device, &semaphoreInfo, nullptr, &slot.acquired) != VK_SUCCESS) {
        slot.acquired = VK_NULL_HANDLE, canPresent = false;
      }
    }
    if(!poolStamps) drawTiming = false, recordDraws = false;  //(no timestamps' pool or no period: no per-draw times)
    depthAlone = depthAloneProbe();
    if(lost) return error = "the device was lost", false;
    stencilAlone = stencilAloneProbe();
    if(lost) return error = "the device was lost", false;
    //the blank texture, texture 0
    u32 blank = 0;
    nextId = 0;
    makeTexture(1, 1, &blank, {});
    if(!textureImages.count(0)) return error = "no texture", false;
    return true;
  }

  //Whether a copy between two images of the depth format, of their depth alone, leaves the stencil of the one copied
  //into (Backend::depthAlone), as Command::Depth's copies are made: three pictures of a frame buffer's kind, 128x64,
  //their depths and stencils patterns of their own from a buffer (not cleared ones, which a driver may copy apart;
  //the depths no whole steps of either format, which a copy keeps bit for bit), the first's depth copied into the
  //second whole and into the third as a part, 45x27 from (5, 3) to (37, 9) (a run's sort of place: no tile's or
  //block's), both read back: the depth taken inside the part, every other depth and every stencil as it was.
  //MoltenVK's copy takes the stencil too (Metal copies a depth and stencil picture whole), and so does lavapipe's (its
  //depth and stencil kept together); any failure on the way says no. One the GPU doesn't finish loses the device as
  //wait() does, the fence, the commands and the pictures left as they are; a device lost on the way lets its pictures
  //and buffers go.
  auto depthAloneProbe() -> bool {
    constexpr u32 Wide = 128, Tall = 64, Pixels = Wide * Tall, PartWide = 45, PartTall = 27;
    constexpr u32 FromX = 5, FromY = 3, IntoX = 37, IntoY = 9;
    constexpr auto Source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    constexpr auto Destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    constexpr auto Usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                           VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    constexpr VkImageAspectFlags Depth = VK_IMAGE_ASPECT_DEPTH_BIT, Stencil = VK_IMAGE_ASPECT_STENCIL_BIT;
    constexpr VkImageAspectFlags Both = Depth | Stencil;
    //(each buffer two pictures' depths, then their stencils; picture p's depth at pixel n, 31 bits of a fraction as a
    //float, or 24 as the 24-bit format's; the stencil of the two copied into, the first's every bit apart)
    bool floats = depthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT;
    u32 kept = floats ? ~0u : 0xff'ffffu;
    auto depth = [&](u32 p, u32 n) -> u32 {
      u32 bits = (n * 2 + p + 1) * 0x9e37'79b9u;
      if(!floats) return bits >> 8;
      f32 value = f32(bits >> 1) * (1.0f / 2147483648.0f);
      std::memcpy(&bits, &value, 4);
      return bits;
    };
    auto stencil = [](u32 n) { return u8(n * 37 + (n >> 7) * 11 + 0x22); };
    Image from, whole, part;
    Buffer upload, read;
    auto& slot = slots[0];
    bool recorded = make(from, Wide, Tall, depthFormat, Usage, Both) &&
                    make(whole, Wide, Tall, depthFormat, Usage, Both) &&
                    make(part, Wide, Tall, depthFormat, Usage, Both) &&
                    make(upload, Pixels * 10, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false) &&
                    make(read, Pixels * 10, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    if(recorded) {
      for(u32 n = 0; n < Pixels; n++) {
        u32 first = depth(0, n), second = depth(1, n);
        std::memcpy(upload.mapped + n * 4, &first, 4), std::memcpy(upload.mapped + (Pixels + n) * 4, &second, 4);
        upload.mapped[Pixels * 8 + n] = stencil(n) ^ 0xff, upload.mapped[Pixels * 9 + n] = stencil(n);
      }
      auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
      begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      VkCommandBuffer commands = slot.commands;
      recorded = vk.vkBeginCommandBuffer(commands, &begin) == VK_SUCCESS;
      if(recorded) {
        VkBufferImageCopy first[2] = {{0, 0, 0, {Depth, 0, 0, 1}, {0, 0, 0}, {Wide, Tall, 1}},
                                      {Pixels * 8, 0, 0, {Stencil, 0, 0, 1}, {0, 0, 0}, {Wide, Tall, 1}}};
        VkBufferImageCopy second[2] = {{Pixels * 4, 0, 0, {Depth, 0, 0, 1}, {0, 0, 0}, {Wide, Tall, 1}},
                                       {Pixels * 9, 0, 0, {Stencil, 0, 0, 1}, {0, 0, 0}, {Wide, Tall, 1}}};
        for(VkImage image : {from.image, whole.image, part.image}) {
          transition(commands, image, Both, VK_IMAGE_LAYOUT_UNDEFINED, Destination);
        }
        vk.vkCmdCopyBufferToImage(commands, upload.buffer, from.image, Destination, 2, first);
        vk.vkCmdCopyBufferToImage(commands, upload.buffer, whole.image, Destination, 2, second);
        vk.vkCmdCopyBufferToImage(commands, upload.buffer, part.image, Destination, 2, second);
        transition(commands, from.image, Both, Destination, Source);
        transition(commands, whole.image, Both, Destination, Destination);
        transition(commands, part.image, Both, Destination, Destination);
        VkImageCopy all{{Depth, 0, 0, 1}, {0, 0, 0}, {Depth, 0, 0, 1}, {0, 0, 0}, {Wide, Tall, 1}};
        VkImageCopy some{{Depth, 0, 0, 1}, {FromX, FromY, 0}, {Depth, 0, 0, 1}, {IntoX, IntoY, 0},
                         {PartWide, PartTall, 1}};
        vk.vkCmdCopyImage(commands, from.image, Source, whole.image, Destination, 1, &all);
        vk.vkCmdCopyImage(commands, from.image, Source, part.image, Destination, 1, &some);
        transition(commands, whole.image, Both, Destination, Source);
        transition(commands, part.image, Both, Destination, Source);
        vk.vkCmdCopyImageToBuffer(commands, whole.image, Source, read.buffer, 2, first);
        vk.vkCmdCopyImageToBuffer(commands, part.image, Source, read.buffer, 2, second);
        auto done = made<VkBufferMemoryBarrier>(VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER);
        done.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, done.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        done.srcQueueFamilyIndex = done.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        done.buffer = read.buffer, done.size = VK_WHOLE_SIZE;
        vk.vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr,
                                1, &done, 0, nullptr);
        recorded = vk.vkEndCommandBuffer(commands) == VK_SUCCESS;
      }
    }
    bool alone = false;
    if(recorded) {
      auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
      submit.commandBufferCount = 1, submit.pCommandBuffers = &slot.commands;
      if(vk.vkQueueSubmit(queue, 1, &submit, slot.fence) == VK_SUCCESS) {
        VkResult waited = vk.vkWaitForFences(device, 1, &slot.fence, VK_TRUE, Timeout);
        if(waited == VK_TIMEOUT) return lost = timedOut = true, false;
        if(waited != VK_SUCCESS) {
          destroy(from), destroy(whole), destroy(part), release(upload), release(read);
          return lost = true, false;
        }
        vk.vkResetFences(device, 1, &slot.fence);
        if(!read.coherent) {
          auto range = made<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
          range.memory = read.memory, range.size = VK_WHOLE_SIZE;
          vk.vkInvalidateMappedMemoryRanges(device, 1, &range);
        }
        alone = true;
        for(u32 n = 0; n < Pixels; n++) {
          u32 x = n % Wide, y = n / Wide, wholeDepth, partDepth;
          bool inside = x - IntoX < PartWide && y - IntoY < PartTall;  //(unsigned: below wraps past)
          u32 taken = inside ? depth(0, (y - IntoY + FromY) * Wide + x - IntoX + FromX) : depth(1, n);
          std::memcpy(&wholeDepth, read.mapped + n * 4, 4), std::memcpy(&partDepth, read.mapped + (Pixels + n) * 4, 4);
          alone = alone && !((wholeDepth ^ depth(0, n)) & kept) && !((partDepth ^ taken) & kept) &&
                  read.mapped[Pixels * 8 + n] == stencil(n) && read.mapped[Pixels * 9 + n] == stencil(n);
        }
      }
    }
    vk.vkResetCommandBuffer(slot.commands, 0);
    destroy(from), destroy(whole), destroy(part), release(upload), release(read);
    return alone;
  }

  //Whether a copy between two images of the depth format, of their stencil alone, leaves the depth of the one copied
  //into: as depthAloneProbe() for the stencil aspect, a partial copy of its own, every depth bit and every stencil
  //outside the part as it was (Command::Move's direct stencil copy).
  auto stencilAloneProbe() -> bool {
    constexpr u32 Wide = 64, Tall = 32, Pixels = Wide * Tall, PartWide = 29, PartTall = 17;
    constexpr u32 FromX = 3, FromY = 5, IntoX = 21, IntoY = 7;
    constexpr auto Source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    constexpr auto Destination = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    constexpr auto Usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                           VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    constexpr VkImageAspectFlags Depth = VK_IMAGE_ASPECT_DEPTH_BIT, Stencil = VK_IMAGE_ASPECT_STENCIL_BIT;
    constexpr VkImageAspectFlags Both = Depth | Stencil;
    bool floats = depthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT;
    u32 keptMask = floats ? ~0u : 0xff'ffffu;
    auto depth = [&](u32 n) -> u32 {
      u32 bits = (n * 4u + 7u) * 0x85eb'ca6bu;
      if(!floats) return bits >> 8;
      f32 value = f32(bits >> 3) * (1.0f / 536870912.0f);
      std::memcpy(&bits, &value, 4);
      return bits;
    };
    auto stencil = [](u32 n) { return u8(n * 53 + (n >> 6) * 7 + 0x5a); };
    Image from, into;
    Buffer upload, read;
    auto& slot = slots[0];
    bool recorded = make(from, Wide, Tall, depthFormat, Usage, Both) &&
                    make(into, Wide, Tall, depthFormat, Usage, Both) &&
                    make(upload, Pixels * 10, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false) &&
                    make(read, Pixels * 10, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    if(recorded) {
      for(u32 n = 0; n < Pixels; n++) {
        u32 d0 = depth(n), d1 = depth(n + 777);
        std::memcpy(upload.mapped + n * 4, &d0, 4);
        std::memcpy(upload.mapped + (Pixels + n) * 4, &d1, 4);
        upload.mapped[Pixels * 8 + n] = stencil(n);
        upload.mapped[Pixels * 9 + n] = stencil(n + 999);
      }
      auto begin = made<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
      begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      VkCommandBuffer commands = slot.commands;
      recorded = vk.vkBeginCommandBuffer(commands, &begin) == VK_SUCCESS;
      if(recorded) {
        VkBufferImageCopy srcCopies[2] = {{0, 0, 0, {Depth, 0, 0, 1}, {0, 0, 0}, {Wide, Tall, 1}},
                                          {Pixels * 8, 0, 0, {Stencil, 0, 0, 1}, {0, 0, 0}, {Wide, Tall, 1}}};
        VkBufferImageCopy dstCopies[2] = {{Pixels * 4, 0, 0, {Depth, 0, 0, 1}, {0, 0, 0}, {Wide, Tall, 1}},
                                          {Pixels * 9, 0, 0, {Stencil, 0, 0, 1}, {0, 0, 0}, {Wide, Tall, 1}}};
        for(VkImage image : {from.image, into.image}) {
          transition(commands, image, Both, VK_IMAGE_LAYOUT_UNDEFINED, Destination);
        }
        vk.vkCmdCopyBufferToImage(commands, upload.buffer, from.image, Destination, 2, srcCopies);
        vk.vkCmdCopyBufferToImage(commands, upload.buffer, into.image, Destination, 2, dstCopies);
        transition(commands, from.image, Both, Destination, Source);
        transition(commands, into.image, Both, Destination, Destination);
        VkImageCopy some{{Stencil, 0, 0, 1}, {FromX, FromY, 0}, {Stencil, 0, 0, 1}, {IntoX, IntoY, 0},
                         {PartWide, PartTall, 1}};
        vk.vkCmdCopyImage(commands, from.image, Source, into.image, Destination, 1, &some);
        transition(commands, into.image, Both, Destination, Source);
        vk.vkCmdCopyImageToBuffer(commands, into.image, Source, read.buffer, 2, dstCopies);
        auto done = made<VkBufferMemoryBarrier>(VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER);
        done.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, done.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        done.srcQueueFamilyIndex = done.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        done.buffer = read.buffer, done.size = VK_WHOLE_SIZE;
        vk.vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0,
                                nullptr, 1, &done, 0, nullptr);
        recorded = vk.vkEndCommandBuffer(commands) == VK_SUCCESS;
      }
    }
    bool alone = false;
    if(recorded) {
      auto submit = made<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
      submit.commandBufferCount = 1, submit.pCommandBuffers = &slot.commands;
      if(vk.vkQueueSubmit(queue, 1, &submit, slot.fence) == VK_SUCCESS) {
        VkResult waited = vk.vkWaitForFences(device, 1, &slot.fence, VK_TRUE, Timeout);
        if(waited == VK_TIMEOUT) return lost = timedOut = true, false;
        if(waited != VK_SUCCESS) {
          destroy(from), destroy(into), release(upload), release(read);
          return lost = true, false;
        }
        vk.vkResetFences(device, 1, &slot.fence);
        if(!read.coherent) {
          auto range = made<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
          range.memory = read.memory, range.size = VK_WHOLE_SIZE;
          vk.vkInvalidateMappedMemoryRanges(device, 1, &range);
        }
        alone = true;
        for(u32 n = 0; n < Pixels; n++) {
          u32 x = n % Wide, y = n / Wide, got;
          bool inside = x - IntoX < PartWide && y - IntoY < PartTall;
          u32 wanted = inside ? stencil((y - IntoY + FromY) * Wide + x - IntoX + FromX) : stencil(n + 999);
          std::memcpy(&got, read.mapped + (Pixels + n) * 4, 4);
          alone = alone && read.mapped[Pixels * 9 + n] == wanted &&
                  ((got ^ depth(n + 777)) & keptMask) == 0;
        }
      }
    }
    vk.vkResetCommandBuffer(slot.commands, 0);
    destroy(from), destroy(into), release(upload), release(read);
    return alone;
  }
};

auto GPU::vulkan(void* getInstanceProcAddr, std::string& error, bool fast, const std::vector<u8>& cached)
  -> std::unique_ptr<GPU> {
  auto backend = std::make_unique<VulkanBackend>();
  if(!backend->create((PFN_vkGetInstanceProcAddr)getInstanceProcAddr, error, fast, cached)) return {};
  auto gpu = std::make_unique<GPU>(std::move(backend));
  gpu->fast = fast;
  return gpu;
}

//(each instruction's first word gives its length and opcode: OpExecutionMode is 16, its mode DepthLess 15; none
//where the words don't make whole instructions)
auto GPU::undeclared(const u32* words, size_t size) -> std::vector<u32> {
  size_t count = size / 4;
  if(count < 5) return {};
  std::vector<u32> kept(words, words + 5);
  for(size_t n = 5; n < count;) {
    u32 length = words[n] >> 16, opcode = words[n] & 0xffff;
    if(!length || n + length > count) return {};
    if(!(opcode == 16 && length >= 3 && words[n + 2] == 15)) kept.insert(kept.end(), words + n, words + n + length);
    n += length;
  }
  return kept;
}

auto GPU::blendFor(const Pipeline& k) -> Pipeline {
  Pipeline b = k;
  if(!(k.colorMask & 15)) {
    for(u8* f : {&b.sourceFactor, &b.destinationFactor}) {
      if(*f == Source1Color || *f == OneMinusSource1Color) *f = Zero;
    }
    b.blend = 0;
  }
  return b;
}
