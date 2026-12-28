#include "PhobosHost.hpp"
#include "PhobosVulkanPresenter.hpp"

#include <aaudio/AAudio.h>
#include <adrenotools/driver.h>
#include <android/log.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "context.hpp"

#define LOG_TAG "PhobosCore"

namespace phobos::host {

static ANativeWindow* window = nullptr;
static std::int64_t windowGeneration = 0;
static WindowOwner owner = WindowOwner::None;
static PhobosVulkanPresenter hostVkPresenter;
// Leaf mutex: serializes every call into hostVkPresenter (and inFlightHostVk) against loadVulkan() on the
// loader thread. Lock order is windowMutex -> hostVkMutex; loadVulkan() takes only hostVkMutex.
static std::mutex hostVkMutex;
static bool inFlightHostVk = false;
// Geometry last requested from the window; 0 x 0 forces the next lockFrame() to set it again.
static std::uint32_t geometryWidth = 0;
static std::uint32_t geometryHeight = 0;
// Whether a lock has succeeded since the window was set or last refused one. Until then another producer (the PSP's
// Vulkan renderer) may hold the window, and its disconnect resets the window's format and scaling (to freeze, where a
// buffer not the window's size is dropped), undoing a geometry request made before it. Once locked, the window is the
// CPU's: no other producer can connect to it.
static bool held = false;
static bool locked = false;

static std::mutex audioDeviceMutex;
static AAudioStream* audioStream = nullptr;
static std::atomic<bool> audioStreamOpenFlag{false};
static std::atomic<AudioPull> audioPullFn{nullptr};
static std::atomic<int> audioCallbackActive{0};
static std::atomic<std::int64_t> audioCallbackUnderrunsCount{0};
static std::atomic<std::int32_t> audioPrimeSilenceFrames{0};
static std::atomic<bool> audioReconnectRequested{false};
static std::int64_t lastUnderruns = 0;

auto setWindow(ANativeWindow* next, std::int64_t generation) -> void {
  const bool fresh = !next || !window || next != window || generation != windowGeneration;
  {
    std::lock_guard<std::mutex> hostVkLock(hostVkMutex);
    if (fresh) {
      hostVkPresenter.onWindowChanged();
      inFlightHostVk = false;
    } else {
      hostVkPresenter.onWindowResized();
    }
  }
  if (window) ANativeWindow_release(window);
  window = next;
  windowGeneration = generation;
  geometryWidth = 0;
  geometryHeight = 0;
  held = false;
  locked = false;
  if (fresh) owner = WindowOwner::None;
}

auto setWindowOwner(WindowOwner next) -> void {
  if (owner == next) return;
  if (owner == WindowOwner::HostVulkan && next != WindowOwner::HostVulkan) {
    std::lock_guard<std::mutex> hostVkLock(hostVkMutex);
    hostVkPresenter.releaseSurface();
    inFlightHostVk = false;
  }
  owner = next;
  geometryWidth = 0;
  geometryHeight = 0;
  held = false;
  locked = false;
}

auto windowOwner() -> WindowOwner { return owner; }

auto releasePresenterSurface() -> void {
  {
    std::lock_guard<std::mutex> hostVkLock(hostVkMutex);
    hostVkPresenter.releaseSurface();
    inFlightHostVk = false;
  }
  if (owner == WindowOwner::HostVulkan) {
    owner = WindowOwner::None;
    geometryWidth = 0;
    geometryHeight = 0;
    held = false;
    locked = false;
  }
}

auto surfaceReady() -> bool { return window != nullptr; }

auto lockFrame(std::uint32_t width, std::uint32_t height, Frame& frame) -> LockResult {
  if (!window) return LockResult::NoSurface;
  if (owner == WindowOwner::Vulkan) return LockResult::NoSurface;
  if (owner != WindowOwner::Cpu) {
    bool hostVkLocked = false;
    {
      std::lock_guard<std::mutex> hostVkLock(hostVkMutex);
      if (hostVkPresenter.tryLockFrame(window, windowGeneration, width, height, frame)) {
        owner = WindowOwner::HostVulkan;
        inFlightHostVk = true;
        hostVkLocked = true;
      } else {
        inFlightHostVk = false;
      }
    }
    if (hostVkLocked) return LockResult::Locked;
  }
  if (width != geometryWidth || height != geometryHeight) {
    ANativeWindow_setBuffersGeometry(window, (int32_t)width, (int32_t)height, WINDOW_FORMAT_RGBA_8888);
    geometryWidth = width;
    geometryHeight = height;
  }
  ANativeWindow_Buffer buffer;
  if (ANativeWindow_lock(window, &buffer, nullptr) != 0) {
    // Refused while another producer holds the window: the geometry is set again once it lets go.
    geometryWidth = 0;
    geometryHeight = 0;
    held = false;
    {
      std::lock_guard<std::mutex> hostVkLock(hostVkMutex);
      inFlightHostVk = false;
    }
    owner = WindowOwner::None;
    return LockResult::NoSurface;
  }
  if (!held) {
    // A disconnect between the geometry request and this lock may have undone the request: it's made again at the
    // next lock, which nothing can come between.
    held = true;
    geometryWidth = 0;
    geometryHeight = 0;
  }
  if ((buffer.format != WINDOW_FORMAT_RGBA_8888 && buffer.format != WINDOW_FORMAT_RGBX_8888)
      || (std::uint32_t)buffer.width < width || (std::uint32_t)buffer.height < height) {
    // The geometry request did not take effect (a buffer smaller than asked for, or in neither format written, as the
    // window's default after a disconnect can be: 16-bit on the RP6); the frame's rows could overrun it.
    ANativeWindow_unlockAndPost(window);
    geometryWidth = 0;
    geometryHeight = 0;
    {
      std::lock_guard<std::mutex> hostVkLock(hostVkMutex);
      inFlightHostVk = false;
    }
    return LockResult::Rejected;
  }
  frame.pixels = (std::uint32_t*)buffer.bits;
  frame.stride = (std::uint32_t)buffer.stride;
  locked = true;
  owner = WindowOwner::Cpu;
  {
    std::lock_guard<std::mutex> hostVkLock(hostVkMutex);
    inFlightHostVk = false;
  }
  return LockResult::Locked;
}

auto unlockFrame() -> void {
  bool hostVkFrame = false;
  {
    std::lock_guard<std::mutex> hostVkLock(hostVkMutex);
    if (inFlightHostVk) {
      hostVkPresenter.unlockFrame();
      inFlightHostVk = false;
      hostVkFrame = true;
    }
  }
  if (hostVkFrame) {
    locked = false;
    return;
  }
  if (locked && window) ANativeWindow_unlockAndPost(window);
  locked = false;
}

auto forgetWindowGeometry() -> void {
  geometryWidth = 0;
  geometryHeight = 0;
  held = false;
}

// Ask the compositor for a display mode near the game's rate. Looked up at run time
// since minSdk is 26. On the RP6, FIXED_SOURCE + the two-arg (seamless-only) call
// registered a 60 Hz override but left the panel at 120 Hz; Mupen's Parallel profile
// votes DEFAULT and the panel does switch. Prefer WithChangeStrategy(ALWAYS) so a
// non-seamless mode change is still allowed, and snap near-60 NTSC rates to 60 Hz so
// the vote matches a supported mode exactly. Java also sets preferredDisplayModeId.
auto hintFrameRate(double rate) -> void {
  using SetFrameRate = int32_t (*)(ANativeWindow*, float, int8_t);
  using SetFrameRateWithStrategy = int32_t (*)(ANativeWindow*, float, int8_t, int8_t);
  static auto symbols = [] {
    struct {
      SetFrameRateWithStrategy withStrategy;
      SetFrameRate setFrameRate;
    } s{};
    void* android = dlopen("libandroid.so", RTLD_NOW);
    if (android) {
      s.withStrategy = (SetFrameRateWithStrategy)dlsym(android, "ANativeWindow_setFrameRateWithChangeStrategy");
      s.setFrameRate = (SetFrameRate)dlsym(android, "ANativeWindow_setFrameRate");
    }
    return s;
  }();
  if (!window || rate <= 0.0) return;
  float request = (float)rate;
  // Progressive N64 (~59.826) and 59.94 NTSC: match the panel's 60 Hz mode.
  if (std::abs(rate - 60.0) < 1.5 || std::abs(rate - 59.94) < 1.5) request = 60.0f;
  // DEFAULT (0) + ALWAYS (1): see ANATIVEWINDOW_FRAME_RATE_* / CHANGE_FRAME_RATE_*.
  int32_t result = -1;
  if (symbols.withStrategy) {
    result = symbols.withStrategy(window, request, /*DEFAULT*/ 0, /*ALWAYS*/ 1);
  } else if (symbols.setFrameRate) {
    result = symbols.setFrameRate(window, request, /*DEFAULT*/ 0);
  } else {
    return;
  }
  __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "Window frame rate %.3f Hz requested as %.3f (%d)", rate, request, result);
}

