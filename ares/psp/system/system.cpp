#include <algorithm>
#if defined(__ANDROID__)
  #include <android/native_window.h>
#endif

namespace ares::PlayStationPortable {

namespace {
  //The actual pixel resolution the renderer is producing frames at (0x0 before the first frame), packed
  //width/height into one atomic so a live resolution change is always read as a coherent pair.
  std::atomic<u64> pspRenderResolution{0};
  auto setRenderResolution(u32 width, u32 height) -> void {
    pspRenderResolution.store((u64)width << 32 | height, std::memory_order_relaxed);
  }
  auto clearRenderResolution() -> void {
    setRenderResolution(0, 0);
  }
}

auto renderResolution(u32& width, u32& height) -> bool {
  const u64 resolution = pspRenderResolution.load(std::memory_order_relaxed);
  width = (u32)(resolution >> 32);
  height = (u32)resolution;
  return width && height;
}

auto enumerate() -> std::vector<string> {
  return {"[Sony] PlayStation Portable"};
}

auto load(Node::System& node, string name) -> bool {
  auto list = enumerate();
  if(std::find(list.begin(), list.end(), name) == list.end()) return false;
  return system.load(node, name);
}

//What the front end tells the core before loading: "Memory Stick", the host folder standing for ms0:; "Fonts", the
//host folder holding the PSP's system fonts (the .pgf files of the owner's own PSP's flash0:/font), none for a PSP
//without them; "Recompiler", "true" to run the CPU's recompiler (the default) or "false" to run the interpreter
//alone; "GE Threads", how many threads draw the GE's pictures (ge/threads.cpp), 0 (the default) for one fewer than
//the host has cores, 1 for the GE's own alone, and no more than twice the host's cores, nor 64 (more would only wait
//their turn). Every count draws the very same pixels. "Renderer", who draws them: "Software" (the default, the exact
//one), or "Vulkan" (the app's and the runner's one GPU renderer: its fast mode, ge/gpu: docs/psp-gpu-renderers.md, the
//GPU transforming 3D vertices itself, filtering with its own units and blending itself: close, much faster; the core's
//accurate mode, the CPU transforming and lighting and the shader blending, is "Vulkan (accurate)", the tests' and a
//developer property's, and "Vulkan (fast)" is the same fast mode under its old name), taken at the next power
//on. "Resolution", the
//Vulkan renderer's internal resolution: 1 (the default), the PSP's own, the exact native mode, to 10 times it each
//way; applied live to a running game by applyResolution(), kept for the next Vulkan load in Software mode.
//"Renderer Check", "Fail" to have the Vulkan renderer's start-up check fail as if the
//GPU drew wrong (a front end's debug switch, to see the software renderer take over and the owner told). "Late
//Frames", "true" for a host that reads the GPU's frames back to show them but can take them a frame or two late:
//nothing is waited for each frame, as when the GPU presents on Android's window (the runner, to time it so).
//"Pipeline Cache", a host file the Vulkan renderer keeps its pipelines in between sessions (none: made afresh each
//game, a stutter the first time each is met). "Dialogs", "true" for a host that shows the system's dialogs itself
//(dialogID(), dialog(), answer(); taken at the next power on): a message, the keyboard and the save dialogs that ask
//the player wait for its answer; without it (the default) they're answered at once, as they always were. "GE
//Timing", "PSP" (the default, the owner's choice) for the GE to take the time the owner's PSP took over the same work
//(docs/psp-core.md, part 106), or "Fast" for Sony's peak rates, which games' lists take a PSP 4 to 12 times longer
//than (part 103); taken at the next power on (Kernel::geTime()). With "GE Thread" On, either way, the GE thread keeps
//the GE's pipeline and the emulation thread its times (part 111, Kernel::GeRun). "File I/O", "Fast" (the experimental
//choice; the default, "PSP") for file requests to take no device time at all, instead of the disc's 1,375,000 bytes a
//second and the memory stick's 4,000,000: loads, saves and installs run at the host's speed, not a PSP's
//(Kernel::fastFileIo, async.cpp and io.cpp); applied live by applyFastFileIo() (and taken at power on).
auto option(string name, string value) -> bool {
  if(name == "Memory Stick") system.memoryStick = value;
  if(name == "Fonts") system.fonts = value;
  if(name == "Recompiler") system.recompile = value.boolean();
  if(name == "GE Threads") system.geThreads = std::min<u64>(value.natural(), System::MostGeThreads);
  if(name == "GE Thread") system.geThread = value == "On" ? "On" : "Off";
  if(name == "Renderer") {
    //("Vulkan" is the GPU renderer's one mode now: the fast one. The core's older accurate mode is still there for the
    //tests and a developer property, asked for by its name, "Vulkan (accurate)"; "Vulkan (fast)" is the old name of the
    //same mode, kept for the runner's own commands.)
    system.renderer = value == "Vulkan" || value == "Vulkan (fast)" ? "Vulkan (fast)"
                    : value == "Vulkan (accurate)" ? "Vulkan" : "Software";
  }
  if(name == "Resolution") system.resolution = std::clamp<u64>(value.natural(), 1, 10);
  if(name == "Renderer Check") system.failCheck = value == "Fail";
  if(name == "Late Frames") system.lateFrames = value.boolean();
  if(name == "Pipeline Cache") system.pipelineCache = value;
  if(name == "Dialogs") system.dialogs = value.boolean();
  if(name == "GE Timing") system.gePspTiming = value != "Fast";
  if(name == "GE Cache Timing") system.geCacheTiming = value.boolean();
  if(name == "File I/O") system.fastFileIo = value == "Fast";
  return true;
}

auto vulkanLoader(void* getInstanceProcAddr) -> void {
  system.vulkanLoader = getInstanceProcAddr;
}

auto window(void* window) -> void {
  std::lock_guard lock{system.windowMutex};
  if(window == system.hostWindow) return;
  System::hold(window, true);
  System::hold(system.hostWindow, false);
  system.hostWindow = window;
}

auto presenting() -> bool {
  return system.presents;
}

//The picture presented last kept for shot() at once where it came from a target: the GPU's runs waited for, which
//keeps each one's shot (a frame or two later otherwise). Between frames alone, the host holding the core: the frame's
//drawing is done by then (GE::drawer()), and once the GE thread has drained (it presents at frames' ends, a frame
//behind at most) nothing else uses the GPU. A GE thread that doesn't drain within two seconds leaves the shot be.
auto settle() -> void {
  auto& thread = system.geThreading;
  if(thread && !thread->drainBy(std::chrono::steady_clock::now() + std::chrono::seconds(2))) return;
  if(!system.gpu || !system.presents) return;
  std::lock_guard lock{system.shotMutex};
  if(!system.presentedFromTarget) return;
  system.gpu->settle();
  system.gpu->shot(system.shotPixels, system.shotWidth, system.shotHeight, system.shotFormat);
}

//(narrowed to its frame buffer's format and widened again, as GPU::picture() makes them)
auto shot(std::vector<u32>& pixels, u32& width, u32& height) -> bool {
  std::lock_guard lock{system.shotMutex};
  if(system.shotPixels.empty()) return false;
  pixels = system.shotPixels, width = system.shotWidth, height = system.shotHeight;
  for(auto& pixel : pixels) {
    pixel = 0xff00'0000 | (widenTarget(narrowTarget(pixel, system.shotFormat), system.shotFormat) & 0xff'ffff);
  }
  return true;
}

//Live graphics settings for a running game (PlayStationPortable::applyResolution, applyDrawingThreads,
//applyGraphicsOverlap): called on the emulation thread between frames (the host holding the core), they take effect
//from the next frame. The screen's size (shown) is kept as it is: System::show() lays every picture out within
//480x272 times shown (at = min(shown, gpu->resolution())), so a new resolution never overruns its pixels.
auto applyResolution(u32 scale) -> void {
  scale = std::clamp<u32>(scale, 1, 10);
  system.resolution = scale;
  if(!system.gpu || !system.gpu->ready() || !system.gpu->backend) return;
  u32 wanted = std::clamp<u32>(scale, 1, system.gpu->backend->mostScale);
  if(system.gpu->resolution() == wanted) return;
  if(system.geThreading) system.geThreading->drain();
  auto& active = system.geThreading ? system.renderGE : system.ge;
  active.settleAll();
  system.gpu->finish(active);
  system.gpu->resolution(scale);
  u32 actualScale = system.gpu->resolution();
  setRenderResolution(480 * actualScale, 272 * actualScale);
  //The screenshot kept for shot() was in the old resolution's target: let it go so a paused shot can't return it.
  {
    std::lock_guard lock{system.shotMutex};
    system.shotPixels.clear();
    system.shotWidth = 0;
    system.shotHeight = 0;
    system.presentedFromTarget = false;
  }
  system.report(false, "the PSP's resolution changed live to " + std::to_string(system.gpu->resolution()) + "x" +
                (system.gpu->resolution() < scale ? " (the most this GPU takes)" : ""));
}

