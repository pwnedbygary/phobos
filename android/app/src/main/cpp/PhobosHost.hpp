#pragma once
#include <cstdint>

#if defined(__ANDROID__)
struct ANativeWindow;
#endif

// What the runner needs from the platform it runs on: a surface to present frames to, an audio
// device, and a Vulkan loader. PhobosHostAndroid.cpp implements them with ANativeWindow, AAudio and
// libadrenotools; desktop/PhobosHostDesktop.cpp with SDL and the system Vulkan loader.
namespace phobos::host {

// Which producer currently owns the shared window: none, the CPU lock/unlock path, the shared host
// Vulkan blit presenter, or a core's Vulkan swapchain (which connects to the window's BufferQueue
// and must not be disturbed by ANativeWindow_lock until its surface is destroyed).
enum class WindowOwner : std::uint8_t { None, Cpu, HostVulkan, Vulkan };

// One frame of window pixels: 0xAABBGGRR words (RGBA bytes), `stride` words per line.
struct Frame {
  std::uint32_t* pixels = nullptr;
  std::uint32_t stride = 0;
};

enum class LockResult {
  NoSurface,
  Locked,
  // The surface would not take the requested size or format; the next lockFrame() asks again.
  Rejected,
};

auto surfaceReady() -> bool;
// Called on the video thread with the runner's window mutex held; unlockFrame() presents.
auto lockFrame(std::uint32_t width, std::uint32_t height, Frame& frame) -> LockResult;
auto unlockFrame() -> void;
auto hintFrameRate(double hz) -> void;
// A core's Vulkan renderer is taking over or handing back the shared surface: forget the CPU producer's cached
// buffer geometry so its next lockFrame() re-requests it after the swapchain disconnects/reconnects.
auto forgetWindowGeometry() -> void;
// Explicit window producer ownership (Android implements it; desktop is a no-op). setWindow()
// resets it to None when the window becomes null, the ANativeWindow pointer changes, or the
// logical surface generation token changes (same-pointer ABA safety).
auto setWindowOwner(WindowOwner owner) -> void;
auto windowOwner() -> WindowOwner;
// A core's Vulkan renderer is about to connect to the shared window (or unloading is tearing it
// down): let go of the shared host Vulkan presenter's surface first (Android implements it;
// desktop is a no-op).
auto releasePresenterSurface() -> void;

// 48 kHz interleaved stereo float. writeAudio() blocks while the device buffer is full, for up to
// 20 ms, and returns the frames it took (0 or less: the caller drops the rest of the chunk).
auto openAudio() -> bool;
auto audioOpen() -> bool;
auto writeAudio(const float* samples, int frames) -> int;
auto pauseAudio(bool paused) -> void;
auto closeAudio() -> void;
auto audioUnderruns() -> std::int64_t;

// Android's AAudio stream runs a real-time data callback: the runner installs a pull function that the
// callback calls to fill each buffer (it must be lock-free and allocation-free). Desktop keeps the
// blocking writeAudio() path and ignores the pull function.
using AudioPull = int (*)(float* samples, int frames);
auto setAudioPull(AudioPull pull) -> void;
auto audioCallbackDriven() -> bool;
// Called from the emulation thread each frame: reopens the device if AAudio reported a disconnect/error.
auto audioPoll() -> void;
auto audioCallbackUnderruns() -> std::int64_t;

// Points parallel-RDP's loader at the Vulkan driver for the next N64 session.
auto loadVulkan(const char* customDriverPath, const char* nativeLibraryDir, const char* tempPath) -> bool;
// The vkGetInstanceProcAddr the last loadVulkan() loaded (the custom driver's, or the system loader's), for the
// PSP's Vulkan renderer; null if none loaded.
auto vulkanLoader() -> void*;

#if defined(__ANDROID__)
// Takes ownership of `window` (released when replaced); `generation` is the UI's logical surface token.
auto setWindow(ANativeWindow* window, std::int64_t generation) -> void;
#endif

}
