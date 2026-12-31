#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace phobos::saves {

// Sidecar suffix for the one-time preserved copy of a truncated save's full
// unmodified on-disk bytes (written before flushSavesToDisk shrinks the
// primary file). Not a managed save name itself.
inline constexpr const char* kOversizedBackupSuffix = ".oversized.bak";

inline constexpr auto isManagedSaveFileName(std::string_view fileName) -> bool {
  constexpr std::string_view suffixes[] = {
      ".ram", ".srm", ".eeprom", ".card", ".sav", ".fla", ".flash", ".rtc",
      ".disk", ".disk.error", ".cartrom"};
  for (auto suffix : suffixes) {
    if (fileName.size() >= suffix.size() &&
        fileName.substr(fileName.size() - suffix.size()) == suffix) {
      return true;
    }
  }
  return false;
}

struct SaveImportResult {
  std::size_t declaredSize = 0;
  std::size_t sourceSize = 0;
  std::size_t importedSize = 0;
  bool resized = false;
  bool truncated = false;
};

// Imports the first min(data.size(), node.size()) bytes of data into node,
// bounded by the node's declared size. A node with a declared size of 0 is
// first resized to data.size() (mirroring MIA's Pak::load, which only resizes
// when !load->size()); a non-zero declared size is never resized, so a
// 2048-byte file imported into a 512-byte (4Kbit) EEPROM node imports only
// its first 512 bytes instead of forcing the node to 2048 bytes. resized
// reports whether a zero-declared node actually changed size (including a
// partial or oversized resize landing elsewhere); truncated reports whether
// any source bytes were dropped.
template <typename FileNode>
auto importSaveIntoNode(FileNode& node, std::span<const std::uint8_t> data) -> SaveImportResult {
  SaveImportResult result;
  result.declaredSize = static_cast<std::size_t>(node.size());
  result.sourceSize = data.size();

  if (data.empty()) return result;

  if (result.declaredSize == 0) {
    node.resize(static_cast<std::uint64_t>(data.size()));
    result.resized = (static_cast<std::size_t>(node.size()) != result.declaredSize);
  }

  const std::size_t targetSize = static_cast<std::size_t>(node.size());
  const std::size_t toWrite = std::min(data.size(), targetSize);
  result.truncated = (toWrite > 0 && toWrite < data.size());

  if (toWrite == 0) return result;

  node.seek(0);
  node.write(std::span<const std::uint8_t>{data.data(), toWrite});
  node.setAttribute("loaded", true);
  result.importedSize = toWrite;
  return result;
}

}  // namespace phobos::saves
