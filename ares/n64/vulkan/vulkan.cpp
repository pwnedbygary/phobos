#include <n64/n64.hpp>
#include <chrono>

// [Phobos] Clamp RDP Scissor to VI policy (pure header; also host-tested).
#include "../rdp/scissor_clamp.hpp"

// Gated by the Phobos "N64 Debug Logging" toggle (defined in PhobosRunner.cpp).
namespace ares {
auto n64DebugLoggingEnabled() -> bool;
}

namespace ares::Nintendo64 {

static inline auto n64NowNs() -> u64 {
  return (u64)std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}

Vulkan vulkan;

auto n64MarkGpuWorkPending() -> void {
  vulkan.rdpWorkPending.store(true, std::memory_order_release);
}

std::vector<uint8_t> Vulkan::pipelineCacheData;
string Vulkan::pipelineCachePath;
std::atomic<int> Vulkan::pipelineFailureCount{0};
string Vulkan::gpuDeviceName;
std::atomic<bool> Vulkan::skipCachePersist{false};
std::atomic<bool> Vulkan::discardPipelineCache{false};

struct LoggingInterface : Util::LoggingInterface {
  auto log(const char* tag, const char* fmt, va_list va) -> bool {
    char buffer[8192];
    vsnprintf(buffer, sizeof(buffer), fmt, va);

    // Count unique pipeline creation failures for the Turnip suggestion
    // dialog in the Android UI.
    if (strstr(buffer, "Failed to create") && strstr(buffer, "blacklisted")) {
      Vulkan::pipelineFailureCount.fetch_add(1, std::memory_order_relaxed);
    }

    // Rate-limit the repetitive "flush render state / dispatch will be dropped"
    // spam that floods logcat when the GPU driver can't compile compute shaders.
    // These fire at ~120/sec and cause measurable performance overhead. (It was
    // disabled on 2026-08-15 for the Rogue Squadron menu investigation, which
    // has since concluded; the first message of each 5 s window still logs.)
    if (strstr(buffer, "flush render state") || strstr(buffer, "dispatch will be dropped")) {
      s64 now = std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch()).count();
      s64 last = lastFlushErrorMs.load(std::memory_order_relaxed);
      if (now - last < 5000) return true; // suppress for 5 seconds
      // Logged from several threads; one of them wins the window.
      if (!lastFlushErrorMs.compare_exchange_strong(last, now, std::memory_order_relaxed)) return true;
    }

    // Suppress "Thread does not exist in thread manager or is not the main
    // thread." entirely. parallel-RDP's get_current_thread_index() logs this
    // whenever ANY thread not registered with its internal thread manager
    // touches the RDP — here that is the ares emulation thread and the ares
    // screen thread, every frame. It falls back to index 0 safely, so the
    // message is expected noise with no diagnostic value, and at ~120/sec it
    // is pure logcat flooding + wasted logd calls. (We must NOT "fix" it by
    // registering those threads as index 0: that would make parallel-RDP
    // treat distinct threads as one and skip required synchronization.)
    if (strstr(buffer, "Thread does not exist in thread manager")) return true;

    __android_log_print(ANDROID_LOG_ERROR, "Granite", "%s", buffer);
    return true;
  }

  std::atomic<s64> lastFlushErrorMs{-5000};
} loggingInterface;

static auto n64NormalizeUpscale(u32 factor) -> u32 {
  if(factor >= 8) return 8;
  if(factor >= 4) return 4;
  if(factor >= 2) return 2;
  return 1;
}

static auto n64CommandProcessorFlags(u32 internalUpscale) -> ::RDP::CommandProcessorFlags {
  ::RDP::CommandProcessorFlags flags = ::RDP::COMMAND_PROCESSOR_FLAG_HOST_VISIBLE_HIDDEN_RDRAM_BIT;
  switch(n64NormalizeUpscale(internalUpscale)) {
  case 2: flags |= ::RDP::COMMAND_PROCESSOR_FLAG_UPSCALING_2X_BIT; break;
  case 4: flags |= ::RDP::COMMAND_PROCESSOR_FLAG_UPSCALING_4X_BIT; break;
  case 8: flags |= ::RDP::COMMAND_PROCESSOR_FLAG_UPSCALING_8X_BIT; break;
  }
  if(n64NormalizeUpscale(internalUpscale) > 1) {
    flags |= ::RDP::COMMAND_PROCESSOR_FLAG_SUPER_SAMPLED_DITHER_BIT;
    //rasky: this is explicitly disabled because we want to make sure we don't
    // read back the super sampled version, as it can cause artifacts. We want
    // parallelRDP to also produce a 1x render to use for readbacks.
    //flags |= ::RDP::COMMAND_PROCESSOR_FLAG_SUPER_SAMPLED_READ_BACK_BIT;
  }
  return flags;
}

struct Vulkan::Implementation {
  Implementation(u8* data, u32 size, const uint8_t* cacheData = nullptr, u32 cacheSize = 0);
  ~Implementation();
  auto createProcessor(u32 internalUpscale) -> bool;

  ::Vulkan::Context context;
  ::Vulkan::Device device;
  ::RDP::CommandProcessor* processor = nullptr;
  atomic<const char*> crash_error = nullptr;
  u8* rdramData = nullptr;
  u32 rdramSize = 0;

  struct Validation : public ::RDP::ValidationInterface {
    Implementation& self;
    Validation(Implementation& i) : self(i) {}
    void report_rdp_crash(::RDP::ValidationError err, const char *msg) override {
      // NON-FATAL: log and continue. parallel-RDP already skips the offending
      // operation (e.g. a 4bpp tile upload) and returns. If we set crash_error
      // here, ares' RDP::render() sees it and calls RDP::crash(), which sets
      // command.crashed/pipeBusy/bufferBusy and permanently kills the RDP — the
      // game then waits forever on the dead RDP → frozen screen at 60fps with
      // identical frames (Conker's BFD pub menu, save-state restores, any 4bpp
      // texture). On real hardware these are rare/fatal, but for a general
      // emulator skip-and-continue is far better than a hard freeze.
      __android_log_print(ANDROID_LOG_WARN, "PhobosVulkan",
                          "RDP validation (%d) non-fatal: %s", (int)err, msg);
    }
  } validator{*this};

