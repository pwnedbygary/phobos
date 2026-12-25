//The block compiler's translation of the R3000A's integer instructions into host machine code
//(recompiler.cpp handles block planning, inline RAM/scratchpad loads & stores, load-delay tracking,
//tail-chaining, and cold exits).
//
//All ALU, shift, HI/LO, native 32x32->64 multiply/divide (matching exact PS1 DIV/DIVU edge cases
//for divide-by-zero and INT32_MIN/-1 without trapping), and branch/jump instructions compile inline
//with zero C++ calls on the hot path.

//The instructions a block compiles natively: SPECIAL's ALU, shifts, HI/LO, multiply/divide and the
//jr/jalr pair, REGIMM's branches, the immediate/lui/branch opcodes, and basic loads/stores.
//Everything else (LWL/LWR/SWL/SWR, coprocessors, GTE, syscall, break, reserved) runs in stepOnce().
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
  case 0x32: case 0x3a:                                                //lwc2, swc2
    return true;
  case 0x12:                                                           //cop2: mfc2, cfc2, mtc2, ctc2, gte ops
    return isGTE(instruction);
  }
  return false;
}

auto CPU::Recompiler::isGTE(u32 instruction) -> bool {
  if((instruction >> 26) != 0x12) return false;
  if(instruction & (1u << 25)) return true;  //GTE command
  u32 rs = instruction >> 21 & 0x1f;
  return rs == 0x00 || rs == 0x02 || rs == 0x04 || rs == 0x06;  //mfc2, cfc2, mtc2, ctc2
}