// Real-time AAudio data callback: strictly lock-free and allocation-free. The runner's pull function
// reads its single-producer/single-consumer ring buffer; a shortfall is filled with silence.
static aaudio_data_callback_result_t audioDataCallback(AAudioStream* stream, void* userData, void* audioData, int32_t numFrames) {
  (void)stream;
  (void)userData;
  audioCallbackActive.fetch_add(1, std::memory_order_acq_rel);
  float* out = static_cast<float*>(audioData);
  int pulled = 0;
  if (auto pull = audioPullFn.load(std::memory_order_acquire)) pulled = pull(out, numFrames);
  if (pulled < 0) pulled = 0;
  if (pulled > numFrames) pulled = numFrames;
  if (pulled < numFrames) {
    std::memset(out + (size_t)pulled * 2, 0, (size_t)(numFrames - pulled) * 2 * sizeof(float));
    int32_t prime = audioPrimeSilenceFrames.load(std::memory_order_relaxed);
    if (prime > 0) {
      audioPrimeSilenceFrames.store(prime > numFrames ? prime - numFrames : 0, std::memory_order_relaxed);
    } else {
      audioCallbackUnderrunsCount.fetch_add(1, std::memory_order_relaxed);
    }
  } else {
    int32_t prime = audioPrimeSilenceFrames.load(std::memory_order_relaxed);
    if (prime > 0) {
      audioPrimeSilenceFrames.store(prime > numFrames ? prime - numFrames : 0, std::memory_order_relaxed);
    }
  }
  audioCallbackActive.fetch_sub(1, std::memory_order_release);
  return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void audioErrorCallback(AAudioStream* stream, void* userData, aaudio_result_t error) {
  (void)stream;
  (void)userData;
  __android_log_print(ANDROID_LOG_WARN, LOG_TAG, "AAudio: stream error %d; reopening", (int)error);
  audioReconnectRequested.store(true, std::memory_order_release);
}

// Opens the low-latency shared stream with a data callback (the fast path AAudio refuses to grant
// a blocking-write stream on the RP6). Buffer size is 2 bursts instead of the old 32.
static auto openAudioLocked() -> bool {
  if (audioStream) return true;
  AAudioStreamBuilder* builder = nullptr;
  if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK || !builder) return false;
  AAudioStreamBuilder_setSampleRate(builder, 48000);
  AAudioStreamBuilder_setChannelCount(builder, 2);
  AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
  AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
  AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
  AAudioStreamBuilder_setDataCallback(builder, audioDataCallback, nullptr);
  AAudioStreamBuilder_setErrorCallback(builder, audioErrorCallback, nullptr);
  AAudioStream* stream = nullptr;
  aaudio_result_t result = AAudioStreamBuilder_openStream(builder, &stream);
  AAudioStreamBuilder_delete(builder);
  if (result != AAUDIO_OK || !stream) {
    __android_log_print(ANDROID_LOG_WARN, LOG_TAG, "AAudio: openStream failed (%d)", (int)result);
    return false;
  }
  int32_t burst = AAudioStream_getFramesPerBurst(stream);
  int32_t capacity = AAudioStream_getBufferCapacityInFrames(stream);
  int32_t requested = burst > 0 ? burst * 2 : 480;
  if (capacity > 0 && requested > capacity) requested = capacity;
  aaudio_result_t setResult = AAudioStream_setBufferSizeInFrames(stream, requested);
  audioStream = stream;
  audioReconnectRequested.store(false, std::memory_order_release);
  audioStreamOpenFlag.store(true, std::memory_order_release);
  int32_t bufferSize = AAudioStream_getBufferSizeInFrames(stream);
  int32_t bufferCapacity = AAudioStream_getBufferCapacityInFrames(stream);
  __android_log_print(ANDROID_LOG_INFO, LOG_TAG,
      "AAudio: sampleRate=%d framesPerBurst=%d bufferSize=%d bufferCapacity=%d performanceMode=%d sharingMode=%d setBuffer=%d",
      AAudioStream_getSampleRate(stream), AAudioStream_getFramesPerBurst(stream),
      bufferSize, bufferCapacity, (int)AAudioStream_getPerformanceMode(stream),
      (int)AAudioStream_getSharingMode(stream), (int)setResult);
  audioPrimeSilenceFrames.store(bufferSize > 0 ? bufferSize * 2 : 1024, std::memory_order_relaxed);
  AAudioStream_requestStart(stream);
  return true;
}

