#include "rdp_device.hpp"
#include <mutex>

namespace ares::Nintendo64 {

struct Vulkan {
  auto load(Node::Object) -> bool;
  auto unload() -> void;

  auto render() -> bool;
  auto frame() -> void;
  auto hostRdramAccessBarrier(u32 address, u32 size, bool write) -> void;
  auto writeWord(u32 address, u32 data) -> void;
  auto scanoutAsync(bool field) -> bool;
  auto mapScanoutRead(const u8*& rgba, u32& width, u32& height) -> void;
  auto unmapScanoutRead() -> void;
  auto endScanout() -> void;
  // [Phobos] Size of the most recently submitted scanout (no fence wait).
  auto scanoutSize(u32& width, u32& height) -> bool;
  // [Phobos] Copy of the last completed scanout (RGBA bytes per pixel), for
  // screenshots from any thread; safe while paused because the buffer persists.
  auto readScanout(std::vector<u32>& rgba, u32& width, u32& height) -> bool;
  auto crashed() -> const char*;
  auto setSkipIdleOnDestroy(bool skip) -> void;
  // Called from VI::power() on reset: drops the stale scanout fence from
  // the frame that was in flight when the reset fired, so the first
  // scanoutAsync/mapScanoutRead after reset does not wait forever on a
  // fence Turnip may never signal.
  auto resetScanoutFence() -> void;
  // [Phobos] Apply a live internal upscale / supersample change at a frame
  // boundary: drains the RDP and waits for the scanout fence, then recreates
  // the RDP::CommandProcessor on the existing VkDevice when the internal
  // upscale factor changes, clears rdram.hidden.data before deleting its old
  // owner and reattaches it to the new processor (or to a fallback buffer),
  // and clears the stale scanout fence/buffer. outputUpscale is updated to the
  // actual scanout scale (supersample ? 1 : internal when Vulkan is active, 1
  // for the CPU fallback). Returns true when applied (including a 1x fallback
  // on allocation failure); the caller reconfigures VI's Screen from the
  // resulting internalUpscale/supersampleScanout/outputUpscale values.
  auto applyUpscaleSettings(u32 internalUpscale, bool supersampleScanout) -> bool;

  struct Implementation;
  Implementation* implementation = nullptr;

  // Pipeline cache persists across Vulkan unload/load cycles. On unload(),
  // device.get_pipeline_cache_data() captures all compiled shader variants.
  // On next load(), the cache is injected via device.init_pipeline_cache()
  // so the driver can reuse cached binaries — eliminating compilation stutter.
  static std::vector<uint8_t> pipelineCacheData;
  static string pipelineCachePath;

  // Incremented each time the GPU driver fails to create a compute/render
  // pipeline. The UI polls this to show a "try a Turnip driver" suggestion
  // when the system Adreno driver can't handle paraLLEl-RDP shaders.
  static std::atomic<int> pipelineFailureCount;

  // GPU device name from VkPhysicalDeviceProperties::deviceName.
  // e.g. "Adreno (TM) 740" for stock, "Turnip" for community driver.
  // Used by the UI to suppress the Turnip suggestion when a
  // community driver is already in use.
  static string gpuDeviceName;

  // Set to true by System::power() / PhobosRunner::resetSystem() to skip
  // persisting the pipeline cache during reset. Turnip Mesa handles
  // VkPipelineCache reuse across successive VkDevice instances poorly.
  // Atomic so the JNI thread can set it safely while the emulation thread
  // reads it inside System::power() -> vulkan.unload().
  static std::atomic<bool> skipCachePersist;

  // Set to true by System::power() / PhobosRunner::resetSystem() to discard
  // the in-memory pipeline cache before vulkan.load(). Reusing cache data
  // across VkDevice instances causes Turnip to silently produce broken GPU
  // fences that never signal, deadlocking the emulation thread.
  static std::atomic<bool> discardPipelineCache;

