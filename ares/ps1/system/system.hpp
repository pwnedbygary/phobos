struct System {
  Node::System node;
  Node::Setting::Boolean fastBoot;
  VFS::Pak pak;
  bool homebrewMode = false;
  auto arcade() const -> bool { return information.arcade; }
  auto konamiGV() const -> bool { return information.konamiGV; }

  enum class Region : u32 { NTSCJ, NTSCU, PAL };

  auto name() const -> string { return information.name; }
  auto region() const -> Region { return information.region; }
  auto frequency() const -> u32 { return 33'868'800; }
  auto gpuFrequency() const -> u32 { return information.gpuFrequency; }

  //system.cpp
  auto game() -> string;
  auto run() -> void;
  auto load(Node::System& node, string name) -> bool;
  auto unload() -> void;
  auto save() -> void;
  auto power(bool reset) -> void;

  //serialization.cpp
  auto serialize(bool synchronize = true) -> serializer;
  // Writes the same state as serialize() into an existing serializer, so run-ahead can reuse one
  // buffer without a per-frame allocation. The caller puts [s] in writing mode first
  // (serializer::setWriting()).
  auto serializeInto(serializer& s, bool synchronize = true) -> void;
  auto unserialize(serializer&) -> bool;
  // Run-ahead restores its own mid-run snapshot every frame and keeps the compiled-code cache
  // instead of dropping it on every restore; full save-state loads still reset the recompiler.
  bool preserveRecompilerCacheOnUnserialize = false;
  // Opt-in Vulkan renderer selection and debug knobs (option "Renderer", "Renderer Check").
  bool rendererVulkan = false;
  bool rendererCheckFail = false;
  u32 runAheadFrames = 0;
  void* vulkanLoader = nullptr;
  string pipelineCache;
  std::mutex windowMutex;
  void* hostWindow = nullptr;
  u64 windowGeneration = 0;
  static auto hold(void* window, bool held) -> void;
  auto syncHostWindow() -> void;
  ~System();

private:
  struct Information {
    string name = "PlayStation";
    Region region = Region::NTSCJ;
    u32 gpuFrequency = 53'693'175;
    bool arcade = false;
    bool konamiGV = false;
  } information;

  //serialization.cpp
  auto serialize(serializer&, bool synchronize) -> void;
};

extern Random random;
extern System system;

auto Region::NTSCJ() -> bool { return system.region() == System::Region::NTSCJ; }
auto Region::NTSCU() -> bool { return system.region() == System::Region::NTSCU; }
auto Region::PAL()   -> bool { return system.region() == System::Region::PAL;   }