auto applyDrawingThreads(u32 threads) -> void {
  system.geThreads = std::min(threads, System::MostGeThreads);
  u32 cores = std::thread::hardware_concurrency();  //(0 where the host can't tell)
  u32 most = std::min(cores ? 2 * cores : System::MostGeThreads, System::MostGeThreads);
  u32 count = system.geThreads ? std::min(system.geThreads, most) : std::max(1u, cores ? cores - 1 : 1);
  if(system.geThreading) {
    system.geThreading->drain();
    system.renderGE.setThreads(count);
  } else {
    system.ge.setThreads(count);
  }
  system.report(false, "the PSP's drawing threads changed live to " + std::to_string(count));
}

auto applyGraphicsOverlap(bool on) -> void {
  system.geThread = on ? "On" : "Off";
  if(on == (bool)system.geThreading) return;
  if(system.geThreading) system.geThreading->drain();
  auto& active = system.geThreading ? system.renderGE : system.ge;
  active.settleAll();
  if(system.gpu && system.gpu->ready()) system.gpu->finish(active);
  system.threadGE(on);
  system.report(false, on ? "the PSP's GE thread turned on live" : "the PSP's GE thread turned off live");
}

//Live "File I/O" choice: fileWait() and asyncDuration() read Kernel::fastFileIo on the emulation thread; updating
//both copies at a frame boundary changes future requests without disturbing already-pending ones. A state saved
//under one choice still checks/loads under either (serialization.cpp bounds waits with asyncDurationPsp()).
auto applyFastFileIo(bool fast) -> void {
  system.fastFileIo = fast;
  system.kernel.fastFileIo = fast;
  system.report(false, fast ? "PSP file I/O switched to Fast (host speed) live"
                            : "PSP file I/O switched to PSP device timing live");
}

//A reference to the host's window taken (held) or let go of (Android's ANativeWindow; elsewhere there's none).
auto System::hold(void* window, bool held) -> void {
  if(!window) return;
  #if defined(__ANDROID__)
  if(held) ANativeWindow_acquire((ANativeWindow*)window);
  else ANativeWindow_release((ANativeWindow*)window);
  #endif
}

//The host's window, if it's changed, given to the GPU (its swapchain made on it as it's next shown on), the one before
//let go of once the GPU has: on the thread whose the GPU is (the emulation thread, or the GE thread at a frame's end),
//the GPU called with the lock let go of, so that the host's thread handing a window over never waits for the GPU.
auto System::handWindow() -> void {
  void* window;
  {
    std::lock_guard lock{windowMutex};
    if(!gpu || hostWindow == gpuWindow) return;
    window = hostWindow;
    hold(window, true);
  }
  gpu->window(window);
  hold(gpuWindow, false);
  std::lock_guard lock{windowMutex};
  gpuWindow = window;
}

auto notice() -> string {
  std::lock_guard lock{system.noticeLock};
  string text = system.pendingNotice.c_str();
  system.pendingNotice.clear();
  return text;
}

auto dialogID() -> u32 {
  return system.kernel.dialogShownID();
}

auto dialog() -> Kernel::DialogRequest {
  return system.kernel.dialogShown();
}

auto answer(const Kernel::DialogAnswer& answer) -> bool {
  return system.kernel.dialogAnswer(answer);
}

auto dialogBytes() -> std::vector<u8> {
  auto request = system.kernel.dialogShown();
  return request.id ? Kernel::dialogBytes(request) : std::vector<u8>{};
}

auto answer(const std::vector<u8>& bytes) -> bool {
  Kernel::DialogAnswer given;
  return Kernel::dialogAnswerFrom(bytes, given) && system.kernel.dialogAnswer(given);
}

System system;

auto System::game() -> string {
  if(gamePak && gamePak->attribute("title")) return gamePak->attribute("title");
  return "(no game inserted)";
}

//One frame: the controls in, the game run for a frame's time, the frame and its sound out.
auto System::run() -> void {
  controls.poll();
  kernel.controller.buttons = controls.buttons();
  kernel.controller.analogX = controls.stick(controls.x);
  kernel.controller.analogY = controls.stick(controls.y);
  kernel.controller.rightX = controls.stick(controls.rightX);
  kernel.controller.rightY = controls.stick(controls.rightY);
  if(!kernel.exited) kernel.run(Kernel::VblankCycles);
  frames++;
  if(++framesSinceKept >= 600) framesSinceKept = 0, keepPipelines();

  //The frame's picture. With the GE on its thread, that thread takes it as it comes to the frame's end, everything
  //before it drawn, and the screen gets the newest it has taken: this frame's, or one a frame behind, the emulation
  //thread waiting only where the thread is further behind (or for this frame's own: exactFrame, and where there's
  //none yet to show). Else here, as the GE has it at this point (with the GE on its thread, where that thread can't
  //take it, once it has drawn everything handed to it: ge/thread.hpp).
  auto showing = kernel.showing();
  if(geThreading && onThread(showing)) {
    geThreading->frame({frames, showing.frameBuffer, showing.bufferWidth, showing.pixelFormat, showing.width,
                        showing.height});
    geThreading->waitFrames(exactFrame || !shownPicture.number ? 0 : 1);
    std::lock_guard lock{frameMutex};
    if(readyPicture.number > shownPicture.number) std::swap(readyPicture, shownPicture);
  } else {
    GE& drawing = ge.drawer();
    endFrame(showing, shownPicture, drawing, [&](std::vector<u32>& pixels) { kernel.picture(pixels); });
    shownPicture.number = frames;
  }
  show(shownPicture);
  speak();
}

//A frame's end, as the GE drawing has it: on the thread whose the GPU is then (the emulation thread, or the GE
//thread at the frame's record: frameEnded()). Where the GPU presents on the host's window itself, the frame is shown
//there (present()); else its picture comes straight from the hardware renderer's picture of the frame buffer where
//the GPU drew it (GPU::picture(): VRAM's pages stay the GPU's), at the screen's size where the GPU draws larger, else
//from memory's VRAM (memoryPicture: the kernel's, which finishes what the GPU drew there).
auto System::endFrame(const Kernel::Shown& showing, FramePicture& picture, GE& drawing,
                      const std::function<auto (std::vector<u32>&) -> void>& memoryPicture) -> void {
  picture.presented = present(showing, drawing, picture.pixels, memoryPicture);
  presents = picture.presented;
  if(picture.presented) return;
  bool drawn = false;
  u32 at = 1;  //(the picture's size, times the PSP's)
  if(drawing.renderer && gpu && showing.frameBuffer) {
    u32 physical = showing.frameBuffer & 0x1fff'ffff;  //(VRAM's first copy alone: the others aren't the same bytes)
    at = std::min(shown, gpu->resolution());
    if(physical >= Memory::VRAMBase && physical - Memory::VRAMBase < Memory::VRAMSize) {
      u32 offset = physical - Memory::VRAMBase, format = showing.pixelFormat & 3;
      if(lateFrames && !exactFrame) {
        drawn = late(offset, showing.bufferWidth, format, showing.width, showing.height, picture.pixels);
        //(the GPU's shot is at the PSP's size: the screen enlarges it to its shown size, rather than waiting for a
        //full-resolution read back each frame)
        if(drawn) at = 1;
      } else {
        drawn = gpu->picture(offset, showing.bufferWidth, format, showing.width, showing.height, picture.pixels, at);
      }
    }
  }
  if(!drawn) memoryPicture(picture.pixels), at = 1;
  picture.width = showing.width, picture.height = showing.height, picture.at = at;
}