// Stops the stream and waits (bounded) for AAudio to reach a stopped state with no callback in
// flight, so the runner can safely clear its ring buffer and closeAudio can close cleanly.
static auto stopAudioLocked(int timeoutMs = 300) -> void {
  if (!audioStream) return;
  aaudio_stream_state_t state = AAudioStream_getState(audioStream);
  if (state == AAUDIO_STREAM_STATE_STARTING || state == AAUDIO_STREAM_STATE_STARTED) {
    AAudioStream_requestStop(audioStream);
  }
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (std::chrono::steady_clock::now() < deadline) {
    state = AAudioStream_getState(audioStream);
    bool terminal = state == AAUDIO_STREAM_STATE_STOPPED
        || state == AAUDIO_STREAM_STATE_DISCONNECTED
        || state == AAUDIO_STREAM_STATE_CLOSED
        || state == AAUDIO_STREAM_STATE_UNINITIALIZED;
    if (terminal && audioCallbackActive.load(std::memory_order_acquire) == 0) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  __android_log_print(ANDROID_LOG_WARN, LOG_TAG, "AAudio: stop timed out (state=%d active=%d)",
      (int)state, audioCallbackActive.load(std::memory_order_acquire));
}

// Starting a stopped/just-opened callback stream needs no pre-start writes (which a STOPPED stream
// would reject): AAudio invokes the data callback and the callback emits silence until samples arrive.
static auto startAudioLocked() -> void {
  if (!audioStream) return;
  aaudio_stream_state_t state = AAudioStream_getState(audioStream);
  if (state == AAUDIO_STREAM_STATE_STARTING || state == AAUDIO_STREAM_STATE_STARTED) return;
  int32_t bufferSize = AAudioStream_getBufferSizeInFrames(audioStream);
  audioPrimeSilenceFrames.store(bufferSize > 0 ? bufferSize * 2 : 1024, std::memory_order_relaxed);
  AAudioStream_requestStart(audioStream);
}

static auto closeAudioLocked() -> void {
  if (!audioStream) return;
  AAudioStream* oldStream = audioStream;
  stopAudioLocked(600);
  AAudioStream_close(oldStream);
  audioStream = nullptr;
  audioStreamOpenFlag.store(false, std::memory_order_release);
  audioReconnectRequested.store(false, std::memory_order_relaxed);
  // After close(), wait briefly for AAudio's internal dispatch thread to wind down without
  // dereferencing the freed stream pointer.
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
}

auto openAudio() -> bool {
  std::lock_guard<std::mutex> lock(audioDeviceMutex);
  return openAudioLocked();
}

auto audioOpen() -> bool { return audioStreamOpenFlag.load(std::memory_order_acquire); }

auto setAudioPull(AudioPull pull) -> void { audioPullFn.store(pull, std::memory_order_release); }
auto audioCallbackDriven() -> bool { return true; }
auto audioCallbackUnderruns() -> std::int64_t {
  return audioCallbackUnderrunsCount.load(std::memory_order_relaxed);
}

auto audioPoll() -> void {
  if (!audioReconnectRequested.exchange(false, std::memory_order_acq_rel)) return;
  std::lock_guard<std::mutex> lock(audioDeviceMutex);
  __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "AAudio: reopening after stream error");
  closeAudioLocked();
  if (!openAudioLocked()) {
    __android_log_print(ANDROID_LOG_WARN, LOG_TAG, "AAudio: reopen failed");
  }
}

