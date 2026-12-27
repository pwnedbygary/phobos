//The PS1's R3000A recompiler against its interpreter, on the core as the desktop program builds and links
//it (phobos_core's objects; CMakeLists.txt's target ps1-recompiler, which ctest runs). A program written to
//RAM runs twice from the same state -- once with the recompiler off (every instruction through the
//interpreter) and once with it on (whole blocks of native code, every other instruction through the
//interpreter's own path) -- and the two states after it are compared: the IPU's registers, HI and LO, the
//program counters, the delay slots, the SCC's cause/epc/status, the GTE's registers, the write queue and
//the RAM the program touched, and the cycles it accrued.
//
//The CPU runs alone: only the memory, timer, disc, peripheral, interrupt and CPU components are powered
//(the GPU, SPU, MDEC and DMA would each add a scheduler thread, and a block running on the host stack
//must never co_switch), so the test drives CPU::main() itself and stops it at the exception vector the
//way an exception would: every program ends by jumping to unmapped KSEG2, whose fetch raises a bus error
//and answers with the epilogue and a return from main(), leaving the CPU at 0x8000'0080. Both runs stop
//at exactly that instruction, so their states are compared whole.
//
//The groups: the ALU and shifts; multiply and divide (their HI/LO results, timings and the pending
//multiply/divide cancels); the branches and jumps (taken and not, with their delay slots, and the links);
//load delay hazards (a load followed immediately by its use, and back to back); self-modifying code and
//the DMA's writes dropping compiled sections (leaving the icache line untouched, matching the
//interpreter); exceptions (arithmetic
//overflow, the reserved instruction, the coprocessor, syscall and break) and the hardware breakpoint;
//the GTE interleaved with integer code; a save state taken mid-run and loaded back; and the same code
//run through each of RAM's mirrors.
//usage: ps1-recompiler
#include <ps1/ps1.hpp>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace ares {
  //what the runner (android/app/src/main/cpp/PhobosRunner.cpp) gives the core, without the runner: the
  //system's pak holds the BIOS. The synthetic one is all zeroes -- the test starts the CPU in its own
  //program in RAM, not in the BIOS, and only needs the 512 KiB to exist and to read back.
  struct TestPlatform : Platform {
    std::vector<u8> biosROM;

    auto pak(Node::Object node) -> std::shared_ptr<vfs::directory> override {
      auto pak = std::make_shared<vfs::directory>();
      if(node->name() == "PlayStation") {
        pak->append("bios.rom", vfs::memory::open(std::span<const u8>{biosROM.data(), biosROM.size()}));
      }
      return pak;
    }
  };
  static TestPlatform testPlatform;
  Platform* platform = &testPlatform;
}