//A frame's picture on the screen. Presented on the host's window already, the screen only hands the host its turn
//(passthrough: nothing converted, nothing drawn). Else the screen's colors are the pixels' own (red in the low byte,
//then green and blue: the palette load() gives it): as picture made them (480x272 times at: the PSP has no other
//size), in the screen's 480x272 times shown, each of its pixels repeated where it's smaller; written whole every
//frame, as the screen clears what it hands back.
auto System::show(const FramePicture& picture) -> void {
  u32 scale = gpu && gpu->ready() ? gpu->resolution() : 1;
  setRenderResolution(480 * scale, 272 * scale);
  screen->setPassthrough(picture.presented);
  if(!picture.presented) {
    u64 width = u64(picture.width) * picture.at, height = u64(picture.height) * picture.at;
    u32 at = picture.at, across = 480 * shown, down = 272 * shown;
    auto output = screen->pixels().data();
    if(width * height == picture.pixels.size()) {
      for(u32 y : range(std::min<u64>(height * shown / at, down))) {
        const u32* row = &picture.pixels[y * at / shown * width];
        u32* to = &output[y * across];
        u32 columns = std::min<u64>(width * shown / at, across);
        if(at == shown) for(u32 x : range(columns)) to[x] = row[x] & 0xff'ffff;
        else for(u32 x : range(columns)) to[x] = row[x * at / shown] & 0xff'ffff;
      }
    }
  }
  screen->frame();
}

//Whether the GE thread takes the frame's picture: none to take, or memory's as of the frame's record through the
//versions of VRAM (pictureOnThread()), so a frame buffer wholly inside a copy of VRAM that keeps its bytes in order
//(the first or third). Elsewhere (main memory, whose stores the emulation thread keeps no versions of) the emulation
//thread takes it, the thread drained.
auto System::onThread(const Kernel::Shown& showing) const -> bool {
  if(!showing.frameBuffer) return true;
  u32 physical = showing.frameBuffer & 0x1fff'ffff;
  if(physical < Memory::VRAMBase || physical - Memory::VRAMBase >= Memory::VRAMWindow) return false;
  u32 copy = (physical - Memory::VRAMBase) / Memory::VRAMSize;
  u32 offset = (physical - Memory::VRAMBase) % Memory::VRAMSize;
  u64 bytes = (showing.pixelFormat & 3) == 3 ? 4 : 2;
  u64 end = offset + (u64(showing.height - 1) * showing.bufferWidth + showing.width) * bytes;
  return !(copy & 1) && end <= Memory::VRAMSize;
}

//(the GE thread's, at a frame's record) The frame's end there, as the render GE has it; its picture handed to the
//emulation thread as the newest (run()).
auto System::frameEnded(const GeThread::Frame& frame) -> void {
  Kernel::Shown showing{frame.frameBuffer, frame.bufferWidth, frame.pixelFormat, frame.width, frame.height};
  endFrame(showing, threadPicture, renderGE, [&](std::vector<u32>& pixels) { pictureOnThread(frame, pixels); });
  threadPicture.number = frame.number;
  std::lock_guard lock{frameMutex};
  std::swap(threadPicture, readyPicture);
}

