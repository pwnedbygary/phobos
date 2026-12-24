//LSI CoreWare CW33300 (MIPS R3000A core)

struct CPU : Thread {
  Node::Object node;
  Memory::Writable ram;
  Memory::Writable scratchpad;

  struct Debugger {
    //debugger.cpp
    auto load(Node::Object) -> void;
    auto instruction() -> void;
    auto exception(u8 code) -> void;
    auto interrupt(u8 mask) -> void;
    auto message() -> void;
    auto function() -> void;

    struct Memory {
      Node::Debugger::Memory ram;
      Node::Debugger::Memory scratchpad;
    } memory;

    struct Tracer {
      Node::Debugger::Tracer::Instruction instruction;
      Node::Debugger::Tracer::Notification exception;
      Node::Debugger::Tracer::Notification interrupt;
      Node::Debugger::Tracer::Notification message;
      Node::Debugger::Tracer::Notification function;
    } tracer;

  private:
    auto messageChar(char) -> void;
    auto messageText(u32) -> void;
  } debugger;

  using cs32 = const s32;
  using cu32 = const u32;

  //cpu.cpp
  auto load(Node::Object) -> void;
  auto unload() -> void;

  //recompiler.cpp: the paths CPU::main() runs around each instruction, as single calls, so a compiled
  //block runs them exactly as the interpreter's loop does. stepOnce() is one whole instruction through
  //the interpreter; the others are main()'s fetch-and-prologue, its prefetches, and its epilogue. The
  //ones that answer return u32 (0 or 1), not bool: compiled code compares the return register as a
  //32-bit word (callf() marks it SLJIT_ARG_TYPE_W), and a bool's upper bits are not guaranteed
  //zero-extended on the SysV x86-64 / AAPCS64 ABIs, so a 32-bit comparison of a bool could read garbage
  //above the byte. A nonzero answer means the CPU leaves (main() answers that with the epilogue and a
  //recompilerPrelogue(expectedInstruction) also returns 2 (prefetched word mismatch or invalidated
  //during fetch, finished this instruction in the interpreter with the epilogue already run; exit
  //counted) or 3 (same, and left uncounted). The small wrappers exist so compiled code can call them
  //through sljit (callf() passes the CPU as `this`).
  auto recompilerPrelogue(u32 expectedInstruction) -> u32;
  auto recompilerPreloguePlain(u32 expectedInstruction) -> u32;
  auto recompilerPrefetch(bool controlFlow) -> u32;
  auto recompilerEpilogue() -> void;
  template<u32 Size, bool Signed> auto recompilerRead(u32 rt, u32 address) -> void;
  template<u32 Size> auto recompilerWrite(u32 address, u32 data) -> void;
  auto recompilerMulDivStall() -> void { mulDivStall(); }
  auto recompilerRaiseOverflow() -> void { exception.arithmeticOverflow(); }
  //Milestone 2A.2a: processDelayBranch()'s self-branch idle loop plus instructionEpilogue()'s post-idle
  //delay-slot shift, r0 clear, and interrupt check. Returns 1 if an interrupt vectored (in which case
  //Exception::trigger() already cleared prefetched[0..1] and redirected ipu.pc/pd), else 0.
  auto recompilerIdleIfSelfBranch() -> u32;
  //Milestone 2A.2a: whether every condition a fast-path block's batched one-cycle-per-instruction accounting
  //assumes holds right now -- all bus/pipeline/async state quiescent, instruction tracing off (and function
  //tracing checked against dynamic targets at call time), and no pending interrupt that an epilogue would
  //take (checked without decrementing delay.interrupt, which a fast block never does). Returns 1 when
  //quiescent. Compiled code calls this once per block entry.
  auto recompilerFastQuiescent() -> u32;

  auto main() -> void;
  auto stepOnce() -> u32;
  auto stepAfterFetch(u32 instruction) -> u32;
  auto synchronize() -> void;
  auto resetNextEvent() -> void;
  auto setNextEvent(u32 clocks) -> void;
  auto ioSynchronize(u32 address) -> void;
  auto waitDMA() -> void;
  auto dmaStallSlices(u32 slice) -> u32;
  auto idle(u32 clocks = 0) -> void;
  alwaysinline auto beginBusTransaction(u32 address, u32 size, bool instruction = false) -> void;
  alwaysinline auto endBusTransaction(bool overlap = false) -> void;
  auto flushWriteQueue() -> void;
  auto writeQueueWindow(u32 clocks) -> u32;
  auto writeQueueAdvance(u32 clocks) -> void;
  auto queueWrite(u32 address, u32 data, u32 size, u32 lanes) -> void;
  auto commitWrite(u32 address, u32 data, u32 size, u32 lanes) -> void;
  auto busOccupied() const -> bool { return busAccess || writeQueue.remaining; }

