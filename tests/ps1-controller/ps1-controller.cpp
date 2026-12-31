//DualShock controller feel: DuckStation-parity analog sensitivity/deadzone mapping (per-axis, no
//circular clamp, exact 128 center) and the left stick acting as the D-pad while the pad is in
//Digital mode, with no ghost D-pad in Analog mode. Runs on phobos_core's own objects
//(CMakeLists.txt target ps1-controller, run by ctest); no private paths or host state are used.
#include <ps1/ps1.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace ares {
  struct Ps1ControllerTestPlatform : Platform {
    s64 lx = 0, ly = 0, rx = 0, ry = 0;
    bool up = false, down = false, left = false, right = false;
    bool select = false, start = false, l3 = false, r3 = false;
    bool l1 = false, l2 = false, r1 = false, r2 = false;
    bool cross = false, circle = false, square = false, triangle = false;
    bool mode = false;
    u16 strongRumble = 0, weakRumble = 0;

    auto resetInputs() -> void {
      lx = ly = rx = ry = 0;
      up = down = left = right = false;
      select = start = l3 = r3 = false;
      l1 = l2 = r1 = r2 = false;
      cross = circle = square = triangle = false;
      mode = false;
      strongRumble = weakRumble = 0;
    }

    auto pak(Node::Object) -> std::shared_ptr<vfs::directory> override { return {}; }

    auto input(Node::Input::Input input) -> void override {
      const auto name = input->name();
      if(auto axis = input->cast<Node::Input::Axis>()) {
        if(name == "L-Stick X") axis->setValue(lx);
        else if(name == "L-Stick Y") axis->setValue(ly);
        else if(name == "R-Stick X") axis->setValue(rx);
        else if(name == "R-Stick Y") axis->setValue(ry);
      } else if(auto button = input->cast<Node::Input::Button>()) {
        bool value = false;
        if(name == "Up") value = up;
        else if(name == "Down") value = down;
        else if(name == "Left") value = left;
        else if(name == "Right") value = right;
        else if(name == "Select") value = select;
        else if(name == "Start") value = start;
        else if(name == "L3") value = l3;
        else if(name == "R3") value = r3;
        else if(name == "L1") value = l1;
        else if(name == "L2") value = l2;
        else if(name == "R1") value = r1;
        else if(name == "R2") value = r2;
        else if(name == "Cross") value = cross;
        else if(name == "Circle") value = circle;
        else if(name == "Square") value = square;
        else if(name == "Triangle") value = triangle;
        else if(name == "Mode") value = mode;
        button->setValue(value);
      } else if(auto rumble = input->cast<Node::Input::Rumble>()) {
        strongRumble = rumble->strongValue();
        weakRumble = rumble->weakValue();
      }
    }
  };
  static Ps1ControllerTestPlatform testPlatform;
  Platform* platform = &testPlatform;
}

namespace {

using namespace ares::PlayStation;
using ares::testPlatform;

u32 checks = 0;
u32 failures = 0;

#define CHECK(condition, ...) do { \
  checks++; \
  if(!(condition)) { \
    failures++; \
    std::printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
    std::printf(__VA_ARGS__); \
    std::printf("\n"); \
  } \
} while(0)

s64 rawOf(double normalized) {
  return (s64)std::llround(normalized * 32767.0);
}

struct Pad {
  ares::Node::Object root;
  PeripheralPort port;
  DualShock* device = nullptr;

  Pad() : root(std::make_shared<ares::Core::Object>("root")), port("Controller Port 1", "Controller") {
    port.load(root);
    port.allocate("DualShock");
    device = static_cast<DualShock*>(port.device.get());
  }
};

void testDefaults() {
  CHECK(dualShockSensitivity() == 133, "default sensitivity is %d", dualShockSensitivity());
  CHECK(dualShockDeadzone() == 0, "default deadzone is %d", dualShockDeadzone());
  CHECK(dualShockAnalogInDigitalMode() == true, "default analog-in-digital must be on");
}

