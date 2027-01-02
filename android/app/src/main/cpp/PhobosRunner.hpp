#pragma once
#include <ares/ares.hpp>
#include <array>
#if defined(__ANDROID__)
#include <jni.h>
#endif

namespace ares {
  using namespace nall;
  using namespace nall::primitives;

  extern Node::System root;
  extern bool isPaused;

  enum class LogLevel : s32 {
    Trace = 0,
    Debug = 1,
    Info  = 2,
    Warn  = 3,
    Error = 4,
    Fatal = 5,
    None  = 6
  };

  struct LogEntry {
    LogLevel level;
    string message;
  };

  struct PerformanceStats {
    f64 fps;
    f64 frameTime; // ms
    s32 activeCore;
    s32 pipelineFailures;
    bool isAdrenoDriver;
    s32 emuTid;      // emulation thread id (for per-thread CPU sampling)
    f64 targetFps;   // core's native refresh rate
    s64 playTimeMs;  // unpaused run time since the game's emulation thread started
    u32 renderWidth;  // actual pixel resolution of the running renderer/frame output (0 before first frame)
    u32 renderHeight;
  };

  // Logical size of the last presented frame after the core's pixel-aspect
  // correction (0 x 0 before the first frame of a game).
  struct VideoGeometry {
    f32 width;
    f32 height;
  };