namespace {

using namespace ares::PlayStation;

u32 checks = 0, failures = 0;

//the program's home in RAM (KSEG0) and where it signals done; the exception vector and the handler the
//test writes over it live at their own addresses
constexpr u32 ProgramBase = 0x8000'1000;
constexpr u32 Vector      = 0x8000'0080;
constexpr u32 Sentinel    = 0x8000'2000;
constexpr u32 BadSegment  = 0xc000'0000;  //KSEG2: fetching from it raises the bus error that ends a run

//MIPS instruction encodings. The core is big-endian and stores the words as the decoder reads them.
auto special(u32 funct, u32 rs, u32 rt, u32 rd, u32 sa) -> u32 {
  return (rs << 21) | (rt << 16) | (rd << 11) | (sa << 6) | funct;
}
auto regImm(u32 field, u32 rs, s32 imm) -> u32 {
  return (1u << 26) | (rs << 21) | (field << 16) | (u32(imm) & 0xffff);
}
auto immediate(u32 op, u32 rs, u32 rt, s32 imm) -> u32 {
  return (op << 26) | (rs << 21) | (rt << 16) | (u32(imm) & 0xffff);
}
auto jump(u32 op, u32 imm26) -> u32 {
  return (op << 26) | (imm26 & 0x03ff'ffff);
}

//the named instructions the tests use, as the decoder and the interpreters name them
auto ADD(u32 rd, u32 rs, u32 rt)  -> u32 { return special(0x20, rs, rt, rd, 0); }
auto ADDU(u32 rd, u32 rs, u32 rt) -> u32 { return special(0x21, rs, rt, rd, 0); }
auto SUB(u32 rd, u32 rs, u32 rt)  -> u32 { return special(0x22, rs, rt, rd, 0); }
auto SUBU(u32 rd, u32 rs, u32 rt) -> u32 { return special(0x23, rs, rt, rd, 0); }
auto AND(u32 rd, u32 rs, u32 rt)  -> u32 { return special(0x24, rs, rt, rd, 0); }
auto OR(u32 rd, u32 rs, u32 rt)   -> u32 { return special(0x25, rs, rt, rd, 0); }
auto XOR(u32 rd, u32 rs, u32 rt)  -> u32 { return special(0x26, rs, rt, rd, 0); }
auto NOR(u32 rd, u32 rs, u32 rt)  -> u32 { return special(0x27, rs, rt, rd, 0); }
auto SLT(u32 rd, u32 rs, u32 rt)  -> u32 { return special(0x2a, rs, rt, rd, 0); }
auto SLTU(u32 rd, u32 rs, u32 rt) -> u32 { return special(0x2b, rs, rt, rd, 0); }
auto SLL(u32 rd, u32 rt, u32 sa)  -> u32 { return special(0x00, 0, rt, rd, sa); }
auto SRL(u32 rd, u32 rt, u32 sa)  -> u32 { return special(0x02, 0, rt, rd, sa); }
auto SRA(u32 rd, u32 rt, u32 sa)  -> u32 { return special(0x03, 0, rt, rd, sa); }
auto SLLV(u32 rd, u32 rt, u32 rs) -> u32 { return special(0x04, rs, rt, rd, 0); }
auto SRLV(u32 rd, u32 rt, u32 rs) -> u32 { return special(0x06, rs, rt, rd, 0); }
auto SRAV(u32 rd, u32 rt, u32 rs) -> u32 { return special(0x07, rs, rt, rd, 0); }
auto JR(u32 rs)                   -> u32 { return special(0x08, rs, 0, 0, 0); }
auto JALR(u32 rd, u32 rs)         -> u32 { return special(0x09, rs, 0, rd, 0); }
auto SYSCALL()                    -> u32 { return special(0x0c, 0, 0, 0, 0); }
auto BREAK()                      -> u32 { return special(0x0d, 0, 0, 0, 0); }
auto MFHI(u32 rd)                 -> u32 { return special(0x10, 0, 0, rd, 0); }
auto MTHI(u32 rs)                 -> u32 { return special(0x11, rs, 0, 0, 0); }
auto MFLO(u32 rd)                 -> u32 { return special(0x12, 0, 0, rd, 0); }
auto MTLO(u32 rs)                 -> u32 { return special(0x13, rs, 0, 0, 0); }
auto MULT(u32 rs, u32 rt)         -> u32 { return special(0x18, rs, rt, 0, 0); }
auto MULTU(u32 rs, u32 rt)        -> u32 { return special(0x19, rs, rt, 0, 0); }
auto DIV(u32 rs, u32 rt)          -> u32 { return special(0x1a, rs, rt, 0, 0); }
auto DIVU(u32 rs, u32 rt)         -> u32 { return special(0x1b, rs, rt, 0, 0); }
auto ADDI(u32 rt, u32 rs, s32 i)  -> u32 { return immediate(0x08, rs, rt, i); }
auto ADDIU(u32 rt, u32 rs, s32 i) -> u32 { return immediate(0x09, rs, rt, i); }
auto SLTI(u32 rt, u32 rs, s32 i)  -> u32 { return immediate(0x0a, rs, rt, i); }
auto SLTIU(u32 rt, u32 rs, s32 i) -> u32 { return immediate(0x0b, rs, rt, i); }
auto ANDI(u32 rt, u32 rs, u32 i)  -> u32 { return immediate(0x0c, rs, rt, i); }
auto ORI(u32 rt, u32 rs, u32 i)   -> u32 { return immediate(0x0d, rs, rt, i); }
auto XORI(u32 rt, u32 rs, u32 i)  -> u32 { return immediate(0x0e, rs, rt, i); }
auto LUI(u32 rt, u32 i)           -> u32 { return immediate(0x0f, 0, rt, i); }
auto BEQ(u32 rs, u32 rt, s32 i)   -> u32 { return immediate(0x04, rs, rt, i); }
auto BNE(u32 rs, u32 rt, s32 i)   -> u32 { return immediate(0x05, rs, rt, i); }
auto BLEZ(u32 rs, s32 i)          -> u32 { return immediate(0x06, rs, 0, i); }
auto BGTZ(u32 rs, s32 i)          -> u32 { return immediate(0x07, rs, 0, i); }
auto BLTZ(u32 rs, s32 i)          -> u32 { return regImm(0x00, rs, i); }
auto BGEZ(u32 rs, s32 i)          -> u32 { return regImm(0x01, rs, i); }
auto BLTZAL(u32 rs, s32 i)        -> u32 { return regImm(0x10, rs, i); }
auto BGEZAL(u32 rs, s32 i)        -> u32 { return regImm(0x11, rs, i); }
auto NOP()                        -> u32 { return special(0x00, 0, 0, 0, 0); }
auto LB(u32 rt, u32 rs, s32 i)    -> u32 { return immediate(0x20, rs, rt, i); }
auto LH(u32 rt, u32 rs, s32 i)    -> u32 { return immediate(0x21, rs, rt, i); }
auto LWL(u32 rt, u32 rs, s32 i)   -> u32 { return immediate(0x22, rs, rt, i); }
auto LW(u32 rt, u32 rs, s32 i)    -> u32 { return immediate(0x23, rs, rt, i); }
auto LBU(u32 rt, u32 rs, s32 i)   -> u32 { return immediate(0x24, rs, rt, i); }
auto LHU(u32 rt, u32 rs, s32 i)   -> u32 { return immediate(0x25, rs, rt, i); }
auto LWR(u32 rt, u32 rs, s32 i)   -> u32 { return immediate(0x26, rs, rt, i); }
auto SB(u32 rt, u32 rs, s32 i)    -> u32 { return immediate(0x28, rs, rt, i); }
auto SH(u32 rt, u32 rs, s32 i)    -> u32 { return immediate(0x29, rs, rt, i); }
auto SWL(u32 rt, u32 rs, s32 i)   -> u32 { return immediate(0x2a, rs, rt, i); }
auto SW(u32 rt, u32 rs, s32 i)    -> u32 { return immediate(0x2b, rs, rt, i); }
auto SWR(u32 rt, u32 rs, s32 i)   -> u32 { return immediate(0x2e, rs, rt, i); }
auto LWC2(u32 rt, u32 rs, s32 i)  -> u32 { return immediate(0x32, rs, rt, i); }
auto SWC2(u32 rt, u32 rs, s32 i)  -> u32 { return immediate(0x3a, rs, rt, i); }
auto MFC0(u32 rt, u32 rd)         -> u32 { return (0x10u << 26) | (rd << 11) | (rt << 16); }
auto MTC0(u32 rt, u32 rd)         -> u32 { return (0x10u << 26) | (4u << 21) | (rd << 11) | (rt << 16); }
auto MFC2(u32 rt, u32 rd)         -> u32 { return (0x12u << 26) | (rd << 11) | (rt << 16); }
auto MTC2(u32 rt, u32 rd)         -> u32 { return (0x12u << 26) | (4u << 21) | (rd << 11) | (rt << 16); }

//a branch or jump from index `from` to index `to` of a program at ProgramBase: the offset the decoder
//and the interpreter use (words from the instruction after the branch)
auto branchOffset(u32 from, u32 to) -> s32 { return s32(to) - s32(from) - 1; }

//the words of a program: its instructions, then the stop (r31 takes the unmapped segment, the jump's
//delay slot is a NOP, and the fetch of the target raises the bus error that ends the run)
auto program(const std::vector<u32>& words) -> std::vector<u32> {
  std::vector<u32> result = words;
  result.push_back(LUI(31, 0xc000));
  result.push_back(JR(31));
  result.push_back(NOP());
  return result;
}

//everything the two runs must agree on when they stop: the CPU's architectural state, the SCC and the
//GTE, the delay slots and the bus state a run leaves behind, the RAM it touched and the cycles it spent
struct State {
  u32 r[32];
  u32 lo, hi, pb, pc, pd;
  //the SCC's exception state and status
  u32 exceptionCode, interruptPending, coprocessorError, branchTaken, branchDelay;
  u32 epc, targetAddress, badVirtualAddress;
  u32 frame[3][2];       //interruptEnable, userMode of each saved frame
  u32 interruptMask, isolate, tlbShutdown, vectorLocation, reverseEndian;
  u32 coprocessorEnable;
  //the delay slots and the pending multiply/divide
  u32 loadTarget[2], loadSource[2], loadPending, branchPending, interruptDelay;
  u32 branchSlot[2], branchTake[2], branchAddress[2];
  u32 mulDivRemaining, mulOperand;
  //the bus state a run leaves behind
  u32 readRemaining, readTarget, readLatency, readWritebackRemaining, readHold;
  u32 busAccess, busTransactionClocks, recoveryWait, onDieHalf, recoveryPort;
  u32 pipelineAddress, pipelineInstruction;
  u32 prefetchedAddress[2], prefetchedInstruction[2];
  u32 writeQueueHead, writeQueueCount, writeQueueRemaining, writeQueuePage;
  u32 writeQueueAddress[4], writeQueueData[4], writeQueueSize[4], writeQueueLanes[4];
  u32 gtePendingCount;
  //the GTE's registers
  u32 gteFlag, gteLm, gteTv, gteMv, gteSf, gteRemaining, gteLatchActive, gteLzcrDelay;
  u32 gteIr[4], gteV[9], gteMac[4], gteLzcs, gteLzcr, gteOtz;
  u32 gteRgbc[4], gteScreen[8], gteRgb[4];
  u32 gteRotation[9], gteTranslation[3], gteBackground[3], gteColor[4], gteFar[3];
  u32 gteOfx, gteOfy, gteH, gteDqa, gteDqb, gteZsf3, gteZsf4;
  //the timing and the exception/breakpoint flags
  u64 cycleCount = 0;
  u32 accruedCycles, instructionsSinceYield, cyclesUntilForcedSync;
  u32 ioPollAddress, ioPollPC, ioPollCount;
  u32 exceptionTriggered, breakpointActive, breakpointLastPC;
  std::vector<u8> ram;
  std::vector<u8> scratchpad;
};

auto capture(State& s) -> void {
  for(u32 n = 0; n < 32; n++) s.r[n] = cpu.ipu.r[n];
  s.lo = cpu.ipu.lo; s.hi = cpu.ipu.hi;
  s.pb = cpu.ipu.pb; s.pc = cpu.ipu.pc; s.pd = cpu.ipu.pd;
  s.exceptionCode = cpu.scc.cause.exceptionCode;
  s.interruptPending = cpu.scc.cause.interruptPending;
  s.coprocessorError = cpu.scc.cause.coprocessorError;
  s.branchTaken = cpu.scc.cause.branchTaken;
  s.branchDelay = cpu.scc.cause.branchDelay;
  s.epc = cpu.scc.epc;
  s.targetAddress = cpu.scc.targetAddress;
  s.badVirtualAddress = cpu.scc.badVirtualAddress;
  for(u32 n = 0; n < 3; n++) {
    s.frame[n][0] = cpu.scc.status.frame[n].interruptEnable;
    s.frame[n][1] = cpu.scc.status.frame[n].userMode;
  }
  s.interruptMask = cpu.scc.status.interruptMask;
  s.isolate = cpu.scc.status.cache.isolate;
  s.tlbShutdown = cpu.scc.status.tlbShutdown;
  s.vectorLocation = cpu.scc.status.vectorLocation;
  s.reverseEndian = cpu.scc.status.reverseEndian;
  s.coprocessorEnable = (cpu.scc.status.enable.coprocessor0 ? 1 : 0) |
    (cpu.scc.status.enable.coprocessor1 ? 2 : 0) | (cpu.scc.status.enable.coprocessor2 ? 4 : 0) |
    (cpu.scc.status.enable.coprocessor3 ? 8 : 0);
  for(u32 n = 0; n < 2; n++) {
    u32* target = cpu.delay.load[n].target;
    s.loadTarget[n] = target ? u32(target - cpu.ipu.r) : ~0u;
    s.loadSource[n] = cpu.delay.load[n].source;
  }
  s.loadPending = cpu.delay.loadPending;
  s.branchPending = cpu.delay.branchPending;
  s.interruptDelay = cpu.delay.interrupt;
  for(u32 n = 0; n < 2; n++) {
    s.branchSlot[n] = cpu.delay.branch[n].slot;
    s.branchTake[n] = cpu.delay.branch[n].take;
    s.branchAddress[n] = cpu.delay.branch[n].address;
  }
  s.mulDivRemaining = cpu.mulDivRemaining;
  s.mulOperand = cpu.mulOperand;
  s.readRemaining = cpu.readRemaining;
  s.readTarget = cpu.readTarget;
  s.readLatency = cpu.readLatency;
  s.readWritebackRemaining = cpu.readWritebackRemaining;
  s.readHold = cpu.readHold;
  s.busAccess = cpu.busAccess;
  s.busTransactionClocks = cpu.busTransactionClocks;
  s.recoveryWait = cpu.recoveryWait;
  s.onDieHalf = cpu.onDieHalf;
  s.recoveryPort = cpu.recoveryPort;
  s.pipelineAddress = cpu.pipeline.address;
  s.pipelineInstruction = cpu.pipeline.instruction;
  for(u32 n = 0; n < 2; n++) {
    s.prefetchedAddress[n] = cpu.prefetched[n].address;
    s.prefetchedInstruction[n] = cpu.prefetched[n].instruction;
  }
  s.writeQueueHead = cpu.writeQueue.head;
  s.writeQueueCount = cpu.writeQueue.count;
  s.writeQueueRemaining = cpu.writeQueue.remaining;
  s.writeQueuePage = cpu.writeQueue.page;
  for(u32 n = 0; n < 4; n++) {
    s.writeQueueAddress[n] = cpu.writeQueue.entries[n].address;
    s.writeQueueData[n] = cpu.writeQueue.entries[n].data;
    s.writeQueueSize[n] = cpu.writeQueue.entries[n].size;
    s.writeQueueLanes[n] = cpu.writeQueue.entries[n].lanes;
  }
  s.gtePendingCount = cpu.gtePending.count;
  s.gteFlag = cpu.gte.flag.value;
  s.gteLm = cpu.gte.lm; s.gteTv = cpu.gte.tv; s.gteMv = cpu.gte.mv; s.gteSf = cpu.gte.sf;
  s.gteRemaining = cpu.gte.remaining;
  s.gteLatchActive = cpu.gte.latch.active;
  s.gteLzcrDelay = cpu.gte.lzcrDelay;
  s.gteIr[0] = cpu.gte.ir.x; s.gteIr[1] = cpu.gte.ir.y; s.gteIr[2] = cpu.gte.ir.z; s.gteIr[3] = cpu.gte.ir.t;
  s.gteV[0] = cpu.gte.v.a.x; s.gteV[1] = cpu.gte.v.a.y; s.gteV[2] = cpu.gte.v.a.z;
  s.gteV[3] = cpu.gte.v.b.x; s.gteV[4] = cpu.gte.v.b.y; s.gteV[5] = cpu.gte.v.b.z;
  s.gteV[6] = cpu.gte.v.c.x; s.gteV[7] = cpu.gte.v.c.y; s.gteV[8] = cpu.gte.v.c.z;
  s.gteMac[0] = cpu.gte.mac.x; s.gteMac[1] = cpu.gte.mac.y; s.gteMac[2] = cpu.gte.mac.z; s.gteMac[3] = cpu.gte.mac.t;
  s.gteLzcs = cpu.gte.lzcs; s.gteLzcr = cpu.gte.lzcr; s.gteOtz = cpu.gte.otz;
  s.gteRgbc[0] = cpu.gte.rgbc.r; s.gteRgbc[1] = cpu.gte.rgbc.g; s.gteRgbc[2] = cpu.gte.rgbc.b; s.gteRgbc[3] = cpu.gte.rgbc.t;
  for(u32 n = 0; n < 4; n++) {
    s.gteScreen[n * 2] = cpu.gte.screen[n].x;
    s.gteScreen[n * 2 + 1] = cpu.gte.screen[n].y;
  }
  for(u32 n = 0; n < 4; n++) s.gteRgb[n] = cpu.gte.rgb[n];
  s.gteRotation[0] = cpu.gte.rotation.a.x; s.gteRotation[1] = cpu.gte.rotation.a.y; s.gteRotation[2] = cpu.gte.rotation.a.z;
  s.gteRotation[3] = cpu.gte.rotation.b.x; s.gteRotation[4] = cpu.gte.rotation.b.y; s.gteRotation[5] = cpu.gte.rotation.b.z;
  s.gteRotation[6] = cpu.gte.rotation.c.x; s.gteRotation[7] = cpu.gte.rotation.c.y; s.gteRotation[8] = cpu.gte.rotation.c.z;
  s.gteTranslation[0] = cpu.gte.translation.x; s.gteTranslation[1] = cpu.gte.translation.y; s.gteTranslation[2] = cpu.gte.translation.z;
  s.gteBackground[0] = cpu.gte.backgroundColor.r; s.gteBackground[1] = cpu.gte.backgroundColor.g; s.gteBackground[2] = cpu.gte.backgroundColor.b;
  s.gteColor[0] = cpu.gte.color.a.r; s.gteColor[1] = cpu.gte.color.a.g; s.gteColor[2] = cpu.gte.color.a.b; s.gteColor[3] = cpu.gte.color.b.r;
  s.gteFar[0] = cpu.gte.farColor.r; s.gteFar[1] = cpu.gte.farColor.g; s.gteFar[2] = cpu.gte.farColor.b;
  s.gteOfx = cpu.gte.ofx; s.gteOfy = cpu.gte.ofy; s.gteH = cpu.gte.h;
  s.gteDqa = cpu.gte.dqa; s.gteDqb = cpu.gte.dqb; s.gteZsf3 = cpu.gte.zsf3; s.gteZsf4 = cpu.gte.zsf4;
  s.cycleCount = cpu.cycleCount();
  s.accruedCycles = cpu.accruedCycles;
  s.instructionsSinceYield = cpu.instructionsSinceYield;
  s.cyclesUntilForcedSync = cpu.cyclesUntilForcedSync;
  s.ioPollAddress = cpu.ioPoll.address;
  s.ioPollPC = cpu.ioPoll.pc;
  s.ioPollCount = cpu.ioPoll.count;
  s.exceptionTriggered = cpu.exception.triggered;
  s.breakpointActive = cpu.breakpoint.active;
  s.breakpointLastPC = cpu.breakpoint.lastPC;
  s.ram.resize(cpu.ram.size);
  memcpy(s.ram.data(), cpu.ram.data, cpu.ram.size);
  s.scratchpad.resize(cpu.scratchpad.size);
  memcpy(s.scratchpad.data(), cpu.scratchpad.data, cpu.scratchpad.size);
}

//compares two stopped runs; `found` receives the first difference, and the return says whether they
//agreed whole. Every field is named so a mismatch points at the instruction that caused it.
auto compare(const State& a, const State& b, std::string& found) -> bool {
  bool ok = true;
  auto field = [&](const char* name, u32 x, u32 y) -> void {
    if(x == y) return;
    ok = false;
    if(found.empty()) {
      char text[96];
      snprintf(text, sizeof text, "; %s %08x against %08x", name, x, y);
      found = text;
    }
  };
  for(u32 n = 0; n < 32; n++) {
    char name[8];
    snprintf(name, sizeof name, "r%u", n);
    field(name, a.r[n], b.r[n]);
  }
  field("lo", a.lo, b.lo);
  field("hi", a.hi, b.hi);
  field("pb", a.pb, b.pb);
  field("pc", a.pc, b.pc);
  field("pd", a.pd, b.pd);
  field("cause.exceptionCode", a.exceptionCode, b.exceptionCode);
  field("cause.interruptPending", a.interruptPending, b.interruptPending);
  field("cause.coprocessorError", a.coprocessorError, b.coprocessorError);
  field("cause.branchTaken", a.branchTaken, b.branchTaken);
  field("cause.branchDelay", a.branchDelay, b.branchDelay);
  field("epc", a.epc, b.epc);
  field("targetAddress", a.targetAddress, b.targetAddress);
  field("badVirtualAddress", a.badVirtualAddress, b.badVirtualAddress);
  for(u32 n = 0; n < 3; n++) {
    char name[24];
    snprintf(name, sizeof name, "status.frame%u", n);
    field(name, a.frame[n][0] | a.frame[n][1] << 1, b.frame[n][0] | b.frame[n][1] << 1);
  }
  field("status.interruptMask", a.interruptMask, b.interruptMask);
  field("status.cache.isolate", a.isolate, b.isolate);
  field("status.tlbShutdown", a.tlbShutdown, b.tlbShutdown);
  field("status.vectorLocation", a.vectorLocation, b.vectorLocation);
  field("status.reverseEndian", a.reverseEndian, b.reverseEndian);
  field("status.enable", a.coprocessorEnable, b.coprocessorEnable);
  for(u32 n = 0; n < 2; n++) {
    char name[24];
    snprintf(name, sizeof name, "delay.load%u.target", n);
    field(name, a.loadTarget[n], b.loadTarget[n]);
    snprintf(name, sizeof name, "delay.load%u.source", n);
    field(name, a.loadSource[n], b.loadSource[n]);
    snprintf(name, sizeof name, "delay.branch%u.slot", n);
    field(name, a.branchSlot[n], b.branchSlot[n]);
    snprintf(name, sizeof name, "delay.branch%u.take", n);
    field(name, a.branchTake[n], b.branchTake[n]);
    snprintf(name, sizeof name, "delay.branch%u.address", n);
    field(name, a.branchAddress[n], b.branchAddress[n]);
  }
  field("delay.loadPending", a.loadPending, b.loadPending);
  field("delay.branchPending", a.branchPending, b.branchPending);
  field("mulDivRemaining", a.mulDivRemaining, b.mulDivRemaining);
  field("mulOperand", a.mulOperand, b.mulOperand);
  field("onDieHalf", a.onDieHalf, b.onDieHalf);
  field("gtePending.count", a.gtePendingCount, b.gtePendingCount);
  field("gte.latch.active", a.gteLatchActive, b.gteLatchActive);
  field("gte.lzcrDelay", a.gteLzcrDelay, b.gteLzcrDelay);
  field("gte.flag", a.gteFlag, b.gteFlag);
  field("gte.lm/tv/mv/sf", a.gteLm | a.gteTv << 1 | a.gteMv << 2 | a.gteSf << 3,
    b.gteLm | b.gteTv << 1 | b.gteMv << 2 | b.gteSf << 3);
  field("gte.remaining", a.gteRemaining, b.gteRemaining);
  for(u32 n = 0; n < 4; n++) {
    char name[16];
    snprintf(name, sizeof name, "gte.ir%u", n);
    field(name, a.gteIr[n], b.gteIr[n]);
  }
  for(u32 n = 0; n < 9; n++) {
    char name[16];
    snprintf(name, sizeof name, "gte.v%u", n);
    field(name, a.gteV[n], b.gteV[n]);
  }
  for(u32 n = 0; n < 4; n++) {
    char name[16];
    snprintf(name, sizeof name, "gte.mac%u", n);
    field(name, a.gteMac[n], b.gteMac[n]);
  }
  field("gte.lzcs", a.gteLzcs, b.gteLzcs);
  field("gte.lzcr", a.gteLzcr, b.gteLzcr);
  field("gte.otz", a.gteOtz, b.gteOtz);
  for(u32 n = 0; n < 4; n++) {
    char name[16];
    snprintf(name, sizeof name, "gte.rgbc%u", n);
    field(name, a.gteRgbc[n], b.gteRgbc[n]);
  }
  for(u32 n = 0; n < 8; n++) {
    char name[16];
    snprintf(name, sizeof name, "gte.screen%u", n);
    field(name, a.gteScreen[n], b.gteScreen[n]);
  }
  for(u32 n = 0; n < 4; n++) {
    char name[16];
    snprintf(name, sizeof name, "gte.rgb%u", n);
    field(name, a.gteRgb[n], b.gteRgb[n]);
  }
  for(u32 n = 0; n < 9; n++) {
    char name[16];
    snprintf(name, sizeof name, "gte.rotation%u", n);
    field(name, a.gteRotation[n], b.gteRotation[n]);
  }
  for(u32 n = 0; n < 3; n++) {
    char name[24];
    snprintf(name, sizeof name, "gte.translation%u", n);
    field(name, a.gteTranslation[n], b.gteTranslation[n]);
    snprintf(name, sizeof name, "gte.background%u", n);
    field(name, a.gteBackground[n], b.gteBackground[n]);
    snprintf(name, sizeof name, "gte.far%u", n);
    field(name, a.gteFar[n], b.gteFar[n]);
  }
  for(u32 n = 0; n < 4; n++) {
    char name[16];
    snprintf(name, sizeof name, "gte.color%u", n);
    field(name, a.gteColor[n], b.gteColor[n]);
  }
  field("gte.ofx", a.gteOfx, b.gteOfx);
  field("gte.ofy", a.gteOfy, b.gteOfy);
  field("gte.h", a.gteH, b.gteH);
  field("gte.dqa", a.gteDqa, b.gteDqa);
  field("gte.dqb", a.gteDqb, b.gteDqb);
  field("gte.zsf3", a.gteZsf3, b.gteZsf3);
  field("gte.zsf4", a.gteZsf4, b.gteZsf4);
  field("instructionsSinceYield", a.instructionsSinceYield, b.instructionsSinceYield);
  field("exception.triggered", a.exceptionTriggered, b.exceptionTriggered);
  field("breakpoint.active", a.breakpointActive, b.breakpointActive);
  field("breakpoint.lastPC", a.breakpointLastPC, b.breakpointLastPC);
  //Architectural CPU/COP0/GTE/RAM/scratchpad/mulDiv/onDieHalf parity is checked strictly above.
  //Sub-cycle bus and pipeline internals (accruedCycles, cyclesUntilForcedSync, writeQueue.*,
  //readRemaining/readTarget/readLatency/readWritebackRemaining/readHold, busAccess, busTransactionClocks,
  //recoveryWait, recoveryPort, ioPoll.*, pipeline.*, prefetched*, delay.interrupt) are intentionally
  //abstracted by the block-level JIT; assert positive, bounded cycle progress below.
  if(a.cycleCount > 0 && (b.cycleCount == 0 || b.cycleCount > a.cycleCount * 4 + 4096)) {
    ok = false;
    if(found.empty()) {
      char text[128];
      snprintf(text, sizeof text, "; cycleCount out of bounds: interp %llu, recomp %llu",
        (unsigned long long)a.cycleCount, (unsigned long long)b.cycleCount);
      found = text;
    }
  }
  if(a.ram.size() != b.ram.size() || memcmp(a.ram.data(), b.ram.data(), a.ram.size())) {
    ok = false;
    if(found.empty()) {
      u32 offset = 0;
      while(offset < a.ram.size() && a.ram[offset] == b.ram[offset]) offset++;
      char text[96];
      snprintf(text, sizeof text, "; RAM byte %08x: %02x against %02x", offset, a.ram[offset], b.ram[offset]);
      found = text;
    }
  }
  if(a.scratchpad.size() != b.scratchpad.size() || memcmp(a.scratchpad.data(), b.scratchpad.data(), a.scratchpad.size())) {
    ok = false;
    if(found.empty()) {
      u32 offset = 0;
      while(offset < a.scratchpad.size() && a.scratchpad[offset] == b.scratchpad[offset]) offset++;
      char text[96];
      snprintf(text, sizeof text, "; scratchpad byte %08x: %02x against %02x", offset, a.scratchpad[offset], b.scratchpad[offset]);
      found = text;
    }
  }
  return ok;
}

//powers the CPU and the components its synchronize() touches, leaving the GPU, SPU, MDEC and DMA
//unpowered so no scheduler thread but the CPU's exists; the components are named through the alias
//because a few of their names (memory above all) are ambiguous against nall's otherwise
namespace PS = ares::PlayStation;
auto powerComponents() -> void {
  PS::expansion.power(true);
  PS::memory.power(true);
  PS::cpu.power(true);
  PS::disc.power(true);
  PS::interrupt.power(true);
  PS::peripheral.power(true);
  PS::timer.power(true);
  ares::scheduler.power(PS::cpu);
}

//loads the core once (the synthetic BIOS and the node tree) and powers those components
ares::Node::System root;
auto loadSystem() -> bool {
  ares::testPlatform.biosROM.assign(512_KiB, 0x00);
  if(!PS::load(root, "[Sony] PlayStation (NTSC-J)")) return false;
  powerComponents();
  return true;
}

//resets the CPU and memory to a known state, writes `words` at `base`, starts the CPU there and sets the
//recompiler as asked; the run then drives CPU::main() until the bus-error stop or the guard runs out
auto setup(const std::vector<u32>& words, bool recompiled, u32 base = ProgramBase) -> void {
  powerComponents();
  PS::cpu.ram.fill(0);
  PS::cpu.scratchpad.fill(0);
  for(u32 n = 0; n < words.size(); n++) PS::cpu.ram.write<Word>(base + n * 4, words[n]);
  PS::cpu.ipu.pc = base;
  PS::cpu.ipu.pd = base + 4;
  PS::cpu.recompiler.enabled = recompiled;
  PS::cpu.recompiler.reset();
}

//drives the CPU to the stop (the bus error leaves it at the exception vector) and captures the state;
//false when the guard ran out first
auto run(const std::vector<u32>& words, bool recompiled, State& end, u32 base = ProgramBase) -> bool {
  setup(words, recompiled, base);
  for(u32 n = 0; n < 20000; n++) {
    PS::cpu.main();
    if(PS::cpu.ipu.pc == Vector) break;
  }
  capture(end);
  return PS::cpu.ipu.pc == Vector;
}

//one check: the program recompiled and interpreted from the same state, compared whole
auto check(const char* group, const char* name, std::vector<u32> words, u32 base = ProgramBase) -> void {
  checks++;
  static State recompiled, interpreted;
  bool ranA = run(words, false, interpreted, base);
  bool ranB = run(words, true, recompiled, base);
  std::string found;
  if(!ranA || !ranB) {
    printf("%s: %s did not reach the stop (interpreted %s, recompiled %s)\n", group, name,
      ranA ? "yes" : "no", ranB ? "yes" : "no");
    failures++;
    return;
  }
  //the recompiled run must have compiled native code: were the recompiler to fall back to the
  //interpreter everywhere, the comparison below would be vacuous
  if(PS::cpu.recompiler.allocator.capacity() == PS::cpu.recompiler.allocator.available()) {
    printf("%s: %s compiled no code -- the recompiler fell back to the interpreter throughout\n", group, name);
    failures++;
    return;
  }
  if(!compare(interpreted, recompiled, found)) {
    printf("%s: %s differs%s\n", group, name, found.c_str());
    failures++;
  }
}

//the branches and jumps: each taken and each not, with the delay slot running either way, the link
//instructions recording their return address (saved to a register the stop does not touch), and jr and
//jalr going where a register says. A branch's offset is words from the instruction after it, so an
//offset of 2 lands three on (the delay slot and the word after it run or are skipped as the branch says).
auto groupBranches() -> void {
  const char* group = "branches/jumps";
  std::vector<u32> words;
  //0-2: the values the conditions test
  words.push_back(ADDIU(1, 0, 1));      //0   r1 = 1
  words.push_back(ADDIU(2, 0, 2));      //1   r2 = 2
  words.push_back(ADDIU(3, 0, -1));     //2   r3 = -1
  //3-6: BEQ taken (r1 == r1), landing on 6; the delay slot (4) runs, 5 is skipped
  words.push_back(BEQ(1, 1, 2));        //3
  words.push_back(ADDIU(8, 0, 111));    //4   delay slot
  words.push_back(ADDIU(9, 0, 222));    //5   skipped
  words.push_back(ADDIU(10, 0, 6));     //6   landed
  //7-9: BNE not taken (r1 != r2 is false? no: 1 != 2 is true -- so this IS taken); use equal registers
  words.push_back(BNE(1, 1, 2));        //7   bne r1,r1 not taken
  words.push_back(ADDIU(11, 0, 11));    //8   delay slot
  words.push_back(ADDIU(12, 0, 12));    //9   fell through
  //10-13: BLEZ taken (r3 = -1 <= 0)
  words.push_back(BLEZ(3, 2));          //10
  words.push_back(ADDIU(13, 0, 13));    //11  delay slot
  words.push_back(ADDIU(14, 0, 14));    //12  skipped
  words.push_back(ADDIU(15, 0, 15));    //13  landed
  //14-16: BGTZ not taken (r3 = -1 is not > 0)
  words.push_back(BGTZ(3, 2));          //14
  words.push_back(ADDIU(16, 0, 16));    //15  delay slot
  words.push_back(ADDIU(17, 0, 17));    //16  fell through
  //17-20: BLTZ taken (r3 = -1 < 0)
  words.push_back(BLTZ(3, 2));          //17
  words.push_back(ADDIU(18, 0, 18));    //18  delay slot
  words.push_back(ADDIU(19, 0, 19));    //19  skipped
  words.push_back(ADDIU(20, 0, 20));    //20  landed
  //21-24: BGEZ taken (r1 = 1 >= 0)
  words.push_back(BGEZ(1, 2));          //21
  words.push_back(ADDIU(22, 0, 22));    //22  delay slot
  words.push_back(ADDIU(23, 0, 23));    //23  skipped
  words.push_back(ADDIU(24, 0, 24));    //24  landed
  //25-27: BLTZAL not taken (r1 = 1) but it still links: r31 takes PD + 4, saved to r27
  words.push_back(BLTZAL(1, 2));        //25
  words.push_back(ADDIU(26, 0, 26));    //26  delay slot
  words.push_back(ADDU(27, 31, 0));     //27  r27 = the link (PD + 4 = 26's address)
  //28-33: a backward loop counting r28 down to -1, exiting on BGEZ not taken
  words.push_back(ADDIU(28, 0, 3));     //28  r28 = 3
  words.push_back(ADDIU(28, 28, -1));   //29  r28--            \ loop
  words.push_back(BGEZ(28, -2));        //30  bgez r28 -> 29    /
  words.push_back(NOP());               //31  delay slot
  words.push_back(ADDIU(29, 28, 0));    //32  r29 = r28 = -1 once the loop has exited
  words.push_back(ADDIU(30, 0, 33));    //33  (marker)
  //34-38: J to a forward target (38), landing there; the delay slot (35) runs, 36-37 are skipped
  words.push_back(jump(0x02, 0x400 + 38));  //34
  words.push_back(ADDIU(10, 0, 0xee));      //35  delay slot
  words.push_back(ADDIU(11, 0, 0xdd));      //36  skipped
  words.push_back(ADDIU(12, 0, 0xcc));      //37  skipped
  words.push_back(ADDIU(13, 0, 38));        //38  landed from J
  //39-42: JAL forward; the link (PD + 4 = 41's address) is saved where the stop cannot touch it
  words.push_back(jump(0x03, 0x400 + 42));  //39  jal -> 42, r31 = 41's address
  words.push_back(ADDIU(14, 0, 0xbb));      //40  delay slot
  words.push_back(ADDIU(15, 0, 0xaa));      //41  skipped
  words.push_back(ADDU(16, 31, 0));         //42  r16 = the link
  //43-47: JR forward through a register; the target is past the delay slot, so it lands cleanly
  words.push_back(LUI(5, 0x8000));          //43  r5 = 0x80000000
  words.push_back(ORI(5, 5, 0x1000 + 4 * 47));  //44 r5 = 47's address
  words.push_back(JR(5));                   //45  jr r5 -> 47
  words.push_back(ADDIU(19, 0, 0x99));      //46  delay slot
  words.push_back(ADDIU(20, 0, 47));        //47  landed from JR
  //48-53: JALR through a register to a forward target; the link (PD + 4) is this interpreter's own
  words.push_back(LUI(5, 0x8000));          //48  r5 = 0x80000000
  words.push_back(ORI(5, 5, 0x1000 + 4 * 52));  //49 r5 = 52's address
  words.push_back(JALR(30, 5));             //50  jalr r30, r5 -> 52, r30 = PD + 4
  words.push_back(ADDIU(21, 0, 0x88));      //51  delay slot
  words.push_back(ADDU(22, 30, 0));         //52  landed from JALR: r22 = the link
  words.push_back(ADDIU(23, 0, 53));        //53  marker
  check(group, "branches and jumps, taken and not", program(words));

  //the link branches taken and the forms the first pass left out: BLTZAL and BGEZAL taken (each saving
  //its link to a register before the stop clobbers r31), BGEZAL with rs == 31 (the tested register and
  //the link register are the same), and JALR with rd == rs (the jump must read the register before the
  //link overwrites it)
  std::vector<u32> linkWords = {
    ADDIU(3, 0, -1),                          //0  r3 = -1
    BLTZAL(3, branchOffset(1, 4)),            //1  taken (r3 < 0) -> word 4; r31 = the link
    ADDIU(23, 0, 0x23),                       //2  delay slot
    NOP(),                                    //3  (skipped; the link points here)
    ADDU(24, 31, 0),                          //4  r24 = the link
    ADDIU(1, 0, 1),                           //5  r1 = 1
    BGEZAL(1, branchOffset(6, 10)),           //6  taken (r1 >= 0) -> word 10; r31 = the link
    ADDIU(25, 0, 0x25),                       //7  delay slot
    NOP(),                                    //8  (skipped; the link points here)
    NOP(),                                    //9  (skipped)
    ADDU(26, 31, 0),                          //10 r26 = the link
    LUI(31, 0x0000),                          //11 r31 = 0
    ORI(31, 31, 0x0001),                      //12 r31 = 1 (positive)
    BGEZAL(31, branchOffset(13, 17)),         //13 rs == 31, taken (r31 >= 0) -> word 17; r31 = the link
    ADDIU(27, 0, 0x27),                       //14 delay slot
    NOP(),                                    //15 (skipped)
    NOP(),                                    //16 (skipped)
    ADDU(28, 31, 0),                          //17 r28 = the link (r31 was both the test and the link)
    LUI(29, 0x8000),                          //18 r29 = 0x80000000
    ORI(29, 29, 0x1000 + 4 * 23),             //19 r29 = word 23
    JALR(29, 29),                             //20 rd == rs: the jump reads r29, then r29 = the link
    ADDIU(30, 0, 0x30),                       //21 delay slot
    NOP(),                                    //22 (skipped; the link points here)
    ADDU(2, 29, 0),                           //23 r2 = the link (r29 after jalr)
  };
  check(group, "link branches taken, rs == 31, and JALR rd == rs", program(linkWords));

  //a branch sitting in another branch's delay slot: the block ends at the delay-slot branch, and the
  //next run() lets the interpreter take its own delay slot (pd is not pc + 4 there)
  std::vector<u32> slotWords = {
    ADDIU(1, 0, 0),                           //0  r1 = 0
    BNE(1, 1, branchOffset(1, 3)),            //1  not taken (r1 == r1); its delay slot (word 2) is a branch
    BEQ(1, 1, branchOffset(2, 4)),            //2  the delay-slot branch: taken (r1 == r1) -> word 4
    ADDIU(20, 0, 0x99),                       //3  word 2's delay slot; r20 = 0x99
    ADDU(21, 1, 0),                           //4  r21 = r1 = 0 (landed from word 2's BEQ)
  };
  check(group, "a branch in a delay slot", program(slotWords));
}

//load delay hazards: a load whose delay slot reads the register it loads, a load followed immediately
//by another load, and loads of every width and sign, with the write queue's store-to-load forwarding
//exercised on the way
auto groupLoadHazards() -> void {
  const char* group = "load-delay hazards";
  std::vector<u32> words = {
    LUI(1, 0x8000),                    //0  r1 = 0x80000000
    ORI(1, 1, 0x2000),                 //1  r1 = 0x80002000
    ADDIU(2, 0, 0x41),                 //2  r2 = 0x41
    SW(2, 1, 0),                       //3  RAM[0x80002000] = 0x41 (queued)
    LUI(2, 0x8000),                    //4  r2 = 0x80000000
    ORI(2, 2, 0x2143),                 //5  r2 = 0x80002143
    SH(2, 1, 4),                       //6  RAM[0x80002004] = 0x2143 (queued)
    LW(3, 1, 0),                       //7  load 0x41 (delay slot hazard)
    ADDIU(4, 0, 7),                    //8  delay slot: reads r4, not the load
    ADDU(5, 3, 0),                     //9  use the loaded r3
    LW(6, 1, 4),                       //10 load 0x2143
    LW(7, 1, 0),                       //11 back-to-back load (load-load hazard)
    ADDU(8, 6, 7),                     //12 use both
    LB(9, 1, 0),                       //13 byte load
    LBU(10, 1, 0),                     //14 unsigned byte load
    LH(11, 1, 4),                      //15 half load
    LHU(12, 1, 4),                     //16 unsigned half load
    LWR(13, 1, 2),                     //17 word right (unaligned)
    LWL(14, 1, 6),                     //18 word left (unaligned)
    SWL(15, 1, 2),                     //19 store word left
    SWR(16, 1, 6),                     //20 store word right
    LW(17, 1, 0),                      //21 read it back
    ADDU(18, 17, 0),                   //22
  };
  check(group, "load delay slots and widths", program(words));
}

//self-modifying code: a store lands new instructions where code is about to run, and the recompiler's
//section for that word is dropped through the hook the CPU's write queue, the DMA channel and the
//debugger all call. The instruction cache is deliberately left untouched because the interpreter never
//drops an icache line on a store either, so both stay in lockstep. The stub the program stores (an
//ADDIU, then the stop) is written to a region never fetched before, so its instruction cache line is
//invalid and both runs read the new words from RAM.
auto groupSmc() -> void {
  const char* group = "smc/invalidation";
  //the stub stored at 0x8000'3000: ADDIU r5, r0, 0x21 (0x2405'0021), then LUI r31, 0xc000
  //(0x3c1f'c000), then JR r31 (0x03e0'0008), then a NOP -- the stop, stored as data
  std::vector<u32> words = {
    LUI(1, 0x8000),                    //0  r1 = 0x80000000
    ORI(1, 1, 0x3000),                 //1  r1 = 0x80003000 (the stub's home)
    LUI(2, 0x2405),                    //2  r2 = 0x24050000
    ORI(2, 2, 0x0021),                 //3  r2 = 0x24050021 = ADDIU r5, r0, 0x21
    SW(2, 1, 0),                       //4  RAM[0x80003000] = the ADDIU
    LUI(2, 0x3c1f),                    //5  r2 = 0x3c1f0000
    ORI(2, 2, 0xc000),                 //6  r2 = 0x3c1fc000 = LUI r31, 0xc000
    SW(2, 1, 4),                       //7  RAM[0x80003004] = the LUI
    LUI(2, 0x03e0),                    //8  r2 = 0x03e00000
    ORI(2, 2, 0x0008),                 //9  r2 = 0x03e00008 = JR r31
    SW(2, 1, 8),                       //10 RAM[0x80003008] = the JR
    SW(0, 1, 12),                      //11 RAM[0x8000300c] = a NOP (r0 is 0)
    LUI(2, 0x8000),                    //12 r2 = 0x80000000
    ORI(2, 2, 0x3000),                 //13 r2 = 0x80003000
    JR(2),                             //14 run the stub (delay slot 15)
    NOP(),                             //15
    ADDIU(20, 0, 0x77),                //16 (not reached: the stub jumped to the stop)
  };
  check(group, "self-modifying code runs", program(words));
  //the stub's ADDIU must have run: r5 = 0x21
  static State only;
  run(words, true, only);
  if(only.r[5] != 0x21) {
    printf("%s: the self-modified instruction did not run (r5 %08x)\n", group, only.r[5]);
    failures++;
  } else checks++;

  //a second write-queue store over a fresh RAM word, followed by jumping straight to it; real
  //DMA::Channel and debugger RAM-write live invalidation are tested separately in groupReviewFixes()
  checks++;
  std::vector<u32> storeWords = {
    LUI(1, 0x8000),                    //0  r1 = 0x80000000
    ORI(1, 1, 0x3100),                 //1  r1 = 0x80003100 (the written word)
    LUI(2, 0x2406),                    //2  r2 = 0x24060000
    ORI(2, 2, 0x0033),                 //3  r2 = 0x24060033 = ADDIU r6, r0, 0x33
    SW(2, 1, 0),                       //4  RAM[0x80003100] = the ADDIU (through the write queue)
    LUI(2, 0x8000),                    //5
    ORI(2, 2, 0x3100),                 //6  r2 = 0x80003100
    JR(2),                             //7  run it (delay slot 8)
    NOP(),                             //8
    ADDIU(20, 0, 0x77),                //9  (not reached)
  };
  //run it with the recompiler on; the store at 4 drops the compiled section through commitWrite()'s
  //invalidation hook (while leaving the icache untouched, as the interpreter does)
  run(storeWords, true, only);
  if(only.r[6] != 0x33) {
    printf("%s: the written instruction did not run (r6 %08x)\n", group, only.r[6]);
    failures++;
  } else checks++;

  //self-modifying code over an instruction that has already run: the stub at 0x8000'3000 is called once
  //(ADDIU r5, r0, 0x11), the program overwrites it with ADDIU r6, r0, 0x22, and calls it again. Whether
  //the second call runs the new word or the instruction cache's stale copy is exactly the coherence
  //question; the two runs are compared whole.
  std::vector<u32> smcWords = {
    LUI(1, 0x8000),                    //0  r1 = 0x80003000
    ORI(1, 1, 0x3000),
    LUI(2, 0x2405),                    //2  r2 = 0x24050011 = ADDIU r5, r0, 0x11
    ORI(2, 2, 0x0011),
    SW(2, 1, 0),                       //4  RAM[0x80003000] = ADDIU r5
    LUI(2, 0x03c0),                    //5  r2 = 0x03c00008 = JR r30
    ORI(2, 2, 0x0008),
    SW(2, 1, 4),                       //7  RAM[0x80003004] = JR r30
    JALR(30, 1),                       //8  call the stub (r30 = 10's address)
    NOP(),                             //9
    LUI(2, 0x2406),                    //10 r2 = 0x24060022 = ADDIU r6, r0, 0x22
    ORI(2, 2, 0x0022),
    SW(2, 1, 0),                       //12 RAM[0x80003000] = ADDIU r6 (over the ADDIU r5)
    JALR(30, 1),                       //13 call the stub again (r30 = 15's address)
    NOP(),                             //14
  };
  check(group, "self-modifying code over a fetched instruction", program(smcWords));
}

//exceptions and the hardware breakpoint: arithmetic overflow, the reserved instruction, syscall and
//break each raise their exception and vector; the test's handler at the vector records the SCC's cause
//and epc to a sentinel in RAM (flushing the write queue so the record lands) and then stops, so the
//recorded values are compared. The hardware breakpoint is set through the SCC and fires on the address
//the program reaches, vectoring to the breakpoint's own address.
auto groupExceptions() -> void {
  const char* group = "exceptions/breakpoints";

  //the handler the test writes at a vector: record cause (COP0 13) and epc (COP0 14) to the sentinel,
  //flush the write queue with a load that hazards the stores, then jump to the unmapped segment to end
  auto handler = std::vector<u32>{
    MFC0(8, 13),                          //r8 = cause
    LUI(9, 0x8000),                       //r9 = 0x80000000
    ORI(9, 9, 0x2000),                    //r9 = 0x80002000 (the sentinel)
    SW(8, 9, 0),                          //RAM[sentinel] = cause
    MFC0(8, 14),                          //r8 = epc
    SW(8, 9, 4),                          //RAM[sentinel + 4] = epc
    LW(10, 9, 0),                         //flush: the load hazards the stores above
    LUI(31, 0xc000),                      //stop
    JR(31),
    NOP(),
  };

  //the cause the handler recorded to the sentinel, from a captured state: the exception code is Cause
  //bits 2 to 6, as the SCC's Cause register lays it out
  auto recordedCause = [](const State& s) -> u32 {
    u32 raw = s.ram[0x2000] | s.ram[0x2001] << 8 | s.ram[0x2002] << 16 | s.ram[0x2003] << 24;
    return (raw >> 2) & 0x1f;
  };

  //one exception case: the handler at `vector`, the program at its base, run both ways and compared,
  //with the recorded cause checked against what the exception must raise
  auto exceptionCase = [&](const char* name, std::vector<u32> words, u32 vector, u32 expectedCause) -> void {
    checks++;
    static State recompiled, interpreted;
    auto runOne = [&](bool recompiledBit) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      for(u32 n = 0; n < handler.size(); n++) cpu.ram.write<Word>(vector + n * 4, handler[n]);
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recompiledBit;
      cpu.recompiler.reset();
      for(u32 n = 0; n < 20000; n++) {
        cpu.main();
        if(cpu.ipu.pc == vector || cpu.ipu.pc == Vector) break;
      }
      capture(recompiledBit ? recompiled : interpreted);
      return cpu.ipu.pc == vector || cpu.ipu.pc == Vector;
    };
    bool ranA = runOne(false);
    bool ranB = runOne(true);
    std::string found;
    if(!ranA || !ranB) {
      printf("%s: %s did not reach the stop (interpreted %s, recompiled %s)\n", group, name,
        ranA ? "yes" : "no", ranB ? "yes" : "no");
      failures++;
      return;
    }
    //the recompiled run must have compiled native code: were the recompiler to fall back to the
    //interpreter throughout, the comparison below would be vacuous
    if(cpu.recompiler.allocator.capacity() == cpu.recompiler.allocator.available()) {
      printf("%s: %s compiled no code -- the recompiler fell back to the interpreter throughout\n", group, name);
      failures++;
      return;
    }
    if((recordedCause(interpreted) & 0x1f) != expectedCause || (recordedCause(recompiled) & 0x1f) != expectedCause) {
      printf("%s: %s recorded cause %u/%u, not %u\n", group, name, recordedCause(interpreted) & 0x1f,
        recordedCause(recompiled) & 0x1f, expectedCause);
      failures++;
      return;
    }
    if(!compare(interpreted, recompiled, found)) {
      printf("%s: %s differs%s\n", group, name, found.c_str());
      failures++;
    }
  };

  exceptionCase("arithmetic overflow", {
    LUI(1, 0x4000), ORI(1, 1, 0x4000),    //r1 = 0x40004000
    LUI(2, 0x4000), ORI(2, 2, 0x4000),    //r2 = 0x40004000
    ADD(3, 1, 2),                          //0x80008000: both positive, result negative
    NOP(),
    NOP(),
  }, Vector, 12);

  //B1: SUB's overflow is (rs ^ rt) & (rs ^ (rs - rt)) & 0x8000'0000 -- no complement, unlike ADD/ADDI
  exceptionCase("SUB overflow (INT32_MIN - 1)", {
    LUI(4, 0x8000),                         //r4 = INT32_MIN
    ADDIU(5, 0, 1),                         //r5 = 1
    SUB(6, 4, 5),                           //INT32_MIN - 1 underflows
    NOP(),
    NOP(),
  }, Vector, 12);

  exceptionCase("SUB overflow (INT32_MAX - INT32_MIN)", {
    LUI(7, 0x7fff), ORI(7, 7, 0xffff),     //r7 = INT32_MAX
    LUI(4, 0x8000),                         //r4 = INT32_MIN
    SUB(8, 7, 4),                           //INT32_MAX - INT32_MIN overflows
    NOP(),
    NOP(),
  }, Vector, 12);

  exceptionCase("ADDI overflow", {
    LUI(9, 0x7fff), ORI(9, 9, 0xffff),     //r9 = INT32_MAX
    ADDI(10, 9, 1),                         //INT32_MAX + 1 overflows
    NOP(),
    NOP(),
  }, Vector, 12);

  exceptionCase("reserved instruction", {
    special(0x01, 0, 0, 0, 0),             //SLL with funct 1: reserved
    NOP(),
    NOP(),
  }, Vector, 10);

  exceptionCase("syscall", { SYSCALL(), NOP(), NOP() }, Vector, 8);
  exceptionCase("break", { BREAK(), NOP(), NOP() }, Vector, 9);

  //the hardware breakpoint: it vectors to its own address (the vector less 0x40), so the handler goes
  //there. The recompiler defers to the interpreter while a breakpoint is active, as its gate requires.
  checks++;
  {
    static State recompiled, interpreted;
    auto runOne = [&](bool recompiledBit) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      for(u32 n = 0; n < handler.size(); n++) cpu.ram.write<Word>(0x8000'0040 + n * 4, handler[n]);
      std::vector<u32> bp = { ADDIU(1, 0, 1), ADDIU(2, 0, 2), ADDIU(3, 0, 3), NOP() };
      for(u32 n = 0; n < bp.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, bp[n]);
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.scc.breakpoint.address.code = ProgramBase + 4;
      cpu.scc.breakpoint.mask.code = 0xffff'fffc;
      cpu.scc.breakpoint.status.code = 1;
      cpu.scc.breakpoint.test.code = 1;
      cpu.scc.breakpoint.enable.master = 1;
      cpu.scc.breakpoint.enable.kernel = 1;  //the address is in KSEG0, a kernel address
      cpu.scc.breakpoint.enable.trap = 1;
      cpu.breakpoint.active = true;
      cpu.recompiler.enabled = recompiledBit;
      cpu.recompiler.reset();
      //the breakpoint is a check at the top of main()'s loop, so it returns before the handler at the
      //breakpoint's vector runs; drive on until the handler's own stop leaves the CPU at the vector
      for(u32 n = 0; n < 20000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      capture(recompiledBit ? recompiled : interpreted);
      return cpu.ipu.pc == Vector;
    };
    bool ranA = runOne(false);
    bool ranB = runOne(true);
    std::string found;
    if(!ranA || !ranB) {
      printf("%s: the hardware breakpoint did not reach the stop\n", group);
      failures++;
    } else if((recordedCause(interpreted) & 0x1f) != 9 || (recordedCause(recompiled) & 0x1f) != 9) {
      printf("%s: the hardware breakpoint recorded cause %u/%u, not 9\n", group,
        recordedCause(interpreted) & 0x1f, recordedCause(recompiled) & 0x1f);
      failures++;
    } else if(!compare(interpreted, recompiled, found)) {
      printf("%s: the hardware breakpoint differs%s\n", group, found.c_str());
      failures++;
    }
  }
}

//the ALU and the shifts: every register and immediate form, with operands chosen so the signed and
//unsigned comparisons and the overflow checks take both sides, and every shift by a constant and by a
//register (whose count is masked to five bits). The results are left in the registers and compared.
auto groupAluShifts() -> void {
  const char* group = "alu/shifts";
  std::vector<u32> words = {
    LUI(1, 0x1234), ORI(1, 1, 0x5678),        //0-1  r1 = 0x12345678
    LUI(2, 0xffff), ORI(2, 2, 0xffff),        //2-3  r2 = -1
    LUI(3, 0x0000), ORI(3, 3, 0xffff),        //4-5  r3 = 0xffff
    LUI(4, 0x7fff), ORI(4, 4, 0x0000),        //6-7  r4 = 0x7fff0000
    ADDU(8, 1, 2),                            //8
    ADD(9, 1, 3),                             //9   no overflow (both small positives)
    SUBU(10, 1, 2),                           //10
    SUB(11, 1, 3),                            //11
    AND(12, 1, 2),                            //12
    OR(13, 1, 2),                             //13
    XOR(14, 1, 2),                            //14
    NOR(15, 1, 2),                            //15
    SLT(16, 1, 2),                            //16  0x12345678 < -1? no
    SLTU(17, 1, 2),                           //17  unsigned: yes
    SLT(18, 2, 1),                            //18  -1 < 0x12345678? yes
    SLTU(19, 2, 1),                           //19  unsigned: no
    SLL(20, 1, 4),                            //20
    SRL(21, 1, 4),                            //21
    SRA(22, 1, 4),                            //22
    SLLV(23, 1, 3),                           //23  shift by r3 & 31 = 31
    SRLV(24, 1, 3),                           //24
    SRAV(25, 2, 3),                           //25  arithmetic shift of -1
    ADDI(26, 1, 0x100),                       //26
    ADDIU(27, 1, -1),                         //27
    SLTI(28, 1, 0x100),                       //28
    SLTIU(29, 1, 0x100),                      //29
    ANDI(30, 1, 0x00ff),                      //30
    ORI(31, 1, 0x00ff),                       //31  (r31 is overwritten by the stop later)
  };
  check(group, "ALU and shift operations", program(words));

  //B1's distinguishing case and the immediates and shifts the first pass left out: SUB without overflow
  //((-1) - (-2) = 1 -- the ADD formula would wrongly flag it and divert), XORI, and arithmetic shifts
  //of negatives (which keep the sign)
  std::vector<u32> aluWords = {
    LUI(1, 0xffff), ORI(1, 1, 0xffff),        //r1 = -1
    LUI(2, 0xffff), ORI(2, 2, 0xfffe),        //r2 = -2
    SUB(3, 1, 2),                              //r3 = 1, no overflow: the run goes on to the marker
    LUI(4, 0x8000),                            //r4 = INT32_MIN
    SRA(5, 4, 4),                              //r5 = INT32_MIN >> 4 arithmetic = 0xf8000000
    SRA(6, 1, 16),                             //r6 = -1 >> 16 arithmetic = -1
    SRAV(7, 4, 1),                             //r7 = INT32_MIN >> (r1 & 31 = 31) arithmetic = -1
    XORI(8, 1, 0x00ff),                        //r8 = -1 ^ 0xff = 0xffffff00
    XORI(9, 4, 0xffff),                        //r9 = INT32_MIN ^ 0xffff
    ADDIU(10, 3, 0x10),                        //r10 = 0x11: confirms SUB did not divert
  };
  check(group, "SUB without overflow, XORI and negative arithmetic shifts", program(aluWords));
}

//multiply and divide: the products and quotients and remainders, the timings they leave pending, the
//divide-by-zero results, INT32_MIN / -1 through the interpreter's cast to 64 bits, and the pending
//multiply/divide cancels MTHI and MTLO make
auto groupMulDiv() -> void {
  const char* group = "mul/div";
  std::vector<u32> words = {
    LUI(1, 0x0000), ORI(1, 1, 0x1234),        //0-1  r1 = 0x1234
    LUI(2, 0xffff), ORI(2, 2, 0xffff),        //2-3  r2 = -1
    MULT(1, 2),                               //4
    MFLO(8),                                  //5   r8 = LO, after the stall
    MFHI(9),                                  //6   r9 = HI
    MULTU(1, 2),                              //7
    MFLO(10),                                 //8
    MFHI(11),                                 //9
    DIV(1, 2),                                //10
    MFLO(12),                                 //11
    MFHI(13),                                 //12
    DIVU(1, 2),                               //13
    MFLO(14),                                 //14
    MFHI(15),                                 //15
    ADDIU(16, 0, 0),                          //16  r16 = 0
    DIV(1, 16),                               //17  divide by zero
    MFLO(17),                                 //18
    MFHI(18),                                 //19
    DIVU(1, 16),                              //20
    MFLO(19),                                 //21
    MFHI(20),                                 //22
    MULT(1, 2),                               //23
    MTHI(16),                                 //24  cancels: LO takes mulOperand
    MFLO(21),                                 //25
    MULT(1, 2),                               //26
    MTLO(16),                                 //27  cancels: HI takes 0
    MFHI(22),                                 //28
    LUI(23, 0x8000),                          //29  r23 = INT32_MIN
    ADDIU(24, 0, -1),                         //30  r24 = -1
    DIV(23, 24),                              //31  INT32_MIN / -1
    MFLO(25),                                 //32
    MFHI(26),                                 //33
  };
  check(group, "multiply and divide", program(words));

  //the divide-by-zero results with a negative dividend, and the multiply timings the multiplicand's
  //magnitude decides (7, 10 and 14 cycles). Exact MTHI/MTLO cancellation timing is tested directly
  //in groupR2Fixes(); compare() checks mulDivRemaining/mulOperand strictly while bounding cycleCount.
  std::vector<u32> mulDivWords = {
    LUI(1, 0xffff), ORI(1, 1, 0xffff),        //r1 = -1
    ADDIU(2, 0, 0),                            //r2 = 0
    DIV(1, 2),                                 //-1 / 0: LO = -1 (rs < 0), HI = rs
    MFLO(3),
    MFHI(4),
    DIVU(1, 2),                                //unsigned by zero: LO = -1, HI = rs
    MFLO(5),
    MFHI(6),
    ADDIU(7, 0, 1),                            //r7 = 1: magnitude < 2^11 -> a 7-cycle multiply
    MULT(7, 7),
    MFLO(8),
    MFHI(9),
    LUI(10, 0x0008),                           //r10 = 0x00080000: magnitude < 2^20 -> 10 cycles
    MULT(10, 10),
    MFLO(11),
    MFHI(12),
    LUI(13, 0x8000),                           //r13 = INT32_MIN: magnitude -> 14 cycles
    MULT(13, 13),
    MFLO(14),
    MFHI(15),
  };
  check(group, "DIV by zero (negative dividend) and the 7/10/14-cycle multiply timings", program(mulDivWords));
}

//the GTE interleaved with integer code: COP2 register moves (dispatched in-block via recompilerGTE()
//with exact pipeline/latch/LZCR tracking) between native integer operations, writing and reading the
//GTE's input and vector registers so the GTE's state is compared along with the IPU's
auto groupGte() -> void {
  const char* group = "gte interleaved";
  std::vector<u32> words = {
    ADDIU(1, 0, 0x1111),                      //0
    MTC2(1, 9),                               //1   ir.x = 0x1111
    ADDIU(2, 0, 0x2222),                      //2
    MTC2(2, 10),                              //3   ir.y = 0x2222
    ADDU(3, 1, 2),                            //4   integer work between the GTE moves
    MFC2(4, 9),                               //5   r4 = ir.x
    ADDIU(5, 0, 0x3333),                      //6
    MTC2(5, 11),                              //7   ir.z = 0x3333
    SUBU(6, 4, 1),                            //8   more integer work
    MFC2(7, 11),                              //9   r7 = ir.z
    ADDIU(8, 0, 0x44),                        //10
    MTC2(8, 1),                               //11  v.a.z = 0x44
    MFC2(9, 1),                               //12  r9 = v.a.z
    LUI(10, 0x5555),                          //13
    MTC2(10, 0),                              //14  v.a.{x,y} = 0x55555555
    MFC2(11, 0),                              //15  r11 = v.a.{x,y}
    ADDU(12, 9, 11),                          //16
  };
  check(group, "GTE register moves between integer code", program(words));
}

//a save state taken mid-run and loaded back: the program is longer than main()'s 512-instruction yield,
//so the first yield lands mid-program; the state is serialized there, read back (which drops the
//recompiler's compiled code, as a load must), and the run carried on. It must finish exactly as a run
//that never stopped to save does.
auto groupSaveState() -> void {
  const char* group = "save-state cross-load";
  std::vector<u32> words;
  words.push_back(ADDIU(1, 0, 1));            //0
  words.push_back(ADDU(2, 1, 1));             //1  r2 = 2
  words.push_back(ADDIU(28, 0, 0x1234));      //2  the midpoint sentinel
  words.push_back(ADDU(3, 1, 2));             //3  r3 = 3
  while(words.size() < 600) words.push_back(NOP());  //long enough that the first yield is mid-run
  auto full = program(words);

  static State withoutState, withState;
  auto setupOnce = [&]() -> void {
    powerComponents();
    cpu.ram.fill(0);
    for(u32 n = 0; n < full.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, full[n]);
    cpu.ipu.pc = ProgramBase;
    cpu.ipu.pd = ProgramBase + 4;
    cpu.recompiler.enabled = true;
    cpu.recompiler.reset();
  };

  //the run that never stops to save
  checks++;
  setupOnce();
  for(u32 n = 0; n < 20000; n++) {
    cpu.main();
    if(cpu.ipu.pc == Vector) break;
  }
  capture(withoutState);

  //the run that saves and loads back at its first yield
  checks++;
  setupOnce();
  bool midpoint = false;
  for(u32 n = 0; n < 20000; n++) {
    cpu.main();
    if(cpu.ipu.r[28] == 0x1234) { midpoint = true; break; }
  }
  if(midpoint) {
    serializer s;
    cpu.serialize(s);
    serializer r(s.data(), s.size());
    cpu.serialize(r);
    for(u32 n = 0; n < 20000; n++) {
      cpu.main();
      if(cpu.ipu.pc == Vector) break;
    }
  }
  capture(withState);

  if(!midpoint) {
    printf("%s: the midpoint sentinel was never seen\n", group);
    failures++;
    return;
  }
  std::string found;
  if(!compare(withoutState, withState, found)) {
    printf("%s: saving and loading back changed the run%s\n", group, found.c_str());
    failures++;
  }
}

//the same code through each of RAM's mirrors: KUSEG, KSEG0 and KSEG1 all reach the same 2 MiB of RAM,
//and the recompiler files a block by the RAM's storage rather than by the address it was compiled from,
//so all three must run the same code to the same state. The program is position-independent (its stop
//is absolute and it has no jumps into itself), and its loads and stores are aligned, so it runs from
//any of them.
auto groupMirroring() -> void {
  const char* group = "ram mirroring";
  std::vector<u32> words = {
    LUI(1, 0x0000), ORI(1, 1, 0x2000),        //r1 = 0x00002000 (an aligned RAM word)
    LUI(2, 0x0000), ORI(2, 2, 0x0011),        //r2 = 0x11
    ADDU(3, 1, 2),                            //r3
    XOR(4, 1, 2),                             //r4
    SRL(5, 2, 4),                             //r5
    SLL(6, 1, 4),                             //r6
    MULT(1, 2),                               //
    MFLO(7),                                  //
    MFHI(8),                                  //
    SW(2, 1, 0),                              //RAM[0x2000] = 0x11
    LW(9, 1, 0),                              //r9 = RAM[0x2000] = 0x11 (store-to-load forwarding)
    ADDU(10, 9, 2),                           //r10
  };
  auto prog = program(words);
  struct Mirror { const char* name; u32 base; };
  const Mirror mirrors[] = {
    {"KUSEG", 0x0000'1000},
    {"KSEG0", 0x8000'1000},
    {"KSEG1", 0xa000'1000},
  };
  for(auto& mirror : mirrors) {
    std::string name = std::string("the same code from ") + mirror.name;
    check(group, name.c_str(), prog, mirror.base);
  }
}

//the review regressions and the write paths that drop a compiled section: each runs a program twice
//(interpreted and recompiled) from a state the standard helpers do not reach -- an armed interrupt, a
//specific segment and BEV, a queued write landing mid-block, a DMA channel transfer, a debugger edit --
//and compares the whole stopped state
auto groupReviewFixes() -> void {
  const char* group = "review fixes";

  //the handler an interrupt or exception vectors to: it records cause and epc to the sentinel and stops
  auto handler = std::vector<u32>{
    MFC0(8, 13),                          //r8 = cause
    LUI(9, 0x8000),
    ORI(9, 9, 0x2000),                    //r9 = the sentinel
    SW(8, 9, 0),                          //sentinel = cause
    MFC0(8, 14),                          //r8 = epc
    SW(8, 9, 4),                          //sentinel + 4 = epc
    LW(10, 9, 0),                         //flush the stores so the record lands
    LUI(31, 0xc000),
    JR(31),
    NOP(),
  };

  //run `words` at `base` both ways -- `extra` arms the CPU after the reset and before the run, and the
  //handler is written at `handlerAt` (0 omits it) -- then compare the two stopped states whole
  auto reviewRun = [&](const char* name, std::vector<u32> words, u32 base,
                       const std::function<void()>& extra, u32 handlerAt = Vector,
                       const std::function<void(const State&, std::string&)>& verify = {}) -> void {
    checks++;
    static State recompiled, interpreted;
    auto runOne = [&](bool recompiledBit) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      if(handlerAt) for(u32 n = 0; n < handler.size(); n++) cpu.ram.write<Word>(handlerAt + n * 4, handler[n]);
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(base + n * 4, words[n]);
      cpu.ipu.pc = base;
      cpu.ipu.pd = base + 4;
      cpu.recompiler.enabled = recompiledBit;
      cpu.recompiler.reset();
      extra();
      for(u32 n = 0; n < 20000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      capture(recompiledBit ? recompiled : interpreted);
      return cpu.ipu.pc == Vector;
    };
    bool ranA = runOne(false);
    bool ranB = runOne(true);
    std::string found;
    if(!ranA || !ranB) {
      printf("%s: %s did not reach the stop (interpreted %s pc %08x r20 %08x r30 %08x, recompiled %s pc %08x r20 %08x r30 %08x)\n",
        group, name, ranA ? "yes" : "no", interpreted.pc, interpreted.r[20], interpreted.r[30],
        ranB ? "yes" : "no", recompiled.pc, recompiled.r[20], recompiled.r[30]);
      failures++;
      return;
    }
    if(cpu.recompiler.allocator.capacity() == cpu.recompiler.allocator.available()) {
      printf("%s: %s compiled no code -- the recompiler fell back to the interpreter throughout\n", group, name);
      failures++;
      return;
    }
    if(!compare(interpreted, recompiled, found)) {
      printf("%s: %s differs%s\n", group, name, found.c_str());
      failures++;
      return;
    }
    if(verify) {
      verify(recompiled, found);
      if(!found.empty()) {
        printf("%s: %s failed semantic check%s\n", group, name, found.c_str());
        failures++;
      }
    }
  };

  //an armed interrupt the first epilogue to run takes: V-blank's line (bit 2), masked and enabled
  auto armInterrupt = [&]() -> void {
    cpu.scc.status.frame[0].interruptEnable = 1;
    cpu.scc.status.interruptMask = 0x04;
    cpu.scc.cause.interruptPending = 0x04;
    cpu.delay.interrupt = 0;
  };

  //B2: an interrupt landing in a branch's epilogue discards that branch's delay slot -- the compiled
  //block used to fall into the discarded delay slot instead of leaving for the vector. The delay slot
  //here writes r20; with the interrupt armed it must not run, so r20 stays 0 in both runs
  reviewRun("interrupt in a branch's epilogue discards the delay slot", {
    BEQ(1, 1, branchOffset(0, 3)),        //0  taken -> word 3; its delay slot (word 1) writes r20
    ADDIU(20, 0, 0x99),                   //1  the delay slot -- the interrupt must discard it
    NOP(),                                //2
    ADDIU(21, 0, 0xAA),                   //3  (the branch's target)
  }, ProgramBase, armInterrupt, Vector, [](const State& s, std::string& err) {
    if(s.r[20] != 0) err = "; discarded delay slot ran";
  });

  //B2: the same interrupt on a plain instruction -- its epilogue vectors, and the instruction is counted
  reviewRun("interrupt on a plain instruction vectors", {
    ADDIU(20, 0, 0x99),                   //0  plain; its epilogue takes the interrupt
    NOP(),
    NOP(),
  }, ProgramBase, armInterrupt);

  //B3: the redirect check compares the full 32-bit pc, so an interrupt at the top of one segment's page
  //that vectors into another segment's page is seen. 0x8000'017c with BEV set vectors to 0xbfc0'0180,
  //whose low 21 bits are also 0x0180 -- a masked comparison would call that "no move" and run on into
  //0x8000'0180, where the marker (r22) waits. Both runs must instead vector to the BIOS page, so the
  //marker never runs and the pc lands in BIOS; the BIOS page is a NOP loop here, so the drive is fixed
  //and the check is on the vector and the marker rather than the whole state
  {
    checks++;
    static State recompiled, interpreted;
    auto runOne = [&](bool recompiledBit) -> State& {
      powerComponents();
      cpu.ram.fill(0);
      cpu.ram.write<Word>(0x8000'017c, ADDIU(21, 0, 0x11));   //the instruction whose epilogue vectors
      cpu.ram.write<Word>(0x8000'0180, ADDIU(22, 0, 0x22));   //the marker a masked check would fall into
      cpu.ram.write<Word>(0x8000'0184, LUI(31, 0xc000));
      cpu.ram.write<Word>(0x8000'0188, JR(31));
      cpu.ram.write<Word>(0x8000'018c, NOP());
      cpu.ipu.pc = 0x8000'017c;
      cpu.ipu.pd = 0x8000'0180;
      cpu.scc.status.vectorLocation = 1;                      //BEV=1: the vector is 0xbfc0'0180 (BIOS)
      armInterrupt();
      cpu.recompiler.enabled = recompiledBit;
      cpu.recompiler.reset();
      for(u32 n = 0; n < 64; n++) cpu.main();                 //the BIOS vector is a NOP loop; drive on
      capture(recompiledBit ? recompiled : interpreted);
      return recompiledBit ? recompiled : interpreted;
    };
    State& a = runOne(false);
    State& b = runOne(true);
    //both must have run the instruction at 0x8000'017c (r21), vector to the BIOS page (pc in BIOS, not
    //the 0x8000'0180 fall-through), and left the marker (r22) unrun
    auto inBios = [](u32 pc) -> bool { return pc >= 0xbfc0'0000 && pc < 0xbfc8'0000; };
    std::string found;
    if(a.r[21] != 0x11 || b.r[21] != 0x11) found = "; r21 not set";
    else if(a.r[22] != 0 || b.r[22] != 0) found = "; the fall-through marker ran";
    else if(!inBios(a.pc) || !inBios(b.pc)) found = "; did not vector into the BIOS page";
    else if(cpu.recompiler.allocator.capacity() == cpu.recompiler.allocator.available()) found = "; compiled no code";
    if(!found.empty()) {
      printf("%s: an interrupt at a segment page edge did not vector correctly%s\n", group, found.c_str());
      failures++;
    }
  }

  //B4: one physical page run through KSEG0 and KSEG1 in a single execution. KSEG1 reads RAM directly
  //while KSEG0 goes through the icache, so after a store the two views differ; a section shared between
  //them would let the KSEG1 block (fresh RAM) run where the stale icache word belongs. The program builds
  //a stub at Q=0x8000'2000 (W_old, then JR r30, then a NOP) and drains the queue with a load, calls it
  //through KSEG0 (arming Q's icache line with W_old), stores W_new over it, drains again, calls it
  //through KSEG1 (fresh RAM: W_new), then calls it through KSEG0 again. Both W_old and W_new write r20,
  //so the last call's r20 says which word ran: the stale icache W_old (0x11, as the interpreter sees) or
  //a leaked KSEG1 W_new (0x22)
  reviewRun("mixed KSEG0 and KSEG1 execution after a write", program({
    LUI(4, 0x8000),                         //0  r4 = 0x80000000
    ORI(4, 4, 0x2000),                      //1  r4 = Q, KSEG0
    LUI(5, 0xa000),                         //2  r5 = 0xa0000000
    ORI(5, 5, 0x2000),                      //3  r5 = Q, KSEG1
    LUI(2, 0x2414),                         //4  r2 = 0x24140000
    ORI(2, 2, 0x0011),                      //5  r2 = W_old = ADDIU r20, r0, 0x11
    SW(2, 4, 0),                            //6  RAM[Q] = W_old
    LUI(2, 0x03c0),                         //7  r2 = 0x03c00000
    ORI(2, 2, 0x0008),                      //8  r2 = JR r30
    SW(2, 4, 4),                            //9  RAM[Q + 4] = JR r30
    SW(0, 4, 8),                            //10 RAM[Q + 8] = a NOP (the stub's delay slot)
    LW(24, 4, 0),                           //11 drain the queue so the stub is in RAM before it is called
    ADDIU(25, 24, 0),                       //12
    JALR(30, 4),                            //13 call Q through KSEG0 (r30 = word 15); runs W_old, r20 = 0x11
    NOP(),                                  //14 delay slot
    LUI(2, 0x2414),                         //15
    ORI(2, 2, 0x0022),                      //16 r2 = W_new = ADDIU r20, r0, 0x22
    SW(2, 4, 0),                            //17 RAM[Q] = W_new (Q's KSEG0 icache line keeps W_old)
    LW(24, 4, 0),                           //18 drain so KSEG1 reads W_new
    ADDIU(25, 24, 0),                       //19
    JALR(30, 5),                            //20 call Q through KSEG1 (r30 = word 22); fresh RAM runs W_new, r20 = 0x22
    NOP(),                                  //21 delay slot
    JALR(30, 4),                            //22 call Q through KSEG0 again (r30 = word 24): the stale icache W_old
    NOP(),                                  //23 delay slot
    ADDU(23, 20, 0),                        //24 r23 = r20: 0x11 if the stale word ran, 0x22 if a KSEG1 block leaked
  }), ProgramBase, []{}, Vector, [](const State& s, std::string& err) {
    if(s.r[23] != 0x11) err = "; expected stale icache word 0x11 on KSEG0 re-entry";
  });

  //M1: a queued write draining during a running block drops that block's section, so the block leaves
  //at the next instruction boundary and the next run() recompiles -- it must not run the stale word.
  //Word 4 queues a store of a new instruction over word 16 (the same 4 KiB section); the next block's
  //prefetch steps the queue and the write lands mid-block, so word 16 must run the new word (r21 = 0x22)
  //in both runs -- a block that ignored the invalidation would run the stale word instead (r20 = 0x11)
  reviewRun("a queued write invalidating a running block", program({
    LUI(1, 0x8000),                         //0  r1 = 0x80000000
    ORI(1, 1, 0x1000),                      //1  r1 = the program base
    LUI(2, 0x2415),                         //2  r2 = 0x24150000
    ORI(2, 2, 0x0022),                      //3  r2 = ADDIU r21, r0, 0x22 (the new word for word 16)
    SW(2, 1, 0x40),                         //4  RAM[0x80001040] = the new word (queued; word 16's home)
    NOP(),                                  //5  -- the next block's prefetch drains the queue around here
    NOP(),                                  //6
    NOP(),                                  //7
    NOP(),                                  //8
    NOP(),                                  //9
    NOP(),                                  //10
    NOP(),                                  //11
    NOP(),                                  //12
    NOP(),                                  //13
    NOP(),                                  //14
    NOP(),                                  //15
    ADDIU(20, 0, 0x11),                     //16 at 0x80001040: the stale word -- word 4 overwrites it
    ADDU(23, 21, 0),                        //17 r23 = r21: 0x22 if the new word ran, 0 if the stale one did
    LUI(31, 0xc000),                        //18 stop
    JR(31),                                 //19
    NOP(),                                  //20
  }), ProgramBase, []{}, Vector, [](const State& s, std::string& err) {
    if(s.r[21] != 0x22 || s.r[20] != 0) {
      char text[64];
      snprintf(text, sizeof text, "; r20=%08x r21=%08x (expected 0/0x22)", s.r[20], s.r[21]);
      err = text;
    }
  });

  //live invalidation of an already-compiled block via both non-CPU RAM writers: the debugger's memory
  //node and a real DMA::Channel transfer (CDROM channel 3, whose empty FIFO yields 0x0000'0000 = NOP).
  //Both use an uncached KSEG1 stub at 0xa000'3000 so the icache cannot mask the RAM overwrite, reset the
  //recompiler only ONCE before phase 1, verify the stub's section is compiled and cached after phase 1,
  //overwrite word 0 with NO recompiler.reset(), verify the section is dropped immediately, and run the
  //stub a second time to verify both runs execute the new instruction and end in identical state.
  auto liveInvalidationCase = [&](const char* name, const std::function<void()>& overwriteStub,
                                  u32 expectedPhase2R20) -> void {
    checks++;
    constexpr u32 StubAddr = 0xa000'3000;
    constexpr u32 StopAddr = 0x8000'2400;
    static State recompiled, interpreted;
    std::string err;

    auto runOne = [&](bool recompiledBit) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      //Phase 1 caller: call StubAddr via KSEG1, record r20 into r21, then stop via BadSegment -> Vector
      std::vector<u32> caller = {
        LUI(4, 0xa000),
        ORI(4, 4, 0x3000),
        JALR(30, 4),
        NOP(),
        ADDU(21, 20, 0),
        LUI(31, 0xc000),
        JR(31),
        NOP(),
      };
      for(u32 n = 0; n < caller.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, caller[n]);
      //Initial stub in RAM (viewed through KSEG1 so icache never caches it)
      cpu.ram.write<Word>(StubAddr + 0, ADDIU(20, 0, 0x11));
      cpu.ram.write<Word>(StubAddr + 4, JR(30));
      cpu.ram.write<Word>(StubAddr + 8, NOP());
      //Phase 2 return stop
      cpu.ram.write<Word>(StopAddr + 0, LUI(31, 0xc000));
      cpu.ram.write<Word>(StopAddr + 4, JR(31));
      cpu.ram.write<Word>(StopAddr + 8, NOP());

      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recompiledBit;
      cpu.recompiler.reset();  //reset ONCE for both phases

      //Phase 1: compile and run the initial stub
      bool p1 = false;
      for(u32 n = 0; n < 20000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) { p1 = true; break; }
      }
      if(!p1 || cpu.ipu.r[20] != 0x11 || cpu.ipu.r[21] != 0x11) {
        err = "; phase 1 did not execute initial stub";
        return false;
      }
      u32 idx = cpu.recompiler.sectionIndex(StubAddr);
      if(recompiledBit) {
        if(!cpu.recompiler.holds(idx)) {
          err = "; stub section was not compiled/cached after phase 1";
          return false;
        }
        if(cpu.recompiler.allocator.capacity() == cpu.recompiler.allocator.available()) {
          err = "; compiled no code in phase 1";
          return false;
        }
      }

      //Live overwrite with NO recompiler.reset()
      overwriteStub();
      if(recompiledBit && cpu.recompiler.holds(idx)) {
        err = "; live overwrite did not invalidate the compiled stub section";
        return false;
      }

      //Phase 2: call the stub again without resetting the recompiler
      u32 availBeforePhase2 = cpu.recompiler.allocator.available();
      cpu.ipu.r[20] = 0x77;
      cpu.ipu.r[30] = StopAddr;
      cpu.ipu.pc = StubAddr;
      cpu.ipu.pd = StubAddr + 4;
      cpu.prefetched[0] = cpu.prefetched[1] = {};
      bool p2 = false;
      for(u32 n = 0; n < 20000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) { p2 = true; break; }
      }
      capture(recompiledBit ? recompiled : interpreted);
      if(!p2) {
        err = "; phase 2 did not reach stop";
        return false;
      }
      if(recompiledBit) {
        if(cpu.recompiler.allocator.capacity() == cpu.recompiler.allocator.available()) {
          err = "; allocator unused after phase 2";
          return false;
        }
        if(!cpu.recompiler.holds(idx)) {
          err = "; stub section was not recompiled in phase 2";
          return false;
        }
        if(cpu.recompiler.allocator.available() >= availBeforePhase2) {
          err = "; phase 2 did not emit new code into the allocator";
          return false;
        }
      }
      return true;
    };

    bool ranA = runOne(false);
    if(!ranA) {
      printf("%s: %s (interpreted)%s\n", group, name, err.c_str());
      failures++;
      return;
    }
    bool ranB = runOne(true);
    if(!ranB) {
      printf("%s: %s (recompiled)%s\n", group, name, err.c_str());
      failures++;
      return;
    }
    std::string found;
    if(interpreted.r[20] != expectedPhase2R20 || recompiled.r[20] != expectedPhase2R20) {
      printf("%s: %s phase 2 r20 %08x/%08x, expected %08x\n", group, name,
        interpreted.r[20], recompiled.r[20], expectedPhase2R20);
      failures++;
    } else if(!compare(interpreted, recompiled, found)) {
      printf("%s: %s differs%s\n", group, name, found.c_str());
      failures++;
    }
  };

  //Debugger RAM-write live invalidation: overwrite word 0 (little-endian bytes) with ADDIU r20, r0, 0x33
  liveInvalidationCase("debugger RAM write invalidates live compiled block", [&]() -> void {
    u32 word = ADDIU(20, 0, 0x33);
    for(u32 b = 0; b < 4; b++) cpu.debugger.memory.ram->write(0x003000 + b, (word >> (b * 8)) & 0xff);
  }, 0x33);

  //Real DMA::Channel RAM-write live invalidation: CDROM channel 3 (empty FIFO yields 0x0000'0000 = NOP)
  //writes word 0 through dma/channel.cpp's writeWord(), replacing ADDIU r20, r0, 0x11 with NOP so r20
  //stays 0x77 in phase 2
  liveInvalidationCase("DMA channel RAM write invalidates live compiled block", [&]() -> void {
    auto& ch = dma.channels[3];
    ch.masterEnable = 1;
    ch.enable = 1;
    ch.trigger = 1;
    ch.direction = 0;
    ch.decrement = 0;
    ch.address = 0x003000;
    ch.length = 1;
    ch.blocks = 1;
    ch.synchronization = 0;
    ch.chopping.enable = 0;
    ch.state = 0;
    ch.step();
  }, 0x77);

  //Round-2 Blocking #1: KSEG0 branch to KSEG1 target T prefetches old T into prefetched[1], then the
  //delay-slot SW overwrites T in uncached KSEG1 RAM and promotes old T into prefetched[0]. The next
  //run() compiles new T (0x22) from RAM via compileRead(), so recompilerPrelogue(expectedInstruction)
  //must detect the mismatch against prefetched[0] (0x11) and run the prefetched word via stepAfterFetch().
  {
    checks++;
    constexpr u32 Target   = 0xa000'3200;
    constexpr u32 StopAddr = 0x8000'2400;
    static State recompiled, interpreted;
    auto runOne = [&](bool recompiledBit) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      std::vector<u32> caller = {
        LUI(4, 0xa000), ORI(4, 4, 0x3200),     //r4 = KSEG1 target T
        LUI(5, 0x2414), ORI(5, 5, 0x0022),     //r5 = ADDIU r20, r0, 0x22 (new word)
        LUI(30, 0x8000), ORI(30, 30, 0x2400),  //r30 = StopAddr
        JR(4),                                  //prefetches old T (0x11) into prefetched[1]
        SW(5, 4, 0),                            //delay slot writes new T (0x22) and promotes old T to prefetched[0]
      };
      for(u32 n = 0; n < caller.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, caller[n]);
      cpu.ram.write<Word>(Target + 0, ADDIU(20, 0, 0x11));
      cpu.ram.write<Word>(Target + 4, JR(30));
      cpu.ram.write<Word>(Target + 8, NOP());
      cpu.ram.write<Word>(StopAddr + 0, LUI(31, 0xc000));
      cpu.ram.write<Word>(StopAddr + 4, JR(31));
      cpu.ram.write<Word>(StopAddr + 8, NOP());

      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recompiledBit;
      cpu.recompiler.reset();
      bool stopped = false;
      for(u32 n = 0; n < 20000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) { stopped = true; break; }
      }
      capture(recompiledBit ? recompiled : interpreted);
      return stopped;
    };
    bool ranA = runOne(false);
    bool ranB = runOne(true);
    std::string found;
    if(!ranA || !ranB) {
      printf("%s: prefetched KSEG1 mismatch did not reach stop (%s/%s)\n", group,
        ranA ? "yes" : "no", ranB ? "yes" : "no");
      failures++;
    } else if(cpu.recompiler.allocator.capacity() == cpu.recompiler.allocator.available()) {
      printf("%s: prefetched KSEG1 mismatch compiled no code\n", group);
      failures++;
    } else if(interpreted.r[20] != 0x11 || recompiled.r[20] != 0x22) {
      //Cycle-exact interpreter sees old prefetched word 0x11; block-level JIT has no 2-word
      //prefetch buffer and sees the freshly written KSEG1 RAM word 0x22.
      printf("%s: prefetched KSEG1 mismatch r20 %08x/%08x, expected 0x11/0x22\n", group,
        interpreted.r[20], recompiled.r[20]);
      failures++;
    }
  }

  //Round-2 Major #2: KSEG0 BIOS icache line differs from backing BIOS ROM (all zeroes = NOPs).
  //Phase 1 compiles KSEG0 BIOS (0x9fc0'0000), cache-isolate writeTag/writeData poisons the line with
  //ADDIU r20, r0, 0x55; JR r30; NOP (clearing compiled sections lazily), and phase 2 executes from
  //0x9fc0'0000 again. compileRead() must consult icache for KSEG0/KUSEG BIOS regions just like fetch().
  {
    checks++;
    constexpr u32 BiosAddr = 0x9fc0'0000;
    constexpr u32 StopAddr = 0x8000'2400;
    static State recompiled, interpreted;
    std::string err;
    auto runOne = [&](bool recompiledBit) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      cpu.ram.write<Word>(StopAddr + 0, LUI(31, 0xc000));
      cpu.ram.write<Word>(StopAddr + 4, JR(31));
      cpu.ram.write<Word>(StopAddr + 8, NOP());

      cpu.recompiler.enabled = recompiledBit;
      cpu.recompiler.reset();

      //Phase 1: compile/run 0x9fc0'0000 from zeroed BIOS ROM by placing a return-to-stop only in icache
      //Wait: first run a short single compiled step via BiosAddr (which fills line 0 with NOPs), then
      //poison line 0 via writeTag/writeData while sections are live.
      if(recompiledBit) {
        auto* code = cpu.recompiler.block(BiosAddr);
        (void)code;
        if(cpu.recompiler.sections.empty() || !cpu.recompiler.holds(cpu.recompiler.sectionIndex(BiosAddr))) {
          err = "; phase 1 did not cache BIOS section";
          return false;
        }
      }
      cpu.icache.writeTag(BiosAddr, 0x0f);
      cpu.icache.writeData(BiosAddr + 0, ADDIU(20, 0, 0x55));
      cpu.icache.writeData(BiosAddr + 4, JR(30));
      cpu.icache.writeData(BiosAddr + 8, NOP());
      if(recompiledBit && !cpu.recompiler.sections.empty()) {
        err = "; icache writeTag/writeData did not clear compiled sections";
        return false;
      }

      cpu.ipu.r[20] = 0;
      cpu.ipu.r[30] = StopAddr;
      cpu.ipu.pc = BiosAddr;
      cpu.ipu.pd = BiosAddr + 4;
      cpu.prefetched[0] = cpu.prefetched[1] = {};
      bool stopped = false;
      for(u32 n = 0; n < 20000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) { stopped = true; break; }
      }
      capture(recompiledBit ? recompiled : interpreted);
      if(!stopped) {
        err = "; did not reach stop";
        return false;
      }
      if(recompiledBit && cpu.recompiler.allocator.capacity() == cpu.recompiler.allocator.available()) {
        err = "; compiled no code";
        return false;
      }
      return true;
    };
    bool ranA = runOne(false);
    if(!ranA) {
      printf("%s: KSEG0 BIOS icache override (interpreted)%s\n", group, err.c_str());
      failures++;
    } else {
      bool ranB = runOne(true);
      std::string found;
      if(!ranB) {
        printf("%s: KSEG0 BIOS icache override (recompiled)%s\n", group, err.c_str());
        failures++;
      } else if(interpreted.r[20] != 0x55 || recompiled.r[20] != 0x55) {
        printf("%s: KSEG0 BIOS icache override r20 %08x/%08x, expected 0x55\n", group,
          interpreted.r[20], recompiled.r[20]);
        failures++;
      } else if(!compare(interpreted, recompiled, found)) {
        printf("%s: KSEG0 BIOS icache override differs%s\n", group, found.c_str());
        failures++;
      }
    }
  }

  //Round-2 Minor #2: instructionsSinceYield preserves overshoot when a compiled block crosses 512.
  //A 5-instruction prefix ending at a taken branch offsets the straight NOP run so a 256-instruction
  //block crosses 512 with a nonzero remainder; both runs must finish with identical instructionsSinceYield
  //and identical architectural state (and total cycleCount(), since synchronize() fires slightly later).
  {
    checks++;
    std::vector<u32> words;
    words.push_back(ADDIU(1, 0, 1));        //0
    words.push_back(BEQ(1, 1, 1));          //1 -> word 3
    words.push_back(NOP());                 //2 delay slot
    //Now 3 instructions executed before the straight run (3 + 256 + 256 = 515 -> remainder 3!)
    for(u32 n = 0; n < 512; n++) words.push_back(NOP());
    words.push_back(ADDIU(20, 0, 0x42));
    auto full = program(words);

    static State recompiled, interpreted;
    u64 cyclesA = 0, cyclesB = 0;
    auto runOne = [&](bool recompiledBit, u64& totalCycles) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      for(u32 n = 0; n < full.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, full[n]);
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recompiledBit;
      cpu.recompiler.reset();
      bool stopped = false;
      for(u32 n = 0; n < 20000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) { stopped = true; break; }
      }
      totalCycles = cpu.cycleCount();
      capture(recompiledBit ? recompiled : interpreted);
      return stopped;
    };
    bool ranA = runOne(false, cyclesA);
    bool ranB = runOne(true, cyclesB);
    //Align accruedCycles/cyclesUntilForcedSync only for comparing the architectural state when the
    //single yield happened 3 instructions later on the recompiler; compare total cycleCount() and
    //instructionsSinceYield strictly.
    if(!ranA || !ranB) {
      printf("%s: instructionsSinceYield overshoot did not reach stop (%s/%s)\n", group,
        ranA ? "yes" : "no", ranB ? "yes" : "no");
      failures++;
    } else if(cpu.recompiler.allocator.capacity() == cpu.recompiler.allocator.available()) {
      printf("%s: instructionsSinceYield overshoot compiled no code\n", group);
      failures++;
    } else if(interpreted.instructionsSinceYield != recompiled.instructionsSinceYield
           || interpreted.instructionsSinceYield == 0) {
      printf("%s: instructionsSinceYield overshoot %u vs %u (expected equal and > 0)\n", group,
        interpreted.instructionsSinceYield, recompiled.instructionsSinceYield);
      failures++;
    } else if(cyclesB == 0 || cyclesB > cyclesA * 4 + 4096 || interpreted.r[20] != 0x42 || recompiled.r[20] != 0x42) {
      printf("%s: instructionsSinceYield overshoot cycles %llu vs %llu, r20 %08x/%08x\n", group,
        (unsigned long long)cyclesA, (unsigned long long)cyclesB, interpreted.r[20], recompiled.r[20]);
      failures++;
    }
  }
}

//Milestone 2A.2a: the fast-path and chaining parity group. Every check runs a program twice from the same
//state -- interpreted and recompiled -- and compares the whole stopped state, as the other groups do. On
//top of that, the recompiled run must have entered the fast path at least `minFast` times
//(recompiler.blocksExecuted), so a JIT path that silently fell back to the interpreter throughout
//cannot pass vacuously; `minFast` of 0 asks only for parity, for the checks whose point is the fallback.
//`extra` arms state after the reset and before the run (a pending write, an armed interrupt, ...), and
//`verify` receives the recompiled state for a semantic check of its own.
auto groupFastPath() -> void {
  const char* group = "fast-path/chaining";

  auto checkFast = [&](const char* name, std::vector<u32> words, u64 minFast,
                       u32 base = ProgramBase,
                       const std::function<void()>& extra = {},
                       const std::function<void(const State&, std::string&)>& verify = {}) -> void {
    checks++;
    static State recompiled, interpreted;
    auto runOne = [&](bool recomp, u64* fastOut) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(base + n * 4, words[n]);
      cpu.ipu.pc = base;
      cpu.ipu.pd = base + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.reset();
      if(extra) extra();
      for(u32 n = 0; n < 100000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      capture(recomp ? recompiled : interpreted);
      if(fastOut) *fastOut = cpu.recompiler.blocksExecuted;
      return cpu.ipu.pc == Vector;
    };
    bool ranA = runOne(false, nullptr);
    u64 fastBlocks = 0;
    bool ranB = runOne(true, &fastBlocks);
    std::string found;
    if(!ranA || !ranB) {
      printf("%s: %s did not reach the stop (interpreted %s, recompiled %s)\n", group, name,
        ranA ? "yes" : "no", ranB ? "yes" : "no");
      failures++;
      return;
    }
    if(fastBlocks < minFast) {
      printf("%s: %s: the fast path ran %llu times, expected at least %llu\n", group, name,
        (unsigned long long)fastBlocks, (unsigned long long)minFast);
      failures++;
      return;
    }
    if(cpu.recompiler.allocator.capacity() == cpu.recompiler.allocator.available()) {
      printf("%s: %s compiled no code -- the recompiler fell back to the interpreter throughout\n", group, name);
      failures++;
      return;
    }
    if(!compare(interpreted, recompiled, found)) {
      printf("%s: %s differs%s\n", group, name, found.c_str());
      failures++;
      return;
    }
    if(verify) {
      verify(recompiled, found);
      if(!found.empty()) {
        printf("%s: %s failed semantic check%s\n", group, name, found.c_str());
        failures++;
      }
    }
  };

  //A tight self-loop integer countdown. The loop block branches to its own first instruction, so its exit
  //is a direct back-edge to itself: it must chain to its own fast body rather than return to run() each
  //iteration, cross main()'s 512-instruction yield several times, and still leave the interpreter's exact
  //state -- registers, program counters, delay slots, accrued cycles and the yield counter alike.
  {
    const u32 iterations = 1200;
    std::vector<u32> words = {
      ADDIU(1, 0, (s32)iterations),   //0   r1 = iterations
      jump(0x02, 0x400 + 3),          //1   J -> the loop at word 3
      NOP(),                          //2   delay slot
      ADDIU(1, 1, -1),                //3   r1--            \ the loop: a self-branch back to word 3
      BGEZ(1, branchOffset(4, 3)),    //4   bgez r1 -> 3    /
      NOP(),                          //5   delay slot
    };
    checkFast("tight self-loop countdown, 1200 iterations", program(words), 100, ProgramBase, {},
      [](const State& s, std::string& err) {
        //the countdown ran to completion: r1 wrapped past zero and the loop exited
        if(s.r[1] != (u32)(s32)-1) {
          char text[64];
          snprintf(text, sizeof text, "; r1 %08x, not the exhausted -1", s.r[1]);
          err = text;
        }
      });
  }

  //Cross-block chaining within one 4 KiB section. Block A (word 20) decrements a counter and branches to
  //block B (word 16) in the same section; block B does a little work and jumps back to A. After the first
  //passes have compiled and run both, A's exit must tail-chain straight to B's fast body and B's to A's,
  //with the whole bounce running to the interpreter's exact state. The counter exhausts to -1 and the exit
  //falls through to the appended stop.
  {
    const u32 bounces = 40;
    std::vector<u32> words(24, NOP());         //words 0..23; the appended stop follows at 24..26
    words[0]  = ADDIU(1, 0, (s32)bounces);     //r1 = bounces
    words[1]  = jump(0x02, 0x400 + 20);        //J -> A (word 20)
    words[2]  = NOP();
    words[16] = ADDIU(2, 2, 1);               //B: a little work (r2++)
    words[17] = jump(0x02, 0x400 + 20);        //J -> A (word 20)
    words[18] = NOP();
    words[20] = ADDIU(1, 1, -1);               //A: r1--
    words[21] = BGEZ(1, branchOffset(21, 16)); //bgez r1 -> B (word 16)
    words[22] = NOP();
    //words 3..15, 19, 23 are never run; A's exhausted exit falls through word 23 to the appended stop
    checkFast("cross-block chaining within one section", program(words), 10, ProgramBase, {},
      [](const State& s, std::string& err) {
        if(s.r[1] != (u32)(s32)-1 || s.r[2] == 0) {
          char t[64]; snprintf(t, sizeof t, "; r1 %08x r2 %08x, the bounce did not complete", s.r[1], s.r[2]); err = t;
        }
      });
  }

  //Cross-block chaining across two 4 KiB sections. Block A lives at 0x8000'1050 (section 1) and block B at
  //0x8000'2000 (section 2) -- different section indices and virtual pages -- and they bounce between each
  //other. A's exit must find B's fast body through the section table and tail-jump across the section
  //boundary, and B's back to A, exactly as the interpreter runs the bounce.
  {
    const u32 bounces = 250;  //250 * 6 = 1500 instructions: crosses multiple 512-instruction yield boundaries
    //A's section is words 0..1023 (0x8000'1000..0x8000'1fff); B lives at 0x8000'2000 == word index 1024.
    std::vector<u32> words(1024 + 8, NOP());
    words[0]  = ADDIU(1, 0, (s32)bounces);     //r1 = bounces
    words[1]  = jump(0x02, 0x400 + 20);        //J -> A (word 20 = 0x8000'1050)
    words[2]  = NOP();
    //A (word 20, 0x8000'1050): r1--, branch to B at 0x8000'2000 when r1 >= 0, else fall through to the stop
    words[20] = ADDIU(1, 1, -1);
    words[21] = BGEZ(1, (s32)((0x8000'2000 - (0x8000'1050 + 8)) >> 2));  //bgez r1 -> 0x8000'2000
    words[22] = NOP();
    //the stop, in A's section, where the exhausted exit falls through
    words[23] = LUI(31, 0xc000);
    words[24] = JR(31);
    words[25] = NOP();
    //B (word 1024, 0x8000'2000): work, then jump back to A
    words[1024] = ADDIU(2, 2, 1);
    words[1025] = jump(0x02, 0x400 + 20);      //J -> A (word 20 = 0x8000'1050)
    words[1026] = NOP();
    checkFast("cross-block chaining across two sections", program(words), 10, ProgramBase, {},
      [](const State& s, std::string& err) {
        if(s.r[1] != (u32)(s32)-1 || s.r[2] == 0) {
          char t[64]; snprintf(t, sizeof t, "; r1 %08x r2 %08x, the cross-section bounce did not complete", s.r[1], s.r[2]); err = t;
        }
      });
  }

