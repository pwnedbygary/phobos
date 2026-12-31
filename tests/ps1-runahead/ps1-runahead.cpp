//PS1 Run-Ahead correctness: state snapshot -> run 1-2 frames -> restore -> continue must equal the
//same continuation without look-ahead, for both the SLJIT recompiler and the interpreter, with no
//corruption or drift in CPU/GPU/VRAM/SPU/audio state. Also verifies the run-ahead global flags:
//the real frame suppresses video but produces its audio once, look-ahead frames suppress audio (so
//the audio streams' resampler state stays at the base snapshot) and only the last presents video.
//Prints host serialize/unserialize wall time per snapshot. On phobos_core's own objects
//(CMakeLists.txt target ps1-runahead, run by ctest); no private paths or host state are used.
#include <ps1/ps1.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace ares {
  struct Ps1RunAheadTestPlatform : Platform {
    std::vector<u8> biosROM;
    u64 videoCalls = 0;
    u64 audioHash = 1469598103934665603ull;
    u64 audioFrames = 0;

    auto clearCounters() -> void {
      videoCalls = 0;
      audioHash = 1469598103934665603ull;
      audioFrames = 0;
    }

    auto pak(Node::Object node) -> std::shared_ptr<vfs::directory> override {
      auto pak = std::make_shared<vfs::directory>();
      if(node && node->name() == "PlayStation") {
        pak->append("bios.rom", vfs::memory::open(std::span<const u8>{biosROM.data(), biosROM.size()}));
      }
      return pak;
    }

    auto video(Node::Video::Screen, const u32* data, u32 pitch, u32 width, u32 height) -> void override {
      (void)data; (void)pitch; (void)width; (void)height;
      videoCalls++;
    }

    auto audio(Node::Audio::Stream stream) -> void override {
      f64 samples[2];
      while(stream->pending()) {
        u32 channels = stream->read(samples);
        for(u32 c = 0; c < channels; c++) {
          u64 bits = 0;
          std::memcpy(&bits, &samples[c], sizeof(bits));
          audioHash ^= bits;
          audioHash *= 1099511628211ull;
        }
        audioFrames++;
      }
    }
  };
  static Ps1RunAheadTestPlatform testPlatform;
  Platform* platform = &testPlatform;
}

namespace {

using namespace ares::PlayStation;

u32 checks = 0;
u32 failures = 0;

#define CHECK(condition, ...) do { \
  checks++; \
  if(!(condition)) { \
    failures++; \
    std::printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
    std::printf(__VA_ARGS__); \
    std::printf("\n"); \
  } \
} while(0)

auto rtype(u32 funct, u32 rs, u32 rt, u32 rd, u32 sa) -> u32 {
  return (rs << 21) | (rt << 16) | (rd << 11) | (sa << 6) | funct;
}
auto itype(u32 op, u32 rs, u32 rt, s32 imm) -> u32 {
  return (op << 26) | (rs << 21) | (rt << 16) | (u32(imm) & 0xffff);
}
auto LUI(u32 rt, u32 imm)      -> u32 { return itype(0x0f, 0, rt, (s32)imm); }
auto ORI(u32 rt, u32 rs, u32 imm) -> u32 { return itype(0x0d, rs, rt, (s32)imm); }
auto ANDI(u32 rt, u32 rs, u32 imm) -> u32 { return itype(0x0c, rs, rt, (s32)imm); }
auto ADDIU(u32 rt, u32 rs, s32 imm) -> u32 { return itype(0x09, rs, rt, imm); }
auto LW(u32 rt, u32 rs, s32 off) -> u32 { return itype(0x23, rs, rt, off); }
auto SW(u32 rt, u32 rs, s32 off) -> u32 { return itype(0x2b, rs, rt, off); }
auto SH(u32 rt, u32 rs, s32 off) -> u32 { return itype(0x29, rs, rt, off); }
auto BNE(u32 rs, u32 rt, s32 off) -> u32 { return itype(0x05, rs, rt, off); }
auto ADDU(u32 rd, u32 rs, u32 rt) -> u32 { return rtype(0x21, rs, rt, rd, 0); }
auto XOR(u32 rd, u32 rs, u32 rt)  -> u32 { return rtype(0x26, rs, rt, rd, 0); }
auto OR(u32 rd, u32 rs, u32 rt)   -> u32 { return rtype(0x25, rs, rt, rd, 0); }
auto MULT(u32 rs, u32 rt)         -> u32 { return rtype(0x18, rs, rt, 0, 0); }
auto MFLO(u32 rd)                 -> u32 { return rtype(0x12, 0, 0, rd, 0); }
auto J(u32 target)                -> u32 { return (0x02u << 26) | ((target >> 2) & 0x03ffffff); }
auto JR(u32 rs)                   -> u32 { return rtype(0x08, rs, 0, 0, 0); }
auto MFC2(u32 rt, u32 rd)         -> u32 { return (0x12u << 26) | (rd << 11) | (rt << 16); }
auto COP2Command(u32 command)     -> u32 { return (0x12u << 26) | (1u << 25) | command; }
auto NOP()                        -> u32 { return 0; }

