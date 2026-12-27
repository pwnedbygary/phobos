//Unified PSP/N64-style block-level dynamic recompiler for the PlayStation R3000A.
//
//Every compiled block executes natively with:
//  - Direct inline KUSEG/KSEG0 RAM and scratchpad loads/stores (0 C++ calls on the hot path),
//    guarded by a 4 KiB writePages[RamSections] table matching ares/psp/cpu/recompiler.cpp so
//    stores to non-code RAM pages land directly in ram.data and stores to compiled code pages
//    trap out-of-line to invalidate() immediately.
//  - Native 32x32->64 MULT/MULTU, 32/32 DIV/DIVU (exact PS1 edge cases), and HI/LO moves.
//  - Compile-time static load-delay slot tracking (exact old-value reads, overrides, overflow,
//    and block-end materialization).
//  - Block-level cycle batching (1 cycle per instruction + 1 extra cycle per load/store), direct
//    native backward jumps for tight self-loops, and patch-free sectionTable tail-chaining across
//    both RAM and BIOS (KUSEG/KSEG0/KSEG1).
//  - Cold out-of-line helpers for MMIO, KSEG1/BIOS data accesses, SMC stores, misaligned/bus/
//    overflow exceptions, self-branch idle(), and the !fastBooted 0x8003'0000 trigger.
//
//Off-mode (recompiler.enabled == false) remains the 100% untouched cycle-exact interpreter.
//
//SLJIT register layout (identical across every block so tail-chaining shares one frame):
//  S0 = CPU* (&self)
//  S1 = totalExecuted (instructions run in this run() call across chained blocks)
//  S2 = yieldLimit (512 - instructionsSinceYield, 1..512)
//  S3 = self.ram.data (u8*)
//  S4 = self.recompiler.writePagesData (u8**)
//  R0..R4 = scratch registers

template<u32 Size, bool Signed>
auto CPU::recompilerLoadSlow(u32 rt, u32 address) -> void {
  ++recompiler.coldMemCalls;
  bool aligned = (Size == Byte) || (Size == Half && !(address & 1)) || (Size == Word && !(address & 3));
  u32 segment = address >> 29;
  if(aligned && !breakpoint.active && !scc.status.cache.isolate
  && !(memory.cache.dataEnable & !memory.cache.scratchpadEnable)
  && (segment == 0 || segment == 4 || segment == 5)) {
    u32 physical = address & 0x1fff'ffff;
    if(physical <= memory.ramLimit) {
      u32 data = ram.read<Size>(address);
      if constexpr(Size == Byte) data = Signed ? (u32)s8(data) : (u32)u8(data);
      if constexpr(Size == Half) data = Signed ? (u32)s16(data) : (u32)u16(data);
      load(ipu.r[rt], data);
      return;
    }
    if(physical >= 0x1fc0'0000) {
      u32 data = bios.read<Size>(address);
      if constexpr(Size == Byte) data = Signed ? (u32)s8(data) : (u32)u8(data);
      if constexpr(Size == Half) data = Signed ? (u32)s16(data) : (u32)u16(data);
      load(ipu.r[rt], data);
      return;
    }
  }
  u32 data = read<Size>(address);
  if constexpr(Size != Byte) {
    if(unlikely(exception())) return;
  }
  if constexpr(Size == Byte) data = Signed ? (u32)s8(data) : (u32)u8(data);
  if constexpr(Size == Half) data = Signed ? (u32)s16(data) : (u32)u16(data);
  load(ipu.r[rt], data);
}

template<u32 Size>
auto CPU::recompilerStoreSlow(u32 address, u32 data) -> void {
  ++recompiler.coldMemCalls;
  bool aligned = (Size == Byte) || (Size == Half && !(address & 1)) || (Size == Word && !(address & 3));
  u32 segment = address >> 29;
  if(aligned && !breakpoint.active && !scc.status.cache.isolate
  && (segment == 0 || segment == 4 || segment == 5)) {
    u32 physical = address & 0x1fff'ffff;
    if(physical <= memory.ramLimit) {
      ioPoll = {};
      ram.write<Size>(address, data);
      recompiler.invalidate(address);
      return;
    }
  }
  write<Size>(address, data);
}

auto CPU::recompilerEpilogue() -> void {
  instructionEpilogue();
}