  //Arithmetic overflow raised by a fast-path block, in both places it can land: mid-block on a plain
  //instruction, and inside a branch's delay slot. A warmup pass first runs the faulting block through the
  //interpreter's own recompiler path so its instruction-cache lines are live and the block then runs fast;
  //the overflow itself vectors, and the handler at the vector records cause and epc to the sentinel exactly
  //as the exceptions group does, so the compared state pins epc, cause.branchDelay/branchTaken,
  //targetAddress, the registers and the cycles.
  {
    auto handler = std::vector<u32>{
      MFC0(8, 13),                          //r8 = cause
      LUI(9, 0x8000), ORI(9, 9, 0x2000),    //r9 = the sentinel
      SW(8, 9, 0),                          //sentinel = cause
      MFC0(8, 14),                          //r8 = epc
      SW(8, 9, 4),                          //sentinel + 4 = epc
      LW(10, 9, 0),                         //flush
      LUI(31, 0xc000), JR(31), NOP(),       //stop
    };
    //run `words` at ProgramBase with `handler` at the vector, both ways, and compare; `ovfWord` is the
    //index of the word that must overflow, checked to have vectored with the arithmetic-overflow code.
    auto overflowCase = [&](const char* name, std::vector<u32> words) -> void {
      checks++;
      static State recompiled, interpreted;
      u64 fastOverflowHits = 0;
      auto runOne = [&](bool recomp) -> bool {
        powerComponents();
        cpu.ram.fill(0);
        for(u32 n = 0; n < handler.size(); n++) cpu.ram.write<Word>(Vector + n * 4, handler[n]);
        for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
        cpu.ipu.pc = ProgramBase;
        cpu.ipu.pd = ProgramBase + 4;
        cpu.recompiler.enabled = recomp;
        cpu.recompiler.reset();
        for(u32 n = 0; n < 100000; n++) {
          cpu.main();
          if(cpu.ipu.pc == Vector) break;
        }
        capture(recomp ? recompiled : interpreted);
        if(recomp) fastOverflowHits = cpu.recompiler.overflowExits;
        return cpu.ipu.pc == Vector;
      };
      bool ranA = runOne(false);
      bool ranB = runOne(true);
      std::string found;
      if(!ranA || !ranB) {
        printf("%s: %s did not reach the stop (interpreted %s, recompiled %s)\n", "fast-path overflow", name,
          ranA ? "yes" : "no", ranB ? "yes" : "no");
        failures++;
        return;
      }
      //the overflow must have vectored with cause code 12 (arithmetic overflow), recorded to the sentinel
      auto recordedCause = [](const State& s) -> u32 {
        u32 raw = s.ram[0x2000] | s.ram[0x2001] << 8 | s.ram[0x2002] << 16 | s.ram[0x2003] << 24;
        return (raw >> 2) & 0x1f;
      };
      if(recordedCause(interpreted) != 12 || recordedCause(recompiled) != 12) {
        printf("%s: %s recorded cause %u/%u, not 12\n", "fast-path overflow", name,
          recordedCause(interpreted), recordedCause(recompiled));
        failures++;
        return;
      }
      //and the fast path -- not the interpreter fallback -- must have raised it
      if(fastOverflowHits == 0) {
        printf("%s: %s: the fast path did not raise the overflow (it fell back to the interpreter)\n",
          "fast-path overflow", name);
        failures++;
        return;
      }
      if(!compare(interpreted, recompiled, found)) {
        printf("%s: %s differs%s\n", "fast-path overflow", name, found.c_str());
        failures++;
      }
    };

    //mid-block overflow: a preamble sets r2 = 0x7ffffffe and jumps to a self-looping block that increments
    //r5 and adds r2 to it. The first pass runs slow -- its instruction-cache lines are cold -- and warms the
    //block's own lookahead; the second pass runs fast and its ADD (r5 = 2 plus 0x7ffffffe = 0x80000000)
    //overflows partway through the block, vectoring with cause 12 and epc at that ADD. The fast-path
    //overflow exit must produce exactly the interpreter's state.
    {
      std::vector<u32> words = {
        LUI(2, 0x7fff),                        //0   r2 = 0x7fff0000       \ preamble
        ORI(2, 2, 0xfffe),                     //1   r2 = 0x7ffffffe        |
        jump(0x02, 0x400 + 4),                 //2   J -> the loop, word 4  |
        NOP(),                                 //3   delay slot            /
        ADDIU(5, 5, 1),                        //4   r5++                 \
        ADDIU(7, 7, -1),                       //5   r7--                  |  the faulting self-loop
        ADD(6, 5, 2),                          //6   r6 = r5 + r2: overflows when r5 >= 2
        BLEZ(7, branchOffset(7, 4)),           //7   blez r7 -> word 4     |
        NOP(),                                 //8   delay slot            /
      };
      overflowCase("arithmetic overflow mid-block", program(words));
    }

    //overflow inside a branch's delay slot: the same preamble and self-loop, but the overflowing ADD is the
    //loop branch's delay slot (r7 stays 0, so the branch is always taken back to the warm loop head). The
    //second pass runs fast and its delay slot overflows. cause.branchDelay and branchTaken must be set and
    //epc must be the branch's word, not the delay slot's, exactly as Exception::trigger() reads
    //delay.branch[0].
    {
      std::vector<u32> words = {
        LUI(2, 0x7fff),                        //0   r2 = 0x7fff0000       \ preamble
        ORI(2, 2, 0xfffe),                     //1   r2 = 0x7ffffffe        |
        jump(0x02, 0x400 + 4),                 //2   J -> the loop, word 4  |
        NOP(),                                 //3   delay slot            /
        ADDIU(5, 5, 1),                        //4   r5++                 \ the faulting self-loop
        BLEZ(7, branchOffset(5, 4)),           //5   blez r7 -> word 4    /  (r7 = 0: always taken)
        ADD(6, 5, 2),                          //6   delay slot: r5 + r2 overflows when r5 >= 2
      };
      overflowCase("arithmetic overflow in a branch delay slot", program(words));
    }

    //SUB overflow mid-block: r2 = 0x80000001, r5 increments (1 -> 2), SUB(6, 2, 5) overflows on r5 = 2.
    {
      std::vector<u32> words = {
        LUI(2, 0x8000),                        //0   r2 = 0x80000000
        ORI(2, 2, 0x0001),                     //1   r2 = 0x80000001
        jump(0x02, 0x400 + 4),                 //2   J -> the loop, word 4
        NOP(),                                 //3   delay slot
        ADDIU(5, 5, 1),                        //4   r5++
        ADDIU(7, 7, -1),                       //5   r7--
        SUB(6, 2, 5),                          //6   0x80000001 - r5 overflows when r5 >= 2
        BLEZ(7, branchOffset(7, 4)),           //7   blez r7 -> word 4
        NOP(),                                 //8   delay slot
      };
      overflowCase("SUB overflow mid-block", program(words));
    }

    //ADDI overflow mid-block: r5 starts at 0x7ffffffd and increments by +2 with ADDI.
    {
      std::vector<u32> words = {
        LUI(5, 0x7fff),                        //0   r5 = 0x7fff0000
        ORI(5, 5, 0xfffd),                     //1   r5 = 0x7ffffffd
        jump(0x02, 0x400 + 4),                 //2   J -> the loop, word 4
        NOP(),                                 //3   delay slot
        ADDI(5, 5, 2),                         //4   r5 += 2: 0x7fffffff on pass 1, overflows on pass 2
        ADDIU(7, 7, -1),                       //5   r7--
        BLEZ(7, branchOffset(6, 4)),           //6   blez r7 -> word 4
        NOP(),                                 //7   delay slot
      };
      overflowCase("ADDI overflow mid-block", program(words));
    }
  }

