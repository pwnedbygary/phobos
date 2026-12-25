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

    const u64 emitsBefore = ares::PlayStation::cpu.recompiler.totalEmits;
    const u64 resetsBefore = ares::PlayStation::cpu.recompiler.totalResets;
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
    bool restored = root->unserialize(reader);
    unserializeUs += (u64)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - unserStart).count();
    ares::PlayStation::system.preserveRecompilerCacheOnUnserialize = false;
    CHECK(restored, "%s: unserialize failed on frame %u", label, frame);
    if(ares::PlayStation::cpu.recompiler.totalEmits != emitsBefore
    || ares::PlayStation::cpu.recompiler.totalResets != resetsBefore) {
      ares::PlayStation::cpu.recompiler.reset();
    }
  }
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

}

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  runCase("JIT 1-frame", true, 1);
  runCase("JIT 2-frame", true, 2);
  runCase("interpreter 1-frame", false, 1);
  runCase("interpreter 2-frame", false, 2);
  ::ares::setRunAhead(false);
  ::ares::setRunAheadAudio(false);
  if(root) root->unload();
  root.reset();
  ares::scheduler.reset();
  std::printf("ps1-runahead: %u checks, %u failed\n", checks, failures);
  return failures ? 1 : 0;
}