//A small deterministic program in the synthetic BIOS: evolves RAM, scratchpad, an SPU voice and
//GPU fill rectangles every loop. The CPU is in a tight loop, not enabling interrupts; the GPU's
//vertical blank still ends each frame on its own clock.
auto buildBios() -> std::vector<u8> {
  constexpr u32 BiosBase = 0xbfc00000;
  std::vector<u32> words;
  auto emit = [&](u32 word) -> u32 { words.push_back(word); return (u32)(words.size() - 1) * 4; };

  emit(LUI(1, 0x8000));           // r1 = 0x80001000 (RAM data)
  emit(ORI(1, 1, 0x1000));
  emit(LUI(2, 0x1f80));           // r2 = 0x1f801810 (GP0)
  emit(ORI(2, 2, 0x1810));
  emit(ORI(3, 2, 4));             // r3 = GP1
  emit(LUI(4, 0x1f80));           // r4 = 0x1f801c00 (SPU)
  emit(ORI(4, 4, 0x1c00));
  emit(LUI(5, 0));                // r5 = outer counter
  emit(LUI(10, 0x1f80));          // r10 = 0x1f800000 (scratchpad)
  emit(LUI(8, 0x0300));           // GP1 03h: display enabled (bit 0 = 0)
  emit(SW(8, 3, 0));
  emit(ORI(7, 0, 0x3fff));        // SPU main volume left/right max
  emit(SH(7, 4, 0x180));
  emit(SH(7, 4, 0x182));
  emit(SH(7, 4, 0x000));          // voice 0 volume left/right max
  emit(SH(7, 4, 0x002));
  emit(ORI(7, 0, 0x1000));        // voice 0 pitch
  emit(SH(7, 4, 0x004));
  emit(SH(0, 4, 0x006));          // voice 0 start address 0
  emit(SH(0, 4, 0x00e));          // voice 0 repeat address 0
  emit(ORI(7, 0, 0x0fff));        // ADSR rates
  emit(SH(7, 4, 0x008));
  emit(SH(7, 4, 0x00a));
  emit(ORI(7, 0, 1));
  emit(SH(7, 4, 0x188));          // key on voice 0
  emit(ADDIU(9, 0, 3));           // r9 = multiplier
  u32 loopOffset = 0;
  loopOffset = emit(ADDIU(6, 0, 20000));  // inner delay counter
  u32 innerOffset = (u32)words.size() * 4;
  emit(ADDIU(6, 6, -1));
  {
    //BNE back to innerOffset: immediate is words from the delay-slot PC
    u32 branchPc = (u32)words.size() * 4;
    u32 delaySlotPc = branchPc + 4;
    s32 offset = ((s32)innerOffset - (s32)delaySlotPc) / 4;
    emit(BNE(6, 0, offset));
  }
  emit(NOP());
  emit(ADDIU(5, 5, 1));           // outer counter++
  emit(SW(5, 1, 0));              // RAM[0x1000] = counter
  emit(LW(7, 1, 4));
  emit(XOR(7, 7, 5));
  emit(ADDU(7, 7, 5));
  emit(SW(7, 1, 4));              // RAM[0x1004] = evolving value
  emit(MULT(5, 9));
  emit(MFLO(8));
  emit(SW(8, 1, 8));              // RAM[0x1008] = lo(counter * 3)
  emit(SW(5, 10, 0));             // scratchpad[0] = counter
  emit(ANDI(7, 5, 0xff));         // color = 0x02000000 | (counter & 0xff)
  emit(LUI(8, 0x0200));
  emit(OR(8, 8, 7));
  emit(SW(8, 2, 0));
  emit(LUI(8, 0x0010));           // xy = (32, 16)
  emit(ORI(8, 8, 0x0020));
  emit(SW(8, 2, 0));
  emit(LUI(8, 0x0008));           // size = (32, 8)
  emit(ORI(8, 8, 0x0020));
  emit(SW(8, 2, 0));
  emit(J(BiosBase + loopOffset));
  emit(NOP());

  std::vector<u8> rom(512_KiB, 0);
  for(size_t i = 0; i < words.size() && (i + 1) * 4 <= rom.size(); i++) {
    u32 w = words[i];
    rom[i * 4 + 0] = (u8)(w >> 0);
    rom[i * 4 + 1] = (u8)(w >> 8);
    rom[i * 4 + 2] = (u8)(w >> 16);
    rom[i * 4 + 3] = (u8)(w >> 24);
  }
  return rom;
}

ares::Node::System root;

auto loadSystem(bool recompiler) -> bool {
  if(root) {
    root->unload();
    root.reset();
  }
  ares::scheduler.reset();
  ares::testPlatform.biosROM = buildBios();
  ares::PlayStation::option("Recompiler", recompiler ? "true" : "false");
  if(const char* renderer = std::getenv("PHOBOS_PS1_GPU_RENDERER")) {
    if(!std::strcmp(renderer, "vulkan") || !std::strcmp(renderer, "Vulkan"))
      ares::PlayStation::option("Renderer", "Vulkan");
    else
      ares::PlayStation::option("Renderer", "Software");
  }
  if(const char* scale = std::getenv("PHOBOS_PS1_GPU_SCALE")) {
    ares::PlayStation::option("Internal Resolution", nall::string{std::atoi(scale)});
  }
  if(!ares::PlayStation::load(root, "[Sony] PlayStation (NTSC-J)")) return false;
  for(auto& screen : root->find<ares::Node::Video::Screen>()) screen->setSyncPresent(true);
  for(auto& port : root->find<ares::Node::Port>()) {
    if(port->type() == "Controller") {
      if(port->allocate("Digital Gamepad")) port->connect();
    } else if(port->type() == "Memory Card") {
      if(port->allocate("Memory Card")) port->connect();
    }
  }
  ares::PlayStation::system.homebrewMode = true;  // deterministic power-on random seed
  root->power();
  // Non-zero SPU RAM so the keyed-on voice produces non-zero audio samples for the audio check.
  for(u32 i = 0; i < ares::PlayStation::spu.ram.size; i++) {
    ares::PlayStation::spu.ram.data[i] = (u8)(i * 37 + 11);
  }
  return true;
}

struct State {
  //Semantic snapshot: every serialized component's bytes, with the coroutine stack dump that
  //Thread::serialize embeds in non-synchronizing mode zeroed out (stack padding bytes are not
  //architectural state; all registers, clocks and memories stay compared exactly).
  std::vector<u8> serialized;
  u64 audioHash = 0;
  u64 audioFrames = 0;
  u64 videoCalls = 0;
};

auto captureState() -> State {
  State state;
  auto appendComponent = [&](auto& component, bool thread) {
    serializer cs;
    component.serialize(cs);
    size_t oldSize = state.serialized.size();
    state.serialized.resize(oldSize + cs.size());
    std::memcpy(state.serialized.data() + oldSize, cs.data(), cs.size());
    if(thread) {
      //Thread::serialize writes _frequency, _scalar, _clock (24 bytes), then the raw coroutine
      //stack (Thread::Size bytes) and the resume flag; the stack's unused bytes differ with
      //execution history, so mask only the stack region.
      constexpr size_t kStackOffset = 24;
      const size_t stackSize = (size_t)ares::Thread::Size;
      if(cs.size() >= kStackOffset + stackSize) {
        std::memset(state.serialized.data() + oldSize + kStackOffset, 0, stackSize);
      }
    }
  };
  appendComponent(ares::PlayStation::memory, false);
  appendComponent(ares::PlayStation::cpu, true);
  appendComponent(ares::PlayStation::gpu, true);
  appendComponent(ares::PlayStation::spu, true);
  appendComponent(ares::PlayStation::mdec, true);
  appendComponent(ares::PlayStation::disc, false);
  appendComponent(ares::PlayStation::controllerPort1, false);
  appendComponent(ares::PlayStation::memoryCardPort1, false);
  appendComponent(ares::PlayStation::controllerPort2, false);
  appendComponent(ares::PlayStation::memoryCardPort2, false);
  appendComponent(ares::PlayStation::interrupt, false);
  appendComponent(ares::PlayStation::peripheral, false);
  appendComponent(ares::PlayStation::dma, true);
  appendComponent(ares::PlayStation::timer, false);
  appendComponent(ares::PlayStation::expansion, false);
  state.audioHash = ares::testPlatform.audioHash;
  state.audioFrames = ares::testPlatform.audioFrames;
  state.videoCalls = ares::testPlatform.videoCalls;
  return state;
}

auto firstDifference(const std::vector<u8>& a, const std::vector<u8>& b) -> size_t {
  size_t count = std::min(a.size(), b.size());
  for(size_t i = 0; i < count; i++) if(a[i] != b[i]) return i;
  return a.size() == b.size() ? (size_t)-1 : count;
}

constexpr u32 BaseFrames = 4;
constexpr u32 MeasureFrames = 6;