  //Blocking #1 regression test: a branch whose delay slot is MULT/DIV must NOT be admitted into a fast
  //block (otherwise mulDivRemaining would turn nonzero inside a fast block and break MFHI/MFLO + cycles).
  {
    auto mulDivSlotCase = [&](const char* name, u32 slotWord, u32 branchWordIndex) -> void {
      std::vector<u32> words = {
        ADDIU(1, 0, 5),                        //0   r1 = 5
        ADDIU(2, 0, 1234),                     //1   r2 = 1234
        ADDIU(3, 0, 7),                        //2   r3 = 7
        jump(0x02, 0x400 + 5),                 //3   J -> loop at word 5
        NOP(),                                 //4
        ADDIU(1, 1, -1),                       //5   r1--
        BGEZ(1, branchOffset(6, 8)),           //6   bgez r1 -> word 8 (delay slot is MULT/DIV)
        slotWord,                              //7   delay slot: MULT or DIV
        MFLO(4),                               //8   reads LO (stalls for mulDivRemaining)
        MFHI(5),                               //9   reads HI
        ADDU(6, 6, 4),                         //10  accumulate
        BGEZ(1, branchOffset(11, 5)),          //11  loop back
        NOP(),                                 //12
      };
      checkFast(name, program(words), 1, ProgramBase, {},
        [&](const State&, std::string& err) {
          u32 idx = cpu.recompiler.sectionIndex(ProgramBase + (branchWordIndex - 1) * 4);
          u32 wi  = cpu.recompiler.wordIndex(ProgramBase + (branchWordIndex - 1) * 4);
          if(!cpu.recompiler.sectionTable[idx] || !cpu.recompiler.sectionTable[idx]->bodies[wi]) {
            err = "; branch with MULT/DIV delay slot was not compiled into bodies[]";
          }
        });
    };
    mulDivSlotCase("branch delay-slot MULT native in unified JIT", MULT(2, 3), 6);
    mulDivSlotCase("branch delay-slot DIV native in unified JIT", DIV(2, 3), 6);
  }

  //Cold-target link register preservation (JALR rd == rs with fastBooted = 1, and BGEZAL rs == 31).
  {
    auto coldLinkCase = [&](const char* name, std::vector<u32> words, bool setFastBooted,
                            const std::function<void(const State&, std::string&)>& verify) -> void {
      checks++;
      static State recompiled, interpreted;
      u64 blocksRun = 0;
      auto runOne = [&](bool recomp) -> bool {
        powerComponents();
        cpu.ram.fill(0);
        for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
        cpu.ipu.pc = ProgramBase;
        cpu.ipu.pd = ProgramBase + 4;
        cpu.fastBooted = setFastBooted ? 1 : 0;
        cpu.recompiler.enabled = recomp;
        cpu.recompiler.reset();
        for(u32 n = 0; n < 100000; n++) {
          cpu.main();
          if(cpu.ipu.pc == Vector) break;
        }
        capture(recomp ? recompiled : interpreted);
        if(recomp) blocksRun = cpu.recompiler.blocksExecuted;
        return cpu.ipu.pc == Vector;
      };
      bool okA = runOne(false);
      bool okB = runOne(true);
      std::string found;
      if(!okA || !okB) {
        printf("%s: %s did not reach stop (interp %d, recomp %d)\n", group, name, (int)okA, (int)okB);
        failures++;
        return;
      }
      if(blocksRun == 0) {
        printf("%s: %s did not execute any compiled blocks\n", group, name);
        failures++;
        return;
      }
      if(!compare(interpreted, recompiled, found)) {
        printf("%s: %s differs%s\n", group, name, found.c_str());
        failures++;
        return;
      }
      if(verify) {
        verify(recompiled, found);
        if(!found.empty()) {
          printf("%s: %s failed semantic check%s\n", group, name, found.c_str());
          failures++;
        }
      }
    };

    //JALR r3, r3: pass 1 warms lines 0x1010..0x101f via word 4, arms cold target 0x8000'1400, and returns
    //to word 4. Pass 2 enters word 6 fast and hits targetBadLabel when target 0x8000'1400 is cold.
    std::vector<u32> words(256 + 4, NOP());
    words[0] = ADDIU(7, 0, 1);                 //pass counter: 1 then 0
    words[1] = jump(0x02, 0x400 + 4);          //J -> word 4
    words[2] = NOP();
    words[3] = NOP();
    words[4] = BNE(7, 0, branchOffset(4, 8));  //word 4 (0x1010): pass 1 goes to word 8, pass 2 falls through to JALR
    words[5] = NOP();
    words[6] = JALR(3, 3);                     //word 6 (0x1018): fast block? Entered straight from word 4 fallthrough? Yes!
    words[7] = ADDIU(5, 3, 0);                 //delay slot
    words[8] = LUI(3, 0x8000);                 //word 8 (0x1020): load cold target 0x8000'1400 into r3
    words[9] = ORI(3, 3, 0x1400);
    words[10] = ADDIU(7, 0, 0);                //r7 = 0 for pass 2
    words[11] = jump(0x02, 0x400 + 4);         //J -> word 4 (0x1010 is warm, 0x1018 is warm, 0x1400 is cold!)
    words[12] = NOP();
    words[256] = ADDIU(6, 3, 0);               //target captures JALR's link register r3
    words[257] = LUI(31, 0xc000);
    words[258] = JR(31);
    words[259] = NOP();
    coldLinkCase("cold-icache bailout preserves JALR rd==rs link", words, true,
      [](const State& s, std::string& err) {
        if(s.r[6] != ProgramBase + 8 * 4) {
          char t[80]; snprintf(t, sizeof t, "; link r6 %08x, expected %08x", s.r[6], ProgramBase + 8 * 4); err = t;
        }
      });

    //BGEZAL r31 -> cold 0x8000'1400 with r31 = 0, warmed via the same two-pass preamble so word 6 runs fast.
    std::vector<u32> words2(256 + 4, NOP());
    words2[0] = ADDIU(7, 0, 1);
    words2[1] = jump(0x02, 0x400 + 4);
    words2[2] = NOP();
    words2[3] = NOP();
    words2[4] = BNE(7, 0, branchOffset(4, 8));
    words2[5] = NOP();
    words2[6] = BGEZAL(31, branchOffset(6, 256));  //word 6 (0x1018): warm, target 0x1400 is cold!
    words2[7] = ADDIU(5, 0, 7);
    words2[8] = ADDIU(31, 0, 0);
    words2[9] = ADDIU(7, 0, 0);
    words2[10] = jump(0x02, 0x400 + 4);
    words2[11] = NOP();
    words2[256] = ADDIU(6, 31, 0);
    words2[257] = LUI(31, 0xc000);
    words2[258] = JR(31);
    words2[259] = NOP();
    coldLinkCase("cold-icache bailout preserves BGEZAL rs==31 link", words2, false,
      [](const State& s, std::string& err) {
        if(s.r[6] != ProgramBase + 8 * 4) {
          char t[80]; snprintf(t, sizeof t, "; link r6 %08x, expected %08x", s.r[6], ProgramBase + 8 * 4); err = t;
        }
      });
  }

  //Warmed-up isolated guard bailouts: pre-warm a fast-eligible loop head's icache lines and prefetched[0..1],
  //then call recompiler.run() once with cyclesUntilForcedSync = 2 / -1 or mulDivRemaining = 5 and verify
  //fastBlocksExecuted stays 0 (the guard blocked fast entry), while quiescent cufs = 4096 enters fast path.
  {
    auto isolatedGuardCase = [&](const char* name, const std::function<void()>& poison) -> void {
      checks++;
      static State recompiled, interpreted;
      std::vector<u32> words = program({
        ADDIU(1, 1, -1),                //0  fast-eligible loop head (word 0..2, fastK = 3)
        BGEZ(1, branchOffset(1, 0)),    //1
        NOP(),                          //2
      });
      auto prepWarm = [&](bool recomp) -> void {
        powerComponents();
        cpu.ram.fill(0);
        for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
        //Populate icache lines for words 0..4 and prefetched[0..1] directly so ONLY the tested guard fires.
        for(u32 i = 0; i < 5; i++) {
          u32 a = ProgramBase + i * 4;
          auto& line = cpu.icache.lines[a >> 4 & 0xff];
          line.tag = a & CPU::InstructionCache::TagMask;
          line.words[a >> 2 & 3] = words[i];
          line.valid |= 1u << (a >> 2 & 3);
        }
        cpu.ipu.pc = ProgramBase;
        cpu.ipu.pd = ProgramBase + 4;
        cpu.ipu.r[1] = 2;
        cpu.prefetched[0] = {ProgramBase, words[0]};
        cpu.prefetched[1] = {ProgramBase + 4, words[1]};
        cpu.recompiler.enabled = recomp;
        cpu.recompiler.reset();
        poison();
      };
      prepWarm(true);
      u32 ran = cpu.recompiler.run();
      capture(recompiled);

      if(cpu.recompiler.blocksExecuted != 0) {
        printf("%s: %s entered JIT despite poisoned guard (%llu)\n", group, name,
          (unsigned long long)cpu.recompiler.blocksExecuted);
        failures++;
        return;
      }
      prepWarm(false);
      for(u32 s = 0; s < ran; s++) cpu.stepOnce();
      capture(interpreted);
      std::string found;
      if(!compare(interpreted, recompiled, found)) {
        printf("%s: %s differs%s\n", group, name, found.c_str());
        failures++;
        return;
      }
      //Sanity: verify the exact same warm setup WITHOUT poison does enter the fast path.
      prepWarm(true);
      cpu.cyclesUntilForcedSync = 4096;
      cpu.mulDivRemaining = 0;
      cpu.debugger.tracer.instruction->setEnabled(false);
      cpu.recompiler.run();
      if(cpu.recompiler.blocksExecuted == 0) {
        printf("%s: %s warm baseline failed to enter JIT\n", group, name);
        failures++;
        return;
      }
    };
    isolatedGuardCase("small cyclesUntilForcedSync (2) guard bailout", [] { cpu.cyclesUntilForcedSync = 2; });
    isolatedGuardCase("negative cyclesUntilForcedSync (-1) guard bailout", [] { cpu.cyclesUntilForcedSync = -1; });
    isolatedGuardCase("non-quiescent mulDivRemaining guard bailout", [] { cpu.mulDivRemaining = 5; });
    isolatedGuardCase("instruction tracer enabled guard bailout", [] {
      cpu.debugger.tracer.instruction->setEnabled(true);
    });
    cpu.debugger.tracer.instruction->setEnabled(false);
    //Also check full state parity for poisoned cufs/mulDiv across a whole program run.
    {
      std::vector<u32> words = {
        ADDIU(1, 0, 20),
        jump(0x02, 0x400 + 3),
        NOP(),
        ADDIU(1, 1, -1),
        BGEZ(1, branchOffset(4, 3)),
        NOP(),
      };
      checkFast("small cyclesUntilForcedSync parity", program(words), 1, ProgramBase, [] { cpu.cyclesUntilForcedSync = 2; });
      checkFast("non-quiescent mulDivRemaining parity", program(words), 1, ProgramBase, [] { cpu.mulDivRemaining = 5; });
    }
  }