  struct WriteQueue {
    struct Entry {
      u32 address = 0;
      u32 data = 0;
      u32 size = 0;
      u32 lanes = 0;
    } entries[4];
    u32 head = 0;
    u32 count = 0;
    u32 remaining = 0;
    u32 page = ~0u;
    bool stalled = false;
  } writeQueue;

  struct IOPoll {
    u32 address = 0;
    u32 pc = 0;
    u32 count = 0;
  } ioPoll;
  bool busAccess = false;
  u32 busTransactionClocks = 0;
  u32 readRemaining = 0;
  u32 readHold = 0;
  u32 recoveryWait = 0;
  bool onDieHalf = false;
  u32 recoveryPort = 0;
  u32 readLatency = 0;
  u32 readWritebackRemaining = 0;
  u32 readTarget = 0;
  auto readInterlock(u32 instruction) -> void;

  alwaysinline auto instructionPrologue(u32 instruction) -> void;
  alwaysinline auto instructionEpilogue() -> void;

  auto power(bool reset) -> void;

  n1 fastBooted = 0;

  u32 accruedCycles = 0;
  u32 timerStepped = 0;
  s32 cyclesUntilForcedSync = 0;
  u32 instructionsSinceYield = 0;
  u32 mulDivRemaining = 0;
  u32 mulOperand = 0;
  auto cycleCount() const -> u64 { return clock() / scalar() + accruedCycles; }
  auto mulDivStall() -> void { if(mulDivRemaining) step(mulDivRemaining); }
  const s32 forceSyncInterval = 1024;
  const s32 relaxedSyncInterval = 4096;
  const s32 branchCooldownCycles = 512;
  static constexpr u32 dmaStallGranularity = 4;

  alwaysinline auto advance(u32 clocks) -> void {
    accruedCycles += clocks;
    cyclesUntilForcedSync -= clocks;
    if(unlikely(readRemaining)) {
      u32 drain = clocks;
      if(readHold) {
        u32 held = min(readHold, drain);
        readHold -= held;
        drain -= held;
      }
      if(drain >= readRemaining) {
        readRemaining = 0;
        readHold = 0;
        busAccess = false;
      } else {
        readRemaining -= drain;
      }
    }
    if(unlikely(mulDivRemaining | gte.remaining | gte.lzcrDelay | readLatency | readWritebackRemaining | recoveryWait)) {
      mulDivRemaining -= min(mulDivRemaining, clocks);
      recoveryWait -= min(recoveryWait, clocks);
      gte.remaining -= min<u32>(gte.remaining, clocks);
      if(unlikely(gte.lzcrDelay)) { if(clocks >= gte.lzcrDelay) { gte.lzcr = gte.lzcrNext; gte.lzcrDelay = 0; } else gte.lzcrDelay -= clocks; }
      readLatency -= min(readLatency, clocks);
      readWritebackRemaining -= min(readWritebackRemaining, clocks);
    }
  }

  alwaysinline auto step(u32 clocks) -> void {
    if(likely(!(writeQueue.count | writeQueue.remaining | writeQueue.stalled) && (s32)clocks < cyclesUntilForcedSync)) {
      advance(clocks);
      return;
    }
    stepSlow(clocks);
  }
  auto stepSlow(u32 clocks) -> void;

  struct Pipeline {
    u32 address = 0;
    n32 instruction = 0;
  } pipeline;
  struct PrefetchedInstruction {
    u32 address = ~0u;
    u32 instruction = 0;
  };
  PrefetchedInstruction prefetched[2];
  alwaysinline auto fetchAhead(u32 address, PrefetchedInstruction& slot) -> void;

  //delay-slots.cpp
  struct Delay {
    //load delay slots
    struct {
      u32* target = nullptr;
      u32  source = 0;
    } load[2];

    //branch delay slots
    struct Branch {
      n1  slot;
      n1  take;
      n32 address;
    } branch[2];

    //interrupt delay counter
    u32 interrupt;
    u8  branchPending = 0;
    u8  loadPending = 0;
  } delay;

  struct GTEPending {
    u8 count = 0;
    struct Entry {
      u8  control;
      u8  reg;
      u8  timer;
      u32 data;
    } entry[3];
  } gtePending;

  auto queueGTEWrite(bool control, u8 reg, u32 data) -> void;
  auto processGTEWrites() -> void;
  auto flushGTEWrites() -> void;

  auto load(u32& target) const -> u32;
  auto load(u32& target, u32 source) -> void;
  auto store(u32& target, u32 source) -> void;
  template<u32 N = 1> auto branch(u32 address, bool take = true) -> void;
  auto branchCoprocessor(bool condition, s16 imm) -> void;
  alwaysinline auto processDelayLoad() -> void;
  alwaysinline auto processDelayBranch() -> void;