auto CPU::recompilerIdleIfSelfBranch() -> u32 {
  ++recompiler.idleExits;
  if(peek(ipu.pb) == 0 && scc.status.frame[0].interruptEnable && !exception.interruptsPending()) {
    if(!breakpoint.active && !debugger.tracer.instruction->enabled()) {
      idle();
    }
  }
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

auto CPU::recompilerFastBootRedirect(u32 target) -> u32 {
  if(!fastBooted && target == 0x8003'0000) {
    fastBooted = 1;
    if(disc.cd && !disc.audioCD() && system.fastBoot->value()) return ipu.r[31];
  }
  return target;
}

//Executes COP2 GTE commands and MFC2/CFC2/MTC2/CTC2 matching decoderGTE() / interpreter-gte.cpp
//line-for-line: bit25 commands do NOT check coprocessor2 enable, gte.remaining / gtePending /
//gte.latch / gte.lzcrDelay stay live across instructions (and across blocks via leaveJumps), and
//MFC2/CFC2/MTC2/CTC2 raise coprocessor-unusable when coprocessor2 == 0.
auto CPU::recompilerGTE(u32 instruction) -> u32 {
  pipeline.instruction = instruction;
  if(instruction & (1u << 25)) {
    gte.wait();
    gte.command = instruction & 0x3f;
    gte.remaining = gte.latency(instruction);
    gte.latchBegin(instruction);
    executeGTE();
    return 0;
  }
  if(unlikely(!scc.status.enable.coprocessor2)) {
    exception.coprocessor();
    return 0;
  }
  u32 rs = instruction >> 21 & 0x1f;
  u32 rt = instruction >> 16 & 31;
  u32 rd = instruction >> 11 & 31;
  switch(rs) {
  case 0x00:  //MFC2
    gte.wait(rd == 28 || rd == 29);
    return gte.getDataRegister(rd);
  case 0x02:  //CFC2
    gte.wait(rd == 31 && (gte.command == 0x0a || gte.command == 0x0e) && gte.remaining == 18);
    return gte.getControlRegister(rd);
  case 0x04:  //MTC2
    queueGTEWrite(false, rd, ipu.r[rt]);
    return 0;
  case 0x06:  //CTC2
    queueGTEWrite(true, rd, ipu.r[rt]);
    return 0;
  }
  return 0;
}

//Advances GTE pipeline state across `slots` completed instructions (slot 0 = epilogue of the
//previous GTE instruction, slots 1..slots-1 = fetch(1) + epilogue of intervening instructions) plus
//an optional fetch(1) for the next instruction (`nextFetch`). Matches cpu.hpp:advance() and
//cpu.cpp:instructionEpilogue() exactly.
auto CPU::recompilerAdvanceGte(u32 slots, u32 nextFetch) -> void {
  if(!(gte.remaining | gtePending.count | gte.latch.active | gte.lzcrDelay)) return;
  for(u32 s = 0; s < slots; s++) {
    if(s > 0) {
      if(gte.remaining) gte.remaining -= 1;
      if(gte.lzcrDelay) { if(--gte.lzcrDelay == 0) gte.lzcr = gte.lzcrNext; }
    }
    gte.latch.slots += gte.latch.active;
    if(unlikely(gtePending.count)) processGTEWrites();
  }
  if(nextFetch) {
    if(gte.remaining) gte.remaining -= 1;
    if(gte.lzcrDelay) { if(--gte.lzcrDelay == 0) gte.lzcr = gte.lzcrNext; }
  }
}

auto CPU::recompilerMulDivStall() -> void {
  mulDivStall();
}

//Populates one KUSEG/KSEG0 icache word matching CPU::InstructionCache::fetchSlow() line-for-line
//(including filling line.words/valid when codeEnable == 0 so line.tag preserves bit 1).
auto CPU::recompilerPopulateIcacheWord(u32 address) -> void {
  u32 segment = address >> 29;
  if(segment != 0 && segment != 4) return;
  if(address & 3) return;
  u32 physical = address & 0x1fff'ffff;
  if(physical > memory.ramLimit && physical < 0x1fc0'0000) return;
  auto& line = icache.lines[address >> 4 & 0xff];
  u32 word = address >> 2 & 3;
  u32 tag = address & CPU::InstructionCache::TagMask;
  bool tagMatch = line.tag == tag;
  if(!tagMatch || !(line.valid & (1u << word))) {
    if(!tagMatch) line.valid = 0;
    u32 end = memory.cache.codeSize == 0 ? (word | 1) + 1 : 4;
    if(physical <= memory.ramLimit) {
      u32 base = (address & ~0xfu) & ram.maskWord;
      auto* src = (const u32*)&ram.data[base];
      for(u32 index = word; index < end; index++) line.words[index] = bus.readLatch = src[index];
    } else {
      for(u32 index = word; index < end; index++) {
        line.words[index] = bios.read<Word>((address & ~0xfu) | index << 2);
      }
    }
    for(u32 index = word; index < end; index++) line.valid |= 1u << index;
    line.tag = tag | (line.tag & 2);
  }
}

auto CPU::recompilerPopulateIcacheRange(u32 startAddr, u32 endAddr, u32 prefetch0) -> void {
  for(u32 a = startAddr; a <= endAddr; a += 4) recompilerPopulateIcacheWord(a);
  if(!(prefetch0 & 3)) {
    recompilerPopulateIcacheWord(prefetch0);
    recompilerPopulateIcacheWord(prefetch0 + 4);
  }
}

//Seeds prefetched[0..1] from icache (or RAM/BIOS for KSEG1) without charging fetch cycles when
//a timing-sensitive GTE/MulDiv block exits to stepOnce() with live remaining/lzcrDelay state, so
//stepOnce() does not charge 2 extra prefetch cycles before executing the next instruction.
auto CPU::recompilerSeedPrefetch() -> void {
  auto fill = [&](u32 addr, PrefetchedInstruction& slot) -> void {
    if(addr & 3) { slot = {}; return; }
    u32 seg = addr >> 29;
    if(seg != 0 && seg != 4 && seg != 5) { slot = {}; return; }
    u32 phys = addr & 0x1fff'ffff;
    if(phys > memory.ramLimit && phys < 0x1fc0'0000) { slot = {}; return; }
    if(seg == 5) {
      slot.address = addr;
      slot.instruction = phys <= memory.ramLimit ? ram.read<Word>(addr) : bios.read<Word>(addr);
      return;
    }
    auto& line = icache.lines[addr >> 4 & 0xff];
    if(line.tag == (addr & InstructionCache::TagMask) && (line.valid & (1u << (addr >> 2 & 3)))) {
      slot.address = addr;
      slot.instruction = line.words[addr >> 2 & 3];
    } else {
      slot = {};
    }
  };
  fill(ipu.pc, prefetched[0]);
  fill(ipu.pc + 4, prefetched[1]);
}

auto CPU::recompilerLwc2(u32 rt, u32 data) -> void {
  queueGTEWrite(false, rt, data);
}

auto CPU::recompilerLwc2Slow(u32 rt, u32 address) -> void {
  ++recompiler.coldMemCalls;
  LWC2(rt, address, 0);
}

auto CPU::recompilerGetGteData(u32 rt) -> u32 {
  gte.wait();
  return gte.getDataRegister(rt);
}

auto CPU::recompilerSwc2Slow(u32 rt, u32 address) -> void {
  ++recompiler.coldMemCalls;
  SWC2(rt, address, 0);
}

auto CPU::Recompiler::resetStats() -> void {
  fastLoadValue = 0;
  fastGteValue = 0;
  blocksExecuted = 0;
  chainHits = 0;
  inlineLoads = 0;
  inlineStores = 0;
  coldMemCalls = 0;
  smcInvalidations = 0;
  overflowExits = 0;
  idleExits = 0;
  totalEmits = 0;
  totalResets = 0;
  virtualBaseDrops = 0;
  icacheClears = 0;
}

auto CPU::Recompiler::resetLifetimeState() -> void {
  inCompiledCode = false;
  codePoolPinned = false;
  recyclePending = false;
  recycleCapacityPending = false;
  writePagesRebuildPending = false;
  lookAheadActive = false;
  lookAheadSnapshotInCompiledCode = false;
  lookAheadBaseFastBooted = false;
  lookAheadBaseIcachePoisoned = false;
  lookAheadBaseWriteQueueStalled = false;
  lookAheadForceDropEmitted = false;
  lookAheadBaseRamLimit = 0;
  lookAheadEmits.clear();
}

auto CPU::Recompiler::initSectionTables() -> void {
  //sectionTableData/writePagesData are embedded in compiled code (tail-chain and inline-store
  //helpers), so once sized their backing storage must stay at the same address even when
  //re-initialized out of a suspended frame. clearSections() empties the entries, not the storage.
  sections.resize(SectionCount);
  if(sectionTable.size() != SectionCount) {
    sectionTable.assign(SectionCount, nullptr);
    sectionTableData = sectionTable.data();
  } else {
    std::fill(sectionTable.begin(), sectionTable.end(), nullptr);
  }
  if(writePages.size() != RamPages) {
    writePages.resize(RamPages);
    writePagesData = writePages.data();
  }
  //Never expose an inline-store destination while a compiled frame is live (or a Run-Ahead
  //snapshot may restore one): its section may have been cleared out from under it. Keep every
  //entry null and rebuild the table once the code pool is unpinned and the frame has returned.
  bool pinned = inCompiledCode || codePoolPinned;
  for(u32 i = 0; i < RamPages; i++) {
    writePages[i] = (!pinned && self.ram.data) ? (self.ram.data + i * SectionSize) : nullptr;
  }
  writePagesRebuildPending = pinned;
}

auto CPU::Recompiler::rebuildWritePages() -> void {
  if(inCompiledCode || codePoolPinned) {
    writePagesRebuildPending = true;
    return;
  }
  writePagesRebuildPending = false;
  if(writePages.size() != RamPages) {
    initSectionTables();
    if(writePages.size() != RamPages) return;
  }
  for(u32 page = 0; page < RamPages; page++) updateWritePage(page);
}

auto CPU::Recompiler::recycleCache() -> void {
  //A JIT frame's return address or the Run-Ahead snapshot's saved libco stack may still point into
  //the current code pool. Drop section references immediately (clearSections), but defer the
  //allocator release until no compiled frame is live and look-ahead is not pinned.
  if(inCompiledCode || codePoolPinned) {
    clearSections();
    recyclePending = true;
    return;
  }
  recyclePending = false;
  recycleCapacityPending = false;
  clearSections();
  if(!enabled) return;
  if(!allocator) allocator.resize(CodeMemory, bump_allocator::executable);
  if(!allocator) {
    enabled = false;
    return;
  }
  allocator.release();
  initSectionTables();
}

auto CPU::Recompiler::reset() -> void {
  recycleCache();
}

auto CPU::Recompiler::clearSections() -> void {
  icachePoisoned = false;
  sections.clear();
  if(!sectionTable.empty()) std::fill(sectionTable.begin(), sectionTable.end(), nullptr);
  if(!writePages.empty()) std::fill(writePages.begin(), writePages.end(), nullptr);
  if(inCompiledCode || codePoolPinned) writePagesRebuildPending = true;
}

auto CPU::Recompiler::beginLookAhead() -> void {
  lookAheadActive = true;
  codePoolPinned = true;
  lookAheadSnapshotInCompiledCode = inCompiledCode;
  lookAheadBaseFastBooted = (bool)self.fastBooted;
  lookAheadBaseIcachePoisoned = icachePoisoned;
  lookAheadBaseWriteQueueStalled = self.writeQueue.stalled;
  lookAheadBaseRamLimit = memory.ramLimit;
  lookAheadForceDropEmitted = false;
  lookAheadEmits.clear();
}

auto CPU::Recompiler::endLookAhead(bool restoredOk) -> void {
  inCompiledCode = lookAheadSnapshotInCompiledCode;
  self.ioPoll = {};
  lookAheadActive = false;
  codePoolPinned = false;
  if(!restoredOk) {
    //reset() still defers the allocator release through recycleCache() if a compiled frame was
    //live when look-ahead started.
    if(!(self.writeQueue.count | self.writeQueue.remaining)) self.writeQueue.stalled = false;
    icachePoisoned = false;
    lookAheadEmits.clear();
    reset();
    return;
  }
  icachePoisoned = lookAheadBaseIcachePoisoned;
  self.writeQueue.stalled = (self.writeQueue.count | self.writeQueue.remaining)
                          ? lookAheadBaseWriteQueueStalled
                          : false;
  auto dropSection = [&](u32 index) -> void {
    if(index >= sections.size()) return;
    sections[index].reset();
    if(index < sectionTable.size()) sectionTable[index] = nullptr;
    if(index < BiosSectionBase) updateWritePage(index & (RamPages - 1));
  };
  if(lookAheadForceDropEmitted) {
    for(const auto& emit : lookAheadEmits) dropSection(emit.sectionIndex);
  } else {
    for(const auto& emit : lookAheadEmits) {
      if(emit.sectionIndex >= sections.size() || !sections[emit.sectionIndex]) continue;
      bool matches = sections[emit.sectionIndex]->virtualBase == emit.virtualBase;
      if(matches) {
        for(size_t i = 0; i < emit.words.size(); i++) {
          if(compileRead(emit.address + (u32)i * 4) != emit.words[i]) {
            matches = false;
            break;
          }
        }
      }
      if(!matches) dropSection(emit.sectionIndex);
    }
  }
  lookAheadEmits.clear();
  if(unlikely(writePagesRebuildPending && !inCompiledCode && !codePoolPinned)) rebuildWritePages();
}

auto CPU::Recompiler::updateWritePage(u32 ramPage) -> void {
  if(ramPage >= writePages.size() || !self.ram.data) return;
  if(inCompiledCode || codePoolPinned) {
    writePages[ramPage] = nullptr;
    writePagesRebuildPending = true;
    return;
  }
  bool occupied = false;
  for(u32 s = 0; s < SegmentSlots; s++) {
    u32 idx = s * RamPages + ramPage;
    if(idx < sections.size() && sections[idx]) {
      occupied = true;
      break;
    }
  }
  writePages[ramPage] = occupied ? nullptr : (self.ram.data + ramPage * SectionSize);
}

auto CPU::Recompiler::invalidate(u32 address) -> bool {
  if(sections.empty()) return false;
  u32 ramPage = (address & 0x1f'ffff) >> 12;
  if(ramPage >= RamPages) return false;
  u64 lineMask = 1ull << ((address & (SectionSize - 1)) >> 6);
  bool dropped = false;
  for(u32 s = 0; s < SegmentSlots; s++) {
    u32 idx = s * RamPages + ramPage;
    if(sections[idx] && (sections[idx]->codeLines & lineMask)) {
      ++smcInvalidations;
      sections[idx].reset();
      sectionTable[idx] = nullptr;
      dropped = true;
    }
  }
  if(dropped) {
    updateWritePage(ramPage);
    auto& line = self.icache.lines[address >> 4 & 0xff];
    if(line.valid && ((line.tag ^ address) & 0x001f'fff0) == 0) {
      icachePoisoned = true;
    }
  }
  return dropped;
}

auto CPU::Recompiler::sectionIndex(u32 address) const -> u32 {
  u32 seg = address >> 29;
  u32 slot = (seg == 0) ? 0u : (seg == 4) ? 1u : (seg == 5) ? 2u : ~0u;
  if(slot == ~0u) return SectionCount;
  u32 physical = address & 0x1fff'ffff;
  if(physical <= 0x7f'ffff) return slot * RamPages + ((physical & 0x1f'ffff) >> 12);
  if(physical >= 0x1fc0'0000 && physical <= 0x1fc7'ffff) {
    return BiosSectionBase + slot * BiosPages + ((physical - 0x1fc0'0000) >> 12);
  }
  return SectionCount;
}

auto CPU::Recompiler::wordIndex(u32 address) const -> u32 {
  u32 physical = address & 0x1fff'ffff;
  if(physical <= 0x7f'ffff) return ((physical & 0x1f'ffff) >> 2) & (SectionWords - 1);
  return (physical >> 2) & (SectionWords - 1);
}

auto CPU::Recompiler::compilable(u32 address) const -> bool {
  u32 segment = address >> 29;
  if(segment != 0 && segment != 4 && segment != 5) return false;
  u32 physical = address & 0x1fff'ffff;
  if(segment == 5) {
    if(address <= (0xa000'0000 | memory.ramLimit)) return true;
    return address >= 0xbfc0'0000 && address <= 0xbfc7'ffff;
  }
  if(physical <= memory.ramLimit) return true;
  return physical >= 0x1fc0'0000 && physical <= 0x1fc7'ffff;
}

auto CPU::Recompiler::compileRead(u32 address) const -> u32 {
  u32 segment = address >> 29;
  u32 physical = address & 0x1fff'ffff;
  if(segment == 5) {
    if(address <= (0xa000'0000 | memory.ramLimit)) return self.ram.read<Word>(address);
    if(address >= 0xbfc0'0000 && address <= 0xbfc7'ffff) return bios.read<Word>(address);
    return 0;
  }
  if(segment != 0 && segment != 4) return 0;
  auto& line = self.icache.lines[address >> 4 & 0xff];
  if(line.tag == (address & CPU::InstructionCache::TagMask) && (line.valid & (1u << (address >> 2 & 3)))) {
    return line.words[address >> 2 & 3];
  }
  if((address & 0x7fff'ffff) <= 0x007f'ffff) return self.ram.read<Word>(address);
  if(physical >= 0x1fc0'0000 && physical <= 0x1fc7'ffff) return bios.read<Word>(address);
  return 0;
}

static auto recompilerStartsTimingPipeline(u32 word) -> bool {
  u32 op = word >> 26, fn = word & 0x3f;
  if(op == 0 && fn >= 0x18 && fn <= 0x1b) return true;  //MULT/MULTU/DIV/DIVU
  if(CPU::Recompiler::isGTE(word)) {
    if(word & (1u << 25)) return true;  //bit25 GTE command
    u32 rs = word >> 21 & 0x1f;
    u32 rd = word >> 11 & 31;
    if(rs == 0x04 && rd == 30) return true;  //MTC2 LZCS
  }
  if(CPU::Recompiler::isLWC2(word) && ((word >> 16 & 31) == 30)) return true;  //LWC2 LZCS
  return false;
}

static auto recompilerIsCachedFetchAddr(u32 addr) -> bool {
  if(addr & 3) return false;
  u32 seg = addr >> 29;
  if(seg != 0 && seg != 4) return false;
  u32 phys = addr & 0x1fff'ffff;
  return phys <= memory.ramLimit || phys >= 0x1fc0'0000;
}

static auto recompilerBranchInfo(u32 bw, u32 ba, u32& targetOut, bool& isDynamicOut, bool& isUncondOut) -> void {
  u32 op = bw >> 26, fn = bw & 0x3f;
  isUncondOut = (op == 0x02 || op == 0x03 || (op == 0 && (fn == 0x08 || fn == 0x09)));
  if(op == 0x02 || op == 0x03) {
    targetOut = ((ba + 4) & 0xf000'0000) | ((bw & 0x03ff'ffff) << 2);
    isDynamicOut = false;
  } else if(op == 0x01 || (op >= 0x04 && op <= 0x07)) {
    targetOut = (ba + 4) + (s32(s16(bw)) << 2);
    isDynamicOut = false;
  } else {
    targetOut = 0;
    isDynamicOut = true;
  }
}

auto CPU::Recompiler::run() -> u32 {
  auto& ipu = self.ipu;
  executed = 0;
  left = false;

  if(unlikely(recyclePending && !inCompiledCode && !codePoolPinned)) {
    recycleCache();
  } else if(unlikely(writePagesRebuildPending && !inCompiledCode && !codePoolPinned)) {
    rebuildWritePages();
  }

  if(ipu.pd != ipu.pc + 4 || (ipu.pc & 3)
  || self.delay.loadPending || self.delay.branchPending
  || self.exception.triggered || self.breakpoint.active || self.scc.status.cache.isolate
  || self.debugger.tracer.instruction->enabled() || self.debugger.tracer.function->enabled()
  || self.writeQueue.stalled || self.recoveryWait || self.mulDivRemaining
  || self.gte.remaining || self.gtePending.count || self.gte.lzcrDelay
  || (memory.cache.dataEnable & !memory.cache.scratchpadEnable)
  || ((self.scc.cause.interruptPending & self.scc.status.interruptMask) && self.scc.status.frame[0].interruptEnable)
  || self.instructionsSinceYield >= 512
  || self.cyclesUntilForcedSync <= 0
  || !compilable(ipu.pc)
  || isTracerStubPC(ipu.pc)) {
    left = self.stepOnce();
    if(!left) executed = 1;
    return executed;
  }

  if(sections.empty()) {
    if(inCompiledCode || codePoolPinned) {
      //Keep the sectionTable/writePages storage identities stable for suspended JIT frames while
      //marking the allocator for release once the code pool is unpinned.
      initSectionTables();
      recyclePending = true;
    } else {
      recycleCache();
    }
  }
  if(!enabled || !self.ram.data) {
    left = self.stepOnce();
    if(!left) executed = 1;
    return executed;
  }

  //Drain any leftover sub-cycle bus/writeQueue work from a prior yield-boundary stepOnce() so
  //tight loops with a store near the back-edge never lock out the JIT. Live GTE pipeline state
  //(remaining/gtePending/lzcrDelay) is gated above; gte.latch.active alone allows pure non-GTE
  //blocks to execute natively while keeping gte.latch.slots exact.
  if(unlikely(self.readRemaining | self.readLatency | self.readWritebackRemaining | self.readTarget | self.readHold | self.busAccess)) {
    if(self.readRemaining) {
      self.readHold = 0;
      self.step(self.readRemaining);
    }
    self.readRemaining = self.readHold = self.readLatency = self.readWritebackRemaining = self.readTarget = 0;
    self.busAccess = false;
  }
  if(unlikely(self.writeQueue.count | self.writeQueue.remaining)) {
    self.flushWriteQueue();
  }
  if(unlikely(self.writeQueue.stalled || self.cyclesUntilForcedSync <= 0
  || self.exception.triggered || self.breakpoint.active || !compilable(ipu.pc)
  || ((self.scc.cause.interruptPending & self.scc.status.interruptMask) && self.scc.status.frame[0].interruptEnable))) {
    left = self.stepOnce();
    if(!left) executed = 1;
    return executed;
  }

  //Avoid compiling an empty wrapper when instruction 0 is a helper, a timing-sensitive KSEG1 op,
  //or a branch whose delay slot cannot be compiled in the same section (or starts timing state).
  bool isCachedPC = (ipu.pc >> 29) != 5;
  u32 firstWord = compileRead(ipu.pc);
  if(!isNative(firstWord)
  || (self.gte.latch.active && (isGTE(firstWord) || isLWC2(firstWord) || isSWC2(firstWord)))
  || (!isCachedPC && recompilerStartsTimingPipeline(firstWord))) {
    left = self.stepOnce();
    if(!left) executed = 1;
    return executed;
  }
  if(isBranch(firstWord)) {
    u32 slot = ipu.pc + 4;
    bool slotOk = ((slot & (SectionSize - 1)) != 0) && compilable(slot) && !isTracerStubPC(slot);
    u32 slotWord = slotOk ? compileRead(slot) : 0;
    if(!slotOk || !isNative(slotWord) || isBranch(slotWord)
    || (self.gte.latch.active && (isGTE(slotWord) || isLWC2(slotWord) || isSWC2(slotWord)))
    || recompilerStartsTimingPipeline(slotWord)) {
      left = self.stepOnce();
      if(!left) executed = 1;
      return executed;
    }
  }

  auto code = block(ipu.pc);
  if(!code) {
    left = self.stepOnce();
    if(!left) executed = 1;
    return executed;
  }
  if(self.gte.latch.active) {
    u32 idx = sectionIndex(ipu.pc);
    u32 w = wordIndex(ipu.pc);
    if(idx < sections.size() && sections[idx] && sections[idx]->hasGte[w]) {
      left = self.stepOnce();
      if(!left) executed = 1;
      return executed;
    }
  }
  inCompiledCode = true;
  ((void (*)(CPU*))code)(&self);
  inCompiledCode = false;
  if(unlikely((recyclePending || writePagesRebuildPending) && !codePoolPinned)) {
    if(recyclePending) recycleCache();
    else rebuildWritePages();
  }
  if(!left && !executed) {
    left = self.stepOnce();
    if(!left) executed = 1;
  }
  return executed;
}

auto CPU::Recompiler::block(u32 address) -> u8* {
  if(allocator.available() < 1_MiB) {
    if(inCompiledCode || codePoolPinned) {
      //Never recycle the code pool while a compiled frame or the Run-Ahead stack snapshot is live;
      //fall back to stepOnce() and release the pool once unpinned.
      if(!recycleCapacityPending) {
        ++totalResets;
        recycleCapacityPending = true;
      }
      recyclePending = true;
      return nullptr;
    }
    ++totalResets;
    recycleCache();
  }

  u32 index = sectionIndex(address);
  if(index >= sections.size()) return nullptr;
  u32 virtualBase = address & 0xffff'f000;
  auto& section = sections[index];
  if(section && section->virtualBase != virtualBase) {
    ++virtualBaseDrops;
    section.reset();
    sectionTable[index] = nullptr;
    if(index < BiosSectionBase) updateWritePage(index & (RamPages - 1));
  }
  bool freshSection = false;
  if(!section) {
    section = std::make_unique<Section>();
    section->virtualBase = virtualBase;
    sectionTable[index] = section.get();
    if(index < BiosSectionBase) writePages[index & (RamPages - 1)] = nullptr;
    freshSection = true;
  }
  u32 word = wordIndex(address);
  u8* code = section->blocks[word];
  if(!code) {
    code = emit(address, section->bodies[word], section->codeLines, section->hasGte[word]);
    if(code) section->blocks[word] = code;
  }
  if(!code && freshSection) {
    //A refused emission (yield/sync budget or deferred recycle) must not leave a half-initialized
    //section or a writePages entry that blocks inline stores for an empty section.
    section.reset();
    sectionTable[index] = nullptr;
    if(index < BiosSectionBase) updateWritePage(index & (RamPages - 1));
  }
  return code;
}

auto CPU::Recompiler::emit(u32 address, u8*& body, u64& codeLines, u8& hasGteSlot) -> u8* {
  static_assert(sizeof(void*) == 8);
  static_assert(sizeof(self.onDieHalf) == 1);
  static_assert(sizeof(InstructionCache::Line) == 24);
  static_assert(std::is_standard_layout_v<Section>);
  //S0=CPU*, S1=totalExecuted, S2=yieldLimit, S3=ram.data, S4=writePagesData; R0..R4 scratch.
  body = nullptr;

  //===== scan the block =====
  struct Instr { u32 address; u32 word; };
  std::vector<Instr> instrs;
  s32 blockBranch = -1;
  u32 scanAddress = address;
  bool scanMulDivActive = false;
  bool scanGteCmdActive = false;
  s32 scanLzcrCountdown = 0;
  auto isMemOpForPipeline = [&](u32 w) -> bool {
    if(isLoad(w) || isStore(w) || isLWC2(w)) return true;
    if(isSWC2(w) && (scanMulDivActive || scanLzcrCountdown > 0)) return true;
    return false;
  };
  auto updateScanPipeline = [&](u32 w) -> void {
    u32 op = w >> 26, fn = w & 0x3f;
    if(scanLzcrCountdown > 0 && !scanGteCmdActive) scanLzcrCountdown--;
    if(op == 0) {
      if(fn >= 0x18 && fn <= 0x1b) scanMulDivActive = true;
      else if(fn >= 0x10 && fn <= 0x13) scanMulDivActive = false;
    }
    if(isGTE(w)) {
      if(w & (1u << 25)) {
        scanGteCmdActive = true;
      } else {
        u32 rs = w >> 21 & 0x1f;
        u32 rd = w >> 11 & 31;
        if(rs == 0x00 && rd != 28 && rd != 29) scanGteCmdActive = false;  //MFC2 (except IRGB/ORGB) calls gte.wait()
        else if(rs == 0x02 && rd != 31) scanGteCmdActive = false;         //CFC2 (except FLAG edge case) calls gte.wait()
        else if(rs == 0x04 && rd == 30) scanLzcrCountdown = 3;            //MTC2 LZCS sets lzcrDelay = 3
      }
    } else if(isSWC2(w)) {
      scanGteCmdActive = false;  //SWC2 calls gte.wait() before storing
    } else if(isLWC2(w) && ((w >> 16 & 31) == 30)) {
      scanLzcrCountdown = 3;  //LWC2 LZCS sets lzcrDelay = 3
    }
  };
  bool isCachedBlock = (address >> 29) != 5;
  bool branchTimingLive = false;
  while(true) {
    if(isTracerStubPC(scanAddress)) break;
    u32 word = compileRead(scanAddress);
    if(!isNative(word)) break;
    bool timingLive = scanMulDivActive || scanGteCmdActive || scanLzcrCountdown > 0;
    if(!isCachedBlock && (timingLive || recompilerStartsTimingPipeline(word))) {
      //In uncached KSEG1 blocks, let stepOnce() handle timing-sensitive ops so real bus fetch
      //cycles drain mulDivRemaining/gte.remaining/gte.lzcrDelay accurately.
      break;
    }
    if(timingLive && isMemOpForPipeline(word)) {
      //Stop before memory instructions while MulDiv, GTE command, or LZCR delay is live so
      //stepOnce() executes the memory op with exact RAM/scratchpad bus cycles.
      break;
    }
    if(isBranch(word)) {
      u32 slot = scanAddress + 4;
      bool slotOk = ((slot & (SectionSize - 1)) != 0) && compilable(slot) && !isTracerStubPC(slot);
      u32 slotWord = slotOk ? compileRead(slot) : 0;
      if(slotOk && isNative(slotWord) && !isBranch(slotWord)) {
        if(recompilerStartsTimingPipeline(slotWord)) break;
        if(timingLive && isMemOpForPipeline(slotWord)) break;
        if(timingLive) {
          u32 bTarget = 0;
          bool bDynamic = false, bUncond = false;
          recompilerBranchInfo(word, scanAddress, bTarget, bDynamic, bUncond);
          u32 bFallthrough = scanAddress + 8;
          if(bDynamic
          || !recompilerIsCachedFetchAddr(bTarget) || !recompilerIsCachedFetchAddr(bTarget + 4)
          || (!bUncond && (!recompilerIsCachedFetchAddr(bFallthrough) || !recompilerIsCachedFetchAddr(bFallthrough + 4)))) {
            //Stop before dynamic or uncached/KSEG1 target/fallthrough branches while timing state
            //is live so stepOnce() charges real fetchSlow() bus cycles.
            break;
          }
          branchTimingLive = true;
        }
        blockBranch = (s32)instrs.size();
        instrs.push_back({scanAddress, word});
        instrs.push_back({slot, slotWord});
      }
      break;
    }
    instrs.push_back({scanAddress, word});
    updateScanPipeline(word);
    scanAddress += 4;
    if((scanAddress & (SectionSize - 1)) == 0 || instrs.size() >= MaxBlock) break;
  }

  u32 blockK = (u32)instrs.size();
  //run() filters out empty blocks before calling block()/emit().
  assert(blockK >= 1);
  assert(blockK <= MaxBlock + 1);

  bool blockHasGte = false;
  bool blockHasMulDiv = false;
  u32 cyclesAt[MaxBlock + 2] = {};
  for(u32 i = 0; i < blockK; i++) {
    u32 w = instrs[i].word;
    u32 op = w >> 26, fn = w & 0x3f;
    if(isGTE(w) || isLWC2(w) || isSWC2(w)) blockHasGte = true;
    if(op == 0 && ((fn >= 0x10 && fn <= 0x13) || (fn >= 0x18 && fn <= 0x1b))) blockHasMulDiv = true;
    cyclesAt[i + 1] = cyclesAt[i] + 1 + ((isLoad(w) || isStore(w) || isLWC2(w) || isSWC2(w)) ? 1 : 0);
  }
  u32 blockCycles = cyclesAt[blockK];

  //Refuse emission that cannot enter now (yield budget or forced-sync window too small) before
  //allocating SLJIT state or counting an emit, so run() falls back to stepOnce() without leaving
  //overlapping per-offset blocks that would immediately bail out through entryFallback.
  u32 yieldBudget = self.instructionsSinceYield < 512 ? (512 - self.instructionsSinceYield) : 0;
  if(yieldBudget < blockK || self.cyclesUntilForcedSync <= (s32)blockCycles) return nullptr;

  beginFunction(1, 5, 5);
  for(u32 i = 0; i < blockK; i++) {
    codeLines |= 1ull << ((instrs[i].address & (SectionSize - 1)) >> 6);
  }
  ++totalEmits;

  u32 fallthrough = address + blockK * 4;
  hasGteSlot = blockHasGte ? 1 : 0;

  //Direct icache line tuple verification helpers (exact tag + required valid mask; no global epoch).
  struct IcacheTuple {
    u32 lineIdx;
    u32 tag;
    u8 validMask;
  };
  auto addIcacheAddr = [](std::vector<IcacheTuple>& tuples, u32 addr) -> void {
    u32 seg = addr >> 29;
    if(seg != 0 && seg != 4) return;
    if(addr & 3) return;
    u32 phys = addr & 0x1fff'ffff;
    if(phys > memory.ramLimit && phys < 0x1fc0'0000) return;
    u32 lineIdx = addr >> 4 & 0xff;
    u32 tag = addr & CPU::InstructionCache::TagMask;
    u8 bit = u8(1u << (addr >> 2 & 3));
    for(auto& t : tuples) {
      if(t.lineIdx == lineIdx && t.tag == tag) {
        t.validMask |= bit;
        return;
      }
    }
    tuples.push_back({lineIdx, tag, bit});
  };
  auto emitIcacheTuples = [&](const std::vector<IcacheTuple>& tuples, std::vector<sljit_jump*>& misses) -> void {
    for(const auto& t : tuples) {
      auto& line = self.icache.lines[t.lineIdx];
      misses.push_back(cmp32_jump(field(&line.tag), imm(t.tag), flag_ne));
      mov32_u8(reg(0), field(&line.valid));
      and32(reg(0), reg(0), imm(t.validMask));
      misses.push_back(cmp32_jump(reg(0), imm(t.validMask), flag_ne));
    }
  };
  auto emitDynamicIcacheWord = [&](std::vector<sljit_jump*>& misses) -> void {
    //Checks R0 against icache.lines[(R0>>4)&0xff]; preserves R0, clobbers R1..R3.
    std::vector<sljit_jump*> skips;
    test32(reg(0), imm(3), set_z);
    skips.push_back(jump(flag_nz));
    mov32(reg(1), reg(0));
    lshr32(reg(1), reg(1), imm(29));
    auto isKuseg = cmp32_jump(reg(1), imm(0), flag_eq);
    skips.push_back(cmp32_jump(reg(1), imm(4), flag_ne));
    setLabel(isKuseg);

    mov32(reg(1), reg(0));
    and32(reg(1), reg(1), imm(0x1fff'ffff));
    mov64(reg(2), imm((sljit_sw)&memory.ramLimit));
    mov32(reg(2), mem(reg(2), 0));
    auto inRam = sljit_emit_cmp(compiler, SLJIT_LESS_EQUAL | SLJIT_32,
      reg(1).fst, reg(1).snd, reg(2).fst, reg(2).snd);
    skips.push_back(sljit_emit_cmp(compiler, SLJIT_LESS | SLJIT_32,
      reg(1).fst, reg(1).snd, imm(0x1fc0'0000).fst, imm(0x1fc0'0000).snd));
    setLabel(inRam);

    mov32(reg(1), reg(0));
    lshr32(reg(1), reg(1), imm(4));
    and32(reg(1), reg(1), imm(0xff));
    //sizeof(InstructionCache::Line) == 24: (idx << 4) + (idx << 3)
    shl32(reg(2), reg(1), imm(4));
    shl32(reg(1), reg(1), imm(3));
    add32(reg(1), reg(1), reg(2));
    mov64_u32(reg(1), reg(1));
    lea(reg(2), sreg(0), (const u8*)&self.icache.lines[0] - (const u8*)&self);
    add64(reg(2), reg(2), reg(1));

    mov32(reg(1), reg(0));
    and32(reg(1), reg(1), imm(CPU::InstructionCache::TagMask));
    misses.push_back(cmp32_jump(mem(reg(2), (sljit_s32)offsetof(InstructionCache::Line, tag)), reg(1), flag_ne));

    mov32(reg(1), reg(0));
    lshr32(reg(1), reg(1), imm(2));
    and32(reg(1), reg(1), imm(3));
    mov32(reg(3), imm(1));
    shl32(reg(3), reg(3), reg(1));
    mov32_u8(reg(1), mem(reg(2), (sljit_s32)offsetof(InstructionCache::Line, valid)));
    test32(reg(1), reg(3), set_z);
    misses.push_back(jump(flag_z));

    auto skipLabel = sljit_emit_label(compiler);
    for(auto j : skips) sljit_set_label(j, skipLabel);
  };

  bool dynamicTarget = false;
  u32 staticTarget = 0;
  bool branchUncond = false;
  bool fastBootCheck = false;
  if(blockBranch >= 0) {
    u32 bw = instrs[blockBranch].word;
    u32 ba = instrs[blockBranch].address;
    recompilerBranchInfo(bw, ba, staticTarget, dynamicTarget, branchUncond);
    if(!self.fastBooted && (dynamicTarget || staticTarget == 0x8003'0000)) fastBootCheck = true;
  }
  bool isStaticSelfLoop = (blockBranch >= 0 && !dynamicTarget && staticTarget == address);
  bool isStaticSelfBranch = (blockBranch >= 0 && !dynamicTarget && staticTarget == instrs[blockBranch].address);

  std::vector<IcacheTuple> bodyIcacheTuples;
  std::vector<IcacheTuple> timingEntryTuples;
  if(isCachedBlock) {
    for(u32 i = 0; i < blockK; i++) addIcacheAddr(bodyIcacheTuples, instrs[i].address);
    if(blockHasGte || blockHasMulDiv) {
      timingEntryTuples = bodyIcacheTuples;
      if(blockBranch < 0) {
        addIcacheAddr(timingEntryTuples, fallthrough);
        addIcacheAddr(timingEntryTuples, fallthrough + 4);
      } else if(branchTimingLive) {
        if(!dynamicTarget) {
          addIcacheAddr(timingEntryTuples, staticTarget);
          addIcacheAddr(timingEntryTuples, staticTarget + 4);
        }
        if(!branchUncond) {
          addIcacheAddr(timingEntryTuples, fallthrough);
          addIcacheAddr(timingEntryTuples, fallthrough + 4);
        }
      }
    }
  }

  auto canOverflow = [](u32 word) -> bool {
    u32 op = word >> 26, fn = word & 0x3f;
    return op == 0x08 || (op == 0 && (fn == 0x20 || fn == 0x22));
  };
  auto isUnconditional = [](u32 word) -> bool {
    u32 op = word >> 26, fn = word & 0x3f;
    return op == 0x02 || op == 0x03 || (op == 0 && (fn == 0x08 || fn == 0x09));
  };

  //===== unchained entry (called by run()) =====
  mov32(sreg(1), imm(0));
  mov32(reg(0), field(&self.instructionsSinceYield));
  mov32(reg(1), imm(512));
  sub32(reg(1), reg(1), reg(0));
  mov32(sreg(2), reg(1));
  mov64(sreg(3), field(&self.ram.data));
  mov64(sreg(4), field(&self.recompiler.writePagesData));

  //Guard yield budget and forced-sync window before entering body; on failure step 1 instruction
  //via the interpreter so we never overshoot yield or return executed == 0 && !left.
  //For timing-sensitive (GTE/MulDiv) KUSEG/KSEG0 blocks, also require warm icache lines at entry
  //so cold fetchSlow() bus cycles drain remaining/lzcrDelay identically to the interpreter.
  std::vector<sljit_jump*> entryFallback;
  entryFallback.push_back(sljit_emit_cmp(compiler, SLJIT_LESS | SLJIT_32,
    sreg(2).fst, sreg(2).snd, imm((sljit_sw)(s32)blockK).fst, imm((sljit_sw)(s32)blockK).snd));
  entryFallback.push_back(sljit_emit_cmp(compiler, SLJIT_SIG_LESS_EQUAL | SLJIT_32,
    field(&self.cyclesUntilForcedSync).fst, field(&self.cyclesUntilForcedSync).snd,
    imm((sljit_sw)(s32)blockCycles).fst, imm((sljit_sw)(s32)blockCycles).snd));
  if(isCachedBlock && (blockHasGte || blockHasMulDiv)) {
    emitIcacheTuples(timingEntryTuples, entryFallback);
  }
  auto entryOk = jump();
  auto entrySlow = sljit_emit_label(compiler);
  for(auto j : entryFallback) sljit_set_label(j, entrySlow);
  callf(&CPU::stepOnce);
  auto entryLeft = sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 0);
  mov32(field(&self.recompiler.executed), imm(1));
  jumpEpilog();
  setLabel(entryLeft);
  mov32_u8(field(&self.recompiler.left), imm(1));
  mov32(field(&self.recompiler.executed), imm(0));
  jumpEpilog();
  setLabel(entryOk);

  //===== block body =====
  auto bodyLabel = sljit_emit_label(compiler);
  mov64(reg(0), field(&self.recompiler.blocksExecuted));
  add64(reg(0), reg(0), imm(1));
  mov64(field(&self.recompiler.blocksExecuted), reg(0));

  struct ColdExit {
    enum class Kind : u8 { Load, Store, Overflow };
    Kind kind;
    std::vector<sljit_jump*> jumps;
    u32 index;
    u32 word;
    u32 prevPendingLoad;
    bool inDelaySlot;
    bool alreadyAdvanced;
    s32 lastGteIdx;
    s32 lastMulDivIdx;
  };
  std::vector<ColdExit> coldExits;
  std::vector<sljit_jump*> idleExitJumps;
  u32 pendingLoadReg = 0;
  s32 lastGteIdx = -1;
  s32 lastMulDivIdx = -1;

  auto emitAdvanceGte = [&](u32 slots, u32 nextFetch) -> void {
    if(!blockHasGte || (slots == 0 && nextFetch == 0)) return;
    mov32(reg(0), field(&self.gte.remaining));
    mov32_u8(reg(1), field(&self.gtePending.count));
    or32(reg(0), reg(0), reg(1));
    mov32_u8(reg(1), field(&self.gte.latch.active));
    or32(reg(0), reg(0), reg(1));
    mov32(reg(1), field(&self.gte.lzcrDelay));
    or32(reg(0), reg(0), reg(1));
    auto idleGte = cmp32_jump(reg(0), imm(0), flag_eq);
    callf(&CPU::recompilerAdvanceGte, imm(slots), imm(nextFetch));
    setLabel(idleGte);
  };

  auto emitAdvanceMulDiv = [&](u32 delta) -> void {
    if(!blockHasMulDiv || delta == 0) return;
    mov32(reg(3), field(&self.mulDivRemaining));
    sub32(reg(3), reg(3), imm(delta));
    auto nonNeg = sljit_emit_cmp(compiler, SLJIT_SIG_GREATER_EQUAL | SLJIT_32,
      reg(3).fst, reg(3).snd, SLJIT_IMM, 0);
    mov32(reg(3), imm(0));
    setLabel(nonNeg);
    mov32(field(&self.mulDivRemaining), reg(3));
  };

  auto emitCommitPendingLoad = [&](u32 regIdx) -> void {
    if(!regIdx) return;
    mov32(reg(0), field(&self.recompiler.fastLoadValue));
    mov32(gpr(regIdx), reg(0));
  };

  auto emitMaterializePendingLoad = [&](u32 regIdx) -> void {
    if(!regIdx) return;
    lea(reg(1), sreg(0), (const u8*)&self.ipu.r[regIdx] - (const u8*)&self);
    mov64(field(&self.delay.load[0].target), reg(1));
    mov32(reg(2), field(&self.recompiler.fastLoadValue));
    mov32(field(&self.delay.load[0].source), reg(2));
    mov32_u8(field(&self.delay.loadPending), imm(1));
  };

  auto emitInstruction = [&](u32 i, bool inDelaySlot) -> void {
    u32 word = instrs[i].word;
    u32 prevPendingLoad = pendingLoadReg;

    if(isLWC2(word)) {
      if(blockHasGte && lastGteIdx >= 0) emitAdvanceGte(i - lastGteIdx, 1);
      if(blockHasMulDiv && lastMulDivIdx >= 0) {
        emitAdvanceMulDiv(i - lastMulDivIdx);
        lastMulDivIdx = (s32)i;
      }
      lastGteIdx = (s32)i;

      u32 rs = word >> 21 & 31;
      u32 rt = word >> 16 & 31;
      s16 imm16 = s16(word);

      std::vector<sljit_jump*> cold;
      mov32(reg(0), gpr(rs));
      add32(reg(0), reg(0), imm(imm16));  //R0 = virtual address
      test32(reg(0), imm(3), set_z);
      cold.push_back(jump(flag_nz));
      mov32_u8(reg(1), field(&self.scc.status.enable.coprocessor2));
      cold.push_back(cmp32_jump(reg(1), imm(0), flag_eq));

      //Fast path 1: KUSEG/KSEG0 RAM
      mov32(reg(1), reg(0));
      and32(reg(1), reg(1), imm(0x7fff'ffff));
      mov64(reg(2), imm((sljit_sw)&memory.ramLimit));
      mov32(reg(2), mem(reg(2), 0));
      auto notRam = sljit_emit_cmp(compiler, SLJIT_GREATER | SLJIT_32,
        reg(1).fst, reg(1).snd, reg(2).fst, reg(2).snd);
      and32(reg(1), reg(0), imm(0x1f'ffff));
      mov64_u32(reg(1), reg(1));
      mov32(reg(0), mem(SLJIT_MEM2(SLJIT_S3, SLJIT_R1), 0));
      auto memDone = jump();

      //Fast path 2: KUSEG/KSEG0 Scratchpad
      setLabel(notRam);
      mov32(reg(1), reg(0));
      and32(reg(1), reg(1), imm(0x7fff'fc00));
      cold.push_back(cmp32_jump(reg(1), imm(0x1f80'0000), flag_ne));
      and32(reg(1), reg(0), imm(0x3ff));
      mov64_u32(reg(1), reg(1));
      mov64(reg(2), field(&self.scratchpad.data));
      mov32(reg(0), mem(SLJIT_MEM2(SLJIT_R2, SLJIT_R1), 0));

      setLabel(memDone);
      callf(&CPU::recompilerLwc2, imm(rt), reg(0));
      mov64(reg(1), field(&self.recompiler.inlineLoads));
      add64(reg(1), reg(1), imm(1));
      mov64(field(&self.recompiler.inlineLoads), reg(1));
      emitCommitPendingLoad(prevPendingLoad);
      pendingLoadReg = 0;
      coldExits.push_back({ColdExit::Kind::Load, std::move(cold), i, word, prevPendingLoad, inDelaySlot, true, lastGteIdx, lastMulDivIdx});
      return;
    }

    if(isSWC2(word)) {
      if(blockHasGte && lastGteIdx >= 0) emitAdvanceGte(i - lastGteIdx, 1);
      if(blockHasMulDiv && lastMulDivIdx >= 0) {
        emitAdvanceMulDiv(i - lastMulDivIdx);
        lastMulDivIdx = (s32)i;
      }
      lastGteIdx = (s32)i;

      u32 rs = word >> 21 & 31;
      u32 rt = word >> 16 & 31;
      s16 imm16 = s16(word);

      std::vector<sljit_jump*> cold;
      mov32(reg(0), gpr(rs));
      add32(reg(0), reg(0), imm(imm16));  //R0 = virtual address
      if(isCachedBlock && (inDelaySlot || (instrs[i].address & 0xfff) >= 0xff8)) {
        cold.push_back(jump());
      } else {
        test32(reg(0), imm(3), set_z);
        cold.push_back(jump(flag_nz));
        mov32_u8(reg(1), field(&self.scc.status.enable.coprocessor2));
        cold.push_back(cmp32_jump(reg(1), imm(0), flag_eq));

        //Fast path 1: KUSEG/KSEG0 RAM via writePages[page] in S4
        mov32(reg(1), reg(0));
        and32(reg(1), reg(1), imm(0x7fff'ffff));
        mov64(reg(2), imm((sljit_sw)&memory.ramLimit));
        mov32(reg(2), mem(reg(2), 0));
        auto notRam = sljit_emit_cmp(compiler, SLJIT_GREATER | SLJIT_32,
          reg(1).fst, reg(1).snd, reg(2).fst, reg(2).snd);
        mov32(reg(2), reg(0));
        and32(reg(2), reg(2), imm(0x1f'ffff));
        lshr32(reg(2), reg(2), imm(12));
        mov64_u32(reg(2), reg(2));
        mov64(reg(3), mem(SLJIT_MEM2(SLJIT_S4, SLJIT_R2), 3));
        cold.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL,
          reg(3).fst, reg(3).snd, SLJIT_IMM, 0));
        mov32(field(&self.recompiler.fastGteValue), reg(0));
        callf(&CPU::recompilerGetGteData, imm(rt));
        sljit_emit_op1(compiler, SLJIT_MOV32, SLJIT_R1, 0, SLJIT_RETURN_REG, 0);
        mov32(reg(0), field(&self.recompiler.fastGteValue));
        and32(reg(0), reg(0), imm(0x1f'ffff));
        mov64_u32(reg(0), reg(0));
        mov32(mem(SLJIT_MEM2(SLJIT_S3, SLJIT_R0), 0), reg(1));
        auto memDone = jump();

        //Fast path 2: KUSEG/KSEG0 Scratchpad
        setLabel(notRam);
        mov32(reg(1), reg(0));
        and32(reg(1), reg(1), imm(0x7fff'fc00));
        cold.push_back(cmp32_jump(reg(1), imm(0x1f80'0000), flag_ne));
        mov32(field(&self.recompiler.fastGteValue), reg(0));
        callf(&CPU::recompilerGetGteData, imm(rt));
        sljit_emit_op1(compiler, SLJIT_MOV32, SLJIT_R1, 0, SLJIT_RETURN_REG, 0);
        mov32(reg(0), field(&self.recompiler.fastGteValue));
        and32(reg(0), reg(0), imm(0x3ff));
        mov64_u32(reg(0), reg(0));
        mov64(reg(2), field(&self.scratchpad.data));
        mov32(mem(SLJIT_MEM2(SLJIT_R2, SLJIT_R0), 0), reg(1));

        setLabel(memDone);
        mov64(reg(1), field(&self.recompiler.inlineStores));
        add64(reg(1), reg(1), imm(1));
        mov64(field(&self.recompiler.inlineStores), reg(1));
        emitCommitPendingLoad(prevPendingLoad);
      }
      pendingLoadReg = 0;
      coldExits.push_back({ColdExit::Kind::Store, std::move(cold), i, word, prevPendingLoad, inDelaySlot, true, lastGteIdx, lastMulDivIdx});
      return;
    }

    if(isGTE(word)) {
      if(blockHasGte && lastGteIdx >= 0) emitAdvanceGte(i - lastGteIdx, 1);
      if(blockHasMulDiv && lastMulDivIdx >= 0) {
        emitAdvanceMulDiv(i - lastMulDivIdx);
        lastMulDivIdx = (s32)i;
      }
      lastGteIdx = (s32)i;

      u32 rt = word >> 16 & 31;
      bool gteLoad = isGTELoad(word);
      //Only non-bit25 COP2 moves (MFC2/CFC2/MTC2/CTC2) check coprocessor2 enable; bit25 GTE commands do not.
      if(!(word & (1u << 25))) {
        mov32_u8(reg(1), field(&self.scc.status.enable.coprocessor2));
        auto exc = cmp32_jump(reg(1), imm(0), flag_eq);
        coldExits.push_back({ColdExit::Kind::Overflow, {exc}, i, word, prevPendingLoad, inDelaySlot, true, lastGteIdx, lastMulDivIdx});
      }
      callf(&CPU::recompilerGTE, imm(word));
      if(gteLoad) {
        sljit_emit_op1(compiler, SLJIT_MOV32, SLJIT_R0, 0, SLJIT_RETURN_REG, 0);
        if(prevPendingLoad && prevPendingLoad != rt) {
          mov32(reg(1), field(&self.recompiler.fastLoadValue));
          mov32(gpr(prevPendingLoad), reg(1));
        }
        mov32(field(&self.recompiler.fastLoadValue), reg(0));
        pendingLoadReg = rt;
      } else {
        emitCommitPendingLoad(prevPendingLoad);
        pendingLoadReg = 0;
      }
      return;
    }

    if(isLoad(word)) {
      u32 opcode = word >> 26;
      u32 rs = word >> 21 & 31;
      u32 rt = word >> 16 & 31;
      s16 imm16 = s16(word);
      u32 size = (opcode == 0x20 || opcode == 0x24) ? Byte : (opcode == 0x21 || opcode == 0x25) ? Half : Word;
      bool isSigned = (opcode == 0x20 || opcode == 0x21 || opcode == 0x23);

      std::vector<sljit_jump*> cold;
      mov32(reg(0), gpr(rs));
      add32(reg(0), reg(0), imm(imm16));  //R0 = virtual address
      if(size == Half) {
        test32(reg(0), imm(1), set_z);
        cold.push_back(jump(flag_nz));
      } else if(size == Word) {
        test32(reg(0), imm(3), set_z);
        cold.push_back(jump(flag_nz));
      }

      //Fast path 1: KUSEG/KSEG0 RAM -> direct load from S3 (ram.data)
      mov32(reg(1), reg(0));
      and32(reg(1), reg(1), imm(0x7fff'ffff));
      mov64(reg(2), imm((sljit_sw)&memory.ramLimit));
      mov32(reg(2), mem(reg(2), 0));
      auto notRam = sljit_emit_cmp(compiler, SLJIT_GREATER | SLJIT_32,
        reg(1).fst, reg(1).snd, reg(2).fst, reg(2).snd);
      and32(reg(1), reg(0), imm(0x1f'ffff));
      mov64_u32(reg(1), reg(1));
      auto ramHost = mem(SLJIT_MEM2(SLJIT_S3, SLJIT_R1), 0);
      if(size == Byte) {
        if(isSigned) mov32_s8(reg(0), ramHost);
        else         mov32_u8(reg(0), ramHost);
      } else if(size == Half) {
        if(isSigned) mov32_s16(reg(0), ramHost);
        else         mov32_u16(reg(0), ramHost);
      } else {
        mov32(reg(0), ramHost);
      }
      auto memDone = jump();

      //Fast path 2: KUSEG/KSEG0 Scratchpad -> direct load from scratchpad.data
      setLabel(notRam);
      mov32(reg(1), reg(0));
      and32(reg(1), reg(1), imm(0x7fff'fc00));
      cold.push_back(cmp32_jump(reg(1), imm(0x1f80'0000), flag_ne));
      and32(reg(1), reg(0), imm(0x3ff));
      mov64_u32(reg(1), reg(1));
      mov64(reg(2), field(&self.scratchpad.data));
      auto spadHost = mem(SLJIT_MEM2(SLJIT_R2, SLJIT_R1), 0);
      if(size == Byte) {
        if(isSigned) mov32_s8(reg(0), spadHost);
        else         mov32_u8(reg(0), spadHost);
      } else if(size == Half) {
        if(isSigned) mov32_s16(reg(0), spadHost);
        else         mov32_u16(reg(0), spadHost);
      } else {
        mov32(reg(0), spadHost);
      }

      setLabel(memDone);
      mov64(reg(1), field(&self.recompiler.inlineLoads));
      add64(reg(1), reg(1), imm(1));
      mov64(field(&self.recompiler.inlineLoads), reg(1));
      if(prevPendingLoad && prevPendingLoad != rt) {
        mov32(reg(1), field(&self.recompiler.fastLoadValue));
        mov32(gpr(prevPendingLoad), reg(1));
      }
      mov32(field(&self.recompiler.fastLoadValue), reg(0));
      pendingLoadReg = rt;
      coldExits.push_back({ColdExit::Kind::Load, std::move(cold), i, word, prevPendingLoad, inDelaySlot, false, lastGteIdx, lastMulDivIdx});
      return;
    }

    if(isStore(word)) {
      u32 opcode = word >> 26;
      u32 rs = word >> 21 & 31;
      u32 rt = word >> 16 & 31;
      s16 imm16 = s16(word);
      u32 size = opcode == 0x28 ? Byte : opcode == 0x29 ? Half : Word;

      std::vector<sljit_jump*> cold;
      mov32(reg(0), gpr(rs));
      add32(reg(0), reg(0), imm(imm16));  //R0 = virtual address
      if(isCachedBlock && (inDelaySlot || (instrs[i].address & 0xfff) >= 0xff8)) {
        cold.push_back(jump());
      } else {
        if(size == Half) {
          test32(reg(0), imm(1), set_z);
          cold.push_back(jump(flag_nz));
        } else if(size == Word) {
          test32(reg(0), imm(3), set_z);
          cold.push_back(jump(flag_nz));
        }

        //Fast path 1: KUSEG/KSEG0 RAM via writePages[page] in S4 (0 C++ calls on non-code pages)
        mov32(reg(1), reg(0));
        and32(reg(1), reg(1), imm(0x7fff'ffff));
        mov64(reg(2), imm((sljit_sw)&memory.ramLimit));
        mov32(reg(2), mem(reg(2), 0));
        auto notRam = sljit_emit_cmp(compiler, SLJIT_GREATER | SLJIT_32,
          reg(1).fst, reg(1).snd, reg(2).fst, reg(2).snd);
        mov32(reg(2), reg(0));
        and32(reg(2), reg(2), imm(0x1f'ffff));
        lshr32(reg(2), reg(2), imm(12));
        mov64_u32(reg(2), reg(2));
        mov64(reg(3), mem(SLJIT_MEM2(SLJIT_S4, SLJIT_R2), 3));
        cold.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL,
          reg(3).fst, reg(3).snd, SLJIT_IMM, 0));
        and32(reg(2), reg(0), imm(0xfff));
        mov64_u32(reg(2), reg(2));
        mov32(reg(1), gpr(rt));
        auto ramHost = mem(SLJIT_MEM2(SLJIT_R3, SLJIT_R2), 0);
        if(size == Byte)      mov32_u8(ramHost, reg(1));
        else if(size == Half) mov32_u16(ramHost, reg(1));
        else                  mov32(ramHost, reg(1));
        auto memDone = jump();

        //Fast path 2: KUSEG/KSEG0 Scratchpad -> direct store to scratchpad.data
        setLabel(notRam);
        mov32(reg(1), reg(0));
        and32(reg(1), reg(1), imm(0x7fff'fc00));
        cold.push_back(cmp32_jump(reg(1), imm(0x1f80'0000), flag_ne));
        and32(reg(1), reg(0), imm(0x3ff));
        mov64_u32(reg(1), reg(1));
        mov64(reg(2), field(&self.scratchpad.data));
        mov32(reg(3), gpr(rt));
        auto spadHost = mem(SLJIT_MEM2(SLJIT_R2, SLJIT_R1), 0);
        if(size == Byte)      mov32_u8(spadHost, reg(3));
        else if(size == Half) mov32_u16(spadHost, reg(3));
        else                  mov32(spadHost, reg(3));

        setLabel(memDone);
        mov64(reg(1), field(&self.recompiler.inlineStores));
        add64(reg(1), reg(1), imm(1));
        mov64(field(&self.recompiler.inlineStores), reg(1));
        emitCommitPendingLoad(prevPendingLoad);
      }
      pendingLoadReg = 0;
      coldExits.push_back({ColdExit::Kind::Store, std::move(cold), i, word, prevPendingLoad, inDelaySlot, false, lastGteIdx, lastMulDivIdx});
      return;
    }

    //Exact PS1 runtime mulDivRemaining tracking for MTHI/MTLO cancellation and MFHI/MFLO stalls.
    if(blockHasMulDiv) {
      u32 op = word >> 26, fn = word & 0x3f;
      if(op == 0 && (fn == 0x18 || fn == 0x19 || fn == 0x1a || fn == 0x1b)) {
        lastMulDivIdx = (s32)i;
      } else if(op == 0 && (fn == 0x10 || fn == 0x12)) {  //MFHI / MFLO
        if(lastMulDivIdx >= 0) {
          emitAdvanceMulDiv(i - lastMulDivIdx);
          if(blockHasGte && lastGteIdx >= 0) {
            emitAdvanceGte(i - lastGteIdx, 1);
            lastGteIdx = (s32)i;
          }
          mov32(reg(3), field(&self.mulDivRemaining));
          auto noStall = cmp32_jump(reg(3), imm(0), flag_eq);
          callf(&CPU::recompilerMulDivStall);
          setLabel(noStall);
          lastMulDivIdx = -1;
        }
      } else if(op == 0 && fn == 0x11) {  //MTHI
        if(lastMulDivIdx >= 0) {
          emitAdvanceMulDiv(i - lastMulDivIdx);
          mov32(reg(3), field(&self.mulDivRemaining));
          auto noCancel = cmp32_jump(reg(3), imm(0), flag_eq);
          mov32(reg(3), field(&self.mulOperand));
          mov32(field(&self.ipu.lo), reg(3));
          mov32(field(&self.mulDivRemaining), imm(0));
          setLabel(noCancel);
          lastMulDivIdx = -1;
        }
      } else if(op == 0 && fn == 0x13) {  //MTLO
        if(lastMulDivIdx >= 0) {
          emitAdvanceMulDiv(i - lastMulDivIdx);
          mov32(reg(3), field(&self.mulDivRemaining));
          auto noCancel = cmp32_jump(reg(3), imm(0), flag_eq);
          mov32(field(&self.ipu.hi), imm(0));
          mov32(field(&self.mulDivRemaining), imm(0));
          setLabel(noCancel);
          lastMulDivIdx = -1;
        }
      }
    }
    sljit_jump* ovf = nullptr;
    emitNative(word, &ovf);
    if(ovf) coldExits.push_back({ColdExit::Kind::Overflow, {ovf}, i, word, prevPendingLoad, inDelaySlot, false, lastGteIdx, lastMulDivIdx});
    if(prevPendingLoad && nativeDestReg(word) != prevPendingLoad) {
      emitCommitPendingLoad(prevPendingLoad);
    }
    pendingLoadReg = 0;
  };

  //===== straight-run prefix =====
  u32 prefixEnd = blockBranch >= 0 ? (u32)blockBranch : blockK;
  for(u32 i = 0; i < prefixEnd; i++) emitInstruction(i, false);

  //===== optional branch + delay slot =====
  u32 branchAddress = 0, delayAddress = 0;
  bool delayNeedsBranchState = false;
  if(blockBranch >= 0) {
    branchAddress = instrs[blockBranch].address;
    delayAddress = instrs[blockBranch + 1].address;
    u32 branchWord = instrs[blockBranch].word;
    u32 delayWord = instrs[blockBranch + 1].word;
    u32 branchPrevPendingLoad = pendingLoadReg;

    u32 branchLink = emitBranchCompute(branchWord, branchAddress);  //R0=target, R1=take
    if(branchLink) {
      mov32(reg(2), imm(branchAddress + 8));
      emitStore(branchLink, reg(2));
    }
    if(branchPrevPendingLoad && branchPrevPendingLoad != branchLink) {
      //Preserve R0 (target) and R1 (take) across commit.
      mov32(reg(4), reg(0));
      emitCommitPendingLoad(branchPrevPendingLoad);
      mov32(reg(0), reg(4));
    }
    pendingLoadReg = 0;

    if(fastBootCheck) {
      auto noRedirect = cmp32_jump(reg(1), imm(0), flag_eq);
      auto notTrigger = cmp32_jump(reg(0), imm(0x8003'0000), flag_ne);
      callf(&CPU::recompilerFastBootRedirect, reg(0));
      sljit_emit_op1(compiler, SLJIT_MOV32, SLJIT_R0, 0, SLJIT_RETURN_REG, 0);
      mov32(reg(1), imm(1));  //only reached when take != 0
      auto afterRedirect = sljit_emit_label(compiler);
      sljit_set_label(noRedirect, afterRedirect);
      sljit_set_label(notTrigger, afterRedirect);
    }

    //Compute nextPC = take ? target : fallthrough into ipu.pc (and ipu.pd = nextPC + 4).
    if(isUnconditional(branchWord)) {
      mov32(field(&self.ipu.pc), reg(0));
      add32(reg(2), reg(0), imm(4));
      mov32(field(&self.ipu.pd), reg(2));
    } else {
      mov32(reg(2), imm(fallthrough));
      cmp32(reg(1), imm(0), set_z);
      cmov32(reg(2), reg(0), reg(2), flag_ne);
      mov32(field(&self.ipu.pc), reg(2));
      add32(reg(2), reg(2), imm(4));
      mov32(field(&self.ipu.pd), reg(2));
    }

    //Populate delay.branch[0] when the delay slot can call a cold helper or idle().
    delayNeedsBranchState = isLoad(delayWord) || isStore(delayWord) || isLWC2(delayWord) || isSWC2(delayWord) || isGTE(delayWord) || canOverflow(delayWord);
    if(delayNeedsBranchState) {
      mov32_u8(field(&self.delay.branch[0].slot), imm(1));
      mov32_u8(field(&self.delay.branch[0].take), reg(1));
      mov32(field(&self.delay.branch[0].address), reg(0));
      mov32_u8(field(&self.delay.branchPending), imm(1));
    }

    //Self-branch idle detection (delay word == 0 on a taken self-branch with IE enabled).
    //Must match delay-slots.cpp (`delay.branch[0].address == ipu.pc && ipu.pb == ipu.pc + 4`):
    //only a branch targeting itself (`branchAddress`) enters idle(), never a multi-instruction
    //loop jumping back to the block head (`address != branchAddress`).
    if(delayWord == 0 && (isStaticSelfBranch || dynamicTarget)) {
      if(dynamicTarget || fastBootCheck) {
        auto noIdle = cmp32_jump(reg(1), imm(0), flag_eq);
        auto notSelf = cmp32_jump(reg(0), imm(branchAddress), flag_ne);
        mov32_u8(reg(2), field(&self.scc.status.frame[0].interruptEnable));
        auto noEnable = cmp32_jump(reg(2), imm(0), flag_eq);
        idleExitJumps.push_back(jump());
        auto afterIdle = sljit_emit_label(compiler);
        sljit_set_label(noIdle, afterIdle);
        sljit_set_label(notSelf, afterIdle);
        sljit_set_label(noEnable, afterIdle);
      } else {
        auto noIdle = cmp32_jump(reg(1), imm(0), flag_eq);
        mov32_u8(reg(2), field(&self.scc.status.frame[0].interruptEnable));
        auto noEnable = cmp32_jump(reg(2), imm(0), flag_eq);
        idleExitJumps.push_back(jump());
        auto afterIdle = sljit_emit_label(compiler);
        sljit_set_label(noIdle, afterIdle);
        sljit_set_label(noEnable, afterIdle);
      }
    }

    //Execute the delay slot.
    emitInstruction(blockK - 1, true);
    mov32(field(&self.ipu.pb), imm(delayAddress));
    if(delayNeedsBranchState) {
      mov32_u8(field(&self.delay.branch[0].slot), imm(0));
      mov32_u8(field(&self.delay.branch[0].take), imm(0));
      mov32(field(&self.delay.branch[0].address), imm(0));
      mov32_u8(field(&self.delay.branchPending), imm(0));
    }
  } else {
    mov32(field(&self.ipu.pb), imm(instrs[blockK - 1].address));
    mov32(field(&self.ipu.pc), imm(fallthrough));
    mov32(field(&self.ipu.pd), imm(fallthrough + 4));
  }

  //===== normal block exit: advance trailing GTE/MulDiv, verify exact icache lines, bank cycles, count, clear r0, tail-chain =====
  if(blockHasGte && lastGteIdx >= 0) {
    emitAdvanceGte(blockK - lastGteIdx, 0);
  }
  if(blockHasMulDiv && lastMulDivIdx >= 0) {
    emitAdvanceMulDiv((blockK - 1) - lastMulDivIdx);
  }
  std::vector<sljit_jump*> icacheMissJumps;
  sljit_label* icacheOkLabel = nullptr;
  if(isCachedBlock) {
    if(blockBranch < 0) {
      std::vector<IcacheTuple> exitTuples = bodyIcacheTuples;
      addIcacheAddr(exitTuples, fallthrough);
      addIcacheAddr(exitTuples, fallthrough + 4);
      emitIcacheTuples(exitTuples, icacheMissJumps);
    } else if(!dynamicTarget && isUnconditional(instrs[blockBranch].word)) {
      std::vector<IcacheTuple> exitTuples = bodyIcacheTuples;
      addIcacheAddr(exitTuples, staticTarget);
      addIcacheAddr(exitTuples, staticTarget + 4);
      emitIcacheTuples(exitTuples, icacheMissJumps);
    } else if(!dynamicTarget) {
      emitIcacheTuples(bodyIcacheTuples, icacheMissJumps);
      std::vector<IcacheTuple> takenTuples;
      std::vector<IcacheTuple> fallTuples;
      addIcacheAddr(takenTuples, staticTarget);
      addIcacheAddr(takenTuples, staticTarget + 4);
      addIcacheAddr(fallTuples, fallthrough);
      addIcacheAddr(fallTuples, fallthrough + 4);
      //Skip tuples already guaranteed checked by bodyIcacheTuples (e.g. static self-loop target).
      auto pruneCovered = [&](std::vector<IcacheTuple>& dst) -> void {
        dst.erase(std::remove_if(dst.begin(), dst.end(), [&](const IcacheTuple& t) {
          for(const auto& b : bodyIcacheTuples) {
            if(b.lineIdx == t.lineIdx && b.tag == t.tag && (b.validMask & t.validMask) == t.validMask) {
              return true;
            }
          }
          return false;
        }), dst.end());
      };
      pruneCovered(takenTuples);
      pruneCovered(fallTuples);
      if(!takenTuples.empty() || !fallTuples.empty()) {
        mov32(reg(0), field(&self.ipu.pc));
        auto isFall = cmp32_jump(reg(0), imm(staticTarget), flag_ne);
        emitIcacheTuples(takenTuples, icacheMissJumps);
        auto afterBranchCheck = jump();
        setLabel(isFall);
        emitIcacheTuples(fallTuples, icacheMissJumps);
        setLabel(afterBranchCheck);
      }
    } else {
      emitIcacheTuples(bodyIcacheTuples, icacheMissJumps);
      mov32(reg(0), field(&self.ipu.pc));
      emitDynamicIcacheWord(icacheMissJumps);
      add32(reg(0), reg(0), imm(4));
      emitDynamicIcacheWord(icacheMissJumps);
    }
    icacheOkLabel = sljit_emit_label(compiler);
  }
  if(!blockHasGte) {
    mov32_u8(reg(0), field(&self.gte.latch.active));
    auto noLatch = cmp32_jump(reg(0), imm(0), flag_eq);
    mov32(reg(0), field(&self.gte.latch.slots));
    add32(reg(0), reg(0), imm(blockK));
    mov32(field(&self.gte.latch.slots), reg(0));
    setLabel(noLatch);
  }
  mov32(reg(0), field(&self.accruedCycles));
  add32(reg(0), reg(0), imm(blockCycles));
  mov32(field(&self.accruedCycles), reg(0));
  mov32(reg(0), field(&self.cyclesUntilForcedSync));
  sub32(reg(0), reg(0), imm(blockCycles));
  mov32(field(&self.cyclesUntilForcedSync), reg(0));
  add32(sreg(1), sreg(1), imm(blockK));
  mov32(field(&self.ipu.r[0]), imm(0));

  std::vector<sljit_jump*> leaveJumps;
  if(pendingLoadReg) {
    emitMaterializePendingLoad(pendingLoadReg);
    leaveJumps.push_back(jump());
  } else {
    //Leave to run()/stepOnce() if GTE pipeline or multiply/divide is still active across block end.
    if(blockHasGte) {
      mov32(reg(0), field(&self.gte.remaining));
      mov32_u8(reg(1), field(&self.gtePending.count));
      or32(reg(0), reg(0), reg(1));
      mov32_u8(reg(1), field(&self.gte.latch.active));
      or32(reg(0), reg(0), reg(1));
      mov32(reg(1), field(&self.gte.lzcrDelay));
      or32(reg(0), reg(0), reg(1));
      leaveJumps.push_back(cmp32_jump(reg(0), imm(0), flag_ne));
    }
    if(blockHasMulDiv) {
      mov32(reg(0), field(&self.mulDivRemaining));
      leaveJumps.push_back(cmp32_jump(reg(0), imm(0), flag_ne));
    }
    //Check yield budget, forced sync window, and pending enabled interrupts before chaining.
    leaveJumps.push_back(cmp32_jump(sreg(1), sreg(2), flag_uge));
    leaveJumps.push_back(sljit_emit_cmp(compiler, SLJIT_SIG_LESS_EQUAL | SLJIT_32,
      field(&self.cyclesUntilForcedSync).fst, field(&self.cyclesUntilForcedSync).snd,
      imm((sljit_sw)(s32)blockCycles).fst, imm((sljit_sw)(s32)blockCycles).snd));
    mov32_u8(reg(0), field(&self.scc.cause.interruptPending));
    mov32_u8(reg(1), field(&self.scc.status.interruptMask));
    and32(reg(0), reg(0), reg(1));
    auto noIrq = cmp32_jump(reg(0), imm(0), flag_eq);
    mov32_u8(reg(0), field(&self.scc.status.frame[0].interruptEnable));
    leaveJumps.push_back(cmp32_jump(reg(0), imm(0), flag_ne));
    setLabel(noIrq);

    mov32(reg(0), field(&self.ipu.pc));  //R0 = nextPC

    //Direct native backward jump for tight static self-loops (skips sectionTable & indirect branch).
    if(isStaticSelfLoop) {
      auto notSelf = cmp32_jump(reg(0), imm(address), flag_ne);
      mov32(reg(1), sreg(1));
      add32(reg(1), reg(1), imm(blockK));
      leaveJumps.push_back(sljit_emit_cmp(compiler, SLJIT_GREATER | SLJIT_32,
        reg(1).fst, reg(1).snd, sreg(2).fst, sreg(2).snd));
      mov64(reg(1), field(&self.recompiler.chainHits));
      add64(reg(1), reg(1), imm(1));
      mov64(field(&self.recompiler.chainHits), reg(1));
      sljit_set_label(sljit_emit_jump(compiler, SLJIT_JUMP), bodyLabel);
      setLabel(notSelf);
    }

    //Do not tail-chain out to an unchecked block while gte.latch.active is set (run() checks hasGte).
    if(!blockHasGte) {
      mov32_u8(reg(1), field(&self.gte.latch.active));
      leaveJumps.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
    }

    //Patch-free compact sectionTable tail-chaining (KUSEG=0, KSEG0=1, KSEG1=2; RAM 0..1535, BIOS 1536..1919).
    mov32(reg(1), reg(0));
    lshr32(reg(1), reg(1), imm(29));
    mov32(reg(2), imm(0));
    auto segDone0 = cmp32_jump(reg(1), imm(0), flag_eq);
    sub32(reg(2), reg(1), imm(3));  //4->1, 5->2
    leaveJumps.push_back(sljit_emit_cmp(compiler, SLJIT_LESS | SLJIT_32,
      reg(1).fst, reg(1).snd, imm(4).fst, imm(4).snd));
    leaveJumps.push_back(sljit_emit_cmp(compiler, SLJIT_GREATER | SLJIT_32,
      reg(1).fst, reg(1).snd, imm(5).fst, imm(5).snd));
    setLabel(segDone0);

    mov32(reg(1), reg(0));
    and32(reg(1), reg(1), imm(0x1fff'ffff));
    auto isRam = sljit_emit_cmp(compiler, SLJIT_LESS_EQUAL | SLJIT_32,
      reg(1).fst, reg(1).snd, imm(0x007f'ffff).fst, imm(0x007f'ffff).snd);
    leaveJumps.push_back(sljit_emit_cmp(compiler, SLJIT_LESS | SLJIT_32,
      reg(1).fst, reg(1).snd, imm(0x1fc0'0000).fst, imm(0x1fc0'0000).snd));
    leaveJumps.push_back(sljit_emit_cmp(compiler, SLJIT_GREATER | SLJIT_32,
      reg(1).fst, reg(1).snd, imm(0x1fc7'ffff).fst, imm(0x1fc7'ffff).snd));
    sub32(reg(1), reg(1), imm(0x1fc0'0000));
    lshr32(reg(1), reg(1), imm(12));
    shl32(reg(2), reg(2), imm(7));  //slot * BiosPages (128)
    add32(reg(1), reg(1), reg(2));
    add32(reg(1), reg(1), imm(BiosSectionBase));
    auto idxReady = jump();
    setLabel(isRam);
    and32(reg(1), reg(1), imm(0x1f'ffff));
    lshr32(reg(1), reg(1), imm(12));
    shl32(reg(2), reg(2), imm(9));  //slot * RamPages (512)
    add32(reg(1), reg(1), reg(2));
    setLabel(idxReady);

    mov64_u32(reg(1), reg(1));
    mov64(reg(2), field(&self.recompiler.sectionTableData));
    mov64(reg(2), mem(SLJIT_MEM2(SLJIT_R2, SLJIT_R1), 3));
    leaveJumps.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL,
      reg(2).fst, reg(2).snd, SLJIT_IMM, 0));
    mov32(reg(3), reg(0));
    and32(reg(3), reg(3), imm(0xffff'f000));
    leaveJumps.push_back(cmp32_jump(mem(reg(2), (sljit_s32)offsetof(Section, virtualBase)), reg(3), flag_ne));
    lshr32(reg(3), reg(0), imm(2));
    and32(reg(3), reg(3), imm(SectionWords - 1));
    mov64_u32(reg(3), reg(3));
    add64(reg(2), reg(2), imm((sljit_sw)offsetof(Section, bodies)));
    mov64(reg(0), mem(SLJIT_MEM2(SLJIT_R2, SLJIT_R3), 3));
    leaveJumps.push_back(sljit_emit_cmp(compiler, SLJIT_EQUAL,
      reg(0).fst, reg(0).snd, SLJIT_IMM, 0));
    mov64(reg(1), field(&self.recompiler.chainHits));
    add64(reg(1), reg(1), imm(1));
    mov64(field(&self.recompiler.chainHits), reg(1));
    sljit_emit_ijump(compiler, SLJIT_JUMP, SLJIT_R0, 0);
  }

  //===== normal leave label: invalidate prefetched[0..1] (or seed them if GTE/MulDiv is live) =====
  auto leaveLabel = sljit_emit_label(compiler);
  for(auto j : leaveJumps) sljit_set_label(j, leaveLabel);
  mov32_u8(field(&self.onDieHalf), imm(0));
  if(blockHasGte || blockHasMulDiv) {
    mov32(reg(0), field(&self.mulDivRemaining));
    mov32(reg(1), field(&self.gte.remaining));
    or32(reg(0), reg(0), reg(1));
    mov32_u8(reg(1), field(&self.gtePending.count));
    or32(reg(0), reg(0), reg(1));
    mov32(reg(1), field(&self.gte.lzcrDelay));
    or32(reg(0), reg(0), reg(1));
    auto noSeed = cmp32_jump(reg(0), imm(0), flag_eq);
    callf(&CPU::recompilerSeedPrefetch);
    auto seeded = jump();
    setLabel(noSeed);
    mov32(field(&self.prefetched[0].address), imm(~0u));
    mov32(field(&self.prefetched[1].address), imm(~0u));
    setLabel(seeded);
  } else {
    mov32(field(&self.prefetched[0].address), imm(~0u));
    mov32(field(&self.prefetched[1].address), imm(~0u));
  }
  mov32(field(&self.recompiler.executed), sreg(1));
  jumpEpilog();

  //===== chained entry (jumped to by other compiled blocks' tail-chains) =====
  auto chainedLabel = sljit_emit_label(compiler);
  std::vector<sljit_jump*> chainFail;
  mov32(reg(0), sreg(1));
  add32(reg(0), reg(0), imm(blockK));
  chainFail.push_back(sljit_emit_cmp(compiler, SLJIT_GREATER | SLJIT_32,
    reg(0).fst, reg(0).snd, sreg(2).fst, sreg(2).snd));
  chainFail.push_back(sljit_emit_cmp(compiler, SLJIT_SIG_LESS_EQUAL | SLJIT_32,
    field(&self.cyclesUntilForcedSync).fst, field(&self.cyclesUntilForcedSync).snd,
    imm((sljit_sw)(s32)blockCycles).fst, imm((sljit_sw)(s32)blockCycles).snd));
  if(isCachedBlock && (blockHasGte || blockHasMulDiv)) {
    emitIcacheTuples(timingEntryTuples, chainFail);
  }
  sljit_set_label(sljit_emit_jump(compiler, SLJIT_JUMP), bodyLabel);
  auto chainBail = sljit_emit_label(compiler);
  for(auto j : chainFail) sljit_set_label(j, chainBail);
  mov32_u8(field(&self.onDieHalf), imm(0));
  mov32(field(&self.prefetched[0].address), imm(~0u));
  mov32(field(&self.prefetched[1].address), imm(~0u));
  mov32(field(&self.recompiler.executed), sreg(1));
  jumpEpilog();

  //===== cold icache populate stub (runs only on conflict eviction, first run, FlushCache, or codeEnable==0) =====
  if(!icacheMissJumps.empty()) {
    auto icacheMissLabel = sljit_emit_label(compiler);
    for(auto j : icacheMissJumps) sljit_set_label(j, icacheMissLabel);
    mov32(reg(1), field(&self.ipu.pc));
    callf(&CPU::recompilerPopulateIcacheRange, imm(address), imm(instrs[blockK - 1].address), reg(1));
    sljit_set_label(sljit_emit_jump(compiler, SLJIT_JUMP), icacheOkLabel);
  }

  //===== cold self-branch idle exit =====
  if(!idleExitJumps.empty()) {
    auto idleLabel = sljit_emit_label(compiler);
    for(auto j : idleExitJumps) sljit_set_label(j, idleLabel);
    if(blockHasGte && lastGteIdx >= 0) {
      emitAdvanceGte(blockK - lastGteIdx, 0);
    } else if(!blockHasGte) {
      mov32_u8(reg(0), field(&self.gte.latch.active));
      auto noLatchIdle = cmp32_jump(reg(0), imm(0), flag_eq);
      mov32(reg(0), field(&self.gte.latch.slots));
      add32(reg(0), reg(0), imm(blockK));
      mov32(field(&self.gte.latch.slots), reg(0));
      setLabel(noLatchIdle);
    }
    if(blockHasMulDiv && lastMulDivIdx >= 0) {
      emitAdvanceMulDiv((blockK - 1) - lastMulDivIdx);
    }
    if(isCachedBlock) {
      callf(&CPU::recompilerPopulateIcacheRange, imm(address), imm(delayAddress), imm(branchAddress));
    }
    mov32(field(&self.ipu.pb), imm(delayAddress));
    mov32(field(&self.ipu.pc), imm(branchAddress));
    mov32(field(&self.ipu.pd), imm(branchAddress + 4));
    mov32_u8(field(&self.delay.branch[0].slot), imm(1));
    mov32_u8(field(&self.delay.branch[0].take), imm(1));
    mov32(field(&self.delay.branch[0].address), imm(branchAddress));
    mov32_u8(field(&self.delay.branchPending), imm(1));
    mov32(reg(0), field(&self.accruedCycles));
    add32(reg(0), reg(0), imm(blockCycles));
    mov32(field(&self.accruedCycles), reg(0));
    mov32(reg(0), field(&self.cyclesUntilForcedSync));
    sub32(reg(0), reg(0), imm(blockCycles));
    mov32(field(&self.cyclesUntilForcedSync), reg(0));
    add32(sreg(1), sreg(1), imm(blockK));
    callf(&CPU::recompilerIdleIfSelfBranch);
    mov32_u8(field(&self.onDieHalf), imm(0));
    mov32(field(&self.prefetched[0].address), imm(~0u));
    mov32(field(&self.prefetched[1].address), imm(~0u));
    mov32(field(&self.recompiler.executed), sreg(1));
    jumpEpilog();
  }

  //===== cold exits (MMIO, KSEG1, BIOS, SMC code pages, misaligned/bus/overflow exceptions) =====
  for(auto& ce : coldExits) {
    auto label = sljit_emit_label(compiler);
    for(auto j : ce.jumps) sljit_set_label(j, label);

    u32 insAddr = instrs[ce.index].address;
    u32 prevAddr = ce.index > 0 ? instrs[ce.index - 1].address : (insAddr - 4);
    u32 rt = ce.word >> 16 & 31;
    u32 op = ce.word >> 26;

    //Preserve R0 (virtual address for Load/Store) across setup and cold pre-calls.
    bool isMemCold = (ce.kind == ColdExit::Kind::Load || ce.kind == ColdExit::Kind::Store);
    if(isMemCold) {
      mov32(field(&self.recompiler.fastGteValue), reg(0));
    }

    //Bank elapsed cycles before cold helper so ioSynchronize() sees accurate timing.
    u32 bankCycles = ce.kind == ColdExit::Kind::Overflow ? cyclesAt[ce.index + 1] : cyclesAt[ce.index];
    if(bankCycles) {
      mov32(reg(1), field(&self.accruedCycles));
      add32(reg(1), reg(1), imm(bankCycles));
      mov32(field(&self.accruedCycles), reg(1));
      mov32(reg(1), field(&self.cyclesUntilForcedSync));
      sub32(reg(1), reg(1), imm(bankCycles));
      mov32(field(&self.cyclesUntilForcedSync), reg(1));
    }

    //Advance pending GTE/MulDiv state up to this cold exit instruction (when not already advanced inline).
    if(!ce.alreadyAdvanced) {
      if(blockHasGte && ce.lastGteIdx >= 0) {
        emitAdvanceGte(ce.index - ce.lastGteIdx, 1);
      }
      if(blockHasMulDiv && ce.lastMulDivIdx >= 0) {
        emitAdvanceMulDiv(ce.index - ce.lastMulDivIdx);
      }
    }

    //Restore exact architectural PC/PD/PB and pipeline word for exceptions/io/epilogue.
    mov32(field(&self.pipeline.address), imm(insAddr));
    mov32(field(&self.pipeline.instruction), imm(ce.word));
    if(ce.inDelaySlot) {
      mov32(field(&self.ipu.pb), imm(branchAddress));
      mov32(field(&self.ipu.pc), imm(delayAddress));
      mov32(reg(1), imm(delayAddress + 4));
      mov32_u8(reg(2), field(&self.delay.branch[0].take));
      auto notTaken = cmp32_jump(reg(2), imm(0), flag_eq);
      mov32(reg(1), field(&self.delay.branch[0].address));
      setLabel(notTaken);
      mov32(field(&self.ipu.pd), reg(1));
    } else {
      mov32(field(&self.ipu.pb), imm(prevAddr));
      mov32(field(&self.ipu.pc), imm(insAddr));
      mov32(field(&self.ipu.pd), imm(insAddr + 4));
    }

    //Populate KUSEG/KSEG0 icache lines up to this instruction + fetchAhead(pd, pd+4) BEFORE any store
    //modifies RAM, without polluting later unreached lines in the block.
    if(isCachedBlock) {
      mov32(reg(1), field(&self.ipu.pd));
      callf(&CPU::recompilerPopulateIcacheRange, imm(address), imm(insAddr), reg(1));
    }

    emitMaterializePendingLoad(ce.prevPendingLoad);
    if(isMemCold) {
      mov32(reg(4), field(&self.recompiler.fastGteValue));
    }

    if(ce.kind == ColdExit::Kind::Load) {
      switch(op) {
      case 0x20: callf(&CPU::recompilerLoadSlow<Byte, true>,  imm(rt), reg(4)); break;
      case 0x21: callf(&CPU::recompilerLoadSlow<Half, true>,  imm(rt), reg(4)); break;
      case 0x23: callf(&CPU::recompilerLoadSlow<Word, true>,  imm(rt), reg(4)); break;
      case 0x24: callf(&CPU::recompilerLoadSlow<Byte, false>, imm(rt), reg(4)); break;
      case 0x25: callf(&CPU::recompilerLoadSlow<Half, false>, imm(rt), reg(4)); break;
      case 0x32: callf(&CPU::recompilerLwc2Slow,              imm(rt), reg(4)); break;
      }
    } else if(ce.kind == ColdExit::Kind::Store) {
      if(op == 0x3a) {
        callf(&CPU::recompilerSwc2Slow, imm(rt), reg(4));
      } else {
        mov32(reg(3), gpr(rt));
        switch(op) {
        case 0x28: callf(&CPU::recompilerStoreSlow<Byte>, reg(4), reg(3)); break;
        case 0x29: callf(&CPU::recompilerStoreSlow<Half>, reg(4), reg(3)); break;
        case 0x2b: callf(&CPU::recompilerStoreSlow<Word>, reg(4), reg(3)); break;
        }
      }
    } else {
      if(isGTE(ce.word)) {
        callf(&CPU::recompilerGTE, imm(ce.word));
      } else {
        mov64(reg(1), field(&self.recompiler.overflowExits));
        add64(reg(1), reg(1), imm(1));
        mov64(field(&self.recompiler.overflowExits), reg(1));
        callf(&CPU::recompilerRaiseOverflow);
      }
    }

    if(!blockHasGte && !ce.alreadyAdvanced && ce.index > 0) {
      mov32_u8(reg(1), field(&self.gte.latch.active));
      auto noLatchCold = cmp32_jump(reg(1), imm(0), flag_eq);
      mov32(reg(1), field(&self.gte.latch.slots));
      add32(reg(1), reg(1), imm(ce.index));
      mov32(field(&self.gte.latch.slots), reg(1));
      setLabel(noLatchCold);
    }
    callf(&CPU::recompilerEpilogue);
    mov32_u8(field(&self.onDieHalf), imm(0));
    mov32(field(&self.prefetched[0].address), imm(~0u));
    mov32(field(&self.prefetched[1].address), imm(~0u));
    mov32(reg(0), sreg(1));
    add32(reg(0), reg(0), imm(ce.index + 1));
    mov32(field(&self.recompiler.executed), reg(0));
    jumpEpilog();
  }

  memory::jitprotect(false);
  auto code = (u8*)sljit_generate_code(compiler, 0, &allocator);
  body = (u8*)sljit_get_label_addr(chainedLabel);
  allocator.reserve(sljit_get_generated_code_size(compiler));
  resetCompiler();
  memory::jitprotect(true);
  if(lookAheadActive) {
    if((bool)self.fastBooted != lookAheadBaseFastBooted || memory.ramLimit != lookAheadBaseRamLimit) {
      lookAheadForceDropEmitted = true;
    }
    LookAheadEmit entry;
    entry.sectionIndex = sectionIndex(address);
    entry.wordIndex = wordIndex(address);
    entry.address = address;
    entry.virtualBase = address & 0xffff'f000;
    entry.words.reserve(instrs.size());
    for(const auto& instr : instrs) entry.words.push_back(instr.word);
    lookAheadEmits.push_back(std::move(entry));
  }
  return code;
}