auto runCase(const char* label, bool recompiler, s32 lookahead) -> void {
  std::printf("PS1 run-ahead case: %s, %s, lookahead=%d\n", label, recompiler ? "JIT" : "interpreter", lookahead);

  CHECK(loadSystem(recompiler), "%s: system failed to load", label);
  for(u32 i = 0; i < BaseFrames; i++) root->run();
  serializer baseSnapshot;
  baseSnapshot.setWriting();
  ares::PlayStation::system.serializeInto(baseSnapshot, false);

  //Both paths start from the exact same serialized base state (including the SPU's globals that
  //power-on does not clear across loads) with a clean audio resampler and empty JIT cache.
  auto restoreBase = [&]() -> bool {
    serializer reader;
    reader.setReadingFrom(baseSnapshot.data(), baseSnapshot.size());
    ares::PlayStation::system.preserveRecompilerCacheOnUnserialize = false;
    bool ok = root->unserialize(reader);
    //The audio stream's resampler is not part of the core state: reset it identically for both
    //paths so the audio sample sequence check is meaningful.
    ares::PlayStation::spu.stream->setResamplerFrequency(48000);
    ares::testPlatform.clearCounters();
    return ok;
  };

  //Reference: MeasureFrames normal frames from the base snapshot.
  CHECK(restoreBase(), "%s: base restore failed (reference)", label);
  for(u32 i = 0; i < MeasureFrames; i++) root->run();
  State reference = captureState();
  CHECK(!reference.serialized.empty(), "%s: reference state is empty", label);
  CHECK(reference.audioFrames > 0, "%s: reference produced no audio frames", label);
  CHECK(reference.videoCalls == MeasureFrames, "%s: reference presented %llu of %u frames",
        label, (unsigned long long)reference.videoCalls, MeasureFrames);
  std::printf("  reference: state=%zu bytes audioFrames=%llu videoCalls=%llu\n",
      reference.serialized.size(), (unsigned long long)reference.audioFrames,
      (unsigned long long)reference.videoCalls);

  //Run-ahead: MeasureFrames iterations of
  //  real frame (video suppressed, audio produced once) -> snapshot ->
  //  lookahead frames (audio suppressed; video only on the last) -> restore.
  CHECK(restoreBase(), "%s: base restore failed (run-ahead)", label);
  serializer writer;
  u64 serializeUs = 0, unserializeUs = 0;
  u32 serializeCalls = 0;
  for(u32 frame = 0; frame < MeasureFrames; frame++) {
    ::ares::setRunAheadAudio(false);
    ::ares::setRunAhead(true);
    root->run();
    const u64 audioBeforeLookahead = ares::testPlatform.audioFrames;

    writer.setWriting();
    auto serStart = std::chrono::steady_clock::now();
    ares::PlayStation::system.serializeInto(writer, false);
    serializeUs += (u64)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - serStart).count();
    serializeCalls++;
    CHECK(writer.size() == 4421658, "%s: full snapshot size %u != 4421658 bytes", label, writer.size());

    ::ares::PlayStation::cpu.recompiler.beginLookAhead();
    for(s32 look = 1; look <= lookahead; look++) {
      ::ares::setRunAheadAudio(true);
      ::ares::setRunAhead(look < lookahead);
      root->run();
    }
    CHECK(ares::testPlatform.audioFrames == audioBeforeLookahead,
          "%s: look-ahead frame produced audio (%llu -> %llu)", label,
          (unsigned long long)audioBeforeLookahead, (unsigned long long)ares::testPlatform.audioFrames);
    ::ares::setRunAhead(false);
    ::ares::setRunAheadAudio(false);

    serializer reader;
    reader.setReadingFrom(writer.data(), writer.size());
    ares::PlayStation::system.preserveRecompilerCacheOnUnserialize = true;
    auto unserStart = std::chrono::steady_clock::now();
    bool restored = false;
    {
      struct LookAheadGuard {
        bool restoredOk = false;
        ~LookAheadGuard() { ::ares::PlayStation::cpu.recompiler.endLookAhead(restoredOk); }
      } guard;
      guard.restoredOk = root->unserialize(reader);
      restored = guard.restoredOk;
    }
    unserializeUs += (u64)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - unserStart).count();
    ares::PlayStation::system.preserveRecompilerCacheOnUnserialize = false;
    CHECK(restored, "%s: unserialize failed on frame %u", label, frame);
  }
  CHECK(reference.serialized.size() == 4421117, "%s: captured state size %zu != 4421117 bytes",
        label, reference.serialized.size());
  State ranAhead = captureState();
  CHECK(ranAhead.videoCalls == MeasureFrames, "%s: run-ahead presented %llu of %u frames",
        label, (unsigned long long)ranAhead.videoCalls, MeasureFrames);
  CHECK(ranAhead.audioFrames == reference.audioFrames,
        "%s: audio frame count differs: run-ahead %llu, reference %llu", label,
        (unsigned long long)ranAhead.audioFrames, (unsigned long long)reference.audioFrames);
  CHECK(ranAhead.audioHash == reference.audioHash,
        "%s: audio samples differ: run-ahead %016llx, reference %016llx", label,
        (unsigned long long)ranAhead.audioHash, (unsigned long long)reference.audioHash);
  size_t diff = firstDifference(ranAhead.serialized, reference.serialized);
  CHECK(diff == (size_t)-1,
        "%s: serialized state differs at byte %zu (run-ahead %zu bytes, reference %zu bytes)", label,
        diff, ranAhead.serialized.size(), reference.serialized.size());
  if(diff != (size_t)-1) {
    u32 shown = 0;
    for(size_t i = diff; i < std::min(ranAhead.serialized.size(), reference.serialized.size()) && shown < 6; i++) {
      if(ranAhead.serialized[i] != reference.serialized[i]) {
        std::printf("  diff[%zu] = %02x / %02x\n", i, ranAhead.serialized[i], reference.serialized[i]);
        shown++;
      }
    }
  }
  if(diff == (size_t)-1 && ranAhead.audioHash == reference.audioHash) {
    std::printf("  ok: state and audio identical after %u look-ahead iterations\n", MeasureFrames);
  }
  std::printf("  host timing: serialize=%.1f us, unserialize=%.1f us (%u calls)\n",
      serializeCalls ? (double)serializeUs / serializeCalls : 0.0,
      serializeCalls ? (double)unserializeUs / serializeCalls : 0.0, serializeCalls);
}


namespace PS = ares::PlayStation;

constexpr u32 TestVector       = 0x8000'0080;
constexpr u32 TestProgramBase  = 0x8000'1000;
constexpr u32 TestTarget       = 0x8000'2000;
constexpr u32 TestMutator      = 0x8000'3000;
constexpr u32 TestBlocked      = 0x8000'4000;

auto loadJitCore() -> bool {
  if(root) {
    root->unload();
    root.reset();
  }
  ares::scheduler.reset();
  ares::testPlatform.biosROM.assign(512_KiB, 0x00);
  PS::option("Recompiler", "true");
  return PS::load(root, "[Sony] PlayStation (NTSC-J)");
}