  //memory.cpp
  auto fetch(u32 address) -> u32;
  auto fetchSlow(u32 address) -> u32;
  auto peek(u32 address) -> u32;

  template<u32 Size> auto read(u32 address) -> u32;
  template<u32 Size> auto readBus(u32 address) -> u32;
  template<u32 Size> auto readIO(u32 address) -> u32;
  auto readWordPartial(u32 address, u32 lanes) -> u32;
  auto readBusWordPartial(u32 address, u32 lanes) -> u32;
  template<u32 Size> auto write(u32 address, u32 data, u32 lanes = (1u << Size) - 1) -> void;
  template<u32 Size> auto writeBus(u32 address, u32 data, u32 lanes = (1u << Size) - 1) -> void;
  auto writeWordPartial(u32 address, u32 data, u32 lanes) -> void;

  //icache.cpp
  struct InstructionCache {
    static constexpr u32 TagMask = 0xffff'fff0;

    alwaysinline auto fetch(u32 address) -> u32;
    auto fetchSlow(u32 address) -> u32;
    auto read(u32 address) -> u32;
    auto readTag(u32 address) -> u32;
    auto writeTag(u32 address, u32 data) -> void;
    auto writeData(u32 address, u32 data) -> void;
    auto enable(bool) -> void;
    auto power(bool reset) -> void;

    //4KB
    struct Line {
      u32 words[4];
      u32 tag;
      u8 valid;
    } lines[256];
  } icache;

  //exceptions.cpp
  struct Exception {
    CPU& self;
    Exception(CPU& self) : self(self) {}

    alwaysinline auto operator()() const -> bool { return triggered; }
    auto trigger(u32 code, n1 hardwareBreakpoint = 0) -> void;

    alwaysinline auto interruptsPending() -> u8;
    auto interrupt() -> void;
    template<u32 Mode> auto address(u32 address) -> void;
    auto busInstruction() -> void;
    auto busData() -> void;
    auto systemCall() -> void;
    auto breakpoint(bool overrideVectorLocation) -> void;
    auto reservedInstruction() -> void;
    auto coprocessor() -> void;
    auto arithmeticOverflow() -> void;
    auto trap() -> void;

    bool triggered;
  } exception{*this};

  //breakpoints.cpp
  struct Breakpoint {
    CPU& self;
    Breakpoint(CPU& self) : self(self) {}

    auto testCode(u32 address) -> bool;
    template<u32 Mode, u32 Size> auto testData(u32 address) -> bool;
    template<u32 Mode> auto testDataBus(u32 address) -> bool;

    u32 lastPC;
    bool active;
  } breakpoint{*this};

  //recompiler.cpp: the recompiler (dynamic recompiler): it translates the R3000A's instructions into the
  //host's own machine code (ARM64, x86-64, ...) a block at a time, and runs that instead of decoding every
  //instruction again, which is far faster. A block is the straight run of instructions from an address up
  //to a branch and its delay slot. Pure integer instructions (ALU, shifts, HI/LO, multiply/divide, branches
  //and jumps) become native code; every other instruction -- loads and stores, the coprocessors, the GTE,
  //syscall/break/reserved -- is run through CPU::stepOnce(), the interpreter's own path for one instruction,
  //and ends the block, so the two always agree and the interpreter stays the reference they are tested
  //against. It's built on ares's sljit framework (nall/recompiler/generic), as the N64's and PSP's CPUs are.
  //
  //Blocks are filed by the memory they start in: the 2 MiB of RAM sectioned by its 2 MiB of storage, and
  //the 512 KiB of BIOS ROM (immutable: never invalidated). KUSEG, KSEG0, KSEG1 and the RAM's mirrors of
  //one physical page share a section index but not a fetch behaviour -- KSEG1 bypasses the instruction
  //cache and the cache tags carry the segment and mirror bits -- so each section records the virtual page
  //(address & 0xffff'f000) its code was compiled for and is dropped and recompiled when a different one
  //asks for it. A write to RAM -- by the CPU, by DMA or by the debugger -- drops the section's compiled
  //code (Recompiler::invalidate()); the instruction cache's line is left untouched, because the
  //interpreter never drops it on a store either, so the two stay in lockstep on a fetch-store-refetch.
  struct Recompiler : recompiler::generic {
    CPU& self;
    Recompiler(CPU& self) : generic(allocator), self(self) {}