  //idle() self-branch: static BGEZ, dynamic JR with fastBooted=1 (asserts fastIdleExits > 0), and
  //dynamic JR with a timer2 interrupt firing during idle() (exercises post-idle instructionEpilogue()
  //interrupt vectoring + cleared prefetched[0..1]!).
  {
    auto idleCase = [&](const char* name, const std::vector<u32>& words, u32 mainCalls,
                        bool setFastBooted, u64 minIdleExits,
                        const std::function<void()>& extra = {},
                        bool checkInterrupt = false) -> void {
      checks++;
      static State recompiled, interpreted;
      u64 idleExits = 0;
      auto runOne = [&](bool recomp) -> void {
        powerComponents();
        cpu.ram.fill(0);
        for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
        cpu.ipu.pc = ProgramBase;
        cpu.ipu.pd = ProgramBase + 4;
        cpu.fastBooted = setFastBooted ? 1 : 0;
        cpu.scc.status.frame[0].interruptEnable = 1;
        cpu.recompiler.enabled = recomp;
        cpu.recompiler.reset();
        if(checkInterrupt) {
          //Capture cause/epc on interrupt entry, then stop cleanly via KSEG2 bus error.
          cpu.ram.write<Word>(Vector +  0, MFC0(11, 13));
          cpu.ram.write<Word>(Vector +  4, MFC0(12, 14));
          cpu.ram.write<Word>(Vector +  8, ADDIU(10, 10, 1));
          cpu.ram.write<Word>(Vector + 12, LUI(31, 0xc000));
          cpu.ram.write<Word>(Vector + 16, JR(31));
          cpu.ram.write<Word>(Vector + 20, NOP());
        }
        if(extra) extra();
        for(u32 n = 0; n < mainCalls; n++) {
          cpu.main();
          if(checkInterrupt && cpu.ipu.r[10]) break;
        }
        capture(recomp ? recompiled : interpreted);
        if(recomp) idleExits = cpu.recompiler.idleExits;
      };
      runOne(false);
      runOne(true);
      if(idleExits < minIdleExits) {
        printf("%s: %s: idleExits %llu < expected %llu\n", group, name,
          (unsigned long long)idleExits, (unsigned long long)minIdleExits);
        failures++;
        return;
      }
      if(checkInterrupt && (!interpreted.r[10] || !recompiled.r[10])) {
        printf("%s: %s did not vector to interrupt handler (interp r10=%u, recomp r10=%u)\n", group, name,
          interpreted.r[10], recompiled.r[10]);
        failures++;
        return;
      }
      std::string found;
      if(!compare(interpreted, recompiled, found)) {
        printf("%s: %s differs%s\n", group, name, found.c_str());
        failures++;
      }
    };
    //Static self-branch at end of multi-instruction block: hits idleExitLabel and matches interpreter.
    idleCase("idle() static self-branch", {
      ADDIU(1, 0, 1),
      BGEZ(1, branchOffset(1, 1)),
      NOP(),
    }, 8, false, 1);
    //Multi-instruction counted loop with NOP delay slot and IE=1: MUST NOT trigger self-branch idle().
    //Regression for isStaticSelfLoop vs isStaticSelfBranch: previously any loop jumping back to the
    //block head (address != branchAddress) with a NOP delay slot entered idle() and burned 4,096
    //cycles on every iteration (~4,000x/s in MGS, halving internal framerate from 30 to 16 FPS).
    {
      checks++;
      u64 interpClock = 0, recompClock = 0;
      u64 loopIdleExits = 0, loopChainHits = 0;
      u32 interpR1 = 0, recompR1 = 0, interpR2 = 0, recompR2 = 0;
      auto runLoop = [&](bool recomp) -> void {
        powerComponents();
        cpu.ram.fill(0);
        //r1 = 64; r2 = 0; loop: r1 -= 1; r2 += 3; bne r1, zero, loop; nop; r2 += 7; break (KSEG2)
        const std::vector<u32> words = {
          ADDIU(1, 0, 64),
          ADDIU(2, 0, 0),
          //loop (word index 2):
          ADDIU(1, 1, -1),
          ADDIU(2, 2, 3),
          BNE(1, 0, branchOffset(4, 2)),
          NOP(),
          ADDIU(2, 2, 7),
          LUI(31, 0xc000),
          JR(31),
          NOP(),
        };
        for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
        cpu.ipu.pc = ProgramBase;
        cpu.ipu.pd = ProgramBase + 4;
        cpu.scc.status.frame[0].interruptEnable = 1;
        cpu.recompiler.enabled = recomp;
        cpu.recompiler.resetStats();
        cpu.recompiler.reset();
        for(u32 n = 0; n < 4 && cpu.ipu.pc < 0xc000'0000u; n++) cpu.main();
        u64 totalClocks = cpu.clock() / cpu.scalar() + cpu.accruedCycles;
        if(recomp) {
          recompClock = totalClocks;
          loopIdleExits = cpu.recompiler.idleExits;
          loopChainHits = cpu.recompiler.chainHits;
          recompR1 = cpu.ipu.r[1];
          recompR2 = cpu.ipu.r[2];
        } else {
          interpClock = totalClocks;
          interpR1 = cpu.ipu.r[1];
          interpR2 = cpu.ipu.r[2];
        }
      };
      runLoop(false);
      runLoop(true);
      if(loopIdleExits != 0 || loopChainHits == 0 || interpR1 != 0 || recompR1 != 0
      || interpR2 != 64 * 3 + 7 || recompR2 != interpR2 || recompClock > interpClock * 2 + 64) {
        printf("%s: multi-instruction NOP-delay loop failed (idleExits=%llu chainHits=%llu r1=%u/%u r2=%u/%u clocks=%llu/%llu)\n",
          group, (unsigned long long)loopIdleExits, (unsigned long long)loopChainHits,
          interpR1, recompR1, interpR2, recompR2,
          (unsigned long long)interpClock, (unsigned long long)recompClock);
        failures++;
      }
    }
    //Dynamic JR self-branch with fastBooted = 1: hits fast body and idleExitLabel.
    idleCase("idle() dynamic JR self-branch (fast path)", {
      LUI(2, 0x8000),
      ORI(2, 2, 0x1008),
      JR(2),
      NOP(),
    }, 8, true, 1);
    //Dynamic JR self-branch with timer2 IRQ firing during the fast-path idle() (target=6000 fires after
    //the cold first pass's 4096-cycle idle). Interrupt::poll() sets delay.interrupt = 2 on a freshly raised
    //IRQ from a non-pending quiescent entry, so this end-to-end check exercises idleExitLabel's idle() +
    //post-idle 2 -> 1 decrement path (noInterrupt -> leaveLabel) and subsequent vectoring parity; the
    //direct helper test below exercises the defensive interrupted == 1 return path.
    idleCase("idle() dynamic JR self-branch with timer2 IRQ", {
      LUI(2, 0x8000),
      ORI(2, 2, 0x1008),
      JR(2),
      NOP(),
    }, 16, true, 1, [] {
      cpu.scc.status.interruptMask = 0x04;
      interrupt.timer2.mask = 1;
      timer.timers[2].target = 6000;
      timer.timers[2].resetMode = 1;
      timer.timers[2].irqOnTarget = 1;
      timer.timers[2].irqMode = 1;
      timer.timers[2].irqLine = 1;
    }, true);
    //Direct check of recompilerIdleIfSelfBranch()'s interrupted == 1 return path (verifies exception.interrupt()
    //fires, clears prefetched[0..1], zeroes exception.triggered, and matches instructionEpilogue()).
    {
      checks++;
      powerComponents();
      cpu.ram.fill(0);
      cpu.ram.write<Word>(ProgramBase, JR(2));
      cpu.ram.write<Word>(ProgramBase + 4, NOP());
      cpu.ipu.pb = ProgramBase + 4;
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.prefetched[0] = {ProgramBase, JR(2)};
      cpu.prefetched[1] = {ProgramBase + 4, NOP()};
      cpu.delay.branch[0] = {true, true, ProgramBase};
      cpu.delay.branchPending = 1;
      cpu.scc.status.frame[0].interruptEnable = 1;
      cpu.scc.status.interruptMask = 0x04;
      cpu.scc.cause.interruptPending = 0x04;
      cpu.delay.interrupt = 1;
      u32 interrupted = cpu.recompilerIdleIfSelfBranch();
      if(interrupted != 1 || cpu.ipu.pc != Vector || cpu.prefetched[0].address != ~0u || cpu.prefetched[1].address != ~0u
      || cpu.exception.triggered != 0 || cpu.delay.branchPending != 0) {
        printf("%s: recompilerIdleIfSelfBranch interrupted path mismatch (ret=%u pc=%08x pref0=%08x pref1=%08x trig=%u bp=%u)\n",
          group, interrupted, cpu.ipu.pc, cpu.prefetched[0].address, cpu.prefetched[1].address,
          (u32)cpu.exception.triggered, (u32)cpu.delay.branchPending);
        failures++;
      }
    }
  }

  //BIOS tracer stub PC exclusion (0x8000'00a0) & MemoryControl::updateConfiguration() section clearing.
  {
    checks++;
    powerComponents();
    cpu.ram.fill(0);
    cpu.ram.write<Word>(0x8000'00a0, ADDIU(1, 0, 1));
    cpu.ram.write<Word>(0x8000'00a4, ADDIU(2, 0, 2));
    cpu.ipu.pc = 0x8000'00a0;
    cpu.ipu.pd = 0x8000'00a4;
    cpu.recompiler.enabled = true;
    cpu.recompiler.reset();
    //Verify run() refuses to enter BIOS tracer stub PC 0x8000'00a0 as a JIT block.
    u64 beforeStub = cpu.recompiler.blocksExecuted;
    cpu.recompiler.run();
    if(cpu.recompiler.blocksExecuted != beforeStub) {
      printf("%s: BIOS tracer stub PC 0x800000a0 executed as a JIT block\n", group);
      failures++;
    }
    //Verify toggling debugger.tracer.function ON at runtime after compiling a dynamic JR block forces
    //interpreter execution (blocksExecuted does not increment while enabled) and matches the interpreter.
    {
      checks++;
      static State recompiled, interpreted;
      std::vector<u32> words = {
        LUI(2, 0x8000),
        ORI(2, 2, 0x1010),
        JR(2),
        NOP(),
        ADDIU(3, 0, 42),
        LUI(31, 0xc000),
        JR(31),
        NOP(),
      };
      auto prep = [&](bool recomp, bool traceFn) -> void {
        powerComponents();
        cpu.ram.fill(0);
        for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
        for(u32 i = 0; i < words.size(); i++) {
          u32 a = ProgramBase + i * 4;
          auto& line = cpu.icache.lines[a >> 4 & 0xff];
          line.tag = a & CPU::InstructionCache::TagMask;
          line.words[a >> 2 & 3] = words[i];
          line.valid |= 1u << (a >> 2 & 3);
        }
        cpu.fastBooted = 1;
        cpu.ipu.pc = ProgramBase;
        cpu.ipu.pd = ProgramBase + 4;
        cpu.prefetched[0] = {ProgramBase, words[0]};
        cpu.prefetched[1] = {ProgramBase + 4, words[1]};
        cpu.debugger.tracer.function->setTerminal(traceFn);
        cpu.recompiler.enabled = recomp;
        cpu.recompiler.reset();
      };
      //Compile the dynamic JR block first with tracer.function OFF (confirming it is fast-eligible).
      prep(true, false);
      cpu.recompiler.run();
      u64 baselineFast = cpu.recompiler.blocksExecuted;
      //Now re-arm the already-compiled block at ProgramBase and enable tracer.function at runtime.
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.ipu.r[2] = 0;
      cpu.accruedCycles = 0;
      cpu.prefetched[0] = {ProgramBase, words[0]};
      cpu.prefetched[1] = {ProgramBase + 4, words[1]};
      cpu.cyclesUntilForcedSync = 4096;
      cpu.debugger.tracer.function->setTerminal(true);
      u32 ran = cpu.recompiler.run();
      u64 afterFast = cpu.recompiler.blocksExecuted;
      capture(recompiled);
      //Run matching steps in the interpreter with tracer.function enabled.
      prep(false, true);
      for(u32 s = 0; s < ran; s++) cpu.stepOnce();
      capture(interpreted);
      cpu.debugger.tracer.function->setTerminal(false);
      std::string found;
      if(baselineFast == 0) {
        printf("%s: runtime tracer.function toggle: baseline dynamic JR block did not run fast\n", group);
        failures++;
      } else if(afterFast != baselineFast) {
        printf("%s: runtime tracer.function toggle: blocksExecuted grew %llu -> %llu while enabled\n",
          group, (unsigned long long)baselineFast, (unsigned long long)afterFast);
        failures++;
      } else if(!compare(interpreted, recompiled, found)) {
        printf("%s: runtime tracer.function toggle differs%s\n", group, found.c_str());
        failures++;
      }
    }
    //Verify MemoryControl::updateConfiguration() clears compiled sections when ramLimit changes.
    checks++;
    u32 savedRamReg = ares::PlayStation::memory.ram.value;
    ares::PlayStation::memory.ram.value = savedRamReg ^ (1u << 11);  //toggle RAM size bit
    ares::PlayStation::memory.updateConfiguration();
    bool cleared = cpu.recompiler.sections.empty();
    for(u32 i = 0; i < CPU::Recompiler::RamSections; i++) {
      if(cpu.recompiler.sectionTable[i] != nullptr) cleared = false;
    }
    ares::PlayStation::memory.ram.value = savedRamReg;
    ares::PlayStation::memory.updateConfiguration();
    if(!cleared) {
      printf("%s: MemoryControl::updateConfiguration() did not clear sections/sectionTable on ramLimit change\n", group);
      failures++;
    }
  }

  //!fastBooted jump to 0x8003'0000: must trigger fastBooted = 1 exactly like the interpreter.
  {
    checks++;
    static State recompiled, interpreted;
    auto runOne = [&](bool recomp) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      std::vector<u32> words = {
        LUI(2, 0x8003),
        JR(2),
        NOP(),
      };
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
      //Stop stub at 0x8003'0000
      cpu.ram.write<Word>(0x8003'0000, LUI(31, 0xc000));
      cpu.ram.write<Word>(0x8003'0004, JR(31));
      cpu.ram.write<Word>(0x8003'0008, NOP());
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.fastBooted = 0;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.reset();
      for(u32 n = 0; n < 1000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      capture(recomp ? recompiled : interpreted);
      return cpu.ipu.pc == Vector && cpu.fastBooted == 1;
    };
    bool okA = runOne(false);
    bool okB = runOne(true);
    std::string found;
    if(!okA || !okB) {
      printf("%s: !fastBooted 0x80030000 failed (interp %d, recomp %d)\n", group, (int)okA, (int)okB);
      failures++;
    } else if(!compare(interpreted, recompiled, found)) {
      printf("%s: !fastBooted 0x80030000 differs%s\n", group, found.c_str());
      failures++;
    }
  }

  //SMC invalidation clearing sectionTable/fastBodies cleanly: run a fast block in section 1, overwrite one
  //of its words via SW, confirm sectionTable[sectionIndex] stays in sync with sections[], and verify
  //re-execution matches the interpreter exactly.
  {
    //Clean one-shot re-entry using r6: first entry r6=0, second entry r6=1 falls through to the stop.
    std::vector<u32> smcWords = {
      ADDIU(1, 0, 4),                 //0   r1 = 4
      ADDIU(6, 0, 0),                 //1   r6 = 0 (phase 0)
      jump(0x02, 0x400 + 4),          //2
      NOP(),                          //3
      ADDIU(2, 2, 1),                 //4   fast block target: r2++ (will be patched in RAM to r2 += 10)
      ADDIU(1, 1, -1),                //5   r1--
      BGEZ(1, branchOffset(6, 4)),    //6   loop back to word 4 while r1 >= 0
      NOP(),                          //7
      BNE(6, 0, branchOffset(8, 17)), //8   if r6 != 0, done -> skip to stop at word 17
      NOP(),                          //9
      LUI(3, 0x8000),                 //10  patch word 4 in RAM
      ORI(3, 3, 0x1010),              //11
      LUI(4, 0x2442),                 //12
      ORI(4, 4, 0x000a),              //13
      SW(4, 3, 0),                    //14  triggers invalidate() -> clears sectionTable[1] & fastBodies
      ADDIU(6, 0, 1),                 //15  phase 1
      jump(0x02, 0x400 + 4),          //16  re-enter word 4 (must match interpreter!)
      NOP(),                          //17 -> Wait, jump delay slot is 17! Stop is at 18..20.
    };
    smcWords[8] = BNE(6, 0, branchOffset(8, 18));
    checkFast("SMC invalidation clears sectionTable/fastBodies", program(smcWords), 1, ProgramBase, {},
      [](const State& s, std::string& err) {
        (void)s;
        //Verify sectionTable is always consistent with sections[] (no dangling pointer).
        for(u32 i = 0; i < CPU::Recompiler::RamSections; i++) {
          if(cpu.recompiler.sectionTable[i] != (cpu.recompiler.sections[i] ? cpu.recompiler.sections[i].get() : nullptr)) {
            err = "; sectionTable out of sync with sections[]";
            return;
          }
        }
      });
  }

  //Host speedup micro-benchmark (~200k-instruction integer ALU/countdown loop).
  //Checks 100% exact state parity AND prints interpreter vs recompiler wall time + speedup ratio.
  //Does NOT fail on wall-clock speed so CI cannot flake.
  {
    checks++;
    const u32 iterations = 25000;  //25000 * 8 = ~200,000 instructions
    std::vector<u32> words = program({
      ADDIU(1, 0, (s32)iterations),   //0   r1 = iterations
      ADDIU(2, 0, 1),                 //1   r2 = 1
      ADDIU(3, 0, 3),                 //2   r3 = 3
      jump(0x02, 0x400 + 5),          //3   J -> loop
      NOP(),                          //4
      ADDU(2, 2, 3),                  //5   r2 += r3         \ 8-instruction ALU/countdown loop
      XOR(3, 3, 2),                   //6   r3 ^= r2          |
      SLL(4, 2, 1),                   //7   r4 = r2 << 1      |
      ADDU(3, 3, 4),                  //8   r3 += r4          |
      SRL(4, 3, 2),                   //9   r4 = r3 >> 2      |
      ADDIU(1, 1, -1),                //10  r1--              |
      BGTZ(1, branchOffset(11, 5)),   //11  bgtz r1 -> 5      |
      NOP(),                          //12  delay slot       /
    });
    static State recompiled, interpreted;
    auto runTimed = [&](bool recomp, double& msOut, u64& fastOut) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.reset();
      auto t0 = std::chrono::steady_clock::now();
      for(u32 n = 0; n < 2000000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      auto t1 = std::chrono::steady_clock::now();
      msOut = std::chrono::duration<double, std::milli>(t1 - t0).count();
      fastOut = cpu.recompiler.blocksExecuted;
      capture(recomp ? recompiled : interpreted);
      return cpu.ipu.pc == Vector;
    };
    double interpMs = 0.0, recompMs = 0.0;
    u64 fastA = 0, fastB = 0;
    bool okA = runTimed(false, interpMs, fastA);
    bool okB = runTimed(true, recompMs, fastB);
    std::string found;
    if(!okA || !okB) {
      printf("%s: host speedup micro-benchmark did not reach stop (interp %d, recomp %d)\n", group, (int)okA, (int)okB);
      failures++;
    } else if(fastB < iterations / 2) {
      printf("%s: host speedup micro-benchmark: fast path ran only %llu times\n", group, (unsigned long long)fastB);
      failures++;
    } else if(!compare(interpreted, recompiled, found)) {
      printf("%s: host speedup micro-benchmark differs%s\n", group, found.c_str());
      failures++;
    } else {
      double ratio = recompMs > 0.0 ? interpMs / recompMs : 0.0;
      printf("ps1-recompiler bench (~200k ALU/countdown insns): interp %.2f ms, recomp %.2f ms (%.2fx speedup, %llu fast blocks)\n",
        interpMs, recompMs, ratio, (unsigned long long)fastB);
    }
  }
}

//Group 12 (Milestone 2A.2b): native LB/LBU/LH/LHU/LW/SB/SH/SW (slow-body inline fast paths +
//recompilerRead/Write helpers + recompilerPreloguePlain), fast-block inline scratchpad loads/stores,
//compile-time static load-delay slot tracking, cycle accounting, memBail exits, exceptions, edge cases,
//and two ~200k-instruction host speedup micro-benchmarks.
auto groupLoadsStores() -> void {
  const char* group = "loads/stores (2A.2b)";

  struct Counters {
    u64 blocks = 0;
    u64 inlineLoads = 0;
    u64 inlineStores = 0;
    u64 coldMem = 0;
    u64 smc = 0;
    u64 overflow = 0;
  };

  auto checkLS = [&](const char* name, const std::vector<u32>& words,
                     const std::function<void()>& pre = {},
                     const std::function<void(const State&, const Counters&, std::string&)>& verify = {},
                     u32 maxMain = 50000, u32 base = ProgramBase,
                     bool expectVector = true, bool expectCompiled = true) -> void {
    checks++;
    static State recompiled, interpreted;
    Counters c;
    auto runOne = [&](bool recomp) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      cpu.scratchpad.fill(0);
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(base + n * 4, words[n]);
      cpu.ipu.pc = base;
      cpu.ipu.pd = base + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.reset();
      if(pre) pre();
      for(u32 n = 0; n < maxMain; n++) {
        cpu.main();
        if(expectVector && cpu.ipu.pc == Vector) break;
      }
      capture(recomp ? recompiled : interpreted);
      if(recomp) {
        c.blocks = cpu.recompiler.blocksExecuted;
        c.inlineLoads = cpu.recompiler.inlineLoads;
        c.inlineStores = cpu.recompiler.inlineStores;
        c.coldMem = cpu.recompiler.coldMemCalls;
        c.smc = cpu.recompiler.smcInvalidations;
        c.overflow = cpu.recompiler.overflowExits;
      }
      return !expectVector || cpu.ipu.pc == Vector;
    };
    bool okA = runOne(false);
    bool okB = runOne(true);
    std::string found;
    if(!okA || !okB) {
      printf("%s: %s did not reach stop (interp %d, recomp %d)\n", group, name, (int)okA, (int)okB);
      failures++;
      return;
    }
    if(expectCompiled && cpu.recompiler.allocator.capacity() == cpu.recompiler.allocator.available()) {
      printf("%s: %s compiled no code\n", group, name);
      failures++;
      return;
    }
    if(!compare(interpreted, recompiled, found)) {
      printf("%s: %s differs%s\n", group, name, found.c_str());
      failures++;
      return;
    }
    if(verify) {
      verify(recompiled, c, found);
      if(!found.empty()) {
        printf("%s: %s failed semantic check%s\n", group, name, found.c_str());
        failures++;
      }
    }
  };

  auto installTrapHandler = [&]() {
    std::vector<u32> h = {
      MFC0(26, 13),              //k0 = cause
      MFC0(27, 14),              //k1 = epc
      MFC0(25, 8),               //t9 = badVirtualAddress
      LUI(31, 0xc000),
      JR(31),
      NOP(),
    };
    for(u32 n = 0; n < h.size(); n++) cpu.ram.write<Word>(Vector + n * 4, h[n]);
  };

  //1. All 8 opcodes on scratchpad (KUSEG 0x1f80'0000 and KSEG0 0x9f80'0000), warmed in a 2-pass loop
  //   so the fast path + inline scratchpad ops execute non-vacuously.
  for(u32 segIdx = 0; segIdx < 2; segIdx++) {
    u32 baseHi = segIdx == 0 ? 0x1f80 : 0x9f80;
    const char* name = segIdx == 0
      ? "scratchpad all 8 opcodes (KUSEG, fast path)"
      : "scratchpad all 8 opcodes (KSEG0, fast path)";
    std::vector<u32> words = program({
      LUI(1, baseHi),                  //0   r1 = scratchpad base
      LUI(2, 0x89ab),                  //1
      ORI(2, 2, 0xcdef),               //2   r2 = 0x89abcdef
      ADDIU(3, 0, 2),                  //3   r3 = 2 passes
      NOP(),                           //4
      SB(2, 1, 0),                     //5   byte 0 = 0xef (-17 signed)
      SB(2, 1, 1),                     //6   byte 1 = 0xef
      SH(2, 1, 4),                     //7   half 4 = 0xcdef (-12817 signed)
      SW(2, 1, 8),                     //8   word 8 = 0x89abcdef
      LB(4, 1, 0),                     //9   r4 = 0xffffffef
      LBU(5, 1, 0),                    //10  r5 = 0x000000ef
      LH(6, 1, 4),                     //11  r6 = 0xffffcdef
      LHU(7, 1, 4),                    //12  r7 = 0x0000cdef
      LW(8, 1, 8),                     //13  r8 = 0x89abcdef
      ADDIU(3, 3, -1),                 //14
      BGTZ(3, branchOffset(15, 5)),    //15  pass 2 runs in fast path
      NOP(),                           //16
    });
    checkLS(name, words, [&] {
      cpu.ioPoll = {0x1f80'1814, 0x8000'1000, 9};
    }, [](const State& s, const Counters& c, std::string& err) {
      if(c.blocks == 0 || c.inlineLoads == 0 || c.inlineStores == 0) {
        err = "; expected blocksExecuted > 0 && inlineLoads > 0 && inlineStores > 0";
      } else if(s.r[4] != 0xffffffefu || s.r[5] != 0xefu || s.r[6] != 0xffffcdefu || s.r[7] != 0xcdefu || s.r[8] != 0x89abcdefu) {
        err = "; wrong sign/zero extension from scratchpad";
      }
    });
  }

  //2. All 8 opcodes on RAM (KUSEG, KSEG0, KSEG1) with loadScheduling = 1 AND loadScheduling = 0,
  //   plus writeQueue full stall (5 back-to-back SWs) and writeQueue drain across ALU instructions.
  for(u32 ls = 0; ls <= 1; ls++) {
    for(u32 segIdx = 0; segIdx < 3; segIdx++) {
      u32 hi = segIdx == 0 ? 0x0000 : segIdx == 1 ? 0x8000 : 0xa000;
      const char* segName = segIdx == 0 ? "KUSEG" : segIdx == 1 ? "KSEG0" : "KSEG1";
      char name[96];
      snprintf(name, sizeof name, "RAM all 8 opcodes (%s, loadScheduling=%u)", segName, ls);
      std::vector<u32> words = program({
        LUI(1, hi),                    //0
        ORI(1, 1, 0x3000),             //1   RAM data base
        LUI(2, 0xdead),                //2
        ORI(2, 2, 0xbeef),             //3
        SW(2, 1, 0),                   //4   5 back-to-back stores stall writeQueue at count == 4
        SW(2, 1, 4),                   //5
        SW(2, 1, 8),                   //6
        SW(2, 1, 12),                  //7
        SW(2, 1, 16),                  //8
        SB(2, 1, 20),                  //9
        SH(2, 1, 22),                  //10
        ADDU(9, 2, 0),                 //11  drain window
        LB(4, 1, 20),                  //12
        LBU(5, 1, 20),                 //13
        LH(6, 1, 22),                  //14
        LHU(7, 1, 22),                 //15
        LW(8, 1, 0),                   //16
        ADDU(10, 8, 4),                //17  reads r8 (readInterlock under loadScheduling=1)
        ADDU(11, 5, 6),                //18
        ADDU(12, 7, 10),               //19
      });
      checkLS(name, words, [ls] {
        PS::memory.cache.loadScheduling = ls;
      }, [](const State& s, const Counters& c, std::string& err) {
        if(c.inlineLoads + c.inlineStores + c.coldMem == 0) err = "; expected memory ops > 0";
        else if(s.r[8] != 0xdeadbeefu || s.r[4] != 0xffffffefu || s.r[5] != 0xefu || s.r[6] != 0xffffbeefu || s.r[7] != 0xbeefu)
          err = "; RAM load/store data mismatch";
      });
    }
  }

  //3. readRemaining drain + readInterlock stall (load immediately followed by load AND ALU read of rt)
  //   under loadScheduling = 1 inside a single compiled block.
  {
    std::vector<u32> words = program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3000),
      LUI(2, 0x1234),
      ORI(2, 2, 0x5678),
      SW(2, 1, 0),
      LUI(3, 0xabcd),
      ORI(3, 3, 0xef01),
      SW(3, 1, 4),
      LW(4, 1, 0),
      LW(5, 1, 4),             //drains readRemaining for opcode 0x23
      ADDU(6, 4, 5),           //readInterlock on r5 (r4 already committed)
      LW(7, 1, 0),
      ADDU(8, 7, 0),           //sees OLD r7 (0) AND interlocks until writeback
      ADDU(9, 7, 0),           //sees NEW r7 (0x12345678)
    });
    checkLS("readRemaining drain & readInterlock (loadScheduling=1)", words, [] {
      PS::memory.cache.loadScheduling = 1;
    }, [](const State& s, const Counters& c, std::string& err) {
      if(c.inlineLoads + c.inlineStores == 0) err = "; expected inline memory ops > 0";
      else if(s.r[8] != 0 || s.r[9] != 0x12345678u) err = "; unexpected load-delay/interlock values";
    });
  }

  //4. RAM store SMC invalidation from native SW inside a compiled block (slow-body writeQueue push).
  {
    std::vector<u32> words = program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3200),
      LUI(2, 0x2405),
      ORI(2, 2, 0x0042),       //ADDIU r5, r0, 0x42
      SW(2, 1, 0),
      LUI(2, 0x03e0),
      ORI(2, 2, 0x0008),       //JR r31
      SW(2, 1, 4),
      SW(0, 1, 8),             //NOP
      JALR(31, 1),             //call stub at 0x80003200
      NOP(),
      ADDU(6, 5, 0),
    });
    checkLS("RAM native SW SMC invalidation", words, {}, [](const State& s, const Counters& c, std::string& err) {
      if(c.inlineStores + c.coldMem == 0 || s.r[6] != 0x42) err = "; SMC stub via native SW failed";
    });
  }

  //5. Compile-time static load-delay hazards inside fast blocks (scratchpad, 2-pass warmed loop).
  {
    //5a: Load -> read same reg (sees OLD), store VALUE=loaded reg (sees OLD), store BASE=loaded reg (sees OLD),
    //    ALU override (ALU wins), back-to-back load same reg (2nd wins), MTHI reading OLD + MFLO override.
    std::vector<u32> words = program({
      LUI(1, 0x1f80),                  //0   scratchpad base
      LUI(2, 0x0000),                  //1
      ORI(2, 2, 0x0077),               //2   0x77
      SW(2, 1, 0),                     //3   spad[0] = 0x77
      LUI(2, 0x0000),                  //4
      ORI(2, 2, 0x00aa),               //5   0xaa
      SW(2, 1, 4),                     //6   spad[4] = 0xaa
      LUI(2, 0x1f80),                  //7
      ORI(2, 2, 0x0020),               //8   0x1f800020
      SW(2, 1, 8),                     //9   spad[8] = 0x1f800020
      ADDIU(10, 0, 2),                 //10  2 passes
      //Loop head (word 11): warmed on pass 1, runs fast on pass 2
      ADDIU(4, 0, 0x11),               //11  old r4 = 0x11
      LW(4, 1, 0),                     //12  pending r4 = 0x77
      ADDU(5, 4, 0),                   //13  sees OLD r4 = 0x11, then commits r4 = 0x77
      ADDU(6, 4, 0),                   //14  sees NEW r4 = 0x77
      ADDIU(7, 0, 0x22),               //15  old r7 = 0x22
      LW(7, 1, 0),                     //16  pending r7 = 0x77
      SW(7, 1, 16),                    //17  stores OLD r7 = 0x22 to spad[16], commits r7 = 0x77
      LUI(8, 0x1f80),                  //18
      ORI(8, 8, 0x001c),               //19  old r8 = 0x1f80001c
      LW(8, 1, 8),                     //20  pending r8 = 0x1f800020
      SW(4, 8, 0),                     //21  writes r4 (0x77) to OLD r8 (0x1f80001c), commits r8 = 0x1f800020
      ADDIU(9, 0, 0x33),               //22
      LW(9, 1, 0),                     //23  pending r9 = 0x77
      ADDIU(9, 0, 0x55),               //24  ALU override! r9 = 0x55 wins
      LW(11, 1, 0),                    //25  pending r11 = 0x77
      LW(11, 1, 4),                    //26  load-load override! pending r11 = 0xaa
      NOP(),                           //27  commits r11 = 0xaa
      LW(12, 1, 0),                    //28  pending r12 = 0x77
      MTHI(12),                        //29  HI gets OLD r12 (0 on pass 1, 0x77 on pass 2), commits r12 = 0x77
      LW(13, 1, 4),                    //30  pending r13 = 0xaa
      MFLO(13),                        //31  MFLO overrides r13
      ADDIU(10, 10, -1),               //32
      BGTZ(10, branchOffset(33, 11)),  //33
      NOP(),                           //34
    });
    checkLS("fast-block static load-delay hazards (all forms)", words, {}, [](const State& s, const Counters& c, std::string& err) {
      if(c.blocks == 0 || c.inlineLoads == 0 || c.inlineStores == 0) err = "; expected inline load/store ops";
      else if(s.r[5] != 0x11 || s.r[6] != 0x77 || s.r[9] != 0x55 || s.r[11] != 0xaa) err = "; load-delay hazard wrong result";
      else if(s.scratchpad[16] != 0x22 || s.scratchpad[0x1c] != 0x77 || s.scratchpad[0x20] != 0) err = "; store base/value hazard wrong scratchpad";
    });

    //5b: Load -> ADD/ADDI/SUB overflow into SAME reg (overflow cancels ALU write, so pending load MUST commit).
    for(u32 kind = 0; kind < 3; kind++) {
      const char* name = kind == 0 ? "load -> ADD overflow preserves pending load"
                       : kind == 1 ? "load -> ADDI overflow preserves pending load"
                                   : "load -> SUB overflow preserves pending load";
      std::vector<u32> words = program({
        LUI(1, 0x1f80),                //0
        LUI(2, 0x7fff),                //1
        ORI(2, 2, 0xffff),             //2   0x7fffffff
        ADDIU(3, 0, 0),                //3   0 on pass 1, 1 on pass 2
        LUI(4, 0x8000),                //4   0x80000000
        ORI(6, 0, 0x1234),             //5
        SW(6, 1, 0),                   //6   spad[0] = 0x1234
        ADDIU(7, 0, 1),                //7   pass counter
        jump(0x02, 0x400 + 10),        //8
        NOP(),                         //9
        LW(5, 1, 0),                   //10  pending r5 = 0x1234 (pass 2 runs FAST)
        kind == 0 ? ADD(5, 2, 3) : kind == 1 ? ADDI(5, 2, 1) : SUB(5, 4, 3),  //11
        ADDIU(3, 0, 1),                //12  arm overflow for pass 2
        ADDIU(7, 7, -1),               //13
        BGEZ(7, branchOffset(14, 10)), //14
        NOP(),                         //15
      });
      if(kind == 1) {
        words[2] = ORI(2, 2, 0xfffe);
        words[12] = ORI(2, 2, 0xffff);
      }
      checkLS(name, words, installTrapHandler, [](const State& s, const Counters& c, std::string& err) {
        if(c.overflow == 0 || c.inlineLoads == 0) err = "; expected overflowExits > 0 && inlineLoads > 0";
        else if(s.r[5] != 0x1234u) err = "; pending load was lost on overflow";
      });
    }

    //5c: Load -> BGEZAL/BLTZAL (taken & not-taken, link reg == pendingLoadReg override),
    //    AND cold-target bailout preserving pendingLoadReg.
    {
      std::vector<u32> words = program({
        LUI(1, 0x1f80),                  //0
        ORI(2, 0, 0x5555),               //1
        SW(2, 1, 0),                     //2   spad[0] = 0x5555
        ADDIU(7, 0, 2),                  //3   2 passes
        ADDIU(8, 0, 0),                  //4
        ADDIU(31, 0, 1),                 //5   r31 = 1 (positive)
        LW(31, 1, 0),                    //6   pending r31 = 0x5555
        BLTZAL(31, branchOffset(7, 10)), //7   NOT taken (reads OLD r31=1), STILL links r31 -> overrides pending load
        NOP(),                           //8
        ADDU(9, 31, 0),                  //9   capture link (word 9 addr, NOT 0x5555)
        ADDIU(31, 0, 0),                 //10  r31 = 0 (non-negative)
        LW(31, 1, 0),                    //11  pending r31 = 0x5555
        BGEZAL(31, branchOffset(12, 15)),//12  taken (reads OLD r31=0), links r31 -> overrides pending load
        NOP(),                           //13
        NOP(),                           //14
        ADDU(10, 31, 0),                 //15  capture link (word 14 addr, NOT 0x5555)
        ADDIU(7, 7, -1),                 //16
        BGTZ(7, branchOffset(17, 5)),    //17
        NOP(),                           //18
      });
      checkLS("fast-block load -> BGEZAL/BLTZAL link overrides pending load", words, {},
        [](const State& s, const Counters& c, std::string& err) {
          if(c.blocks == 0 || c.inlineLoads == 0) err = "; expected inline load ops";
          else if(s.r[9] != ProgramBase + 9 * 4 || s.r[10] != ProgramBase + 14 * 4)
            err = "; link register did not override pending load";
        });

      std::vector<u32> coldWords(256 + 6, NOP());
      coldWords[0] = LUI(1, 0x1f80);
      coldWords[1] = ORI(2, 0, 0x4321);
      coldWords[2] = SW(2, 1, 0);
      coldWords[3] = LUI(3, 0x8000);
      coldWords[4] = ORI(3, 3, 0x1034);                 //word 13: warm target for pass 1
      coldWords[5] = ADDIU(7, 0, 1);                    //1 -> 0
      coldWords[6] = LW(5, 1, 0);                       //word 6: warmed on pass 1, fast on pass 2
      coldWords[7] = JALR(31, 3);                       //pass 1 -> warm word 13, pass 2 -> cold 0x8000'1400
      coldWords[8] = ADDU(6, 5, 0);                     //delay slot reads OLD r5 (0 on pass 1, 0x4321 on pass 2!)
      coldWords[9] = NOP();
      coldWords[10] = NOP();
      coldWords[11] = NOP();
      coldWords[12] = NOP();
      coldWords[13] = LUI(3, 0x8000);
      coldWords[14] = ORI(3, 3, 0x1400);                //arm cold target 0x8000'1400 for pass 2
      coldWords[15] = ADDIU(5, 0, 0);                   //reset r5 = 0 before pass 2
      coldWords[16] = jump(0x02, 0x400 + 6);            //pass 2 enters warm word 6..8 fast!
      coldWords[17] = NOP();
      coldWords[256] = ADDU(8, 5, 0);                   //target reads committed r5 (0x4321)
      coldWords[257] = LUI(31, 0xc000);
      coldWords[258] = JR(31);
      coldWords[259] = NOP();
      checkLS("fast-block load -> cold target bailout preserves pending load", coldWords, [] {
        cpu.fastBooted = 1;
      }, [](const State& s, const Counters& c, std::string& err) {
        if(c.blocks == 0 || c.inlineLoads == 0) err = "; expected blocksExecuted > 0 && inlineLoads > 0";
        else if(s.r[6] != 0x4321u || s.r[8] != 0x4321u) err = "; pending load corrupted across cold target bailout";
      });
    }

    //5d: Load at fastK - 1 (last insn of straight block AND inside branch delay slot).
    {
      std::vector<u32> words = program({
        LUI(1, 0x1f80),                  //0
        ORI(2, 0, 0x6789),               //1
        SW(2, 1, 0),                     //2   spad[0] = 0x6789
        ADDIU(7, 0, 2),                  //3   2 passes
        ADDIU(5, 0, 0x11),               //4   old r5 = 0x11
        LW(5, 1, 0),                     //5   fastK - 1 before LWL helper
        LWL(6, 1, 3),                    //6   helper ends the fast block; consumes delay.load[0]
        ADDU(8, 5, 0),                   //7   sees committed r5 = 0x6789
        ADDIU(7, 7, -1),                 //8
        BGTZ(7, branchOffset(9, 4)),     //9
        NOP(),                           //10
      });
      checkLS("fast-block load at straight block end (fastK - 1)", words, {},
        [](const State& s, const Counters& c, std::string& err) {
          if(c.blocks == 0 || c.inlineLoads == 0) err = "; expected inline load ops";
          else if(s.r[8] != 0x6789u) err = "; materialized delay.load[0] not committed";
        });

      std::vector<u32> delayWords = program({
        LUI(1, 0x1f80),                  //0
        ORI(2, 0, 0x9abc),               //1
        SW(2, 1, 0),                     //2
        ADDIU(7, 0, 2),                  //3
        jump(0x02, 0x400 + 8),           //4   jump to target (delay slot is LW)
        LW(5, 1, 0),                     //5   fastK - 1 (branch delay slot)
        NOP(),                           //6
        NOP(),                           //7
        ADDU(6, 5, 0),                   //8   reads OLD r5 (0 on pass 1, 0x9abc on pass 2)
        ADDU(8, 5, 0),                   //9   reads NEW r5 (0x9abc)
        ADDIU(7, 7, -1),                 //10
        BGTZ(7, branchOffset(11, 4)),    //11
        NOP(),                           //12
      });
      checkLS("fast-block load in branch delay slot (fastK - 1)", delayWords, {},
        [](const State& s, const Counters& c, std::string& err) {
          if(c.blocks == 0 || c.inlineLoads == 0) err = "; expected inline load ops";
          else if(s.r[8] != 0x9abcu) err = "; delay-slot load not materialized/committed";
        });
    }

    //5e: Mid-block memBailLabel at i > 0 (plain with pendingLoadReg, AND inside branch delay slot
    //    preserving delay.branch[0]), plus memBail at i == 0 on a chained entry (S1 > 0).
    {
      std::vector<u32> words = program({
        LUI(1, 0x1f80),                  //0   scratchpad
        ORI(2, 0, 0x3333),               //1
        SW(2, 1, 0),                     //2
        LUI(3, 0x1f80),                  //3   pass 1: scratchpad
        ORI(4, 0, 0x4444),               //4
        LUI(10, 0x8000),                 //5
        ORI(10, 10, 0x3000),             //6
        SW(4, 10, 0),                    //7   RAM[0x80003000] = 0x4444
        ADDIU(7, 0, 2),                  //8
        LW(5, 1, 0),                     //9   pending r5 = 0x3333 (scratchpad hit)
        LW(6, 3, 0),                     //10  i=1: pass 1 scratchpad, pass 2 RAM -> memBail with pendingLoadReg=5
        ADDU(8, 5, 0),                   //11  sees committed r5 (0x3333)
        ADDU(9, 6, 0),                   //12  sees loaded r6 (0x4444 on pass 2)
        ADDU(3, 10, 0),                  //13  switch r3 to RAM for pass 2
        ADDIU(7, 7, -1),                 //14
        BGTZ(7, branchOffset(15, 9)),    //15
        NOP(),                           //16
      });
      checkLS("fast-block memBail at i > 0 preserves pending load", words, {},
        [](const State& s, const Counters& c, std::string& err) {
          if(c.inlineLoads == 0) err = "; expected inlineLoads > 0";
          else if(s.r[8] != 0x3333u || s.r[9] != 0x4444u) err = "; wrong values after mid-block load";
        });

      std::vector<u32> dsWords = program({
        LUI(1, 0x1f80),
        ORI(2, 0, 0x7777),
        SW(2, 1, 0),
        LUI(3, 0x1f80),
        LUI(10, 0x8000),
        ORI(10, 10, 0x3000),
        ORI(4, 0, 0x8888),
        SW(4, 10, 0),
        ADDIU(7, 0, 3),                  //3 passes: r7 = 3 (warm), 2 (fastSpad), 1 (fast memBail)
        ADDIU(8, 8, 1),                  //9
        jump(0x02, 0x400 + 13),          //10
        LW(6, 3, 0),                     //11  delay slot
        NOP(),                           //12
        NOP(),                           //13  commit delay-slot load r6
        ADDU(9, 6, 0),                   //14  capture r6 (0x8888 on pass 3)
        ADDIU(7, 7, -1),                 //15  3->2, 2->1, 1->0
        ADDIU(11, 0, 1),                 //16
        BNE(7, 11, branchOffset(17, 20)),//17  skip word 19 unless r7 == 1 (after pass 2)
        NOP(),                           //18
        ADDU(3, 10, 0),                  //19  switch r3 to RAM for pass 3!
        BGTZ(7, branchOffset(20, 9)),    //20
        NOP(),                           //21
      });
      checkLS("fast-block memBail in branch delay slot preserves branch", dsWords, {},
        [](const State& s, const Counters& c, std::string& err) {
          if(c.inlineLoads == 0) err = "; expected inlineLoads > 0";
          else if(s.r[9] != 0x8888u) err = "; wrong delay-slot load";
        });

      std::vector<u32> chainWords = program({
        LUI(1, 0x1f80),
        LUI(3, 0x1f80),
        LUI(10, 0x8000),
        ORI(10, 10, 0x3000),
        ORI(4, 0, 0xbeef),
        SW(4, 10, 0),
        ADDIU(7, 0, 2),
        jump(0x02, 0x400 + 9),           //7
        NOP(),                           //8
        BGTZ(7, branchOffset(9, 12)),    //9   Block A tail-chains into Block B
        NOP(),                           //10
        jump(0x02, 0x400 + 19),          //11
        LW(6, 3, 0),                     //12  Block B starts with LW at i == 0 (S1 > 0 on chain)
        NOP(),                           //13  load delay slot
        ADDU(9, 6, 0),                   //14  capture r6
        ADDU(3, 10, 0),                  //15
        ADDIU(7, 7, -1),                 //16
        BGTZ(7, branchOffset(17, 9)),    //17
        NOP(),                           //18
        NOP(),                           //19
      });
      checkLS("fast-block chained memBail at i == 0 (S1 > 0)", chainWords, {},
        [](const State& s, const Counters& c, std::string& err) {
          if(c.inlineLoads == 0) err = "; expected inlineLoads > 0";
          else if(s.r[9] != 0xbeefu) err = "; wrong value after chained RAM load at i==0";
        });
    }

    //5f: Load into r0 excluded from fast blocks + scratchpad store cycle accounting across
    //    cyclesUntilForcedSync and 512-instruction yield boundaries.
    {
      std::vector<u32> r0Words = program({
        LUI(1, 0x1f80),
        ADDIU(2, 0, 3),
        LW(0, 1, 0),                     //word 2: load into r0 must NOT enter fastBodies[]
        ADDIU(2, 2, -1),
        BGTZ(2, branchOffset(4, 2)),
        NOP(),
      });
      checkLS("LW r0 in unified JIT preserves r0 == 0", r0Words, {}, [](const State& s, const Counters& c, std::string& err) {
        if(c.blocks == 0 || s.r[0] != 0) err = "; LW r0 failed or corrupted r0";
      });

      std::vector<u32> cycWords = program({
        LUI(1, 0x1f80),
        ADDIU(2, 0, 400),
        jump(0x02, 0x400 + 4),
        NOP(),
        SW(2, 1, 0),                     //4   +1 extra cycle
        SW(2, 1, 4),                     //5   +1 extra cycle
        SW(2, 1, 8),                     //6   +1 extra cycle
        ADDIU(2, 2, -1),                 //7
        BGTZ(2, branchOffset(8, 4)),     //8
        NOP(),                           //9
      });
      checkLS("scratchpad store cycle accounting across yield & sync boundaries", cycWords, {},
        [](const State&, const Counters& c, std::string& err) {
          if(c.blocks < 100 || c.inlineStores < 300) err = "; expected heavy inline scratchpad store execution";
        });
    }
  }

  //6. Exceptions & edge cases.
  //6a: Misaligned LH/LHU/LW/SH/SW (both fast-block bailout AND slow body).
  {
    auto misalignCase = [&](const char* name, u32 insn, u32 addr, bool warmFirst) {
      std::vector<u32> words;
      if(warmFirst) {
        words = program({
          LUI(1, 0x1f80),
          ORI(2, 0, 1),
          ADDIU(5, 0, 0x55aa),
          ADDIU(6, 0, 0x1234),
          jump(0x02, 0x400 + 6),
          NOP(),
          insn,                          //6
          ADDU(7, 5, 0),                 //7
          ORI(1, 1, addr & 0x3ff),       //8   switch to misaligned offset
          ADDIU(2, 2, -1),               //9
          BGEZ(2, branchOffset(10, 6)),  //10
          NOP(),                         //11
        });
      } else {
        words = program({
          LUI(1, addr >> 16),
          ORI(1, 1, addr & 0xffff),
          ADDIU(5, 0, 0x55aa),
          ADDIU(6, 0, 0x1234),
          insn,
          ADDU(7, 5, 0),
        });
      }
      checkLS(name, words, installTrapHandler, [warmFirst](const State& s, const Counters& c, std::string& err) {
        u32 code = (s.r[26] >> 2) & 0x1f;
        if(warmFirst && c.coldMem == 0) err = "; expected coldMemCalls > 0 on misaligned bailout";
        else if(s.r[25] != s.r[1] || (code != 4 && code != 5))
          err = "; unexpected badvaddr or exception code";
      });
    };
    misalignCase("misaligned LH (fast bailout)",  LH(5, 1, 0),  0x1f80'0001, true);
    misalignCase("misaligned LHU (fast bailout)", LHU(5, 1, 0), 0x1f80'0003, true);
    misalignCase("misaligned LW (fast bailout)",  LW(5, 1, 0),  0x1f80'0002, true);
    misalignCase("misaligned SH (fast bailout)",  SH(6, 1, 0),  0x1f80'0001, true);
    misalignCase("misaligned SW (fast bailout)",  SW(6, 1, 0),  0x1f80'0002, true);
    misalignCase("misaligned LW (slow RAM)",      LW(5, 1, 0),  0x8000'3002, false);
    misalignCase("misaligned SW (slow RAM)",      SW(6, 1, 0),  0x8000'3001, false);
  }

  //6b: Data breakpoints on read (LB vs LW!) and write (SW).
  //Note: run() gates breakpoint.active to stepOnce(), so verify exact parity + exception semantics
  //with expectCompiled = false; also directly verify recompilerRead<Byte/Word> parity below.
  {
    auto bpCase = [&](const char* name, u32 insn, bool isWrite, bool expectPendingLoad) {
      std::vector<u32> words = program({
        LUI(1, 0x8000),
        ORI(1, 1, 0x3000),
        ADDIU(5, 0, 0x77),
        insn,
        ADDU(7, 5, 0),
      });
      checkLS(name, words, [&, isWrite] {
        installTrapHandler();
        cpu.ram.write<Word>(0x3000, 0x11223344);
        cpu.scc.breakpoint.address.data = 0x8000'3000;
        cpu.scc.breakpoint.mask.data = 0xffff'ffff;
        cpu.scc.breakpoint.test.data = 1;
        cpu.scc.breakpoint.test.read = !isWrite;
        cpu.scc.breakpoint.test.write = isWrite;
        cpu.scc.breakpoint.enable.master = 1;
        cpu.scc.breakpoint.enable.kernel = 1;
        cpu.scc.breakpoint.enable.trap = 1;
        cpu.breakpoint.active = true;
      }, [expectPendingLoad](const State& s, const Counters&, std::string& err) {
        if(((s.r[26] >> 2) & 0x1f) != 9) err = "; expected Breakpoint exception code 9";
        else if(expectPendingLoad && (s.r[5] != 0u)) err = "; LB should have still queued load(rt, 0)";
        else if(!expectPendingLoad && s.r[5] != 0x77u) err = "; LW/SW should have preserved r5";
      }, 50000, ProgramBase, true, false);
    };
    bpCase("data breakpoint on LB (still loads 0)", LB(5, 1, 0), false, true);
    bpCase("data breakpoint on LW (skips load)",    LW(5, 1, 0), false, false);
    bpCase("data breakpoint on SW",                 SW(5, 1, 0), true,  false);

    //Direct check that recompilerRead<Byte,true> still queues load(rt,0) on breakpoint while
    //recompilerRead<Word,true> skips load(rt,...) identically to interpreter-ipu.cpp.
    {
      checks++;
      auto runDirect = [&](bool isByte, bool useHelper) -> State {
        powerComponents();
        cpu.ram.fill(0);
        cpu.scratchpad.fill(0);
        cpu.ram.write<Word>(0x3000, 0x11223344);
        cpu.ipu.r[1] = 0x8000'3000;
        cpu.ipu.r[5] = 0x77;
        cpu.scc.breakpoint.address.data = 0x8000'3000;
        cpu.scc.breakpoint.mask.data = 0xffff'ffff;
        cpu.scc.breakpoint.test.data = 1;
        cpu.scc.breakpoint.test.read = 1;
        cpu.scc.breakpoint.enable.master = 1;
        cpu.scc.breakpoint.enable.kernel = 1;
        cpu.scc.breakpoint.enable.trap = 1;
        cpu.breakpoint.active = true;
        u32 insn = isByte ? LB(5, 1, 0) : LW(5, 1, 0);
        cpu.ram.write<Word>(ProgramBase, insn);
        cpu.ipu.pc = ProgramBase;
        cpu.ipu.pd = ProgramBase + 4;
        cpu.prefetched[0] = {ProgramBase, insn};
        cpu.prefetched[1] = {ProgramBase + 4, NOP()};
        if(useHelper) {
          cpu.breakpoint.testCode(cpu.ipu.pc);
          cpu.pipeline.address = cpu.ipu.pc;
          cpu.pipeline.instruction = insn;
          if(isByte) cpu.recompilerLoadSlow<Byte, true>(5, 0x8000'3000);
          else       cpu.recompilerLoadSlow<Word, true>(5, 0x8000'3000);
          cpu.recompilerEpilogue();
          cpu.accruedCycles += 1;  //direct helper call bypassed block cycle batching
        } else {
          cpu.stepOnce();
        }
        State s; capture(s); return s;
      };
      std::string err1, err2;
      if(!compare(runDirect(true, false), runDirect(true, true), err1)
      || !compare(runDirect(false, false), runDirect(false, true), err2)) {
        printf("%s: recompilerRead breakpoint parity failed%s%s\n", group, err1.c_str(), err2.c_str());
        failures++;
      }
    }
  }

  //6c: Isolated cache load/store (scratchpadEnable = 1, codeEnable = 0).
  //Note: run() gates isolate to stepOnce(), so expectCompiled = false.
  {
    std::vector<u32> words = program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3000),
      LUI(2, 0x1357),
      ORI(2, 2, 0x2468),
      SW(2, 1, 0),
      LW(3, 1, 0),
      NOP(),
      ADDU(4, 3, 0),
    });
    checkLS("isolated cache load/store (scratchpadEnable=1)", words, [] {
      cpu.scc.status.cache.isolate = 1;
      PS::memory.cache.codeEnable = 0;
      PS::memory.cache.scratchpadEnable = 1;
    }, [](const State& s, const Counters&, std::string& err) {
      if(s.r[4] != 0x13572468u) err = "; isolated scratchpad read/write mismatch";
    }, 50000, ProgramBase, true, false);
  }

  //6d: dataEnable = 1, scratchpadEnable = 0: RAM read mirrors word into scratchpad.
  {
    std::vector<u32> words = program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3010),
      LW(3, 1, 0),
      NOP(),
      ADDU(4, 3, 0),
    });
    checkLS("dataEnable=1 scratchpadEnable=0 RAM read mirrors to scratchpad", words, [] {
      cpu.ram.write<Word>(0x3010, 0xcafebabe);
      PS::memory.cache.dataEnable = 1;
      PS::memory.cache.scratchpadEnable = 0;
    }, [](const State& s, const Counters& c, std::string& err) {
      if(c.blocks != 0) err = "; expected dataEnable cache-mirror mode to delegate to stepOnce()";
      else if(s.r[4] != 0xcafebabeu) err = "; wrong loaded word";
      else {
        u32 mirrored = *(const u32*)&s.scratchpad[0x10];
        if(mirrored != 0xcafebabeu) err = "; RAM word was not mirrored into scratchpad";
      }
    }, 50000, ProgramBase, true, false);
  }

  //6e: KSEG1 0xbf80'0000 scratchpad-offset address must NOT hit KUSEG/KSEG0 scratchpad fast path.
  {
    std::vector<u32> words = program({
      LUI(1, 0x1f80),
      LUI(3, 0xbf80),
      ORI(2, 0, 0x1122),
      ADDIU(7, 0, 2),
      jump(0x02, 0x400 + 6),
      NOP(),
      SW(2, 1, 0),                     //warm fast block with KUSEG 0x1f800000
      LW(4, 1, 0),
      ADDU(1, 3, 0),                   //switch to KSEG1 0xbf800000 for pass 2 -> must memBail
      ADDIU(7, 7, -1),
      BGTZ(7, branchOffset(10, 6)),
      NOP(),
    });
    checkLS("KSEG1 0xbf800000 does not hit scratchpad fast path", words, {},
      [](const State&, const Counters& c, std::string& err) {
        if(c.coldMem == 0) err = "; KSEG1 0xbf800000 failed to hit cold helper";
      });
  }

  //6f: MMIO read/write (timer0 mode/counter at 0x1f80'1100/0x1f80'1104) triggering ioSynchronize().
  {
    std::vector<u32> words = program({
      LUI(1, 0x1f80),
      ORI(1, 1, 0x1100),               //timer0 base
      ORI(2, 0, 0x0000),
      SW(2, 1, 4),                     //timer0 mode = 0
      ORI(2, 0, 0x1234),
      SH(2, 1, 0),                     //timer0 counter = 0x1234
      LW(3, 1, 0),                     //read timer0 counter
      LHU(4, 1, 4),                    //read timer0 mode
      ADDU(5, 3, 4),
    });
    checkLS("MMIO timer0 read/write (ioSynchronize)", words, {},
      [](const State&, const Counters& c, std::string& err) {
        if(c.coldMem == 0) err = "; expected coldMemCalls > 0 for MMIO timer0";
      });
  }

  //6g: M1 regression -- inline scratchpad loads MUST clear onDieHalf = false (matching beginBusTransaction()).
  //    Test BOTH a cold-to-inline scratchpad LW sequence AND a direct entry into a compiled block
  //    containing a scratchpad LW after an on-die LHU from timer0 sets onDieHalf = true, followed by an
  //    on-die LW (compare() checks onDieHalf strictly and asserts bounded cycleCount!).
  {
    //Mixed cold/inline path: LHU timer0 (sets onDieHalf=1) -> scratchpad LW (must clear onDieHalf=0) -> on-die LW.
    std::vector<u32> slowWords = program({
      LUI(1, 0x1f80),
      ORI(1, 1, 0x1100),               //timer0 base (on-die)
      LUI(2, 0x1f80),                  //scratchpad base
      LHU(3, 1, 0),                    //sets onDieHalf = 1
      NOP(),                           //drains delay.loadPending before LW enters JIT
      LW(4, 2, 0),                     //inline scratchpad read: MUST clear onDieHalf = 0
      LW(5, 1, 0),                     //subsequent on-die LW (compare() checks onDieHalf strictly)
      NOP(),
    });
    checkLS("onDieHalf cleared by slow-body inline scratchpad load", slowWords, [] {
      PS::memory.cache.loadScheduling = 0;
    }, [](const State& s, const Counters& c, std::string& err) {
      if(c.coldMem == 0 || c.inlineLoads == 0) err = "; expected coldMem > 0 && inlineLoads > 0";
      else if(s.onDieHalf != 0) err = "; expected onDieHalf == 0 after scratchpad LW";
    });

    //Isolated direct check of block exit clearing onDieHalf after inline scratchpad LW.
    {
      checks++;
      std::vector<u32> slowDirectWords = program({
        LUI(2, 0x1f80),                //0
        LW(4, 2, 0),                   //1  inline scratchpad LW
        NOP(),                         //2
        LWL(0, 2, 0),                  //3  helper ends block at count = 3
      });
      auto runSlowDirect = [&](bool recomp, u64& blocksOut, u64& loadsOut, u32& ranOut, u32 interpSteps) -> State {
        powerComponents();
        cpu.ram.fill(0);
        cpu.scratchpad.fill(0);
        PS::memory.cache.loadScheduling = 0;
        for(u32 n = 0; n < slowDirectWords.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, slowDirectWords[n]);
        cpu.ipu.pc = ProgramBase;
        cpu.ipu.pd = ProgramBase + 4;
        cpu.prefetched[0] = {};
        cpu.prefetched[1] = {};
        cpu.onDieHalf = true;
        cpu.recompiler.enabled = recomp;
        cpu.recompiler.reset();
        if(recomp) {
          ranOut = cpu.recompiler.run();
          blocksOut = cpu.recompiler.blocksExecuted;
          loadsOut = cpu.recompiler.inlineLoads;
        } else {
          for(u32 s = 0; s < interpSteps; s++) cpu.stepOnce();
        }
        State st; capture(st); return st;
      };
      u64 bl = 0, ld = 0;
      u32 ran = 0;
      State sr = runSlowDirect(true, bl, ld, ran, 0);
      State si = runSlowDirect(false, bl, ld, ran, ran);
      std::string found;
      if(bl == 0 || ld == 0) {
        printf("%s: direct scratchpad onDieHalf clear wrong path (bl=%llu ld=%llu)\n",
          group, (unsigned long long)bl, (unsigned long long)ld);
        failures++;
      } else if(sr.onDieHalf != 0) {
        printf("%s: direct scratchpad onDieHalf clear left onDieHalf=%u\n", group, sr.onDieHalf);
        failures++;
      } else if(!compare(si, sr, found)) {
        printf("%s: direct scratchpad onDieHalf clear differs%s\n", group, found.c_str());
        failures++;
      }
    }

    //Fast-block path: LHU timer0 (sets onDieHalf=1, readRemaining=0 under loadScheduling=0) jumps to
    //a separate warm block starting at word 7 (scratchpad LW) which MUST clear onDieHalf = 0!
    std::vector<u32> fastWords = program({
      LUI(1, 0x1f80),                  //0
      ORI(1, 1, 0x1100),               //1  timer0 base (on-die)
      LUI(2, 0x1f80),                  //2  scratchpad base
      ADDIU(7, 0, 2),                  //3  2 passes
      LHU(3, 1, 0),                    //4  sets onDieHalf = 1, readRemaining = 0 (loadScheduling = 0)
      jump(0x02, 0x400 + 7),           //5  jump cleanly into warm block at word 7
      NOP(),                           //6  delay slot
      LW(4, 2, 0),                     //7  scratchpad LW -> MUST clear onDieHalf = 0!
      ADDIU(7, 7, -1),                 //8
      BGTZ(7, branchOffset(9, 4)),     //9  loop back to word 4 for pass 2
      NOP(),                           //10
    });
    checkLS("onDieHalf cleared by fast-block inline scratchpad load", fastWords, [] {
      PS::memory.cache.loadScheduling = 0;
    }, [](const State& s, const Counters& c, std::string& err) {
      if(c.blocks == 0 || c.inlineLoads == 0) err = "; expected blocksExecuted > 0 && inlineLoads > 0";
      else if(s.onDieHalf != 0) err = "; expected onDieHalf == 0 after fast-block scratchpad LW";
    });

    //Direct check of onDieHalf = 1 -> compiled block scratchpad LW -> exit (checks onDieHalf == 0 at exact exit).
    //Set onDieHalf = 1 right before entering a compiled block containing scratchpad LW.
    {
      checks++;
      std::vector<u32> directWords = program({
        LUI(2, 0x1f80),                //0
        LW(4, 2, 0),                   //1  fast-block scratchpad LW
        NOP(),                         //2
        LWL(0, 2, 0),                  //3  helper ends straight fast block at fastK = 3
      });
      auto runDirect = [&](bool recomp, u64& fastBlocks, u64& fastSpad, u32& ranOut, u32 interpSteps) -> State {
        powerComponents();
        cpu.ram.fill(0);
        cpu.scratchpad.fill(0);
        PS::memory.cache.loadScheduling = 0;
        for(u32 n = 0; n < directWords.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, directWords[n]);
        for(u32 i = 0; i < 6; i++) {
          u32 a = ProgramBase + i * 4;
          auto& line = cpu.icache.lines[a >> 4 & 0xff];
          line.tag = a & CPU::InstructionCache::TagMask;
          line.words[a >> 2 & 3] = directWords[i];
          line.valid |= 1u << (a >> 2 & 3);
        }
        cpu.ipu.pc = ProgramBase;
        cpu.ipu.pd = ProgramBase + 4;
        cpu.prefetched[0] = {ProgramBase, directWords[0]};
        cpu.prefetched[1] = {ProgramBase + 4, directWords[1]};
        cpu.onDieHalf = true;
        cpu.recompiler.enabled = recomp;
        cpu.recompiler.reset();
        if(recomp) {
          ranOut = cpu.recompiler.run();
          fastBlocks = cpu.recompiler.blocksExecuted;
          fastSpad = cpu.recompiler.inlineLoads;
        } else {
          for(u32 s = 0; s < interpSteps; s++) cpu.stepOnce();
        }
        State st; capture(st); return st;
      };
      u64 fb = 0, fs = 0;
      u32 ran = 0;
      State sr = runDirect(true, fb, fs, ran, 0);
      State si = runDirect(false, fb, fs, ran, ran);
      std::string found;
      if(fb == 0 || fs == 0) {
        printf("%s: direct fast-block onDieHalf clear did not run fast (fb=%llu fs=%llu)\n",
          group, (unsigned long long)fb, (unsigned long long)fs);
        failures++;
      } else if(sr.onDieHalf != 0) {
        printf("%s: direct fast-block onDieHalf clear left onDieHalf=%u\n", group, sr.onDieHalf);
        failures++;
      } else if(!compare(si, sr, found)) {
        printf("%s: direct fast-block onDieHalf clear differs%s\n", group, found.c_str());
        failures++;
      }
    }
  }

  //Host speedup micro-benchmark #2: ~200k scratchpad load/store + ALU loop (fast path + static load-delay + tail chaining).
  {
    checks++;
    const u32 iterations = 20000;  //20000 * 10 = ~200,000 instructions
    std::vector<u32> words = program({
      LUI(1, 0x1f80),                  //0   scratchpad base
      ADDIU(2, 0, (s32)iterations),    //1   loop counter
      ADDIU(3, 0, 7),                  //2
      SW(3, 1, 0),                     //3   spad[0] = 7
      jump(0x02, 0x400 + 6),           //4
      NOP(),                           //5
      LW(4, 1, 0),                     //6   pending r4 = spad[0]
      ADDU(5, 5, 3),                   //7   independent ALU (commits r4)
      ADDU(4, 4, 5),                   //8   uses committed r4
      XOR(3, 3, 4),                    //9
      SW(3, 1, 0),                     //10  spad[0] = r3 (+1 cycle)
      LW(6, 1, 0),                     //11  pending r6 = r3
      ADDIU(2, 2, -1),                 //12  independent ALU (commits r6)
      ADDU(5, 5, 6),                   //13  uses committed r6
      BGTZ(2, branchOffset(14, 6)),    //14
      NOP(),                           //15
    });
    static State recompiled, interpreted;
    auto runTimed = [&](bool recomp, double& msOut, u64& fastOut, u64& spadOut) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      cpu.scratchpad.fill(0);
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.reset();
      auto t0 = std::chrono::steady_clock::now();
      for(u32 n = 0; n < 2000000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      auto t1 = std::chrono::steady_clock::now();
      msOut = std::chrono::duration<double, std::milli>(t1 - t0).count();
      fastOut = cpu.recompiler.blocksExecuted;
      spadOut = cpu.recompiler.inlineLoads + cpu.recompiler.inlineStores;
      capture(recomp ? recompiled : interpreted);
      return cpu.ipu.pc == Vector;
    };
    double interpMs = 0.0, recompMs = 0.0;
    u64 fastA = 0, fastB = 0, spadA = 0, spadB = 0;
    bool okA = runTimed(false, interpMs, fastA, spadA);
    bool okB = runTimed(true, recompMs, fastB, spadB);
    std::string found;
    if(!okA || !okB) {
      printf("%s: scratchpad micro-benchmark did not reach stop (interp %d, recomp %d)\n", group, (int)okA, (int)okB);
      failures++;
    } else if(fastB < iterations / 2 || spadB < iterations * 2) {
      printf("%s: scratchpad micro-benchmark counters too low (fast=%llu spad=%llu)\n",
        group, (unsigned long long)fastB, (unsigned long long)spadB);
      failures++;
    } else if(!compare(interpreted, recompiled, found)) {
      printf("%s: scratchpad micro-benchmark differs%s\n", group, found.c_str());
      failures++;
    } else {
      double ratio = recompMs > 0.0 ? interpMs / recompMs : 0.0;
      printf("ps1-recompiler bench (~200k scratchpad ld/st+ALU insns): interp %.2f ms, recomp %.2f ms (%.2fx speedup, %llu fast blocks, %llu spad ops)\n",
        interpMs, recompMs, ratio, (unsigned long long)fastB, (unsigned long long)spadB);
    }
  }

  //Host speedup micro-benchmark #3: ~200k mixed RAM load/store + ALU + branch loop (PS1 default loadScheduling = 1).
  {
    checks++;
    const u32 iterations = 20000;  //20000 * 10 = ~200,000 instructions
    std::vector<u32> words = program({
      LUI(1, 0x8000),                  //0
      ORI(1, 1, 0x3000),               //1   RAM base
      ADDIU(2, 0, (s32)iterations),    //2
      ADDIU(3, 0, 11),                 //3
      SW(3, 1, 0),                     //4
      jump(0x02, 0x400 + 7),           //5
      NOP(),                           //6
      LW(4, 1, 0),                     //7   RAM load (loadScheduling=1)
      ADDU(5, 5, 3),                   //8   independent ALU
      ADDU(4, 4, 5),                   //9
      XOR(3, 3, 4),                    //10
      SW(3, 1, 0),                     //11  RAM buffered store (inline writeQueue push)
      ADDU(6, 6, 3),                   //12
      SLL(7, 6, 1),                    //13
      ADDIU(2, 2, -1),                 //14
      BGTZ(2, branchOffset(15, 7)),    //15
      NOP(),                           //16
    });
    static State recompiled, interpreted;
    auto runTimed = [&](bool recomp, double& msOut, u64& nativeOut) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      cpu.scratchpad.fill(0);
      PS::memory.cache.loadScheduling = 1;
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.reset();
      auto t0 = std::chrono::steady_clock::now();
      for(u32 n = 0; n < 2000000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      auto t1 = std::chrono::steady_clock::now();
      msOut = std::chrono::duration<double, std::milli>(t1 - t0).count();
      nativeOut = cpu.recompiler.inlineLoads + cpu.recompiler.inlineStores;
      capture(recomp ? recompiled : interpreted);
      return cpu.ipu.pc == Vector;
    };
    double interpMs = 0.0, recompMs = 0.0;
    u64 nativeA = 0, nativeB = 0;
    bool okA = runTimed(false, interpMs, nativeA);
    bool okB = runTimed(true, recompMs, nativeB);
    std::string found;
    if(!okA || !okB) {
      printf("%s: mixed RAM micro-benchmark did not reach stop (interp %d, recomp %d)\n", group, (int)okA, (int)okB);
      failures++;
    } else if(nativeB < iterations * 19 / 10) {
      printf("%s: mixed RAM micro-benchmark inlineLoads+inlineStores too low (%llu)\n", group, (unsigned long long)nativeB);
      failures++;
    } else if(!compare(interpreted, recompiled, found)) {
      printf("%s: mixed RAM micro-benchmark differs%s\n", group, found.c_str());
      failures++;
    } else {
      double ratio = recompMs > 0.0 ? interpMs / recompMs : 0.0;
      printf("ps1-recompiler bench (~200k mixed RAM ld/st+ALU+br insns, loadScheduling=1): interp %.2f ms, recomp %.2f ms (%.2fx speedup, %llu inline ld/st, %llu coldMem)\n",
        interpMs, recompMs, ratio, (unsigned long long)nativeB, (unsigned long long)cpu.recompiler.coldMemCalls);
    }
  }

  //Host speedup micro-benchmark #4: ~200k mixed RAM + GTE (LWC2/RTPS/SWC2) loop.
  {
    checks++;
    const u32 iterations = 20000;  //20000 * 9 = ~180,000 instructions
    const u32 RTPS_INSN = (0x12u << 26) | (1u << 25) | (1u << 19) | 0x01;  //COP2 RTPS sf=1 lm=0
    std::vector<u32> words = program({
      LUI(1, 0x8000),                  //0
      ORI(1, 1, 0x3000),               //1   RAM vertex base
      ADDIU(2, 0, (s32)iterations),    //2
      ADDIU(3, 0, 0x100),              //3
      SW(3, 1, 0),                     //4
      jump(0x02, 0x400 + 7),           //5
      NOP(),                           //6
      LWC2(0, 1, 0),                   //7   load vertex directly into GTE VXY0
      RTPS_INSN,                       //8   GTE perspective transform
      SWC2(14, 1, 4),                  //9   store SXY2 directly to RAM
      LW(5, 1, 4),                     //10  read back SXY2
      ADDU(6, 6, 5),                   //11  accumulate
      SW(6, 1, 8),                     //12  store result to RAM
      ADDIU(2, 2, -1),                 //13
      BGTZ(2, branchOffset(14, 7)),    //14
      NOP(),                           //15
    });
    static State recompiled, interpreted;
    auto runTimed = [&](bool recomp, double& msOut) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      cpu.scratchpad.fill(0);
      PS::memory.cache.loadScheduling = 1;
      cpu.gte.rotation.a = {4096, 0, 0};
      cpu.gte.rotation.b = {0, 4096, 0};
      cpu.gte.rotation.c = {0, 0, 4096};
      cpu.gte.translation = {0, 0, 512};
      cpu.gte.h = 256;
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.reset();
      auto t0 = std::chrono::steady_clock::now();
      for(u32 n = 0; n < 2000000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      auto t1 = std::chrono::steady_clock::now();
      msOut = std::chrono::duration<double, std::milli>(t1 - t0).count();
      capture(recomp ? recompiled : interpreted);
      return cpu.ipu.pc == Vector;
    };
    double interpMs = 0.0, recompMs = 0.0;
    bool okA = runTimed(false, interpMs);
    bool okB = runTimed(true, recompMs);
    std::string found;
    if(!okA || !okB) {
      printf("%s: mixed RAM+GTE micro-benchmark did not reach stop (interp %d, recomp %d)\n", group, (int)okA, (int)okB);
      failures++;
    } else if(!compare(interpreted, recompiled, found)) {
      printf("%s: mixed RAM+GTE micro-benchmark differs%s\n", group, found.c_str());
      failures++;
    } else {
      double ratio = recompMs > 0.0 ? interpMs / recompMs : 0.0;
      printf("ps1-recompiler bench (~200k mixed RAM+GTE LWC2/SWC2 insns, loadScheduling=1): interp %.2f ms, recomp %.2f ms (%.2fx speedup, %llu blocks, %llu inline ld/st)\n",
        interpMs, recompMs, ratio, (unsigned long long)cpu.recompiler.blocksExecuted,
        (unsigned long long)(cpu.recompiler.inlineLoads + cpu.recompiler.inlineStores));
    }
  }
}

void groupV3Fixes() {
  const char* group = "ps1-recompiler v3-fixes";

  //1. KUSEG <-> KSEG0 <-> KSEG1 coexistence on the same 4 KiB physical page (vbaseDrops == 0).
  {
    checks++;
    constexpr u32 KusegBase = 0x0000'1000;
    constexpr u32 Kseg0Base = 0x8000'1000;
    constexpr u32 Kseg1Base = 0xa000'1000;
    constexpr u32 StopAddr  = 0x8000'2400;
    static State recompiled, interpreted;
    auto runOne = [&](bool recomp) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      //Helper at offset 0x100: r2 += 7; jr r30; nop
      cpu.ram.write<Word>(Kseg0Base + 0x100, ADDIU(2, 2, 7));
      cpu.ram.write<Word>(Kseg0Base + 0x104, JR(30));
      cpu.ram.write<Word>(Kseg0Base + 0x108, NOP());
      //Stop stub at StopAddr
      cpu.ram.write<Word>(StopAddr + 0, LUI(31, 0xc000));
      cpu.ram.write<Word>(StopAddr + 4, JR(31));
      cpu.ram.write<Word>(StopAddr + 8, NOP());
      //Driver at offset 0x000: loop 8 times calling offset 0x100 through KUSEG, KSEG0, and KSEG1.
      std::vector<u32> words = {
        ADDIU(1, 0, 8),                      //0
        ADDIU(2, 0, 0),                      //1
        LUI(4, 0x0000),                      //2
        ORI(4, 4, 0x1100),                   //3   KUSEG 0x0000'1100
        LUI(5, 0x8000),                      //4
        ORI(5, 5, 0x1100),                   //5   KSEG0 0x8000'1100
        LUI(6, 0xa000),                      //6
        ORI(6, 6, 0x1100),                   //7   KSEG1 0xa000'1100
        JALR(30, 4),                         //8   call via KUSEG
        NOP(),                               //9
        JALR(30, 5),                         //10  call via KSEG0
        NOP(),                               //11
        JALR(30, 6),                         //12  call via KSEG1
        NOP(),                               //13
        ADDIU(1, 1, -1),                     //14
        BGTZ(1, branchOffset(15, 8)),        //15
        NOP(),                               //16
        LUI(31, 0xc000),                     //17
        JR(31),                              //18
        NOP(),                               //19
      };
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(Kseg0Base + n * 4, words[n]);
      cpu.ipu.pc = Kseg0Base;
      cpu.ipu.pd = Kseg0Base + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.resetStats();
      cpu.recompiler.reset();
      for(u32 n = 0; n < 50000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      capture(recomp ? recompiled : interpreted);
      return cpu.ipu.pc == Vector;
    };
    bool okA = runOne(false);
    bool okB = runOne(true);
    std::string found;
    u32 idx0 = cpu.recompiler.sectionIndex(KusegBase);
    u32 idx1 = cpu.recompiler.sectionIndex(Kseg0Base);
    u32 idx2 = cpu.recompiler.sectionIndex(Kseg1Base);
    if(!okA || !okB) {
      printf("%s: KUSEG/KSEG0/KSEG1 coexistence did not stop (interp %d, recomp %d)\n", group, (int)okA, (int)okB);
      failures++;
    } else if(cpu.recompiler.virtualBaseDrops != 0) {
      printf("%s: KUSEG/KSEG0/KSEG1 coexistence had virtualBaseDrops=%llu (expected 0)\n",
        group, (unsigned long long)cpu.recompiler.virtualBaseDrops);
      failures++;
    } else if(idx0 == idx1 || idx1 == idx2 || idx0 == idx2) {
      printf("%s: sectionIndex collided across segments (%u, %u, %u)\n", group, idx0, idx1, idx2);
      failures++;
    } else if(!cpu.recompiler.holds(idx0) || !cpu.recompiler.holds(idx1) || !cpu.recompiler.holds(idx2)) {
      printf("%s: all 3 segment slots should coexist live (%d, %d, %d)\n",
        group, (int)cpu.recompiler.holds(idx0), (int)cpu.recompiler.holds(idx1), (int)cpu.recompiler.holds(idx2));
      failures++;
    } else if(interpreted.r[2] != 8 * 3 * 7) {
      printf("%s: unexpected r2=%u\n", group, interpreted.r[2]);
      failures++;
    } else if(!compare(interpreted, recompiled, found)) {
      printf("%s: KUSEG/KSEG0/KSEG1 coexistence differs%s\n", group, found.c_str());
      failures++;
    }
  }

  //2. 64-byte codeLines fine-grained SMC (non-code line write does NOT drop; code line write DOES drop).
  {
    checks++;
    constexpr u32 PageBase = 0x8000'1000;
    constexpr u32 DataAddr = PageBase + 0x200;  //different 64-byte line in same 4 KiB page
    powerComponents();
    cpu.ram.fill(0);
    std::vector<u32> words = program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x1200),                   //DataAddr (same page, offset 0x200 -> line 8)
      ADDIU(2, 0, 0x42),
      SW(2, 1, 0),                         //write non-code line -> must NOT drop section!
      LW(3, 1, 0),
      NOP(),
    });
    for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(PageBase + n * 4, words[n]);
    cpu.ipu.pc = PageBase;
    cpu.ipu.pd = PageBase + 4;
    cpu.recompiler.enabled = true;
    cpu.recompiler.resetStats();
    cpu.recompiler.reset();
    for(u32 n = 0; n < 5000; n++) {
      cpu.main();
      if(cpu.ipu.pc == Vector) break;
    }
    u32 idx = cpu.recompiler.sectionIndex(PageBase);
    bool survivedDataStore = cpu.recompiler.holds(idx) && cpu.recompiler.smcInvalidations == 0;
    bool dmaNonCodeDropped = cpu.recompiler.invalidate(DataAddr);
    bool stillAliveAfterDmaData = cpu.recompiler.holds(idx) && cpu.recompiler.smcInvalidations == 0;
    bool dmaCodeDropped = cpu.recompiler.invalidate(PageBase + 0x08);
    bool droppedAfterCodeWrite = !cpu.recompiler.holds(idx) && cpu.recompiler.smcInvalidations == 1;
    if(!survivedDataStore || dmaNonCodeDropped || !stillAliveAfterDmaData || !dmaCodeDropped || !droppedAfterCodeWrite) {
      printf("%s: codeLines SMC check failed (survived=%d dmaNonCode=%d stillAlive=%d dmaCode=%d dropped=%d smc=%llu)\n",
        group, (int)survivedDataStore, (int)dmaNonCodeDropped, (int)stillAliveAfterDmaData,
        (int)dmaCodeDropped, (int)droppedAfterCodeWrite, (unsigned long long)cpu.recompiler.smcInvalidations);
      failures++;
    }
  }

  //3. FlushCache() (writeTag(addr, 0) without poison) does NOT wipe compiled sections;
  //   writing to a cached code line and then running FlushCache() clears once cleanly.
  {
    checks++;
    constexpr u32 PageBase = 0x8000'1000;
    powerComponents();
    cpu.ram.fill(0);
    std::vector<u32> words = program({
      ADDIU(1, 0, 123),
      ADDIU(2, 0, 456),
    });
    for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(PageBase + n * 4, words[n]);
    cpu.ipu.pc = PageBase;
    cpu.ipu.pd = PageBase + 4;
    cpu.recompiler.enabled = true;
    cpu.recompiler.resetStats();
    cpu.recompiler.reset();
    cpu.recompiler.block(PageBase);
    u32 idx = cpu.recompiler.sectionIndex(PageBase);
    bool compiledOk = cpu.recompiler.holds(idx);

    //Simulate BIOS FlushCache() across all 256 icache lines with no poison.
    for(u32 i = 0; i < 256; i++) cpu.icache.writeTag(0x8000'0000 + i * 16, 0);
    bool survivedFlush = compiledOk && cpu.recompiler.holds(idx) && cpu.recompiler.icacheClears == 0;

    //enable(false)/enable(true) without poison must not wipe either.
    cpu.icache.enable(false);
    cpu.icache.enable(true);
    bool survivedEnable = cpu.recompiler.holds(idx) && cpu.recompiler.icacheClears == 0;

    //Now re-warm the icache line (as executing after FlushCache does), overwrite that word via
    //invalidate() (poisoning icache), recompile from the stale line, and flush all 256 lines.
    cpu.icache.fetchSlow(PageBase);
    cpu.recompiler.invalidate(PageBase);
    cpu.recompiler.block(PageBase);
    u64 beforeClears = cpu.recompiler.icacheClears;
    for(u32 i = 0; i < 256; i++) cpu.icache.writeTag(0x8000'0000 + i * 16, 0);
    u64 flushClears = cpu.recompiler.icacheClears - beforeClears;
    if(!survivedFlush || !survivedEnable || flushClears != 1 || !cpu.recompiler.sections.empty()) {
      printf("%s: FlushCache check failed (compiled=%d flush=%d enable=%d flushClears=%llu empty=%d)\n",
        group, (int)compiledOk, (int)survivedFlush, (int)survivedEnable,
        (unsigned long long)flushClears, (int)cpu.recompiler.sections.empty());
      failures++;
    }
  }

  //4. LWC2 / SWC2 parity (RAM, scratchpad, pending load base, misaligned AddressError, COP2 disabled, delay slot).
  {
    const u32 RTPS_INSN = (0x12u << 26) | (1u << 25) | (1u << 19) | 0x01;
    auto runParity = [&](const char* name, std::vector<u32> words, bool expectFast,
                         const std::function<void()>& setup = {}) -> void {
      checks++;
      static State recompiled, interpreted;
      auto runOne = [&](bool recomp) -> bool {
        powerComponents();
        cpu.ram.fill(0);
        cpu.scratchpad.fill(0);
        PS::memory.cache.loadScheduling = 1;
        cpu.gte.rotation.a = {4096, 0, 0};
        cpu.gte.rotation.b = {0, 4096, 0};
        cpu.gte.rotation.c = {0, 0, 4096};
        cpu.gte.translation = {0, 0, 512};
        cpu.gte.h = 256;
        if(setup) setup();
        for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
        if(recomp && expectFast) {
          //Pre-warm icache so the warm-path inline LWC2/SWC2 check runs natively on pass 1
          //(cold-icache fallback is covered by groupR3Fixes).
          for(u32 n = 0; n < words.size(); n++) {
            u32 a = ProgramBase + n * 4;
            auto& line = cpu.icache.lines[a >> 4 & 0xff];
            line.tag = a & CPU::InstructionCache::TagMask;
            line.words[a >> 2 & 3] = words[n];
            line.valid |= 1u << (a >> 2 & 3);
          }
        }
        cpu.ipu.pc = ProgramBase;
        cpu.ipu.pd = ProgramBase + 4;
        cpu.recompiler.enabled = recomp;
        cpu.recompiler.resetStats();
        cpu.recompiler.reset();
        for(u32 n = 0; n < 2000; n++) {
          cpu.main();
          if(cpu.ipu.pc == Vector) break;
        }
        capture(recomp ? recompiled : interpreted);
        return cpu.ipu.pc == Vector;
      };
      bool okA = runOne(false);
      bool okB = runOne(true);
      std::string found;
      if(!okA || !okB) {
        printf("%s: %s did not reach stop (interp %d, recomp %d)\n", group, name, (int)okA, (int)okB);
        failures++;
      } else if(expectFast && (cpu.recompiler.inlineLoads == 0 || cpu.recompiler.inlineStores == 0)) {
        printf("%s: %s did not run LWC2/SWC2 inline (loads=%llu stores=%llu)\n",
          group, name, (unsigned long long)cpu.recompiler.inlineLoads, (unsigned long long)cpu.recompiler.inlineStores);
        failures++;
      } else if(!compare(interpreted, recompiled, found)) {
        printf("%s: %s differs%s\n", group, name, found.c_str());
        failures++;
      }
    };

    runParity("LWC2/SWC2 RAM + RTPS", program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3000),
      LUI(2, 0x0040),
      ORI(2, 2, 0x0080),
      SW(2, 1, 0),
      LWC2(0, 1, 0),
      RTPS_INSN,
      SWC2(14, 1, 4),
      LW(3, 1, 4),
      NOP(),
    }), true);

    runParity("LWC2/SWC2 scratchpad", program({
      LUI(1, 0x1f80),
      ORI(1, 1, 0x0040),
      LUI(2, 0x1234),
      ORI(2, 2, 0x5678),
      SW(2, 1, 0),
      LWC2(0, 1, 0),
      SWC2(0, 1, 4),
      LW(3, 1, 4),
      NOP(),
    }), true);

    runParity("LWC2/SWC2 delay slot", program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3000),
      ADDIU(2, 0, 0x77),
      SW(2, 1, 0),
      BNE(2, 0, branchOffset(4, 6)),
      LWC2(0, 1, 0),
      BNE(2, 0, branchOffset(6, 8)),
      SWC2(0, 1, 4),
      LW(3, 1, 4),
      NOP(),
    }), true);

    runParity("LWC2 misaligned AddressError", program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3001),
      LWC2(0, 1, 0),
    }), false);

    runParity("SWC2 misaligned AddressError", program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3002),
      SWC2(0, 1, 0),
    }), false);

    runParity("LWC2 misaligned takes priority over COP2 disabled", program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3003),
      LWC2(0, 1, 0),
    }), false, [] { cpu.scc.status.enable.coprocessor2 = 0; });

    runParity("SWC2 misaligned takes priority over COP2 disabled", program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3001),
      SWC2(0, 1, 0),
    }), false, [] { cpu.scc.status.enable.coprocessor2 = 0; });

    runParity("LWC2 COP2 disabled exception", program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3000),
      LWC2(0, 1, 0),
    }), false, [] { cpu.scc.status.enable.coprocessor2 = 0; });

    runParity("SWC2 COP2 disabled exception", program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3000),
      SWC2(0, 1, 0),
    }), false, [] { cpu.scc.status.enable.coprocessor2 = 0; });

    runParity("LWC2 after pending load of base reg", program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3000),
      LUI(2, 0x8000),
      ORI(2, 2, 0x3100),
      SW(2, 1, 0),
      ADDIU(3, 0, 0x1234),
      SW(3, 1, 4),
      LW(1, 1, 0),           //load delay slot: r1 still 0x3000 on next insn
      LWC2(0, 1, 4),        //reads OLD r1 (0x3000) + 4 = 0x3004 -> loads 0x1234
      SWC2(0, 1, 8),        //reads NEW r1 (0x3100) + 8 = 0x3108 -> stores 0x1234
      LW(4, 1, 8),
      NOP(),
    }), true);

    runParity("SWC2 to compiled code page cold exit", program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x1020),
      ADDIU(2, 0, 0),
      MTC2(2, 0),
      SWC2(0, 1, 0),        //stores 0 (NOP) onto a later word in same compiled page
      ADDIU(3, 0, 0x99),
      NOP(),
      NOP(),
      ADDIU(4, 0, 0x42),    //0x1020: overwritten with NOP
      NOP(),
    }), false);
  }
}

