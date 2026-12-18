//Native code for the FPU (coprocessor 1), and for the moves between the integer registers and either coprocessor.
//Whatever returns false here is compiled as a call into the interpreter instead (recompiler.cpp).
//
//The FPU's arithmetic is the host's own: one IEEE single-precision operation, rounded to the nearest, is the same
//operation on every host, so it gives the same bits however it's reached. The interpreter (interpreter-fpu.cpp)
//does a little more around it, and the native code does exactly that much or hands the instruction over:
//  - FCSR's rounding mode (bits 0-1) other than to the nearest: the interpreter switches the host's rounding then.
//    Native arithmetic runs only with the mode at the nearest, which it checks each time (a game may set it, with
//    ctc1, at any moment); otherwise the instruction goes to the interpreter.
//  - FCSR's flush-to-zero bit (24): f() and setF() make a subnormal input or result the zero of its sign. Native
//    code is compiled for the bit as it is when its block is compiled (a game sets it once, as it starts, if at all):
//    set, it flushes each input and the result in integer registers (emitFlush()) around the same operation; clear,
//    it leaves them as they are, as f() and setF() do then. Each instruction checks the bit is still as compiled,
//    along with the rounding mode, else it goes to the interpreter.
//  - A result that isn't a number: which NaN the PSP gives depends on the inputs' bits (pickNaN()), so the native
//    code, having computed into a host register without writing fd, hands the instruction to the interpreter,
//    which computes it again from the same, untouched, inputs.
//Either way to the interpreter is cold code, the interpreter writing only the instruction's own results (no integer
//register: what the block holds stays as it was).
//The arithmetic runs on the emulation thread, in the host's floating-point mode, exactly as the interpreter's does
//(the host's own defaults: to the nearest, subnormals kept, no traps), so even subnormal inputs and results come out
//alike. Every native operation here is a single one (no product fused into a sum, which would round once instead of
//twice).

#define RTn (instruction >> 16 & 31)
#define Rt  gpr(RTn)
#define FD  (instruction >>  6 & 31)
#define FS  (instruction >> 11 & 31)
#define FT  (instruction >> 16 & 31)
#define Fd  field(&self.fpu.r[FD])
#define Fs  field(&self.fpu.r[FS])
#define Ft  field(&self.fpu.r[FT])
#define Csr field(&self.fpu.csr)

