#include <algorithm>
#if defined(__ANDROID__)
  #include <android/native_window.h>
#endif

namespace ares::PlayStation {

auto enumerate() -> std::vector<string> {
  return {
    "[Sony] PlayStation (NTSC-J)",
    "[Sony] PlayStation (NTSC-U)",
    "[Sony] PlayStation (PAL)",
    "[Konami] GV",
  };
}

auto setRunAhead(u32 frames) -> void {
  frames = std::min<u32>(frames, 2);
  system.runAheadFrames = frames;
  gpu.vulkanRunAhead(frames);
}

auto setInternalResolution(u32 scale) -> void {
  gpu.vulkanSetInternalResolution(scale);
}

auto setTextureFiltering(u32 mode, u32 aniso) -> void {
  gpu.setTextureFiltering(mode, aniso);
}

auto setVulkanPresentDeadlineNs(u64 deadlineNs) -> void {
  gpu.setVulkanPresentDeadlineNs(deadlineNs);
}

auto vulkanLoader(void* getInstanceProcAddr) -> void {
  system.vulkanLoader = getInstanceProcAddr;
}

auto System::hold(void* window, bool held) -> void {
  if(!window) return;
  #if defined(__ANDROID__)
  if(held) ANativeWindow_acquire((ANativeWindow*)window);
  else ANativeWindow_release((ANativeWindow*)window);
  #endif
}

auto System::syncHostWindow() -> void {
  std::lock_guard lock(windowMutex);
  gpu.vulkanSetWindow(hostWindow, system.windowGeneration);
}

System::~System() {
  if(hostWindow) hold(hostWindow, false);
  hostWindow = nullptr;
}

auto window(void* window, u64 generation) -> void {
  //Keep the host's ANativeWindow alive under windowMutex while the backend switches to it, so a UI-thread
  //setSurface(nullptr) can never free a window the emulation thread is handing to initializeVulkan().
  //A changed generation is a fresh logical surface even if the pointer is reused (ABA safety).
  std::lock_guard lock(system.windowMutex);
  if(window != system.hostWindow || generation != system.windowGeneration) {
    System::hold(window, true);
    void* previous = system.hostWindow;
    system.hostWindow = window;
    system.windowGeneration = generation;
    gpu.vulkanSetWindow(window, generation);
    System::hold(previous, false);
  } else {
    gpu.vulkanSetWindow(window, generation);
  }
}

auto presenting() -> bool {
  return gpu.rendererVulkanPresenting();
}

auto settle() -> void {
  gpu.vulkanSettle();
}

auto shot(std::vector<u32>& pixels, u32& width, u32& height) -> bool {
  return gpu.vulkanShot(pixels, width, height);
}

auto rendererActive() -> bool {
  return gpu.rendererVulkanActive();
}

auto rendererNotice() -> string {
  return gpu.rendererVulkanNotice();
}

auto rendererVulkanWantsWindow() -> bool {
  return gpu.rendererVulkanWantsWindow();
}

auto rendererOwnsWindow() -> bool {
  return gpu.rendererVulkanOwnsWindow();
}

auto rendererPollNotice() -> string {
  return gpu.rendererVulkanPollNotice();
}

auto load(Node::System& node, string name) -> bool {
  auto list = enumerate();
  if(std::find(list.begin(), list.end(), name) == list.end()) return false;
  return system.load(node, name);
}

auto option(string name, string value) -> bool {
  if(name == "Homebrew Mode") system.homebrewMode = value.boolean();
  if(name == "Pixel Accuracy") gpu.pixelAccuracy = value.boolean();
  if(name == "Renderer") {
    bool wantVulkan = value == "Vulkan" || value == "vulkan";
    system.rendererVulkan = wantVulkan;
    gpu.rendererRequestVulkan = wantVulkan;
    if(wantVulkan) {
      if(gpu.node && !gpu.vulkan && !gpu.rendererInitTried) gpu.initializeVulkan();
      if(gpu.vulkan && gpu.internalScale > 1) gpu.vulkanSetInternalResolution(gpu.internalScale);
      gpu.vulkanResumeForRenderer();
    } else {
      gpu.vulkanSuspendForSoftware();
    }
    return true;
  }
  if(name == "Internal Resolution") {
    setInternalResolution(value.natural());
    return true;
  }
  if(name == "Texture Filtering") {
    //Nearest (exact), Bilinear, or Bilinear (3D Only); numeric 0/1/2 is accepted as well.
    u32 mode = 0;
    if(value == "Bilinear" || value == "bilinear" || value == "1") mode = 1;
    else if(value == "Bilinear (3D Only)" || value == "bilinear3d" || value == "2") mode = 2;
    setTextureFiltering(mode, gpu.anisotropyCap);
    return true;
  }
  if(name == "Anisotropic Filtering") {
    //Off/1x, 2x, 4x, 8x, 16x; numeric strings accepted too.
    u32 aniso = 1;
    if(value == "2x" || value == "2") aniso = 2;
    else if(value == "4x" || value == "4") aniso = 4;
    else if(value == "8x" || value == "8") aniso = 8;
    else if(value == "16x" || value == "16") aniso = 16;
    setTextureFiltering(gpu.textureFilterMode, aniso);
    return true;
  }
  if(name == "Renderer Check") system.rendererCheckFail = value == "Fail" || value == "fail";
  if(name == "Pipeline Cache") system.pipelineCache = value;
  if(name == "Run-Ahead") setRunAhead(value.natural());
  if(name == "Recompiler") {
    if constexpr(Accuracy::CPU::Recompiler) {
      //off until asked for; turning it on (or off) drops whatever was compiled, as a power-on does
      cpu.recompiler.enabled = value.boolean();
      cpu.recompiler.reset();
    }
  }
  return true;
}

Random random;
System system;
#include "serialization.cpp"

auto System::game() -> string {
  if(disc.cd) {
    return disc.title();
  }

  return "(no disc inserted)";
}

auto System::run() -> void {
  scheduler.enter();
}

auto System::load(Node::System& root, string name) -> bool {
  if(node) unload();
  preserveRecompilerCacheOnUnserialize = false;

  information = {};
  if(name.find("PlayStation")) {
    information.name = "PlayStation";
  }
  if(name.find("Konami")) {
    information.name = "Konami GV";
    information.arcade = true;
    information.konamiGV = true;
    information.region = Region::NTSCJ;
    information.gpuFrequency = 53'693'175;
  }
  if(name.find("NTSC-J")) {
    information.region = Region::NTSCJ;
    information.gpuFrequency = 53'693'175;
  }
  if(name.find("NTSC-U")) {
    information.region = Region::NTSCU;
    information.gpuFrequency = 53'693'175;
  }
  if(name.find("PAL")) {
    information.region = Region::PAL;
    information.gpuFrequency = 53'222'400;
  }

  node = std::make_shared<Core::System>(information.name);
  node->setAttribute("configuration", name);
  node->setGame(std::bind_front(&System::game, this));
  node->setRun(std::bind_front(&System::run, this));
  node->setPower(std::bind_front(&System::power, this));
  node->setSave(std::bind_front(&System::save, this));
  node->setUnload(std::bind_front(&System::unload, this));
  node->setSerialize([this](bool save) -> serializer { return serialize(save); });
  node->setUnserialize(std::bind_front(&System::unserialize, this));
  root = node;
  if(!node->setPak(pak = platform->pak(node))) return false;

  fastBoot = node->append<Node::Setting::Boolean>("Fast Boot", false);

  memory.load(node);
  cpu.load(node);
  gpu.load(node);
  spu.load(node);
  mdec.load(node);
  disc.load(node);
  if(!arcade()) {
    controllerPort1.load(node);
    memoryCardPort1.load(node);
    controllerPort2.load(node);
    memoryCardPort2.load(node);
  }
  interrupt.load(node);
  peripheral.load(node);
  dma.load(node);
  timer.load(node);

  bios.allocate(512_KiB);
  if(auto fp = pak->read("bios.rom")) {
    bios.load(fp);
  }

  expansion.load(node);
  if(information.konamiGV) expansion.device = std::make_unique<KonamiGV>(node);
  return true;
}

auto System::unload() -> void {
  if(!node) return;
  window(nullptr, 0);
  preserveRecompilerCacheOnUnserialize = false;
  save();
  if(gpu.screen) gpu.screen->quit(); //stop video thread
  expansion.unload();
  memory.unload();
  cpu.unload();
  gpu.unload();
  spu.unload();
  mdec.unload();
  disc.unload();
  controllerPort1.unload();
  memoryCardPort1.unload();
  controllerPort2.unload();
  memoryCardPort2.unload();
  interrupt.unload();
  peripheral.unload();
  dma.unload();
  timer.unload();
  fastBoot.reset();
  pak.reset();
  node.reset();
}

auto System::save() -> void {
  if(!node) return;
  expansion.save();
  memoryCardPort1.save();
  memoryCardPort2.save();
}

auto System::power(bool reset) -> void {
  for(auto& setting : node->find<Node::Setting::Setting>()) setting->setLatch();

  random.entropy(Random::Entropy::High);
  if(system.homebrewMode) {
    random.seed(Random::Default);
  }

  expansion.power(reset);
  memory.power(reset);
  cpu.power(reset);
  gpu.power(reset);
  spu.power(reset);
  mdec.power(reset);
  disc.power(reset);
  interrupt.power(reset);
  peripheral.power(reset);
  dma.power(reset);
  timer.power(reset);

  scheduler.power(cpu);
}

}