auto powerJitComponents() -> void {
  PS::expansion.power(true);
  PS::memory.power(true);
  PS::cpu.power(true);
  PS::disc.power(true);
  PS::interrupt.power(true);
  PS::peripheral.power(true);
  PS::timer.power(true);
  ares::scheduler.power(PS::cpu);
}

auto resetJitCpu(bool recompiler = true) -> void {
  powerJitComponents();
  PS::cpu.ram.fill(0);
  PS::cpu.scratchpad.fill(0);
  PS::cpu.recompiler.enabled = recompiler;
  PS::cpu.recompiler.reset();
  PS::cpu.recompiler.resetStats();
  PS::cpu.ipu.pc = 0;
  PS::cpu.ipu.pd = 4;
}

auto writeWords(u32 base, const std::vector<u32>& words) -> void {
  for(u32 i = 0; i < words.size(); i++) PS::cpu.ram.write<Word>(base + i * 4, words[i]);
}

auto withStop(const std::vector<u32>& words) -> std::vector<u32> {
  std::vector<u32> result = words;
  result.push_back(LUI(31, 0xc000));
  result.push_back(JR(31));
  result.push_back(NOP());
  return result;
}

auto runCpuToStop(u32 maxCalls = 200000) -> bool {
  for(u32 n = 0; n < maxCalls; n++) {
    PS::cpu.main();
    if(PS::cpu.ipu.pc == TestVector) return true;
  }
  return false;
}

auto snapshotCpuState() -> std::vector<u8> {
  serializer s;
  s.setWriting();
  ares::scheduler.setSynchronize(true);
  PS::cpu.serialize(s);
  ares::scheduler.setSynchronize(false);
  return std::vector<u8>(s.data(), s.data() + s.size());
}

auto restoreCpuState(const std::vector<u8>& state) -> void {
  serializer s;
  s.setReadingFrom(state.data(), (u32)state.size());
  ares::scheduler.setSynchronize(true);
  PS::system.preserveRecompilerCacheOnUnserialize = true;
  PS::cpu.serialize(s);
  PS::system.preserveRecompilerCacheOnUnserialize = false;
  ares::scheduler.setSynchronize(false);
}

auto captureArchState() -> std::vector<u8> {
  serializer s;
  s.setWriting();
  auto& cpu = PS::cpu;
  s(cpu.ipu.r);
  s(cpu.ipu.lo); s(cpu.ipu.hi); s(cpu.ipu.pb); s(cpu.ipu.pc); s(cpu.ipu.pd);
  s(cpu.fastBooted);
  s(cpu.scc.cause.exceptionCode);
  s(cpu.scc.cause.interruptPending);
  s(cpu.scc.cause.coprocessorError);
  s(cpu.scc.cause.branchTaken);
  s(cpu.scc.cause.branchDelay);
  s(cpu.scc.status.interruptMask);
  for(auto& frame : cpu.scc.status.frame) {
    s(frame.interruptEnable);
    s(frame.userMode);
  }
  s(cpu.scc.epc);
  s(cpu.scc.targetAddress);
  s(cpu.scc.badVirtualAddress);
  s(cpu.breakpoint.active);
  s(cpu.breakpoint.lastPC);
  for(u32 n = 0; n < 2; n++) {
    u32 index = cpu.delay.load[n].target ? (u32)(cpu.delay.load[n].target - cpu.ipu.r) : ~0u;
    s(index);
    s(cpu.delay.load[n].source);
    s(cpu.delay.branch[n].slot);
    s(cpu.delay.branch[n].take);
    s(cpu.delay.branch[n].address);
  }
  s(cpu.delay.loadPending);
  s(cpu.delay.branchPending);
  s(cpu.mulDivRemaining);
  s(cpu.mulOperand);
  s(cpu.instructionsSinceYield);
  s(cpu.gte.remaining);
  s(cpu.gte.latch.active);
  s(cpu.gte.lzcrDelay);
  s(cpu.gtePending.count);
  s(std::span<u8>{cpu.ram.data, cpu.ram.size});
  s(std::span<u8>{cpu.scratchpad.data, cpu.scratchpad.size});
  return std::vector<u8>(s.data(), s.data() + s.size());
}

auto checkStatesEqual(const char* label, const std::vector<u8>& a, const std::vector<u8>& b) -> void {
  CHECK(a.size() == b.size(), "%s: state sizes differ (%zu / %zu)", label, a.size(), b.size());
  size_t diff = firstDifference(a, b);
  CHECK(diff == (size_t)-1, "%s: architectural states differ at byte %zu", label, diff);
}

//(1) Unmodified RAM and BIOS blocks compiled during look-ahead are retained across endLookAhead().
auto testLookAheadRetainsUnmodifiedBlocks() -> void {
  std::printf("PS1 run-ahead regression: unmodified RAM/BIOS block retention\n");
  resetJitCpu();
  auto& cpu = PS::cpu;
  auto& rc = cpu.recompiler;

  writeWords(TestProgramBase, withStop({ADDIU(1, 0, 1), ADDIU(2, 1, 2)}));
  rc.beginLookAhead();
  u8* ramCode = rc.block(TestProgramBase);
  u32 ramIdx = rc.sectionIndex(TestProgramBase);
  bool ramBuilt = rc.holds(ramIdx) && rc.sectionTable[ramIdx] != nullptr;
  rc.endLookAhead(true);
  CHECK(ramCode != nullptr, "look-ahead RAM block was not emitted");
  CHECK(ramBuilt, "look-ahead RAM section was not built");
  CHECK(rc.holds(ramIdx), "unmodified RAM section was dropped on endLookAhead");
  CHECK(rc.sectionTable[ramIdx] != nullptr, "unmodified RAM sectionTable entry was dropped");

  const u32 biosAddr = 0xbfc0'1000;
  std::vector<u32> biosProg = withStop({ADDIU(3, 0, 7)});
  for(u32 i = 0; i < biosProg.size(); i++) {
    std::memcpy(PS::bios.data + 0x1000 + i * 4, &biosProg[i], sizeof(u32));
  }
  rc.beginLookAhead();
  u8* biosCode = rc.block(biosAddr);
  u32 biosIdx = rc.sectionIndex(biosAddr);
  bool biosBuilt = rc.holds(biosIdx) && rc.sectionTable[biosIdx] != nullptr;
  rc.endLookAhead(true);
  CHECK(biosCode != nullptr, "look-ahead BIOS block was not emitted");
  CHECK(biosBuilt, "look-ahead BIOS section was not built");
  CHECK(rc.holds(biosIdx), "unmodified BIOS section was dropped on endLookAhead");
  CHECK(rc.sectionTable[biosIdx] != nullptr, "unmodified BIOS sectionTable entry was dropped");

  //fastBooted changing during look-ahead forces every look-ahead-emitted section to drop.
  cpu.fastBooted = 0;
  rc.beginLookAhead();
  cpu.fastBooted = 1;
  u8* forcedCode = rc.block(TestTarget);
  u32 targetIdx = rc.sectionIndex(TestTarget);
  bool forcedBuilt = rc.holds(targetIdx);
  bool forceDrop = rc.lookAheadForceDropEmitted;
  cpu.fastBooted = 0;
  rc.endLookAhead(true);
  CHECK(forcedCode != nullptr && forcedBuilt, "forced-drop look-ahead block was not emitted");
  CHECK(forceDrop, "look-ahead fastBooted mutation did not set lookAheadForceDropEmitted");
  CHECK(!rc.holds(targetIdx), "lookAheadForceDropEmitted did not drop the emitted section");
  CHECK(rc.sectionTable[targetIdx] == nullptr, "forced-drop sectionTable entry was not cleared");
}