//(the GE thread's, at a frame's record) Memory's picture of the frame buffer as of the record (GeThread::frameBytes()).
auto System::pictureOnThread(const GeThread::Frame& frame, std::vector<u32>& pixels) -> void {
  Kernel::Shown showing{frame.frameBuffer, frame.bufferWidth, frame.pixelFormat, frame.width, frame.height};
  auto none = [](u32, u32) -> u32 { return 0; };  //(rows wholly inside VRAM's copy: onThread())
  if(!showing.frameBuffer) return Kernel::picture(showing, pixels, nullptr, none);
  geThreading->frameBytes(frame, [&](const u8* vram) {
    auto row = [&](u32 address, u32) -> const u8* {
      return vram + ((address & 0x1fff'ffff) - Memory::VRAMBase) % Memory::VRAMSize;
    };
    Kernel::picture(showing, pixels, row, none);
  });
}

//A late frame (option "Late Frames"): the GPU takes a shot of the frame shown (GPU::shoot()), nothing waited for, and
//the newest it has finished taking is the picture, a frame or two late, as memory would keep it (picture()'s
//colors). False till there's one of this size: the frame from memory then.
auto System::late(u32 offset, u32 stride, u32 format, u32 width, u32 height, std::vector<u32>& pixels) -> bool {
  if(!gpu->shoot(offset, stride, format, width, height)) return false;
  u32 w, h, f;
  if(gpu->shot(latePixels, w, h, f)) lateWidth = w, lateHeight = h, lateFormat = f;
  if(lateWidth != width || lateHeight != height || latePixels.size() < u64(width) * height) return false;
  pixels.resize(u64(width) * height);
  for(u32 n = 0; n < pixels.size(); n++) {
    pixels[n] = 0xff00'0000 | (widenTarget(narrowTarget(latePixels[n], lateFormat), lateFormat) & 0xff'ffff);
  }
  return true;
}

//The frame presented by the GPU on the host's window itself (GPU::show(): Android's, where its Vulkan renderer has
//the window), with nothing read back: the frame buffer straight from its target, or memory's picture where the GPU
//doesn't hold it; kept for shot() too. False where the GPU doesn't present, has just given up, or couldn't put this
//frame on the window (none, as in the background, or the acquiring timed out): the screen's then, read back.
auto System::present(const Kernel::Shown& showing, GE& drawing, std::vector<u32>& pixels,
                     const std::function<auto (std::vector<u32>&) -> void>& memoryPicture) -> bool {
  handWindow();
  if(!gpu || !gpu->presents()) {
    if(gpu) gpu->letGo();  //(a GPU lost while it presented keeps the window no longer: the host draws on it)
    return false;
  }
  u32 width = showing.width, height = showing.height;
  u32 physical = showing.frameBuffer & 0x1fff'ffff;  //(VRAM's first copy alone: the others aren't the same bytes)
  bool fromTarget = false;
  if(drawing.renderer && showing.frameBuffer && physical >= Memory::VRAMBase &&
     physical - Memory::VRAMBase < Memory::VRAMSize) {
    fromTarget = gpu->show(physical - Memory::VRAMBase, showing.bufferWidth, showing.pixelFormat & 3, width, height);
  }
  if(!fromTarget) memoryPicture(pixels), gpu->show(pixels, width, height);
  if(!gpu->presents() || !gpu->presented()) return false;
  //(the picture presented last: memory's, or the newest the GPU has finished presenting from a target)
  std::lock_guard lock{shotMutex};
  presentedFromTarget = fromTarget;
  if(!fromTarget) std::swap(shotPixels, pixels), shotWidth = width, shotHeight = height, shotFormat = 3;
  else gpu->shot(shotPixels, shotWidth, shotHeight, shotFormat);
  return true;
}

auto System::speak() -> void {
  //The sound: the speakers are owed 735.7 frames a frame, the PSP's 44.1 kHz (the stream runs at that rate, and
  //ares converts it to the host's). They get every frame the kernel's channels have made up to its clock
  //(audio.cpp), then silence for any its clock didn't reach: the program ended, or nothing will run again. Its clock
  //may run a few cycles past the frame (the CPU finishes the block it's in), which owes nothing more.
  soundOwed += 44'100.0 * 1001 / 60'000;
  sound.clear();
  kernel.audioOutput(sound);
  for(u32 n = 0; n + 1 < sound.size(); n += 2) stream->frame(sound[n] / 32768.0, sound[n + 1] / 32768.0);
  soundOwed -= f64(sound.size() / 2);
  for(; soundOwed >= 1; soundOwed -= 1) stream->frame(0.0, 0.0);
  soundOwed = std::max(soundOwed, 0.0);
}

auto System::load(Node::System& root, string name) -> bool {
  if(node) unload();
  if(!unwedge(0)) {  //(a GE thread left stuck still has the machine)
    tell("The PSP's GE thread is stuck in the GPU's driver: restart the app to play again");
    return false;
  }

  node = std::make_shared<Core::System>("PlayStation Portable");
  node->setAttribute("configuration", name);
  node->setGame(std::bind_front(&System::game, this));
  node->setRun(std::bind_front(&System::run, this));
  node->setPower(std::bind_front(&System::power, this));
  node->setSave(std::bind_front(&System::save, this));
  node->setUnload(std::bind_front(&System::unload, this));
  node->setSerialize(std::bind_front(&System::serialize, this));
  node->setUnserialize(std::bind_front(&System::unserialize, this));
  root = node;
  if(!node->setPak(pak = platform->pak(node))) return false;

  //(the screen's picture as large as the GPU's is read back, up to MostShown times the PSP's, its own size the PSP's:
  //front ends lay it out as 480x272)
  shown = renderer != "Software" ? std::min(resolution, MostShown) : 1;
  screen = node->append<Node::Video::Screen>("Screen", 480 * shown, 272 * shown);
  screen->colors(1 << 24, [](n32 color) -> n64 {
    u64 a = 65535;
    u64 r = image::normalize(color >>  0 & 255, 8, 16);
    u64 g = image::normalize(color >>  8 & 255, 8, 16);
    u64 b = image::normalize(color >> 16 & 255, 8, 16);
    return a << 48 | r << 32 | g << 16 | b << 0;
  });
  screen->setSize(480 * shown, 272 * shown);
  screen->setScale(1.0 / shown, 1.0 / shown);
  screen->setAspect(1.0, 1.0);
  screen->setViewport(0, 0, 480 * shown, 272 * shown);
  screen->refreshRateHint(60'000.0 / 1001);

  stream = node->append<Node::Audio::Stream>("Audio");
  stream->setChannels(2);
  stream->setFrequency(44'100);

  controls.load(node);

  drive = node->append<Node::Port>("UMD Drive");
  drive->setFamily("PlayStation Portable");
  drive->setType("Universal Media Disc");
  drive->setAllocate([&](auto name) { return allocate(drive); });
  drive->setConnect([&] { connect(); });
  drive->setDisconnect([&] { disconnect(); });
  return true;
}

//The game unloaded. With the GE on its thread, that thread does everything handed to it first, within two seconds (as
//long as the app waits for the emulation thread to end its frame); past that it's stuck (a driver call that never
//returns), and is left be with the machine under it, nothing of it freed or powered again: only the nodes the front
//end sees go. It's joined as it comes back, and the rest of the unload done then (unwedge(): before the next load,
//which is refused till then).
auto System::unload() -> void {
  if(!node) return;
  if(geThreading && !geThreading->drainBy(std::chrono::steady_clock::now() + std::chrono::seconds(2))) {
    report(true, "the GE thread didn't finish its work in 2 s (stuck in the GPU's driver?): left be till it does");
    geThreading->abandon();
    stuckGE = std::move(geThreading);
    presents = false;
    disconnect();
    return unloadNodes();
  }
  threadGE(false);
  unloadMachine();
  unloadNodes();
}

//A GE thread left stuck by an unload, waited for up to milliseconds to come back from what it was in; then joined, its
//links let go of as threadGE(false) lets them go, and the unload finished. True where none is left.
auto System::unwedge(u32 milliseconds) -> bool {
  if(!stuckGE) return true;
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
  while(!stuckGE->exited()) {
    if(std::chrono::steady_clock::now() >= deadline) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  GeThread::unhook(memory);  //(memory's hooks call into the thread's object: off first, as threadGE() takes them)
  stuckGE.reset();
  renderGE.settleAll();
  ge.render = nullptr, ge.thread = nullptr;
  renderGE.log = nullptr;
  renderGE.setRenderer(nullptr), renderGE.setThreads(1);
  renderMemory.unwatchAll();
  unloadMachine();
  return true;
}

//The process ending (the global system destroyed) with the GE thread still stuck where unload() left it: joining it
//would hang the exit, so it's let go of, its object left to it, should it come back as the process goes.
System::~System() {
  if(stuckGE && !stuckGE->exited()) stuckGE->letGo(), (void)stuckGE.release();
}

auto wedged() -> bool {
  return (bool)system.stuckGE;
}

auto unwedge(u32 milliseconds) -> bool {
  return system.unwedge(milliseconds);
}

//(for a state saved or loaded: the GE thread done first, within two seconds, else it's stuck, and the state isn't
//saved or loaded, so that a save the app asks for from its menu fails rather than freezing it)
auto System::drainWithin() -> bool {
  if(!geThreading || geThreading->drainBy(std::chrono::steady_clock::now() + std::chrono::seconds(2))) return true;
  report(true, "the GE thread didn't finish its work in 2 s (stuck in the GPU's driver?): no state saved or loaded");
  return false;
}

//The machine goes, until the next game: the files the program left open (on the memory stick, still open on the
//host), its threads, its 64 MiB of memory and the compiled code. power() makes them all again.
auto System::unloadMachine() -> void {
  clearRenderResolution();
  save();
  disconnect();
  kernel.power();
  ge.setRenderer(nullptr);
  keepPipelines();
  gpu.reset();  //(after the kernel's power, which has put back what it drew; and the window let go of)
  presents = false;
  {
    std::lock_guard lock{windowMutex};
    hold(gpuWindow, false), gpuWindow = nullptr;
  }
  gpuFailed = false, pipelinesUnkept = false;
  kernel.devices.clear();
  kernel.disc.reset();
  kernel.systemFonts.clear();
  memory.scratchpad = {};
  memory.vram = {};
  memory.ram = {};
  memory.watched = {};
  pageTable = {};
  steadyPages = {};
  cpu.pages = nullptr;
  cpu.steady = nullptr;
  cpu.watched = nullptr;
  cpu.recompiler.sections.clear();
  cpu.recompiler.sections.shrink_to_fit();
  cpu.recompiler.writePages.clear();
  cpu.recompiler.writePages.shrink_to_fit();
  cpu.recompiler.sectionTable.clear();  //(compiled code reads it, so it mustn't outlive the sections it points at)
  cpu.recompiler.sectionTable.shrink_to_fit();
  cpu.recompiler.table = nullptr;
  decltype(cpu.recompiler.exits)().swap(cpu.recompiler.exits);
  decltype(cpu.recompiler.into)().swap(cpu.recompiler.into);
  decltype(cpu.recompiler.waiting)().swap(cpu.recompiler.waiting);
  decltype(cpu.recompiler.outOf)().swap(cpu.recompiler.outOf);
  cpu.recompiler.allocator.reset();
  shownPicture = readyPicture = threadPicture = {};
  latePixels = {}, lateWidth = lateHeight = 0;
  sound = {};
}

//The nodes the front end sees: the screen (its video thread stopped), the sound, the controls and the drive.
auto System::unloadNodes() -> void {
  if(screen) {
    screen->quit();  //stops the screen's video thread
    node->remove(screen);
  }
  if(stream) node->remove(stream);
  screen.reset();
  stream.reset();
  controls = {};
  drive.reset();
  pak.reset();
  node.reset();
}

//The GE on a thread of its own from now on, or not (option "GE Thread": ge/thread.hpp). On: the render GE takes the
//kernel's GE's renderer, drawing threads and state, its memory sees memory's bytes, and VRAM's pages leave the CPU's
//page table, so that every access to them goes through memory, whose drawer has the thread done first. Off: all of
//that back, once the thread has drawn and put back everything handed to it. The PSP's GE timing (option "GE Timing"
//"PSP") goes along: the render GE keeps the list's pipeline while the thread runs, and the emulation thread the times
//its runs take, from the clocks each gives back (docs/psp-core.md, part 111; Kernel::GeRun).
auto System::threadGE(bool on) -> void {
  if(on == (bool)geThreading) return;
  auto vramPages = [&](bool out) {
    if(pageTable.empty()) return;
    for(u32 offset = 0; offset < Memory::VRAMSize; offset += Memory::PageSize) {
      u32 page = (Memory::VRAMBase + offset) / Memory::PageSize;
      pageTable[page] = out ? nullptr : &memory.vram[offset];
      cpu.recompiler.writable(page);
    }
  };
  if(on) {
    ge.settleAll();
    auto* renderer = ge.renderer;
    u32 threads = ge.drawing.threads;
    ge.setRenderer(nullptr), ge.setThreads(1);
    renderMemory.view(memory);
    renderMemory.vramGuard = [](bool) {};  //(VRAM is out of the CPU's page table all the while)
    renderGE.power();
    renderGE.takeState(ge.stateOf());
    std::memcpy(renderGE.clut, ge.clut, sizeof(ge.clut)), renderGE.paletteChanged();
    renderGE.vertexAddress = ge.vertexAddress, renderGE.indexAddress = ge.indexAddress;
    //(the GE's timing, the PSP's: the list's pipeline as its last run left it, the texels the GE's cache holds and
    //the list's clocks by kind, the render GE's from here on, as the GE thread's records move them; the GE's clocks
    //by kind a copy of them as the runs folded leave them, Kernel::geFold())
    renderGE.pipe = ge.pipe, renderGE.texelCache = ge.texelCache, renderGE.pspTiming = ge.pspTiming;
    for(u32 kind : range(4)) renderGE.ramClocks[kind] = ge.ramClocks[kind];
    renderGE.allClocks = ge.allClocks;
    renderGE.setThreads(threads), renderGE.setRenderer(renderer);
    geThreading = std::make_unique<GeThread>(ge, renderGE);
    geThreading->frameEnd = [this](const GeThread::Frame& frame) { frameEnded(frame); };
    renderGE.log = [this](const std::string& text) { geThreading->note(text); };
    ge.render = &renderGE, ge.thread = geThreading.get();
    geThreading->hook(memory, renderMemory);  //(as the tests' machines have it: ge/thread.cpp)
    vramPages(true);
  } else {
    kernel.geFold(true);  //(the runs handed over counted: the kernel's clock needs the thread for them)
    geThreading->drain();
    ge.pipe = renderGE.pipe, ge.texelCache = renderGE.texelCache;  //(the GE's timing back as the render GE left it)
    for(u32 kind : range(4)) ge.ramClocks[kind] = renderGE.ramClocks[kind];
    ge.allClocks = renderGE.allClocks;
    renderGE.settleAll();
    auto* renderer = renderGE.renderer;
    u32 threads = renderGE.drawing.threads;
    GeThread::unhook(memory);
    ge.render = nullptr, ge.thread = nullptr;
    geThreading.reset();
    renderGE.log = nullptr;
    renderGE.setRenderer(nullptr), renderGE.setThreads(1);
    renderMemory.unwatchAll();
    vramPages(false);
    ge.setThreads(threads), ge.setRenderer(renderer);
  }
}

//A state loaded with the GE on its thread: the render GE takes the kernel's GE's state as the state left it, and
//forgets what it had decoded and drawn of the memory before (as GE::serialize() has the kernel's GE forget it).
auto System::renderFromState() -> void {
  geThreading->drain();
  geThreading->model.clear(), geThreading->replica.clear();  //(memory's all new: nothing drawn over it yet)
  renderMemory.unwatchAll();
  renderGE.takeState(ge.stateOf());
  std::memcpy(renderGE.clut, ge.clut, sizeof(ge.clut));
  renderGE.vertexAddress = ge.vertexAddress, renderGE.indexAddress = ge.indexAddress;
  renderGE.dropTextures(), renderGE.paletteChanged();
  if(renderGE.renderer) renderGE.renderer->forget(renderGE);
}

//Nothing to write back: the memory stick is a host folder, written as the game writes it.
auto System::save() -> void {
}

auto System::power(bool reset) -> void {
  clearRenderResolution();
  for(auto& setting : node->find<Node::Setting::Setting>()) setting->setLatch();

  //(what the hardware renderer drew is the old memory's: let go)
  threadGE(false);
  ge.setRenderer(nullptr);
  if(gpu) gpu->drop();
  latePixels = {}, lateWidth = lateHeight = 0;
  memory.power(64_MiB);
  memory.buildPages(pageTable);
  cpu.pages = pageTable.data();
  memory.buildSteady(steadyPages);
  cpu.steady = steadyPages.data();
  cpu.watched = memory.watched.data();
  memory.watching = [this](u32 page) { cpu.recompiler.protect(page); };
  memory.unwatched = [this](u32 page) { cpu.recompiler.unwatched(page); };
  memory.vramGuard = [this](bool busy) {  //(the pages the GE's workers draw over: memory.hpp)
    for(u32 offset = 0; offset < Memory::VRAMSize; offset += Memory::PageSize) {
      if(!memory.vramPageBusy(offset / Memory::PageSize)) continue;
      u32 page = (Memory::VRAMBase + offset) / Memory::PageSize;
      pageTable[page] = busy ? nullptr : &memory.vram[offset];
      cpu.recompiler.writable(page);
    }
  };
  memory.written = [this](u32 address, u32 size) { cpu.recompiler.invalidateRange(address, size); };
  memory.unmapped = [this](u32 address, bool store) {
    //Under HLE nothing should reach these; a game that does is reported, but only so often. (The drawing threads and
    //the GE's thread report too: the count saturates, so their order doesn't change it.)
    u32 seen = unmappedReports.load(std::memory_order_relaxed);
    while(seen < 16 && !unmappedReports.compare_exchange_weak(seen, seen + 1, std::memory_order_relaxed)) {}
    if(seen < 16) {
      report(true, std::string{store ? "a store to " : "a load from "} + hex(address) + ", where nothing is");
    }
  };
  //An exception nothing handles (under HLE, a crash in the game): it's reported once, and the game ends there.
  cpu.exceptionHook = [this](Allegrex::Exception exception, u32 address) {
    report(true, "the CPU stopped: exception " + std::to_string((u32)exception) + " at " + hex(address));
    cpu.scc.halted = 1;
    kernel.exited = true;
  };
  cpu.recompiler.enabled = recompile;
  u32 cores = std::thread::hardware_concurrency();  //(0 where the host can't tell)
  u32 most = std::min(cores ? 2 * cores : MostGeThreads, MostGeThreads);
  ge.setThreads(geThreads ? std::min(geThreads, most) : std::max(1u, cores ? cores - 1 : 1));
  startRenderer();
  unmappedReports = 0;
  soundOwed = 0;
  programHash = 0;  //until a program starts

  kernel.output = [this](const std::string& text) { report(false, text); };
  kernel.log = [this](const std::string& text) { report(true, text); };
  kernel.power();
  kernel.frontDialogs = dialogs;
  kernel.gePspTiming = gePspTiming;
  kernel.fastFileIo = fastFileIo;
  cpu.dataCache.enabled = cpu.instructionCache.enabled = gePspTiming && geCacheTiming;  //(the CPU's traffic with RAM beside the GE:
                                                                                           //Allegrex::Cache)
  //The devices are the system's to give: the memory stick here, the disc in startProgram(); none left from the game
  //before.
  kernel.devices.clear();
  kernel.disc.reset();
  if(memoryStick) {
    //A memory stick as a PSP formats it: games keep their saves in PSP/SAVEDATA, homebrew lives in PSP/GAME.
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path{(const char*)memoryStick} / "PSP" / "GAME", error);
    std::filesystem::create_directories(std::filesystem::path{(const char*)memoryStick} / "PSP" / "SAVEDATA", error);
    kernel.mount("ms0", (const char*)memoryStick);
  } else {
    report(true, "no memory stick folder: ms0: isn't there");
  }
  //the system's fonts, read from the owner's folder at each power on, as a PSP has them in its flash
  kernel.fontsFrom((const char*)fonts);
  startProgram();
  threadGE(geThread == "On");
}

//The game: a program from the game's pak, started with the path a PSP would give it (the program's folder on the
//memory stick if it's there, else its folder as the disc), or a disc image (startDisc()).
auto System::startProgram() -> void {
  if(!gamePak) return report(true, "no game in the UMD drive");
  for(auto name : {"program.pbp", "program.elf", "program.prx"}) {
    auto fp = gamePak->read(name);
    if(!fp) continue;
    std::vector<u8> program(fp->size());
    fp->read({program.data(), program.size()});

    //Its folder and its own file name on the host, when it came from a folder there.
    std::filesystem::path location{(const char*)gamePak->attribute("location")};
    std::filesystem::path folder = location.parent_path(), file = location.filename();
    std::string path = std::string{"disc0:/"} + (file.empty() ? std::string{"EBOOT.PBP"} : file.string());
    std::error_code error;
    if(!folder.empty() && std::filesystem::is_directory(folder, error)) {
      std::filesystem::path inside;
      std::filesystem::path stick{(const char*)memoryStick};
      if(memoryStick) inside = std::filesystem::relative(folder, stick, error);
      if(!error && !inside.empty() && *inside.begin() != "..") {
        //on the memory stick already: it runs from there ("." when it's in the memory stick's top folder)
        path = "ms0:/" + (inside / file).lexically_normal().generic_string();
      } else {
        kernel.mount("disc0", folder.string());  //umd0: is another name for it
      }
    }
    std::string problem;
    programHash = hash(program);
    if(!kernel.start(program.data(), program.size(), path, problem)) {
      report(true, "can't start the program: " + problem);
    }
    return;
  }
  for(auto name : {"disc.iso", "disc.cso", "disc.zso", "disc.dax", "disc.jso", "disc.chd"}) {
    if(auto fp = gamePak->read(name)) return startDisc(fp);
  }
  report(true, "the game has no program in it");
}

//A disc image: it goes in the drive (disc0:, umd0:), and its program starts (startDiscProgram()).
auto System::startDisc(std::shared_ptr<vfs::file> fp) -> void {
  auto image = std::make_shared<Disc>();
  std::string problem;
  auto read = [fp](u64 offset, void* data, u64 size) -> u64 {
    if(offset >= fp->size()) return 0;
    size = std::min<u64>(size, fp->size() - offset);
    if(auto bytes = fp->data()) {  //the whole image mapped into memory: read straight from it
      memcpy(data, bytes + offset, size);
    } else {
      fp->seek(offset);
      fp->read({(u8*)data, size});
    }
    return size;
  };
  //a CHD: its sectors come unpacked from its hunks (nall's Decode::CHD), and the disc reads them as an ISO's bytes
  u8 magic[8] = {};
  if(read(0, magic, sizeof(magic)) == sizeof(magic) && !memcmp(magic, "MComprHD", 8)) {
    #if defined(ARES_ENABLE_CHD)
    auto chd = std::make_shared<Decode::CHD>();
    if(!chd->load(read, fp->size())) {
      return report(true, std::string{"can't read the disc: the CHD can't be read: "} + chd->error.data());
    }
    if(!chd->dvd()) return report(true, "can't read the disc: the CHD is a CD's; a UMD's is made with createdvd");
    auto sectors = [chd](u64 offset, void* data, u64 size) -> u64 {
      u64 done = 0;
      while(done < size) {
        u64 at = offset + done;
        auto sector = chd->read(u32(at / Disc::SectorSize));
        if(sector.size() != Disc::SectorSize) break;  //past the end, or a damaged hunk
        u64 count = std::min<u64>(size - done, Disc::SectorSize - at % Disc::SectorSize);
        memcpy((u8*)data + done, sector.data() + at % Disc::SectorSize, count);
        done += count;
      }
      return done;
    };
    u64 size = u64(chd->sectorCount()) * Disc::SectorSize;
    if(!image->open(sectors, size, problem)) return report(true, "can't read the disc: " + problem);
    return startDiscProgram(image);
    #else
    return report(true, "can't read the disc: this build doesn't read CHD images");
    #endif
  }
  if(!image->open(read, fp->size(), problem)) return report(true, "can't read the disc: " + problem);
  startDiscProgram(image);
}

//The disc in the drive, and its program started: PSP_GAME/SYSDIR/EBOOT.BIN, decrypted first when it's encrypted
//("~PSP" at its start), as a shop-bought game's is. A plain BOOT.BIN beside it (a few early games have one; most
//have none, or an empty or blank one) starts only if EBOOT.BIN can't: its tag names a key Phobos doesn't have, say,
//which is reported. Only an ELF, an EBOOT.PBP or an encrypted program is started. A truncated image may cut its
//program short: it's read as far as the image goes (PPSSPP lets such games boot, as truncated images are common),
//and no further than 64 MiB. A program that can't start leaves nothing behind (Kernel::load()), so the next is
//tried on a machine as fresh.
auto System::startDiscProgram(std::shared_ptr<Disc> image) -> void {
  kernel.disc = image;
  std::string problems;  //why each program found couldn't start
  for(auto name : {"EBOOT.BIN", "BOOT.BIN"}) {
    Disc::Entry entry;
    if(!image->find({"PSP_GAME", "SYSDIR", name}, entry) || entry.folder || entry.size < 4) continue;
    u64 start = u64(entry.sector) * Disc::SectorSize;
    if(start >= image->size()) continue;  //a damaged record: nothing of it is on the disc
    u64 size = std::min<u64>({entry.size, image->size() - start, 64_MiB});
    u8 magic[4];
    if(size < 4 || !image->read(start, 4, magic)) continue;
    bool runnable = !memcmp(magic, "~PSP", 4) || !memcmp(magic, "~SCE", 4) || !memcmp(magic, "\x7f" "ELF", 4) ||
                    !memcmp(magic, "\0PBP", 4);
    if(!runnable) continue;
    std::vector<u8> program(size);
    if(!image->read(start, size, program.data())) continue;
    std::string problem;
    if(kernel.load(program.data(), program.size(), std::string{"disc0:/PSP_GAME/SYSDIR/"} + name, problem)) {
      programHash = hash(program);
      if(!problems.empty()) report(true, "can't start " + problems + "; " + name + " starts instead");
      return;
    }
    problems += (problems.empty() ? "" : "; ") + std::string{name} + ": " + problem;
  }
  report(true, problems.empty() ? "the disc has no program" : "can't start the game: " + problems);
}

//Save states: everything the PSP was doing, to carry on from exactly there. A state starts with a header: a signature,
//the version of its layout, RAM's size and the program it was made with, all of which must be the machine's; then
//memory, the CPU, the GE and the kernel. The version goes up whenever the layout changes, or what a field means: 35
//since the PSP's GE timing keeps the CPU beside the GE (part 113): the lines the CPU's caches hold, the counts they made
//that the GE's busy window hasn't seen yet, the window itself, the push it still owes and the list's clocks that read
//RAM by kind; 34 since the PSP's GE timing keeps its state (part 106): the texels the GE's texture cache holds since a
//TEX_FLUSH, when the GE's front end reaches a SIGNAL and whether one is due, and the list's pipeline (when its times count from,
//when its front end and back end are done, its queue's items); 33 since the display keeps a frame buffer set for the next vertical blank,
//shown from its start (part 108); 32
//since an open memory stick file emptied as it was opened keeps the PSP's length of it and its host file's length,
//the host file keeping the bytes past them until it's cut (part 95); 31 since the kernel keeps sceVaudio's hold on the
//SRC channel, its buffers' format, effect and level control (part 82; 29 and 30 are skipped, other branches' layouts,
//refused here: a branch with one of them landing after this renumbers its layout past 35 and updates
//tests/psp/ares/system.cpp's list of refused versions); 28 since each module keeps the variables it imports, and the
//address each holds now (part 88); 27 since a font holds the glyph it last read, and a
//call may be reading one (part 87); 26 since the dialog keeps an aborted message's error and whether a list delete has
//deleted a save (part 73); 25 since each open file keeps its PGD decryption (the version key it was given, where its
//data starts, and its header's descriptor once decrypted); 24 since the GE driver keeps when the GE will have drawn
//what it was given and whether the list it runs has met its FINISH, a list being done for the program only then (part
//64); 23 since each open file keeps its place in the order the program opened them, sceIoGetFdList's (part 62); 22
//since files are numbered lowest free first, the count of numbers handed out gone, and an asynchronous read under way
//keeps where its bytes go as it's done (part 59); 21 since the kernel keeps sceJpeg's library and context, sceHprm's
//callbacks and which ATRAC IDs decode frames one at a time (part 58); 20 since a thread keeps the stacks lent to it for
//calls (sceKernelExtendThreadStack: part 55); 19 since the kernel holds thread-local storage pools and threads may wait
//for their blocks (part 55); 18 since the kernel keeps sceCcc's tables and error characters (part 55); 17 since a
//message dialog counts Updates before an abort for its fade length (part 42); 16 since a message dialog counts the
//Updates it takes to finish once aborted (part 42); 15 since the disc drive keeps whether the game deactivated it (part
//37); 14 since threads keep their run figures, the kernel when the running one got the CPU, lightweight mutexes their
//names, attributes and first counts, and the display a base for its count of lines (part 32); 13 since the kernel holds
//scePsmfPlayer's player and threads may wait for it (part 31); 12 since the GE keeps its last bounding box's result for
//BJUMP, and calls into the program say which are the GE's callbacks (part 29); 11 since the kernel holds mutexes,
//alarms and virtual timers, calls into the program pass four arguments and say whether they're a timer's handler, and
//the controller's idle thresholds, the GE's translation width and the HOME menu's language are kept (part 28); 10 since
//sceAtrac3plus, sceMp3 and sceMpeg decode, keeping their streams' places (part 26); 9 since sceMpegRingbufferPut calls
//a ringbuffer's callback, part way through when a state is saved (part 25); 8 since the font library holds libraries,
//open fonts and its calls into the program (part 23); 7 since sound (docs/psp-core.md's part 21) and part 22 merged,
//each branch having made a version 6 of its own: part 21's as sound came to be heard (the output the channels make, the
//SRC channel's place in its samples, VAG voices' decoders), part 22's as interrupts held off came to keep the CPU for
//the thread holding them and their flag became the CPU's alone (mfic and mtic's, on as a program starts), the kernel
//keeping no copy of it (a version 5 state's flag held off for a thread that wasn't the holder would leave it spinning,
//every wait refused); 5 since the kernel holds files' asynchronous requests, sceSas, message pipes, mailboxes and the
//other functions of docs/psp-core.md's part 20 (and threads' message pipe transfers); 4 since each call into the
//program says whether it's a vertical blank's handler; 3 when the kernel came to hold both the modules the program
//loaded and its threads', semaphores' and callbacks' new fields (with pools, sound and the dialogs), each of which came
//first on a branch of its own as a version 2, two layouts that differ from each other and from these. Layouts 15 and 16
//load with the dialog abort counters defaulted to 0, 15 to 17 with no sceCcc tables set, 15 to 18 with no thread-local
//storage pools, 15 to 19 with no stacks lent, 15 to 20 with sceJpeg not started, no sceHprm callbacks and no ATRAC
//low-level IDs, 15 to 21 with their files' count passed over and no read's bytes still to come, 15 to 22 with their
//files opened in the order of their numbers, 15 to 23 with the GE having nothing left to draw, 15 to 24 with no file's
//PGD decryption set up (each read as it is), 15 to 25 with no error for an aborted message and no save deleted from a
//list, 15 to 26 with no glyph held by a font nor being read into one, 15 to 27 with no module's imported variables
//known (none linked, as those builds left them), 15 to 28 with sceVaudio holding nothing, 15 to 31 with no file
//emptied as it was opened keeping its host file's bytes, 15 to 32 with no frame buffer waiting for a vertical blank,
//15 to 33 with the GE's texture cache empty, no SIGNAL due and the PSP's GE timing's pipeline empty, and 15 to 34 with
//the CPU's caches empty and the GE's busy window afresh; 29 and 30 (other branches' layouts) and older layouts are
//refused.
static constexpr u32 StateSignature = 0x5350'5350;  //"PSPS"
static constexpr u32 StateVersion = 35;

//The program that started, to tell it from any other: an FNV-1a hash of all its bytes. A state is only loaded into
//the program it was made with, as another's memory, threads and files mean nothing to it.
auto System::hash(std::span<const u8> bytes) -> u64 {
  u64 value = 0xcbf2'9ce4'8422'2325;
  for(u8 byte : bytes) value = (value ^ byte) * 0x100'0000'01b3;
  return value;
}

//Writes the header, or reads one and says whether it's this machine's. Reading also accepts layouts 15 to 28 and 31
//to 34 (the dialog's abort counters default to 0, no sceCcc tables, no thread-local storage pools, no stacks lent,
//sceJpeg not started, no sceHprm callbacks, no ATRAC low-level IDs, the files' count passed over, no read's bytes
//still to come, files opened in the order of their numbers, the GE with nothing left to draw, no file's PGD
//decryption set up, no aborted message's error or list delete's deleted save, no glyph held by a font nor being read
//into one, no module's imported variables, sceVaudio holding nothing, no emptied file keeping its host file's bytes,
//no texture in the GE's cache, nothing in the CPU's caches, as each layout lacks them): the owner's accuracy scenes
//were saved at 15 before part 42. Not 29 and 30, other branches' layouts.
auto System::header(serializer& s) -> bool {
  u32 signature = StateSignature, version = StateVersion, ramSize = memory.ram.size();
  u64 program = programHash;
  s(signature);
  s(version);
  s(ramSize);
  s(program);
  if(s.reading()) {
    kernel.stateLayout = version;
    bool known = version >= 15 && version <= StateVersion && (version <= 28 || version >= 31);
    return signature == StateSignature && known && ramSize == memory.ram.size() && program == programHash;
  }
  return signature == StateSignature && version == StateVersion && ramSize == memory.ram.size() &&
         program == programHash;
}

//A save state: none (an empty one, which front ends don't keep) once the program has ended, by leaving or by
//crashing: there's nothing to carry on from, and a state of it would only bring back where it stopped.
auto System::serialize(bool synchronize) -> serializer {
  if(kernel.exited || !drainWithin()) return {};
  return snapshot();
}

//The machine as it is, as a state (unserialize() makes one to go back to, whether the program has ended or not).
auto System::snapshot() -> serializer {
  serializer s;
  header(s);
  memory.serialize(s);
  cpu.serialize(s);
  ge.serialize(s);
  kernel.serialize(s);
  s(soundOwed);
  u32 reports = unmappedReports;
  s(reports);
  return s;
}

//The machine from what follows a state's header, which ends `length` bytes in: false if the state is damaged (a
//value no machine could hold, or the state ends part way), with the machine left part loaded. Every frame leaves
//less than one sound frame owed (run()), so a state owing more, or a negative or not-a-number amount, is damaged.
auto System::restore(serializer& s, u32 length) -> bool {
  memory.serialize(s);
  cpu.serialize(s);
  bool valid = ge.serialize(s);
  if(geThreading) renderFromState();
  valid = kernel.serialize(s) && valid;
  s(soundOwed);
  u32 reports = 0;
  s(reports);
  unmappedReports = reports;
  return valid && soundOwed >= 0 && soundOwed < 1 && s.size() <= length;
}

//Loads a state; false, with the machine as it was, if it isn't this machine's (nothing is touched then) or turns out
//damaged part way (the machine is put back from a state of itself made first, which loads as any of its own does).
//Its open files are set aside as they are: put back the same, still open, if the state is refused (a state reopens
//files by their paths, which a file the program removed while it had it open no longer has), or closed once it has
//loaded, the program that had them gone, as closing them would (a file it emptied as it opened it cut then:
//io.cpp's closeFile()). Should even putting the machine back fail, it starts the game afresh rather than run on from
//half of each, closing them as powering on does.
auto System::unserialize(serializer& s) -> bool {
  u32 length = s.capacity();  //a state to load holds exactly its bytes
  if(!header(s) || !drainWithin()) return false;
  //snapshot() writes a current-layout header; keep the version just read so restore skips fields older layouts omit
  u32 layout = kernel.stateLayout;
  serializer before = snapshot();
  kernel.stateLayout = layout;
  u32 saved = before.size();
  auto files = std::move(kernel.files);
  kernel.files.clear();
  bool loaded = restore(s, length);
  if(!loaded) {
    before.setReading();
    if(!header(before) || !restore(before, saved)) {
      report(true, "a damaged state couldn't be undone: the game starts again");
      kernel.files = std::move(files);
      power(false);
      return false;
    }
    kernel.files = std::move(files);
  } else {
    for(auto& [file, open] : files) kernel.closeFile(open);
  }
  cpu.recompiler.reset();  //what it compiled came from memory as it was before
  return loaded;
}

//The hardware renderer the owner chose, made and checked once a game (the software renderer drawing the game where it
//couldn't start or its pixels aren't the software renderer's, said once), and the GE's from here on.
auto System::startRenderer() -> void {
  if(renderer != "Vulkan" && renderer != "Vulkan (fast)") {
    keepPipelines();
    gpu.reset(), presents = false;
    std::lock_guard lock{windowMutex};
    return hold(gpuWindow, false), void(gpuWindow = nullptr);
  }
  bool fast = renderer == "Vulkan (fast)";
  if(gpu && gpu->fast != fast) {  //(the other mode chosen since: made again, the window handed to it)
    keepPipelines();
    gpu.reset();
    std::lock_guard lock{windowMutex};
    hold(gpuWindow, false), gpuWindow = nullptr;
  }
  if(!gpu && !gpuFailed) {
    std::string error;
    std::vector<u8> cached;  //(the pipelines kept from a session before: keepPipelines())
    if(pipelineCache) {
      std::ifstream file{(const char*)pipelineCache, std::ios::binary | std::ios::ate};
      auto size = file ? u64(file.tellg()) : 0;
      if(size <= MostPipelineBytes) {
        cached.resize(size), file.seekg(0);
        if(!file.read((char*)cached.data(), size)) cached.clear();
      }
    }
    pipelineBytes = cached.size();
    gpu = GPU::vulkan(vulkanLoader, error, fast, cached);
    pipelinesKept = gpu ? gpu->backend->pipelines.load() : 0;
    //(where blending in the shader in rasterization order fails it, the check again with the draws that read apart:
    //each after a barrier, their overlapping primitives in draws of their own, which every GPU orders, and the
    //blending the GPU's own; where reading the frame buffer fails even so, or can't be trusted apart
    //(Backend::readsApart), the check again with nothing read)
    bool passed = gpu && gpu->check(error);
    //(a renderer made with a kept cache failing: the file let go of, and the renderer made afresh without it, once)
    if(!passed && !cached.empty()) {
      std::error_code removed;
      std::filesystem::remove((const char*)pipelineCache, removed);
      gpu.reset(), error.clear(), pipelineBytes = 0;
      gpu = GPU::vulkan(vulkanLoader, error, fast);
      pipelinesKept = gpu ? gpu->backend->pipelines.load() : 0;
      passed = gpu && gpu->check(error);
    }
    //(fast mode's own 3D among the GPU's failing it alone: the check again with that drawn apart, the GPU still
    //transforming the rest)
    if(gpu && !passed && gpu->screenMeshesFailed) {
      report(true, "the Vulkan renderer's start-up check, its 3D transformed by the CPU among the GPU's, failed (" +
                   error + "): checked again with that drawn apart");
      gpu->screenMeshes = false, error.clear();
      passed = gpu->check(error);
    }
    //(fast mode's 3D through the GPU's transform failing it alone: the check again with the GE transforming)
    if(gpu && !passed && gpu->transformsFailed) {
      report(true, "the Vulkan renderer's start-up check, its 3D transformed by the GPU, failed (" + error +
                   "): checked again with the 3D transformed by the CPU");
      gpu->backend->transforms = false, error.clear();
      passed = gpu->check(error);
    }
    //(its frame buffers tested against frame buffers drawn over their depth buffers failing it alone: the check again
    //with those put in memory first, the depth filled from there; asked again once reading is settled below, which
    //the check looks at first)
    auto depthMovesAgain = [&] {
      if(!gpu || passed || !gpu->depthMovesFailed) return;
      report(true, "the Vulkan renderer's start-up check, its depth taken from frame buffers drawn over the depth "
                   "buffer on the GPU, failed (" + error + "): checked again with those put in memory first");
      gpu->backend->depthMoves = false, error.clear();
      passed = gpu->check(error);
    };
    depthMovesAgain();
    if(gpu && !passed && gpu->backend->readsInOrder) {
      auto& b = *gpu->backend;
      b.readsInOrder = b.readsBlending = false, b.reads = b.reads && b.readsApart;
      report(true, "the Vulkan renderer's start-up check, blending in the shader in order, failed (" + error +
                   "): checked again with the GPU blending" + (b.reads ? ", overlaps apart" : " alone"));
      error.clear();
      passed = gpu->check(error);
    }
    if(gpu && !passed && gpu->backend->reads) {
      report(true, "the Vulkan renderer's start-up check, reading the frame buffer in the shader, failed (" + error +
                   "): checked again with the GPU blending alone");
      gpu->backend->reads = gpu->backend->readsBlending = false, error.clear();
      passed = gpu->check(error);
    }
    depthMovesAgain();
    if(gpu && !passed) {
      error += " on " + gpu->backend->name();
      gpu.reset();
    }
    if(gpu && failCheck) gpu.reset(), error = "its start-up check made to fail, as the debug switch asks";
    if(!gpu) {
      gpuFailed = true;
      return tell("The Vulkan renderer couldn't start (" + error + "): the software renderer draws instead");
    }
    //(the check is drawn at the PSP's resolution, the game at the one chosen, as much of it as the GPU takes)
    gpu->resolution(resolution);
    report(false, std::string{"the Vulkan renderer draws"} + (fast ? " (fast" : "") +
                  (fast && gpu->backend->transforms ? ", 3D transformed by the GPU)" : fast ? ")" : "") +
                  ", on " + gpu->backend->name() + ", at " + std::to_string(gpu->resolution()) + "x" +
                  (gpu->resolution() < resolution ? " (the most this GPU takes)" : "") +
                  (!gpu->backend->reads ? ", blending by the GPU"
                   : gpu->backend->readsInOrder ? ", blending in the shader, in order"
                                                : ", blending in 8888 by the GPU, the rest in the shader, overlaps "
                                                  "apart"));
    if(!gpu->backend->depthMoves) {
      report(true, "the Vulkan renderer's depth moves are off: frame buffers drawn over a depth buffer are put in "
                   "memory before a PRIM's depth test reads them there (a wait for the GPU each time), elsewhere the "
                   "depth is taken from memory as it is");
    }
    gpu->report = [this](const std::string& what) { tell("The Vulkan renderer stopped: " + what); };
  }
  if(gpu && gpu->ready()) ge.setRenderer(gpu.get());
  //(presenting from the first frame on, so that the host never takes the window first)
  presents = gpu && gpu->presents();
}

//The Vulkan renderer's pipelines put in the host's file (option "Pipeline Cache") where it has made any since they
//were last put there (the driver's data only grows: the same size is the same pipelines): as a game ends, every 600
//frames (System::run()), and as the renderer is let go of. Past MostPipelineBytes (every game's pipelines in one
//file), the file is let go of, for the next session to start afresh; one that can't be written is said once.
auto System::keepPipelines() -> void {
  ge.drawer();  //(the GE thread done with the GPU first: ge/thread.hpp)
  if(!pipelineCache || !gpu || !gpu->ready() || gpu->backend->pipelines == pipelinesKept) return;
  pipelinesKept = gpu->backend->pipelines;
  auto data = gpu->backend->pipelineData();
  if(data.empty() || data.size() == pipelineBytes) return;
  std::filesystem::path path{(const char*)pipelineCache}, written{path.string() + ".new"};
  std::error_code error;
  if(data.size() > MostPipelineBytes) return void(std::filesystem::remove(path, error));
  //(written beside it and then renamed over it, so that a write cut short leaves the cache as it was; one damaged
  //after, by a power cut, is left out by its CRC: vulkan.cpp's Kept)
  std::filesystem::create_directories(path.parent_path(), error);
  std::ofstream file{written, std::ios::binary | std::ios::trunc};
  bool whole = file && file.write((const char*)data.data(), data.size());
  file.close();
  if(whole && !file.fail()) std::filesystem::rename(written, path, error);
  if(!whole || file.fail() || error) {
    std::filesystem::remove(written, error);
    if(!pipelinesUnkept) report(true, "the Vulkan renderer's pipelines couldn't be kept in " + path.string());
    pipelinesUnkept = true;
    return;
  }
  pipelineBytes = data.size();
}

//Something the owner should know: to the log, and for the front end to show (notice()).
auto System::tell(const std::string& text) -> void {
  report(true, text);
  std::lock_guard lock{noticeLock};
  pendingNotice = text;
}

//What the program writes, and the kernel's notes: to the log (on Android, logcat's "PSP" tag).
auto System::report(bool problem, const std::string& text) -> void {
  #if defined(__ANDROID__)
  __android_log_print(problem ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "PSP", "%s", text.c_str());
  #else
  fprintf(stderr, "PSP: %s%s", text.c_str(), !text.empty() && text.back() == '\n' ? "" : "\n");
  #endif
}

//The game in the drive is a disc, even a homebrew program standing for one: front ends give a "...Disc" its medium.
auto System::allocate(Node::Port port) -> Node::Peripheral {
  return disc = port->append<Node::Peripheral>("PlayStation Portable Disc");
}

auto System::connect() -> void {
  disc->setPak(gamePak = platform->pak(disc));
}

auto System::disconnect() -> void {
  gamePak.reset();
  disc.reset();
}

auto System::Controls::load(Node::Object parent) -> void {
  node = parent->append<Node::Object>("Controls");
  up       = node->append<Node::Input::Button>("Up");
  down     = node->append<Node::Input::Button>("Down");
  left     = node->append<Node::Input::Button>("Left");
  right    = node->append<Node::Input::Button>("Right");
  triangle = node->append<Node::Input::Button>("Triangle");
  circle   = node->append<Node::Input::Button>("Circle");
  cross    = node->append<Node::Input::Button>("Cross");
  square   = node->append<Node::Input::Button>("Square");
  l        = node->append<Node::Input::Button>("L");
  r        = node->append<Node::Input::Button>("R");
  select   = node->append<Node::Input::Button>("Select");
  start    = node->append<Node::Input::Button>("Start");
  //named as the PlayStation's DualShock names its sticks, so front ends map them the same way
  x        = node->append<Node::Input::Axis>("L-Stick X");
  y        = node->append<Node::Input::Axis>("L-Stick Y");
  rightX   = node->append<Node::Input::Axis>("R-Stick X");
  rightY   = node->append<Node::Input::Axis>("R-Stick Y");
}

auto System::Controls::poll() -> void {
  for(auto& button : {up, down, left, right, triangle, circle, cross, square, l, r, select, start}) {
    platform->input(button);
  }
  for(auto& axis : {x, y, rightX, rightY}) platform->input(axis);
}

//pspsdk's PSP_CTRL_* bits (pspctrl.h).
auto System::Controls::buttons() const -> u32 {
  u32 bits = 0;
  if(select->value())   bits |= 0x0001;
  if(start->value())    bits |= 0x0008;
  if(up->value())       bits |= 0x0010;
  if(right->value())    bits |= 0x0020;
  if(down->value())     bits |= 0x0040;
  if(left->value())     bits |= 0x0080;
  if(l->value())        bits |= 0x0100;
  if(r->value())        bits |= 0x0200;
  if(triangle->value()) bits |= 0x1000;
  if(circle->value())   bits |= 0x2000;
  if(cross->value())    bits |= 0x4000;
  if(square->value())   bits |= 0x8000;
  return bits;
}

//A front end gives -32768 (left or up) to 32767 (right or down); the PSP reads 0 to 255, 128 in the middle.
auto System::Controls::stick(const Node::Input::Axis& axis) const -> u8 {
  s64 value = std::clamp<s64>(axis->value(), -32768, 32767);
  return (value + 32768) >> 8;
}

}