auto writeAudio(const float* samples, int frames) -> int {
  // Callback-driven on Android; the runner never calls writeAudio here.
  (void)samples;
  (void)frames;
  return -1;
}

auto pauseAudio(bool paused) -> void {
  std::lock_guard<std::mutex> lock(audioDeviceMutex);
  if (!audioStream) return;
  if (paused) stopAudioLocked();
  else startAudioLocked();
}

auto closeAudio() -> void {
  std::lock_guard<std::mutex> lock(audioDeviceMutex);
  closeAudioLocked();
}

auto audioUnderruns() -> std::int64_t {
  std::lock_guard<std::mutex> lock(audioDeviceMutex);
  if (audioStream) {
    int64_t count = AAudioStream_getXRunCount(audioStream);
    if (count >= 0) lastUnderruns = count;
  }
  return lastUnderruns;
}

auto loadVulkan(const char* customDriverPath, const char* nativeLibraryDir, const char* tempPath) -> bool {
  auto syncLoader = [&]() {
    std::lock_guard<std::mutex> hostVkLock(hostVkMutex);
    hostVkPresenter.onLoaderChanged(vulkanLoader());
  };
  if (!customDriverPath || !customDriverPath[0]) {
    const bool ok = ::Vulkan::Context::init_loader(nullptr, true);
    syncLoader();
    return ok;
  }

  std::string path = customDriverPath;
  auto lastSlash = path.find_last_of('/');
  std::string driverDir = lastSlash == std::string::npos ? "" : path.substr(0, lastSlash + 1);
  std::string driverFile = lastSlash == std::string::npos ? path : path.substr(lastSlash + 1);

  // HACK: Some drivers expect libvulkan.so.1, but Android only provides libvulkan.so
  std::string libVulkan1 = std::string(tempPath ? tempPath : "") + "/libvulkan.so.1";
  if (access(libVulkan1.c_str(), F_OK) == -1) {
    symlink("/system/lib64/libvulkan.so", libVulkan1.c_str());
    __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "adrenotools: Created symlink libvulkan.so.1 -> /system/lib64/libvulkan.so");
  }

  // Flags: CUSTOM (1) | FILE_REDIRECT (2) = 3
  void* vulkanModule = adrenotools_open_libvulkan(RTLD_NOW, 3, nullptr, nativeLibraryDir, driverDir.c_str(), driverFile.c_str(), tempPath, nullptr);
  if (!vulkanModule) {
    __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "adrenotools: Failed to load custom driver! dlerror: %s", dlerror());
    ::Vulkan::Context::init_loader(nullptr, true);
    syncLoader();
    return false;
  }
  auto gipa = (PFN_vkGetInstanceProcAddr)dlsym(vulkanModule, "vkGetInstanceProcAddr");
  if (!gipa) {
    __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "adrenotools: Failed to resolve vkGetInstanceProcAddr from custom driver! dlerror: %s", dlerror());
    ::Vulkan::Context::init_loader(nullptr, true);
    syncLoader();
    return false;
  }
  __android_log_print(ANDROID_LOG_INFO, LOG_TAG, "adrenotools: Successfully resolved vkGetInstanceProcAddr");
  ::Vulkan::Context::init_loader(gipa, true);
  syncLoader();
  return true;
}

auto vulkanLoader() -> void* {
  return (void*)::Vulkan::Context::get_instance_proc_addr();
}

}