//(2) Look-ahead modifying RAM (inline store to a non-code page and SMC store to a code page) and
//compiling from the modified RAM drops the mismatched section once the base state is restored.
auto testLookAheadModifiedRamDropsSections() -> void {
  for(bool codePage : {false, true}) {
    const char* label = codePage ? "code-page SMC" : "non-code-page inline store";
    std::printf("PS1 run-ahead regression: modified RAM drop (%s)\n", label);
    resetJitCpu();
    auto& cpu = PS::cpu;
    auto& rc = cpu.recompiler;

    const std::vector<u32> mainWords = {LUI(1, 0x8000), ORI(1, 1, 0x2000), JR(1), NOP()};
    const std::vector<u32> targetWords = withStop({ADDIU(5, 0, 0x111)});
    const std::vector<u32> mutatorWords = {
      LUI(1, 0x8000), ORI(1, 1, 0x2000),
      LUI(2, 0x2405), ORI(2, 2, 0x0222),  //ADDIU r5, r0, 0x222
      SW(2, 1, 0),
      LUI(3, 0x8000), ORI(3, 3, 0x2000), JR(3), NOP(),
    };
    writeWords(TestProgramBase, mainWords);
    writeWords(TestTarget, targetWords);
    writeWords(TestMutator, mutatorWords);

    u32 targetIdx = rc.sectionIndex(TestTarget);
    if(codePage) {
      CHECK(rc.block(TestTarget) != nullptr, "%s: base target block did not compile", label);
      CHECK(rc.holds(targetIdx), "%s: base target section missing", label);
    }
    cpu.ipu.pc = TestProgramBase;
    cpu.ipu.pd = TestProgramBase + 4;
    std::vector<u8> baseState = snapshotCpuState();
    rc.resetStats();
    rc.beginLookAhead();

    cpu.ipu.pc = TestMutator;
    cpu.ipu.pd = TestMutator + 4;
    CHECK(runCpuToStop(), "%s: look-ahead mutator did not reach the stop vector", label);
    CHECK(cpu.ram.read<Word>(TestTarget) == ADDIU(5, 0, 0x222),
          "%s: look-ahead store did not modify target instruction", label);
    CHECK(rc.holds(targetIdx), "%s: look-ahead did not compile the modified target block", label);
    if(codePage) {
      CHECK(rc.smcInvalidations > 0, "%s: SMC store did not invalidate the code-page section", label);
    } else {
      CHECK(rc.inlineStores > 0, "%s: non-code-page store did not use the inline store path", label);
    }

    restoreCpuState(baseState);
    rc.endLookAhead(true);
    CHECK(!rc.holds(targetIdx), "%s: mismatched section survived endLookAhead", label);
    CHECK(rc.sectionTable[targetIdx] == nullptr, "%s: mismatched sectionTable entry survived", label);

    CHECK(cpu.ipu.pc == TestProgramBase, "%s: restore did not restore the base PC", label);
    CHECK(runCpuToStop(), "%s: base program did not reach the stop vector after restore", label);
    if(cpu.ipu.r[5] != 0x111) {
      CHECK(false, "%s: restored execution ran look-ahead-modified code (r5=%08x)", label, cpu.ipu.r[5]);
    }
    std::vector<u8> jitState = captureArchState();

    resetJitCpu(false);
    writeWords(TestProgramBase, mainWords);
    writeWords(TestTarget, targetWords);
    writeWords(TestMutator, mutatorWords);
    cpu.ipu.pc = TestProgramBase;
    cpu.ipu.pd = TestProgramBase + 4;
    CHECK(runCpuToStop(), "%s: interpreter reference did not reach the stop vector", label);
    std::vector<u8> interpState = captureArchState();
    checkStatesEqual(label, jitState, interpState);
  }
}

//(3) A compiled frame suspended at an Event::Frame boundary (inCompiledCode) with look-ahead
//icache clear, new emits and a near-full allocator defers allocator.release() until both
//!inCompiledCode and !codePoolPinned, then resumes bit-exact.
auto testLookAheadDeferredRecycle() -> void {
  std::printf("PS1 run-ahead regression: deferred code-pool recycle across Event::Frame\n");
  resetJitCpu();
  auto& cpu = PS::cpu;
  auto& rc = cpu.recompiler;

  const std::vector<u32> baseProgram = withStop({ADDIU(1, 0, 5), ADDIU(2, 1, 9)});
  writeWords(TestProgramBase, baseProgram);
  writeWords(TestTarget, withStop({ADDIU(2, 0, 7)}));
  writeWords(TestBlocked, withStop({ADDIU(3, 0, 9)}));
  cpu.ipu.pc = TestProgramBase;
  cpu.ipu.pd = TestProgramBase + 4;
  std::vector<u8> baseState = snapshotCpuState();
  rc.resetStats();

  u8* oldCode = rc.block(TestProgramBase);
  u32 oldIdx = rc.sectionIndex(TestProgramBase);
  CHECK(oldCode != nullptr && rc.holds(oldIdx), "base compiled block missing");
  u8 oldBytes[32] = {};
  if(oldCode) std::memcpy(oldBytes, oldCode, sizeof(oldBytes));

  //Event::Frame returned while CPU is suspended inside a compiled block.
  rc.inCompiledCode = true;
  rc.beginLookAhead();
  rc.clearSections();
  CHECK(rc.sections.empty(), "clearSections did not empty sections (test expects empty at look-ahead clear)");

  //run()'s empty-sections path while pinned/in compiled code must rebuild tables in place and defer.
  rc.enabled = false;
  u32 executed = rc.run();
  rc.enabled = true;
  CHECK(executed == 1, "run() did not fall back to stepOnce() while disabled");
  CHECK(!rc.sections.empty(), "run() did not initialize section tables while a compiled frame was live");
  CHECK(rc.recyclePending, "run() did not mark the deferred code-pool recycle");

  u8* newCode = rc.block(TestTarget);
  u32 newIdx = rc.sectionIndex(TestTarget);
  CHECK(newCode != nullptr && rc.holds(newIdx), "look-ahead new emit failed while pinned");
  CHECK(rc.lookAheadEmits.size() >= 1, "look-ahead new emit was not recorded");

  //Force near-full allocator; the next emit must refuse to recycle while live.
  u32 available = rc.allocator.available();
  const u32 leave = 512_KiB + 256;
  if(available > leave) rc.allocator.reserve(available - leave);
  CHECK(rc.allocator.available() < 1_MiB, "allocator was not forced near-full");
  u32 availableBefore = rc.allocator.available();
  u8* blocked = rc.block(TestBlocked);
  CHECK(blocked == nullptr, "near-full allocator emitted a block while the code pool was pinned");
  CHECK(rc.recyclePending, "near-full allocator did not keep recyclePending set");
  CHECK(rc.totalResets == 1, "deferred capacity recycle counted %llu resets (expected 1)",
        (unsigned long long)rc.totalResets);
  CHECK(rc.allocator.available() == availableBefore, "allocator.release() ran while a compiled frame was live");
  CHECK(std::memcmp(oldBytes, oldCode, sizeof(oldBytes)) == 0,
        "live compiled code was corrupted while it was still needed");

  restoreCpuState(baseState);
  rc.endLookAhead(true);
  CHECK(rc.inCompiledCode, "endLookAhead did not restore the snapshot inCompiledCode state");
  CHECK(!rc.codePoolPinned, "endLookAhead left the code pool pinned");
  CHECK(rc.recyclePending, "endLookAhead cleared a pending code-pool recycle");
  CHECK(rc.allocator.available() == availableBefore,
        "allocator.release() ran during endLookAhead while the compiled frame was live");
  CHECK(std::memcmp(oldBytes, oldCode, sizeof(oldBytes)) == 0,
        "live compiled code was corrupted during endLookAhead");

  rc.inCompiledCode = false;  //the suspended compiled block returns
  CHECK(runCpuToStop(), "base program did not run after the deferred recycle");
  CHECK(rc.totalResets == 1, "deferred capacity recycle reset count changed (%llu)",
        (unsigned long long)rc.totalResets);
  CHECK(rc.allocator.available() > 60_MiB, "deferred allocator.release() did not restore the pool");
  CHECK(cpu.ipu.r[2] == 14, "base program result differs after deferred recycle (r2=%u)", cpu.ipu.r[2]);
  std::vector<u8> jitState = captureArchState();

  resetJitCpu(false);
  writeWords(TestProgramBase, baseProgram);
  writeWords(TestTarget, withStop({ADDIU(2, 0, 7)}));
  writeWords(TestBlocked, withStop({ADDIU(3, 0, 9)}));
  cpu.ipu.pc = TestProgramBase;
  cpu.ipu.pd = TestProgramBase + 4;
  CHECK(runCpuToStop(), "interpreter reference did not reach the stop vector");
  std::vector<u8> interpState = captureArchState();
  checkStatesEqual("deferred recycle", jitState, interpState);
}