void testAxisMapping() {
  configureDualShock(133, 0, true);
  for(s32 sensitivity : {100, 133, 150}) {
    CHECK(dualShockAxisByte(0, sensitivity, 0) == 128, "neutral must be 128 at %d%%", sensitivity);
    CHECK(dualShockAxisByte(32767, sensitivity, 0) == 255, "max must be 255 at %d%%", sensitivity);
    CHECK(dualShockAxisByte(-32767, sensitivity, 0) == 0, "min must be 0 at %d%%", sensitivity);
    CHECK(dualShockAxisByte(-32768, sensitivity, 0) == 0, "out-of-range min clamps to 0 at %d%%", sensitivity);
    for(s64 raw : {-100000LL, -32769LL, 32768LL, 100000LL}) {
      const f64 expected = raw < 0 ? -1.0 : 1.0;
      CHECK(dualShockAxisNormalized(raw, sensitivity, 0) == expected,
            "raw %lld clamps to %lf at %d%%", (long long)raw, (double)expected, sensitivity);
      CHECK(dualShockAxisByte(raw, sensitivity, 0) == (raw < 0 ? 0 : 255),
            "raw %lld byte clamps at %d%%", (long long)raw, sensitivity);
    }
    u8 previous = 0;
    bool monotonic = true;
    for(s64 raw = -32768; raw <= 32767; raw += 257) {
      const u8 byte = dualShockAxisByte(raw, sensitivity, 0);
      if(byte < previous) monotonic = false;
      previous = byte;
    }
    CHECK(monotonic, "axis mapping must be monotonic non-decreasing at %d%%", sensitivity);
  }

  // Sensitivity scales travel around the same exact center.
  const s64 half = 16384;
  CHECK(dualShockAxisByte(half, 100, 0) == 191, "50%% at 100%% gives %u", dualShockAxisByte(half, 100, 0));
  CHECK(dualShockAxisByte(half, 133, 0) == 212, "50%% at 133%% gives %u", dualShockAxisByte(half, 133, 0));
  CHECK(dualShockAxisByte(half, 150, 0) == 223, "50%% at 150%% gives %u", dualShockAxisByte(half, 150, 0));
  // 133% reaches full byte at ~75% travel (DuckStation default feel).
  const s64 threeQuarter = 24575;
  CHECK(dualShockAxisByte(threeQuarter, 133, 0) == 255, "75%% at 133%% gives %u", dualShockAxisByte(threeQuarter, 133, 0));
  CHECK(dualShockAxisByte(-threeQuarter, 133, 0) == 0, "-75%% at 133%% gives %u", dualShockAxisByte(-threeQuarter, 133, 0));

  // Per-axis scaling, no circular clamp: a diagonal at ~0.707 each axis still reaches >=247 / <=8
  // and both full axes reach full 0/255 (a radial clamp would have shrunk them to ~180).
  const s64 diagonal = rawOf(0.70710678);
  const u8 diagonalPositive = dualShockAxisByte(diagonal, 133, 0);
  const u8 diagonalNegative = dualShockAxisByte(-diagonal, 133, 0);
  CHECK(diagonalPositive >= 247, "diagonal (0.707, 0.707) at 133%% reaches %u", diagonalPositive);
  CHECK(diagonalNegative <= 8, "negative diagonal at 133%% reaches %u", diagonalNegative);

  // Smooth per-axis deadzone: at the boundary there is no byte jump, inside maps to 128.
  const s64 dz15 = rawOf(0.15);
  CHECK(dualShockAxisByte(dz15, 133, 15) == 128, "inside 15%% deadzone must be 128");
  CHECK(dualShockAxisByte(dz15 - 1, 133, 15) == 128, "under 15%% deadzone must be 128");
  const u8 outside = dualShockAxisByte(dz15 + 1, 133, 15);
  CHECK(outside >= 128 && outside <= 129, "boundary just outside 15%% deadzone is %u", outside);
  CHECK(dualShockAxisByte(half, 133, 15) == 197, "50%% with 15%% deadzone gives %u", dualShockAxisByte(half, 133, 15));
  CHECK(dualShockAxisByte(rawOf(0.25), 133, 30) == 128, "inside 30%% deadzone must be 128");
  CHECK(dualShockAxisByte(rawOf(0.8), 133, 30) == 249, "80%% with 30%% deadzone gives %u", dualShockAxisByte(rawOf(0.8), 133, 30));
  CHECK(dualShockAxisByte(32767, 133, 30) == 255, "full travel still 255 with deadzone");
  CHECK(dualShockAxisByte(-32767, 133, 30) == 0, "negative full travel still 0 with deadzone");

  configureDualShock(999, -5, false);
  CHECK(dualShockSensitivity() == 150, "sensitivity clamps to 150, got %d", dualShockSensitivity());
  CHECK(dualShockDeadzone() == 0, "deadzone clamps to 0, got %d", dualShockDeadzone());
  CHECK(dualShockAnalogInDigitalMode() == false, "analog-in-digital setter respected");
  configureDualShock(133, 0, true);
  CHECK(dualShockSensitivity() == 133 && dualShockDeadzone() == 0 && dualShockAnalogInDigitalMode(),
        "configure resets to defaults");
}

