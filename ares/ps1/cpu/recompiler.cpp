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

//main()'s instruction epilogue, as one call: the program counters move on, the delay slots and the
//GTE's pending writes are processed, r0 is zeroed, and a pending interrupt or exception is taken.
auto CPU::recompilerEpilogue() -> void {
  instructionEpilogue();
}

//Throws away every compiled block and starts the code memory afresh. (A save state loaded, a reset, an
//option toggle: what was compiled came from memory as it was before.)
auto CPU::Recompiler::reset() -> void {
  sections.clear();
  if(!enabled) return;
  if(!allocator) allocator.resize(CodeMemory, bump_allocator::executable);
  if(!allocator) {
    //No memory that code may run from (a system that forbids it): the interpreter runs everything instead.
    enabled = false;
    return;
  }
  allocator.release();
  sections.resize(SectionCount);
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
  if(section && section->virtualBase != virtualBase) section.reset();
  if(!section) { section = std::make_unique<Section>(); section->virtualBase = virtualBase; }
  auto& code = section->blocks[wordIndex(address)];
  if(!code) code = emit(address);
  return code;
}

//Compiles the block starting at address: instructions up to a branch and its delay slot, up to an
//instruction the interpreter must run (a helper, which ends the block), up to the end of the section,
//or up to MaxBlock. Returns the function run() calls.
//
//Each instruction runs main()'s own paths around its compiled body, in main()'s own order: for a
//plain instruction, recompilerPrelogue() (the fetch, the load waits, the read interlock, the
//prologue), then recompilerPrefetch() (main() prefetches before it decodes), then the body, then
//recompilerEpilogue(); for a branch or jump, the prelogue, then the body, then recompilerPrefetch()
//(main()'s exception check after the decode, its prefetch of the branch target), then the epilogue.
//Then -- for an instruction the block goes on past -- it checks that the program counter is where the
//block expects it: an interrupt or exception in the epilogue can move it (the CPU's vector, a branch's
//target), and then the next instruction the block was compiled from is not the one the CPU is at.
//A block ends at a branch's delay slot, at a helper instruction, at the end of the section, or at
//MaxBlock; it never goes on to another block by itself, so every block starts and ends where run()
//and main() would have it.
auto CPU::Recompiler::emit(u32 address) -> u8* {
  beginFunction(1, 3, 4);

  //the block's exits, one per instruction: its prelogue or prefetch left (an exception: the epilogue
  //runs, the instruction is not counted, and the CPU leaves main() as the interpreter's return would),
  //or the program counter moved in its epilogue (it is counted). The jumps are collected here and bound
  //to their exit's label once the block's end is reached (the PSP's recompiler does the same).
  struct Exit {
    std::vector<sljit_jump*> uncounted;
    std::vector<sljit_jump*> uncountedDone;
    std::vector<sljit_jump*> redirected;
  };
  std::vector<Exit> exits;

  //main()'s fetch, load waits, read interlock and prologue; an exception after the fetch leaves (1),
  //or a mismatched/invalidated fetch ran stepAfterFetch() in the interpreter (2/3)
  auto beginInstruction = [&](u32 expectedInstruction) -> void {
    exits.push_back(Exit{});
    callf(&CPU::recompilerPrelogue, imm(sljit_sw(expectedInstruction)));
    exits.back().uncounted.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 1));
    exits.back().redirected.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 2));
    exits.back().uncountedDone.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 3));
  };
  //main()'s prefetches and exception checks; an exception leaves (the epilogue runs and the
  //instruction is not counted)
  auto prefetch = [&](bool controlFlow) -> void {
    callf(&CPU::recompilerPrefetch, imm(sljit_sw(controlFlow ? 1 : 0)));
    exits.back().uncounted.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 0));
  };
  //main()'s epilogue; then, before the block goes on past this instruction, two reasons to leave at the
  //boundary with the instruction counted. M1: a queued write or DMA drained during the epilogue's step()
  //and dropped this block's section, so the words after it may be stale and the next run() must recompile
  //them. Or the epilogue moved the program counter somewhere the block did not compile for -- an
  //interrupt or exception's vector. Both are counted exits: the instruction ran, and main() goes on.
  auto endInstruction = [&](bool goesOn, u32 instructionAddress) -> void {
    callf(&CPU::recompilerEpilogue);
    exits.back().redirected.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32,
      field(&activeInvalidated).fst, field(&activeInvalidated).snd, SLJIT_IMM, 0));
    if(!goesOn) return;
    //B3: the full 32-bit program counter against the full 32-bit next address. Masking either to
    //0x1f'ffff collides when an exception or interrupt at the end of one segment's page vectors into
    //another's -- 0x8000'017c with BEV set reaches 0xbfc0'0180, whose low 21 bits are also 0x0180
    u32 expected = instructionAddress + 4;
    mov32(reg(0), field(&self.ipu.pc));
    exits.back().redirected.push_back(sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32, reg(0).fst, reg(0).snd, imm(expected).fst, imm(expected).snd));
  };

  u32 count = 0;  //instructions completed in the block so far
  while(true) {
    u32 instruction = compileRead(address);

    if(isBranch(instruction)) {
      //a native branch decides where it goes, then the block includes its delay slot
      beginInstruction(instruction);
      emitNative(instruction);
      prefetch(true);
      //B2: the branch's own epilogue can take an interrupt, which discards the delay slot and vectors
      //the CPU -- so the branch checks the program counter like any instruction it goes on past, and an
      //interrupt leaves before the (now discarded) delay slot runs instead of falling into it
      endInstruction(true, address);
      count++;

      u32 slot = address + 4;
      //a branch at the end of a section has its delay slot in the next section, which activeSection
      //does not track (M1) and which need not be compilable (the RAM window ends on a page boundary):
      //compile the slot natively only when it lies in the same section and is compilable; otherwise
      //let stepOnce() execute it directly from live memory/icache
      bool slotCompilable = ((slot & (SectionSize - 1)) != 0) && compilable(slot);
      u32 slotInstruction = slotCompilable ? compileRead(slot) : 0;
      if(slotCompilable && isNative(slotInstruction) && !isBranch(slotInstruction)) {
        beginInstruction(slotInstruction);
        prefetch(false);
        emitNative(slotInstruction);
        endInstruction(false, slot);
        count++;
      } else if(slotCompilable && isBranch(slotInstruction)) {
        //a branch in the delay slot: its own delay slot is outside the block, and the next run()
        //finds pd not pc + 4 and lets the interpreter take it
        beginInstruction(slotInstruction);
        emitNative(slotInstruction);
        prefetch(true);
        endInstruction(false, slot);
        count++;
      } else {
        //the interpreter runs the delay slot whole (stepOnce() is the whole instruction), and the
        //block ends after it
        emitHelper(count);
        count++;
      }
      break;
    }

    if(isNative(instruction)) {
      beginInstruction(instruction);
      prefetch(false);
      emitNative(instruction);
      endInstruction(true, address);
      count++;

      address += 4;
      if((address & (SectionSize - 1)) == 0 || count >= MaxBlock) break;  //the block ends here
      continue;
    }

    //an instruction the interpreter must run: it ends the block
    emitHelper(count);
    count++;
    break;
  }

  //the block's end, where the last instruction falls through when the block ran to its end: every
  //instruction is counted and the CPU did not leave main(). It is emitted before the exits so the
  //fall-through reaches it; the exits below are reached only by their jumps, past this return.
  mov32(field(&executed), imm(count));
  jumpEpilog();

  //the exits: each instruction's prelogue or prefetch left (the epilogue runs, the instruction is not
  //counted, and the CPU leaves main() as the interpreter's return would), or the program counter moved
  //in its epilogue (it is counted, and the block's next run() starts where the epilogue left it)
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
  resetCompiler();
  memory::jitprotect(true);
  return code;
}