//(4) A 256-word NOP slide with a small yield budget or forced-sync window must not emit an
//overlapping block at every instruction offset, and must remain bit-exact with the interpreter.
auto testLookAheadNoOverlappingEmitSpiral() -> void {
  std::printf("PS1 run-ahead regression: pre-emit budget guard (256-word NOP slide)\n");
  std::vector<u32> slide(256, NOP());
  slide.push_back(LUI(31, 0xc000));
  slide.push_back(JR(31));
  slide.push_back(NOP());

  auto runOnce = [&](bool recompiler, bool smallCycles, std::vector<u8>& state, u64& emits) -> bool {
    resetJitCpu(recompiler);
    auto& cpu = PS::cpu;
    auto& rc = cpu.recompiler;
    writeWords(TestProgramBase, slide);
    cpu.ipu.pc = TestProgramBase;
    cpu.ipu.pd = TestProgramBase + 4;
    if(smallCycles) {
      cpu.cyclesUntilForcedSync = 2;
    } else {
      cpu.instructionsSinceYield = 400;  //yieldBudget 112 < 256-word block
    }
    rc.resetStats();
    bool ok = runCpuToStop();
    emits = rc.totalEmits;
    state = captureArchState();
    return ok;
  };

  for(bool smallCycles : {false, true}) {
    const char* label = smallCycles ? "small cyclesUntilForcedSync" : "small yield budget";
    std::vector<u8> jitState, interpState;
    u64 jitEmits = 0, interpEmits = 0;
    CHECK(runOnce(true, smallCycles, jitState, jitEmits), "%s: JIT did not reach the stop vector", label);
    CHECK(runOnce(false, smallCycles, interpState, interpEmits), "%s: interpreter did not reach the stop vector", label);
    CHECK(jitEmits >= 1 && jitEmits <= 3, "%s: emitted %llu overlapping blocks for the NOP slide",
          label, (unsigned long long)jitEmits);
    CHECK(interpEmits == 0, "%s: interpreter emitted %llu blocks", label, (unsigned long long)interpEmits);
    checkStatesEqual(label, jitState, interpState);
  }
}

