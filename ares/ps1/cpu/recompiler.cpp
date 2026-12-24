//The recompiler's dispatcher, its cache of compiled blocks, and the block compiler.
//
//How a block runs: the compiled code is a function that takes the CPU (in sljit's saved register S0) and
//works on the same state the interpreter does (ipu.r[], hi, lo, the delay slots, the write queue), so
//either can carry on where the other stopped. When a block leaves, ipu.pc and ipu.pd say where the CPU
//goes next, exactly as if the interpreter had run those instructions, and `executed` says how many ran.
//A block that leaves with an exception outstanding answers it the way CPU::main() does -- the epilogue,
//then a return to the scheduler (`left`).
//
//Every instruction of a block runs main()'s own paths around its compiled body: recompilerPrelogue() is
//main()'s fetch, its waits for a load still in flight, its read interlock and its instruction prologue;
//recompilerPrefetch() is main()'s prefetches of the instructions after it and the exception checks
//around them; recompilerEpilogue() is main()'s instruction epilogue. So a load's delay slot, a branch's
//delay slot, the GTE's pending writes, a pending interrupt and the bus timing all happen exactly as
//they do in the interpreter, instruction for instruction.
//
//Pure integer instructions (recompiler-ipu.cpp) are translated directly. Every other one is compiled as
//a call to stepOnce(), the interpreter's own path for one whole instruction, and ends the block, so
//exceptions happen exactly as they do in the interpreter, and the block leaves right after one.
//
//Most of this is plain MIPS, and would serve any MIPS CPU without a TLB: the cache by physical address,
//the delay slots, the calls into the interpreter. The Allegrex's recompiler.cpp is the same shape.

//main()'s path from the fetch to the instruction prologue, as one call: the fetch (with the instruction
//cache's timing and its bus-error exception), the waits for a load still in flight, the read interlock,
//and the prologue. Return values: 0 = continue to the compiled body; 1 = an exception after fetch (the
//caller runs recompilerEpilogue() and leaves uncounted); 2 = either the fetched/prefetched word did
//not match what was compiled (e.g., a prefetch promoted across a store into KSEG1) or a fetch() miss
//drained a write that invalidated this section before the word was read, so stepAfterFetch() finished
//this instruction with the epilogue already run (exit counted); 3 = same, and stepAfterFetch() left
//(exit uncounted).
auto CPU::recompilerPrelogue(u32 expectedInstruction) -> u32 {
  u32 instruction;
  bool prefetchedHit = prefetched[0].address == ipu.pc;
  if(prefetchedHit) instruction = prefetched[0].instruction;
  else {
    prefetched[0] = prefetched[1] = {};
    instruction = fetch(ipu.pc);
  }
  if(unlikely(exception())) return 1;
  if(unlikely(instruction != expectedInstruction || (!prefetchedHit && recompiler.activeInvalidated))) {
    //Finish this one instruction in the interpreter with the exact word fetch/prefetch produced, then
    //leave the block so the next run() stays in lockstep with live memory/icache.
    if(stepAfterFetch(instruction)) {
      recompiler.left = true;
      return 3;
    }
    return 2;
  }
  if(unlikely(readRemaining)) {
    u32 opcode = instruction >> 26;
    if((opcode >= 0x20 && opcode <= 0x26) || (opcode >= 0x30 && opcode <= 0x33)) {
      readHold = 0;
      if(onDieHalf && opcode == 0x23 && readRemaining > 1 && bus.isOnDie(ipu.r[instruction >> 21 & 31] + (s16)instruction)) readRemaining--;
      onDieHalf = false;
      step(readRemaining);
    }
  }
  if(unlikely((readLatency | readWritebackRemaining) && readTarget)) readInterlock(instruction);
  instructionPrologue(instruction);
  return 0;
}

//main()'s prefetches of the instructions after this one, and the exception checks around them. For a
//plain instruction the prefetch runs before the decode (the caller runs it before the compiled
//instruction's native code); for a branch or jump, the exception check after the decoded instruction
//comes first, then the prefetch of the branch target. It returns whether the CPU leaves the same way
//main() does (the epilogue and a return).
auto CPU::recompilerPrefetch(bool controlFlow) -> u32 {
  if(controlFlow) {
    if(unlikely(exception())) return true;
    if(prefetched[1].address == ipu.pd) prefetched[0] = prefetched[1];
    else fetchAhead(ipu.pd, prefetched[0]);
    fetchAhead(delay.branch[1].take ? (u32)delay.branch[1].address : ipu.pd + 4, prefetched[1]);
  } else {
    if(prefetched[1].address == ipu.pd) prefetched[0] = prefetched[1];
    else fetchAhead(ipu.pd, prefetched[0]);
    fetchAhead(ipu.pd + 4, prefetched[1]);
  }
  if(unlikely(exception())) return true;
  return false;
}

//main()'s path from fetch through prefetch(false) combined into one call for non-control-flow
//instructions in the slow body. Return codes match recompilerPrelogue(): 0 = continue to native body;
//1 = exception after fetch or prefetch (caller runs recompilerEpilogue() and exits uncounted);
//2 = mismatch/invalidation finished by stepAfterFetch() (exit counted); 3 = same, left uncounted.
auto CPU::recompilerPreloguePlain(u32 expectedInstruction) -> u32 {
  u32 status = recompilerPrelogue(expectedInstruction);
  if(unlikely(status)) return status;
  if(prefetched[1].address == ipu.pd) prefetched[0] = prefetched[1];
  else fetchAhead(ipu.pd, prefetched[0]);
  fetchAhead(ipu.pd + 4, prefetched[1]);
  if(unlikely(exception())) return 1;
  return 0;
}

//Slow-body fallback helpers for LB/LBU/LH/LHU/LW and SB/SH/SW. Match interpreter-ipu.cpp verbatim:
//note LB/LBU intentionally call load() even if read<Byte>() raised (e.g., breakpoint/bus error), whereas
//LH/LHU/LW skip load() when exception() is set.
template<u32 Size, bool Signed>
auto CPU::recompilerRead(u32 rt, u32 address) -> void {
  ++recompiler.nativeLoadStores;
  u32 data = read<Size>(address);
  if constexpr(Size != Byte) {
    if(unlikely(exception())) return;
  }
  if constexpr(Size == Byte) data = Signed ? (u32)s8(data) : (u32)u8(data);
  if constexpr(Size == Half) data = Signed ? (u32)s16(data) : (u32)u16(data);
  load(ipu.r[rt], data);
}

template<u32 Size>
auto CPU::recompilerWrite(u32 address, u32 data) -> void {
  ++recompiler.nativeLoadStores;
  write<Size>(address, data);
}

//main()'s instruction epilogue, as one call: the program counters move on, the delay slots and the
//GTE's pending writes are processed, r0 is zeroed, and a pending interrupt or exception is taken.
auto CPU::recompilerEpilogue() -> void {
  instructionEpilogue();
}

//Milestone 2A.2a: executes processDelayBranch()'s self-branch idle() wait under the exact guards
//(peek(ipu.pb) == 0, interruptEnable, !interruptsPending(), !breakpoint.active, !instruction tracer),
//performs the delay-slot shift and r0 clear, runs instructionEpilogue()'s post-idle interrupt check
//and exception.triggered clear, and returns 1 if exception.interrupt() vectored (so idleExitLabel skips
//leaveLabel and leaves Exception::trigger()'s cleared prefetched[0..1] intact), else 0.
auto CPU::recompilerIdleIfSelfBranch() -> u32 {
  ++recompiler.fastIdleExits;
  if(peek(ipu.pb) == 0 && scc.status.frame[0].interruptEnable && !exception.interruptsPending()) {
    if(!breakpoint.active && !debugger.tracer.instruction->enabled()) {
      idle();
    }
  }
  //Mirror processDelayBranch()'s delay-slot shift and instructionEpilogue()'s post-idle r0 clear and
  //interrupt check verbatim (including clearing exception.triggered).
  delay.branch[0] = delay.branch[1];
  delay.branch[1] = {};
  delay.branchPending >>= 1;
  ipu.r[0] = 0;
  u32 interrupted = 0;
  if(unlikely(exception.interruptsPending())) {
    debugger.interrupt(scc.cause.interruptPending);
    exception.interrupt();
    interrupted = 1;
  }
  if(unlikely(exception.triggered)) exception.triggered = 0;
  return interrupted;
}

//Milestone 2A.2a: the quiescent-state half of a fast-path block's entry guard. A fast block replaces the
//interpreter's per-instruction fetch/prefetch/epilogue with a batched "accruedCycles += K" and native stores,
//which is exact only while nothing else is in flight: no read in flight or pending writeback, no queued write
//to drain (whose step() would drop the section and spend cycles the batch did not account for), no multiply,
//GTE or recovery timer ticking, no instruction tracer active, and no interrupt an epilogue would take.
//delay.interrupt is deliberately not decremented here: the guard only passes when no masked-and-enabled
//interrupt is pending at all, so interruptsPending() would return 0 without touching it.
//
//Tracer handling (matching instructionPrologue() and processDelayBranch()):
//- debugger.tracer.instruction and debugger.tracer.function are gated here at runtime so toggling either
//  ON after a block (including a dynamic JR/JALR block) is already compiled takes effect immediately.
//  (Both are off by default; toggling them off resumes fast execution without recompiling.)
//- debugger.tracer.message fires only at physPC 0xa0/0xb0; emit() excludes any fast block covering
//  0x80/0xa0/0xb0/0xc0 (or statically branching to them). Because tracer.message is terminal-enabled by
//  default on desktop (debugger.cpp), excluding those exact BIOS stub PCs keeps full message fidelity
//  (including MMIO reads in messageText()) without disabling the fast path on normal RAM code.
//
//run()'s gate has already ruled out a pending load or branch delay slot, an exception, a code breakpoint,
//an isolated cache, a misaligned pc and pd != pc + 4, so those need no check here.
auto CPU::recompilerFastQuiescent() -> u32 {
  if(readRemaining | readLatency | readWritebackRemaining | readTarget | readHold) return 0;
  if(writeQueue.count | writeQueue.remaining | writeQueue.stalled) return 0;
  if(mulDivRemaining | gte.remaining | gte.lzcrDelay | gtePending.count) return 0;
  if(gte.latch.active) return 0;
  if(recoveryWait | busAccess) return 0;
  if(debugger.tracer.instruction->enabled()) return 0;
  if(debugger.tracer.function->enabled()) return 0;
  //an interrupt an epilogue would take: pending, masked and enabled. (delay.interrupt is left alone: with
  //interruptEnable clear, or nothing pending, interruptsPending() returns 0 without decrementing it.)
  if((scc.cause.interruptPending & scc.status.interruptMask) && scc.status.frame[0].interruptEnable) return 0;
  return 1;
}