  //commands are u64 words, but the backend uses u32 swapped words.
  //size and offset are in u64 words.
  u32 buffer[0x10000] = {};
  u32 queueSize = 0;
  u32 queueOffset = 0;

  struct ScanoutSlot {
    ::RDP::VIScanoutBuffer frame;
    bool inUse = false;
  };
  static constexpr u32 ScanoutSlotCount = 3;
  ScanoutSlot scanout[ScanoutSlotCount];
  u32 scanoutLatest = 0;
  std::mutex lock;
  std::condition_variable condition;
  u32 scanoutCount = 0;
  u32 endCount = 0;
};

static auto waitScanoutSlots(Vulkan::Implementation* implementation, u64 timeoutNs) -> bool {
  if(!implementation) return true;
  const u64 deadline = n64NowNs() + timeoutNs;
  for(auto& slot : implementation->scanout) {
    if(!slot.frame.fence) continue;
    const u64 now = n64NowNs();
    if(now >= deadline) return false;
    if(!slot.frame.fence->wait_timeout(deadline - now)) return false;
  }
  return true;
}

// rdram.hidden.data either points into the current CommandProcessor's hidden
// RDRAM buffer (owned by the processor) or into a standalone fallback buffer
// (malloc/calloc) used when Vulkan is disabled or a processor could not be
// created. Detach it before deleting/replacing the implementation: clear the
// pointer without freeing when the processor owns it, otherwise free the
// fallback exactly once.
static auto releaseHiddenRdram(Vulkan::Implementation* implementation) -> void {
  if(!rdram.hidden.data) return;
  if(implementation && implementation->processor &&
     rdram.hidden.data == (u8*)implementation->processor->begin_read_hidden_rdram()) {
    rdram.hidden.data = nullptr;
    return;
  }
  free(rdram.hidden.data);
  rdram.hidden.data = nullptr;
}

auto Vulkan::load(Node::Object object) -> bool {
  std::lock_guard<std::recursive_mutex> presentLock(scanoutPresentMutex);
  std::lock_guard<std::recursive_mutex> lock(mutex);
  rdpWorkPending.store(false, std::memory_order_relaxed);
  rdpPendingTimeline.store(0, std::memory_order_relaxed);
  rdpPendingEpoch.store(0, std::memory_order_relaxed);
  ::RDP::phobosClearGpuBusy();
  lastColorImageWidth = 0;
  __android_log_print(ANDROID_LOG_INFO, "PhobosVulkan", "Vulkan::load called, enable = %d", vulkan.enable);
  releaseHiddenRdram(implementation);
  if (vulkan.enable) {
    Util::set_thread_logging_interface(&loggingInterface);

    // If we're discarding the cache, the GPU is likely in a bad state.
    // Skip idle wait on the old implementation to avoid hanging the main thread.
    if (discardPipelineCache && implementation && implementation->processor) {
      implementation->processor->set_skip_idle_on_destroy(true);
    }
    delete implementation;
    implementation = nullptr;

    // During reset (System::power), discard both in-memory and on-disk
    // pipeline cache. Reusing stale cache across VkDevice instances
    // causes Turnip to produce broken GPU fences.
    if (discardPipelineCache) {
      pipelineCacheData.clear();
      discardPipelineCache = false;
    } else if (pipelineCacheData.empty() && pipelineCachePath.size() > 0) {
      auto disk = nall::file::read(pipelineCachePath);
      if (disk.size() > 0) {
        pipelineCacheData.assign(disk.data(), disk.data() + disk.size());
      }
    }
    // Inject saved pipeline cache BEFORE Implementation ctor so
    // device.init_frame_contexts() sees it during pipeline creation.
    std::vector<uint8_t> cacheCopy;
    cacheCopy.swap(pipelineCacheData);
    implementation = new Vulkan::Implementation(rdram.ram.data, rdram.ram.size, cacheCopy.data(), (u32)cacheCopy.size());
    if(!implementation->processor) {
      delete implementation;
      implementation = nullptr;
    }

    if (!implementation) {
      platform->status("Vulkan init failed: No RDP rendering support");
      vulkan.enable = false;
      rdram.hidden.data = (u8*)malloc(4_MiB); // Fallback allocation to prevent crash
      memset(rdram.hidden.data, 0, 4_MiB);
    } else {
      platform->status("Vulkan Enabled: using paraLLEl-RDP");
      rdram.hidden.data = (u8*)implementation->processor->begin_read_hidden_rdram();
    }
  } else {
    platform->status("Vulkan Disabled: No RDP rendering support");
    rdram.hidden.data = (u8*)malloc(4_MiB); // Fallback allocation to prevent crash
    memset(rdram.hidden.data, 0, 4_MiB);
  }

  return true;
}