    enum : u32 {
      SectionSize  = 4_KiB,
      SectionWords = SectionSize / 4,
      RamSections  = 2_MiB / SectionSize,     //the RAM's sections, by its 2 MiB of storage
      SectionCount = 0x2'0000,                //the RAM's sections, plus the BIOS region's index space
      MaxBlock     = 256,                     //the longest a block may grow
      CodeMemory   = 16_MiB,                  //how much compiled code may fill before it all goes
    };

    struct Section {
      //the 4 KiB virtual page (address & 0xffff'f000) this section's code was compiled for. KUSEG, KSEG0,
      //KSEG1 and the RAM's mirrors of one physical page share a section index but fetch differently (KSEG1
      //bypasses the icache; the icache tags carry the segment and mirror bits), so a section compiled for
      //one virtual page is dropped and recompiled for another rather than letting one view's code leak
      //into another's.
      u32 virtualBase = 0;
      u8* blocks[SectionWords] = {};      //the compiled code starting at each word, or nullptr
      //Milestone 2A.2a: where each word's fast-path body begins (past its prologue), for other fast blocks to
      //tail-jump to, or nullptr when the block at that word is not fast-eligible or has not been compiled.
      //Every block is compiled with the same beginFunction() register layout, so the frame one block's
      //prologue made serves any other's body and epilogue, and a block can tail-jump to any other's body.
      u8* fastBodies[SectionWords] = {};
    };

    //The compiled code finds the CPU's state through sljit's saved register S0, which holds the CPU's
    //address: a field is at that address plus its offset within the CPU.
    auto field(const void* member) const -> mem {
      return mem(sreg(0), (const u8*)member - (const u8*)&self);
    }
    auto gpr(u32 index) const -> mem { return field(&self.ipu.r[index]); }

    //recompiler.cpp
    auto reset() -> void;
    //Drops every compiled section and empties sectionTable with it, so a table entry can never outlive the
    //Section it points at. icache.cpp's cache-isolate mutations (writeTag/writeData/enable) call this instead
    //of sections.clear() directly, for exactly that reason.
    auto clearSections() -> void;
    auto invalidate(u32 address) -> void;
    auto holds(u32 index) const -> bool { return index < sections.size() && sections[index]; }
    auto sectionIndex(u32 address) const -> u32;
    auto wordIndex(u32 address) const -> u32;
    auto compilable(u32 address) const -> bool;
    auto compileRead(u32 address) const -> u32;
    auto run() -> u32;
    auto block(u32 address) -> u8*;
    auto emit(u32 address, u8*& fastBody) -> u8*;

    //recompiler-ipu.cpp
    static auto isNative(u32 instruction) -> bool;
    static auto isBranch(u32 instruction) -> bool;
    static auto isLoad(u32 instruction) -> bool;
    static auto isStore(u32 instruction) -> bool;
    static auto nativeDestReg(u32 instruction) -> u32;
    auto emitNative(u32 instruction) -> void;
    auto emitLoadSlow(u32 instruction) -> void;
    auto emitStoreSlow(u32 instruction) -> void;
    auto emitHelper(u32 count) -> void;
    auto emitStore(u32 rd, const op_base& value) -> void;
    //Milestone 2A.2a: CPU::store()'s write without the pending-load/readTarget checks a fast block never
    //needs (it starts quiescent and runs no loads): `if(rd) r[rd] = value`. r0 is left to the block's exit.
    auto emitStoreFast(u32 rd, const op_base& value) -> void;
    auto emitBranch(u32 instruction) -> void;
    //Milestone 2A.2a: emitBranch() split so a fast-path block can compute a branch's target (R0) and whether
    //it takes (R1) -- and learn its link register -- before committing them, leaving the link register
    //(which for JALR rd == rs or BLTZAL/BGEZAL rs == 31 is also the branch's input) untouched until the
    //target's instruction-cache line has been checked. Returns the link register index, or 0 for none.
    auto emitBranchCompute(u32 instruction) -> u32;
    auto emitBranchStore(const op_base& target, const op_base& take) -> void;
    auto emitOverflowCheck(bool subtract) -> sljit_jump*;
    auto emitMultiply(u32 instruction, bool isSigned) -> void;
    auto emitDivide(u32 instruction, bool isSigned) -> void;