auto CPU::Recompiler::isGTELoad(u32 instruction) -> bool {
  if((instruction >> 26) != 0x12 || (instruction & (1u << 25))) return false;
  u32 rs = instruction >> 21 & 0x1f;
  return rs == 0x00 || rs == 0x02;  //mfc2, cfc2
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

auto CPU::Recompiler::isLWC2(u32 instruction) -> bool {
  return (instruction >> 26) == 0x32;
}

auto CPU::Recompiler::isSWC2(u32 instruction) -> bool {
  return (instruction >> 26) == 0x3a;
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

auto CPU::Recompiler::isBranch(u32 instruction) -> bool {
  switch(instruction >> 26) {
  case 0x00: return (instruction & 0x3f) == 0x08 || (instruction & 0x3f) == 0x09;  //jr, jalr
  case 0x01: return true;                                                           //regimm
  case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:                 //j, jal, beq..bgtz
    return true;
  }
  return false;
}

//Bare write to a guest GPR (r0 writes are discarded; load-delay cancellation is tracked statically
//at compile time by recompiler.cpp).
auto CPU::Recompiler::emitStore(u32 rd, const op_base& value) -> void {
  if(rd) mov32(gpr(rd), value);
}

//Signed-overflow check matching interpreter-ipu.cpp:
//  ADD/ADDI: ~(a ^ b) & (a ^ result) & 0x8000'0000
//  SUB:       (a ^ b) & (a ^ result) & 0x8000'0000
//a is in R0, b in R1, result in R2; returns the jump to take on overflow.
auto CPU::Recompiler::emitOverflowCheck(bool subtract) -> sljit_jump* {
  mov32(reg(3), reg(0));
  xor32(reg(3), reg(3), reg(1));
  if(!subtract) xor32(reg(3), reg(3), imm(-1));
  xor32(reg(0), reg(0), reg(2));
  and32(reg(0), reg(0), reg(3));
  and32(reg(0), reg(0), imm(0x8000'0000));
  return cmp32_jump(reg(0), imm(0), flag_ne);
}

auto CPU::Recompiler::emitNative(u32 instruction, sljit_jump** overflowOut) -> void {
  u32 opcode = instruction >> 26;
  u32 rs = instruction >> 21 & 31;
  u32 rt = instruction >> 16 & 31;
  u32 rd = instruction >> 11 & 31;
  u32 sa = instruction >> 6 & 31;
  u32 funct = instruction & 0x3f;
  s16 imm16 = s16(instruction);
  u32 immu16 = u16(instruction);

  switch(opcode) {
  case 0x00:
    switch(funct) {
    case 0x00: {  //SLL rd, rt, sa
      if(!rd) return;
      mov32(reg(0), gpr(rt));
      shl32(reg(0), reg(0), imm(sa));
      emitStore(rd, reg(0));
      return;
    }
    case 0x02: {  //SRL rd, rt, sa
      if(!rd) return;
      mov32(reg(0), gpr(rt));
      lshr32(reg(0), reg(0), imm(sa));
      emitStore(rd, reg(0));
      return;
    }
    case 0x03: {  //SRA rd, rt, sa
      if(!rd) return;
      mov32(reg(0), gpr(rt));
      ashr32(reg(0), reg(0), imm(sa));
      emitStore(rd, reg(0));
      return;
    }
    case 0x04: {  //SLLV rd, rt, rs
      if(!rd) return;
      mov32(reg(0), gpr(rt));
      mov32(reg(1), gpr(rs));
      and32(reg(1), reg(1), imm(31));
      shl32(reg(0), reg(0), reg(1));
      emitStore(rd, reg(0));
      return;
    }
    case 0x06: {  //SRLV rd, rt, rs
      if(!rd) return;
      mov32(reg(0), gpr(rt));
      mov32(reg(1), gpr(rs));
      and32(reg(1), reg(1), imm(31));
      lshr32(reg(0), reg(0), reg(1));
      emitStore(rd, reg(0));
      return;
    }
    case 0x07: {  //SRAV rd, rt, rs
      if(!rd) return;
      mov32(reg(0), gpr(rt));
      mov32(reg(1), gpr(rs));
      and32(reg(1), reg(1), imm(31));
      ashr32(reg(0), reg(0), reg(1));
      emitStore(rd, reg(0));
      return;
    }
    case 0x10: {  //MFHI rd (caller advances/stalls mulDivRemaining when blockHasMulDiv)
      if(!rd) return;
      mov32(reg(0), field(&self.ipu.hi));
      emitStore(rd, reg(0));
      return;
    }
    case 0x11: {  //MTHI rs
      mov32(reg(0), gpr(rs));
      mov32(field(&self.ipu.hi), reg(0));
      return;
    }
    case 0x12: {  //MFLO rd
      if(!rd) return;
      mov32(reg(0), field(&self.ipu.lo));
      emitStore(rd, reg(0));
      return;
    }
    case 0x13: {  //MTLO rs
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
      if(overflowOut) *overflowOut = overflow;
      return;
    }
    case 0x21: {  //ADDU rd, rs, rt
      if(!rd) return;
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
      if(overflowOut) *overflowOut = overflow;
      return;
    }
    case 0x23: {  //SUBU rd, rs, rt
      if(!rd) return;
      mov32(reg(0), gpr(rs));
      sub32(reg(0), reg(0), gpr(rt));
      emitStore(rd, reg(0));
      return;
    }
    case 0x24: {  //AND rd, rs, rt
      if(!rd) return;
      mov32(reg(0), gpr(rs));
      and32(reg(0), reg(0), gpr(rt));
      emitStore(rd, reg(0));
      return;
    }
    case 0x25: {  //OR rd, rs, rt
      if(!rd) return;
      mov32(reg(0), gpr(rs));
      or32(reg(0), reg(0), gpr(rt));
      emitStore(rd, reg(0));
      return;
    }
    case 0x26: {  //XOR rd, rs, rt
      if(!rd) return;
      mov32(reg(0), gpr(rs));
      xor32(reg(0), reg(0), gpr(rt));
      emitStore(rd, reg(0));
      return;
    }
    case 0x27: {  //NOR rd, rs, rt
      if(!rd) return;
      mov32(reg(0), gpr(rs));
      or32(reg(0), reg(0), gpr(rt));
      xor32(reg(0), reg(0), imm(-1));
      emitStore(rd, reg(0));
      return;
    }
    case 0x2a: {  //SLT rd, rs, rt
      if(!rd) return;
      mov32(reg(0), gpr(rs));
      cmp32(reg(0), gpr(rt), set_slt);
      mov32_f(reg(0), flag_slt);
      emitStore(rd, reg(0));
      return;
    }
    case 0x2b: {  //SLTU rd, rs, rt
      if(!rd) return;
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
    if(overflowOut) *overflowOut = overflow;
    return;
  }
  case 0x09: {  //ADDIU rt, rs, imm
    if(!rt) return;
    mov32(reg(0), gpr(rs));
    add32(reg(0), reg(0), imm(imm16));
    emitStore(rt, reg(0));
    return;
  }
  case 0x0a: {  //SLTI rt, rs, imm
    if(!rt) return;
    mov32(reg(0), gpr(rs));
    cmp32(reg(0), imm(imm16), set_slt);
    mov32_f(reg(0), flag_slt);
    emitStore(rt, reg(0));
    return;
  }
  case 0x0b: {  //SLTIU rt, rs, imm
    if(!rt) return;
    mov32(reg(0), gpr(rs));
    cmp32(reg(0), imm(imm16), set_ult);
    mov32_f(reg(0), flag_ult);
    emitStore(rt, reg(0));
    return;
  }
  case 0x0c: {  //ANDI rt, rs, imm
    if(!rt) return;
    mov32(reg(0), gpr(rs));
    and32(reg(0), reg(0), imm(immu16));
    emitStore(rt, reg(0));
    return;
  }
  case 0x0d: {  //ORI rt, rs, imm
    if(!rt) return;
    mov32(reg(0), gpr(rs));
    or32(reg(0), reg(0), imm(immu16));
    emitStore(rt, reg(0));
    return;
  }
  case 0x0e: {  //XORI rt, rs, imm
    if(!rt) return;
    mov32(reg(0), gpr(rs));
    xor32(reg(0), reg(0), imm(immu16));
    emitStore(rt, reg(0));
    return;
  }
  case 0x0f: {  //LUI rt, imm
    if(!rt) return;
    mov32(reg(0), imm(immu16 << 16));
    emitStore(rt, reg(0));
    return;
  }
  }
}

//Computes branch target (R0) and taken flag (R1 = 0 or 1), returning the link register (0 for none).
//Uses the compile-time known delay-slot PC (`branchAddress + 4`) directly so ipu.pd is never read.
auto CPU::Recompiler::emitBranchCompute(u32 instruction, u32 branchAddress) -> u32 {
  u32 opcode = instruction >> 26;
  u32 rs = instruction >> 21 & 31;
  u32 rt = instruction >> 16 & 31;
  u32 rd = instruction >> 11 & 31;
  u32 funct = instruction & 0x3f;
  s16 imm16 = s16(instruction);
  u32 imm26 = instruction & 0x03ff'ffff;
  u32 pd = branchAddress + 4;
  u32 link = 0;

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
  case 0x01: {                   //REGIMM: bltz, bgez, bltzal, bgezal
    u32 regImm = instruction >> 16 & 0x1f;
    bool less = (regImm & 1) == 0;
    mov32(reg(0), gpr(rs));
    cmp32(reg(0), imm(0), less ? set_slt : set_sge);
    mov32_f(reg(1), less ? flag_slt : flag_sge);
    mov32(reg(0), imm(pd + (s32(imm16) << 2)));
    if(regImm == 0x10 || regImm == 0x11) link = 31;
    break;
  }
  case 0x02: {                   //J imm
    mov32(reg(0), imm((pd & 0xf000'0000) + (imm26 << 2)));
    mov32(reg(1), imm(1));
    break;
  }
  case 0x03: {                   //JAL imm
    mov32(reg(0), imm((pd & 0xf000'0000) + (imm26 << 2)));
    mov32(reg(1), imm(1));
    link = 31;
    break;
  }
  case 0x04: {                   //BEQ rs, rt, imm
    mov32(reg(2), gpr(rs));
    cmp32(reg(2), gpr(rt), set_z);
    mov32_f(reg(1), flag_z);
    mov32(reg(0), imm(pd + (s32(imm16) << 2)));
    break;
  }
  case 0x05: {                   //BNE rs, rt, imm
    mov32(reg(2), gpr(rs));
    cmp32(reg(2), gpr(rt), set_z);
    mov32_f(reg(1), flag_ne);
    mov32(reg(0), imm(pd + (s32(imm16) << 2)));
    break;
  }
  case 0x06: {                   //BLEZ rs, imm
    mov32(reg(0), gpr(rs));
    cmp32(reg(0), imm(0), set_sle);
    mov32_f(reg(1), flag_sle);
    mov32(reg(0), imm(pd + (s32(imm16) << 2)));
    break;
  }
  case 0x07: {                   //BGTZ rs, imm
    mov32(reg(0), gpr(rs));
    cmp32(reg(0), imm(0), set_sgt);
    mov32_f(reg(1), flag_sgt);
    mov32(reg(0), imm(pd + (s32(imm16) << 2)));
    break;
  }
  }

  return link;
}

//Native 32x32->64 multiply writing LO/HI directly and recording exact PS1 mulDivRemaining (7/10/14)
//and mulOperand matching interpreter-ipu.cpp:224-240 for MTHI/MTLO cancellation and cross-block persistence.
auto CPU::Recompiler::emitMultiply(u32 instruction, bool isSigned) -> void {
  u32 rs = instruction >> 21 & 31;
  u32 rt = instruction >> 16 & 31;
  if(isSigned) { mov64_s32(reg(0), gpr(rs)); mov64_s32(reg(1), gpr(rt)); }
  else         { mov64_u32(reg(0), gpr(rs)); mov64_u32(reg(1), gpr(rt)); }
  mov32(field(&self.mulOperand), reg(0));
  if(isSigned) {
    //u32 timing = rs < 0 ? ~rs : rs;
    //mulDivRemaining = (timing >> 11 == 0 ? 7 : timing >> 20 == 0 ? 10 : 14);
    mov32(reg(2), reg(0));
    ashr32(reg(3), reg(2), imm(31));
    xor32(reg(2), reg(2), reg(3));
  } else {
    mov32(reg(2), reg(0));
  }
  lshr32(reg(3), reg(2), imm(11));
  mov32(reg(4), imm(7));
  auto latDone0 = cmp32_jump(reg(3), imm(0), flag_eq);
  lshr32(reg(3), reg(2), imm(20));
  mov32(reg(4), imm(10));
  auto latDone1 = cmp32_jump(reg(3), imm(0), flag_eq);
  mov32(reg(4), imm(14));
  auto latDone = sljit_emit_label(compiler);
  sljit_set_label(latDone0, latDone);
  sljit_set_label(latDone1, latDone);
  mov32(field(&self.mulDivRemaining), reg(4));
  if(isSigned) lmul64_sw(reg(2), reg(3), reg(0), reg(1));
  else         lmul64_uw(reg(2), reg(3), reg(0), reg(1));
  mov32(field(&self.ipu.lo), reg(2));
  lshr64(reg(2), reg(2), imm(32));
  mov32(field(&self.ipu.hi), reg(2));
}

//Native 32/32 divide writing LO (quotient) and HI (remainder) directly, recording exact PS1
//mulDivRemaining = 37 and mulOperand, and matching divide-by-zero / INT32_MIN / -1 semantics.
auto CPU::Recompiler::emitDivide(u32 instruction, bool isSigned) -> void {
  u32 rs = instruction >> 21 & 31;
  u32 rt = instruction >> 16 & 31;
  if(isSigned) { mov64_s32(reg(0), gpr(rs)); mov64_s32(reg(1), gpr(rt)); }
  else         { mov64_u32(reg(0), gpr(rs)); mov64_u32(reg(1), gpr(rt)); }
  mov32(field(&self.mulOperand), reg(0));
  mov32(field(&self.mulDivRemaining), imm(37));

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