  auto initialize(const char* systemName, const char* uri, const char* romName) -> bool;
  auto unloadSystem() -> void;
  auto setPause(bool paused) -> void;
  auto setEmulationRunning(bool running) -> void;
  auto runFrame() -> void;
  auto setFastForward(bool enabled) -> void;
  auto setFastForwardSpeed(f32 speed) -> void;
  auto setSlowMotion(f32 speed) -> void;
  auto setNgcdLoadSpeed(s32 speed) -> void;
  auto setZxLoadSpeed(s32 speed) -> void;
  auto setMsxLoadSpeed(s32 speed) -> void;
  auto setZxTapeAuto(bool enabled) -> void;
  auto setN64DebugLogging(bool enabled) -> void;
  auto saveState(const char* path) -> bool;
  // 1 saved, 0 nothing to save (a game that ended by itself, a core stuck in a frame for two seconds), -1 not
  // written.
  auto trySaveState(const char* path) -> int;
  auto loadState(const char* path) -> bool;
  auto getSaveFiles() -> std::vector<string>;
  auto getButtonNames() -> std::vector<string>;
  auto flushSaves() -> void;
  // A screenshot's picture, upright (a WonderSwan held upright turned as the window shows it), red in the high byte as
  // the PNG encoder and Android's bitmaps take it (0xAARRGGBB).
  struct ScreenshotPicture {
    std::vector<u32> pixels;
    u32 width = 0;
    u32 height = 0;
  };
  // The picture a screenshot takes now: false when there's none (no frame yet; the PSP's or the N64's unreadable).
  auto captureScreenshot(ScreenshotPicture& picture) -> bool;
  // [picture] as a PNG at [path]: false unless all of it got there (the file couldn't be opened, or a disk filled).
  auto writeScreenshot(const ScreenshotPicture& picture, const char* path) -> bool;
  // Both at once.
  auto takeScreenshot(const char* path) -> bool;
  auto setFastBoot(bool enabled) -> void;
  auto setAutoSaveMemory(bool enabled) -> void;
  auto setAutoLoadMemory(bool enabled) -> void;
  auto setSkipBootRom(bool enabled) -> void;
  auto resetSystem() -> void;
  auto frameAdvance() -> void;
  auto dumpNgGfx(const char* dir) -> void;
  auto setMuteAudio(bool muted) -> void;
  auto setShader(const char* path) -> bool;
  auto setRegion(s32 regionIndex) -> void;
  auto setN64Renderer(s32 mode) -> void;
  auto setN64Upscale(s32 factor) -> void;
  auto setN64Recompiler(bool enabled) -> void;
  auto setPs1Recompiler(bool enabled) -> void;
  // PlayStation Run-Ahead: 0 off, 1 or 2 look-ahead frames; applied live at the next frame boundary.
  auto setPs1RunAhead(s32 frames) -> void;
  // PlayStation renderer ("Software" default or "Vulkan") and Vulkan internal resolution 1x-4x.
  // Applied live at the next frame boundary when the core permission allows it.
  auto setPs1Renderer(const char* renderer) -> void;
  auto setPs1InternalResolution(s32 scale) -> void;
  // PS1 optional texture filtering: mode 0 Nearest, 1 Bilinear, 2 Bilinear (3D only); aniso 0/2/4/8/16.
  auto setPs1TextureFilter(s32 mode) -> void;
  auto setPs1Anisotropy(s32 aniso) -> void;
  auto setN64ExpansionPak(bool enabled) -> void;
  auto setN64DisableVIProcessing(bool enabled) -> void;
  auto setN64WeaveDeinterlacing(bool enabled) -> void;
  auto setN64SupersampleScanout(bool enabled) -> void;
  auto setN64ViOverclock(s32 percent) -> void;
  auto setN64CountPerOp(s32 value) -> void;
  auto setN64CpuOverclock(s32 factor) -> void;
  auto setN64AsyncRdp(bool enabled) -> void;
  auto setN64ClampScissorToVi(bool enabled) -> void;
  auto setN64FasterSync(bool enabled) -> void;
  auto setN64SkipCaches(bool enabled) -> void;
  auto setN64RspTaskMode(bool enabled) -> void;
  auto setN64RspOverclock(s32 factor) -> void;
  auto setPinFastestCore(bool enabled) -> void;
  auto setBusyWaitPacing(bool enabled) -> void;
  auto setVideoSettings(bool overscan, bool colorEmulation, bool interframeBlending) -> void;
  // Settings → Video "Pixel Accuracy": SNES, GBA and WonderSwan render dot-accurate instead of by
  // scanline. Applies on the next game load (the cores read it as their system loads).
  auto setPixelAccuracy(bool enabled) -> void;
  auto setN64Pak(const char* pakName) -> void;
  // Resolved Player 1 N64 pak for the currently loaded N64 game:
  // "None", "Rumble Pak", "Controller Pak", or "" when no N64 game is loaded.
  auto getActiveN64Pak() -> const char*;
  auto getRumbleState() -> bool;
  // Packed motor intensities: strong in the high 16 bits, weak in the low 16 bits.
  auto getRumbleMotors() -> u32;
  auto setPs1AnalogMode(bool enabled) -> void;
  auto togglePs1AnalogMode() -> bool;
  // DualShock controller feel (percent values clamped 100..150 / 0..30), applied live at the next poll.
  auto setPs1ControllerFeel(s32 sensitivityPercent, s32 deadzonePercent, bool analogInDigitalMode) -> void;
  auto setPs1AnalogSensitivity(s32 sensitivityPercent) -> void;
  auto setPs1AnalogDeadzone(s32 deadzonePercent) -> void;
  auto setPs1AnalogInDigitalMode(bool enabled) -> void;
  // Tri-state debug.phobos.display.prefer_high_refresh override: -1 unset, 0 off, 1 on.
  auto getDisplayPreferHighRefreshOverride() -> s32;
  auto setStickToDpad(bool enabled) -> void;
  auto setLogLevel(s32 level) -> void;
  auto setRomFd(s32 fd) -> void;
  auto setSecondaryRomFd(s32 fd) -> void;
  // A file the next load (or disc change) opens by path where it is, instead of copying the descriptor's.
  auto setRomPath(const char* path) -> void;
  auto setSecondaryRomPath(const char* path) -> void;
  auto setTempFilePath(const char* path) -> void;
  auto setLoadDiskImageToRam(bool enabled) -> void;
  auto setOrientationMode(bool vertical) -> void;
  auto setHomePath(const char* path) -> void;
  auto setSavesPath(const char* path) -> void;
  // The folder name for the next game's PS1 memory cards (its name without the disc number).
  auto setMemoryCardKey(const char* key) -> void;
  // The PSP's memory stick: a folder the user picked, or empty for the shared one in the saves folder.
  auto setPspMemoryStickPath(const char* path) -> void;
  // The PSP's system fonts: the folder holding the user's copies of their PSP's flash0 fonts, or empty for none.
  auto setPspFontsPath(const char* path) -> void;
  // How many threads draw the PSP's pictures (its core's "GE Threads"): 0 for all cores but one. Applies immediately.
  auto setPspDrawingThreads(s32 threads) -> void;
  // Who draws the PSP's pictures (its core's "Renderer", as a game starts): 0 the software renderer, 1 Vulkan's
  // (accurate), 2 Vulkan's fast mode.
  auto setPspRenderer(s32 renderer) -> void;
  // The Vulkan renderer's internal resolution (its core's "Resolution"): 1, the PSP's, to 10 times. Applies immediately.
  auto setPspResolution(s32 scale) -> void;
  // Whether the PSP's pictures are drawn on a thread of their own, alongside the game's work (its core's "GE Thread"):
  // 0 Off, 1 On. Applies immediately.
  auto setPspGraphicsOverlap(s32 mode) -> void;
  // With it On, on a phone whose cores aren't alike: its thread on the fastest core and the emulation thread on the
  // next (GeThreadPlacement.hpp), each frame; off by default.
  auto setPspThreadPlacement(bool enabled) -> void;
  // The GE timed as a real PSP's (its core's "GE Timing" "PSP", as a game starts), or by Sony's peak rates ("Fast").
  auto setPspGeTiming(bool psp) -> void;
  // File requests at host speed (its core's "File I/O" "Fast", experimental); applies immediately.
  auto setPspFastFileIo(bool fast) -> void;
  // What the PSP's core has to tell the user, once (its Vulkan renderer couldn't start, or stopped): taken, and put
  // in the log; empty if nothing.
  auto takePspNotice() -> std::string;
  // The PSP's system dialog waiting for the player (docs/psp-core.md, part 73): its request's number (0: none), the
  // request in the core's byte form (empty: none), and the answer to it in that form (false: not this request's).
  // Any thread.
  auto pspDialogId() -> u32;
  auto pspDialog() -> std::vector<u8>;
  auto answerPspDialog(const std::vector<u8>& answer) -> bool;
  // The whole multiple the PSP's picture is drawn at in the window (1 to 4), so the compositor scales it little.
  auto setPictureMultiple(s32 multiple) -> void;
  auto setVulkanCachePath(const char* path) -> void;
  auto setNativeLibraryDir(const char* path) -> void;
  auto setFirmwarePath(const char* path) -> void;
  auto mapFirmwareFile(const char* name, const char* path) -> void;
  // Firmware keys [system] can't start without that aren't set ("fw_mcd" for any Mega CD BIOS);
  // empty when nothing is missing or the system has no such check.
  auto missingFirmware(const char* system) -> std::vector<string>;
  // Why the last initialize() failed, when the game's medium said (a sentence for the player); empty otherwise.
  auto lastLoadProblem() -> string;
  // Whether the file at [path] is a PSP game by what's in it, as mia's PSP medium tells (the PlayStation's games share
  // .iso, .chd and .pbp with the PSP's): an ISO for a "PSP GAME", a DVD's CHD, a PSP program's EBOOT.PBP or ELF.
  auto isPspGame(const char* path) -> bool;
  auto setCustomDriverPath(const char* path) -> void;
  auto loadSecondaryRom(const char* systemName, const char* uri) -> bool;
  // The sides of the LaserActive disc being played (its .mmi's media, in order); empty for other systems.
  auto laserdiscSides() -> std::vector<string>;
  // Puts [side] of the LaserActive disc in the tray, or takes the disc out for ""; false without one.
  auto setLaserdiscSide(const char* side) -> bool;
#if defined(__ANDROID__)
  auto setSurface(JNIEnv* env, jobject surface, jint generation) -> void;
  auto takePs1Notice() -> std::string;
#endif
  auto getNewLogs() -> std::vector<LogEntry>;
  auto isFirstFrameRendered() -> bool;
  auto setInput(f32 lx, f32 ly, f32 rx, f32 ry, s32 buttons) -> void;
  auto setInputWithEventTime(f32 lx, f32 ly, f32 rx, f32 ry, s32 buttons, s64 eventTimeMs) -> void;
  /** Whether debug.phobos.ps1.input_latency_log is on for the loaded game (read-only UI gate). */
  auto ps1InputLatencyEnabled() -> bool;
  auto setKeyboardKey(const char* label, bool pressed) -> void;
  // Lets go of every key setKeyboardKey() holds and every ZX gamepad scheme key, as unloading a game does.
  auto clearOnScreenKeys() -> void;
  auto playTape() -> bool;
  // The ZX Spectrum tape: {in, playing, position ms, length ms}.
  auto getZxTapeState() -> std::array<s32, 4>;
  auto setZxTapePlaying(bool play) -> void;
  auto rewindZxTape() -> void;
  // The MSX tape: [in, playing, position ms, length ms]; the motor relay plays it, this winds it back.
  auto getMsxTapeState() -> std::array<s32, 7>;
  auto rewindMsxTape() -> void;
  auto setMsxTape(bool data) -> void;
  auto setMsxTapeRecord(bool armed) -> void;
  auto setZxControlScheme(s32 scheme) -> void;
  auto setZxStickToKeys(bool enabled) -> void;
  auto setZxReversePitch(bool enabled) -> void;
  auto setZxKeyBinding(const char* label, s32 bit) -> void;
  auto setZxTapeMuted(bool muted) -> void;
  auto getPerformanceStats() -> PerformanceStats;
  // Most recent frame-to-frame intervals in ms, oldest first; returns how many were written.
  auto getFrameTimes(f32* out, u32 capacity) -> u32;
  auto getVideoGeometry() -> VideoGeometry;
  /** The core's refresh-rate hint (live atomic; not the UI's polled stats copy). */
  auto getRefreshRateHint() -> f64;
}
