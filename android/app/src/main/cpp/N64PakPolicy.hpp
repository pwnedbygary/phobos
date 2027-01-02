#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace phobos::n64 {

enum class PakChoice : std::uint8_t {
  None = 0,
  RumblePak = 1,
  ControllerPak = 2,
};

struct CartPakCapabilities {
  bool hasCpak = false;
  bool hasRpak = false;
  bool hasCartSave = false;
  bool hasNonEmptySavePak = false;
};

inline constexpr auto pakChoiceName(PakChoice choice) -> const char* {
  switch (choice) {
    case PakChoice::RumblePak: return "Rumble Pak";
    case PakChoice::ControllerPak: return "Controller Pak";
    case PakChoice::None:
    default: return "None";
  }
}

inline constexpr auto normalizeRequestedPak(std::string_view raw) -> std::string_view {
  if (raw == "Auto" || raw == "auto") return "Auto";
  if (raw == "None" || raw == "none") return "None";
  if (raw == "Rumble Pak" || raw == "rumble") return "Rumble Pak";
  if (raw == "Controller Pak" || raw == "cpak") return "Controller Pak";
  return "";
}

// A Controller Pak note table occupies bytes [0x300, 0x500) (16 x 32-byte entries).
// Mirrors N64SaveTransfer.isBlankPak(): returns true iff at least one byte in that
// range is non-zero (so a freshly formatted blank 32 KiB save.pak does not count as
// user save data).
inline constexpr auto hasControllerPakNotes(std::span<const std::uint8_t> data) -> bool {
  if (data.size() < 0x500) return false;
  for (std::size_t i = 0x300; i < 0x500; ++i) {
    if (data[i] != 0) return true;
  }
  return false;
}

inline constexpr auto resolvePak(std::string_view requestedPak,
                                 const CartPakCapabilities& caps) -> PakChoice {
  const auto norm = normalizeRequestedPak(requestedPak);
  if (norm == "None") return PakChoice::None;
  if (norm == "Rumble Pak") return PakChoice::RumblePak;
  if (norm == "Controller Pak") return PakChoice::ControllerPak;
  if (norm != "Auto") return PakChoice::None;

  if (caps.hasCpak && caps.hasRpak) {
    // Games supporting both paks: if the cartridge has no on-cart battery save
    // (EEPROM/SRAM/Flash/cartrom), Controller Pak is required to save progress.
    // If on-cart saves exist, preserve Controller Pak only when user notes exist
    // in save.pak; otherwise prefer Rumble Pak for vibration.
    return (caps.hasCartSave && !caps.hasNonEmptySavePak)
               ? PakChoice::RumblePak
               : PakChoice::ControllerPak;
  }
  if (caps.hasCpak) return PakChoice::ControllerPak;
  if (caps.hasRpak) return PakChoice::RumblePak;
  return caps.hasNonEmptySavePak ? PakChoice::ControllerPak : PakChoice::None;
}

}  // namespace phobos::n64