    bool enabled = false;       //off until the "Recompiler" option turns it on
    u32 executed = 0;           //how many instructions the last block ran, for CPU::main()'s yield
    bool left = false;          //whether the last run left CPU::main() (an exception: it returns to its scheduler)
    //Milestone 2A.2a: set while a fast-path body is being compiled, so emitNative()'s register writes go
    //through emitStoreFast() (the bare write) instead of emitStore()'s pending-load/readTarget checks, which
    //a quiescent fast block never needs. It is a compile-time switch only -- reset() clears it.
    bool fastStore = false;
    //M1: a queued write or a DMA can drain during a running block's step() and drop the section that
    //block is in, so the words after the current instruction may be stale. invalidate() sets this when it
    //drops the active section; the compiled code checks it after each instruction's epilogue and leaves at
    //the boundary (the instruction counted), so the next run() recompiles from fresh memory -- exactly what
    //the interpreter, fetching fresh, would do. activeSection is the section the running block is in.
    u32 activeInvalidated = 0;
    Section* activeSection = nullptr;
    //Milestone 2A.2a: a flat lookup table over sections[index], so a running fast block can tail-jump to the
    //fast block at its next program counter without returning to run(). It mirrors sections[] exactly -- an
    //entry is set when its section is created and cleared by clearSections()/invalidate()/a section drop --
    //so it never holds a dangling pointer, and sectionTableData is the raw array compiled code indexes.
    std::vector<Section*> sectionTable;
    Section** sectionTableData = nullptr;
    //Milestone 2A.2a: non-serialized diagnostics read by the parity suite to prove the fast path and its
    //cold exits actually executed, rather than passing vacuously on the interpreter fallback alone.
    u32 fastLoadValue = 0;
    u64 fastBlocksExecuted = 0;
    u64 fastOverflowExits = 0;
    u64 fastTargetBailouts = 0;
    u64 fastIdleExits = 0;
    u64 fastScratchpadOps = 0;
    u64 fastMemBailouts = 0;
    u64 nativeLoadStores = 0;
    bump_allocator allocator;
    std::vector<std::unique_ptr<Section>> sections;
  } recompiler{*this};

  //serialization.cpp
  auto serialize(serializer&) -> void;

  struct IPU {
    u32 r[32];
    u32 lo;
    u32 hi;
    u32 pb;  //previous PC
    u32 pc;  //current PC
    u32 pd;  //next PC
  } ipu;

  //interpreter-ipu.cpp
  auto ADD(u32& rd, cu32& rs, cu32& rt) -> void;
  auto ADDI(u32& rt, cu32& rs, s16 imm) -> void;
  auto ADDIU(u32& rt, cu32& rs, s16 imm) -> void;
  auto ADDU(u32& rd, cu32& rs, cu32& rt) -> void;
  auto AND(u32& rd, cu32& rs, cu32& rt) -> void;
  auto ANDI(u32& rt, cu32& rs, u16 imm) -> void;
  auto BEQ(cu32& rs, cu32& rt, s16 imm) -> void;
  auto BGEZ(cs32& rs, s16 imm) -> void;
  auto BGEZAL(cs32& rs, s16 imm) -> void;
  auto BGTZ(cs32& rs, s16 imm) -> void;
  auto BLEZ(cs32& rs, s16 imm) -> void;
  auto BLTZ(cs32& rs, s16 imm) -> void;
  auto BLTZAL(cs32& rs, s16 imm) -> void;
  auto BNE(cu32& rs, cu32& rt, s16 imm) -> void;
  auto BREAK() -> void;
  auto DIV(cs32& rs, cs32& rt) -> void;
  auto DIVU(cu32& rs, cu32& rt) -> void;
  auto J(u32 imm) -> void;
  auto JAL(u32 imm) -> void;
  auto JALR(u32& rd, cu32& rs) -> void;
  auto JR(cu32& rs) -> void;
  alwaysinline auto LB(u32& rt, cu32& rs, s16 imm) -> void;
  alwaysinline auto LBU(u32& rt, cu32& rs, s16 imm) -> void;
  alwaysinline auto LH(u32& rt, cu32& rs, s16 imm) -> void;
  alwaysinline auto LHU(u32& rt, cu32& rs, s16 imm) -> void;
  auto LUI(u32& rt, u16 imm) -> void;
  alwaysinline auto LW(u32& rt, cu32& rs, s16 imm) -> void;
  auto LWL(u32& rt, cu32& rs, s16 imm) -> void;
  auto LWR(u32& rt, cu32& rs, s16 imm) -> void;
  auto MFHI(u32& rd) -> void;
  auto MFLO(u32& rd) -> void;
  auto MTHI(cu32& rs) -> void;
  auto MTLO(cu32& rs) -> void;
  auto MULT(cs32& rs, cs32& rt) -> void;
  auto MULTU(cu32& rs, cu32& rt) -> void;
  auto NOR(u32& rd, cu32& rs, cu32& rt) -> void;
  auto OR(u32& rd, cu32& rs, cu32& rt) -> void;
  auto ORI(u32& rt, cu32& rs, u16 imm) -> void;
  alwaysinline auto SB(cu32& rt, cu32& rs, s16 imm) -> void;
  alwaysinline auto SH(cu32& rt, cu32& rs, s16 imm) -> void;
  auto SLL(u32& rd, cu32& rt, u8 sa) -> void;
  auto SLLV(u32& rd, cu32& rt, cu32& rs) -> void;
  auto SLT(u32& rd, cs32& rs, cs32& rt) -> void;
  auto SLTI(u32& rt, cs32& rs, s16 imm) -> void;
  auto SLTIU(u32& rt, cu32& rs, s16 imm) -> void;
  auto SLTU(u32& rd, cu32& rs, cu32& rt) -> void;
  auto SRA(u32& rd, cs32& rt, u8 sa) -> void;
  auto SRAV(u32& rd, cs32& rt, cu32& rs) -> void;
  auto SRL(u32& rd, cu32& rt, u8 sa) -> void;
  auto SRLV(u32& rd, cu32& rt, cu32& rs) -> void;
  auto SUB(u32& rd, cu32& rs, cu32& rt) -> void;
  auto SUBU(u32& rd, cu32& rs, cu32& rt) -> void;
  alwaysinline auto SW(cu32& rt, cu32& rs, s16 imm) -> void;
  auto SWL(cu32& rt, cu32& rs, s16 imm) -> void;
  auto SWR(cu32& rt, cu32& rs, s16 imm) -> void;
  auto SYSCALL() -> void;
  auto XOR(u32& rd, cu32& rs, cu32& rt) -> void;
  auto XORI(u32& rt, cu32& rs, u16 imm) -> void;

