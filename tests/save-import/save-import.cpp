// tests/save-import: the bounded save-file import policy
// (android/app/src/main/cpp/SaveImportPolicy.hpp), checked on the host with a
// mock node mirroring nall::vfs::file (size/resize/seek/write(span)/
// setAttribute). The 2048-byte Mischief Makers save.eeprom imported into a
// 512-byte 4Kbit EEPROM node imports only its first 512 bytes, instead of
// forcing the node to 2048 bytes (which answered the EEPROM probe as 16Kbit).
//
// usage: save-import
#include "SaveImportPolicy.hpp"

#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

using namespace phobos::saves;

namespace {

int checks = 0;
int failures = 0;

#define CHECK(condition) check((condition), #condition, __LINE__)

auto check(bool passed, const char* what, int line) -> void {
  checks++;
  if (passed) return;
  failures++;
  std::printf("save-import.cpp:%d: %s\n", line, what);
}

// Mock node mirroring nall::vfs::file / nall::vfs::memory: same overloads the
// policy uses (size() -> u64, resize(u64) -> bool, seek(s64), write(span<const
// u8>), setAttribute(name, bool)), plus call counters for no-op assertions.
struct MockNode {
  std::vector<std::uint8_t> buffer;
  std::int64_t cursor = 0;
  bool ignoreResize = false;
  bool useResizeTarget = false;
  std::size_t resizeTarget = 0;
  int resizeCalls = 0;
  int seekCalls = 0;
  int writeCalls = 0;
  int setAttributeCalls = 0;
  std::int64_t lastSeekOffset = -1;
  bool loaded = false;

  static auto create(std::size_t size, std::uint8_t fill) -> MockNode {
    MockNode node;
    node.buffer.assign(size, fill);
    return node;
  }

  static auto createIgnoringResize(std::size_t size) -> MockNode {
    MockNode node;
    node.buffer.assign(size, std::uint8_t{0});
    node.ignoreResize = true;
    return node;
  }

  // A zero-declared node whose resize(requested) instead lands on
  // resizeResultSize bytes (e.g. a backend that rounds or caps the size).
  static auto createWithResizeCap(std::size_t initialSize, std::size_t resizeResultSize) -> MockNode {
    MockNode node;
    node.buffer.assign(initialSize, std::uint8_t{0});
    node.useResizeTarget = true;
    node.resizeTarget = resizeResultSize;
    return node;
  }

  auto size() const -> std::uint64_t { return static_cast<std::uint64_t>(buffer.size()); }

  auto resize(std::uint64_t size) -> bool {
    resizeCalls++;
    if (ignoreResize) return false;
    buffer.resize(useResizeTarget ? resizeTarget : static_cast<std::size_t>(size));
    return true;
  }

  auto seek(std::int64_t offset) -> void {
    seekCalls++;
    lastSeekOffset = offset;
    cursor = offset < 0 ? 0 : offset;
  }

  auto write(std::span<const std::uint8_t> view) -> void {
    writeCalls++;
    for (auto byte : view) {
      if (cursor >= 0 && static_cast<std::size_t>(cursor) < buffer.size()) {
        buffer[static_cast<std::size_t>(cursor)] = byte;
        cursor++;
      }
    }
  }