void testDigitalModeStickDpad() {
  testPlatform.resetInputs();
  configureDualShock(133, 0, true);
  Pad pad;
  pad.device->setAnalogMode(false);

  auto padByte = [&]() -> u8 {
    auto bytes = pad.device->readPad();
    CHECK(bytes.size() == 2, "digital mode returns 2 bytes, got %zu", bytes.size());
    return bytes.empty() ? 0xff : bytes[0];
  };

  CHECK(padByte() == 0xff, "neutral digital pad byte is 0xFF, got 0x%02x", padByte());
  testPlatform.ly = -32767;
  CHECK((padByte() & 0x10) == 0, "stick up drives D-pad Up");
  testPlatform.ly = 32767;
  CHECK((padByte() & 0x40) == 0, "stick down drives D-pad Down");
  testPlatform.ly = 0; testPlatform.lx = 32767;
  CHECK((padByte() & 0x20) == 0, "stick right drives D-pad Right");
  testPlatform.lx = -32767;
  CHECK((padByte() & 0x80) == 0, "stick left drives D-pad Left");
  testPlatform.lx = 0;

  // Physical D-pad still works and ORs with the stick.
  testPlatform.resetInputs();
  testPlatform.up = true;
  CHECK((padByte() & 0x10) == 0, "physical Up works");
  testPlatform.down = true;
  CHECK((padByte() & 0x10) != 0 && (padByte() & 0x40) != 0, "Up+Down safely releases both (no lock)");
  testPlatform.resetInputs();
  testPlatform.left = true;
  testPlatform.lx = 32767;
  const u8 conflict = padByte();
  CHECK((conflict & 0x80) != 0 && (conflict & 0x20) != 0, "physical Left + stick Right releases both, got 0x%02x", conflict);

  // Opposite stick axes can't double-press; threshold is crisp around 0.5 processed deflection.
  testPlatform.resetInputs();
  testPlatform.ly = rawOf(0.5 / 1.33 - 0.02);
  CHECK((padByte() & 0x40) != 0, "below threshold stays released");
  testPlatform.ly = rawOf(0.5 / 1.33 + 0.02);
  CHECK((padByte() & 0x40) == 0, "above threshold presses Down");

  // Off: stick doesn't drive the D-pad in digital mode.
  configureDualShock(133, 0, false);
  testPlatform.resetInputs();
  testPlatform.ly = -32767;
  CHECK(padByte() == 0xff, "analog-in-digital off leaves D-pad neutral");
  configureDualShock(133, 0, true);
}