  struct SCC {
    CPU& self;
    SCC(CPU& self) : self(self) {}

    struct Breakpoint {
      struct Address {
        // 3: Breakpoint Code Address
        n32 code;

        // 5: Breakpoint Data Address
        n32 data;
      } address;

      struct Mask {
        //11: Breakpoint Code Mask
        n32 code;

        // 9: Breakpoint Data Mask
        n32 data;
      } mask;

      // 7: Breakpoint Control
      struct Status {
        n1 any;
        n1 code;
        n1 data;
        n1 read;
        n1 write;
        n1 trace;
      } status;
      n2 redirection;
      n2 unknown;
      struct Test {
        n1 code;
        n1 data;
        n1 read;
        n1 write;
        n1 trace;
      } test;
      struct Enable {
        n1 master;
        n1 kernel;
        n1 user;
        n1 trap;
      } enable;
    } breakpoint;

    // 6: Target Address
    n32 targetAddress;

    // 8: Bad Virtual Address
    n32 badVirtualAddress;

    //12: Status
    struct Status {
      struct Frame {
        n1 interruptEnable;
        n1 userMode;
      } frame[3];
      n8 interruptMask;
      struct Cache {
        n1 isolate;
        n1 swap;
        n1 parityZero;
        n1 loadWasData;
        n1 parityError;
      } cache;
      n1 tlbShutdown;
      n1 vectorLocation;
      n1 reverseEndian;
      struct Enable {
        n1 coprocessor0 = 1;
        n1 coprocessor1;
        n1 coprocessor2 = 1;
        n1 coprocessor3;
      } enable;
    } status;

    //13: Cause
    struct Cause {
      n5 exceptionCode;
      n8 interruptPending;
      n2 coprocessorError;
      n1 branchTaken;
      n1 branchDelay;
    } cause;

    //14: Exception Program Counter
    n32 epc;

    //15: Product ID
    struct ProductID {
      static constexpr u8 implementation = 0x00;
      static constexpr u8 revision = 0x02;
    } productID;
  } scc{*this};

  //interpreter-scc.cpp
  auto getControlRegisterSCC(u8) -> u32;
  auto setControlRegisterSCC(u8, u32) -> void;

  auto MFC0(u32& rt, u8 rd) -> void;
  auto MTC0(cu32& rt, u8 rd) -> void;
  auto RFE() -> void;

  struct GTE {
    CPU& self;
    GTE(CPU& self) : self(self) {}

    u32 remaining = 0;
    u8 command = 0;
    u32 lzcrDelay = 0;
    u32 lzcrNext = 0;
    auto wait(bool extra = false) -> void;
    u32 pendingSnapshot[3];
    auto latency(u32 instruction) const -> u32;

    struct Latch {
      struct Write {
        u8 control;
        u8 reg;
        u8 latched;
        u32 value;
      };
      bool active = false;
      bool dirty = false;
      u32 instruction = 0;
      u32 count = 0;
      u32 slots = 0;
      u32 flag = 0;
      bool lm = false;
      u8 tv = 0, mv = 0, mm = 0, sf = 0;
      u8 snapshot[512];
      Write log[64];
    } latch;
    u8 latchTable[64][2][32];
    auto latchBegin(u32 instruction) -> void;
    auto latchBoundary(u32 instruction, bool control, u32 reg) const -> u32;
    auto latchWrite(bool control, u32 reg, u32 value) -> void;
    auto latchFinish() -> void;