  auto setAttribute(const std::string& name, bool value) -> void {
    setAttributeCalls++;
    if (name == "loaded") loaded = value;
  }
};

auto makeInput(std::size_t size) -> std::vector<std::uint8_t> {
  std::vector<std::uint8_t> input(size);
  for (std::size_t i = 0; i < size; i++) {
    input[i] = static_cast<std::uint8_t>((i * 31u + 17u) & 0xFFu);
  }
  return input;
}

auto firstBytesMatch(const MockNode& node, const std::vector<std::uint8_t>& input,
                     std::size_t count) -> bool {
  if (node.buffer.size() < count || input.size() < count) return false;
  for (std::size_t i = 0; i < count; i++) {
    if (node.buffer[i] != input[i]) return false;
  }
  return true;
}

auto rangeAllEqual(const MockNode& node, std::size_t begin, std::size_t end,
                   std::uint8_t value) -> bool {
  if (end > node.buffer.size()) return false;
  for (std::size_t i = begin; i < end; i++) {
    if (node.buffer[i] != value) return false;
  }
  return true;
}

auto truncated512() -> void {
  auto node = MockNode::create(512, 0xFF);
  auto input = makeInput(2048);
  auto res = importSaveIntoNode(node, std::span<const std::uint8_t>{input.data(), input.size()});
  CHECK(node.size() == 512u);
  CHECK(res.declaredSize == 512u);
  CHECK(res.sourceSize == 2048u);
  CHECK(res.importedSize == 512u);
  CHECK(res.resized == false);
  CHECK(res.truncated == true);
  CHECK(node.loaded == true);
  CHECK(node.setAttributeCalls == 1);
  CHECK(firstBytesMatch(node, input, 512));
}

auto exact2048() -> void {
  auto node = MockNode::create(2048, 0xFF);
  auto input = makeInput(2048);
  auto res = importSaveIntoNode(node, std::span<const std::uint8_t>{input.data(), input.size()});
  CHECK(node.size() == 2048u);
  CHECK(res.declaredSize == 2048u);
  CHECK(res.sourceSize == 2048u);
  CHECK(res.importedSize == 2048u);
  CHECK(res.resized == false);
  CHECK(res.truncated == false);
  CHECK(node.loaded == true);
  CHECK(firstBytesMatch(node, input, 2048));
}

auto underSized256() -> void {
  auto node = MockNode::create(512, 0xFF);
  auto input = makeInput(256);
  auto res = importSaveIntoNode(node, std::span<const std::uint8_t>{input.data(), input.size()});
  CHECK(node.size() == 512u);
  CHECK(res.declaredSize == 512u);
  CHECK(res.sourceSize == 256u);
  CHECK(res.importedSize == 256u);
  CHECK(res.resized == false);
  CHECK(res.truncated == false);
  CHECK(node.loaded == true);
  CHECK(firstBytesMatch(node, input, 256));
  CHECK(rangeAllEqual(node, 256, 512, 0xFF));
}

auto zeroDeclared1024() -> void {
  auto node = MockNode::create(0, 0x00);
  auto input = makeInput(1024);
  auto res = importSaveIntoNode(node, std::span<const std::uint8_t>{input.data(), input.size()});
  CHECK(node.size() == 1024u);
  CHECK(res.declaredSize == 0u);
  CHECK(res.sourceSize == 1024u);
  CHECK(res.importedSize == 1024u);
  CHECK(res.resized == true);
  CHECK(res.truncated == false);
  CHECK(node.loaded == true);
  CHECK(firstBytesMatch(node, input, 1024));
}

// A zero-declared node whose resize(1024) lands on 512 bytes (partial resize):
// the node changed size (resized), the extra source bytes are dropped
// (truncated), and only the first 512 bytes are written.
auto partialResize512() -> void {
  auto node = MockNode::createWithResizeCap(0, 512);
  auto input = makeInput(1024);
  auto res = importSaveIntoNode(node, std::span<const std::uint8_t>{input.data(), input.size()});
  CHECK(node.size() == 512u);
  CHECK(res.declaredSize == 0u);
  CHECK(res.sourceSize == 1024u);
  CHECK(res.importedSize == 512u);
  CHECK(res.resized == true);
  CHECK(res.truncated == true);
  CHECK(node.loaded == true);
  CHECK(firstBytesMatch(node, input, 512));
}

// A zero-declared node whose resize(1024) lands on 2048 bytes (oversized
// resize): the node changed size (resized), all source bytes fit (not
// truncated), and the tail past the input stays zero-filled.
auto oversizedResize2048() -> void {
  auto node = MockNode::createWithResizeCap(0, 2048);
  auto input = makeInput(1024);
  auto res = importSaveIntoNode(node, std::span<const std::uint8_t>{input.data(), input.size()});
  CHECK(node.size() == 2048u);
  CHECK(res.declaredSize == 0u);
  CHECK(res.sourceSize == 1024u);
  CHECK(res.importedSize == 1024u);
  CHECK(res.resized == true);
  CHECK(res.truncated == false);
  CHECK(node.loaded == true);
  CHECK(firstBytesMatch(node, input, 1024));
  CHECK(rangeAllEqual(node, 1024, 2048, 0x00));
}

auto emptyInputNoOp() -> void {
  auto zeroNode = MockNode::create(0, 0x00);
  auto resZero = importSaveIntoNode(zeroNode, std::span<const std::uint8_t>{});
  CHECK(resZero.declaredSize == 0u);
  CHECK(resZero.sourceSize == 0u);
  CHECK(resZero.importedSize == 0u);
  CHECK(resZero.resized == false);
  CHECK(resZero.truncated == false);
  CHECK(zeroNode.resizeCalls == 0);
  CHECK(zeroNode.seekCalls == 0);
  CHECK(zeroNode.writeCalls == 0);
  CHECK(zeroNode.setAttributeCalls == 0);
  CHECK(zeroNode.loaded == false);
  CHECK(zeroNode.size() == 0u);

  auto node = MockNode::create(512, 0xFF);
  auto res = importSaveIntoNode(node, std::span<const std::uint8_t>{});
  CHECK(res.declaredSize == 512u);
  CHECK(res.sourceSize == 0u);
  CHECK(res.importedSize == 0u);
  CHECK(res.resized == false);
  CHECK(res.truncated == false);
  CHECK(node.resizeCalls == 0);
  CHECK(node.seekCalls == 0);
  CHECK(node.writeCalls == 0);
  CHECK(node.setAttributeCalls == 0);
  CHECK(node.loaded == false);
  CHECK(node.size() == 512u);
  CHECK(rangeAllEqual(node, 0, 512, 0xFF));
}

auto nonzeroCursor() -> void {
  auto node = MockNode::create(512, 0xFF);
  node.seek(123);
  auto input = makeInput(1024);
  auto res = importSaveIntoNode(node, std::span<const std::uint8_t>{input.data(), input.size()});
  CHECK(node.size() == 512u);
  CHECK(res.importedSize == 512u);
  CHECK(res.truncated == true);
  CHECK(node.loaded == true);
  CHECK(node.seekCalls == 2);
  CHECK(node.lastSeekOffset == 0);
  CHECK(firstBytesMatch(node, input, 512));
}

auto failedResize() -> void {
  auto node = MockNode::createIgnoringResize(0);
  auto input = makeInput(1024);
  auto res = importSaveIntoNode(node, std::span<const std::uint8_t>{input.data(), input.size()});
  CHECK(node.size() == 0u);
  CHECK(res.declaredSize == 0u);
  CHECK(res.importedSize == 0u);
  CHECK(res.resized == false);
  CHECK(res.truncated == false);
  CHECK(node.resizeCalls == 1);
  CHECK(node.seekCalls == 0);
  CHECK(node.writeCalls == 0);
  CHECK(node.setAttributeCalls == 0);
  CHECK(node.loaded == false);
}

auto names() -> void {
  CHECK(isManagedSaveFileName("save.ram") == true);
  CHECK(isManagedSaveFileName("save.srm") == true);
  CHECK(isManagedSaveFileName("save.eeprom") == true);
  CHECK(isManagedSaveFileName("save.card") == true);
  CHECK(isManagedSaveFileName("save.sav") == true);
  CHECK(isManagedSaveFileName("save.fla") == true);
  CHECK(isManagedSaveFileName("save.flash") == true);
  CHECK(isManagedSaveFileName("save.rtc") == true);
  CHECK(isManagedSaveFileName("save.disk") == true);
  CHECK(isManagedSaveFileName("save.disk.error") == true);
  CHECK(isManagedSaveFileName("save.cartrom") == true);
  CHECK(isManagedSaveFileName("") == false);
  CHECK(isManagedSaveFileName("save.txt") == false);
  CHECK(isManagedSaveFileName("save.state") == false);
  CHECK(isManagedSaveFileName("eeprom") == false);
  CHECK(isManagedSaveFileName("save.eeprom.bak") == false);
  CHECK(isManagedSaveFileName("save.bin") == false);
  CHECK(isManagedSaveFileName("save.sav2") == false);
  CHECK(isManagedSaveFileName("save.EEPROM") == false);
  CHECK(isManagedSaveFileName(std::string{"save.eeprom"} + kOversizedBackupSuffix) == false);
  CHECK(isManagedSaveFileName("save.ram.oversized.bak") == false);
}

}  // namespace

auto main() -> int {
  truncated512();
  exact2048();
  underSized256();
  zeroDeclared1024();
  partialResize512();
  oversizedResize2048();
  emptyInputNoOp();
  nonzeroCursor();
  failedResize();
  names();
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures != 0;
}
