// [Phobos] Gated by the N64 Debug Logging toggle (defined in PhobosRunner.cpp).
namespace ares {
auto n64DebugLoggingEnabled() -> bool;
}

#include "vu-neon.hpp"

namespace ares::Nintendo64 {

RSP rsp;
#include "decoder.cpp"
#include "dma.cpp"
#include "io.cpp"
#include "interpreter.cpp"
#include "interpreter-ipu.cpp"
#include "interpreter-scc.cpp"
#include "interpreter-vpu.cpp"
#include "recompiler.cpp"
#include "debugger.cpp"
#include "serialization.cpp"
#include "disassembler.cpp"
#include "emux.cpp"

auto RSP::load(Node::Object parent) -> void {
  node = parent->append<Node::Object>("RSP");
  dmem.allocate(4_KiB);
  imem.allocate(4_KiB);
  debugger.load(node);
}

auto RSP::unload() -> void {
  debugger.unload();
  dmem.reset();
  imem.reset();
  node.reset();
}

auto RSP::main() -> void {
  recompiler.traceMode = debugger.tracer.instruction->enabled();

  // Opt-in task mode: let an unhalted RSP run ahead of the CPU (up to about one
  // NTSC frame of 187.5 MHz clock units) instead of slicing with it, approximating
  // Mupen's whole-task RSP. The lead cap bounds microcodes that spin waiting on
  // the CPU; the instruction guard bounds a runaway. Remaining time (normally
  // halted idle) falls through to the regular loop so DMA keeps progressing.
  if(taskMode.load(std::memory_order_relaxed) && !status.halted) {
    // Keep burst lead under ~0.52 ms (~97.6k clocks, still 24x JitInterleaving)
    // so back-to-back tasks don't sprint ahead of AI DMA and overwrite active
    // RDRAM audio buffers when skipCaches is also enabled.
    constexpr s64 MaxLead = 187'500'000 / 60 / 32;
    constexpr u32 Guard = 2'000'000;
    for(u32 n = 0; n < Guard && !status.halted && Thread::clock < MaxLead; n++) {
      auto clock = Thread::clock;
      instruction();
      dmaStep(Thread::clock - clock);
    }
  }

  while(Thread::clock < 0) {
    auto clock = Thread::clock;

    if(status.halted) {
      if(!dma.busy.any()) {
        // Halted with no DMA in flight: dmaStep() would do nothing for every
        // 128-clock slice, so advance over all remaining slices in one step.
        // Choose the same number of 128-clock steps the loop would take so
        // the final clock and profile counters match bit for bit.
        s64 remaining = -Thread::clock;
        s64 added = (remaining + 127) & ~s64(127);
        Thread::clock += added;
        profile.cycles += added;
        profile.haltedCycles += added;
        break;
      }
      step(128);
      profile.cycles += 128;
      profile.haltedCycles += 128;
    } else {
      instruction();
    }

    dmaStep(Thread::clock - clock);
  }
}

auto RSP::instruction() -> void {
  if(Accuracy::RSP::Recompiler && recompiler.enabled) {
    auto block = recompiler.block(ipu.pc);
    block->execute(*this);
  } else {
    pipeline.dblIssueCount = 0;
    u32 instruction = imem.read<Word>(ipu.pc);
    instructionPrologue(instruction);
    branch.begin();
    pipeline.begin();
    OpInfo op0 = decoderEXECUTE(instruction);
    pipeline.issue(op0);
    interpreterEXECUTE();

    if(!pipeline.singleIssue && !op0.branch()) {
      u32 instruction = imem.read<Word>(ipu.pc + 4);
      OpInfo op1 = decoderEXECUTE(instruction);

      if(canDualIssue(op0, op1)) {
        pipeline.dblIssueCount = 1;
        instructionEpilogue<0>(0);
        instructionPrologue(instruction);
        branch.begin();
        pipeline.issue(op1);
        interpreterEXECUTE();
      }
    }

    pipeline.end();
    instructionEpilogue<0>(0);
  }

  //this handles all stepping for the interpreter
  //with the recompiler, it only steps for taken branch stalls
  step(pipeline.clocks);
  profile.cycles += pipeline.clocks;
  pipeline.clocksTotal += pipeline.clocks;
}

auto RSP::instructionPrologue(u32 instruction) -> void {
  pipeline.address = ipu.pc;
  pipeline.instruction = instruction;
  debugger.instruction();
}

auto RSP::instructionBranchEpilogue() -> s32 {
  bool endBlock = branch.state & Branch::EndBlock;
  if(branch.inDelaySlot()) {
    pipeline.stall();
    if(branch.pc & 4) pipeline.singleIssue = 1;
  }

  branch.end();
  ipu.pc = branch.pc;
  return status.halted || endBlock;
}

template<bool Recompiled>
auto RSP::instructionEpilogue(u32 clocks) -> s32 {
  if constexpr(Recompiled) {
    step(clocks);
    profile.cycles += clocks;
    pipeline.clocksTotal += clocks;

    assert(ipu.r[0].u32 == 0);
  } else {
    ipu.r[0].u32 = 0;
  }

  return instructionBranchEpilogue();
}

auto RSP::power(bool reset) -> void {
  Thread::reset();
  dmem.fill();
  imem.fill();

  pipeline = {};
  profile = {};
  dma = {};
  status.semaphore = 0;
  status.halted = 1;
  status.broken = 0;
  status.full = 0;
  status.singleStep = 0;
  status.interruptOnBreak = 0;
  for(auto& signal : status.signal) signal = 0;
  for(auto& r : ipu.r) r.u32 = 0;
  ipu.pc = 0;
  branch.setPc(ipu.pc);
  for(auto& r : vpu.r) r = zero;
  vpu.acch = zero;
  vpu.accm = zero;
  vpu.accl = zero;
  vpu.vcoh = zero;
  vpu.vcol = zero;
  vpu.vcch = zero;
  vpu.vccl = zero;
  vpu.vce = zero;
  vpu.divin = 0;
  vpu.divout = 0;
  vpu.divdp = 0;

  reciprocals[0] = u16(~0);
  for(u16 index : range(1, 512)) {
    u64 a = index + 512;
    u64 b = (u64(1) << 34) / a;
    reciprocals[index] = u16(b + 1 >> 8);
  }

  for(u16 index : range(0, 512)) {
    u64 a = index + 512 >> (index % 2 == 1);
    u64 b = 1 << 17;
    //find the largest b where b < 1.0 / sqrt(a)
    while(a * (b + 1) * (b + 1) < (u64(1) << 44)) b++;
    inverseSquareRoots[index] = u16(b >> 1);
  }

  if constexpr(Accuracy::RSP::Recompiler) {
    auto buffer = ares::Memory::FixedAllocator::get().tryAcquire(1_MiB);
    recompiler.allocator.resize(1_MiB, bump_allocator::executable, buffer);
    recompiler.reset();
  }

  if constexpr(Accuracy::RSP::SISD) {
    platform->status("RSP vectorization disabled (no SSE 4.1 support)");
  }
}

}
