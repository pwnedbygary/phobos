//The block compiler's translation of the R3000A's instructions into host machine code (recompiler.cpp
//plans the blocks and runs main()'s paths around these bodies).
//
//A block compiles natively only the pure integer instructions: the ALU and shifts, the HI/LO moves,
//multiply and divide, the immediates, and the branches and jumps -- everything that touches nothing
//but ipu.r[], hi, lo, the delay slots and mulDiv*. Everything else (the loads and stores, the
//coprocessors, the GTE, syscall, break, the reserved instructions) is run whole by stepOnce(), the
//interpreter's own path, and ends the block (recompiler.cpp), so the two agree instruction for
//instruction and the interpreter stays the reference.
//
//The compiled bodies reproduce the interpreters' own arithmetic exactly (interpreter-ipu.cpp): the
//same signed-overflow checks, the same division-by-zero and INT32_MIN/-1 results, the same multiply
//timing, and CPU::store()'s writes -- a load of the same register still pending is cancelled,
//readTarget is cleared when it names the register, and r0 is written and then zeroed by the epilogue.

//The instructions a block compiles natively: SPECIAL's ALU, shifts, HI/LO, multiply/divide and the
//jr/jalr pair, REGIMM's branches, and the immediate and branch opcodes. Everything else -- the loads
//and stores, the coprocessors, the GTE, syscall, break, the reserved instructions -- is interpreted.
auto CPU::Recompiler::isNative(u32 instruction) -> bool {
  switch(instruction >> 26) {
  case 0x00:
    switch(instruction & 0x3f) {
    case 0x00: case 0x02: case 0x03: case 0x04: case 0x06: case 0x07:  //sll, srl, sra, sllv, srlv, srav
    case 0x08: case 0x09:                                              //jr, jalr
    case 0x10: case 0x11: case 0x12: case 0x13:                        //mfhi, mthi, mflo, mtlo
    case 0x18: case 0x19: case 0x1a: case 0x1b:                        //mult, multu, div, divu
    case 0x20: case 0x21: case 0x22: case 0x23:                        //add, addu, sub, subu
    case 0x24: case 0x25: case 0x26: case 0x27:                        //and, or, xor, nor
    case 0x2a: case 0x2b:                                              //slt, sltu
      return true;
    }
    return false;
  case 0x01:                                                           //regimm: bltz, bgez and their links
    return true;
  case 0x02: case 0x03:                                                //j, jal
  case 0x04: case 0x05: case 0x06: case 0x07:                          //beq, bne, blez, bgtz
  case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f:
  case 0x20: case 0x21: case 0x23: case 0x24: case 0x25:               //lb, lh, lw, lbu, lhu
  case 0x28: case 0x29: case 0x2b:                                     //sb, sh, sw
    return true;                                                       //the immediates, lui, basic loads/stores
  }
  return false;
}

auto CPU::Recompiler::isLoad(u32 instruction) -> bool {
  switch(instruction >> 26) {
  case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: return true;  //lb, lh, lw, lbu, lhu
  }
  return false;
}

auto CPU::Recompiler::isStore(u32 instruction) -> bool {
  switch(instruction >> 26) {
  case 0x28: case 0x29: case 0x2b: return true;                        //sb, sh, sw
  }
  return false;
}

//The GPR written directly by a non-branch, non-load native instruction (0 for none or r0).
auto CPU::Recompiler::nativeDestReg(u32 instruction) -> u32 {
  u32 opcode = instruction >> 26;
  if(opcode == 0x00) {
    u32 funct = instruction & 0x3f;
    switch(funct) {
    case 0x00: case 0x02: case 0x03: case 0x04: case 0x06: case 0x07:  //shifts
    case 0x10: case 0x12:                                              //mfhi, mflo
    case 0x20: case 0x21: case 0x22: case 0x23:                        //add, addu, sub, subu
    case 0x24: case 0x25: case 0x26: case 0x27:                        //and, or, xor, nor
    case 0x2a: case 0x2b:                                              //slt, sltu
      return instruction >> 11 & 31;
    }
    return 0;
  }
  if(opcode >= 0x08 && opcode <= 0x0f) return instruction >> 16 & 31;  //immediates, lui
  return 0;
}

//The instructions that change where the CPU goes after their delay slot: the blocks end at them.
auto CPU::Recompiler::isBranch(u32 instruction) -> bool {
  switch(instruction >> 26) {
  case 0x00: return (instruction & 0x3f) == 0x08 || (instruction & 0x3f) == 0x09;  //jr, jalr
  case 0x01: return true;                                                           //regimm
  case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:                 //j, jal, beq..bgtz
    return true;
  }
  return false;
}

