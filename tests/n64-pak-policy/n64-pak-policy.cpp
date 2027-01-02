// tests/n64-pak-policy: the N64 Player 1 controller pak "Auto" policy
// (android/app/src/main/cpp/N64PakPolicy.hpp): the 16-row capability truth table
// under "Auto", explicit overrides and their lowercase aliases, unrecognized
// strings, the Controller Pak note-table scan, and named retail/hack fixtures.
#include "N64PakPolicy.hpp"

#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vector>

using phobos::n64::CartPakCapabilities;
using phobos::n64::PakChoice;
using phobos::n64::hasControllerPakNotes;
using phobos::n64::normalizeRequestedPak;
using phobos::n64::pakChoiceName;
using phobos::n64::resolvePak;

static int checks = 0;
static int failures = 0;

static auto expectPak(const char* what, std::string_view requested,
                      const CartPakCapabilities& caps, PakChoice expected) -> void {
  checks++;
  const auto got = resolvePak(requested, caps);
  if (got != expected) {
    failures++;
    std::printf("FAIL %s: resolvePak(\"%.*s\", cpak=%d rpak=%d cartSave=%d notes=%d) = %s, expected %s\n",
                what, (int)requested.size(), requested.data(),
                (int)caps.hasCpak, (int)caps.hasRpak, (int)caps.hasCartSave, (int)caps.hasNonEmptySavePak,
                pakChoiceName(got), pakChoiceName(expected));
  }
}

static auto expectBool(const char* what, bool got, bool expected) -> void {
  checks++;
  if (got != expected) {
    failures++;
    std::printf("FAIL %s: got %d, expected %d\n", what, (int)got, (int)expected);
  }
}

static auto expectName(const char* what, std::string_view got, const char* expected) -> void {
  checks++;
  if (got != expected) {
    failures++;
    std::printf("FAIL %s: got \"%.*s\", expected \"%s\"\n", what, (int)got.size(), got.data(), expected);
  }
}

// One capability combination, indexed by (hasCpak, hasRpak, hasCartSave, hasNonEmptySavePak).
static auto capsAt(int index) -> CartPakCapabilities {
  CartPakCapabilities caps{};
  caps.hasCpak = (index & 8) != 0;
  caps.hasRpak = (index & 4) != 0;
  caps.hasCartSave = (index & 2) != 0;
  caps.hasNonEmptySavePak = (index & 1) != 0;
  return caps;
}