void testAnalogModeAndNoGhostDpad() {
  testPlatform.resetInputs();
  configureDualShock(133, 0, true);
  Pad pad;
  pad.device->setAnalogMode(true);

  testPlatform.ly = -23170;
  auto bytes = pad.device->readPad();
  CHECK(bytes.size() == 6, "analog mode returns 6 bytes, got %zu", bytes.size());
  if(bytes.size() == 6) {
    CHECK((bytes[0] & 0xf0) == 0xf0, "analog mode has zero ghost D-pad, byte0=0x%02x", bytes[0]);
    CHECK(bytes[4] == 128, "neutral L-Stick X is 128, got %u", bytes[4]);
    CHECK(bytes[5] <= 8, "L-Stick Y up at 133%% is <=8, got %u", bytes[5]);
  }

  // Analog bytes follow the same sensitivity/deadzone mapping.
  testPlatform.resetInputs();
  testPlatform.lx = 16384;
  configureDualShock(100, 0, true);
  bytes = pad.device->readPad();
  CHECK(bytes.size() == 6 && bytes[4] == 191, "100%% L-Stick X 50%% gives 191, got %u", bytes.size() == 6 ? bytes[4] : 0);
  configureDualShock(133, 0, true);
  bytes = pad.device->readPad();
  CHECK(bytes.size() == 6 && bytes[4] == 212, "133%% L-Stick X 50%% gives 212, got %u", bytes.size() == 6 ? bytes[4] : 0);
  configureDualShock(150, 0, true);
  bytes = pad.device->readPad();
  CHECK(bytes.size() == 6 && bytes[4] == 223, "150%% L-Stick X 50%% gives 223, got %u", bytes.size() == 6 ? bytes[4] : 0);
  configureDualShock(133, 15, true);
  bytes = pad.device->readPad();
  CHECK(bytes.size() == 6 && bytes[4] == 197, "15%% deadzone L-Stick X 50%% gives 197, got %u", bytes.size() == 6 ? bytes[4] : 0);

  // Full positive/negative square corners: both X and Y are read back at full travel in analog mode.
  configureDualShock(133, 0, true);
  testPlatform.resetInputs();
  testPlatform.lx = 32767;
  testPlatform.ly = 32767;
  bytes = pad.device->readPad();
  CHECK(bytes.size() == 6 && bytes[4] == 255 && bytes[5] == 255,
        "analog full corner (32767,32767) gives L-Stick bytes %u,%u",
        bytes.size() == 6 ? bytes[4] : 0, bytes.size() == 6 ? bytes[5] : 0);
  testPlatform.lx = -32767;
  testPlatform.ly = -32767;
  bytes = pad.device->readPad();
  CHECK(bytes.size() == 6 && bytes[4] == 0 && bytes[5] == 0,
        "analog full negative corner (-32767,-32767) gives L-Stick bytes %u,%u",
        bytes.size() == 6 ? bytes[4] : 0, bytes.size() == 6 ? bytes[5] : 0);
  // A full stick deflection in analog mode never sets the D-pad bits either.
  testPlatform.resetInputs();
  testPlatform.lx = 32767;
  testPlatform.ly = -32767;
  bytes = pad.device->readPad();
  CHECK(bytes.size() == 6 && (bytes[0] & 0xf0) == 0xf0, "full analog stick has no D-pad bits, byte0=0x%02x",
        bytes.empty() ? 0 : bytes[0]);
}