//CPU::store()'s write to a guest register (delay-slots.cpp): a load of the same register still
//pending is cancelled, readTarget is cleared when it names this register, and the register is
//written. (A block starts with nothing pending and runs no loads of its own, so the cancellation
//never fires inside one; the check keeps the code identical to the interpreter's regardless.) r0 is
//written and then zeroed by the epilogue, as the interpreter's r0 is.
//
//Milestone 2A.2a: while a fast-path body is being compiled (fastStore), the checks above -- which a
//quiescent fast block never exercises -- are skipped and only the write is emitted; the block's exit
//zeroes r0 once, exactly as the interpreter's per-instruction epilogue does.
auto CPU::Recompiler::emitStore(u32 rd, const op_base& value) -> void {
  if(fastStore) { emitStoreFast(rd, value); return; }
  //the pointer comparisons and the null write are pointer-sized: delay.load[0].target is a u32*
  lea(reg(1), sreg(0), (const u8*)&self.ipu.r[rd] - (const u8*)&self);
  auto keep = sljit_emit_cmp(compiler, flag_ne,
    field(&self.delay.load[0].target).fst, field(&self.delay.load[0].target).snd,
    reg(1).fst, reg(1).snd);
  mov64(field(&self.delay.load[0].target), imm(0));
  setLabel(keep);
  if(rd) {
    auto skip = cmp32_jump(field(&self.readTarget), imm(rd), flag_ne);
    mov32(field(&self.readTarget), imm(0));
    setLabel(skip);
  }
  mov32(gpr(rd), value);
}

//Milestone 2A.2a: CPU::store()'s write for a fast-path block, stripped to the write itself. A fast block
//starts quiescent (delay.load[0].target null, readTarget zero) and runs no loads, so the pending-load
//cancellation and the readTarget clear above never fire inside one; r0 is left to the block's exit, which
//zeroes it once, exactly as the interpreter's per-instruction epilogue does. One host store instead of ten.
auto CPU::Recompiler::emitStoreFast(u32 rd, const op_base& value) -> void {
  if(rd) mov32(gpr(rd), value);
}