    //color
    struct c32 {
      u8 r, g, b, t;
    };

    //screen point
    struct p16 {
      s16 x, y;
      u16 z;
    };

    //16-bit vector
    struct v16 { union {
      struct { s16 x, y, z; };
      struct { s16 r, g, b; };
    };};

    //32-bit vector
    struct v32 { union {
      struct { s32 x, y, z; };
      struct { s32 r, g, b; };
    };};

    //64-bit vector
    struct v64 {
      s64 x, y, z;
    };

    //16-bit vector with temporary
    struct v16t : v16 {
      s16 t;
    };

    //32-bit vector with temporary
    struct v32t : v32 {
      s32 t;
    };

    //16-bit matrix
    struct m16 {
      v16 a, b, c;
    };

    //interpreter-gte.cpp
    auto constructTable() -> void;

    auto countLeadingZeroes16(u16) -> u32;
    auto countLeadingZeroes32(u32) -> u32;

    auto getDataRegister(u32) -> u32;
    auto setDataRegister(u32, u32) -> void;

    auto getControlRegister(u32) -> u32;
    auto setControlRegister(u32, u32) -> void;

    template<u32> auto checkMac(s64 value) -> s64;
    template<u32> auto extend(s64 mac) -> s64;
    template<u32> auto saturateIr(s32 value, bool lm = 0) -> s32;
    template<u32> auto saturateColor(s32 value) -> u8;

    template<u32> auto setMac(s64 value) -> s64;
    template<u32> auto setIr(s32 value, bool lm = 0) -> void;
    template<u32> auto setMacAndIr(s64 value, bool lm = 0) -> void;
    auto setMacAndIr(const v64& vector) -> void;
    auto setOtz(s64 value) -> void;

    auto matrixMultiply(const m16&, const v16&, const v32& = {0, 0, 0}) -> v64;
    auto vectorMultiply(const v16&, const v16&, const v16& = {0, 0, 0}) -> v64;
    auto vectorMultiply(const v16&, s16) -> v64;
    auto divide(u32 lhs, u32 rhs) -> u32;
    auto pushScreenX(s32 sx) -> void;
    auto pushScreenY(s32 sy) -> void;
    auto pushScreenZ(s32 sz) -> void;
    auto pushColor(s32 r, s32 g, s32 b) -> void;
    auto pushColor() -> void;

    auto prologue() -> void;
    auto prologue(bool lm, u8 sf) -> void;
    auto epilogue() -> void;

    m16  v;                //VX, VY, VZ
    c32  rgbc;
    u16  otz;
    v16t ir;
    p16  screen[4];        //SX,  SY,  SZ (screen[3].{x,y} do not exist)
    u32  rgb[4];           //RGB3 is reserved
    v32t mac;
    u32  lzcs, lzcr;
    m16  rotation;         //RT1, RT2, RT3
    v32  translation;      //TRX, TRY, TRZ
    m16  light;            //L1,  L2,  L3
    v32  backgroundColor;  //RBK, GBK, BBK
    m16  color;            //LR,  LG,  LB
    v32  farColor;         //RFC, GFC, BFC
    s32  ofx, ofy;
    u16  h;
    s16  dqa;
    s32  dqb;
    s16  zsf3, zsf4;
    struct Flag {
      u32 value;
      BitField<32, 12> ir0_saturated  {&value};
      BitField<32, 13> sy2_saturated  {&value};
      BitField<32, 14> sx2_saturated  {&value};
      BitField<32, 15> mac0_underflow {&value};
      BitField<32, 16> mac0_overflow  {&value};
      BitField<32, 17> divide_overflow{&value};
      BitField<32, 18> sz3_saturated  {&value};
      BitField<32, 18> otz_saturated  {&value};
      BitField<32, 19> b_saturated    {&value};
      BitField<32, 20> g_saturated    {&value};
      BitField<32, 21> r_saturated    {&value};
      BitField<32, 22> ir3_saturated  {&value};
      BitField<32, 23> ir2_saturated  {&value};
      BitField<32, 24> ir1_saturated  {&value};
      BitField<32, 25> mac3_underflow {&value};
      BitField<32, 26> mac2_underflow {&value};
      BitField<32, 27> mac1_underflow {&value};
      BitField<32, 28> mac3_overflow  {&value};
      BitField<32, 29> mac2_overflow  {&value};
      BitField<32, 30> mac1_overflow  {&value};
      BitField<32, 31> error          {&value};
    } flag;
    bool lm;
    u8   tv;
    u8   mv;
    u8   mm;
    u8   sf;