void testDualShockConfigAndRumbleProtocol() {
  testPlatform.resetInputs();
  configureDualShock(133, 0, true);
  Pad pad;

  auto xfer = [&](std::initializer_list<u8> tx) -> std::vector<u8> {
    pad.device->selectChanged(true);
    std::vector<u8> rx;
    for(u8 b : tx) rx.push_back(pad.device->bus(b));
    pad.device->selectChanged(false);
    return rx;
  };

  // Fresh DualShock starts in Digital mode (0x41) and survives CS deselects cleanly.
  auto poll0 = xfer({0x01, 0x42, 0x00, 0x00, 0x00});
  CHECK(poll0.size() == 5 && poll0[1] == 0x41 && poll0[2] == 0x5a,
        "initial poll returns digital ID 0x41 0x5a, got 0x%02x 0x%02x", poll0[1], poll0[2]);

  // Enter config mode (0x43 0x01): payload byte 0x01 must NOT abort the transfer,
  // and configMode must persist across CS deselect (selectChanged/reset).
  auto enterCfg = xfer({0x01, 0x43, 0x00, 0x01, 0x00});
  CHECK(enterCfg[1] == 0x41 && enterCfg[2] == 0x5a, "0x43 enter reply header valid");
  CHECK(pad.device->configMode == 1, "configMode persists after CS deselect");

  // Query status (0x45) in config mode returns ID 0xF3 and analogMode == 0.
  auto q45 = xfer({0x01, 0x45, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  CHECK(q45[1] == 0xf3 && q45[2] == 0x5a && q45[3] == 0x01 && q45[4] == 0x02 && q45[5] == 0x00,
        "0x45 query returns 0xF3/0x5A/0x01/0x02/analog=0");

  // Enable Analog Mode + Lock (0x44 0x01 0x03) — includes 0x01 payload byte!
  auto setAnalog = xfer({0x01, 0x44, 0x00, 0x01, 0x03, 0x00, 0x00, 0x00, 0x00});
  CHECK(setAnalog[1] == 0xf3 && setAnalog[2] == 0x5a, "0x44 header valid");
  CHECK(pad.device->analogMode == 1 && pad.device->modeLocked, "0x44 set analog=1 + locked");

  // Variable response A (0x46 with param 0x00 and 0x01) and B (0x4C with param 0x00 and 0x01).
  auto q46_0 = xfer({0x01, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  auto q46_1 = xfer({0x01, 0x46, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00});
  CHECK(q46_0[5] == 0x01 && q46_0[6] == 0x02 && q46_0[8] == 0x0a, "0x46(0) reply matches psx-spx");
  CHECK(q46_1[5] == 0x01 && q46_1[6] == 0x01 && q46_1[8] == 0x14, "0x46(1) reply matches psx-spx");
  auto q4c_0 = xfer({0x01, 0x4c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  auto q4c_1 = xfer({0x01, 0x4c, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00});
  CHECK(q4c_0[6] == 0x04 && q4c_1[6] == 0x07, "0x4C(0/1) returns 0x04 / 0x07, got 0x%02x / 0x%02x", q4c_0[6], q4c_1[6]);

  // Configure DualShock rumble (0x4D: byte 0 = small motor 0x00, byte 1 = large motor 0x01).
  auto setRumble = xfer({0x01, 0x4d, 0x00, 0x00, 0x01, 0xff, 0xff, 0xff, 0xff});
  CHECK(setRumble[1] == 0xf3 && setRumble[3] == 0xff && setRumble[4] == 0xff, "0x4D returns previous mapping");
  CHECK(pad.device->rumbleConfig[0] == 0x00 && pad.device->rumbleConfig[1] == 0x01, "0x4D stored small=0 large=1");

  // Exit config mode (0x43 0x00) and verify Analog Mode 0x73 + dual-motor rumble with 0x01 small motor byte!
  auto exitCfg = xfer({0x01, 0x43, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  CHECK(exitCfg[1] == 0xf3 && pad.device->configMode == 0 && pad.device->analogMode == 1, "exited config in analog mode");

  testPlatform.cross = true;
  auto pollRumble = xfer({0x01, 0x42, 0x00, 0x01, 0x80, 0x00, 0x00, 0x00, 0x00});
  CHECK(pollRumble[1] == 0x73 && pollRumble[2] == 0x5a, "analog poll returns 0x73 0x5A even with 0x01 rumble byte");
  CHECK((pollRumble[4] & 0x40) == 0, "Cross button intact during 0x01 small-motor rumble, byte4=0x%02x", pollRumble[4]);
  CHECK(pollRumble[5] == 128 && pollRumble[6] == 128 && pollRumble[7] == 128 && pollRumble[8] == 128,
        "all 4 stick axes intact after 0x01 small-motor byte");
  CHECK(testPlatform.weakRumble == 0xffff && testPlatform.strongRumble > 30000,
        "both motors driven: weak=%u strong=%u", testPlatform.weakRumble, testPlatform.strongRumble);
}

} // namespace

int main() {
  testDefaults();
  testAxisMapping();
  testDigitalModeStickDpad();
  testAnalogModeAndNoGhostDpad();
  testDualShockConfigAndRumbleProtocol();
  configureDualShock(133, 0, true);
  std::printf("ps1-controller: %u checks, %u failures\n", checks, failures);
  return failures ? 1 : 0;
}