//Real scheduler Event::Frame while CPU is suspended inside a compiled block.
auto testActualEventFrameInCompiledCode() -> void {
  std::printf("PS1 run-ahead regression: Event::Frame suspended in compiled JIT block\n");
  CHECK(loadSystem(true), "Event::Frame test: system failed to load");
  auto& cpu = PS::cpu;
  auto& rc = cpu.recompiler;
  writeWords(TestProgramBase, {J(TestProgramBase), NOP()});
  cpu.ipu.pc = TestProgramBase;
  cpu.ipu.pd = TestProgramBase + 4;
  cpu.scc.status.frame[0].interruptEnable = 1;
  bool sawInCompiled = false;
  for(u32 frame = 0; frame < 4 && !sawInCompiled; frame++) {
    root->run();
    if(rc.inCompiledCode) sawInCompiled = true;
  }
  CHECK(sawInCompiled, "Event::Frame did not return while CPU was inside compiled code (inCompiledCode=%d)",
        (int)rc.inCompiledCode);
  if(rc.inCompiledCode) {
    u32 suspendedIdx = rc.sectionIndex(TestProgramBase);
    u8* suspendedCode = nullptr;
    if(rc.holds(suspendedIdx)) suspendedCode = rc.sections[suspendedIdx]->blocks[rc.wordIndex(TestProgramBase)];
    CHECK(suspendedCode != nullptr, "Event::Frame: suspended block code pointer missing");
    u8 suspendedBytes[32] = {};
    if(suspendedCode) std::memcpy(suspendedBytes, suspendedCode, sizeof(suspendedBytes));
    //Take the normal run-ahead boundary here: snapshot, begin look-ahead, clear cache and emit,
    //restore, then end look-ahead; the suspended compiled block's saved JIT return address must
    //stay valid across the whole sequence.
    serializer writer;
    writer.setWriting();
    PS::system.serializeInto(writer, false);
    CHECK(writer.size() == 4421658, "Event::Frame snapshot size %u != 4421658", writer.size());
    rc.beginLookAhead();
    u8* targetCode = rc.block(TestTarget);
    CHECK(targetCode != nullptr, "Event::Frame look-ahead emit failed");
    u32 targetIdx = rc.sectionIndex(TestTarget);
    CHECK(rc.holds(targetIdx), "Event::Frame look-ahead section missing");
    rc.clearSections();
    CHECK(rc.sections.empty(), "Event::Frame look-ahead clearSections failed");
    //Force the allocator near full so the next emit must defer recycling while pinned.
    u32 available = rc.allocator.available();
    if(available > 512_KiB + 256) rc.allocator.reserve(available - (512_KiB + 256));
    u32 availableBefore = rc.allocator.available();
    u8* blocked = rc.block(TestBlocked);
    CHECK(blocked == nullptr, "Event::Frame look-ahead emitted despite near-full allocator while pinned");
    CHECK(rc.recyclePending, "Event::Frame look-ahead did not defer recycle");
    CHECK(rc.allocator.available() == availableBefore, "Event::Frame look-ahead released the code pool while pinned");
    if(suspendedCode) {
      CHECK(std::memcmp(suspendedBytes, suspendedCode, sizeof(suspendedBytes)) == 0,
            "Event::Frame look-ahead overwrote live compiled code");
    }
    serializer reader;
    reader.setReadingFrom(writer.data(), writer.size());
    PS::system.preserveRecompilerCacheOnUnserialize = true;
    bool restored = false;
    {
      struct Guard {
        bool ok = false;
        ~Guard() { PS::cpu.recompiler.endLookAhead(ok); }
      } guard;
      guard.ok = root->unserialize(reader);
      restored = guard.ok;
    }
    PS::system.preserveRecompilerCacheOnUnserialize = false;
    CHECK(restored, "Event::Frame restore failed");
    CHECK(rc.inCompiledCode, "Event::Frame endLookAhead did not restore inCompiledCode");
    CHECK(rc.allocator.available() == availableBefore, "Event::Frame endLookAhead released a pinned code pool");
    if(suspendedCode) {
      CHECK(std::memcmp(suspendedBytes, suspendedCode, sizeof(suspendedBytes)) == 0,
            "Event::Frame restore overwrote live compiled code");
    }
    //Resume the suspended compiled block for one more real frame; it must return cleanly rather
    //than jump into a released/reused code pool.
    ::ares::setRunAhead(false);
    ::ares::setRunAheadAudio(false);
    root->run();
    CHECK(cpu.ipu.pc >= 0x8000'0000, "Event::Frame resumed into invalid PC %08x", cpu.ipu.pc);
  }
}

//(5) Look-ahead restore must not leave writeQueue.stalled stuck true when no write work remains.
auto testLookAheadWriteQueueStallCleared() -> void {
  std::printf("PS1 run-ahead regression: writeQueue.stalled cleared across restore\n");
  resetJitCpu();
  auto& cpu = PS::cpu;
  auto& rc = cpu.recompiler;
  cpu.writeQueue.stalled = false;
  cpu.writeQueue.count = 0;
  cpu.writeQueue.remaining = 0;
  std::vector<u8> baseState = snapshotCpuState();

  rc.beginLookAhead();
  cpu.writeQueue.stalled = true;
  cpu.ioPoll.address = 0x1f80'1100;
  cpu.ioPoll.pc = TestProgramBase;
  cpu.ioPoll.count = 3;
  rc.endLookAhead(true);
  CHECK(!cpu.writeQueue.stalled, "endLookAhead left writeQueue.stalled stuck true");
  CHECK(cpu.ioPoll.address == 0 && cpu.ioPoll.pc == 0 && cpu.ioPoll.count == 0,
        "endLookAhead did not clear ioPoll");

  cpu.writeQueue.stalled = true;
  cpu.ioPoll.address = 0x1f80'1100;
  cpu.ioPoll.pc = TestProgramBase;
  cpu.ioPoll.count = 3;
  restoreCpuState(baseState);
  CHECK(!cpu.writeQueue.stalled, "snapshot restore left writeQueue.stalled stuck true");
  CHECK(cpu.ioPoll.address == 0 && cpu.ioPoll.pc == 0 && cpu.ioPoll.count == 0,
        "snapshot restore did not clear ioPoll");

  //The baseState itself may carry stalled=true with count=remaining=0; unserialize clears it and
  //endLookAhead(true) must not overwrite it back from lookAheadBaseWriteQueueStalled.
  cpu.writeQueue.count = 0;
  cpu.writeQueue.remaining = 0;
  cpu.writeQueue.stalled = true;
  std::vector<u8> stalledBase = snapshotCpuState();
  rc.beginLookAhead();
  restoreCpuState(stalledBase);
  CHECK(!cpu.writeQueue.stalled, "restore of a stuck baseState left writeQueue.stalled true");
  rc.endLookAhead(true);
  CHECK(!cpu.writeQueue.stalled, "endLookAhead(true) restored a stuck baseState stalled flag");
}

//(6) Major regression: base snapshot suspended mid compiled block on page P; look-ahead clears
//sections and runs a frame (initSectionTables), restore/endLookAhead must keep writePages[P]
//null while the code pool is pinned. A same-page SW after resume must take recompilerStoreSlow,
//invalidate compiled code on P, exit the suspended block and execute the new instruction; clean
//pages recover once the suspended block has exited.
auto testLookAheadSuspendedStorePageTable() -> void {
  std::printf("PS1 run-ahead regression: suspended block same-page SW page table\n");
  constexpr u32 PageP           = 0x8000'1000;  //page P: suspended block, target and look-ahead emit
  constexpr u32 HarmlessData    = 0x8000'3000;  //clean data page used before the snapshot
  constexpr u32 SuspendedBlock  = 0x8000'1fe0;  //GTE command, MFC2 wait helper, SW, JR r12 loop
  constexpr u32 SuspendedTarget = 0x8000'1000;  //same-page target word
  constexpr u32 SuspendedNext   = 0x8000'2000;  //page Q jump-back target after resume
  constexpr u32 r7Initial       = 25;
  constexpr u32 oldDelta        = 5;
  constexpr u32 newDelta        = 17;

  CHECK(loadSystem(true), "suspended store test: system failed to load");
  auto& cpu = PS::cpu;
  auto& rc = cpu.recompiler;
  cpu.ram.fill(0);
  writeWords(TestVector, {J(TestVector), NOP()});

  writeWords(PageP, withStop({ADDIU(7, 7, oldDelta)}));
  writeWords(SuspendedNext, {J(SuspendedTarget), NOP()});
  writeWords(SuspendedBlock, {
    COP2Command(0x16),  //NCDT latency 44: leaves GTE remaining for the next helper's wait
    MFC2(10, 0),        //helper wait: step(~42) crosses cyclesUntilForcedSync -> synchronize
    JR(12),             //loop on page P before the snapshot, jump to page Q after restore
    SW(9, 11, 0),       //delay-slot store: harmless clean RAM before the snapshot, page P after restore
  });
  cpu.ipu.r[7] = r7Initial;
  cpu.ipu.r[9] = 0;
  cpu.ipu.r[10] = 0;
  cpu.ipu.r[11] = HarmlessData;
  cpu.ipu.r[12] = SuspendedBlock;
  cpu.ipu.pc = SuspendedBlock;
  cpu.ipu.pd = SuspendedBlock + 4;
  cpu.scc.status.enable.coprocessor0 = true;
  cpu.scc.status.enable.coprocessor2 = true;
  cpu.prefetched[0] = cpu.prefetched[1] = {};
  cpu.recompilerPopulateIcacheRange(SuspendedBlock, SuspendedBlock + 0xc, SuspendedNext);
  cpu.cyclesUntilForcedSync = 20;  //> blockCycles (5), < GTE wait step (~42)
  rc.resetStats();

  bool suspended = false;
  for(u32 frame = 0; frame < 8 && !suspended; frame++) {
    root->run();
    if(rc.inCompiledCode) suspended = true;
  }
  CHECK(suspended, "Event::Frame did not suspend inside the compiled loop on page P");
  CHECK(rc.holds(rc.sectionIndex(SuspendedBlock)), "suspended block section missing after Event::Frame");
  CHECK(cpu.ram.read<Word>(SuspendedTarget) == ADDIU(7, 7, oldDelta),
        "harmless pre-snapshot SW touched the target word on page P");
  CHECK(cpu.ipu.r[7] == r7Initial && cpu.ipu.r[11] == HarmlessData && cpu.ipu.r[12] == SuspendedBlock,
        "suspended loop lost its pre-snapshot register state");

  serializer writer;
  writer.setWriting();
  PS::system.serializeInto(writer, false);
  CHECK(writer.size() == 4421658, "suspended-store snapshot size %u != 4421658", writer.size());

  rc.beginLookAhead();
  rc.clearSections();
  CHECK(rc.sections.empty(), "look-ahead clearSections did not empty sections");
  //Make the look-ahead delay-slot store replace the page P target with a self-looping J and
  //exit through page Q, so the look-ahead-emitted block on page P is mismatched by the base
  //restore and dropped (only page Q's unmodified J block is retained).
  cpu.ipu.r[9] = J(SuspendedTarget);
  cpu.ipu.r[11] = SuspendedTarget;
  cpu.ipu.r[12] = SuspendedNext;
  root->run();
  CHECK(rc.recyclePending, "look-ahead root->run() did not defer recycle after initSectionTables");
  CHECK(rc.writePagesRebuildPending, "initSectionTables did not defer writePages rebuild while pinned");

  serializer reader;
  reader.setReadingFrom(writer.data(), writer.size());
  PS::system.preserveRecompilerCacheOnUnserialize = true;
  bool restored = false;
  {
    struct Guard {
      bool ok = false;
      ~Guard() { PS::cpu.recompiler.endLookAhead(ok); }
    } guard;
    guard.ok = root->unserialize(reader);
    restored = guard.ok;
  }
  PS::system.preserveRecompilerCacheOnUnserialize = false;
  CHECK(restored, "suspended-store base restore failed");
  CHECK(rc.inCompiledCode, "endLookAhead did not restore the suspended compiled frame");
  CHECK(!rc.codePoolPinned, "endLookAhead left the code pool pinned");
  const u32 pageP = (PageP & 0x1f'ffff) >> 12;
  const u32 cleanPage = 5;
  CHECK(rc.writePages.size() == 512, "writePages size %zu != 512", rc.writePages.size());
  CHECK(rc.writePages[pageP] == nullptr,
        "writePages[P] was rebuilt non-null while the suspended compiled block on page P was live");
  CHECK(rc.writePages[cleanPage] == nullptr,
        "pinned look-ahead exposed a clean-page inline store before the suspended block exited");

  const u32 targetIdx = rc.sectionIndex(SuspendedTarget);
  CHECK(!rc.holds(targetIdx), "look-ahead-emitted page P section survived restore");
  u8* oldTargetCode = rc.block(SuspendedTarget);
  CHECK(oldTargetCode != nullptr && rc.holds(targetIdx),
        "restored old target block on page P did not compile");
  CHECK(rc.writePages[pageP] == nullptr, "compiling page P section exposed inline stores while suspended");

  //Resume the suspended MFC2 helper. The next SW uses the new same-page address/value, so it must
  //exit through recompilerStoreSlow and invalidate the compiled old target before JR r12 jumps out.
  cpu.ipu.r[9] = ADDIU(7, 7, newDelta);
  cpu.ipu.r[11] = PageP;
  cpu.ipu.r[12] = SuspendedNext;
  const u64 coldBefore = rc.coldMemCalls;
  const u64 inlineBefore = rc.inlineStores;
  const u64 smcBefore = rc.smcInvalidations;
  ::ares::setRunAhead(false);
  ::ares::setRunAheadAudio(false);
  root->run();
  const u32 jitR7 = cpu.ipu.r[7];
  CHECK(jitR7 == r7Initial + newDelta,
        "resumed suspended block executed stale target (r7=%u, expected %u)", jitR7, r7Initial + newDelta);
  CHECK(rc.coldMemCalls == coldBefore + 1,
        "same-page SW did not take recompilerStoreSlow (cold %llu -> %llu)",
        (unsigned long long)coldBefore, (unsigned long long)rc.coldMemCalls);
  CHECK(rc.inlineStores == inlineBefore,
        "same-page SW used the inline store while the compiled frame was suspended (%llu -> %llu)",
        (unsigned long long)inlineBefore, (unsigned long long)rc.inlineStores);
  CHECK(rc.smcInvalidations == smcBefore + 1,
        "same-page SW did not invalidate the compiled target on page P (%llu -> %llu)",
        (unsigned long long)smcBefore, (unsigned long long)rc.smcInvalidations);
  CHECK(rc.writePages.size() == 512, "writePages shrunk after suspended block exit");
  CHECK(rc.writePages[cleanPage] == cpu.ram.data + cleanPage * 4096,
        "writePages did not recover for clean page %u after the suspended block exited", cleanPage);
  CHECK(!rc.writePagesRebuildPending, "writePages rebuild still pending after the suspended block exited");

  resetJitCpu(false);
  writeWords(SuspendedTarget, withStop({ADDIU(7, 7, newDelta)}));
  cpu.ipu.r[7] = r7Initial;
  cpu.ipu.pc = SuspendedTarget;
  cpu.ipu.pd = SuspendedTarget + 4;
  CHECK(runCpuToStop(), "interpreter target reference did not reach the stop vector");
  CHECK(cpu.ipu.r[7] == jitR7,
        "JIT target result r7=%u differs from interpreter r7=%u", jitR7, cpu.ipu.r[7]);
}
}

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  runCase("JIT 1-frame", true, 1);
  runCase("JIT 2-frame", true, 2);
  runCase("interpreter 1-frame", false, 1);
  runCase("interpreter 2-frame", false, 2);
  if(loadJitCore()) {
    testLookAheadRetainsUnmodifiedBlocks();
    testLookAheadModifiedRamDropsSections();
    testLookAheadDeferredRecycle();
    testLookAheadNoOverlappingEmitSpiral();
    testLookAheadWriteQueueStallCleared();
  } else {
    CHECK(false, "regression core failed to load");
  }
  testActualEventFrameInCompiledCode();
  testLookAheadSuspendedStorePageTable();
  ::ares::setRunAhead(false);
  ::ares::setRunAheadAudio(false);
  if(root) root->unload();
  root.reset();
  ares::scheduler.reset();
  std::printf("ps1-runahead: %u checks, %u failed\n", checks, failures);
  return failures ? 1 : 0;
}