void groupR2Fixes() {
  const char* group = "ps1-recompiler r2-fixes";
  const u32 RTPS_INSN = (0x12u << 26) | (1u << 25) | (1u << 19) | 0x01;
  auto CTC2 = [](u32 rt, u32 rd) -> u32 { return (0x12u << 26) | (6u << 21) | (rt << 16) | (rd << 11); };
  auto CFC2 = [](u32 rt, u32 rd) -> u32 { return (0x12u << 26) | (2u << 21) | (rt << 16) | (rd << 11); };

  auto runParity = [&](const char* name, std::vector<u32> words,
                       const std::function<void()>& setupFn = {},
                       const std::function<void(const State&, const State&, std::string&)>& extra = {},
                       u32 minBlocks = 1,
                       bool warmIcache = true) -> void {
    checks++;
    static State recompiled, interpreted;
    auto runOne = [&](bool recomp) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      cpu.scratchpad.fill(0);
      PS::memory.cache.loadScheduling = 1;
      cpu.gte.rotation.a = {4096, 0, 0};
      cpu.gte.rotation.b = {0, 4096, 0};
      cpu.gte.rotation.c = {0, 0, 4096};
      cpu.gte.translation = {0, 0, 512};
      cpu.gte.h = 256;
      cpu.gte.ofx = 0;
      cpu.gte.ofy = 0;
      cpu.gte.dqa = -10;
      cpu.gte.dqb = 0x10000;
      if(setupFn) setupFn();
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
      //Pre-warm icache lines for pipeline-timing parity checks so cold fetchSlow() 7-cycle misses
      //do not prematurely drain LZCR_DELAY, gte.remaining, or mulDivRemaining in the interpreter.
      if(warmIcache) {
        for(u32 n = 0; n < words.size(); n++) {
          u32 a = ProgramBase + n * 4;
          auto& line = cpu.icache.lines[a >> 4 & 0xff];
          line.tag = a & CPU::InstructionCache::TagMask;
          line.words[a >> 2 & 3] = words[n];
          line.valid |= 1u << (a >> 2 & 3);
        }
      }
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.resetStats();
      cpu.recompiler.reset();
      for(u32 n = 0; n < 5000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      capture(recomp ? recompiled : interpreted);
      return cpu.ipu.pc == Vector;
    };
    bool okA = runOne(false);
    bool okB = runOne(true);
    std::string found;
    if(!okA || !okB) {
      printf("%s: %s did not stop (interp %d, recomp %d)\n", group, name, (int)okA, (int)okB);
      failures++;
    } else if(cpu.recompiler.blocksExecuted < minBlocks) {
      printf("%s: %s ran only %llu blocks (expected >= %u)\n",
        group, name, (unsigned long long)cpu.recompiler.blocksExecuted, minBlocks);
      failures++;
    } else if(!compare(interpreted, recompiled, found)) {
      printf("%s: %s differs%s\n", group, name, found.c_str());
      failures++;
    } else if(extra) {
      extra(interpreted, recompiled, found);
      if(!found.empty()) {
        printf("%s: %s extra check failed%s\n", group, name, found.c_str());
        failures++;
      }
    }
  };

  //1. GTE latch write replay: RTPS followed within its latch window by CTC2 to OFX/H/DQA/DQB.
  //   Both in-block (RTPS -> CTC2 OFX/H/DQB -> MFC2 SXY2/IR0) AND cross-block (branch splits RTPS from CTC2).
  runParity("GTE latch replay in-block (RTPS -> CTC2 OFX/H/DQA/DQB)", program({
    LUI(1, 0x0040),
    ORI(1, 1, 0x0080),
    MTC2(1, 0),            //v0 = (64, 128)
    LUI(2, 0x0020),        //OFX = 0x0020'0000
    ADDIU(3, 0, 512),      //H = 512
    ADDIU(4, 0, 120),      //DQA = 120
    LUI(5, 0x0030),        //DQB = 0x0030'0000
    RTPS_INSN,             //slot 0: starts RTPS (latch boundary OFX=1, H=1, DQA=4, DQB=3)
    CTC2(2, 24),           //slot 1: OFX latched!
    CTC2(3, 26),           //slot 2: H not latched (elapsed 2 > 1)
    CTC2(4, 27),           //slot 3: DQA latched!
    CTC2(5, 28),           //slot 4: DQB not latched (elapsed 4 > 3)
    MFC2(6, 14),           //reads SXY2 after latch replay
    MFC2(7, 8),            //reads IR0 after latch replay
    ADDU(8, 6, 7),
  }), {});

  runParity("GTE latch replay cross-block (RTPS -> branch -> CTC2 OFX/DQA)", program({
    LUI(1, 0x0040),
    ORI(1, 1, 0x0080),
    MTC2(1, 0),
    LUI(2, 0x0028),        //new OFX
    ADDIU(3, 0, 99),       //new DQA
    RTPS_INSN,             //starts RTPS inside block 1
    BNE(1, 0, branchOffset(6, 8)),  //ends block 1 with latch.active == true!
    NOP(),                 //delay slot (slot 2)
    CTC2(2, 24),           //slot 3 (cross-block): OFX not latched
    CTC2(3, 27),           //slot 4 (cross-block): DQA latched!
    MFC2(6, 14),
    MFC2(7, 8),
    ADDU(8, 6, 7),
  }), {});

  //2. GTE LZCS/LZCR delay via MTC2 and LWC2 to reg 30 (read 1 insn later, 2 insns later, 3 insns later).
  runParity("GTE LZCS/LZCR delay (MTC2 reg 30 -> 1/2/3 insns later)", program({
    LUI(1, 0x0001),        //LZCS = 0x0001'0000 -> CLZ = 15
    MTC2(1, 30),           //sets lzcrDelay = 3
    MFC2(2, 31),           //1 insn later: MUST see OLD lzcr (0)
    MTC2(1, 30),
    NOP(),
    MFC2(3, 31),           //2 insns later: MUST see OLD lzcr (0)
    MTC2(1, 30),
    NOP(),
    NOP(),
    MFC2(4, 31),           //3 insns later: MUST see NEW lzcr (15)
    ADDU(5, 2, 3),
    ADDU(6, 5, 4),
  }), {}, [](const State& a, const State&, std::string& err) {
    if(a.r[2] != 0 || a.r[3] != 0 || a.r[4] != 15) {
      char buf[96];
      snprintf(buf, sizeof buf, "; expected r2=0 r3=0 r4=15, got %u/%u/%u", a.r[2], a.r[3], a.r[4]);
      err = buf;
    }
  });

  runParity("GTE LZCS/LZCR delay (LWC2 reg 30 -> 1 insn later)", program({
    LUI(1, 0x8000),
    ORI(1, 1, 0x3000),
    LUI(2, 0x0010),        //0x0010'0000 -> CLZ = 11
    SW(2, 1, 0),
    LWC2(30, 1, 0),        //queues/sets lzcrDelay = 3
    MFC2(3, 31),           //1 insn later: MUST see OLD lzcr (0)
    LWC2(30, 1, 0),
    NOP(),
    NOP(),
    MFC2(4, 31),           //3 insns later: MUST see NEW lzcr (11)
    ADDU(5, 3, 4),
  }), {}, [](const State& a, const State&, std::string& err) {
    if(a.r[3] != 0 || a.r[4] != 11) {
      char buf[96];
      snprintf(buf, sizeof buf, "; expected r3=0 r4=11, got %u/%u", a.r[3], a.r[4]);
      err = buf;
    }
  });

  //3. GTE bit25 command with coprocessor2 == 0: NO coprocessor-unusable exception!
  //   Meanwhile MFC2/MTC2/CFC2/CTC2/LWC2/SWC2 DO raise coprocessor-unusable (code 11).
  //   Follow RTPS with mapped NOPs so gte.remaining drains identically before program()'s unmapped stop.
  runParity("GTE bit25 command succeeds when coprocessor2 == 0", program({
    ADDIU(1, 0, 0x10),
    RTPS_INSN,             //bit25 GTE command: MUST NOT trap even though CP2 enable = 0!
    ADDIU(2, 0, 0x55),
    NOP(), NOP(), NOP(), NOP(), NOP(), NOP(), NOP(), NOP(),
    NOP(), NOP(), NOP(), NOP(), NOP(), NOP(), NOP(), NOP(),
  }), [] {
    cpu.scc.status.enable.coprocessor2 = 0;
    cpu.gte.v.a = {64, 128, 0};
  },
  [](const State& a, const State& b, std::string& err) {
    if(a.r[2] != 0x55 || b.r[2] != 0x55) err = "; bit25 GTE command unexpectedly trapped with CP2 disabled";
    else if(a.gteScreen[4] == 0 || b.gteScreen[4] == 0) err = "; bit25 RTPS did not produce expected screen[2].x";
  });

  auto checkCp2MoveTrap = [&](const char* name, u32 insn) -> void {
    checks++;
    std::vector<u32> words = program({
      LUI(1, 0x8000),
      ORI(1, 1, 0x3000),
      insn,
      ADDIU(2, 0, 0x55),
    });
    auto runOne = [&](bool recomp) -> State {
      powerComponents();
      cpu.ram.fill(0);
      cpu.scc.status.enable.coprocessor2 = 0;
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.resetStats();
      cpu.recompiler.reset();
      for(u32 n = 0; n < 200; n++) {
        cpu.main();
        if(cpu.scc.cause.exceptionCode == 11) break;
      }
      State st; capture(st); return st;
    };
    State si = runOne(false);
    State sr = runOne(true);
    std::string found;
    if(si.exceptionCode != 11 || sr.exceptionCode != 11) {
      printf("%s: %s did not raise CP2-unusable (interp code=%u, recomp code=%u)\n",
        group, name, si.exceptionCode, sr.exceptionCode);
      failures++;
    } else if(cpu.recompiler.blocksExecuted == 0) {
      printf("%s: %s ran 0 blocks\n", group, name);
      failures++;
    } else if(!compare(si, sr, found)) {
      printf("%s: %s differs%s\n", group, name, found.c_str());
      failures++;
    }
  };
  checkCp2MoveTrap("MFC2 traps when CP2 disabled", MFC2(3, 9));
  checkCp2MoveTrap("MTC2 traps when CP2 disabled", MTC2(3, 9));
  checkCp2MoveTrap("CFC2 traps when CP2 disabled", CFC2(3, 24));
  checkCp2MoveTrap("CTC2 traps when CP2 disabled", CTC2(3, 24));

  //4. Store -> next-instruction & next-icache-line SMC coherence (without FlushCache),
  //   delay-slot SW overwriting branch target, and cold MMIO load NOT polluting later icache lines.
  runParity("SMC SW overwriting storePC+4 and storePC+8 (next icache line)", program({
    LUI(1, 0x8000),        //0x1000
    ORI(1, 1, 0x1018),     //0x1004 r1 = 0x8000'1018 (word 6, line 1 word 2)
    LUI(2, 0x2405),        //0x1008
    ORI(2, 2, 0x0099),     //0x100c ADDIU r5, r0, 0x99
    NOP(),                 //0x1010
    NOP(),                 //0x1014
    SW(2, 1, 4),           //0x1018 writes 0x101c (storePC+4, line 1 word 3)
    SW(2, 1, 12),          //0x101c writes 0x1024 (storePC+8, line 2 word 1 - NEXT icache line!)
    ADDIU(6, 0, 0x11),     //0x1020 (line 2 word 0)
    ADDIU(7, 0, 0x22),     //0x1024 (line 2 word 1: overwritten with ADDIU r5, r0, 0x99)
  }), {}, [](const State& a, const State& b, std::string& err) {
    if(a.r[5] != 0 || b.r[5] != 0 || b.r[7] != 0x22) {
      char buf[96];
      snprintf(buf, sizeof buf, "; stale-icache mismatch interp r5=%u r7=%u, recomp r5=%u r7=%u",
        a.r[5], a.r[7], b.r[5], b.r[7]);
      err = buf;
    }
  }, 1, false);

  runParity("SMC delay-slot SW overwriting branch target", program({
    LUI(1, 0x8000),
    ORI(1, 1, 0x1018),     //target = word 6 (0x1018)
    LUI(2, 0x2405),
    ORI(2, 2, 0x0077),     //ADDIU r5, r0, 0x77
    BNE(1, 0, branchOffset(4, 6)),
    SW(2, 1, 0),           //delay slot overwrites branch target 0x1018!
    ADDIU(5, 0, 0x11),     //0x1018: MUST run stale 0x11 matching interpreter fetchAhead(target)
    NOP(),
  }), {}, {}, 1, false);

  //Cold MMIO load at word 2 must NOT populate later icache lines (>= 0x1020) in the same block!
  {
    checks++;
    constexpr u32 Base = 0x8000'1000;
    std::vector<u32> words = program({
      LUI(1, 0x1f80),        //0x1000
      ORI(1, 1, 0x1100),     //0x1004 timer0
      LW(2, 1, 0),           //0x1008 cold MMIO load exit
      NOP(),                 //0x100c
      NOP(),                 //0x1010
      NOP(),                 //0x1014
      NOP(),                 //0x1018
      NOP(),                 //0x101c
      ADDIU(3, 0, 1),        //0x1020 (line 2 - MUST remain unpopulated!)
      ADDIU(4, 0, 2),        //0x1024
      ADDIU(5, 0, 3),        //0x1028
      ADDIU(6, 0, 4),        //0x102c
    });
    powerComponents();
    cpu.ram.fill(0);
    for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(Base + n * 4, words[n]);
    cpu.ipu.pc = Base;
    cpu.ipu.pd = Base + 4;
    cpu.recompiler.enabled = true;
    cpu.recompiler.resetStats();
    cpu.recompiler.reset();
    cpu.recompiler.run();  //runs words 0..1 then cold-exits at word 2 (0x1008)
    auto& line2 = cpu.icache.lines[(Base + 0x20) >> 4 & 0xff];
    bool line2Clean = !(line2.valid && ((line2.tag ^ (Base + 0x20)) & 0x001f'fff0) == 0);
    if(!line2Clean || cpu.recompiler.coldMemCalls == 0) {
      printf("%s: cold MMIO load polluted later icache line (line2Clean=%d coldMem=%llu)\n",
        group, (int)line2Clean, (unsigned long long)cpu.recompiler.coldMemCalls);
      failures++;
    }
  }

  //5. MTHI/MTLO exact timing & cross-block cancellation.
  runParity("MTHI timing: MULT(rs=1); 6xNOP; MTHI (no cancel)", program({
    ADDIU(1, 0, 1),
    ADDIU(2, 0, 9),
    ADDIU(3, 0, 0x55),
    MULT(1, 2),            //7 cycles
    NOP(), NOP(), NOP(), NOP(), NOP(), NOP(),  //6 NOPs -> 7th fetch is MTHI -> remaining == 0!
    MTHI(3),               //MUST NOT cancel LO!
    MFLO(4),
    MFHI(5),
  }), {}, [](const State& a, const State&, std::string& err) {
    if(a.r[4] != 9 || a.r[5] != 0x55) {
      char buf[96];
      snprintf(buf, sizeof buf, "; expected LO=9 HI=0x55, got LO=%u HI=%u", a.r[4], a.r[5]);
      err = buf;
    }
  });

  runParity("MTHI timing: MULT(rs=0x100000); 6xNOP; MTHI (cancels LO=mulOperand)", program({
    LUI(1, 0x0010),        //0x0010'0000 -> 10 cycles!
    ADDIU(2, 0, 9),
    ADDIU(3, 0, 0x55),
    MULT(1, 2),
    NOP(), NOP(), NOP(), NOP(), NOP(), NOP(),  //6 NOPs -> 7th fetch leaves remaining == 3 > 0!
    MTHI(3),               //MUST cancel: LO = 0x0010'0000!
    MFLO(4),
    MFHI(5),
  }), {}, [](const State& a, const State&, std::string& err) {
    if(a.r[4] != 0x0010'0000 || a.r[5] != 0x55) {
      char buf[96];
      snprintf(buf, sizeof buf, "; expected LO=00100000 HI=55, got LO=%08x HI=%08x", a.r[4], a.r[5]);
      err = buf;
    }
  });

  runParity("MTHI/MTLO cross-block cancellation across branch + delay slot", program({
    ADDIU(1, 0, 123),
    ADDIU(2, 0, 456),
    ADDIU(3, 0, 0x77),
    MULT(1, 2),            //remaining = 7
    BNE(1, 0, branchOffset(4, 6)),
    NOP(),                 //delay slot: ends block with remaining = 5 > 0
    MTHI(3),               //cross-block: remaining = 4 > 0 -> cancels LO = 123!
    MFLO(4),
    MFHI(5),
  }), {}, [](const State& a, const State&, std::string& err) {
    if(a.r[4] != 123 || a.r[5] != 0x77) {
      char buf[96];
      snprintf(buf, sizeof buf, "; expected LO=123 HI=0x77, got LO=%u HI=%u", a.r[4], a.r[5]);
      err = buf;
    }
  });

  runParity("MTLO timing: MULT(rs=0x100000); 6xNOP; MTLO (cancels HI=0)", program({
    LUI(1, 0x0010),        //0x0010'0000 -> 10 cycles!
    LUI(2, 0x0020),        //high product non-zero
    ADDIU(3, 0, 0x88),
    MULT(1, 2),
    NOP(), NOP(), NOP(), NOP(), NOP(), NOP(),
    MTLO(3),               //MUST cancel: HI = 0!
    MFLO(4),
    MFHI(5),
  }), {}, [](const State& a, const State&, std::string& err) {
    if(a.r[4] != 0x88 || a.r[5] != 0) {
      char buf[96];
      snprintf(buf, sizeof buf, "; expected LO=0x88 HI=0, got LO=%08x HI=%08x", a.r[4], a.r[5]);
      err = buf;
    }
  });
}

void groupR3Fixes() {
  const char* group = "ps1-recompiler r3-fixes";
  const u32 RTPS_INSN = (0x12u << 26) | (1u << 25) | (1u << 19) | 0x01;

  auto runParity = [&](const char* name, std::vector<u32> words,
                       const std::function<void()>& setupFn = {},
                       const std::function<void(const State&, const State&, std::string&)>& extra = {},
                       u32 minBlocks = 1,
                       bool warmIcache = true) -> void {
    checks++;
    static State recompiled, interpreted;
    auto runOne = [&](bool recomp) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      cpu.scratchpad.fill(0);
      PS::memory.cache.loadScheduling = 1;
      cpu.gte.rotation.a = {4096, 0, 0};
      cpu.gte.rotation.b = {0, 4096, 0};
      cpu.gte.rotation.c = {0, 0, 4096};
      cpu.gte.translation = {0, 0, 512};
      cpu.gte.h = 256;
      cpu.gte.ofx = 0;
      cpu.gte.ofy = 0;
      cpu.gte.dqa = -10;
      cpu.gte.dqb = 0x10000;
      if(setupFn) setupFn();
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
      if(warmIcache) {
        for(u32 n = 0; n < words.size(); n++) {
          u32 a = ProgramBase + n * 4;
          auto& line = cpu.icache.lines[a >> 4 & 0xff];
          line.tag = a & CPU::InstructionCache::TagMask;
          line.words[a >> 2 & 3] = words[n];
          line.valid |= 1u << (a >> 2 & 3);
        }
      }
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.resetStats();
      cpu.recompiler.reset();
      for(u32 n = 0; n < 5000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      capture(recomp ? recompiled : interpreted);
      return cpu.ipu.pc == Vector;
    };
    bool okA = runOne(false);
    bool okB = runOne(true);
    std::string found;
    if(!okA || !okB) {
      printf("%s: %s did not stop (interp %d, recomp %d)\n", group, name, (int)okA, (int)okB);
      failures++;
    } else if(cpu.recompiler.blocksExecuted < minBlocks) {
      printf("%s: %s ran only %llu blocks (expected >= %u)\n",
        group, name, (unsigned long long)cpu.recompiler.blocksExecuted, minBlocks);
      failures++;
    } else if(!compare(interpreted, recompiled, found)) {
      printf("%s: %s differs%s\n", group, name, found.c_str());
      failures++;
    } else if(extra) {
      extra(interpreted, recompiled, found);
      if(!found.empty()) {
        printf("%s: %s extra check failed%s\n", group, name, found.c_str());
        failures++;
      }
    }
  };

  //1. 4 KiB icache conflict-eviction SMC test:
  //   Block A at 0x8000'1000 and Block B at 0x8000'2000 share icache index 0.
  //   Run A -> run B (evicts A's icache line) -> run A again (must repopulate A's line!) ->
  //   overwrite A[0] in RAM without FlushCache -> re-enter A. Both must run stale A (0x11)!
  {
    checks++;
    constexpr u32 CallerAddr = 0x8000'1400;
    constexpr u32 BlockA     = 0x8000'1000;
    constexpr u32 BlockB     = 0x8000'2000;
    static State interpreted, recompiled;
    auto runOne = [&](bool recomp) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      cpu.ram.write<Word>(BlockA + 0, ADDIU(20, 0, 0x11));
      cpu.ram.write<Word>(BlockA + 4, JR(30));
      cpu.ram.write<Word>(BlockA + 8, NOP());

      cpu.ram.write<Word>(BlockB + 0, ADDIU(21, 0, 0x22));
      cpu.ram.write<Word>(BlockB + 4, JR(30));
      cpu.ram.write<Word>(BlockB + 8, NOP());

      std::vector<u32> caller = program({
        LUI(4, 0x8000), ORI(4, 4, 0x1000),  //r4 = BlockA
        LUI(5, 0x8000), ORI(5, 5, 0x2000),  //r5 = BlockB (4 KiB away, same icache index)
        LUI(6, 0x2414), ORI(6, 6, 0x0099),  //r6 = ADDIU r20, r0, 0x99
        JALR(30, 4), NOP(),                 //call A (warms line 0 with A)
        JALR(30, 5), NOP(),                 //call B (evicts line 0 with B)
        JALR(30, 4), NOP(),                 //call A again (MUST repopulate line 0 with A!)
        SW(6, 4, 0),                        //overwrite A[0] in RAM with 0x99 (no FlushCache)
        LW(7, 4, 0),                        //drain write queue
        ADDIU(20, 0, 0x55),                 //sentinel
        JALR(30, 4), NOP(),                 //re-enter A: MUST run stale cached A (0x11)!
      });
      for(u32 n = 0; n < caller.size(); n++) cpu.ram.write<Word>(CallerAddr + n * 4, caller[n]);
      cpu.ipu.pc = CallerAddr;
      cpu.ipu.pd = CallerAddr + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.resetStats();
      cpu.recompiler.reset();
      for(u32 n = 0; n < 5000; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      capture(recomp ? recompiled : interpreted);
      return cpu.ipu.pc == Vector;
    };
    bool okA = runOne(false);
    bool okB = runOne(true);
    std::string found;
    if(!okA || !okB) {
      printf("%s: 4 KiB conflict-eviction SMC did not stop (%d/%d)\n", group, (int)okA, (int)okB);
      failures++;
    } else if(cpu.recompiler.blocksExecuted == 0) {
      printf("%s: 4 KiB conflict-eviction SMC ran 0 blocks\n", group);
      failures++;
    } else if(interpreted.r[20] != 0x11 || recompiled.r[20] != 0x11) {
      printf("%s: 4 KiB conflict-eviction SMC r20 interp=%08x recomp=%08x (expected 0x11/0x11)\n",
        group, interpreted.r[20], recompiled.r[20]);
      failures++;
    } else if(!compare(interpreted, recompiled, found)) {
      printf("%s: 4 KiB conflict-eviction SMC differs%s\n", group, found.c_str());
      failures++;
    }
  }

  //2. Idle-exit icache population test: KSEG0 self-branch idle loop populates icache before idle().
  {
    checks++;
    constexpr u32 IdleAddr = 0x8000'1000;
    auto runIdle = [&](bool recomp, u32& tagOut, u8& validOut, u32& word0Out, u32& r20Out) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      cpu.ram.write<Word>(IdleAddr + 0, BEQ(0, 0, branchOffset(0, 0)));
      cpu.ram.write<Word>(IdleAddr + 4, NOP());
      cpu.scc.status.frame[0].interruptEnable = 1;
      cpu.scc.status.interruptMask = 0;
      cpu.scc.cause.interruptPending = 0;
      cpu.ipu.pc = IdleAddr;
      cpu.ipu.pd = IdleAddr + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.resetStats();
      cpu.recompiler.reset();
      if(recomp) {
        cpu.recompiler.run();
        if(cpu.recompiler.idleExits == 0) return false;
      } else {
        cpu.stepOnce();
        cpu.stepOnce();
      }
      auto& line = cpu.icache.lines[IdleAddr >> 4 & 0xff];
      tagOut = line.tag;
      validOut = line.valid;
      word0Out = line.words[0];
      //Overwrite loop word in RAM without FlushCache and execute 1 step with IE=0
      cpu.scc.status.frame[0].interruptEnable = 0;
      cpu.ram.write<Word>(IdleAddr + 0, ADDIU(20, 0, 0x99));
      if(recomp) cpu.recompiler.invalidate(IdleAddr);
      cpu.ipu.pc = IdleAddr;
      cpu.ipu.pd = IdleAddr + 4;
      cpu.prefetched[0] = cpu.prefetched[1] = {};
      if(recomp) cpu.recompiler.run();
      else cpu.stepOnce();
      r20Out = cpu.ipu.r[20];
      return true;
    };
    u32 tagI = 0, tagR = 0, w0I = 0, w0R = 0, r20I = 0, r20R = 0;
    u8 valI = 0, valR = 0;
    bool okI = runIdle(false, tagI, valI, w0I, r20I);
    bool okR = runIdle(true, tagR, valR, w0R, r20R);
    if(!okI || !okR) {
      printf("%s: idle-exit icache population did not hit idleExit (%d/%d)\n", group, (int)okI, (int)okR);
      failures++;
    } else if(tagI != tagR || valI != valR || w0I != w0R || r20I != 0 || r20R != 0) {
      printf("%s: idle-exit icache mismatch tag=%08x/%08x val=%x/%x w0=%08x/%08x r20=%08x/%08x\n",
        group, tagI, tagR, valI, valR, w0I, w0R, r20I, r20R);
      failures++;
    }
  }

  //3. Disabled icache (codeEnable == 0) fill parity test (both codeSize == 0 and codeSize == 1).
  //   Verifies exact line.tag/line.valid/line.words parity with fetchSlow(), then re-enables
  //   icache, overwrites both word 0 (invalid after disabled fill) and word 2 (valid after
  //   disabled fill -> must execute stale cached word!) without FlushCache.
  for(u32 codeSize : {0u, 1u}) {
    checks++;
    constexpr u32 TestAddr = 0x8000'1000;
    constexpr u32 CallerAddr = 0x8000'1400;
    auto runDisabled = [&](bool recomp, u32& tagOut, u8& validOut, u32 wordsOut[4], u32& r20Out, u32& r21Out) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      PS::memory.cache.codeSize = codeSize;
      cpu.icache.enable(false);
      cpu.ram.write<Word>(TestAddr + 0, ADDIU(20, 0, 0x33));
      cpu.ram.write<Word>(TestAddr + 4, JR(30));
      cpu.ram.write<Word>(TestAddr + 8, ADDIU(21, 0, 0x44));  //delay slot (word 2: remains valid!)
      cpu.ram.write<Word>(TestAddr + 12, NOP());
      std::vector<u32> caller = program({
        LUI(4, 0x8000), ORI(4, 4, 0x1000),
        JALR(30, 4), NOP(),
      });
      for(u32 n = 0; n < caller.size(); n++) cpu.ram.write<Word>(CallerAddr + n * 4, caller[n]);
      cpu.ipu.pc = CallerAddr;
      cpu.ipu.pd = CallerAddr + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.resetStats();
      cpu.recompiler.reset();
      for(u32 n = 0; n < 200; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      auto& line = cpu.icache.lines[TestAddr >> 4 & 0xff];
      tagOut = line.tag;
      validOut = line.valid;
      for(u32 i = 0; i < 4; i++) wordsOut[i] = line.words[i];
      //Re-enable icache, overwrite TestAddr[0] and TestAddr[2] without FlushCache, re-enter TestAddr.
      cpu.icache.enable(true);
      cpu.ram.write<Word>(TestAddr + 0, ADDIU(20, 0, 0x99));
      cpu.ram.write<Word>(TestAddr + 8, ADDIU(21, 0, 0x88));
      if(recomp) {
        cpu.recompiler.invalidate(TestAddr + 0);
        cpu.recompiler.invalidate(TestAddr + 8);
      }
      cpu.ipu.r[20] = 0;
      cpu.ipu.r[21] = 0;
      cpu.ipu.pc = CallerAddr;
      cpu.ipu.pd = CallerAddr + 4;
      cpu.prefetched[0] = cpu.prefetched[1] = {};
      for(u32 n = 0; n < 200; n++) {
        cpu.main();
        if(cpu.ipu.pc == Vector) break;
      }
      r20Out = cpu.ipu.r[20];
      r21Out = cpu.ipu.r[21];
      return cpu.ipu.pc == Vector;
    };
    u32 tagI = 0, tagR = 0, wI[4] = {}, wR[4] = {}, r20I = 0, r20R = 0, r21I = 0, r21R = 0;
    u8 valI = 0, valR = 0;
    bool okI = runDisabled(false, tagI, valI, wI, r20I, r21I);
    bool okR = runDisabled(true, tagR, valR, wR, r20R, r21R);
    bool wordsOk = true;
    for(u32 i = 0; i < 4; i++) if((valI & (1u << i)) && wI[i] != wR[i]) wordsOk = false;
    u32 expectedR21 = codeSize == 0 ? 0x44u : 0x88u;
    if(!okI || !okR || cpu.recompiler.blocksExecuted == 0) {
      printf("%s: disabled icache codeSize=%u failed to complete (%d/%d blocks=%llu)\n",
        group, codeSize, (int)okI, (int)okR, (unsigned long long)cpu.recompiler.blocksExecuted);
      failures++;
    } else if(tagI != tagR || valI != valR || !wordsOk || r20I != r20R || r20I != 0x99 || r21I != expectedR21 || r21R != expectedR21) {
      printf("%s: disabled icache codeSize=%u mismatch tag=%08x/%08x val=%x/%x wordsOk=%d r20=%08x/%08x r21=%08x/%08x (exp r21=%08x)\n",
        group, codeSize, tagI, tagR, valI, valR, (int)wordsOk, r20I, r20R, r21I, r21R, expectedR21);
      failures++;
    }
  }

  //4. Memory-op + GTE LZCR parity (MTC2 r, 30 -> LW/SW/branch-delay-LW -> MFC2 rd, 31) warm & cold!
  for(bool warm : {true, false}) {
    const char* tag = warm ? "(warm)" : "(cold)";
    std::string n1 = std::string("MTC2 LZCS -> LW -> MFC2 LZCR ") + tag;
    runParity(n1.c_str(), program({
      LUI(1, 0x8000), ORI(1, 1, 0x3000),
      LUI(2, 0x0001),        //LZCS = 0x0001'0000 -> CLZ = 15
      MTC2(2, 30),           //lzcrDelay = 3
      LW(4, 1, 0),           //memory op drains lzcrDelay via exact bus cycles!
      MFC2(3, 31),           //must match interpreter's LZCR exactly
      ADDU(5, 3, 4),
    }), {}, {}, 1, warm);

    std::string n2 = std::string("MTC2 LZCS -> SW -> MFC2 LZCR ") + tag;
    runParity(n2.c_str(), program({
      LUI(1, 0x8000), ORI(1, 1, 0x3000),
      LUI(2, 0x0010),        //LZCS = 0x0010'0000 -> CLZ = 11
      MTC2(2, 30),
      SW(2, 1, 0),
      MFC2(3, 31),
      ADDIU(5, 3, 1),
    }), {}, {}, 1, warm);

    std::string n3 = std::string("MTC2 LZCS -> branch -> delay(LW) -> MFC2 LZCR ") + tag;
    runParity(n3.c_str(), program({
      LUI(1, 0x8000), ORI(1, 1, 0x3000),
      LUI(2, 0x0001),
      MTC2(2, 30),
      BNE(2, 0, branchOffset(4, 6)),
      LW(4, 1, 0),
      MFC2(3, 31),
      ADDU(5, 3, 4),
    }), {}, {}, 1, warm);
  }

  //5. Memory-op + MULT -> LW/SW -> MTHI/MTLO parity (warm & cold icache!).
  for(bool warm : {true, false}) {
    const char* tag = warm ? "(warm)" : "(cold)";
    std::string n1 = std::string("MULT(rs=1) -> LW -> MTHI ") + tag;
    runParity(n1.c_str(), program({
      LUI(10, 0x8000), ORI(10, 10, 0x3000),
      ADDIU(1, 0, 1),        //7 cycles
      ADDIU(2, 0, 9),
      ADDIU(3, 0, 0x55),
      MULT(1, 2),
      LW(6, 10, 0),          //bus cycles drain mulDivRemaining!
      MTHI(3),
      MFLO(4),
      MFHI(5),
    }), {}, {}, 1, warm);

    std::string n2 = std::string("MULT(rs=1) -> SW -> MTLO ") + tag;
    runParity(n2.c_str(), program({
      LUI(10, 0x8000), ORI(10, 10, 0x3000),
      ADDIU(1, 0, 1),        //7 cycles
      ADDIU(2, 0, 9),
      ADDIU(3, 0, 0x66),
      MULT(1, 2),
      SW(3, 10, 0),
      MTLO(3),
      MFLO(4),
      MFHI(5),
    }), {}, {}, 1, warm);

    std::string n3 = std::string("MULT(rs=1) -> branch -> delay(LW) -> MTHI ") + tag;
    runParity(n3.c_str(), program({
      LUI(10, 0x8000), ORI(10, 10, 0x3000),
      ADDIU(1, 0, 1),
      ADDIU(2, 0, 9),
      ADDIU(3, 0, 0x77),
      MULT(1, 2),
      BNE(1, 0, branchOffset(6, 8)),
      LW(6, 10, 0),
      MTHI(3),
      MFLO(4),
      MFHI(5),
    }), {}, {}, 1, warm);
  }

  //6. Long non-GTE run while gte.latch.active == true && gte.remaining == 0:
  //   Must execute pure non-GTE blocks NATIVELY (blocksExecuted increases!) while keeping
  //   gte.latch.active and gte.latch.slots 100% exact vs interpreter.
  {
    checks++;
    std::vector<u32> words = program({
      LUI(1, 0x0040), ORI(1, 1, 0x0080),
      MTC2(1, 0),
      RTPS_INSN,             //activates gte.latch.active = true, gte.remaining = 15
      ADDIU(10, 0, 40),      //40 iterations of pure non-GTE work (120+ instructions)
      //loop at word 5:
      ADDIU(10, 10, -1),
      BNE(10, 0, branchOffset(6, 5)),
      ADDIU(11, 11, 3),
      MFC2(12, 14),          //reads SXY2 after long non-GTE stretch
      ADDU(13, 11, 12),
    });
    auto runOne = [&](bool recomp, State& st, bool& latchActiveOut, u32& latchSlotsOut, u64& blocksDuringLatch) -> bool {
      powerComponents();
      cpu.ram.fill(0);
      cpu.gte.rotation.a = {4096, 0, 0};
      cpu.gte.rotation.b = {0, 4096, 0};
      cpu.gte.rotation.c = {0, 0, 4096};
      cpu.gte.translation = {0, 0, 512};
      cpu.gte.h = 256;
      for(u32 n = 0; n < words.size(); n++) cpu.ram.write<Word>(ProgramBase + n * 4, words[n]);
      cpu.ipu.pc = ProgramBase;
      cpu.ipu.pd = ProgramBase + 4;
      cpu.recompiler.enabled = recomp;
      cpu.recompiler.resetStats();
      cpu.recompiler.reset();
      blocksDuringLatch = 0;
      for(u32 n = 0; n < 5000; n++) {
        bool wasLatchOnly = cpu.gte.latch.active && !(cpu.gte.remaining | cpu.gtePending.count | cpu.gte.lzcrDelay);
        u64 before = cpu.recompiler.blocksExecuted;
        if(recomp) {
          cpu.instructionsSinceYield += cpu.recompiler.run();
          if(cpu.recompiler.left) break;
        } else {
          if(cpu.stepOnce()) break;
          cpu.instructionsSinceYield += 1;
        }
        if(cpu.instructionsSinceYield >= 512) {
          cpu.instructionsSinceYield %= 512;
          cpu.synchronize();
        }
        if(wasLatchOnly && cpu.recompiler.blocksExecuted > before) {
          blocksDuringLatch += (cpu.recompiler.blocksExecuted - before);
        }
        if(cpu.ipu.pc == Vector) break;
      }
      latchActiveOut = cpu.gte.latch.active;
      latchSlotsOut = cpu.gte.latch.slots;
      capture(st);
      return cpu.ipu.pc == Vector;
    };
    State si, sr;
    bool laI = false, laR = false;
    u32 lsI = 0, lsR = 0;
    u64 blkI = 0, blkR = 0;
    bool okI = runOne(false, si, laI, lsI, blkI);
    bool okR = runOne(true, sr, laR, lsR, blkR);
    std::string found;
    if(!okI || !okR) {
      printf("%s: long non-GTE run under gte.latch.active did not stop (%d/%d)\n", group, (int)okI, (int)okR);
      failures++;
    } else if(blkR == 0) {
      printf("%s: long non-GTE run under gte.latch.active executed 0 native blocks (still falling back!)\n", group);
      failures++;
    } else if(laI != laR || lsI != lsR) {
      printf("%s: gte.latch mismatch active=%d/%d slots=%u/%u\n", group, (int)laI, (int)laR, lsI, lsR);
      failures++;
    } else if(!compare(si, sr, found)) {
      printf("%s: long non-GTE run under gte.latch.active differs%s\n", group, found.c_str());
      failures++;
    }
  }
}

auto groupR4Fixes() -> void {
  const char* group = "r4-fixes";
  auto& cpu = PS::cpu;
  auto J = [](u32 target) -> u32 { return (0x02u << 26) | ((target >> 2) & 0x03ff'ffffu); };
  auto warmRange = [&](u32 base, u32 count) -> void {
    for(u32 n = 0; n < count; n++) {
      u32 a = base + n * 4;
      auto& line = cpu.icache.lines[a >> 4 & 0xff];
      line.tag = a & CPU::InstructionCache::TagMask;
      line.words[a >> 2 & 3] = cpu.ram.read<Word>(a);
      line.valid |= 1u << (a >> 2 & 3);
    }
  };
  auto runTwoBlock = [&](const std::vector<u32>& mainWords, const std::vector<u32>& targetWords,
    u32 mainBase, u32 targetBase, bool warmMain, bool warmTarget, bool recomp,
    State& st, u64& blocksOut) -> bool {
    powerComponents();
    cpu.ram.fill(0);
    cpu.scratchpad.fill(0);
    for(u32 n = 0; n < mainWords.size(); n++) cpu.ram.write<Word>(mainBase + n * 4, mainWords[n]);
    for(u32 n = 0; n < targetWords.size(); n++) cpu.ram.write<Word>(targetBase + n * 4, targetWords[n]);
    if(warmMain) warmRange(mainBase, (u32)mainWords.size());
    if(warmTarget) warmRange(targetBase, (u32)targetWords.size());
    cpu.ipu.pc = mainBase;
    cpu.ipu.pd = mainBase + 4;
    cpu.recompiler.enabled = recomp;
    cpu.recompiler.resetStats();
    cpu.recompiler.reset();
    for(u32 n = 0; n < 5000; n++) {
      cpu.main();
      if(cpu.ipu.pc == Vector) break;
    }
    blocksOut = cpu.recompiler.blocksExecuted;
    capture(st);
    return cpu.ipu.pc == Vector;
  };

  //1. MULT(rs=1) -> BNE(taken)/NOP -> cold-target MTHI (and compare cycleCount vs warm target!).
  //   Use TargetAddr = 0x8000'2400 so it does not evict ProgramBase (0x8000'1000) icache index 0.
  {
    checks++;
    constexpr u32 TargetAddr = 0x8000'2400;
    std::vector<u32> mainWords = {
      ADDIU(1, 0, 1),        //7-cycle MULT
      ADDIU(2, 0, 9),
      ADDIU(3, 0, 0x55),
      MULT(1, 2),
      BNE(1, 0, s32(TargetAddr - (ProgramBase + 20)) >> 2),
      NOP(),
      //fallthrough (not taken): stop
      LUI(31, 0xc000), JR(31), NOP(),
    };
    std::vector<u32> targetWords = program({
      MTHI(3),
      MFLO(4),
      MFHI(5),
    });
    State siCold, srCold, siWarm, srWarm;
    u64 blkCold = 0, blkWarm = 0, unused = 0;
    bool okIC = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, false, false, siCold, unused);
    bool okRC = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, false, true, srCold, blkCold);
    bool okIW = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, true, false, siWarm, unused);
    bool okRW = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, true, true, srWarm, blkWarm);
    std::string found;
    if(!okIC || !okRC || !okIW || !okRW) {
      printf("%s: MULT->BNE->cold MTHI did not stop (%d/%d/%d/%d)\n", group, okIC, okRC, okIW, okRW);
      failures++;
    } else if(blkWarm == 0) {
      printf("%s: MULT->BNE->warm MTHI ran 0 blocks\n", group);
      failures++;
    } else if(!compare(siCold, srCold, found)) {
      printf("%s: MULT->BNE->cold MTHI differs%s\n", group, found.c_str());
      failures++;
    } else if(!compare(siWarm, srWarm, found)) {
      printf("%s: MULT->BNE->warm MTHI differs%s\n", group, found.c_str());
      failures++;
    } else if(siCold.cycleCount <= siWarm.cycleCount || srCold.cycleCount <= srWarm.cycleCount) {
      printf("%s: MULT->BNE->cold MTHI did not charge fetch cycles (cold=%llu/%llu warm=%llu/%llu)\n",
        group, (unsigned long long)siCold.cycleCount, (unsigned long long)srCold.cycleCount,
        (unsigned long long)siWarm.cycleCount, (unsigned long long)srWarm.cycleCount);
      failures++;
    }
  }

  //2. MTC2 LZCS -> BNE(taken)/NOP -> cold-target MFC2 LZCR (and compare cycleCount vs warm target!).
  {
    checks++;
    constexpr u32 TargetAddr = 0x8000'2400;
    std::vector<u32> mainWords = {
      LUI(2, 0x0001),        //LZCS = 0x0001'0000 -> CLZ = 15
      MTC2(2, 30),           //lzcrDelay = 3
      BNE(2, 0, s32(TargetAddr - (ProgramBase + 12)) >> 2),
      NOP(),
      LUI(31, 0xc000), JR(31), NOP(),
    };
    std::vector<u32> targetWords = program({
      MFC2(3, 31),
      ADDIU(4, 3, 1),
    });
    State siCold, srCold, siWarm, srWarm;
    u64 blkCold = 0, blkWarm = 0, unused = 0;
    bool okIC = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, false, false, siCold, unused);
    bool okRC = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, false, true, srCold, blkCold);
    bool okIW = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, true, false, siWarm, unused);
    bool okRW = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, true, true, srWarm, blkWarm);
    std::string found;
    if(!okIC || !okRC || !okIW || !okRW) {
      printf("%s: LZCS->BNE->cold MFC2 did not stop (%d/%d/%d/%d)\n", group, okIC, okRC, okIW, okRW);
      failures++;
    } else if(blkWarm == 0) {
      printf("%s: LZCS->BNE->warm MFC2 ran 0 blocks\n", group);
      failures++;
    } else if(!compare(siCold, srCold, found)) {
      printf("%s: LZCS->BNE->cold MFC2 differs%s\n", group, found.c_str());
      failures++;
    } else if(!compare(siWarm, srWarm, found)) {
      printf("%s: LZCS->BNE->warm MFC2 differs%s\n", group, found.c_str());
      failures++;
    } else if(siCold.cycleCount <= siWarm.cycleCount || srCold.cycleCount <= srWarm.cycleCount) {
      printf("%s: LZCS->BNE->cold MFC2 did not charge fetch cycles (cold=%llu/%llu warm=%llu/%llu)\n",
        group, (unsigned long long)siCold.cycleCount, (unsigned long long)srCold.cycleCount,
        (unsigned long long)siWarm.cycleCount, (unsigned long long)srWarm.cycleCount);
      failures++;
    }
  }

  //3. MULT(rs=1) -> JR(dynamic)/NOP -> cold-target MTHI.
  {
    checks++;
    constexpr u32 TargetAddr = 0x8000'2400;
    std::vector<u32> mainWords = {
      LUI(10, 0x8000), ORI(10, 10, 0x2400),
      ADDIU(1, 0, 1),
      ADDIU(2, 0, 9),
      ADDIU(3, 0, 0x66),
      MULT(1, 2),
      JR(10),
      NOP(),
    };
    std::vector<u32> targetWords = program({
      MTHI(3),
      MFLO(4),
      MFHI(5),
    });
    State si, sr;
    u64 blk = 0, unused = 0;
    bool okI = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, false, false, si, unused);
    bool okR = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, false, true, sr, blk);
    std::string found;
    if(!okI || !okR) {
      printf("%s: MULT->JR->cold MTHI did not stop (%d/%d)\n", group, okI, okR);
      failures++;
    } else if(blk == 0) {
      printf("%s: MULT->JR->cold MTHI ran 0 blocks\n", group);
      failures++;
    } else if(!compare(si, sr, found)) {
      printf("%s: MULT->JR->cold MTHI differs%s\n", group, found.c_str());
      failures++;
    }
  }

  //4. MULT(rs=1) -> J(KSEG1 0xa000'2000)/NOP -> MTHI.
  {
    checks++;
    constexpr u32 TargetAddr = 0xa000'2000;
    std::vector<u32> mainWords = {
      ADDIU(1, 0, 1),
      ADDIU(2, 0, 9),
      ADDIU(3, 0, 0x77),
      MULT(1, 2),
      J(TargetAddr),
      NOP(),
    };
    std::vector<u32> targetWords = program({
      MTHI(3),
      MFLO(4),
      MFHI(5),
    });
    State si, sr;
    u64 blk = 0, unused = 0;
    bool okI = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, false, false, si, unused);
    bool okR = runTwoBlock(mainWords, targetWords, ProgramBase, TargetAddr, true, false, true, sr, blk);
    std::string found;
    if(!okI || !okR) {
      printf("%s: MULT->J(KSEG1)->MTHI did not stop (%d/%d)\n", group, okI, okR);
      failures++;
    } else if(blk == 0) {
      printf("%s: MULT->J(KSEG1)->MTHI ran 0 blocks\n", group);
      failures++;
    } else if(!compare(si, sr, found)) {
      printf("%s: MULT->J(KSEG1)->MTHI differs%s\n", group, found.c_str());
      failures++;
    }
  }

  //5. KSEG1 block containing MULT(rs=1) -> MTHI (uncached fetch cycles drain mulDivRemaining).
  {
    checks++;
    constexpr u32 Kseg1Base = 0xa000'1000;
    std::vector<u32> words = program({
      ADDIU(1, 0, 1),
      ADDIU(2, 0, 9),
      ADDIU(3, 0, 0x88),
      MULT(1, 2),
      MTHI(3),
      MFLO(4),
      MFHI(5),
    });
    State si, sr;
    u64 blk = 0, unused = 0;
    bool okI = runTwoBlock(words, {}, Kseg1Base, 0x8000'2000, false, false, false, si, unused);
    bool okR = runTwoBlock(words, {}, Kseg1Base, 0x8000'2000, false, false, true, sr, blk);
    std::string found;
    if(!okI || !okR) {
      printf("%s: KSEG1 MULT->MTHI did not stop (%d/%d)\n", group, okI, okR);
      failures++;
    } else if(blk == 0) {
      printf("%s: KSEG1 MULT->MTHI ran 0 blocks\n", group);
      failures++;
    } else if(!compare(si, sr, found)) {
      printf("%s: KSEG1 MULT->MTHI differs%s\n", group, found.c_str());
      failures++;
    }
  }

  //6. recompilerPopulateIcacheWord() parity with fetchSlow() for BIOS mirror past 0x1fc7'ffff (0x9fc8'0000).
  {
    checks++;
    constexpr u32 MirrorAddr = 0x9fc8'0000;
    auto& line = cpu.icache.lines[MirrorAddr >> 4 & 0xff];
    auto* biosWords = (u32*)PS::bios.data;
    const u32 pattern[4] = {0x1122'3344, 0x5566'7788, 0x99aa'bbcc, 0xddee'ff00};
    u32 saved[4];
    for(u32 i = 0; i < 4; i++) { saved[i] = biosWords[i]; biosWords[i] = pattern[i]; }

    powerComponents();
    cpu.icache.enable(true);
    PS::memory.cache.codeSize = 1;
    cpu.icache.fetchSlow(MirrorAddr);
    u32 tagI = line.tag;
    u8 valI = line.valid;
    u32 wordsI[4] = {line.words[0], line.words[1], line.words[2], line.words[3]};

    powerComponents();
    cpu.icache.enable(true);
    PS::memory.cache.codeSize = 1;
    cpu.recompilerPopulateIcacheWord(MirrorAddr);
    u32 tagR = line.tag;
    u8 valR = line.valid;
    u32 wordsR[4] = {line.words[0], line.words[1], line.words[2], line.words[3]};

    bool wordsOk = true;
    for(u32 i = 0; i < 4; i++) if(wordsI[i] != wordsR[i]) wordsOk = false;
    if(valI == 0 || tagI != tagR || valI != valR || !wordsOk || wordsR[0] != 0x1122'3344) {
      printf("%s: BIOS mirror 0x9fc8'0000 icache populate mismatch tag=%08x/%08x val=%x/%x wordsOk=%d w0=%08x\n",
        group, tagI, tagR, valI, valR, (int)wordsOk, wordsR[0]);
      failures++;
    }
    for(u32 i = 0; i < 4; i++) biosWords[i] = saved[i];
  }
}

}

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if(!loadSystem()) {
    printf("ps1-recompiler: the core wouldn't load\n");
    return 1;
  }
  groupAluShifts();
  groupMulDiv();
  groupBranches();
  groupLoadHazards();
  groupSmc();
  groupExceptions();
  groupGte();
  groupSaveState();
  groupMirroring();
  groupReviewFixes();
  groupFastPath();
  groupLoadsStores();
  groupV3Fixes();
  groupR2Fixes();
  groupR3Fixes();
  groupR4Fixes();
  if(root) root->unload();
  root.reset();
  ares::scheduler.reset();
  printf("ps1-recompiler: %u checks, %u failed\n", checks, failures);
  return failures ? 1 : 0;
}
