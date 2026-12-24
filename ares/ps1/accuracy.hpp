struct Accuracy {
  //enable all accuracy flags
  static constexpr bool Reference = 0;

  struct CPU {
    //exceptions when the CPU accesses unaligned memory addresses
    static constexpr bool AddressErrors = 1 | Reference;

    //exceptions when the CPU accesses unmapped memory addresses
    static constexpr bool BusErrors = 1 | Reference;

    //breakpoints are expensive and not used by any commercial games (but are used by Action Replay, etc)
    static constexpr bool Breakpoints = 1 | Reference;

    //the recompiler (ares/ps1/cpu/recompiler.cpp): compiles the R3000A's integer instructions into host
    //machine code; every other instruction runs through the interpreter, which stays the reference. Off
    //until the "Recompiler" option turns it on (see ares/ps1/system/system.cpp).
    static constexpr bool Recompiler = 1;
  };

  struct GPU {
    //performs GPU primitive rendering on a separate thread
    static constexpr bool Threaded = 1;
  };
};