  //unserialized:
    u8 unsignedNewtonRaphsonTable[257];
  } gte{*this};

  //interpreter-gte.cpp
  auto executeGTE() -> void;
  auto AVSZ3() -> void;
  auto AVSZ4() -> void;
  auto CC(bool lm, u8 sf) -> void;
  auto CDP(bool lm, u8 sf) -> void;
  auto CFC2(u32& rt, u8 rd) -> void;
  auto CTC2(cu32& rt, u8 rd) -> void;
  auto DCPL(bool lm, u8 sf) -> void;
  auto DPC(const GTE::v16&) -> void;
  auto DPCS(bool lm, u8 sf) -> void;
  auto DPCT(bool lm, u8 sf) -> void;
  auto GPF(bool lm, u8 sf) -> void;
  auto GPL(bool lm, u8 sf) -> void;
  auto INTPL(bool lm, u8 sf) -> void;
  auto LWC2(u8 rt, cu32& rs, s16 imm) -> void;
  auto MFC2(u32& rt, u8 rd) -> void;
  auto MTC2(cu32& rt, u8 rd) -> void;
  auto MVMVA(bool lm, u8 tv, u8 mv, u8 mm, u8 sf) -> void;
  auto MVMVA_(bool lm, u8 MmMvTv, u8 sf) -> void;
  template<u32> auto NC(const GTE::v16&) -> void;
  auto NCCS(bool lm, u8 sf) -> void;
  auto NCCT(bool lm, u8 sf) -> void;
  auto NCDS(bool lm, u8 sf) -> void;
  auto NCDT(bool lm, u8 sf) -> void;
  auto NCLIP() -> void;
  auto NCS(bool lm, u8 sf) -> void;
  auto NCT(bool lm, u8 sf) -> void;
  auto OP(bool lm, u8 sf) -> void;
  auto RTP(GTE::v16, bool last) -> void;
  auto RTPS(bool lm, u8 sf) -> void;
  auto RTPT(bool lm, u8 sf) -> void;
  auto SQR(bool lm, u8 sf) -> void;
  auto SWC2(u8 rt, cu32& rs, s16 imm) -> void;

  //decoder.cpp
  auto decoderEXECUTE() -> void;
  auto decoderSPECIAL() -> void;
  auto decoderREGIMM() -> void;
  auto decoderSCC() -> void;
  auto decoderGTE() -> void;

  auto COP1() -> void;
  auto COP3() -> void;
  auto LWC0(u8 rt, cu32& rs, s16 imm) -> void;
  auto LWC1(u8 rt, cu32& rs, s16 imm) -> void;
  auto LWC3(u8 rt, cu32& rs, s16 imm) -> void;
  auto SWC0(u8 rt, cu32& rs, s16 imm) -> void;
  auto SWC1(u8 rt, cu32& rs, s16 imm) -> void;
  auto SWC3(u8 rt, cu32& rs, s16 imm) -> void;
  auto INVALID() -> void;

  struct Disassembler {
    CPU& self;
    Disassembler(CPU& self) : self(self) {}

    //disassembler.cpp
    auto disassemble(u32 address, u32 instruction) -> string;
    template<typename... P> auto hint(P&&... p) const -> string;

    bool showColors = true;
    bool showValues = true;

  //private:
    auto EXECUTE() -> std::vector<string>;
    auto SPECIAL() -> std::vector<string>;
    auto REGIMM() -> std::vector<string>;
    auto SCC() -> std::vector<string>;
    auto GTE() -> std::vector<string>;
    auto immediate(s64 value, u8 bits = 0) const -> string;
    auto ipuRegisterName(u8 index) const -> string;
    auto ipuRegisterValue(u8 index) const -> string;
    auto ipuRegisterIndex(u8 index, s16 offset) const -> string;
    auto sccRegisterName(u8 index) const -> string;
    auto sccRegisterValue(u8 index) const -> string;
    auto gteDataRegisterName(u8 index) const -> string;
    auto gteDataRegisterValue(u8 index) const -> string;
    auto gteControlRegisterName(u8 index) const -> string;
    auto gteControlRegisterValue(u8 index) const -> string;

    u32 address;
    u32 instruction;
  } disassembler{*this};
};

inline auto CPU::Exception::interruptsPending() -> u8 {
  u8 pending = self.scc.cause.interruptPending & self.scc.status.interruptMask;
  if(likely(!pending)) return 0x00;
  if(!self.scc.status.frame[0].interruptEnable) return 0x00;
  if(unlikely(self.delay.interrupt)) {
    if(--self.delay.interrupt) return 0x00;
  }
  return pending;
}

extern CPU cpu;