auto Vulkan::unload() -> void {
  std::lock_guard<std::recursive_mutex> presentLock(scanoutPresentMutex);
  std::lock_guard<std::recursive_mutex> lock(mutex);
  rdpWorkPending.store(false, std::memory_order_relaxed);
  rdpPendingTimeline.store(0, std::memory_order_relaxed);
  rdpPendingEpoch.store(0, std::memory_order_relaxed);
  ::RDP::phobosClearGpuBusy();
  lastColorImageWidth = 0;

  // Before tearing down the VkDevice, try to drain any in-flight GPU work
  // with a BOUNDED wait. Destroying a device that still has pending
  // submissions (the skip_idle path) leaves orphaned timelines behind, and
  // the next device created in this process can then fail to signal its
  // fences — this is the "N64 reset never comes back" / "sometimes works,
  // sometimes doesn't" failure on Turnip. The scanout fence is the last
  // submission and is ordered after all RDP command-ring work, so its
  // signal means the GPU has caught up: the CommandProcessor destructor's
  // normal idle() teardown then completes cleanly and the next device
  // starts fresh. Only if it times out (GPU genuinely wedged) do we arm
  // skip_idle_on_destroy so teardown never blocks on a fence that will
  // not signal, and we skip the pipeline-cache readback (which would
  // implicitly wait for that same stuck work).
  bool gpuHealthy = waitScanoutSlots(implementation, 2'000'000'000ull);
  if (!gpuHealthy) {
    __android_log_print(ANDROID_LOG_WARN, "PhobosVulkan",
        "Vulkan: scanout fence timed out during unload (GPU stall). Forcing skip-idle teardown.");
  }
  if (!gpuHealthy && implementation && implementation->processor) {
    implementation->processor->set_skip_idle_on_destroy(true);
  }

  if (!discardPipelineCache && gpuHealthy && implementation && implementation->device.get_device() != VK_NULL_HANDLE) {
    size_t cacheSize = implementation->device.get_pipeline_cache_size();
    if (cacheSize > 0) {
      pipelineCacheData.resize(cacheSize);
      if (implementation->device.get_pipeline_cache_data(pipelineCacheData.data(), cacheSize)) {
        __android_log_print(ANDROID_LOG_INFO, "PhobosVulkan", "Pipeline cache saved (%zu bytes)", cacheSize);
        // Persist to disk for next app launch (alongside driver UUID
        // so we can detect driver changes and invalidate stale caches).
        if (pipelineCachePath.size() > 0 && !skipCachePersist) {
          nall::file::write(pipelineCachePath, pipelineCacheData);
          // Write UUID to sidecar so next load detects driver changes
          string uuidPath = {pipelineCachePath, ".uuid"};
          VkPhysicalDeviceProperties props;
          vkGetPhysicalDeviceProperties(implementation->device.get_physical_device(), &props);
          nall::file::write(uuidPath, {(u8*)props.pipelineCacheUUID, sizeof(props.pipelineCacheUUID)});
        }
      } else {
        pipelineCacheData.clear();
      }
    }
  } else {
    pipelineCacheData.clear();
  }
  releaseHiddenRdram(implementation);
  if (implementation) {
    delete implementation;
    implementation = nullptr;
  }
}

auto Vulkan::retireCompletedBusyBanksLocked() -> void {
  // Retire busy-mark generations whose GPU timeline has completed. Each
  // generation is sealed when its work is submitted, so completed frames stop
  // triggering drains while newer open/submitted work keeps its own marks.
  if(!implementation || !implementation->processor) return;
  const u32 banks = ::RDP::phobosGpuBusyBankCount();
  for(u32 bank = 0; bank < banks; bank++) {
    const u64 timeline = ::RDP::phobosGpuBusyBankTimeline(bank);
    if(timeline && implementation->processor->is_timeline_complete(timeline))
      ::RDP::phobosGpuBusyRetireBank(bank);
  }
  if(!::RDP::phobosGpuBusyAny()) {
    rdpPendingTimeline.store(0, std::memory_order_relaxed);
    rdpPendingEpoch.store(0, std::memory_order_relaxed);
    rdpWorkPending.store(false, std::memory_order_release);
    // A concurrent command-ring mark may have published a new generation
    // between the emptiness check and the flag clear; re-check so its
    // pending flag is never lost.
    if(::RDP::phobosGpuBusyAny())
      rdpWorkPending.store(true, std::memory_order_release);
  }
}

auto Vulkan::render() -> bool {
  const u64 lockStart = n64NowNs();
  std::unique_lock<std::recursive_mutex> lock(mutex);
  statLockWaitNs.fetch_add(n64NowNs() - lockStart, std::memory_order_relaxed);
  if(!implementation || !implementation->processor) return false;
  retireCompletedBusyBanksLocked();

  static constexpr u32 commandLength[64] = {
    1, 1, 1, 1, 1, 1, 1, 1, 4, 6,12,14,12,14,20,22,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
  };

  auto& command = rdp.command;

  u32 current = command.current & ~7;
  u32 end = command.end & ~7;
  u32 length = (end - current) / 8;
  if(current >= end) return true;

  u32* buffer = implementation->buffer;
  u32& queueSize = implementation->queueSize;
  u32& queueOffset = implementation->queueOffset;
  if(queueSize + length >= 0x8000) return true;

  if(!command.source) {
    do {
      buffer[queueSize * 2 + 0] = rdram.ram.read<Word>(current, RBusDevice::DP_DMA); current += 4;
      buffer[queueSize * 2 + 1] = rdram.ram.read<Word>(current, RBusDevice::DP_DMA); current += 4;
      queueSize++;
    } while(--length);
  } else {
    do {
      buffer[queueSize * 2 + 0] = rsp.dmem.read<Word>(current); current += 4;
      buffer[queueSize * 2 + 1] = rsp.dmem.read<Word>(current); current += 4;
      if(system.homebrewMode) {
        rsp.debugger.dmemReadWord(current - 8, 8, "RDP XBUS");
      }
      queueSize++;
    } while(--length);
  }

  struct CommandBatch {
    ::RDP::CommandProcessor& processor;
    CommandBatch(::RDP::CommandProcessor& processor) : processor(processor) { processor.begin_command_batch(); }
    ~CommandBatch() { processor.end_command_batch(); }
  } batch{*implementation->processor};

  bool syncFullSeen = false;
  bool partialCommand = false;
  // [Phobos] Clamp RDP Scissor to VI: read the opt-in once per frame.
  const bool clampScissor = clampScissorToViHeight.load(std::memory_order_relaxed);
  while(queueOffset < queueSize) {
    u32 op = buffer[queueOffset * 2];
    u32 code = op >> 24 & 63;
    u32 length = commandLength[code];

    if(queueOffset + length > queueSize) {
      // Partial command: keep its words buffered for the next processing call.
      command.start = command.current = command.end;
      partialCommand = true;
      break;
    }

    // [Phobos] Track the most recent SET_COLOR_IMAGE width unconditionally (not
    // gated on the clamp opt-in), so a live mid-game toggle already has the
    // current color-image width when the first SET_SCISSOR arrives. The width
    // field encodes width-1 (parallel-RDP: (words[0] & 0x3ff) + 1).
    if(code == 0x3f) {
      lastColorImageWidth = (buffer[queueOffset * 2] & 0x3ffu) + 1u;
    }

    if(code >= 8) {
      const u32* cmdPtr = buffer + queueOffset * 2;
      // clampedWords lives in the enclosing if(code >= 8) scope (not just in
      // the clampScissor branch) so it stays valid across enqueue_command()
      // below, which may copy from it; declaring it per-branch let Release LTO
      // emit lifetime.end before enqueue_command and DCE the stores.
      u32 clampedWords[2];
      if(code == 0x2d && clampScissor) {
        // [Phobos] Clamp RDP Scissor to VI: cap an oversized SET_SCISSOR Yhi at
        // the VI's active scanout height before enqueueing. The clamped stack
        // copy is what the command ring copies from, so this is safe under
        // asynchronousRdp=true (the ring worker never sees the shared buffer).
        clampedWords[0] = cmdPtr[0];
        clampedWords[1] = cmdPtr[1];
        ScissorClampViState viState;
        viState.isNtsc = Region::NTSC();
        viState.colorDepth = vi.io.colorDepth;
        viState.width = vi.io.width;
        viState.vstart = vi.io.vstart;
        viState.vend = vi.io.vend;
        viState.yscale = vi.io.yscale;
        viState.serrate = vi.io.serrate;
        viState.colorImageWidth = lastColorImageWidth;
        if(clampSetScissorWords(clampedWords[0], clampedWords[1], computeViScissorYhiCap(viState))) {
          cmdPtr = clampedWords;
        }
      }
      implementation->processor->enqueue_command(length * 2, cmdPtr);
    }

    if(::RDP::Op(code) == ::RDP::Op::SyncFull) {
      // Safe deferred SyncFull: raise the DP interrupt and record that GPU work
      // is pending. Rogue issues hundreds of small DPC_END chunks per frame
      // without SyncFull; flushing each chunk would split its draws into
      // hundreds of tiny render passes. Flush once at the end of a batch that
      // actually contains SyncFull (the display list's completion), and leave
      // SyncFull-less chunks to accumulate in parallel-RDP's renderer until
      // then or until the frame boundary. CPU/RSP RDRAM accesses to marked
      // busy ranges drain pending GPU work synchronously in the barrier.
      syncFullSeen = true;
      rdpWorkPending.store(true, std::memory_order_release);
      rdp.syncFull();
    }

    queueOffset += length;
  }

  if(syncFullSeen && implementation && implementation->processor) {
    // Process commands into the renderer so eager hazard ranges are recorded,
    // but keep the render pass open until the frame boundary/scanout (or a
    // hazard-triggered drainRdp). Rogue issues two SyncFull display lists per
    // frame targeting the same framebuffer; flushing at each SyncFull splits
    // them into two full-size upscaled passes.
    implementation->processor->process_pending_commands();
  }
  if(partialCommand) return true;

  queueOffset = 0;
  queueSize = 0;
  command.current = command.end;
  return true;
}

auto Vulkan::frame() -> void {
  const u64 lockStart = n64NowNs();
  std::unique_lock<std::recursive_mutex> lock(mutex);
  statLockWaitNs.fetch_add(n64NowNs() - lockStart, std::memory_order_relaxed);
  if(!implementation || !implementation->processor) return;
  const u64 frameStart = n64NowNs();
  implementation->processor->begin_frame_context();
  statFrameWaitNs.fetch_add(n64NowNs() - frameStart, std::memory_order_relaxed);
}

auto Vulkan::writeWord(u32 address, u32 data) -> void {
  const u64 lockStart = n64NowNs();
  std::unique_lock<std::recursive_mutex> lock(mutex);
  statLockWaitNs.fetch_add(n64NowNs() - lockStart, std::memory_order_relaxed);
  if(!implementation || !implementation->processor) return;
  implementation->processor->set_vi_register(::RDP::VIRegister(address), data);
}

auto Vulkan::scanoutAsync(bool field) -> bool {
  const u64 lockStart = n64NowNs();
  std::unique_lock<std::recursive_mutex> lock(mutex);
  statLockWaitNs.fetch_add(n64NowNs() - lockStart, std::memory_order_relaxed);
  if(!implementation || !implementation->processor) return false;
  const u64 scanoutStart = n64NowNs();

  implementation->processor->set_vi_register(::RDP::VIRegister::VCurrentLine, field);

  //0 steps if scanning out at upscaled resolution.
  //each downscale step reduces output resolution to [width, height] * max(1, upscale >> downscale_steps)
  ::RDP::ScanoutOptions options;
  options.downscale_steps = supersampleScanout ? 16 : 0;
  options.persist_frame_on_invalid_input = true;  //this is a compatibility hack, but I'm not sure what for ...
  if(disableVideoInterfaceProcessing) {
    options.vi = {false, false, true, false, false, false};
  }
  if(!supersampleScanout){
    options.blend_previous_frame = weaveDeinterlacing;
    options.upscale_deinterlacing = !weaveDeinterlacing;
  }
  else {
    options.blend_previous_frame = false;
    options.upscale_deinterlacing = true;
  }


  // Rotate through scanout host buffers so the screen thread can wait/copy one
  // frame without blocking emulation or having the next frame overwrite it.
  u32 slotIndex = (implementation->scanoutLatest + 1) % Implementation::ScanoutSlotCount;
  for(u32 n = 0; n < Implementation::ScanoutSlotCount; n++) {
    const u32 candidate = (slotIndex + n) % Implementation::ScanoutSlotCount;
    if(!implementation->scanout[candidate].inUse) {
      slotIndex = candidate;
      break;
    }
  }
  auto& slot = implementation->scanout[slotIndex];
  if(slot.frame.fence) {
    // Bounded wait: after a reset, the fence may be from the frame that was
    // in flight when the reset fired, and Turnip can fail to signal it. A
    // hard wait() here would hang the emulation thread forever (black
    // screen, ~500ms fence timeout loop = ~2 fps). If it doesn't signal in
    // 100ms, drop the stale frame and let scanout_async_buffer submit a
    // fresh one on the current device.
    const u64 waitStart = n64NowNs();
    if (!slot.frame.fence->wait_timeout(100'000'000ull)) {
      __android_log_print(ANDROID_LOG_WARN, "PhobosVulkan",
          "Vulkan::scanoutAsync: previous scanout fence timed out; dropping stale frame");
    }
    statScanoutWaitNs.fetch_add(n64NowNs() - waitStart, std::memory_order_relaxed);
  }
  // Gated behind the N64 Debug Logging toggle (consistent with all other
  // Phobos diag) — 1 log per 300 scanouts when enabled.
  static int scanoutCountLog = 0;
  if (::ares::n64DebugLoggingEnabled() && ++scanoutCountLog % 300 == 0)
    __android_log_print(ANDROID_LOG_DEBUG, "PhobosVulkan", "Vulkan::scanoutAsync triggered");
  implementation->processor->scanout_async_buffer(slot.frame, options);
  // Scanout may flush pending renderer draws (MetaFlush/frame-boundary flush or
  // scanout-range flush), which records new busy ranges and submits GPU work
  // with a fence op on the timeline worker. Refresh the pending timeline so
  // those marks can be retired once that work completes instead of staying
  // stale because their epoch superseded the render-time snapshot.
  if(::RDP::phobosGpuBusyEpoch.load(std::memory_order_acquire) !=
     rdpPendingEpoch.load(std::memory_order_acquire)) {
    // Signal timeline for already-submitted closed passes/readbacks without
    // flushing the open renderer stream (which may hold next-frame draws).
    const u64 value = implementation->processor->signal_timeline_submitted();
    const u64 epoch = ::RDP::phobosGpuBusyEpoch.load(std::memory_order_acquire);
    rdpPendingTimeline.store(value, std::memory_order_release);
    rdpPendingEpoch.store(epoch, std::memory_order_release);
    rdpWorkPending.store(true, std::memory_order_release);
  }
  implementation->scanoutLatest = slotIndex;
  statScanoutTotalNs.fetch_add(n64NowNs() - scanoutStart, std::memory_order_relaxed);
  implementation->scanoutCount++;
  return true;
}

auto Vulkan::mapScanoutRead(const u8*& rgba, u32& width, u32& height) -> void {
  const u64 readStart = n64NowNs();
  rgba = nullptr;
  width = 0;
  height = 0;
  // The presentation lock protects the implementation and the chosen scanout
  // slot from teardown/reuse until unmapScanoutRead(). The regular `mutex` is
  // only held while snapshotting and mapping, never across the GPU fence wait,
  // so emulation/render submission can continue in parallel.
  if(!scanoutLock.owns_lock())
    scanoutLock = std::unique_lock<std::recursive_mutex>(scanoutPresentMutex);
  scanoutReadSlot = -1;
  scanoutReadMapped = false;
  scanoutReadBuffer.reset();
  ::Vulkan::Fence fence;
  ::Vulkan::BufferHandle buffer;
  u32 readWidth = 0, readHeight = 0;
  {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    if(implementation) {
      const u32 index = implementation->scanoutLatest;
      auto& slot = implementation->scanout[index];
      if(slot.frame.fence && slot.frame.buffer && slot.frame.width && slot.frame.height) {
        slot.inUse = true;
        scanoutReadSlot = (s32)index;
        scanoutReadBuffer = slot.frame.buffer;
        buffer = slot.frame.buffer;
        fence = slot.frame.fence;
        readWidth = slot.frame.width;
        readHeight = slot.frame.height;
      }
    }
  }
  if(fence) {
    // Bounded wait: after a reset the fence may never signal on Turnip. If it
    // times out, present a blank frame instead of wedging the screen thread.
    const u64 waitStart = n64NowNs();
    const bool signaled = fence->wait_timeout(100'000'000ull);
    statReadWaitNs.fetch_add(n64NowNs() - waitStart, std::memory_order_relaxed);
    if(signaled) {
      std::lock_guard<std::recursive_mutex> lock(mutex);
      if(implementation && buffer) {
        rgba = (const u8*)implementation->device.map_host_buffer(*buffer, ::Vulkan::MEMORY_ACCESS_READ_BIT);
        if(rgba) {
          width = readWidth;
          height = readHeight;
          scanoutReadMapped = true;
        }
      }
    }
  }
  statReadTotalNs.fetch_add(n64NowNs() - readStart, std::memory_order_relaxed);
}

auto Vulkan::unmapScanoutRead() -> void {
  if(scanoutLock.owns_lock()) {
    if(scanoutReadMapped || scanoutReadSlot >= 0) {
      std::lock_guard<std::recursive_mutex> lock(mutex);
      if(implementation) {
        if(scanoutReadMapped && scanoutReadBuffer) {
          implementation->device.unmap_host_buffer(*scanoutReadBuffer, ::Vulkan::MEMORY_ACCESS_READ_BIT);
        }
        if(scanoutReadSlot >= 0 && scanoutReadSlot < (s32)Implementation::ScanoutSlotCount) {
          implementation->scanout[scanoutReadSlot].inUse = false;
        }
      }
    }
    scanoutReadBuffer.reset();
    scanoutReadMapped = false;
    scanoutReadSlot = -1;
    // Release the lock acquired by mapScanoutRead().
    scanoutLock.unlock();
  }
}

auto Vulkan::endScanout() -> void {
  if(implementation) {
    //notify main thread that we're done reading
    std::lock_guard<std::mutex> lock{implementation->lock};
    implementation->endCount++;
    implementation->condition.notify_one();
  }
}

auto Vulkan::drainRdp() -> void {
  std::lock_guard<std::recursive_mutex> lock(mutex);
  if(!implementation || !implementation->processor) {
    ::RDP::phobosClearGpuBusy();
    rdpWorkPending.store(false, std::memory_order_relaxed);
    rdpPendingTimeline.store(0, std::memory_order_relaxed);
    rdpPendingEpoch.store(0, std::memory_order_relaxed);
    return;
  }
  auto* processor = implementation->processor;
  // Always flush/signal a fresh timeline and wait for it: an older stored
  // timeline may already be complete while newer unflushed renderer work or
  // coherency readbacks (submitted without a signal) are still outstanding.
  // The signal op is queued after all earlier fence/copy ops on timeline_worker,
  // so waiting this value also waits every earlier GPU readback into host RDRAM.
  const u64 value = processor->flush_commands_and_signal();
  if(!processor->is_timeline_complete(value))
    processor->wait_for_timeline(value);
  ::RDP::phobosClearGpuBusy();
  rdpPendingTimeline.store(0, std::memory_order_relaxed);
  rdpPendingEpoch.store(0, std::memory_order_relaxed);
  rdpWorkPending.store(false, std::memory_order_release);
}

auto Vulkan::hostRdramAccessBarrier(u32 address, u32 size, bool write) -> void {
  if(!rdpWorkPending.load(std::memory_order_acquire)) return;
  u32 total = (u32)rdram.ram.size;
  if(!total) return;
  auto detectMap = [&]() -> int {
    if(::RDP::phobosGpuBusyRangeHit(::RDP::PhobosBusyMap::WriteRdram, address, size, total)) return 1;
    if(write && ::RDP::phobosGpuBusyRangeHit(::RDP::PhobosBusyMap::ReadRdram, address, size, total)) return 2;
    return 0;
  };
  int map = detectMap();
  if(!map) return;
  std::lock_guard<std::recursive_mutex> lock(mutex);
  retireCompletedBusyBanksLocked();
  map = detectMap();
  if(!map) return;
  if(write) statBarrierWrHits.fetch_add(1, std::memory_order_relaxed);
  else statBarrierRdHits.fetch_add(1, std::memory_order_relaxed);
  const u64 waitStart = n64NowNs();
  drainRdp();
  const u64 waitNs = n64NowNs() - waitStart;
  statBarrierDrainNs.fetch_add(waitNs, std::memory_order_relaxed);
  if(::ares::n64DebugLoggingEnabled()) {
    static u32 barrierLogCount = 0;
    if((barrierLogCount++ % 30u) == 0u) {
      __android_log_print(ANDROID_LOG_DEBUG, "PhobosVulkan",
          "hostRdramAccessBarrier hit: write=%d map=%d addr=0x%08x size=%u drainUs=%.1f",
          write ? 1 : 0, map, address, size, double(waitNs) / 1000.0);
    }
  }
}

auto Vulkan::applyUpscaleSettings(u32 requestedInternal, bool requestedSupersample) -> bool {
  requestedInternal = n64NormalizeUpscale(requestedInternal);
  std::lock_guard<std::recursive_mutex> presentLock(scanoutPresentMutex);
  std::lock_guard<std::recursive_mutex> lock(mutex);
  if(!enable || !implementation || !implementation->processor) {
    internalUpscale.store(requestedInternal, std::memory_order_relaxed);
    supersampleScanout.store(requestedSupersample, std::memory_order_relaxed);
    // With Vulkan disabled/falling back, the CPU scanout is always 1x; before
    // the first Vulkan load, the requested scale is what scanout will use.
    outputUpscale.store(enable ? (requestedSupersample ? 1u : requestedInternal) : 1u, std::memory_order_relaxed);
    return true;
  }

  const u32 previousInternal = n64NormalizeUpscale(internalUpscale.load(std::memory_order_relaxed));
  const bool previousSupersample = supersampleScanout.load(std::memory_order_relaxed);
  if(previousInternal == requestedInternal && previousSupersample == requestedSupersample) {
    outputUpscale.store(requestedSupersample ? 1u : requestedInternal, std::memory_order_relaxed);
    return true;
  }

  // The host calls this between frames (runMutex held). Drain all RDP work and
  // wait for the last scanout copy before touching the processor or its scanout
  // resources. Bounded waits keep a wedged Turnip fence from wedging the thread.
  implementation->processor->wait_for_timeline(implementation->processor->signal_timeline());
  ::RDP::phobosClearGpuBusy();
  rdpWorkPending.store(false, std::memory_order_relaxed);
  rdpPendingTimeline.store(0, std::memory_order_relaxed);
  rdpPendingEpoch.store(0, std::memory_order_relaxed);
  implementation->queueSize = 0;
  implementation->queueOffset = 0;
  // The buffered command queue was dropped above; the SET_COLOR_IMAGE width
  // it last carried no longer describes anything queued.
  lastColorImageWidth = 0;
  bool gpuHealthy = waitScanoutSlots(implementation, 2'000'000'000ull);
  if(!gpuHealthy) {
    __android_log_print(ANDROID_LOG_WARN, "PhobosVulkan",
        "Vulkan::applyUpscaleSettings: scanout fence timed out; dropping stale scanout");
  }
  // Drop all old scanout buffers/fences: the next frame builds a fresh scanout
  // sized for the new output scale on the same device.
  for(auto& slot : implementation->scanout) {
    slot.frame.fence.reset();
    slot.frame.buffer.reset();
    slot.frame.width = 0;
    slot.frame.height = 0;
    slot.inUse = false;
  }
  implementation->scanoutLatest = 0;

  const bool recreate = requestedInternal != previousInternal;
  if(recreate) {
    ::RDP::CommandProcessor* oldProcessor = implementation->processor;
    // Snapshot the VI register state and hidden RDRAM so a fresh CommandProcessor
    // does not come up with zeroed VI registers (which makes scanout return no
    // image until the game happens to rewrite them) or lose existing hidden bits.
    u32 savedVi[unsigned(::RDP::VIRegister::Count)] = {};
    for(u32 i = 0; i < unsigned(::RDP::VIRegister::Count); i++) {
      savedVi[i] = oldProcessor->get_vi_register((::RDP::VIRegister)i);
    }
    std::vector<u8> savedHidden;
    if(auto hidden = (const u8*)oldProcessor->begin_read_hidden_rdram()) {
      const size_t hiddenSize = oldProcessor->get_hidden_rdram_size();
      savedHidden.assign(hidden, hidden + hiddenSize);
    }
    auto restoreProcessorState = [&](::RDP::CommandProcessor* processor) {
      for(u32 i = 0; i < unsigned(::RDP::VIRegister::Count); i++) {
        processor->set_vi_register((::RDP::VIRegister)i, savedVi[i]);
      }
      if(!savedHidden.empty()) {
        processor->copy_hidden_rdram_from(savedHidden.data(), savedHidden.size());
      }
      processor->sync_rdram_from_host();
    };
    if(!gpuHealthy) oldProcessor->set_skip_idle_on_destroy(true);
    // rdram.hidden.data points into oldProcessor's hidden RDRAM (owned by the
    // processor); clear it before deleting the owner so it can never dangle.
    rdram.hidden.data = nullptr;
    implementation->processor = nullptr;
    delete oldProcessor;
    if(gpuHealthy) {
      // Free the old processor's deferred buffers before allocating the new
      // upscaling targets, keeping peak memory bounded.
      implementation->device.wait_idle();
    }
    bool created = implementation->createProcessor(requestedInternal);
    if(!created) {
      __android_log_print(ANDROID_LOG_ERROR, "PhobosVulkan",
          "Vulkan::applyUpscaleSettings: failed to create %ux RDP; restoring previous scale",
          (unsigned)requestedInternal);
      created = implementation->createProcessor(previousInternal);
      if(created) {
        restoreProcessorState(implementation->processor);
        rdram.hidden.data = (u8*)implementation->processor->begin_read_hidden_rdram();
        internalUpscale.store(previousInternal, std::memory_order_relaxed);
        supersampleScanout.store(previousSupersample, std::memory_order_relaxed);
        outputUpscale.store(previousSupersample ? 1u : previousInternal, std::memory_order_relaxed);
        return false;
      }
      // Last resort: keep the game running through the CPU scanout fallback
      // at 1x instead of leaving a null processor behind.
      __android_log_print(ANDROID_LOG_ERROR, "PhobosVulkan",
          "Vulkan::applyUpscaleSettings: restoring previous scale failed; falling back to 1x CPU scanout");
      created = implementation->createProcessor(1);
      if(created) {
        restoreProcessorState(implementation->processor);
        rdram.hidden.data = (u8*)implementation->processor->begin_read_hidden_rdram();
        internalUpscale.store(1, std::memory_order_relaxed);
        supersampleScanout.store(previousSupersample, std::memory_order_relaxed);
        outputUpscale.store(1, std::memory_order_relaxed);
        return true;
      }
      enable = false;
      internalUpscale.store(1, std::memory_order_relaxed);
      supersampleScanout.store(false, std::memory_order_relaxed);
      outputUpscale.store(1, std::memory_order_relaxed);
      rdram.hidden.data = (u8*)calloc(1, 4_MiB);
      return false;
    }
    restoreProcessorState(implementation->processor);
    rdram.hidden.data = (u8*)implementation->processor->begin_read_hidden_rdram();
  }

  internalUpscale.store(requestedInternal, std::memory_order_relaxed);
  supersampleScanout.store(requestedSupersample, std::memory_order_relaxed);
  outputUpscale.store(requestedSupersample ? 1u : requestedInternal, std::memory_order_relaxed);
  return true;
}

auto Vulkan::scanoutSize(u32& width, u32& height) -> bool {
  std::lock_guard<std::recursive_mutex> lock(mutex);
  if(!implementation) return false;
  const auto& frame = implementation->scanout[implementation->scanoutLatest].frame;
  if(!frame.width || !frame.height) return false;
  width = frame.width;
  height = frame.height;
  return true;
}

auto Vulkan::readScanout(std::vector<u32>& rgba, u32& width, u32& height) -> bool {
  std::lock_guard<std::recursive_mutex> presentLock(scanoutPresentMutex);
  std::lock_guard<std::recursive_mutex> lock(mutex);
  if(!implementation) return false;
  auto& frame = implementation->scanout[implementation->scanoutLatest].frame;
  if(!frame.fence || !frame.buffer || !frame.width || !frame.height) return false;
  if(!frame.fence->wait_timeout(100'000'000ull)) return false;
  auto source = (const u32*)implementation->device.map_host_buffer(*frame.buffer, ::Vulkan::MEMORY_ACCESS_READ_BIT);
  if(!source) return false;
  width = frame.width;
  height = frame.height;
  rgba.assign(source, source + (size_t)width * height);
  implementation->device.unmap_host_buffer(*frame.buffer, ::Vulkan::MEMORY_ACCESS_READ_BIT);
  return true;
}

auto Vulkan::crashed() -> const char* {
  std::lock_guard<std::recursive_mutex> lock(mutex);
  if(implementation) return implementation->crash_error;
  return nullptr;
}

auto Vulkan::setSkipIdleOnDestroy(bool skip) -> void {
  std::lock_guard<std::recursive_mutex> lock(mutex);
  if (implementation && implementation->processor) {
    implementation->processor->set_skip_idle_on_destroy(skip);
  }
}

auto Vulkan::resetScanoutFence() -> void {
  std::lock_guard<std::recursive_mutex> presentLock(scanoutPresentMutex);
  std::lock_guard<std::recursive_mutex> lock(mutex);
  if(!implementation) return;
  // Reset/state-load path: make sure no pending RDP/readback/scanout work or
  // stale scanout slots survive into the restored state. Bounded waits keep a
  // wedged Turnip fence from hanging the transition.
  if(implementation->processor) {
    implementation->processor->wait_for_timeline(implementation->processor->signal_timeline());
    implementation->processor->reset_rdp_state();
    implementation->processor->invalidate_rdram();
  }
  implementation->queueSize = 0;
  implementation->queueOffset = 0;
  lastColorImageWidth = 0;
  if(!waitScanoutSlots(implementation, 100'000'000ull)) {
    __android_log_print(ANDROID_LOG_WARN, "PhobosVulkan",
        "Vulkan::resetScanoutFence: scanout fence timed out; dropping stale scanout");
  }
  rdpWorkPending.store(false, std::memory_order_relaxed);
  rdpPendingTimeline.store(0, std::memory_order_relaxed);
  rdpPendingEpoch.store(0, std::memory_order_relaxed);
  ::RDP::phobosClearGpuBusy();
  for(auto& slot : implementation->scanout) {
    slot.frame.fence.reset();
    slot.frame.buffer.reset();
    slot.frame.width = 0;
    slot.frame.height = 0;
    slot.inUse = false;
  }
  implementation->scanoutLatest = 0;
  scanoutReadBuffer.reset();
  scanoutReadMapped = false;
  scanoutReadSlot = -1;
}

auto Vulkan::Implementation::createProcessor(u32 internalUpscale) -> bool {
  if(!processor) {
    processor = new ::RDP::CommandProcessor(device, rdramData, 0, rdramSize, rdramSize / 2,
                                            n64CommandProcessorFlags(internalUpscale));
    if(!processor->device_is_supported()) {
      delete processor;
      processor = nullptr;
      return false;
    }
    processor->set_validation_interface(&validator);
  }
  return true;
}

Vulkan::Implementation::Implementation(u8* data, u32 size, const uint8_t* cacheData, u32 cacheSize)
  : rdramData(data), rdramSize(size) {
  __android_log_print(ANDROID_LOG_INFO, "PhobosVulkan", "Vulkan::Implementation constructor");
  if(!::Vulkan::Context::init_loader(nullptr, false)) {
    __android_log_print(ANDROID_LOG_ERROR, "PhobosVulkan", "Vulkan loader init failed");
    return;
  }
  __android_log_print(ANDROID_LOG_INFO, "PhobosVulkan", "Vulkan loader init success, initializing instance");
  if(!context.init_instance_and_device(nullptr, 0, nullptr, 0, 0)) {
    __android_log_print(ANDROID_LOG_ERROR, "PhobosVulkan", "Vulkan instance init failed");
    return;
  }
  device.set_context(context);

  // Validate saved cache against the GPU's pipelineCacheUUID.
  // If the driver or device changed (custom GPU driver swap, OS update),
  // reject the stale cache so it doesn't poison pipeline creation.
  if (cacheData && cacheSize > 0 && pipelineCachePath.size() > 0) {
    string uuidPath = {pipelineCachePath, ".uuid"};
    auto savedUUID = nall::file::read(uuidPath);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(device.get_physical_device(), &props);
    if (savedUUID.size() != sizeof(props.pipelineCacheUUID) ||
        memcmp(savedUUID.data(), props.pipelineCacheUUID, sizeof(props.pipelineCacheUUID)) != 0) {
      __android_log_print(ANDROID_LOG_INFO, "PhobosVulkan", "Pipeline cache: driver UUID changed, discarding stale cache");
      nall::file::remove(pipelineCachePath);
      nall::file::remove(uuidPath);
      cacheData = nullptr; cacheSize = 0;
      pipelineCacheData.clear();
    }
  }

  // Store GPU device name for the UI (used to suppress Turnip suggestion
  // when a community driver is already active).
  {
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(device.get_physical_device(), &props);
    Vulkan::gpuDeviceName = props.deviceName;
    __android_log_print(ANDROID_LOG_INFO, "PhobosVulkan", "GPU: %s", props.deviceName);
  }

  // Always initialize the pipeline cache. On first load, pass null to
  // create an empty cache that compiled shaders write into. On subsequent
  // loads, pass saved data so the driver reuses cached binaries.
  device.init_pipeline_cache(cacheData, cacheSize);
  if (cacheData && cacheSize > 0) {
    __android_log_print(ANDROID_LOG_INFO, "PhobosVulkan", "Pipeline cache loaded (%u bytes)", cacheSize);
  } else {
    __android_log_print(ANDROID_LOG_INFO, "PhobosVulkan", "Pipeline cache initialized (empty)");
  }
  // Multiple in-flight frame contexts let CPU emulation overlap the previous
  // frame's GPU work instead of serializing on PerFrame::begin(). The earlier
  // multi-context fade-bar corruption was the host-mapped RDRAM write-mask
  // race fixed in rdp_renderer.cpp (clear_write_mask on the GPU); with that
  // fixed, 4 contexts pass multi-transition 4x fade/montage checks and remove
  // the 3-10 ms frameWait stall.
  device.init_frame_contexts(4);

  createProcessor(vulkan.internalUpscale.load());
}

Vulkan::Implementation::~Implementation() {
  if(processor) delete processor;
}

}