  // Serializes access to `implementation` (and its command/scanout state)
  // between the emulation thread (load/unload/render/scanoutAsync/...) and the
  // video screen thread (VI::refresh, platform->video).
  std::recursive_mutex mutex;
  // Serializes scanout presentation against implementation teardown/recreation
  // (load/unload/applyUpscaleSettings). The screen thread holds this across
  // mapScanoutRead()/unmapScanoutRead(), but releases `mutex` while waiting on
  // the GPU scanout fence so emulation can keep submitting RDP work. Lock
  // order: scanoutPresentMutex before mutex.
  std::recursive_mutex scanoutPresentMutex;
  std::unique_lock<std::recursive_mutex> scanoutLock;
  ::Vulkan::BufferHandle scanoutReadBuffer;
  bool scanoutReadMapped = false;
  s32 scanoutReadSlot = -1;

  bool enable = true;
  // [Phobos] Set by the Android frontend, which presents the scanout buffer
  // straight to the window (PhobosRunner video()). VI::refresh then skips
  // copying the scanout into the ares Screen and marks the Screen frame as
  // pass-through, removing two full-frame CPU passes per frame. The CPU RDRAM
  // fallback path is unaffected.
  bool frontendPresentsScanout = false;
  // [Phobos] Opt-in "Asynchronous RDP" (N64 Experimental, default off), the
  // equivalent of Mupen64Plus-AE's SynchronousRDP=False: SyncFull raises the DP
  // interrupt without waiting for the GPU to finish. Faster, but CPU reads of
  // RDRAM the GPU is still writing (framebuffer effects, readbacks) can see an
  // unfinished frame. Applies live; the frontend drains the GPU (drainRdp)
  // before state save/load and reset while it is on, or while rdpWorkPending
  // says a SyncFull skipped its wait and nothing has waited since (the setting
  // may have just been switched off).
  std::atomic<bool> asynchronousRdp = false;
  // [Phobos] Opt-in "Clamp RDP Scissor to VI" (N64 Experimental, default off):
  // caps oversized RDP SET_SCISSOR heights at the VI's active scanout height.
  // Fixes ROM hacks that overflow Z/color buffers (e.g. F-Zero ZX Overdrive).
  // Applies live: render() reads it per frame and clamps SET_SCISSOR commands
  // on the emulation thread before enqueueing them.
  std::atomic<bool> clampScissorToViHeight = false;
  // [Phobos] Width in pixels of the most recent SET_COLOR_IMAGE (0 = none seen
  // yet). Emulation-thread only: written in render(), reset in load()/unload()/
  // resetScanoutFence()/applyUpscaleSettings(); feeds the scissor clamp's
  // onscreen-framebuffer gate (see rdp/scissor_clamp.hpp).
  u32 lastColorImageWidth = 0;
  std::atomic<bool> rdpWorkPending = false;
  std::atomic<u64> rdpPendingTimeline{0};
  std::atomic<u64> rdpPendingEpoch{0};
  std::atomic<u64> statBarrierRdHits{0};
  std::atomic<u64> statBarrierWrHits{0};
  std::atomic<u64> statBarrierDrainNs{0};
  auto retireCompletedBusyBanksLocked() -> void;
  auto drainRdp() -> void;
  // Written by the JNI thread (PhobosRunner::resetSystem) and read by the
  // emulation thread (scanoutAsync) every frame, so these must be atomic.
  std::atomic<bool> disableVideoInterfaceProcessing = false;
  std::atomic<bool> weaveDeinterlacing = false;
  std::atomic<u32>  internalUpscale = 1;  //1, 2, 4, 8
  std::atomic<bool> supersampleScanout = false;
  std::atomic<u32>  outputUpscale = 1;

  // [Phobos] Lightweight timing counters for Emulation Stats (ns, monotonic).
  std::atomic<u64> statSyncWaitNs{0};
  std::atomic<u64> statScanoutWaitNs{0};
  std::atomic<u64> statScanoutTotalNs{0};
  std::atomic<u64> statReadWaitNs{0};
  std::atomic<u64> statReadTotalNs{0};
  std::atomic<u64> statLockWaitNs{0};
  std::atomic<u64> statFrameWaitNs{0};
};

extern Vulkan vulkan;

}