//Throws away every compiled block and starts the code memory afresh. (A save state loaded, a reset, an
//option toggle: what was compiled came from memory as it was before.)
auto CPU::Recompiler::reset() -> void {
  clearSections();
  fastStore = false;
  fastLoadValue = 0;
  fastBlocksExecuted = 0;
  fastOverflowExits = 0;
  fastTargetBailouts = 0;
  fastIdleExits = 0;
  fastScratchpadOps = 0;
  fastMemBailouts = 0;
  nativeLoadStores = 0;
  if(!enabled) return;
  if(!allocator) allocator.resize(CodeMemory, bump_allocator::executable);
  if(!allocator) {
    //No memory that code may run from (a system that forbids it): the interpreter runs everything instead.
    enabled = false;
    return;
  }
  allocator.release();
  sections.resize(SectionCount);
  //Milestone 2A.2a: the tail-chain table mirrors sections[] -- one entry per section, set as its section is
  //created and cleared as it drops -- so a running fast block can find the fast block at its next program
  //counter. It is (re)filled here and kept in step by invalidate()/clearSections()/block().
  sectionTable.assign(SectionCount, nullptr);
  sectionTableData = sectionTable.data();
}

//Drops every compiled section and empties the tail-chain table with them, so no table entry can outlive the
//Section it points at. icache.cpp's cache-isolate mutations and MemoryControl::updateConfiguration() call
//this in place of sections.clear() directly. Sets activeInvalidated if a block is currently running (M1),
//matching invalidate().
auto CPU::Recompiler::clearSections() -> void {
  if(activeSection) activeInvalidated = 1;
  sections.clear();
  if(!sectionTable.empty()) std::fill(sectionTable.begin(), sectionTable.end(), nullptr);
}

//Memory changed at address, so code compiled from there may be stale: its section goes, and the next
//block from that section is compiled afresh. The instruction cache is deliberately left alone. The
//interpreter never drops a line when the RAM under it changes -- a store lands in RAM and the icache
//keeps its word until a fetch's own tag/valid check misses and reloads it -- so a block is compiled
//from what the interpreter's fetch would return at that moment (compileRead mirrors InstructionCache::
//fetch(): the line's word when its tag and valid bit match, else RAM), and dropping the line here too
//would make the recompiler see the new word a fetch after a store while the interpreter still saw the
//old one. Whoever writes RAM calls this: the CPU's write queue when a write lands, DMA, and the
//debugger. (A block still running from there is marked invalidated and leaves at the next instruction
//boundary -- M1 -- so it never runs a stale compiled word; the next block is compiled afresh.)
auto CPU::Recompiler::invalidate(u32 address) -> void {
  if(sections.empty()) return;
  //RAM modulo 2 MiB: every mirror of a word lands in the same section
  u32 physical = address & 0x1f'ffff;
  u32 index = physical >> 12;
  if(index >= RamSections) return;
  //M1: if this is the section the running block is in, mark it so the block leaves at the next
  //instruction boundary instead of running the words after this one as compiled
  if(sections[index] && sections[index].get() == activeSection) activeInvalidated = 1;
  sections[index].reset();
  //Milestone 2A.2a: keep the tail-chain table in step -- the section (and its fastBodies) is gone, so no
  //block may tail-jump into it again
  sectionTable[index] = nullptr;
}

//The section a block at address is filed in, and the word within it: the RAM's by its 2 MiB of storage
//(so every mirror lands together), the BIOS region's by its own index space (its sections are never
//dropped: the ROM is immutable).
auto CPU::Recompiler::sectionIndex(u32 address) const -> u32 {
  u32 physical = address & 0x1fff'ffff;
  if(physical <= 0x7f'ffff) return (physical & 0x1f'ffff) >> 12;
  return physical >> 12;
}

auto CPU::Recompiler::wordIndex(u32 address) const -> u32 {
  u32 physical = address & 0x1fff'ffff;
  if(physical <= 0x7f'ffff) return ((physical & 0x1f'ffff) >> 2) & (SectionWords - 1);
  return (physical >> 2) & (SectionWords - 1);
}