//The signed-overflow check ADD, ADDI and SUB make (interpreter-ipu.cpp:8, :13, :300). ADD and ADDI
//overflow on ~(a ^ b) & (a ^ result) & 0x8000'0000; SUB's is (rs ^ rt) & (rs ^ (rs - rt)) &
//0x8000'0000 -- the same expression without the complement -- so `subtract` drops that step. a is in
//R0, b in R1, the result in R2; it returns the jump to take on overflow.
auto CPU::Recompiler::emitOverflowCheck(bool subtract) -> sljit_jump* {
  mov32(reg(3), reg(0));
  xor32(reg(3), reg(3), reg(1));        //R3 = a ^ b
  if(!subtract) xor32(reg(3), reg(3), imm(-1));  //R3 = ~(a ^ b): ADD/ADDI complement it, SUB does not
  xor32(reg(0), reg(0), reg(2));        //R0 = a ^ result
  and32(reg(0), reg(0), reg(3));
  and32(reg(0), reg(0), imm(0x8000'0000));
  return cmp32_jump(reg(0), imm(0), flag_ne);
}

//CPU::branch() (delay-slots.cpp): records where the branch goes and whether it takes; the epilogue's
//processDelayBranch() then moves the program counter on. The link instructions record the return
//address with CPU::store() afterwards, as the interpreter's do.
auto CPU::Recompiler::emitBranchStore(const op_base& target, const op_base& take) -> void {
  mov32_u8(field(&self.delay.branch[1].slot), imm(1));
  mov32_u8(field(&self.delay.branch[1].take), take);
  mov32(field(&self.delay.branch[1].address), target);
  mov32_u8(field(&self.delay.branchPending), imm(2));
}

auto CPU::Recompiler::emitNative(u32 instruction) -> void {
  u32 opcode = instruction >> 26;
  u32 rs = instruction >> 21 & 31;
  u32 rt = instruction >> 16 & 31;
  u32 rd = instruction >> 11 & 31;
  u32 sa = instruction >> 6 & 31;
  u32 funct = instruction & 0x3f;
  s16 imm16 = s16(instruction);
  u32 immu16 = u16(instruction);
  u32 imm26 = instruction & 0x03ff'ffff;

  if(isBranch(instruction)) {
    emitBranch(instruction);
    return;
  }

  switch(opcode) {
  case 0x00:
    switch(funct) {
    case 0x00: {  //SLL rd, rt, sa
      mov32(reg(0), gpr(rt));
      shl32(reg(0), reg(0), imm(sa));
      emitStore(rd, reg(0));
      return;
    }
    case 0x02: {  //SRL rd, rt, sa
      mov32(reg(0), gpr(rt));
      lshr32(reg(0), reg(0), imm(sa));
      emitStore(rd, reg(0));
      return;
    }
    case 0x03: {  //SRA rd, rt, sa
      mov32(reg(0), gpr(rt));
      ashr32(reg(0), reg(0), imm(sa));
      emitStore(rd, reg(0));
      return;
    }
    case 0x04: {  //SLLV rd, rt, rs
      mov32(reg(0), gpr(rt));
      mov32(reg(1), gpr(rs));
      and32(reg(1), reg(1), imm(31));
      shl32(reg(0), reg(0), reg(1));
      emitStore(rd, reg(0));
      return;
    }
    case 0x06: {  //SRLV rd, rt, rs
      mov32(reg(0), gpr(rt));
      mov32(reg(1), gpr(rs));
      and32(reg(1), reg(1), imm(31));
      lshr32(reg(0), reg(0), reg(1));
      emitStore(rd, reg(0));
      return;
    }
    case 0x07: {  //SRAV rd, rt, rs
      mov32(reg(0), gpr(rt));
      mov32(reg(1), gpr(rs));
      and32(reg(1), reg(1), imm(31));
      ashr32(reg(0), reg(0), reg(1));
      emitStore(rd, reg(0));
      return;
    }
    case 0x10: {  //MFHI rd
      //Fast blocks guarantee mulDivRemaining == 0 at entry and exclude MULT/MULTU/DIV/DIVU from every
      //position (including branch delay slots), so no stall call is needed under fastStore.
      if(!fastStore) callf(&CPU::recompilerMulDivStall);
      mov32(reg(0), field(&self.ipu.hi));
      emitStore(rd, reg(0));
      return;
    }
    case 0x11: {  //MTHI rs
      mov32(reg(0), field(&self.mulDivRemaining));
      auto skip = cmp32_jump(reg(0), imm(0), flag_eq);
      mov32(field(&self.mulDivRemaining), imm(0));
      mov32(reg(1), field(&self.mulOperand));
      mov32(field(&self.ipu.lo), reg(1));
      setLabel(skip);
      mov32(reg(0), gpr(rs));
      mov32(field(&self.ipu.hi), reg(0));
      return;
    }
    case 0x12: {  //MFLO rd
      //See MFHI above: mulDivRemaining is always 0 inside a fast block.
      if(!fastStore) callf(&CPU::recompilerMulDivStall);
      mov32(reg(0), field(&self.ipu.lo));
      emitStore(rd, reg(0));
      return;
    }
    case 0x13: {  //MTLO rs: cancelling a pending multiply/divide zeroes HI (the interpreter's MTLO), and LO takes rs
      mov32(reg(0), field(&self.mulDivRemaining));
      auto skip = cmp32_jump(reg(0), imm(0), flag_eq);
      mov32(field(&self.mulDivRemaining), imm(0));
      mov32(field(&self.ipu.hi), imm(0));
      setLabel(skip);
      mov32(reg(0), gpr(rs));
      mov32(field(&self.ipu.lo), reg(0));
      return;
    }
    case 0x18: emitMultiply(instruction, true); return;   //MULT
    case 0x19: emitMultiply(instruction, false); return;  //MULTU
    case 0x1a: emitDivide(instruction, true); return;     //DIV
    case 0x1b: emitDivide(instruction, false); return;    //DIVU
    case 0x20: {  //ADD rd, rs, rt
      mov32(reg(0), gpr(rs));
      mov32(reg(1), gpr(rt));
      mov32(reg(2), reg(0));
      add32(reg(2), reg(2), reg(1));
      auto overflow = emitOverflowCheck(false);
      emitStore(rd, reg(2));
      auto done = jump();
      setLabel(overflow);
      callf(&CPU::recompilerRaiseOverflow);
      setLabel(done);
      return;
    }
    case 0x21: {  //ADDU rd, rs, rt
      mov32(reg(0), gpr(rs));
      add32(reg(0), reg(0), gpr(rt));
      emitStore(rd, reg(0));
      return;
    }
    case 0x22: {  //SUB rd, rs, rt
      mov32(reg(0), gpr(rs));
      mov32(reg(1), gpr(rt));
      mov32(reg(2), reg(0));
      sub32(reg(2), reg(2), reg(1));
      auto overflow = emitOverflowCheck(true);
      emitStore(rd, reg(2));
      auto done = jump();
      setLabel(overflow);
      callf(&CPU::recompilerRaiseOverflow);
      setLabel(done);
      return;
    }
    case 0x23: {  //SUBU rd, rs, rt
      mov32(reg(0), gpr(rs));
      sub32(reg(0), reg(0), gpr(rt));
      emitStore(rd, reg(0));
      return;
    }
    case 0x24: {  //AND rd, rs, rt
      mov32(reg(0), gpr(rs));
      and32(reg(0), reg(0), gpr(rt));
      emitStore(rd, reg(0));
      return;
    }
    case 0x25: {  //OR rd, rs, rt
      mov32(reg(0), gpr(rs));
      or32(reg(0), reg(0), gpr(rt));
      emitStore(rd, reg(0));
      return;
    }
    case 0x26: {  //XOR rd, rs, rt
      mov32(reg(0), gpr(rs));
      xor32(reg(0), reg(0), gpr(rt));
      emitStore(rd, reg(0));
      return;
    }
    case 0x27: {  //NOR rd, rs, rt
      mov32(reg(0), gpr(rs));
      or32(reg(0), reg(0), gpr(rt));
      xor32(reg(0), reg(0), imm(-1));
      emitStore(rd, reg(0));
      return;
    }
    case 0x2a: {  //SLT rd, rs, rt
      mov32(reg(0), gpr(rs));
      cmp32(reg(0), gpr(rt), set_slt);
      mov32_f(reg(0), flag_slt);
      emitStore(rd, reg(0));
      return;
    }
    case 0x2b: {  //SLTU rd, rs, rt
      mov32(reg(0), gpr(rs));
      cmp32(reg(0), gpr(rt), set_ult);
      mov32_f(reg(0), flag_ult);
      emitStore(rd, reg(0));
      return;
    }
    }
    return;
  }

  switch(opcode) {
  case 0x08: {  //ADDI rt, rs, imm
    mov32(reg(0), gpr(rs));
    mov32(reg(1), imm(imm16));
    mov32(reg(2), reg(0));
    add32(reg(2), reg(2), reg(1));
    auto overflow = emitOverflowCheck(false);
    emitStore(rt, reg(2));
    auto done = jump();
    setLabel(overflow);
    callf(&CPU::recompilerRaiseOverflow);
    setLabel(done);
    return;
  }
  case 0x09: {  //ADDIU rt, rs, imm
    mov32(reg(0), gpr(rs));
    mov32(reg(1), imm(imm16));
    add32(reg(0), reg(0), reg(1));
    emitStore(rt, reg(0));
    return;
  }
  case 0x0a: {  //SLTI rt, rs, imm
    mov32(reg(0), gpr(rs));
    mov32(reg(1), imm(imm16));
    cmp32(reg(0), reg(1), set_slt);
    mov32_f(reg(0), flag_slt);
    emitStore(rt, reg(0));
    return;
  }
  case 0x0b: {  //SLTIU rt, rs, imm
    mov32(reg(0), gpr(rs));
    mov32(reg(1), imm(imm16));
    cmp32(reg(0), reg(1), set_ult);
    mov32_f(reg(0), flag_ult);
    emitStore(rt, reg(0));
    return;
  }
  case 0x0c: {  //ANDI rt, rs, imm
    mov32(reg(0), gpr(rs));
    and32(reg(0), reg(0), imm(immu16));
    emitStore(rt, reg(0));
    return;
  }
  case 0x0d: {  //ORI rt, rs, imm
    mov32(reg(0), gpr(rs));
    or32(reg(0), reg(0), imm(immu16));
    emitStore(rt, reg(0));
    return;
  }
  case 0x0e: {  //XORI rt, rs, imm
    mov32(reg(0), gpr(rs));
    xor32(reg(0), reg(0), imm(immu16));
    emitStore(rt, reg(0));
    return;
  }
  case 0x0f: {  //LUI rt, imm
    mov32(reg(0), imm(immu16));
    shl32(reg(0), reg(0), imm(16));
    emitStore(rt, reg(0));
    return;
  }
  case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: {  //LB, LH, LW, LBU, LHU
    if(!fastStore) emitLoadSlow(instruction);
    return;
  }
  case 0x28: case 0x29: case 0x2b: {  //SB, SH, SW
    if(!fastStore) emitStoreSlow(instruction);
    return;
  }
  }
}

//Slow-body native load (LB/LBU/LH/LHU/LW). Inline fast path handles aligned KUSEG/KSEG0 scratchpad
//reads when !breakpoint.active && !scc.status.cache.isolate (0 extra cycles, matching readIO() +
//beginBusTransaction()/endBusTransaction() + load(), including clearing onDieHalf); everything else
//calls recompilerRead<Size, Signed>(). Note: run() already gates breakpoint.active and
//scc.status.cache.isolate to stepOnce(), so those checks here are defensive belt-and-braces.
auto CPU::Recompiler::emitLoadSlow(u32 instruction) -> void {
  static_assert(sizeof(self.onDieHalf) == 1);
  u32 opcode = instruction >> 26;
  u32 rs = instruction >> 21 & 31;
  u32 rt = instruction >> 16 & 31;
  s16 imm16 = s16(instruction);

  u32 size = (opcode == 0x20 || opcode == 0x24) ? Byte : (opcode == 0x21 || opcode == 0x25) ? Half : Word;
  bool isSigned = (opcode == 0x20 || opcode == 0x21 || opcode == 0x23);

  mov32(reg(0), gpr(rs));
  add32(reg(0), reg(0), imm(imm16));  //R0 = virtual address

  std::vector<sljit_jump*> fallback;
  mov32_u8(reg(1), field(&self.breakpoint.active));
  fallback.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
  mov32_u8(reg(1), field(&self.scc.status.cache.isolate));
  fallback.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
  mov32(reg(1), reg(0));
  and32(reg(1), reg(1), imm(0x7fff'fc00));
  fallback.push_back(cmp32_jump(reg(1), imm(0x1f80'0000), flag_ne));
  if(size == Half) {
    mov32(reg(1), reg(0));
    and32(reg(1), reg(1), imm(1));
    fallback.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
  } else if(size == Word) {
    mov32(reg(1), reg(0));
    and32(reg(1), reg(1), imm(3));
    fallback.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
  }

  //Scratchpad fast read: scratchpad.data[addr & 0x3ff]; clear onDieHalf to match beginBusTransaction().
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
  //CPU::load(ipu.r[rt], data) for load opcodes (opcode >= 0x20 does not clear readTarget here)
  lea(reg(1), sreg(0), (const u8*)&self.ipu.r[rt] - (const u8*)&self);
  auto keep = sljit_emit_cmp(compiler, flag_ne,
    field(&self.delay.load[0].target).fst, field(&self.delay.load[0].target).snd,
    reg(1).fst, reg(1).snd);
  mov64(field(&self.delay.load[0].target), imm(0));
  setLabel(keep);
  mov64(field(&self.delay.load[1].target), reg(1));
  mov32(field(&self.delay.load[1].source), reg(0));
  mov32_u8(field(&self.delay.loadPending), imm(2));
  mov64(reg(1), field(&self.recompiler.nativeLoadStores));
  add64(reg(1), reg(1), imm(1));
  mov64(field(&self.recompiler.nativeLoadStores), reg(1));
  auto done = jump();

  for(auto j : fallback) setLabel(j);
  switch(opcode) {
  case 0x20: callf(&CPU::recompilerRead<Byte, true>,  imm(rt), reg(0)); break;
  case 0x21: callf(&CPU::recompilerRead<Half, true>,  imm(rt), reg(0)); break;
  case 0x23: callf(&CPU::recompilerRead<Word, true>,  imm(rt), reg(0)); break;
  case 0x24: callf(&CPU::recompilerRead<Byte, false>, imm(rt), reg(0)); break;
  case 0x25: callf(&CPU::recompilerRead<Half, false>, imm(rt), reg(0)); break;
  }
  setLabel(done);
}

//Slow-body native store (SB/SH/SW). Inline fast path pushes aligned buffered KUSEG/KSEG0 RAM stores
//directly into writeQueue when !breakpoint.active && !scc.status.cache.isolate && writeQueue.count < 4;
//everything else (scratchpad, KSEG1, MMIO, full writeQueue, unaligned, breakpoints, isolate) calls
//recompilerWrite<Size>(). Note: run() already gates breakpoint.active and scc.status.cache.isolate to
//stepOnce(), so those checks here are defensive belt-and-braces.
auto CPU::Recompiler::emitStoreSlow(u32 instruction) -> void {
  static_assert(sizeof(CPU::WriteQueue::Entry) == 16);
  u32 opcode = instruction >> 26;
  u32 rs = instruction >> 21 & 31;
  u32 rt = instruction >> 16 & 31;
  s16 imm16 = s16(instruction);

  u32 size = opcode == 0x28 ? Byte : opcode == 0x29 ? Half : Word;
  u32 lanes = (1u << size) - 1;

  mov32(reg(0), gpr(rs));
  add32(reg(0), reg(0), imm(imm16));  //R0 = virtual address

  std::vector<sljit_jump*> fallback;
  mov32_u8(reg(1), field(&self.breakpoint.active));
  fallback.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
  mov32_u8(reg(1), field(&self.scc.status.cache.isolate));
  fallback.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
  if(size == Half) {
    mov32(reg(1), reg(0));
    and32(reg(1), reg(1), imm(1));
    fallback.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
  } else if(size == Word) {
    mov32(reg(1), reg(0));
    and32(reg(1), reg(1), imm(3));
    fallback.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
  }
  //KUSEG or KSEG0 only (bits 30:29 == 0)
  mov32(reg(1), reg(0));
  and32(reg(1), reg(1), imm(0x6000'0000));
  fallback.push_back(cmp32_jump(reg(1), imm(0), flag_ne));
  //(addr & 0x7fff'ffff) <= memory.ramLimit
  mov32(reg(1), reg(0));
  and32(reg(1), reg(1), imm(0x7fff'ffff));
  mov64(reg(2), imm((sljit_sw)&memory.ramLimit));
  mov32(reg(2), mem(reg(2), 0));
  fallback.push_back(sljit_emit_cmp(compiler, SLJIT_GREATER | SLJIT_32,
    reg(1).fst, reg(1).snd, reg(2).fst, reg(2).snd));
  //writeQueue.count < 4
  mov32(reg(2), field(&self.writeQueue.count));
  fallback.push_back(sljit_emit_cmp(compiler, SLJIT_GREATER_EQUAL | SLJIT_32,
    reg(2).fst, reg(2).snd, imm(4).fst, imm(4).snd));

  //Match CPU::write<Size> + queueWrite(): ioPoll = {}, push {physical, data, size, lanes}
  mov32(field(&self.ioPoll.address), imm(0));
  mov32(field(&self.ioPoll.pc), imm(0));
  mov32(field(&self.ioPoll.count), imm(0));
  add32(reg(3), field(&self.writeQueue.head), reg(2));
  and32(reg(3), reg(3), imm(3));
  shl32(reg(3), reg(3), imm(4));  //slot * sizeof(Entry) (16)
  mov64_u32(reg(3), reg(3));
  lea(reg(4), sreg(0), (const u8*)&self.writeQueue.entries[0] - (const u8*)&self);
  add64(reg(4), reg(4), reg(3));
  mov32(mem(reg(4), (sljit_sw)offsetof(CPU::WriteQueue::Entry, address)), reg(1));
  mov32(reg(3), gpr(rt));
  mov32(mem(reg(4), (sljit_sw)offsetof(CPU::WriteQueue::Entry, data)), reg(3));
  mov32(mem(reg(4), (sljit_sw)offsetof(CPU::WriteQueue::Entry, size)), imm(size));
  mov32(mem(reg(4), (sljit_sw)offsetof(CPU::WriteQueue::Entry, lanes)), imm(lanes));
  add32(reg(2), reg(2), imm(1));
  mov32(field(&self.writeQueue.count), reg(2));
  mov64(reg(1), field(&self.recompiler.nativeLoadStores));
  add64(reg(1), reg(1), imm(1));
  mov64(field(&self.recompiler.nativeLoadStores), reg(1));
  auto done = jump();

  for(auto j : fallback) setLabel(j);
  mov32(reg(1), gpr(rt));
  switch(opcode) {
  case 0x28: callf(&CPU::recompilerWrite<Byte>, reg(0), reg(1)); break;
  case 0x29: callf(&CPU::recompilerWrite<Half>, reg(0), reg(1)); break;
  case 0x2b: callf(&CPU::recompilerWrite<Word>, reg(0), reg(1)); break;
  }
  setLabel(done);
}

//A branch or jump, computed but not committed (interpreter-ipu.cpp): it works out where it goes (R0) and
//whether it takes (R1), and returns the register the link address would go to (0 for none) -- without
//recording either. emitBranch() below commits them exactly as the interpreter's do; a fast-path block
//computes first so it can check its target's instruction-cache line before it commits the link register,
//which for JALR rd == rs or BLTZAL/BGEZAL rs == 31 is also the branch's own input.
auto CPU::Recompiler::emitBranchCompute(u32 instruction) -> u32 {
  u32 opcode = instruction >> 26;
  u32 rs = instruction >> 21 & 31;
  u32 rt = instruction >> 16 & 31;
  u32 rd = instruction >> 11 & 31;
  u32 funct = instruction & 0x3f;
  s16 imm16 = s16(instruction);
  u32 imm26 = instruction & 0x03ff'ffff;

  //R0: where it goes. R1: whether it takes (0 or 1). R2, R3: scratch.
  u32 link = 0;  //the register the link address goes to, or 0 for none

  switch(opcode) {
  case 0x00:
    if(funct == 0x08) {          //JR rs
      mov32(reg(0), gpr(rs));
      mov32(reg(1), imm(1));
      break;
    }
    if(funct == 0x09) {          //JALR rd, rs
      mov32(reg(0), gpr(rs));
      mov32(reg(1), imm(1));
      link = rd;
      break;
    }
    return 0;
  case 0x01: {                   //REGIMM: the decoder maps every rs field to bltz, bgez, bltzal or bgezal
    u32 regImm = instruction >> 16 & 0x1f;
    bool less = (regImm & 1) == 0;                 //even fields test rs < 0, odd fields rs >= 0
    mov32(reg(0), gpr(rs));
    cmp32(reg(0), imm(0), less ? set_slt : set_sge);
    mov32_f(reg(1), less ? flag_slt : flag_sge);
    //the target: PD + (imm << 2)
    mov32(reg(2), field(&self.ipu.pd));
    mov32(reg(3), imm(imm16));
    shl32(reg(3), reg(3), imm(2));
    add32(reg(0), reg(2), reg(3));
    if(regImm == 0x10 || regImm == 0x11) link = 31;  //bltzal, bgezal
    break;
  }
  case 0x02: {                   //J imm
    mov32(reg(0), field(&self.ipu.pd));
    and32(reg(0), reg(0), imm(0xf000'0000));
    mov32(reg(2), imm(imm26));
    shl32(reg(2), reg(2), imm(2));
    add32(reg(0), reg(0), reg(2));
    mov32(reg(1), imm(1));
    break;
  }
  case 0x03: {                   //JAL imm
    mov32(reg(0), field(&self.ipu.pd));
    and32(reg(0), reg(0), imm(0xf000'0000));
    mov32(reg(2), imm(imm26));
    shl32(reg(2), reg(2), imm(2));
    add32(reg(0), reg(0), reg(2));
    mov32(reg(1), imm(1));
    link = 31;
    break;
  }
  case 0x04: {                   //BEQ rs, rt, imm
    mov32(reg(2), gpr(rs));
    mov32(reg(3), gpr(rt));
    cmp32(reg(2), reg(3), set_z);
    mov32_f(reg(1), flag_z);
    mov32(reg(0), field(&self.ipu.pd));
    mov32(reg(2), imm(imm16));
    shl32(reg(2), reg(2), imm(2));
    add32(reg(0), reg(0), reg(2));
    break;
  }
  case 0x05: {                   //BNE rs, rt, imm
    mov32(reg(2), gpr(rs));
    mov32(reg(3), gpr(rt));
    cmp32(reg(2), reg(3), set_z);
    mov32_f(reg(1), flag_ne);
    mov32(reg(0), field(&self.ipu.pd));
    mov32(reg(2), imm(imm16));
    shl32(reg(2), reg(2), imm(2));
    add32(reg(0), reg(0), reg(2));
    break;
  }
  case 0x06: {                   //BLEZ rs, imm
    mov32(reg(0), gpr(rs));
    cmp32(reg(0), imm(0), set_sle);
    mov32_f(reg(1), flag_sle);
    mov32(reg(2), field(&self.ipu.pd));
    mov32(reg(3), imm(imm16));
    shl32(reg(3), reg(3), imm(2));
    add32(reg(0), reg(2), reg(3));
    break;
  }
  case 0x07: {                   //BGTZ rs, imm
    mov32(reg(0), gpr(rs));
    cmp32(reg(0), imm(0), set_sgt);
    mov32_f(reg(1), flag_sgt);
    mov32(reg(2), field(&self.ipu.pd));
    mov32(reg(3), imm(imm16));
    shl32(reg(3), reg(3), imm(2));
    add32(reg(0), reg(2), reg(3));
    break;
  }
  }

  return link;
}

//A branch or jump, committed: emitBranchCompute() has worked out where it goes and whether it takes; this
//records them with CPU::branch() and -- for the link instructions -- the return address with CPU::store(),
//exactly as the interpreter's do. The epilogue's processDelayBranch() then moves the program counter on,
//checks the idle loop, and handles fastBooted.
auto CPU::Recompiler::emitBranch(u32 instruction) -> void {
  u32 link = emitBranchCompute(instruction);
  emitBranchStore(reg(0), reg(1));

  //the link address: PD + 4 (interpreter-ipu.cpp: store(RA, PD + 4), or store(rd, PD + 4) for jalr)
  if(link) {
    mov32(reg(2), field(&self.ipu.pd));
    add32(reg(2), reg(2), imm(4));
    emitStore(link, reg(2));
  }
}

//MULT/MULTU (interpreter-ipu.cpp): the product's halves go to LO and HI, the timing to
//mulDivRemaining (by the multiplicand's magnitude), and the multiplicand to mulOperand.
auto CPU::Recompiler::emitMultiply(u32 instruction, bool isSigned) -> void {
  u32 rs = instruction >> 21 & 31;
  u32 rt = instruction >> 16 & 31;

  //the product: the interpreter multiplies s64(rs) by s64(rt) (MULT) or u64(rs) by u64(rt) (MULTU),
  //so each operand is widened by its sign or not before the 64-bit multiply
  if(isSigned) { mov64_s32(reg(0), gpr(rs)); mov64_s32(reg(1), gpr(rt)); }
  else         { mov64_u32(reg(0), gpr(rs)); mov64_u32(reg(1), gpr(rt)); }
  if(isSigned) lmul64_sw(reg(2), reg(3), reg(0), reg(1));
  else         lmul64_uw(reg(2), reg(3), reg(0), reg(1));
  //a 32-by-32 product fits in 64 bits: reg2 is the product itself (reg3 is only its sign extension,
  //0 or -1), so LO is the product's low word and HI its high word
  mov32(field(&self.ipu.lo), reg(2));
  lshr64(reg(2), reg(2), imm(32));
  mov32(field(&self.ipu.hi), reg(2));

  //the timing: the multiplicand's magnitude (signed: ~rs when rs < 0), by which powers of two it
  //reaches decides how long the multiply takes
  mov32(reg(0), gpr(rs));
  mov32(reg(2), reg(0));
  if(isSigned) {
    auto positive = cmp32_jump(reg(0), imm(0), flag_sge);
    xor32(reg(2), reg(2), imm(-1));
    setLabel(positive);
  }
  mov32(reg(3), reg(2));
  lshr32(reg(3), reg(3), imm(11));
  auto small = cmp32_jump(reg(3), imm(0), flag_eq);
  mov32(reg(3), reg(2));
  lshr32(reg(3), reg(3), imm(20));
  auto medium = cmp32_jump(reg(3), imm(0), flag_eq);
  mov32(field(&self.mulDivRemaining), imm(14));
  auto done = jump();
  setLabel(small);
  mov32(field(&self.mulDivRemaining), imm(7));
  auto done2 = jump();
  setLabel(medium);
  mov32(field(&self.mulDivRemaining), imm(10));
  setLabel(done2);
  setLabel(done);
  mov32(field(&self.mulOperand), reg(0));
}

//DIV/DIVU (interpreter-ipu.cpp): the quotient and remainder go to LO and HI, the timing to
//mulDivRemaining and the dividend to mulOperand; a zero divisor gives the interpreter's own results
//(DIV: LO = rs < 0 ? +1 : -1, HI = rs; DIVU: LO = -1, HI = rs), and INT32_MIN / -1 goes through the
//64-bit division without trapping, as the interpreter's cast to s64 gives.
auto CPU::Recompiler::emitDivide(u32 instruction, bool isSigned) -> void {
  u32 rs = instruction >> 21 & 31;
  u32 rt = instruction >> 16 & 31;

  //the interpreter divides s64(rs) by s64(rt) (DIV) or u64(rs) by u64(rt) (DIVU), so each operand is
  //widened by its sign or not; a 64-bit division also gives INT32_MIN / -1 without trapping, as the
  //interpreter's cast to s64 does
  if(isSigned) { mov64_s32(reg(0), gpr(rs)); mov64_s32(reg(1), gpr(rt)); }
  else         { mov64_u32(reg(0), gpr(rs)); mov64_u32(reg(1), gpr(rt)); }
  mov32(field(&self.mulDivRemaining), imm(37));
  mov32(field(&self.mulOperand), reg(0));

  auto zero = cmp32_jump(reg(1), imm(0), flag_eq);
  if(isSigned) divmod64_sw(reg(2), reg(3), reg(0), reg(1));
  else         divmod64_uw(reg(2), reg(3), reg(0), reg(1));
  mov32(field(&self.ipu.lo), reg(2));
  mov32(field(&self.ipu.hi), reg(3));
  auto done = jump();

  setLabel(zero);
  if(isSigned) {
    mov32(reg(2), imm(1));
    auto negative = cmp32_jump(reg(0), imm(0), flag_slt);
    mov32(reg(2), imm(-1));
    setLabel(negative);
  } else {
    mov32(reg(2), imm(-1));
  }
  mov32(field(&self.ipu.lo), reg(2));
  mov32(field(&self.ipu.hi), reg(0));
  setLabel(done);
}

//An instruction the interpreter must run: stepOnce() runs it whole -- its fetch, its waits, its
//decode, its epilogue -- and the block ends after it. If it left (an exception or a breakpoint:
//main() would return with the epilogue already run inside stepOnce), the instruction is not counted
//and the block leaves too, so main() returns as the interpreter's would; otherwise it is counted and
//the block goes on. The jump's label is `leave`, not `left`: the member it sets is named `left`.
auto CPU::Recompiler::emitHelper(u32 count) -> void {
  callf(&CPU::stepOnce);
  auto leave = sljit_emit_cmp(compiler, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_RETURN_REG, 0, SLJIT_IMM, 0);
  mov32(field(&executed), imm(count + 1));
  jumpEpilog();
  setLabel(leave);
  mov32_u8(field(&left), imm(1));
  mov32(field(&executed), imm(count));
  jumpEpilog();
}