auto Allegrex::Recompiler::emitFPU(u32 address, u32 instruction, u32 count, bool delaySlot) -> bool {
  //ROUND.W.S, CEIL.W.S, FLOOR.W.S and CVT.W.S: the interpreter's toWord(). Values that fit an s32 (magnitude's bits
  //below 0x4f000000) convert natively; larger ones, -2^31 itself, infinities and NaNs go to the interpreter for its
  //clamping (and NaN payload rules). ROUND, CEIL and FLOOR fix their rounding mode (nearest even, up, down) whatever
  //FCSR's mode says, so only the flush-to-zero bit is guarded; CVT.W.S follows FCSR's rounding mode and is native
  //only at the nearest (the interpreter handles the other modes). With flush-to-zero set, a subnormal input is made
  //the zero of its sign first (CEIL and FLOOR depend on it for subnormals).
  auto emitToWord = [&](u32 mode, bool fixed) -> bool {
#if !defined(ARCHITECTURE_ARM64) && !defined(ARCHITECTURE_AMD64)
    (void)mode, (void)fixed;
    return false;
#else
    bool flushing = fixed && self.fpu.csr.bit(24);
    auto other = emitFPUModeGuard(fixed ? 0x0100'0000 : 0x0000'0003);
    mov32(reg(0), Fs);
    and32(reg(1), reg(0), imm(0x7fff'ffff));
    cmp32(reg(1), imm(0x4f00'0000), set_uge);
    auto outside = jump(flag_uge);
    if(flushing) {
      mov32(reg(1), Fs);
      emitFlush(reg(1), reg(3));
      mov32(freg(0), reg(1));
    } else {
      sljit_emit_fop1(compiler, SLJIT_MOV_F32, SLJIT_FR0, 0, Fs.fst, Fs.snd);
    }
    #if defined(ARCHITECTURE_ARM64)
    arm64FcvtS32FromF32(reg(1), freg(0), mode);
    #else
    if(mode == 0) {
      //(nearest even; the host's default rounding mode, as the arithmetic instructions assume)
      amd64Cvtss2si32(reg(1), freg(0));
    } else {
      //(SSE2: truncate toward zero, convert back to float, and step in the one direction the fraction needs)
      sljit_emit_fop1(compiler, SLJIT_CONV_S32_FROM_F32, SLJIT_R1, 0, SLJIT_FR0, 0);
      sljit_emit_fop1(compiler, SLJIT_CONV_F32_FROM_S32, SLJIT_FR1, 0, SLJIT_R1, 0);
      if(mode == 2) {
        auto skip = sljit_emit_fcmp(compiler, SLJIT_ORDERED_LESS_EQUAL | SLJIT_32, SLJIT_FR0, 0, SLJIT_FR1, 0);
        add32(reg(1), reg(1), imm(1));
        setLabel(skip);
      } else {
        auto skip = sljit_emit_fcmp(compiler, SLJIT_ORDERED_GREATER_EQUAL | SLJIT_32, SLJIT_FR0, 0, SLJIT_FR1, 0);
        add32(reg(1), reg(1), imm(-1));
        setLabel(skip);
      }
    }
    #endif
    mov32(Fd, reg(1));
    emitFPUModeExit(other, address, instruction, count, delaySlot);
    emitColdFallback({outside}, address, instruction, count, delaySlot);
    return true;
#endif
  };
  switch(instruction >> 21 & 31) {

  //MFC1 Rt,Fs: the bits as they are
  case 0x00: {
    if(!RTn) return true;
    mov32(reg(0), Fs);
    mov32(Rt, reg(0));
    return true;
  }

  //MTC1 Rt,Fs
  case 0x04: {
    mov32(reg(0), Rt);
    mov32(Fs, reg(0));
    return true;
  }

  //single precision
  case 0x10: {
    switch(instruction & 0x3f) {
    case 0x00: emitFPUArithmetic(address, instruction, count, delaySlot, SLJIT_ADD_F32); return true;  //ADD.S
    case 0x01: emitFPUArithmetic(address, instruction, count, delaySlot, SLJIT_SUB_F32); return true;  //SUB.S
    case 0x02: emitFPUArithmetic(address, instruction, count, delaySlot, SLJIT_MUL_F32); return true;  //MUL.S
    case 0x03: emitFPUArithmetic(address, instruction, count, delaySlot, SLJIT_DIV_F32); return true;  //DIV.S
    case 0x04: emitFPUSqrt(address, instruction, count, delaySlot); return true;                      //SQRT.S

    //ABS.S, MOV.S and NEG.S only touch bits (the sign, or nothing), as the interpreter's do
    case 0x05: and32(Fd, Fs, imm(0x7fff'ffff)); return true;
    case 0x06: mov32(reg(0), Fs); mov32(Fd, reg(0)); return true;
    case 0x07: xor32(Fd, Fs, imm(s32(0x8000'0000))); return true;

    //ROUND.W.S, CEIL.W.S and FLOOR.W.S: fixed rounding, independent of FCSR's rounding mode
    case 0x0c: return emitToWord(0, true);  //ROUND.W.S (nearest, ties to even)
    case 0x0e: return emitToWord(2, true);  //CEIL.W.S (toward +infinity)
    case 0x0f: return emitToWord(3, true);  //FLOOR.W.S (toward -infinity)

    //TRUNC.W.S: below 2^31 in size (the exponent's and the significand's bits under 0x4f000000), the host's
    //conversion toward zero gives exactly what toWord() does (a subnormal, flushed or not, truncates to 0). The
    //rest (too big either way, -2^31 itself among them, infinities and NaNs, which toWord() clamps its own way)
    //goes to the interpreter.
    case 0x0d: {
      mov32(reg(0), Fs);
      and32(reg(1), reg(0), imm(0x7fff'ffff));
      cmp32(reg(1), imm(0x4f00'0000), set_uge);
      auto outside = jump(flag_uge);
      sljit_emit_fop1(compiler, SLJIT_CONV_S32_FROM_F32, SLJIT_R1, 0, Fs.fst, Fs.snd);
      mov32(Fd, reg(1));
      emitColdFallback({outside}, address, instruction, count, delaySlot);
      return true;
    }

    //CVT.W.S follows FCSR's rounding mode: native at the nearest, the interpreter otherwise (emitFPUModeGuard())
    case 0x24: return emitToWord(0, false);  //CVT.W.S
    }
    if((instruction & 0x3f) >= 0x30) {
      emitFPUCompare(address, instruction, count, delaySlot);
      return true;
    }
    return false;
  }

  //CVT.S.W Fd,Fs: a whole number to a float, rounded to the nearest by the host as by the interpreter (an integer
  //is never subnormal, so the flush-to-zero bit changes nothing); the other rounding modes go to the interpreter
  case 0x14: {
    if((instruction & 0x3f) != 0x20) return false;
    auto other = emitFPUModeGuard(0x0000'0003);
    sljit_emit_fop1(compiler, SLJIT_CONV_F32_FROM_S32, SLJIT_FR0, 0, Fs.fst, Fs.snd);
    sljit_emit_fop1(compiler, SLJIT_MOV_F32, Fd.fst, Fd.snd, SLJIT_FR0, 0);
    emitFPUModeExit(other, address, instruction, count, delaySlot);
    return true;
  }

  }
  return false;
}

//A float's bits in r, a subnormal made the zero of its sign as flushed() makes it (a zero stays as it is); scratch is
//overwritten.
auto Allegrex::Recompiler::emitFlush(reg r, reg scratch) -> void {
  and32(scratch, r, imm(s32(0x8000'0000)));
  test32(r, imm(0x7f80'0000), set_z);
  cmov32(r, scratch, r, flag_z);
}

//fs and ft, flushed (emitFlush()), into FR0 and FR1.
auto Allegrex::Recompiler::emitFlushedInputs(u32 instruction) -> void {
  mov32(reg(1), Fs);
  emitFlush(reg(1), reg(3));
  mov32(freg(0), reg(1));
  mov32(reg(2), Ft);
  emitFlush(reg(2), reg(3));
  mov32(freg(1), reg(2));
}

//Runs, once per block (and after any interpreter call), the check that FCSR's rounding and flush-to-zero bits are
//still as this block compiles FPU arithmetic for: the rounding bits are 0 and bit 24 is the compile-time bit. The
//check is skipped once every bit in mask has passed. A failure is a jump to emitFPUModeExit(), which runs the
//instruction interpreted and leaves the block (the rest of this block assumes the check passed).
auto Allegrex::Recompiler::emitFPUModeGuard(u32 mask) -> sljit_jump* {
  u32 missing = mask & ~fpuModeChecked;
  if(!missing) return nullptr;
  fpuModeChecked |= mask;
  mov32(reg(0), Csr);
  and32(reg(0), reg(0), imm(missing));
  u32 expected = (self.fpu.csr.bit(24) ? 0x0100'0000 : 0) & missing;
  return cmp32_jump(reg(0), imm(expected), flag_ne);
}

auto Allegrex::Recompiler::emitFPUModeExit(sljit_jump* mismatch, u32 address, u32 instruction, u32 count,
                                           bool delaySlot) -> void {
  if(!mismatch) return;
  emitCold({mismatch}, [=, this] {
    emitFallback(address, instruction, count, delaySlot);
    storeCount();
    mov32(field(&executed), imm(count));
    jumpEpilog();
  });
}

//SQRT.S Fd,Fs: the host's square root, with the same flush-to-zero and NaN fallback as the arithmetic above. Only
//the nearest rounding mode is native; another mode goes through emitFPUModeGuard() to the interpreter.
auto Allegrex::Recompiler::emitFPUSqrt(u32 address, u32 instruction, u32 count, bool delaySlot) -> void {
  bool flushing = self.fpu.csr.bit(24);
  auto other = emitFPUModeGuard(0x0100'0003);
  if(!flushing) {
    sljit_emit_fop1(compiler, SLJIT_MOV_F32, SLJIT_FR0, 0, Fs.fst, Fs.snd);
  } else {
    mov32(reg(1), Fs);
    emitFlush(reg(1), reg(3));
    mov32(freg(0), reg(1));
  }
  fsqrt32_f0();
  auto notNumber = sljit_emit_fcmp(compiler, SLJIT_UNORDERED | SLJIT_32, SLJIT_FR0, 0, SLJIT_FR0, 0);
  if(!flushing) {
    sljit_emit_fop1(compiler, SLJIT_MOV_F32, Fd.fst, Fd.snd, SLJIT_FR0, 0);
  } else {
    mov32(reg(1), freg(0));
    emitFlush(reg(1), reg(3));
    mov32(Fd, reg(1));
  }
  emitFPUModeExit(other, address, instruction, count, delaySlot);
  emitColdFallback({notNumber}, address, instruction, count, delaySlot);
}

//ADD.S, SUB.S, MUL.S, DIV.S Fd,Fs,Ft: see the top of this file.
auto Allegrex::Recompiler::emitFPUArithmetic(u32 address, u32 instruction, u32 count, bool delaySlot, s32 op)
  -> void {
  bool flushing = self.fpu.csr.bit(24);
  auto other = emitFPUModeGuard(0x0100'0003);
  if(!flushing) {
    sljit_emit_fop2(compiler, op, SLJIT_FR0, 0, Fs.fst, Fs.snd, Ft.fst, Ft.snd);
  } else {
    emitFlushedInputs(instruction);
    sljit_emit_fop2(compiler, op, SLJIT_FR0, 0, SLJIT_FR0, 0, SLJIT_FR1, 0);
  }
  auto notNumber = sljit_emit_fcmp(compiler, SLJIT_UNORDERED | SLJIT_32, SLJIT_FR0, 0, SLJIT_FR0, 0);
  if(!flushing) {
    sljit_emit_fop1(compiler, SLJIT_MOV_F32, Fd.fst, Fd.snd, SLJIT_FR0, 0);
  } else {
    mov32(reg(1), freg(0));
    emitFlush(reg(1), reg(3));
    mov32(Fd, reg(1));
  }
  emitFPUModeExit(other, address, instruction, count, delaySlot);
  emitColdFallback({notNumber}, address, instruction, count, delaySlot);
}

//C.cond.S Fs,Ft: FCSR bit 23 becomes the comparison's answer. The condition's low three bits are the outcomes that
//count (bit 0 unordered, bit 1 equal, bit 2 less), so each condition is one of the host's ordered or unordered
//comparisons; bit 3 (signaling) changes no answer. Only the flush-to-zero bit matters here (f() flushes subnormal
//inputs when it's set): compiled for it as the arithmetic is (the top of this file), the inputs flushed where it's
//set; with it other than compiled, the interpreter compares.
auto Allegrex::Recompiler::emitFPUCompare(u32 address, u32 instruction, u32 count, bool delaySlot) -> void {
  static constexpr s32 holds[8] = {
    0, SLJIT_UNORDERED, SLJIT_ORDERED_EQUAL, SLJIT_UNORDERED_OR_EQUAL,
    SLJIT_ORDERED_LESS, SLJIT_UNORDERED_OR_LESS, SLJIT_ORDERED_LESS_EQUAL, SLJIT_UNORDERED_OR_LESS_EQUAL,
  };
  bool flushing = self.fpu.csr.bit(24);
  auto other = emitFPUModeGuard(0x0100'0000);
  mov32(reg(0), Csr);
  and32(reg(0), reg(0), imm(~(1 << 23)));
  if(u32 condition = instruction & 7) {
    //(each sljit comparison and its opposite differ in the lowest bit)
    sljit_jump* fails;
    if(flushing) {
      emitFlushedInputs(instruction);
      fails = sljit_emit_fcmp(compiler, (holds[condition] ^ 1) | SLJIT_32, SLJIT_FR0, 0, SLJIT_FR1, 0);
    } else {
      fails = sljit_emit_fcmp(compiler, (holds[condition] ^ 1) | SLJIT_32, Fs.fst, Fs.snd, Ft.fst, Ft.snd);
    }
    or32(reg(0), reg(0), imm(1 << 23));
    setLabel(fails);
  }
  mov32(Csr, reg(0));
  emitFPUModeExit(other, address, instruction, count, delaySlot);
}

//Coprocessor 2's moves: MFV and MTV copy a VFPU register's bits to or from an integer register, as the interpreter
//does, and leave the prefixes alone; so does MFVC (bit 7: a control register: recompiler-vfpu.cpp). MTVC goes to the
//interpreter.
auto Allegrex::Recompiler::emitCOP2(u32 instruction) -> bool {
  u32 vd = instruction & 0x7f;
  switch(instruction >> 21 & 31) {

  //MFV Rt,Vd, or MFVC Rt,index
  case 0x03: {
    if(instruction & 0x80) {
      emitMFVC(instruction);
      return true;
    }
    if(!RTn) return true;
    mov32(reg(0), field(&self.vfpu.r[vd]));
    mov32(Rt, reg(0));
    return true;
  }

  //MTV Rt,Vd
  case 0x07: {
    if(instruction & 0x80) return false;
    mov32(reg(0), Rt);
    mov32(field(&self.vfpu.r[vd]), reg(0));
    return true;
  }

  }
  return false;
}

#undef RTn
#undef Rt
#undef FD
#undef FS
#undef FT
#undef Fd
#undef Fs
#undef Ft
#undef Csr