//Whether a block can be compiled from address: the memory CPU::fetch() reads as RAM or the BIOS (KUSEG,
//KSEG0 and KSEG1; the RAM window by the RAM size register, the BIOS by its 512 KiB). MMIO, the
//scratchpad and unmapped space are interpreted.
auto CPU::Recompiler::compilable(u32 address) const -> bool {
  u32 segment = address >> 29;
  if(segment != 0 && segment != 4 && segment != 5) return false;
  u32 physical = address & 0x1fff'ffff;
  if(segment == 5) {
    if(address <= (0xa000'0000 | memory.ramLimit)) return true;
    return address >= 0xbfc0'0000;
  }
  if(physical <= memory.ramLimit) return true;
  return physical >= 0x1fc0'0000;
}

//The instruction word at address, as a fetch would return it, without spending the fetch's cycles and
//without loading the instruction cache: a block is compiled from what a fetch would give. The line's
//word when its tag and valid bit match (as InstructionCache::fetch() does), else RAM or the BIOS
//directly (as fetchSlow() reads them, per memory.cpp's and icache.cpp's own cases).
auto CPU::Recompiler::compileRead(u32 address) const -> u32 {
  u32 segment = address >> 29;
  u32 physical = address & 0x1fff'ffff;
  if(segment == 5) {
    //KSEG1: fetch() reads RAM (or the BIOS) directly, never the instruction cache (memory.cpp)
    if(address <= (0xa000'0000 | memory.ramLimit)) return self.ram.read<Word>(address);
    if(address >= 0xbfc0'0000) return bios.read<Word>(address);
    return 0;
  }
  if(segment != 0 && segment != 4) return 0;
  //KUSEG and KSEG0: fetch() goes through the instruction cache for ALL cached regions (RAM and BIOS alike)
  auto& line = self.icache.lines[address >> 4 & 0xff];
  if(line.tag == (address & CPU::InstructionCache::TagMask) && (line.valid & (1u << (address >> 2 & 3)))) {
    return line.words[address >> 2 & 3];
  }
  if((address & 0x7fff'ffff) <= 0x007f'ffff) return self.ram.read<Word>(address);
  if(physical >= 0x1fc0'0000) return bios.read<Word>(address);
  return 0;
}

//Runs one block, or one instruction in the interpreter where no block can start or run; returns how
//many instructions ran. Blocks start with nothing pending: not between a branch and its delay slot
//(there, pd isn't pc + 4), not at a misaligned address, not with a load or branch delay slot, an
//exception, a code breakpoint or an isolated cache outstanding, and not from memory a block can't be
//compiled from. The tracers need no gate: instructionPrologue and instructionEpilogue -- which the
//block runs per instruction -- call them exactly as the interpreter's loop does. The interpreter takes
//the steps listed here itself.
auto CPU::Recompiler::run() -> u32 {
  auto& ipu = self.ipu;
  executed = 0;
  left = false;
  activeInvalidated = 0;
  activeSection = nullptr;

  if(ipu.pd != ipu.pc + 4 || (ipu.pc & 3) || self.delay.loadPending || self.delay.branchPending
  || self.exception.triggered || self.breakpoint.active || self.scc.status.cache.isolate
  || !compilable(ipu.pc)) {
    left = self.stepOnce();
    if(!left) executed = 1;
    return executed;
  }

  if(sections.empty()) reset();
  if(!enabled || !isNative(compileRead(ipu.pc))) {
    //the interpreter runs everything, and a block of one helper instruction is not worth compiling
    left = self.stepOnce();
    if(!left) executed = 1;
    return executed;
  }

  auto code = block(ipu.pc);
  //M1: record the section this block runs in, so a queued write or DMA that drains during the block's
  //step() and drops this section can tell the running block to leave at the next instruction boundary
  activeSection = sections[sectionIndex(ipu.pc)].get();
  ((void (*)(CPU*))code)(&self);
  activeSection = nullptr;
  return executed;
}

//Finds the compiled block starting at address, compiling it first if there isn't one yet.
auto CPU::Recompiler::block(u32 address) -> u8* {
  //Out of room for new code: start over.
  if(allocator.available() < 1_MiB) reset();

  u32 index = sectionIndex(address);
  //B4: KUSEG, KSEG0, KSEG1 and the RAM's mirrors of one physical page share a section index but not a
  //fetch behaviour (KSEG1 bypasses the icache; the icache tags carry the segment and mirror bits), so a
  //section compiled for one virtual page is dropped and recompiled for another, rather than letting one
  //view's code leak into another's
  u32 virtualBase = address & 0xffff'f000;
  auto& section = sections[index];
  if(section && section->virtualBase != virtualBase) {
    section.reset();
    sectionTable[index] = nullptr;
  }
  if(!section) {
    section = std::make_unique<Section>();
    section->virtualBase = virtualBase;
    //Milestone 2A.2a: publish the section to the tail-chain table as soon as it exists
    sectionTable[index] = section.get();
  }
  u32 word = wordIndex(address);
  auto& code = section->blocks[word];
  //Milestone 2A.2a: emit() also fills in the word's fast-path body (section->fastBodies[word]), for other
  //fast blocks to tail-jump to, or leaves it nullptr when the block is not fast-eligible
  if(!code) code = emit(address, section->fastBodies[word]);
  return code;
}

//Compiles the block starting at address: instructions up to a branch and its delay slot, up to an
//instruction the interpreter must run (a helper, which ends the block), up to the end of the section,
//or up to MaxBlock. Returns the function run() calls, and in fastBody where that block's fast-path body
//begins (past its prologue) for other fast blocks to tail-jump to, or nullptr when it has no fast path.
//
//Two bodies share one function -- and one beginFunction() register layout, so the frame any block's
//prologue makes serves every other block's body and epilogue, and a block tail-jumps to any other's body:
//
//The slow body (Milestone 2A.1, below) runs each instruction through main()'s own paths around its
//compiled body -- recompilerPrelogue(), recompilerPrefetch(), the body, recompilerEpilogue() -- three
//calls per instruction, exact for any state.
//
//The fast body (Milestone 2A.2a) runs a block of pure-integer native instructions -- straight, or ending
//in a native branch and its native non-branch delay slot -- with no calls at all around them, when the
//whole block can prove it is safe to: every instruction in cached RAM with its instruction-cache line
//live and agreeing with RAM (so a fetchAhead is a one-cycle icache hit, never fetchSlow()'s bus
//transaction), the CPU quiescent (bus, GTE, tracers, interrupts all idle), the prefetched words matching
//the block's, and cyclesUntilForcedSync strictly greater than the block's length (so the batched
//`accruedCycles += K` never crosses a forced-sync boundary mid-block). It mirrors each instruction's
//prologue and epilogue with native stores -- the pipeline register, ipu.pb/pc/pd, the delay-slot shift --
//so the state a block leaves is bit-for-bit what the interpreter's would be, and it tail-chains to the
//fast block at its next program counter (or returns to run() when the yield budget is spent, the chain
//target is not compiled, or a cold instruction-cache line sends it back to the slow path).
//
//A block that is not fast-eligible, or whose fast guard fails at run time, runs the slow body exactly as
//Milestone 2A.1 did, so the interpreter remains the reference the two are tested against.
auto CPU::Recompiler::emit(u32 address, u8*& fastBody) -> u8* {
  static_assert(sizeof(CPU::InstructionCache::Line) == 24);
  static_assert(sizeof(void*) == 8);
  static_assert(std::is_standard_layout_v<Section>);
  //5 scratch registers (R0..R4) are required: emitTargetCheck() clobbers R0..R3 while nextPC lives in R4.
  beginFunction(1, 3, 5);
  fastBody = nullptr;

  //===== analyze the block =====
  //Scan it exactly as the slow body below does, recording each instruction's address, word and role, so
  //the fast body and the slow body are compiled from one reading of memory and can never disagree.
  enum class Role : u8 { Native, Branch, DelayNative, DelayBranch, Helper };
  struct Instr { u32 address; u32 word; Role role; };
  std::vector<Instr> instrs;
  {
    u32 scanAddress = address;
    while(true) {
      u32 instruction = compileRead(scanAddress);
      if(isBranch(instruction)) {
        instrs.push_back({scanAddress, instruction, Role::Branch});
        u32 slot = scanAddress + 4;
        //a branch at the end of a section has its delay slot in the next section, which the slow body runs
        //through stepOnce(); record it as a helper so neither body compiles across the section boundary
        bool slotCompilable = ((slot & (SectionSize - 1)) != 0) && compilable(slot);
        u32 slotInstruction = slotCompilable ? compileRead(slot) : 0;
        if(slotCompilable && isNative(slotInstruction) && !isBranch(slotInstruction))
          instrs.push_back({slot, slotInstruction, Role::DelayNative});
        else if(slotCompilable && isBranch(slotInstruction))
          instrs.push_back({slot, slotInstruction, Role::DelayBranch});
        else
          instrs.push_back({slot, 0, Role::Helper});
        break;
      }
      if(isNative(instruction)) {
        instrs.push_back({scanAddress, instruction, Role::Native});
        scanAddress += 4;
        if((scanAddress & (SectionSize - 1)) == 0 || instrs.size() >= MaxBlock) break;
        continue;
      }
      instrs.push_back({scanAddress, 0, Role::Helper});
      break;
    }
  }
  u32 numInstrs = (u32)instrs.size();

  //The fast block is the longest prefix of native, non-multiply/divide instructions, optionally completed
  //by a branch and its native non-branch delay slot. It stops before the first helper, multiply/divide,
  //or branch whose delay slot is not a plain native instruction.
  auto isMulDiv = [](u32 word) -> bool {
    return (word >> 26) == 0 && (word & 0x3f) >= 0x18 && (word & 0x3f) <= 0x1b;  //mult, multu, div, divu
  };
  u32 fastK = 0;
  s32 fastBranch = -1;   //index of the branch in the fast block, or -1 for a straight block
  for(u32 i = 0; i < numInstrs; i++) {
    const Instr& in = instrs[i];
    if(in.role == Role::Helper || isMulDiv(in.word)) { fastK = i; break; }
    if(in.role == Role::Branch) {
      if(i + 1 < numInstrs && instrs[i + 1].role == Role::DelayNative && !isMulDiv(instrs[i + 1].word)) {
        fastK = i + 2;
        fastBranch = (s32)i;
      } else {
        fastK = i;  //branch-in-delay-slot, helper delay slot, or mul/div delay slot: stop before the branch
      }
      break;
    }
    fastK = i + 1;  //Native or DelayNative in a straight run
  }

  //Milestone 2A.2a compile-time eligibility. Every fast-block address and its two lookahead words must be
  //in cached KUSEG/KSEG0 RAM with no stale instruction cache: a live line that disagrees with RAM would
  //make the block's compiled word differ from what a fetch returns, so such a block takes the slow path.
  //BIOS stub PCs (0x80/0xa0/0xb0/0xc0) are excluded so message/function tracers always run there.
  auto isTracerStubPC = [](u32 a) -> bool {
    u32 phys = a & 0x1fff'ffff;
    return phys == 0x80 || phys == 0xa0 || phys == 0xb0 || phys == 0xc0;
  };
  bool fastEligible = fastK >= 1;
  u32 cyclesAt[MaxBlock + 1] = {};
  for(u32 i = 0; i < fastK; i++) {
    cyclesAt[i + 1] = cyclesAt[i] + 1 + (isStore(instrs[i].word) ? 1 : 0);
    //Loads into r0 are rare; exclude them from fast blocks to avoid r0 load-delay-slot edge cases.
    if(isLoad(instrs[i].word) && (instrs[i].word >> 16 & 31) == 0) fastEligible = false;
  }
  u32 fastCycles = cyclesAt[fastK];
  u32 fallthrough = address + fastK * 4;   //the static nextPC: A_k, the address after the fast block
  bool dynamicTarget = false;              //the branch target comes from a register (jr/jalr), not an immediate
  u32 staticTarget = 0;
  bool fastBootSensitive = false;          //a branch can reach 0x8003'0000, which sets fastBooted (an interpreter path)
  if(fastEligible) {
    //every instruction address, and the fallthrough pair a straight or conditional-branch block prefetches
    u32 checkFrom = 0, checkTo = fastK;    //A_0 .. A_{k-1}
    if(fastBranch < 0 || (instrs[fastBranch].word >> 26) == 0x04 || (instrs[fastBranch].word >> 26) == 0x05
    || (instrs[fastBranch].word >> 26) == 0x06 || (instrs[fastBranch].word >> 26) == 0x07
    || (instrs[fastBranch].word >> 26) == 0x01) checkTo = fastK + 2;  //a conditional branch may fall through: A_k, A_{k+1}
    for(u32 i = checkFrom; i < checkTo; i++) {
      u32 a = i < fastK ? instrs[i].address : fallthrough + (i - fastK) * 4;
      u32 segment = a >> 29;
      if((segment != 0 && segment != 4) || (a & 0x7fff'ffff) > memory.ramLimit) { fastEligible = false; break; }
      if(i < fastK && isTracerStubPC(a)) { fastEligible = false; break; }
      //no stale icache: a live line must agree with RAM, or the compiled word is not what a fetch returns
      auto& line = self.icache.lines[a >> 4 & 0xff];
      u32 wordIndex = a >> 2 & 3;
      if(line.tag == (a & CPU::InstructionCache::TagMask) && (line.valid & (1u << wordIndex))) {
        if(line.words[wordIndex] != self.ram.read<Word>(a)) { fastEligible = false; break; }
      }
    }
  }
  if(fastEligible && fastBranch >= 0) {
    u32 branchWord = instrs[fastBranch].word;
    u32 branchAddress = instrs[fastBranch].address;
    u32 opcode = branchWord >> 26;
    //the branch's target: an immediate for j/jal/beq..bgtz/regimm, a register for jr/jalr
    if(opcode == 0x02 || opcode == 0x03) {          //j, jal
      staticTarget = (instrs[fastBranch].address + 4 & 0xf000'0000) | ((branchWord & 0x03ff'ffff) << 2);
    } else if(opcode == 0x01) {                      //regimm: PD + (imm << 2), PD = the delay slot
      staticTarget = (branchAddress + 4) + (s32(s16(branchWord)) << 2);
    } else if(opcode >= 0x04 && opcode <= 0x07) {    //beq, bne, blez, bgtz: PD + (imm << 2)
      staticTarget = (branchAddress + 4) + (s32(s16(branchWord)) << 2);
    } else {                                          //jr, jalr: the target is a register
      dynamicTarget = true;
    }
    //a self-branch (target == the branch's own address) with a zero delay slot idles -- processDelayBranch()'s
    //idle() is an interpreter path, so a static self-branch is not fast-eligible; a dynamic one is checked at
    //run time against the branch's own address.
    if(!dynamicTarget && staticTarget == branchAddress && instrs[fastK - 1].word == 0) fastEligible = false;
    //a taken branch targeting a BIOS tracer stub (0x80/0xa0/0xb0/0xc0) must run debugger.function()/message()
    if(!dynamicTarget && isTracerStubPC(staticTarget)) fastEligible = false;
    //the BIOS fast-boot trigger: a branch that can reach 0x8003'0000 while !fastBooted sets it (and may
    //redirect through r31) -- an interpreter path, so such a block is not fast-eligible until fastBooted.
    if(!dynamicTarget && staticTarget == 0x8003'0000) fastBootSensitive = true;
    if(dynamicTarget) fastBootSensitive = true;  //jr/jalr: the target is any register value, 0x8003'0000 included
  }
  if(fastEligible && fastBootSensitive && !self.fastBooted) fastEligible = false;


  //===== the fast path =====
  //Labels and pending jumps: the guard's failures jump forward to the slow body (bound when it is emitted),
  //and the chained entry's failures jump forward to the bail (bound likewise).
  std::vector<sljit_jump*> guardFail, chainFail;
  sljit_label* fastBodyLabel = nullptr;
  sljit_label* chainedLabel = nullptr;

  //Emits the runtime check that address's instruction-cache line holds its word -- the tag matches and the
  //word's valid bit is set -- jumping to `fails` when it does not. For a compile-time address the line's
  //offset is a constant; the tag and the valid bit are compared against constants derived from address.
  auto lineValid = [&](u32 a, std::vector<sljit_jump*>& fails) -> void {
    u32 index = a >> 4 & 0xff;
    u32 word = a >> 2 & 3;
    sljit_s32 lineBase = (sljit_s32)((const u8*)&self.icache.lines - (const u8*)&self);
    sljit_s32 tagAt = lineBase + index * (sljit_s32)sizeof(CPU::InstructionCache::Line)
                   + (sljit_s32)((const u8*)&self.icache.lines[0].tag - (const u8*)&self.icache.lines[0]);
    sljit_s32 validAt = lineBase + index * (sljit_s32)sizeof(CPU::InstructionCache::Line)
                     + (sljit_s32)((const u8*)&self.icache.lines[0].valid - (const u8*)&self.icache.lines[0]);
    mem tagMem(sreg(0), tagAt);
    fails.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32,
      tagMem.fst, tagMem.snd, imm(a & CPU::InstructionCache::TagMask).fst, imm(a & CPU::InstructionCache::TagMask).snd));
    mov32_u8(reg(0), mem(sreg(0), validAt));
    and32(reg(0), reg(0), imm(1u << word));
    fails.push_back(cmp32_jump(reg(0), imm(0), flag_eq));
  };

  if(fastEligible) {
    //--- the unchained entry: run() lands here. Set up the run's registers, then prove the block can run
    //fast; anything else falls to the slow body. S1 counts the instructions this run has executed (so a
    //chained run reports its whole total to main()), S2 is how many it may execute before main() must be
    //returned to -- the yield budget, 512 less what main() has already counted.
    mov32(sreg(1), imm(0));                                   //S1 = totalExecuted = 0
    mov32(reg(0), field(&self.instructionsSinceYield));
    guardFail.push_back(sljit_emit_cmp(compiler, SLJIT_GREATER_EQUAL | SLJIT_32,
      reg(0).fst, reg(0).snd, imm(512).fst, imm(512).snd));   //defensive: if isy >= 512, take slow path
    mov32(reg(1), imm(512));
    sub32(reg(1), reg(1), reg(0));                            //S2 = 512 - instructionsSinceYield (1..512)
    mov32(sreg(2), reg(1));
    //Never overshoot main()'s 512-instruction yield boundary: if fewer than fastK instructions remain in
    //this window, fall through to this block's own slow body, whose endInstruction() exits cleanly at
    //exactly 512 without compiling throwaway blocks at every 4-byte offset.
    guardFail.push_back(sljit_emit_cmp(compiler, SLJIT_LESS | SLJIT_32,
      reg(1).fst, reg(1).snd, imm((sljit_sw)(s32)fastK).fst, imm((sljit_sw)(s32)fastK).snd));

    //the quiescent-state half: bus, GTE, instruction tracer, interrupts all idle (recompilerFastQuiescent),
    //and the prefetched words the block was compiled from still standing -- a fast block reads no fetch, so
    //a prefetched word that moved means the memory under it moved too
    callf(&CPU::recompilerFastQuiescent);
    guardFail.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 0));
    u32 a0 = instrs[0].address, a1 = a0 + 4;
    u32 ins0 = instrs[0].word;
    u32 ins1 = compileRead(a1);
    guardFail.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32,
      field(&self.prefetched[0].address).fst, field(&self.prefetched[0].address).snd,
      imm(a0).fst, imm(a0).snd));
    guardFail.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32,
      field(&self.prefetched[0].instruction).fst, field(&self.prefetched[0].instruction).snd,
      imm(ins0).fst, imm(ins0).snd));
    guardFail.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32,
      field(&self.prefetched[1].address).fst, field(&self.prefetched[1].address).snd,
      imm(a1).fst, imm(a1).snd));
    guardFail.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32,
      field(&self.prefetched[1].instruction).fst, field(&self.prefetched[1].instruction).snd,
      imm(ins1).fst, imm(ins1).snd));

    //cyclesUntilForcedSync (s32) must be strictly greater than the block's total cycle cost (fastK plus
    //+1 per scratchpad store), so batched cycle accounting never crosses a forced-sync boundary mid-block
    guardFail.push_back(sljit_emit_cmp(compiler, SLJIT_SIG_LESS_EQUAL | SLJIT_32,
      field(&self.cyclesUntilForcedSync).fst, field(&self.cyclesUntilForcedSync).snd,
      imm((sljit_sw)(s32)fastCycles).fst, imm((sljit_sw)(s32)fastCycles).snd));

    //every fetchAhead the block would run must be a one-cycle icache hit, never fetchSlow()'s bus
    //transaction: the straight-run lookahead words A_2 .. A_{k+1}, or for a branch block the prefix's
    //A_2 .. A_{k-1} (its target's words are checked inside the body, once the target is known). For a
    //1-instruction straight block (fastK == 1), also check A_1 so the leave path's icache read is live.
    u32 lookaheadFrom = (fastBranch < 0 && fastK == 1) ? 1 : 2;
    u32 lookaheadTo = fastBranch >= 0 ? fastK - 1 : fastK + 1;
    for(u32 i = lookaheadFrom; i <= lookaheadTo; i++) {
      u32 a = i < fastK ? instrs[i].address : fallthrough + (i - fastK) * 4;
      lineValid(a, guardFail);
    }

    //--- the fast body, reached by falling through a passed guard or by a chained block's jump ---
    fastBodyLabel = sljit_emit_label(compiler);
    //a diagnostic only: the parity suite reads fastBlocksExecuted to prove the fast path ran at all
    mov64(reg(0), field(&self.recompiler.fastBlocksExecuted));
    add64(reg(0), reg(0), imm(1));
    mov64(field(&self.recompiler.fastBlocksExecuted), reg(0));

  //--- fast-body helpers ---
  //The runtime check that a register-held address is a cached, aligned RAM word whose instruction-cache
  //line is live -- aligned, segment 0/4, inside the RAM window, and its line's tag matching with its
  //word's valid bit set. Each failure jumps to the next entry of `fails`. This is what lets the block's
  //batched one-cycle-per-fetchAhead accounting stand: a miss here would be fetchSlow()'s bus transaction
  //instead of the icache hit the batch assumed.
  auto emitTargetCheck = [&](reg ar, std::vector<sljit_jump*>& fails) -> void {
    const sljit_s32 linesAt = (sljit_s32)((const u8*)&self.icache.lines - (const u8*)&self);
    const sljit_s32 tagAt = (sljit_s32)((const u8*)&self.icache.lines[0].tag - (const u8*)&self.icache.lines[0]);
    const sljit_s32 validAt = (sljit_s32)((const u8*)&self.icache.lines[0].valid - (const u8*)&self.icache.lines[0]);
    mov32(reg(0), ar);                                                     //R0 = the address; R's are free below
    mov32(reg(1), reg(0)); and32(reg(1), reg(1), imm(3));
    fails.push_back(cmp32_jump(reg(1), imm(0), flag_ne));                   //4-byte aligned
    mov32(reg(1), reg(0)); and32(reg(1), reg(1), imm(0x6000'0000));
    fails.push_back(cmp32_jump(reg(1), imm(0), flag_ne));                   //segment 0 or 4 (bits 29-30 clear)
    mov32(reg(1), reg(0)); and32(reg(1), reg(1), imm(0x7fff'ffff));
    mov64(reg(2), imm((sljit_sw)&memory.ramLimit));
    mov32(reg(2), mem(reg(2), 0));
    fails.push_back(sljit_emit_cmp(compiler, SLJIT_GREATER | SLJIT_32,
      reg(1).fst, reg(1).snd, reg(2).fst, reg(2).snd));                      //(addr & 0x7fff'ffff) <= ramLimit
    //the line: index = (addr >> 4) & 0xff, &lines[index] = S0 + linesAt + index * sizeof(Line) (24 bytes)
    mov32(reg(1), reg(0)); lshr32(reg(1), reg(1), imm(4)); and32(reg(1), reg(1), imm(0xff));
    mov32(reg(2), reg(1)); shl32(reg(2), reg(2), imm(4));                    //index * 16
    mov32(reg(3), reg(1)); shl32(reg(3), reg(3), imm(3));                    //index * 8
    add32(reg(2), reg(2), reg(3));                                            //index * 24
    lea(reg(3), sreg(0), linesAt);
    mov64_u32(reg(2), reg(2));
    add64(reg(3), reg(3), reg(2));                                            //R3 = &lines[index]
    mov32(reg(2), reg(0)); and32(reg(2), reg(2), imm(CPU::InstructionCache::TagMask));
    fails.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32,
      mem(reg(3), tagAt).fst, mem(reg(3), tagAt).snd, reg(2).fst, reg(2).snd));
    mov32_u8(reg(2), mem(reg(3), validAt));
    mov32(reg(1), reg(0)); lshr32(reg(1), reg(1), imm(2)); and32(reg(1), reg(1), imm(3));
    mov32(reg(0), imm(1)); shl32(reg(0), reg(0), reg(1)); and32(reg(2), reg(2), reg(0));
    fails.push_back(cmp32_jump(reg(2), imm(0), flag_eq));
  };

  //The fast body's per-instruction overflow and memory-bailout exits, plus static load-delay tracking.
  struct FastOverflow { sljit_jump* jump; u32 index; u32 prevPendingLoad; };
  struct FastMemBail { std::vector<sljit_jump*> jumps; u32 index; u32 prevPendingLoad; };
  std::vector<FastOverflow> overflowExits;
  std::vector<FastMemBail> memBails;
  u32 pendingLoadReg = 0;

  auto emitCommitPendingLoad = [&](u32 regIdx) -> void {
    if(!regIdx) return;
    mov32(reg(0), field(&self.recompiler.fastLoadValue));
    mov32(gpr(regIdx), reg(0));
  };

  auto emitMaterializePendingLoad = [&](u32 regIdx) -> void {
    if(!regIdx) return;
    lea(reg(1), sreg(0), (const u8*)&self.ipu.r[regIdx] - (const u8*)&self);
    mov64(field(&self.delay.load[0].target), reg(1));
    mov32(reg(0), field(&self.recompiler.fastLoadValue));
    mov32(field(&self.delay.load[0].source), reg(0));
    mov32_u8(field(&self.delay.loadPending), imm(1));
  };

  //One fast instruction: its prologue (the pipeline register an overflow's trigger() reads for
  //coprocessorError, so it must hold this instruction before the body), its body (inline scratchpad
  //load/store with memBail fallback, or emitNative in fastStore form), its overflow check, and
  //compile-time static load-delay slot commit/override tracking.
  auto emitFastInstruction = [&](u32 i, bool collectOverflow) -> void {
    const Instr& in = instrs[i];
    u32 word = in.word;
    u32 prevPendingLoad = pendingLoadReg;
    mov32(field(&self.pipeline.address), imm(in.address));
    mov32(field(&self.pipeline.instruction), imm(word));

    if(isLoad(word)) {
      u32 opcode = word >> 26;
      u32 rs = word >> 21 & 31;
      u32 rt = word >> 16 & 31;
      s16 imm16 = s16(word);
      u32 size = (opcode == 0x20 || opcode == 0x24) ? Byte : (opcode == 0x21 || opcode == 0x25) ? Half : Word;
      bool isSigned = (opcode == 0x20 || opcode == 0x21 || opcode == 0x23);

      std::vector<sljit_jump*> bails;
      mov32(reg(0), gpr(rs));
      add32(reg(0), reg(0), imm(imm16));
      mov32(reg(1), reg(0));
      and32(reg(1), reg(1), imm(0x7fff'fc00));
      bails.push_back(cmp32_jump(reg(1), imm(0x1f80'0000), flag_ne));
      if(size == Half) {
        mov32(reg(1), reg(0));
        and32(reg(1), reg(1), imm(1));
        bails.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
      } else if(size == Word) {
        mov32(reg(1), reg(0));
        and32(reg(1), reg(1), imm(3));
        bails.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
      }
      memBails.push_back({std::move(bails), i, prevPendingLoad});

      //Match beginBusTransaction(): clear onDieHalf unconditionally on every scratchpad read.
      static_assert(sizeof(self.onDieHalf) == 1);
      mov32_u8(field(&self.onDieHalf), imm(0));
      and32(reg(1), reg(0), imm(0x3ff));
      mov64_u32(reg(1), reg(1));
      mov64(reg(2), field(&self.scratchpad.data));
      add64(reg(2), reg(2), reg(1));
      if(size == Byte) {
        if(isSigned) mov32_s8(reg(0), mem(reg(2), 0));
        else         mov32_u8(reg(0), mem(reg(2), 0));
      } else if(size == Half) {
        if(isSigned) mov32_s16(reg(0), mem(reg(2), 0));
        else         mov32_u16(reg(0), mem(reg(2), 0));
      } else {
        mov32(reg(0), mem(reg(2), 0));
      }
      mov64(reg(1), field(&self.recompiler.fastScratchpadOps));
      add64(reg(1), reg(1), imm(1));
      mov64(field(&self.recompiler.fastScratchpadOps), reg(1));
      if(prevPendingLoad && prevPendingLoad != rt) {
        mov32(reg(1), field(&self.recompiler.fastLoadValue));
        mov32(gpr(prevPendingLoad), reg(1));
      }
      mov32(field(&self.recompiler.fastLoadValue), reg(0));
      pendingLoadReg = rt;
      return;
    }

    if(isStore(word)) {
      u32 opcode = word >> 26;
      u32 rs = word >> 21 & 31;
      u32 rt = word >> 16 & 31;
      s16 imm16 = s16(word);
      u32 size = opcode == 0x28 ? Byte : opcode == 0x29 ? Half : Word;

      std::vector<sljit_jump*> bails;
      mov32(reg(0), gpr(rs));
      add32(reg(0), reg(0), imm(imm16));
      mov32(reg(1), reg(0));
      and32(reg(1), reg(1), imm(0x7fff'fc00));
      bails.push_back(cmp32_jump(reg(1), imm(0x1f80'0000), flag_ne));
      if(size == Half) {
        mov32(reg(1), reg(0));
        and32(reg(1), reg(1), imm(1));
        bails.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
      } else if(size == Word) {
        mov32(reg(1), reg(0));
        and32(reg(1), reg(1), imm(3));
        bails.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
      }
      memBails.push_back({std::move(bails), i, prevPendingLoad});

      and32(reg(1), reg(0), imm(0x3ff));
      mov64_u32(reg(1), reg(1));
      mov64(reg(2), field(&self.scratchpad.data));
      add64(reg(2), reg(2), reg(1));
      mov32(reg(0), gpr(rt));
      if(size == Byte)      mov32_u8(mem(reg(2), 0), reg(0));
      else if(size == Half) mov32_u16(mem(reg(2), 0), reg(0));
      else                  mov32(mem(reg(2), 0), reg(0));
      mov32(field(&self.ioPoll.address), imm(0));
      mov32(field(&self.ioPoll.pc), imm(0));
      mov32(field(&self.ioPoll.count), imm(0));
      mov64(reg(1), field(&self.recompiler.fastScratchpadOps));
      add64(reg(1), reg(1), imm(1));
      mov64(field(&self.recompiler.fastScratchpadOps), reg(1));
      emitCommitPendingLoad(prevPendingLoad);
      pendingLoadReg = 0;
      return;
    }

    fastStore = true;
    emitNative(word);
    fastStore = false;
    if(collectOverflow) {
      u32 opcode = word >> 26, funct = word & 0x3f;
      if(opcode == 0x08 || (opcode == 0 && (funct == 0x20 || funct == 0x22))) {  //addi, add, sub
        mov32_u8(reg(0), field(&self.exception.triggered));
        overflowExits.push_back({cmp32_jump(reg(0), imm(0), flag_ne), i, prevPendingLoad});
      }
    }
    if(prevPendingLoad && nativeDestReg(word) != prevPendingLoad) {
      emitCommitPendingLoad(prevPendingLoad);
    }
    pendingLoadReg = 0;
  };

  //One fast instruction's epilogue mirror: instructionEpilogue() moves ipu.pb <- pc, ipu.pc <- pd and
  //ipd <- pd + 4; with this block's constants that is pb <- A_i, pc <- A_i + 4, pd <- A_i + 8. r0 and the
  //delay slots are left to the block's exit and to the branch's own epilogue below.
  auto emitFastEpilogue = [&](u32 i) -> void {
    u32 a = instrs[i].address;
    mov32(field(&self.ipu.pb), imm(a));
    mov32(field(&self.ipu.pc), imm(a + 4));
    mov32(field(&self.ipu.pd), imm(a + 8));
  };

  //The straight-run prefix: every native, non-multiply/divide instruction before the branch, or the whole
  //block for a straight block. Each leaves the program counters where the next one expects them.
  u32 prefixEnd = fastBranch >= 0 ? (u32)fastBranch : fastK;
  for(u32 i = 0; i < prefixEnd; i++) {
    emitFastInstruction(i, true);
    emitFastEpilogue(i);
  }

  //The branch and its delay slot. The target and whether it takes are computed and recorded in
  //delay.branch[1] first, so the target's line can be checked before the link register -- which for
  //JALR rd == rs or BLTZAL/BGEZAL rs == 31 is also the branch's input -- is written.
  u32 branchAddress = 0, delayAddress = 0, branchLink = 0, branchPrevPendingLoad = 0;
  std::vector<sljit_jump*> targetFails;
  std::vector<sljit_jump*> idleExitJumps;
  sljit_label* targetBadLabel = nullptr;
  if(fastBranch >= 0) {
    branchAddress = instrs[fastBranch].address;
    delayAddress = instrs[fastBranch + 1].address;
    u32 branchWord = instrs[fastBranch].word;
    branchPrevPendingLoad = pendingLoadReg;

    mov32(field(&self.pipeline.address), imm(branchAddress));
    mov32(field(&self.pipeline.instruction), imm(branchWord));
    branchLink = emitBranchCompute(branchWord);   //R0 = target, R1 = take
    emitBranchStore(reg(0), reg(1));              //delay.branch[1] <- {slot, take, target}; branchPending = 2

    //nextPC = take ? target : the fallthrough; its line and the line after it must be live.
    //emitTargetCheck() clobbers R0~R3, so nextPC is held in R4 -- which it never touches -- across both
    //checks and the second address is recomputed from it. Passing reg(3) to the second call would read
    //the first call's leftover R3 (a CPU offset, not nextPC + 4) and fail its tag test.
    mov32(reg(2), imm(fallthrough));
    cmp32(reg(1), imm(0), set_z);
    cmov32(reg(2), reg(0), reg(2), flag_ne);      //R2 = nextPC
    mov32(reg(4), reg(2));                        //R4 = nextPC (survives emitTargetCheck)
    emitTargetCheck(reg(2), targetFails);
    add32(reg(4), reg(4), imm(4));                //R4 = nextPC + 4
    emitTargetCheck(reg(4), targetFails);

    //the link address PD + 4, with the fast (bare) store, on the checked-pass path only
    if(branchLink) {
      mov32(reg(2), field(&self.ipu.pd));
      add32(reg(2), reg(2), imm(4));
      fastStore = true; emitStoreFast(branchLink, reg(2)); fastStore = false;
    }
    if(branchPrevPendingLoad && branchPrevPendingLoad != branchLink) {
      emitCommitPendingLoad(branchPrevPendingLoad);
    }
    pendingLoadReg = 0;

    //the branch's epilogue mirror: pb/pc/pd move on, then processDelayBranch(). delay.branch[0] is empty
    //here, so there is no idle check; a taken branch points pd at its target; the shift moves
    //delay.branch[1] to [0] and leaves branchPending = 1 for the delay slot's epilogue.
    mov32(field(&self.ipu.pb), imm(branchAddress));
    mov32(field(&self.ipu.pc), imm(delayAddress));
    mov32(field(&self.ipu.pd), imm(delayAddress + 4));
    mov32_u8(reg(0), field(&self.delay.branch[1].take));
    auto noTake = cmp32_jump(reg(0), imm(0), flag_eq);
    mov32(reg(1), field(&self.delay.branch[1].address));
    mov32(field(&self.ipu.pd), reg(1));
    setLabel(noTake);
    mov32_u8(reg(0), field(&self.delay.branch[1].slot));    mov32_u8(field(&self.delay.branch[0].slot), reg(0));
    mov32_u8(reg(0), field(&self.delay.branch[1].take));    mov32_u8(field(&self.delay.branch[0].take), reg(0));
    mov32(reg(0), field(&self.delay.branch[1].address));    mov32(field(&self.delay.branch[0].address), reg(0));
    mov32_u8(field(&self.delay.branch[1].slot), imm(0));
    mov32_u8(field(&self.delay.branch[1].take), imm(0));
    mov32(field(&self.delay.branch[1].address), imm(0));
    mov32_u8(field(&self.delay.branchPending), imm(1));

    //the delay slot: its prologue, body and overflow check, then its epilogue mirror. processDelayBranch()
    //here checks the self-branch idle loop -- a dynamic branch taken to its own address with a zero delay
    //slot idles, an interpreter path the block leaves to recompilerIdle() -- then empties the slots.
    emitFastInstruction(fastK - 1, true);
    mov32(field(&self.ipu.pb), imm(delayAddress));
    mov32(reg(0), field(&self.ipu.pd));          //R0 = nextPC (the branch's epilogue pointed pd at it)
    mov32(field(&self.ipu.pc), reg(0));
    add32(reg(0), reg(0), imm(4));
    mov32(field(&self.ipu.pd), reg(0));
    if(instrs[fastK - 1].word == 0 && dynamicTarget) {
      //a zero delay slot on a dynamic branch can idle: taken, to the branch's own address, with interrupts
      //enabled. Static self-branches with a zero delay slot are already excluded from fastEligible.
      mov32_u8(reg(0), field(&self.delay.branch[0].take));
      auto noIdle = cmp32_jump(reg(0), imm(0), flag_eq);
      mov32(reg(1), field(&self.delay.branch[0].address));
      auto notSelf = cmp32_jump(reg(1), imm(branchAddress), flag_ne);
      mov32_u8(reg(1), field(&self.scc.status.frame[0].interruptEnable));
      auto noEnable = cmp32_jump(reg(1), imm(0), flag_eq);
      //Jump to the cold idle exit: bank fastK cycles ONCE before idle(), run recompilerIdleIfSelfBranch(),
      //clear delay.branch[0]/branchPending/r[0], and leave without chaining or double-counting fastK.
      idleExitJumps.push_back(jump());
      auto afterIdle = sljit_emit_label(compiler);
      sljit_set_label(noIdle, afterIdle);
      sljit_set_label(notSelf, afterIdle);
      sljit_set_label(noEnable, afterIdle);
    }
    //the shift empties both slots and clears branchPending (delay.branch[1] is already empty)
    mov32_u8(field(&self.delay.branch[0].slot), imm(0));
    mov32_u8(field(&self.delay.branch[0].take), imm(0));
    mov32(field(&self.delay.branch[0].address), imm(0));
    mov32_u8(field(&self.delay.branchPending), imm(0));
  }

  //--- the fast body's exits ---
  //Reads the live instruction-cache word at the address in R0 into R1. Both straight blocks
  //(lookaheadFrom..lookaheadTo) and branch blocks (emitTargetCheck) guarantee R0's icache line is live,
  //so this reproduces fetchAhead()'s exact word even when RAM underneath was overwritten while the line
  //stayed valid.
  auto readIcacheWord = [&](void) -> void {
    const sljit_s32 linesAt = (sljit_s32)((const u8*)&self.icache.lines - (const u8*)&self);
    const sljit_s32 wordsAt = (sljit_s32)((const u8*)&self.icache.lines[0].words[0] - (const u8*)&self.icache.lines[0]);
    mov32(reg(1), reg(0)); lshr32(reg(1), reg(1), imm(4)); and32(reg(1), reg(1), imm(0xff));
    mov32(reg(2), reg(1)); shl32(reg(2), reg(2), imm(4));                    //index * 16
    mov32(reg(3), reg(1)); shl32(reg(3), reg(3), imm(3));                    //index * 8
    add32(reg(2), reg(2), reg(3));                                            //index * 24
    lea(reg(3), sreg(0), linesAt);
    mov64_u32(reg(2), reg(2));
    add64(reg(3), reg(3), reg(2));                                            //R3 = &lines[index]
    mov32(reg(2), reg(0)); and32(reg(2), reg(2), imm(0x0c));                  //word * 4
    mov64_u32(reg(2), reg(2));
    add64(reg(3), reg(3), reg(2));
    mov32(reg(1), mem(reg(3), wordsAt));
  };

  //The overflow exits, one per ADD/ADDI/SUB that can raise one. recompilerRaiseOverflow() has already run
  //inside emitNative, and the pipeline and program counters already hold this instruction's exact state,
  //so all that is left is the epilogue -- which vectors the CPU and clears the exception -- the cycles this
  //instruction and its prefetch spent, and the count. `left` stays clear: an overflow is answered by the
  //epilogue and main() carries on, exactly as stepAfterFetch()'s `return false` does for a non-control-flow
  //instruction whose decode raised.
  for(auto& fo : overflowExits) {
    auto label = sljit_emit_label(compiler);
    sljit_set_label(fo.jump, label);
    mov64(reg(0), field(&self.recompiler.fastOverflowExits));
    add64(reg(0), reg(0), imm(1));
    mov64(field(&self.recompiler.fastOverflowExits), reg(0));
    emitMaterializePendingLoad(fo.prevPendingLoad);
    callf(&CPU::recompilerEpilogue);
    u32 cycles = cyclesAt[fo.index + 1];
    mov32(reg(0), field(&self.accruedCycles)); add32(reg(0), reg(0), imm(cycles));
    mov32(field(&self.accruedCycles), reg(0));
    mov32(reg(0), field(&self.cyclesUntilForcedSync)); sub32(reg(0), reg(0), imm(cycles));
    mov32(field(&self.cyclesUntilForcedSync), reg(0));
    mov32(reg(0), sreg(1)); add32(reg(0), reg(0), imm(fo.index + 1));
    mov32(field(&self.recompiler.executed), reg(0));
    jumpEpilog();
  }

  //The block's normal exit, reached by falling through the last instruction's epilogue mirror. It banks the
  //block's fastCycles and fastK count and zeroes r0 as the interpreter's epilogue does. When the final
  //instruction was a load (pendingLoadReg != 0), materialize delay.load[0] and exit via leaveLabel so
  //run() lets the next instruction consume the pending load delay slot instead of tail-chaining.
  mov32(reg(0), field(&self.accruedCycles)); add32(reg(0), reg(0), imm(fastCycles));
  mov32(field(&self.accruedCycles), reg(0));
  mov32(reg(0), field(&self.cyclesUntilForcedSync)); sub32(reg(0), reg(0), imm(fastCycles));
  mov32(field(&self.cyclesUntilForcedSync), reg(0));
  add32(sreg(1), sreg(1), imm(fastK));                                   //S1 += K
  mov32(field(&self.ipu.r[0]), imm(0));

  std::vector<sljit_jump*> chainLeave;
  if(pendingLoadReg) {
    emitMaterializePendingLoad(pendingLoadReg);
    chainLeave.push_back(jump());
  } else {
    //tail-chain while the run is under its yield budget; otherwise leave to run()
    chainLeave.push_back(cmp32_jump(sreg(1), sreg(2), flag_uge));        //S1 >= S2 -> leave
    //the next program counter is where the mirrors left ipu.pc; find its fast block in the section table
    mov32(reg(0), field(&self.ipu.pc));                                  //R0 = nextPC
    mov32(reg(1), reg(0)); and32(reg(1), reg(1), imm(0x1f'ffff)); lshr32(reg(1), reg(1), imm(12));
    mov64(reg(2), field(&self.recompiler.sectionTableData));             //R2 = the Section* array
    shl32(reg(3), reg(1), imm(3)); mov64_u32(reg(3), reg(3));            //R3 = index * 8
    add64(reg(2), reg(2), reg(3));
    mov64(reg(2), mem(reg(2), 0));                                       //R2 = sectionTable[index]
    chainLeave.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL,
      reg(2).fst, reg(2).snd, SLJIT_IMM, 0));                            //no section -> leave (64-bit)
    //the section must be the one this nextPC's virtual page was compiled for (B4's mirror guard)
    mov32(reg(3), reg(0)); and32(reg(3), reg(3), imm(0xffff'f000));
    {
      constexpr sljit_s32 vbAt = (sljit_s32)offsetof(Section, virtualBase);
      constexpr sljit_s32 fbAt = (sljit_s32)offsetof(Section, fastBodies);
      chainLeave.push_back(cmp32_jump(mem(reg(2), vbAt), reg(3), flag_ne)); //virtualBase mismatch -> leave
      //fastBodies[word], word = ((nextPC & 0x1f'ffff) >> 2) & (SectionWords - 1)
      mov32(reg(3), reg(0)); and32(reg(3), reg(3), imm(0x1f'ffff)); lshr32(reg(3), reg(3), imm(2));
      and32(reg(3), reg(3), imm(SectionWords - 1));
      shl32(reg(0), reg(3), imm(3)); mov64_u32(reg(0), reg(0));          //R0 = word * 8
      add64(reg(2), reg(2), imm(fbAt));
      add64(reg(2), reg(2), reg(0));
      mov64(reg(0), mem(reg(2), 0));                                      //R0 = fastBodies[word]
    }
    chainLeave.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL,
      reg(0).fst, reg(0).snd, SLJIT_IMM, 0));                            //no fast body -> leave (64-bit)
    sljit_emit_ijump(compiler, SLJIT_JUMP, SLJIT_R0, 0);                 //tail-jump to it
  }

  //the leave path: store the prefetched words the next block or run() reads, and the count
  auto leaveLabel = sljit_emit_label(compiler);
  for(auto j : chainLeave) sljit_set_label(j, leaveLabel);
  mov32(reg(0), field(&self.ipu.pc));                                    //R0 = nextPC
  readIcacheWord();
  mov32(field(&self.prefetched[0].address), field(&self.ipu.pc));
  mov32(field(&self.prefetched[0].instruction), reg(1));
  mov32(reg(0), field(&self.ipu.pd));                                    //R0 = nextPC + 4
  readIcacheWord();
  mov32(field(&self.prefetched[1].address), field(&self.ipu.pd));
  mov32(field(&self.prefetched[1].instruction), reg(1));
  mov32(field(&self.recompiler.executed), sreg(1));
  jumpEpilog();

  //The cold self-branch idle exit (dynamic JR/JALR with zero delay slot targeting its own address).
  if(!idleExitJumps.empty()) {
    auto idleExitLabel = sljit_emit_label(compiler);
    for(auto j : idleExitJumps) sljit_set_label(j, idleExitLabel);
    mov32(reg(0), field(&self.accruedCycles)); add32(reg(0), reg(0), imm(fastCycles));
    mov32(field(&self.accruedCycles), reg(0));
    mov32(reg(0), field(&self.cyclesUntilForcedSync)); sub32(reg(0), reg(0), imm(fastCycles));
    mov32(field(&self.cyclesUntilForcedSync), reg(0));
    add32(sreg(1), sreg(1), imm(fastK));
    callf(&CPU::recompilerIdleIfSelfBranch);
    //If an interrupt vectored during the post-idle epilogue, Exception::trigger() already cleared
    //prefetched[0..1] and redirected ipu.pc/pd to the vector: do not touch prefetched[0..1].
    auto noInterrupt = sljit_emit_cmp(compiler, SLJIT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 0);
    mov32(field(&self.recompiler.executed), sreg(1));
    jumpEpilog();
    sljit_set_label(noInterrupt, leaveLabel);
  }

  //The target-check failure exit: the prefix ran cleanly, the branch was computed and recorded in
  //delay.branch[1] but not committed, and its target's line was cold. Clear the uncommitted branch delay
  //state, bank the prefix's cycles and count, and leave to run() at the branch, which re-runs it -- in the
  //slow path, whose fetchAhead fills the instruction cache the fast path refused. The program counters and
  //pipeline already hold the branch's state (the prefix's last epilogue mirror and the branch's prologue
  //set them), so only the prefetched words for the branch and its delay slot are stored. A two-instruction
  //block has no prefix: with nothing counted it would leave without progress, so that case goes straight to
  //the slow body instead.
  if(fastBranch >= 0) {
    targetBadLabel = sljit_emit_label(compiler);
    for(auto j : targetFails) sljit_set_label(j, targetBadLabel);
    mov64(reg(0), field(&self.recompiler.fastTargetBailouts));
    add64(reg(0), reg(0), imm(1));
    mov64(field(&self.recompiler.fastTargetBailouts), reg(0));
    mov32_u8(field(&self.delay.branch[1].slot), imm(0));
    mov32_u8(field(&self.delay.branch[1].take), imm(0));
    mov32(field(&self.delay.branch[1].address), imm(0));
    mov32_u8(field(&self.delay.branchPending), imm(0));
    u32 committed = fastK - 2;
    u32 committedCycles = cyclesAt[committed];
    mov32(reg(0), field(&self.accruedCycles)); add32(reg(0), reg(0), imm(committedCycles));
    mov32(field(&self.accruedCycles), reg(0));
    mov32(reg(0), field(&self.cyclesUntilForcedSync)); sub32(reg(0), reg(0), imm(committedCycles));
    mov32(field(&self.cyclesUntilForcedSync), reg(0));
    mov32(field(&self.prefetched[0].address), imm(instrs[fastBranch].address));
    mov32(field(&self.prefetched[0].instruction), imm(instrs[fastBranch].word));
    mov32(field(&self.prefetched[1].address), imm(instrs[fastBranch + 1].address));
    mov32(field(&self.prefetched[1].instruction), imm(instrs[fastBranch + 1].word));
    mov32(reg(0), sreg(1)); add32(reg(0), reg(0), imm(committed));
    auto progressed = cmp32_jump(reg(0), imm(0), flag_ne);               //committed or S1 > 0 -> leave counted
    guardFail.push_back(jump());                                         //nothing counted -> the slow body
    setLabel(progressed);
    mov32(field(&self.recompiler.executed), reg(0));
    emitMaterializePendingLoad(branchPrevPendingLoad);
    jumpEpilog();
  }

  //Memory-bailout exits: when a fast-block load or store sees a non-scratchpad or misaligned address.
  //Before mutating any state for instruction i, bank cyclesAt[i], materialize any live pending load
  //from i - 1, populate prefetched[0..1] (reading ipu.pd from live icache so delay-slot bailouts work
  //identically), and leave counted (never returning executed == 0 && !left).
  std::vector<sljit_jump*> memBailAtZeroChained;
  for(auto& mb : memBails) {
    auto label = sljit_emit_label(compiler);
    for(auto j : mb.jumps) sljit_set_label(j, label);
    mov64(reg(0), field(&self.recompiler.fastMemBailouts));
    add64(reg(0), reg(0), imm(1));
    mov64(field(&self.recompiler.fastMemBailouts), reg(0));
    if(mb.index == 0) {
      memBailAtZeroChained.push_back(cmp32_jump(sreg(1), imm(0), flag_ne));
      guardFail.push_back(jump());
    } else {
      u32 cycles = cyclesAt[mb.index];
      mov32(reg(0), field(&self.accruedCycles)); add32(reg(0), reg(0), imm(cycles));
      mov32(field(&self.accruedCycles), reg(0));
      mov32(reg(0), field(&self.cyclesUntilForcedSync)); sub32(reg(0), reg(0), imm(cycles));
      mov32(field(&self.cyclesUntilForcedSync), reg(0));
      emitMaterializePendingLoad(mb.prevPendingLoad);
      mov32(field(&self.ipu.r[0]), imm(0));
      mov32(field(&self.prefetched[0].address), imm(instrs[mb.index].address));
      mov32(field(&self.prefetched[0].instruction), imm(instrs[mb.index].word));
      mov32(reg(0), field(&self.ipu.pd));
      readIcacheWord();
      mov32(field(&self.prefetched[1].address), field(&self.ipu.pd));
      mov32(field(&self.prefetched[1].instruction), reg(1));
      mov32(reg(0), sreg(1)); add32(reg(0), reg(0), imm(mb.index));
      mov32(field(&self.recompiler.executed), reg(0));
      jumpEpilog();
    }
  }

  //--- the chained entry: another fast block, or this block's own back-edge, tail-jumps here ---
  //S1 and S2 are the caller's, and the caller has already proved the bus quiescent and left the program
  //counters and pipeline where this block expects them. What remains for this block to check is what only
  //it knows -- that this block fits inside the remaining 512-instruction yield budget, that the forced-sync
  //window still covers its length, and that its own lookahead lines are live. A failure leaves to the bail,
  //which reports the caller's count and the words this block would have prefetched, so run() re-enters it
  //in the slow path.
  chainedLabel = sljit_emit_label(compiler);
  mov32(reg(0), sreg(1));
  add32(reg(0), reg(0), imm(fastK));
  chainFail.push_back(sljit_emit_cmp(compiler, SLJIT_GREATER | SLJIT_32,
    reg(0).fst, reg(0).snd, sreg(2).fst, sreg(2).snd));
  chainFail.push_back(sljit_emit_cmp(compiler, SLJIT_SIG_LESS_EQUAL | SLJIT_32,
    field(&self.cyclesUntilForcedSync).fst, field(&self.cyclesUntilForcedSync).snd,
    imm((sljit_sw)(s32)fastCycles).fst, imm((sljit_sw)(s32)fastCycles).snd));
  for(u32 i = lookaheadFrom; i <= lookaheadTo; i++) {
    u32 a = i < fastK ? instrs[i].address : fallthrough + (i - fastK) * 4;
    lineValid(a, chainFail);
  }
  //on pass, run the fast body (a backward jump to its top, past the prologue and guard)
  sljit_set_label(sljit_emit_jump(compiler, SLJIT_JUMP), fastBodyLabel);

  auto bailLabel = sljit_emit_label(compiler);
  for(auto j : chainFail) sljit_set_label(j, bailLabel);
  for(auto j : memBailAtZeroChained) sljit_set_label(j, bailLabel);
  mov32(field(&self.prefetched[0].address), imm(instrs[0].address));
  mov32(field(&self.prefetched[0].instruction), imm(instrs[0].word));
  mov32(field(&self.prefetched[1].address), imm(instrs[0].address + 4));
  mov32(field(&self.prefetched[1].instruction), imm(compileRead(instrs[0].address + 4)));
  mov32(field(&self.recompiler.executed), sreg(1));
  jumpEpilog();
  }  //end if(fastEligible)

  //===== the slow body (Milestone 2A.1) =====
  //Every fast guard failure and every two-instruction block that committed nothing lands here; so does
  //every block that is not fast-eligible at all. It is unchanged from 2A.1: each instruction runs main()'s
  //own prelogue, prefetch and epilogue around its compiled body, and the block's exits are collected and
  //bound below.
  auto slowLabel = sljit_emit_label(compiler);
  for(auto j : guardFail) sljit_set_label(j, slowLabel);

  struct Exit {
    std::vector<sljit_jump*> uncounted;
    std::vector<sljit_jump*> uncountedDone;
    std::vector<sljit_jump*> redirected;
  };
  std::vector<Exit> exits;

  auto beginInstruction = [&](u32 expectedInstruction) -> void {
    exits.push_back(Exit{});
    callf(&CPU::recompilerPrelogue, imm(sljit_sw(expectedInstruction)));
    exits.back().uncounted.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 1));
    exits.back().redirected.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 2));
    exits.back().uncountedDone.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 3));
  };
  auto beginPlainInstruction = [&](u32 expectedInstruction) -> void {
    exits.push_back(Exit{});
    callf(&CPU::recompilerPreloguePlain, imm(sljit_sw(expectedInstruction)));
    exits.back().uncounted.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 1));
    exits.back().redirected.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 2));
    exits.back().uncountedDone.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 3));
  };
  auto prefetch = [&](bool controlFlow) -> void {
    callf(&CPU::recompilerPrefetch, imm(sljit_sw(controlFlow ? 1 : 0)));
    exits.back().uncounted.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 0));
  };
  auto emitFastSlowEpilogue = [&]() -> void {
    static_assert(sizeof(self.scc.cause.interruptPending) == 1);
    static_assert(sizeof(self.scc.status.interruptMask) == 1);
    static_assert(sizeof(self.exception.triggered) == 1);
    static_assert(sizeof(self.gte.latch.active) == 1);
    std::vector<sljit_jump*> slow;
    mov32_u8(reg(0), field(&self.delay.loadPending));
    slow.push_back(cmp32_jump(reg(0), imm(0), flag_ne));
    mov32_u8(reg(0), field(&self.delay.branchPending));
    slow.push_back(cmp32_jump(reg(0), imm(0), flag_ne));
    mov32_u8(reg(0), field(&self.gtePending.count));
    slow.push_back(cmp32_jump(reg(0), imm(0), flag_ne));
    mov32_u8(reg(0), field(&self.gte.latch.active));
    slow.push_back(cmp32_jump(reg(0), imm(0), flag_ne));
    mov32_u8(reg(0), field(&self.exception.triggered));
    slow.push_back(cmp32_jump(reg(0), imm(0), flag_ne));
    mov32_u8(reg(0), field(&self.scc.cause.interruptPending));
    mov32_u8(reg(1), field(&self.scc.status.interruptMask));
    and32(reg(0), reg(0), reg(1));
    slow.push_back(cmp32_jump(reg(0), imm(0), flag_ne));
    mov32(reg(0), field(&self.ipu.pc));
    mov32(field(&self.ipu.pb), reg(0));
    mov32(reg(0), field(&self.ipu.pd));
    mov32(field(&self.ipu.pc), reg(0));
    add32(reg(0), reg(0), imm(4));
    mov32(field(&self.ipu.pd), reg(0));
    mov32(field(&self.ipu.r[0]), imm(0));
    auto done = jump();
    for(auto j : slow) setLabel(j);
    callf(&CPU::recompilerEpilogue);
    setLabel(done);
  };
  auto endInstruction = [&](bool goesOn, u32 instructionAddress, u32 stepIndex) -> void {
    emitFastSlowEpilogue();
    exits.back().redirected.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32,
      field(&activeInvalidated).fst, field(&activeInvalidated).snd, SLJIT_IMM, 0));
    if(!goesOn) return;
    u32 expected = instructionAddress + 4;
    mov32(reg(0), field(&self.ipu.pc));
    exits.back().redirected.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32, reg(0).fst, reg(0).snd, imm(expected).fst, imm(expected).snd));
    //Do not overshoot main()'s 512-instruction yield boundary on slow blocks either.
    mov32(reg(0), field(&self.instructionsSinceYield));
    add32(reg(0), reg(0), imm(stepIndex + 1));
    exits.back().redirected.push_back(sljit_emit_cmp(compiler, SLJIT_GREATER_EQUAL | SLJIT_32, reg(0).fst, reg(0).snd, imm(512).fst, imm(512).snd));
  };

  u32 count = 0;  //instructions completed in the block so far
  while(true) {
    u32 instruction = compileRead(address);

    if(isBranch(instruction)) {
      beginInstruction(instruction);
      emitNative(instruction);
      prefetch(true);
      endInstruction(true, address, count);
      count++;

      u32 slot = address + 4;
      bool slotCompilable = ((slot & (SectionSize - 1)) != 0) && compilable(slot);
      u32 slotInstruction = slotCompilable ? compileRead(slot) : 0;
      if(slotCompilable && isNative(slotInstruction) && !isBranch(slotInstruction)) {
        beginPlainInstruction(slotInstruction);
        emitNative(slotInstruction);
        endInstruction(false, slot, count);
        count++;
      } else if(slotCompilable && isBranch(slotInstruction)) {
        beginInstruction(slotInstruction);
        emitNative(slotInstruction);
        prefetch(true);
        endInstruction(false, slot, count);
        count++;
      } else {
        emitHelper(count);
        count++;
      }
      break;
    }

    if(isNative(instruction)) {
      beginPlainInstruction(instruction);
      emitNative(instruction);
      endInstruction(true, address, count);
      count++;

      address += 4;
      if((address & (SectionSize - 1)) == 0 || count >= MaxBlock) break;
      continue;
    }

    emitHelper(count);
    count++;
    break;
  }

  //the block's end, where the last instruction falls through when the block ran to its end
  mov32(field(&executed), imm(count));
  jumpEpilog();

  //the exits: each instruction's prelogue or prefetch left (uncounted, the CPU leaves main()), or the
  //program counter moved in its epilogue (counted, and the next run() starts where the epilogue left it)
  for(u32 n = 0; n < exits.size(); n++) {
    if(!exits[n].uncounted.empty()) {
      auto label = sljit_emit_label(compiler);
      for(auto jump : exits[n].uncounted) sljit_set_label(jump, label);
      mov32_u8(field(&left), imm(1));
      callf(&CPU::recompilerEpilogue);
      mov32(field(&executed), imm(n));
      jumpEpilog();
    }
    if(!exits[n].uncountedDone.empty()) {
      auto label = sljit_emit_label(compiler);
      for(auto jump : exits[n].uncountedDone) sljit_set_label(jump, label);
      mov32_u8(field(&left), imm(1));
      mov32(field(&executed), imm(n));
      jumpEpilog();
    }
    if(!exits[n].redirected.empty()) {
      auto label = sljit_emit_label(compiler);
      for(auto jump : exits[n].redirected) sljit_set_label(jump, label);
      mov32(field(&executed), imm(n + 1));
      jumpEpilog();
    }
  }

  memory::jitprotect(false);
  auto code = (u8*)sljit_generate_code(compiler, 0, &allocator);
  allocator.reserve(sljit_get_generated_code_size(compiler));
  //Milestone 2A.2a: publish the fast body's address for the tail-chain table, once the code exists
  if(fastEligible) fastBody = (u8*)sljit_get_label_addr(chainedLabel);
  resetCompiler();
  memory::jitprotect(true);
  return code;
}