int main() {
  // --- The exact 16-row truth table under "Auto". ---
  // cpak&&rpak: Rumble only when the cart saves on its own and no user notes exist;
  //             Controller otherwise. One pak alone: that pak. No paks: Controller
  // only when the persisted save.pak carries notes, else None.
  static const PakChoice autoTruth[16] = {
    /*0000*/ PakChoice::None,
    /*0001*/ PakChoice::ControllerPak,
    /*0010*/ PakChoice::None,
    /*0011*/ PakChoice::ControllerPak,
    /*0100*/ PakChoice::RumblePak,
    /*0101*/ PakChoice::RumblePak,
    /*0110*/ PakChoice::RumblePak,
    /*0111*/ PakChoice::RumblePak,
    /*1000*/ PakChoice::ControllerPak,
    /*1001*/ PakChoice::ControllerPak,
    /*1010*/ PakChoice::ControllerPak,
    /*1011*/ PakChoice::ControllerPak,
    /*1100*/ PakChoice::ControllerPak,
    /*1101*/ PakChoice::ControllerPak,
    /*1110*/ PakChoice::RumblePak,
    /*1111*/ PakChoice::ControllerPak,
  };
  for (int i = 0; i < 16; i++) {
    expectPak("Auto truth table", "Auto", capsAt(i), autoTruth[i]);
    expectPak("auto (lowercase) truth table", "auto", capsAt(i), autoTruth[i]);
  }

  // --- Explicit overrides ignore the capabilities entirely. ---
  for (int i = 0; i < 16; i++) {
    const auto caps = capsAt(i);
    expectPak("explicit None", "None", caps, PakChoice::None);
    expectPak("explicit none", "none", caps, PakChoice::None);
    expectPak("explicit Rumble Pak", "Rumble Pak", caps, PakChoice::RumblePak);
    expectPak("explicit rumble", "rumble", caps, PakChoice::RumblePak);
    expectPak("explicit Controller Pak", "Controller Pak", caps, PakChoice::ControllerPak);
    expectPak("explicit cpak", "cpak", caps, PakChoice::ControllerPak);
    // Unrecognized strings resolve to None, never to a pak.
    expectPak("unrecognized empty", "", caps, PakChoice::None);
    expectPak("unrecognized Transfer Pak", "Transfer Pak", caps, PakChoice::None);
    expectPak("unrecognized garbage", "garbage", caps, PakChoice::None);
  }

  // --- normalizeRequestedPak maps every accepted spelling, rejects the rest. ---
  expectName("normalize Auto", normalizeRequestedPak("Auto"), "Auto");
  expectName("normalize auto", normalizeRequestedPak("auto"), "Auto");
  expectName("normalize None", normalizeRequestedPak("None"), "None");
  expectName("normalize none", normalizeRequestedPak("none"), "None");
  expectName("normalize Rumble Pak", normalizeRequestedPak("Rumble Pak"), "Rumble Pak");
  expectName("normalize rumble", normalizeRequestedPak("rumble"), "Rumble Pak");
  expectName("normalize Controller Pak", normalizeRequestedPak("Controller Pak"), "Controller Pak");
  expectName("normalize cpak", normalizeRequestedPak("cpak"), "Controller Pak");
  expectName("normalize empty", normalizeRequestedPak(""), "");
  expectName("normalize Transfer Pak", normalizeRequestedPak("Transfer Pak"), "");
  expectName("normalize garbage", normalizeRequestedPak("garbage"), "");

  // --- pakChoiceName. ---
  expectName("name None", pakChoiceName(PakChoice::None), "None");
  expectName("name RumblePak", pakChoiceName(PakChoice::RumblePak), "Rumble Pak");
  expectName("name ControllerPak", pakChoiceName(PakChoice::ControllerPak), "Controller Pak");

  // --- hasControllerPakNotes: only bytes in [0x300, 0x500) count. ---
  {
    const std::vector<std::uint8_t> empty{};
    expectBool("notes: empty span", hasControllerPakNotes(empty), false);

    // Too short to hold the note table even when everything in it is non-zero.
    const std::vector<std::uint8_t> shortAllOnes(0x4ff, 0xff);
    expectBool("notes: 0x4ff-byte span", hasControllerPakNotes(shortAllOnes), false);

    // A freshly formatted blank 32 KiB Controller Pak: the ID/inode pages
    // [0x000, 0x300) are non-zero, the note table [0x300, 0x500) is zero.
    std::vector<std::uint8_t> blank(32 * 1024, 0);
    for (std::size_t i = 0; i < 0x300; i++) blank[i] = 0xaa;
    expectBool("notes: freshly formatted blank 32 KiB pak", hasControllerPakNotes(blank), false);

    std::vector<std::uint8_t> note0(0x500, 0);
    note0[0x300] = 1;
    expectBool("notes: non-zero at 0x300", hasControllerPakNotes(note0), true);

    std::vector<std::uint8_t> noteLast(0x500, 0);
    noteLast[0x4ff] = 1;
    expectBool("notes: non-zero at 0x4ff", hasControllerPakNotes(noteLast), true);

    // Non-zero just below and just past the table: still no notes.
    std::vector<std::uint8_t> edge(0x501, 0);
    edge[0x2ff] = 1;
    edge[0x500] = 1;
    expectBool("notes: non-zero at 0x2ff and 0x500 only", hasControllerPakNotes(edge), false);
  }

  // --- Named retail/hack fixtures, as mia/medium/nintendo-64.cpp's analyze()
  // classifies them (top-level flags plus the port{1..4} flags it derives). ---
  {
    // Blast Corps (NBC): 512-byte EEPROM + Controller Pak, no Rumble.
    const CartPakCapabilities blastCorps{true, false, true, false};
    expectPak("Blast Corps (NBC)", "Auto", blastCorps, PakChoice::ControllerPak);

    // Diddy Kong Racing (NDY): EEPROM + both paks. No notes: Rumble (the cart
    // saves on its own); with user notes: the Controller Pak is preserved.
    const CartPakCapabilities didyNoNotes{true, true, true, false};
    expectPak("Diddy Kong Racing (NDY), no notes", "Auto", didyNoNotes, PakChoice::RumblePak);
    const CartPakCapabilities didyNotes{true, true, true, true};
    expectPak("Diddy Kong Racing (NDY), with notes", "Auto", didyNotes, PakChoice::ControllerPak);

    // Mario Kart 64 (NKT): EEPROM + Controller Pak.
    const CartPakCapabilities marioKart64{true, false, true, false};
    expectPak("Mario Kart 64 (NKT)", "Auto", marioKart64, PakChoice::ControllerPak);

    // Mischief Makers (NTM): EEPROM only, no pak port: nothing to attach.
    const CartPakCapabilities mischiefMakers{false, false, true, false};
    expectPak("Mischief Makers (NTM)", "Auto", mischiefMakers, PakChoice::None);

    // Ocarina of Time (NZL): 32 KiB SRAM + Rumble Pak.
    const CartPakCapabilities zelda{false, true, true, false};
    expectPak("Ocarina of Time (NZL)", "Auto", zelda, PakChoice::RumblePak);

    // Conker's Bad Fur Day (NFU): 2 KiB EEPROM + Rumble Pak.
    const CartPakCapabilities conker{false, true, true, false};
    expectPak("Conker (NFU)", "Auto", conker, PakChoice::RumblePak);

    // Mario Tennis (NM8): EEPROM + Rumble + Transfer Pak; the Transfer Pak is
    // not a Player 1 option, so Auto picks the Rumble Pak.
    const CartPakCapabilities marioTennis{false, true, true, false};
    expectPak("Mario Tennis (NM8)", "Auto", marioTennis, PakChoice::RumblePak);

    // Perfect Dark (NPD): EEPROM + Controller + Rumble + Transfer paks.
    const CartPakCapabilities perfectDark{true, true, true, false};
    expectPak("Perfect Dark (NPD)", "Auto", perfectDark, PakChoice::RumblePak);

    // Beetle Adventure Racing (NNS): both paks, no cart save: the Controller
    // Pak is the only way to save, so Auto keeps it.
    const CartPakCapabilities beetle{true, true, false, false};
    expectPak("Beetle Adventure Racing (NNS)", "Auto", beetle, PakChoice::ControllerPak);

    // Unknown ROM hack (libdragon header with no controller config): no paks,
    // no cart save. Without notes there is nothing to attach; with notes the
    // user's data keeps the Controller Pak attached.
    const CartPakCapabilities hackBlank{false, false, false, false};
    expectPak("unknown ROM hack, blank", "Auto", hackBlank, PakChoice::None);
    const CartPakCapabilities hackNotes{false, false, false, true};
    expectPak("unknown ROM hack, with notes", "Auto", hackNotes, PakChoice::ControllerPak);

    // Explicit overrides still win on every fixture.
    expectPak("Blast Corps forced None", "None", blastCorps, PakChoice::None);
    expectPak("Beetle forced Rumble", "Rumble Pak", beetle, PakChoice::RumblePak);
    expectPak("Mischief Makers forced Controller", "Controller Pak", mischiefMakers,
              PakChoice::ControllerPak);
  }

  std::printf("n64-pak-policy: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}