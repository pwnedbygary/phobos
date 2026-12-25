// tests/cdrom: nall::vfs::cdrom's CUE and CHD media (nall/nall/vfs/cdrom.hpp, nall/nall/decode/chd.hpp).
//
// The CUE path preloads a raw 2448-byte-per-sector image on a helper thread; wait(offset) blocks use of the
// emulation thread until the helper reaches offset. The old wait()/advanceLoadOffset() handshake used a relaxed
// _wantNotify store against an acquire load and a relaxed predicate, which can lose the wakeup on ARM64 (an early
// high-LBA read then hangs forever). These cases hammer wait()/read() from several threads against a
// live loader, including cancellation while the loader is running.
//
// The CHD path used to decompress the whole disc on the helper thread before sector 0 could be read, so an early
// high-LBA seek stalled for seconds (Metal Gear Solid on RP6: PS1 Stall run=4318ms and 8720ms during boot).
// loadChd() now decodes requested sectors on demand through CHD::read() with a small recent-sector and hunk cache,
// keeps only the compact subchannel image in memory, and materializes the raw 2448-byte image only for data()/
// write(). A tiny CHD v5 uncompressed fixture is written into a temporary directory at run time (no binary fixtures
// are committed): a MODE1 data track followed by an AUDIO track with an in-file pregap, a 4-frame track padding
// gap and an out-of-file postgap, so the tests cover MSF/sync/RSPC generation, audio byte-swapping, index/gap zeros,
// lead-in/lead-out zeros, .sub/.sbi overlays, data() materialization and write(). A DVD CHD must still be rejected.
//
// usage: vfs-cdrom
#include <ares/ares.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace ares {
  //node.cpp's PlatformAttach/PlatformLog reference this global; these tests never attach anything
  Platform* platform = nullptr;
}

namespace {

u32 checks = 0;
u32 failures = 0;

auto check(bool ok, const char* format, ...) -> void {
  checks++;
  if(ok) return;
  failures++;
  printf("  FAIL: ");
  va_list args;
  va_start(args, format);
  vprintf(format, args);
  va_end(args);
  printf("\n");
}

constexpr u64 firstDiscSector = nall::CD::LeadInSectors + nall::CD::Track1Pregap;  //7650

auto tempRoot() -> std::filesystem::path {
  static const std::filesystem::path root = [] {
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path path = std::filesystem::temp_directory_path() / ("phobos-cdrom-" + std::to_string(stamp));
    std::error_code error;
    std::filesystem::create_directories(path, error);
    return path;
  }();
  return root;
}

auto asNall(const std::filesystem::path& path) -> string {
  return string{path.string().c_str()};
}

auto seekTo(nall::vfs::cdrom& disc, u64 offset) -> void {
  disc.seek((s64)offset, nall::vfs::index::absolute);
}

auto writeFile(const std::filesystem::path& path, const std::vector<u8>& data) -> void {
  std::ofstream out(path, std::ios::binary);
  out.write((const char*)data.data(), (std::streamsize)data.size());
  check(bool(out), "write %s", path.string().c_str());
}

auto writeText(const std::filesystem::path& path, const std::string& text) -> void {
  std::ofstream out(path, std::ios::binary);
  out.write(text.data(), (std::streamsize)text.size());
  check(bool(out), "write %s", path.string().c_str());
}

auto putBE32(std::vector<u8>& buffer, size_t offset, u32 value) -> void {
  for(u32 n = 0; n < 4; n++) buffer[offset + n] = (u8)(value >> (24 - 8 * n));
}

auto putBE64(std::vector<u8>& buffer, size_t offset, u64 value) -> void {
  for(u32 n = 0; n < 8; n++) buffer[offset + n] = (u8)(value >> (56 - 8 * n));
}

u8 pattern(u32 seed, u64 index) {
  return (u8)((seed * 73 + index * 29 + (index >> 8) * 13 + (index >> 16) * 5 + 0x5A) & 0xff);
}

const std::array<u8, 12> syncPattern = {0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00};

auto mode1Frame(s32 lba, const u8* userData) -> std::vector<u8> {
  std::vector<u8> frame(2352, 0);
  std::copy(syncPattern.begin(), syncPattern.end(), frame.begin());
  auto msf = nall::CD::MSF::fromABA(nall::CD::LBAtoABA(lba));
  frame[12] = nall::BCD::encode(msf.minute);
  frame[13] = nall::BCD::encode(msf.second);
  frame[14] = nall::BCD::encode(msf.frame);
  frame[15] = 0x01;
  std::copy_n(userData, 2048, frame.begin() + 16);
  nall::CD::RSPC::encodeMode1({frame.data(), 2352});
  return frame;
}

// ---------------------------------------------------------------- CHD v5 fixture writer

auto buildChd(
  bool dvd,
  u32 hunkSectors,
  u32 totalHunks,
  const std::vector<std::string>& metadata,
  const std::vector<std::vector<u8>>& frames
) -> std::vector<u8> {
  const u64 unitBytes = dvd ? 2048 : 2448;
  const u64 hunkBytes = u64(hunkSectors) * unitBytes;
  const u64 mapEntryBytes = 4;  //uncompressed V5 map entries are big-endian offset/hunkBytes
  const u64 mapOffset = 124;
  const u64 mapSize = u64(totalHunks) * mapEntryBytes;
  const u64 dataStartSlot = (mapOffset + mapSize + hunkBytes - 1) / hunkBytes;
  const u64 dataStart = dataStartSlot * hunkBytes;
  const u64 dataSize = u64(totalHunks) * hunkBytes;
  const u64 metaOffset = metadata.empty() ? 0 : dataStart + dataSize;
  u64 metaSize = 0;
  for(auto& text : metadata) metaSize += 16 + text.size() + 1;
  std::vector<u8> file((size_t)(dataStart + dataSize + metaSize), 0);

  std::memcpy(file.data(), "MComprHD", 8);
  putBE32(file, 8, 124);
  putBE32(file, 12, 5);
  //compression[0..3] = 0: uncompressed hunks and map
  putBE64(file, 32, u64(totalHunks) * hunkBytes);  //logicalbytes
  putBE64(file, 40, mapOffset);
  putBE64(file, 48, metaOffset);
  putBE32(file, 56, (u32)hunkBytes);
  putBE32(file, 60, (u32)unitBytes);

  for(u32 hunk = 0; hunk < totalHunks; hunk++) {
    putBE32(file, (size_t)(mapOffset + hunk * mapEntryBytes), (u32)(dataStartSlot + hunk));
  }

  for(size_t sector = 0; sector < frames.size(); sector++) {
    const auto& frame = frames[sector];
    if(frame.empty()) continue;
    u64 offset = dataStart + u64(sector) * unitBytes;
    check(offset + frame.size() <= file.size(), "CHD fixture frame %zu fits", sector);
    if(offset + frame.size() <= file.size()) {
      std::copy_n(frame.data(), frame.size(), file.begin() + offset);
    }
  }

  u64 position = metaOffset;
  for(size_t index = 0; index < metadata.size(); index++) {
    const auto& text = metadata[index];
    u64 length = text.size() + 1;
    u64 next = index + 1 < metadata.size() ? position + 16 + length : 0;
    //CHT2: big-endian tag, 24-bit length (top byte flags), then 64-bit next pointer
    file[position + 0] = 'C';
    file[position + 1] = 'H';
    file[position + 2] = 'T';
    file[position + 3] = '2';
    putBE32(file, (size_t)(position + 4), (u32)length);
    putBE64(file, (size_t)(position + 8), next);
    std::copy(text.begin(), text.end(), file.begin() + position + 16);
    position += 16 + length;
  }

  return file;
}

// ---------------------------------------------------------------- CUE fixture writer

struct SbiRecord {
  int lba;
  u8 format;
  std::vector<u8> payload;
};

auto writeDiscOverlay(
  const std::filesystem::path& discPath,
  u64 totalSectors,
  std::vector<u8>* expectedSub,
  const std::vector<SbiRecord>& records
) -> void;

struct CueFixture {
  std::filesystem::path dir;
  std::filesystem::path cuePath;
  int dataSectors = 6;
  int audioSectors = 5;
  int discSectors() const { return dataSectors + audioSectors; }
  u64 totalSectors() const { return 14400 + discSectors(); }

  auto dataByte(int sector, int offset) const -> u8 { return pattern(1, u64(sector) * 2048 + offset); }
  auto audioByte(int sector, int offset) const -> u8 { return pattern(2, u64(sector) * 2352 + offset); }

  auto write(
    bool withOverlay,
    std::vector<u8>* expectedSub = nullptr,
    const std::vector<SbiRecord>& records = {}
  ) -> void {
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    cuePath = dir / "disc.cue";

    std::vector<u8> data((size_t)dataSectors * 2048);
    for(int sector = 0; sector < dataSectors; sector++) {
      for(int n = 0; n < 2048; n++) data[(size_t)sector * 2048 + n] = dataByte(sector, n);
    }
    writeFile(dir / "track1.bin", data);

    std::vector<u8> audio((size_t)audioSectors * 2352);
    for(int sector = 0; sector < audioSectors; sector++) {
      for(int n = 0; n < 2352; n++) audio[(size_t)sector * 2352 + n] = audioByte(sector, n);
    }
    writeFile(dir / "track2.bin", audio);

    writeText(cuePath,
      "FILE \"track1.bin\" BINARY\n"
      "  TRACK 01 MODE1/2048\n"
      "    INDEX 01 00:00:00\n"
      "FILE \"track2.bin\" BINARY\n"
      "  TRACK 02 AUDIO\n"
      "    INDEX 01 00:00:00\n"
    );

    if(withOverlay) writeDiscOverlay(cuePath, totalSectors(), expectedSub, records);
  }

  auto buildExpectedDataImage() const -> std::vector<u8> {
    std::vector<u8> image((size_t)(totalSectors() * 2448), 0);
    for(int lba = 0; lba < discSectors(); lba++) {
      u8* target = image.data() + (size_t)(firstDiscSector + lba) * 2448;
      if(lba < dataSectors) {
        u8 user[2048];
        for(int n = 0; n < 2048; n++) user[n] = dataByte(lba, n);
        auto frame = mode1Frame(lba, user);
        std::copy(frame.begin(), frame.end(), target);
      } else {
        int sector = lba - dataSectors;
        for(int n = 0; n < 2352; n++) target[n] = audioByte(sector, n);
      }
    }
    return image;
  }
};

// ---------------------------------------------------------------- .sub/.sbi overlays

auto overlayPattern(u64 imageSector, u32 index) -> u8 {
  return (u8)((imageSector * 29 + index * 43 + (index >> 4) + 0x7B) & 0xff);
}

auto buildSbi(const std::vector<SbiRecord>& records) -> std::vector<u8> {
  std::vector<u8> sbi = {'S', 'B', 'I', 0x00};
  for(auto& record : records) {
    auto msf = nall::CD::MSF::fromABA(nall::CD::LBAtoABA(record.lba));
    sbi.push_back(nall::BCD::encode(msf.minute));
    sbi.push_back(nall::BCD::encode(msf.second));
    sbi.push_back(nall::BCD::encode(msf.frame));
    sbi.push_back(record.format);
    sbi.insert(sbi.end(), record.payload.begin(), record.payload.end());
  }
  return sbi;
}

auto writeDiscOverlay(
  const std::filesystem::path& discPath,
  u64 totalSectors,
  std::vector<u8>* expectedSub,
  const std::vector<SbiRecord>& records = {}
) -> void {
  //.sub holds sectors from LBA 0 onward; loadSub places it at LeadInSectors + Track1Pregap
  std::vector<u8> sub((size_t)((totalSectors - firstDiscSector) * 96));
  for(u64 sector = firstDiscSector; sector < totalSectors; sector++) {
    for(u32 byte = 0; byte < 96; byte++) {
      sub[(size_t)((sector - firstDiscSector) * 96 + byte)] = overlayPattern(sector, byte);
    }
  }
  auto base = discPath;
  base.replace_extension(".sub");
  writeFile(base, sub);
  auto sbiPath = discPath;
  sbiPath.replace_extension(".sbi");
  writeFile(sbiPath, buildSbi(records));

  if(expectedSub) {
    std::vector<u8> expected((size_t)(totalSectors * 96), 0);
    for(u64 sector = firstDiscSector; sector < totalSectors; sector++) {
      for(u32 byte = 0; byte < 96; byte++) {
        expected[(size_t)(sector * 96 + byte)] = overlayPattern(sector, byte);
      }
    }
    //reproduce patchSbi()'s documented patch: the CRC is taken over the pre-patch Q bytes, then XOR 0x8001
    for(auto& record : records) {
      auto msf = nall::CD::MSF::fromABA(nall::CD::LBAtoABA(record.lba));
      u64 sector = (u64)nall::CD::LeadInSectors + (u64)msf.toABA();
      if(sector >= totalSectors) continue;
      u8* q = expected.data() + sector * 96 + 12;
      auto crc = nall::CD::CRC16({q, 10}) ^ 0x8001;
      if(record.format == 1) std::copy_n(record.payload.data(), 10, q);
      if(record.format == 2) std::copy_n(record.payload.data(), 3, q + 3);
      if(record.format == 3) std::copy_n(record.payload.data(), 3, q + 7);
      q[10] = (u8)(crc >> 8);
      q[11] = (u8)(crc >> 0);
    }
    *expectedSub = std::move(expected);
  }
}

auto overlaySbiRecords() -> std::vector<SbiRecord> {
  return {
    {2, 1, {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19}},
    {7, 2, {0xAA, 0xBB, 0xCC}},
    {8, 3, {0x01, 0x02, 0x03}},
  };
}

// ---------------------------------------------------------------- image helpers

auto readAll(nall::vfs::cdrom& disc) -> std::vector<u8> {
  std::vector<u8> bytes((size_t)disc.size());
  seekTo(disc, 0);
  disc.read({bytes.data(), bytes.size()});
  return bytes;
}

auto compareDataImage(const std::vector<u8>& actual, const std::vector<u8>& expected, const char* label) -> void {
  checks++;
  if(actual.size() != expected.size()) {
    failures++;
    printf("  FAIL: %s size %zu, expected %zu\n", label, actual.size(), expected.size());
    return;
  }
  for(u64 sector = 0; sector < actual.size() / 2448; sector++) {
    if(std::memcmp(actual.data() + sector * 2448, expected.data() + sector * 2448, 2352) == 0) continue;
    for(u32 byte = 0; byte < 2352; byte++) {
      u8 got = actual[(size_t)(sector * 2448 + byte)];
      u8 want = expected[(size_t)(sector * 2448 + byte)];
      if(got != want) {
        failures++;
        printf("  FAIL: %s data sector %llu byte %u is %02x, expected %02x\n",
          label, (unsigned long long)sector, byte, got, want);
        return;
      }
    }
  }
}

auto compareSubchannelFrom(
  const std::vector<u8>& actual,
  const std::vector<u8>& expectedSub,
  u64 firstSector,
  const char* label
) -> void {
  checks++;
  u64 totalSectors = actual.size() / 2448;
  if(expectedSub.size() < totalSectors * 96) {
    failures++;
    printf("  FAIL: %s expected subchannel too small\n", label);
    return;
  }
  for(u64 sector = firstSector; sector < totalSectors; sector++) {
    if(std::memcmp(actual.data() + sector * 2448 + 2352, expectedSub.data() + sector * 96, 96) == 0) continue;
    for(u32 byte = 0; byte < 96; byte++) {
      u8 got = actual[(size_t)(sector * 2448 + 2352 + byte)];
      u8 want = expectedSub[(size_t)(sector * 96 + byte)];
      if(got != want) {
        failures++;
        printf("  FAIL: %s subchannel sector %llu byte %u is %02x, expected %02x\n",
          label, (unsigned long long)sector, byte, got, want);
        return;
      }
    }
  }
}

auto compareFullImage(const std::vector<u8>& actual, const std::vector<u8>& expectedFull, const char* label) -> void {
  checks++;
  if(actual.size() != expectedFull.size()) {
    failures++;
    printf("  FAIL: %s size %zu, expected %zu\n", label, actual.size(), expectedFull.size());
    return;
  }
  for(size_t index = 0; index < actual.size(); index++) {
    if(actual[index] == expectedFull[index]) continue;
    failures++;
    printf("  FAIL: %s byte %zu is %02x, expected %02x (sector %zu offset %zu)\n",
      label, index, actual[index], expectedFull[index], index / 2448, index % 2448);
    return;
  }
}

auto extractSubchannel(const std::vector<u8>& image) -> std::vector<u8> {
  u64 sectors = image.size() / 2448;
  std::vector<u8> sub((size_t)(sectors * 96));
  for(u64 sector = 0; sector < sectors; sector++) {
    std::memcpy(sub.data() + sector * 96, image.data() + sector * 2448 + 2352, 96);
  }
  return sub;
}

auto readSubchannel(nall::vfs::file& file, u64 imageSector) -> std::array<u8, 96> {
  std::array<u8, 96> sub{};
  file.seek(imageSector * 2448 + 2352);
  file.read({sub.data(), sub.size()});
  return sub;
}

auto expectedQ(u8 control, u8 track, u8 index, s32 relativeLba, s32 absoluteLba, std::array<u8, 24>& sub) -> void {
  auto relative = nall::CD::MSF::fromABA(relativeLba);
  auto absolute = nall::CD::MSF::fromABA(absoluteLba);
  u8* q = sub.data() + 12;
  q[0] = (u8)(control << 4 | 1);
  q[1] = track;
  q[2] = index;
  q[3] = nall::BCD::encode(relative.minute);
  q[4] = nall::BCD::encode(relative.second);
  q[5] = nall::BCD::encode(relative.frame);
  q[6] = 0x00;
  q[7] = nall::BCD::encode(absolute.minute);
  q[8] = nall::BCD::encode(absolute.second);
  q[9] = nall::BCD::encode(absolute.frame);
  auto crc = nall::CD::CRC16({q, 10});
  q[10] = (u8)(crc >> 8);
  q[11] = (u8)(crc >> 0);
}

// ---------------------------------------------------------------- CUE tests

void testCue() {
  CueFixture fixture;
  fixture.dir = tempRoot() / "cue";
  fixture.write(false);

  auto disc = nall::vfs::cdrom::open(asNall(fixture.cuePath));
  check(bool(disc), "CUE opens");
  if(!disc) return;

  check(disc->size() == fixture.totalSectors() * 2448, "CUE size is %llu", (unsigned long long)(fixture.totalSectors() * 2448));
  auto actual = readAll(*disc);
  auto expectedData = fixture.buildExpectedDataImage();
  compareDataImage(actual, expectedData, "CUE");

  //generated subchannel: a Q-frame-preserving decode must recover the CUE's track layout
  auto sub = extractSubchannel(actual);
  nall::CD::Session decoded;
  check(decoded.decode(sub, 96), "CUE generated subchannel decodes");
  check(decoded.leadIn.lba < 0, "CUE decoded lead-in lba %d", decoded.leadIn.lba);
  check(decoded.leadOut.lba == fixture.discSectors(), "CUE decoded lead-out lba %d", decoded.leadOut.lba);
  check(decoded.firstTrack == 1 && decoded.lastTrack == 2, "CUE decoded tracks %u..%u", decoded.firstTrack, decoded.lastTrack);
  check(decoded.tracks[1].indices[1].lba == 0, "CUE decoded track 1 start %d", decoded.tracks[1].indices[1].lba);
  check(decoded.tracks[2].indices[1].lba == fixture.dataSectors, "CUE decoded track 2 start %d", decoded.tracks[2].indices[1].lba);

  //byte-by-byte read and seek/offset semantics
  u64 sectorIndex = firstDiscSector + 2;
  seekTo(*disc, sectorIndex * 2448);
  std::array<u8, 2448> sector{};
  for(auto& byte : sector) byte = disc->read();
  check(std::memcmp(sector.data(), actual.data() + sectorIndex * 2448, 2448) == 0, "CUE byte read matches image");
  check(disc->offset() == (sectorIndex + 1) * 2448, "CUE offset after byte read");

  //span read crossing sector boundaries and zero fill at end
  seekTo(*disc, sectorIndex * 2448 + 2400);
  std::array<u8, 200> span{};
  disc->read({span.data(), span.size()});
  check(std::memcmp(span.data(), actual.data() + sectorIndex * 2448 + 2400, 200) == 0, "CUE span read across subchannel boundary");

  seekTo(*disc, disc->size());
  check(disc->read() == 0x00, "CUE read at end is zero");
  check(disc->offset() == disc->size(), "CUE read at end does not advance offset");
  std::array<u8, 16> zero{};
  zero.fill(0xAA);
  disc->read({zero.data(), zero.size()});
  check(std::all_of(zero.begin(), zero.end(), [](u8 value) { return value == 0x00; }), "CUE span read at end fills zeros");
  check(disc->offset() == disc->size(), "CUE span read at end does not advance offset");

  //const data() exposes the same full raw image
  const auto& constDisc = *disc;
  const u8* pointer = constDisc.data();
  check(pointer && std::memcmp(pointer, actual.data(), actual.size()) == 0, "CUE data() matches reads");
  disc.reset();

  //overlay .sub and patched .sbi
  std::vector<u8> expectedSub;
  auto records = overlaySbiRecords();
  fixture.write(true, &expectedSub, records);
  disc = nall::vfs::cdrom::open(asNall(fixture.cuePath));
  check(bool(disc), "CUE with overlay opens");
  if(!disc) return;
  actual = readAll(*disc);
  compareDataImage(actual, expectedData, "CUE+overlay");
  compareSubchannelFrom(actual, expectedSub, firstDiscSector, "CUE+overlay");
}

// ---------------------------------------------------------------- CHD tests

struct ChdFixture {
  std::filesystem::path dir;
  std::filesystem::path chdPath;
  static constexpr int hunkSectors = 4;
  static constexpr int totalHunks = 4;
  static constexpr int totalChdSectors = hunkSectors * totalHunks;
  static constexpr int discSectors = 12;
  static constexpr u64 totalSectors = 14400 + discSectors;

  //track 1: MODE1, frames 0..4; chd slots 0..4
  //track 2: AUDIO, in-file pregap LBA 5..6 (chd slots 8..9), data LBA 7..10 (chd slots 10..13),
  //         out-of-file postgap LBA 11; chd slots 5..7 and 14..15 hold poison that must never be read
  auto userByte(int lba, int offset) const -> u8 { return pattern(3, u64(lba) * 2048 + offset); }
  auto audioExpected(int chdSlot, int offset) const -> u8 { return pattern(4, u64(chdSlot) * 2352 + offset); }
  auto audioStored(int chdSlot, int offset) const -> u8 { return audioExpected(chdSlot, offset ^ 1); }

  auto write(bool withOverlay, std::vector<u8>* expectedSub = nullptr, const std::vector<SbiRecord>& records = {}) -> void {
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    chdPath = dir / "disc.chd";

    std::vector<std::vector<u8>> frames(totalChdSectors);
    for(int slot = 0; slot < totalChdSectors; slot++) frames[slot].assign(2448, 0);
    for(int lba = 0; lba < 5; lba++) {
      auto& frame = frames[lba];
      for(int n = 0; n < 2048; n++) frame[n] = userByte(lba, n);
      for(int n = 2048; n < 2448; n++) frame[n] = 0xCC;  //outside MODE1's 2048 user bytes
    }
    for(int slot : {5, 6, 7, 14, 15}) {
      std::fill(frames[slot].begin(), frames[slot].end(), 0xDD);  //track padding; never mapped to an LBA
    }
    for(int slot : {8, 9, 10, 11, 12, 13}) {
      for(int n = 0; n < 2352; n++) frames[slot][n] = audioStored(slot, n);
    }

    std::vector<std::string> metadata = {
      "TRACK:1 TYPE:MODE1 SUBTYPE:NONE FRAMES:5 PREGAP:0 PGTYPE:NONE PGSUB:NONE POSTGAP:0",
      "TRACK:2 TYPE:AUDIO SUBTYPE:NONE FRAMES:6 PREGAP:2 PGTYPE:V PGSUB:NONE POSTGAP:1",
    };
    writeFile(chdPath, buildChd(false, hunkSectors, totalHunks, metadata, frames));
    if(withOverlay) writeDiscOverlay(chdPath, totalSectors, expectedSub, records);
  }

  auto buildExpectedDataImage() const -> std::vector<u8> {
    std::vector<u8> image((size_t)(totalSectors * 2448), 0);
    for(int lba = 0; lba < 5; lba++) {
      u8 user[2048];
      for(int n = 0; n < 2048; n++) user[n] = userByte(lba, n);
      auto frame = mode1Frame(lba, user);
      std::copy(frame.begin(), frame.end(), image.begin() + (firstDiscSector + lba) * 2448);
    }
    //track 2: pregap (chd 8..9) is LBA 5..6, data (chd 10..13) is LBA 7..10
    for(int lba = 5; lba <= 10; lba++) {
      int slot = 8 + (lba - 5);
      u8* target = image.data() + (firstDiscSector + lba) * 2448;
      for(int n = 0; n < 2352; n++) target[n] = audioExpected(slot, n);
    }
    //postgap LBA 11 stays zero
    return image;
  }
};

auto checkSub24(const std::array<u8, 96>& actual, const std::array<u8, 24>& expected, const char* what) -> void {
  checks++;
  if(std::memcmp(actual.data(), expected.data(), 24) == 0) return;
  failures++;
  printf("  FAIL: %s:", what);
  for(int n = 0; n < 24; n++) printf(" %02x/%02x", actual[n], expected[n]);
  printf("\n");
}

auto checkChdGeneratedSubchannel(nall::vfs::cdrom& disc) -> void {
  //track 1 LBA 0: MODE1 index 1, track control 0100
  {
    auto sub = readSubchannel(disc, firstDiscSector + 0);
    std::array<u8, 24> expected{};
    expectedQ(0b0100, 1, 1, 0, nall::CD::LBAtoABA(0), expected);
    //P bytes at image sector LBA 0 come from the previous LBA (-1, track 1 pregap index 0 -> 0xff);
    //the pre-lead-out pass in Session::encode() also sets the last 150 sectors' P to 0xff, covering this
    //fixture's tiny last track.
    std::fill(expected.begin(), expected.begin() + 12, 0xff);
    checkSub24(sub, expected, "CHD generated subchannel LBA 0 P/Q");
  }
  //track 2 pregap LBA 5: index 0, audio control 0000
  {
    auto sub = readSubchannel(disc, firstDiscSector + 5);
    std::array<u8, 24> expected{};
    expectedQ(0b0000, 2, 0, 7 - 5, nall::CD::LBAtoABA(5), expected);
    std::fill(expected.begin(), expected.begin() + 12, 0xff);
    checkSub24(sub, expected, "CHD generated subchannel LBA 5 P/Q");
  }
  //track 2 data LBA 7: index 1
  {
    auto sub = readSubchannel(disc, firstDiscSector + 7);
    std::array<u8, 24> expected{};
    expectedQ(0b0000, 2, 1, 0, nall::CD::LBAtoABA(7), expected);
    //P at LBA 7 comes from LBA 6 (track 2 pregap index 0 -> 0xff)
    std::fill(expected.begin(), expected.begin() + 12, 0xff);
    checkSub24(sub, expected, "CHD generated subchannel LBA 7 P/Q");
  }
  //track 2 postgap LBA 11: index 2
  {
    auto sub = readSubchannel(disc, firstDiscSector + 11);
    std::array<u8, 24> expected{};
    expectedQ(0b0000, 2, 2, 11 - 7, nall::CD::LBAtoABA(11), expected);
    std::fill(expected.begin(), expected.begin() + 12, 0xff);
    checkSub24(sub, expected, "CHD generated subchannel LBA 11 P/Q");
  }
}

void testChd() {
  ChdFixture fixture;
  fixture.dir = tempRoot() / "chd";
  fixture.write(false);

  auto disc = nall::vfs::cdrom::open(asNall(fixture.chdPath));
  check(bool(disc), "CHD opens");
  if(!disc) return;
  check(disc->size() == ChdFixture::totalSectors * 2448, "CHD size is %llu", (unsigned long long)(ChdFixture::totalSectors * 2448));

  auto expectedData = fixture.buildExpectedDataImage();

  //random high-LBA reads on a fresh open, before any data() materialization or sequential access
  auto readDiscSector = [&](int lba) -> std::array<u8, 2352> {
    std::array<u8, 2352> sector{};
    seekTo(*disc, (firstDiscSector + lba) * 2448);
    disc->read({sector.data(), sector.size()});
    return sector;
  };
  {
    auto sector = readDiscSector(10);  //last audio sector, high LBA, chd slot 13
    check(std::memcmp(sector.data(), expectedData.data() + (firstDiscSector + 10) * 2448, 2352) == 0,
      "CHD high-LBA audio read on fresh open");
  }
  {
    auto sector = readDiscSector(0);  //MODE1 generated frame
    check(std::memcmp(sector.data(), expectedData.data() + (firstDiscSector + 0) * 2448, 2352) == 0,
      "CHD MODE1 frame sync/MSF/RSPC");
    std::vector<u8> user(2048);
    for(int n = 0; n < 2048; n++) user[n] = fixture.userByte(0, n);
    auto expected = mode1Frame(0, user.data());
    check(std::memcmp(sector.data(), expected.data(), 2352) == 0, "CHD MODE1 frame matches independent frame");
  }
  {
    auto sector = readDiscSector(5);  //in-file pregap audio, chd slot 8 (not poison slot 5)
    check(std::memcmp(sector.data(), expectedData.data() + (firstDiscSector + 5) * 2448, 2352) == 0,
      "CHD audio pregap byteswap and track padding skip");
  }
  {
    auto sector = readDiscSector(11);  //postgap (chd_lba -1) must be zeros
    check(std::all_of(sector.begin(), sector.end(), [](u8 value) { return value == 0x00; }),
      "CHD postgap sector is zero");
  }
  {
    //lead-in data is zero (the last sector before the disc's LBA 0)
    seekTo(*disc, (firstDiscSector - 1) * 2448);
    std::array<u8, 2352> sector{};
    disc->read({sector.data(), sector.size()});
    check(std::all_of(sector.begin(), sector.end(), [](u8 value) { return value == 0x00; }),
      "CHD lead-in data sector is zero");
  }

  //alternate between far hunks (data track hunk 0 and audio track hunks 2/3) to exercise caches
  for(int n = 0; n < 4; n++) {
    auto first = readDiscSector(1);
    auto second = readDiscSector(9);
    auto third = readDiscSector(0);
    check(std::memcmp(first.data(), expectedData.data() + (firstDiscSector + 1) * 2448, 2352) == 0, "CHD alternating read data LBA 1");
    check(std::memcmp(second.data(), expectedData.data() + (firstDiscSector + 9) * 2448, 2352) == 0, "CHD alternating read audio LBA 9");
    check(std::memcmp(third.data(), expectedData.data() + (firstDiscSector + 0) * 2448, 2352) == 0, "CHD alternating read data LBA 0");
  }

  checkChdGeneratedSubchannel(*disc);

  //whole-disc span read (on demand, no materialization yet) matches expected data
  auto onDemandImage = readAll(*disc);
  compareDataImage(onDemandImage, expectedData, "CHD on-demand");

  //sector layout mixes data and subchannel through span and byte reads
  seekTo(*disc, (firstDiscSector + 3) * 2448 + 2300);
  std::array<u8, 200> cross{};
  disc->read({cross.data(), cross.size()});
  check(std::memcmp(cross.data(), onDemandImage.data() + (firstDiscSector + 3) * 2448 + 2300, 200) == 0,
    "CHD span read crosses data/subchannel boundary");
  seekTo(*disc, (firstDiscSector + 7) * 2448);
  std::array<u8, 2448> byteSector{};
  for(auto& byte : byteSector) byte = disc->read();
  check(std::memcmp(byteSector.data(), onDemandImage.data() + (firstDiscSector + 7) * 2448, 2448) == 0,
    "CHD byte-by-byte sector read");

  //generated lead-in subchannel decodes to the CHD's track layout
  auto sub = extractSubchannel(onDemandImage);
  nall::CD::Session decoded;
  check(decoded.decode(sub, 96), "CHD generated subchannel decodes");
  check(decoded.leadIn.lba < 0, "CHD decoded lead-in lba %d", decoded.leadIn.lba);
  check(decoded.leadOut.lba == ChdFixture::discSectors, "CHD decoded lead-out lba %d", decoded.leadOut.lba);
  check(decoded.firstTrack == 1 && decoded.lastTrack == 2, "CHD decoded tracks %u..%u", decoded.firstTrack, decoded.lastTrack);
  check(decoded.tracks[1].indices[1].lba == 0, "CHD decoded track 1 start %d", decoded.tracks[1].indices[1].lba);
  check(decoded.tracks[2].indices[1].lba == 7, "CHD decoded track 2 start %d", decoded.tracks[2].indices[1].lba);

  //data() materializes the same bytes the on-demand path returned, including the generated subchannel
  const u8* materialized = disc->data();
  check(materialized && std::memcmp(materialized, onDemandImage.data(), onDemandImage.size()) == 0,
    "CHD data() materialization matches on-demand reads");
  disc.reset();

  //.sub and patched .sbi overlays are byte-identical
  std::vector<u8> expectedSub;
  auto records = overlaySbiRecords();
  fixture.write(true, &expectedSub, records);
  disc = nall::vfs::cdrom::open(asNall(fixture.chdPath));
  check(bool(disc), "CHD with overlay opens");
  if(!disc) return;
  auto overlayImage = readAll(*disc);
  compareDataImage(overlayImage, expectedData, "CHD+overlay");
  compareSubchannelFrom(overlayImage, expectedSub, firstDiscSector, "CHD+overlay");
  //patched Q bytes at the SBI target sectors match the record payloads
  {
    auto sub3 = readSubchannel(*disc, firstDiscSector + 2);
    check(std::memcmp(sub3.data() + 12, records[0].payload.data(), 10) == 0, "SBI format 1 payload patched into Q");
    auto sub7 = readSubchannel(*disc, firstDiscSector + 7);
    check(std::memcmp(sub7.data() + 12 + 3, records[1].payload.data(), 3) == 0, "SBI format 2 payload patched into Q");
  }
  disc.reset();

  //write() materializes if needed and is visible to read()/data()
  disc = nall::vfs::cdrom::open(asNall(fixture.chdPath));
  check(bool(disc), "CHD write test opens");
  if(!disc) return;
  u64 writeOffset = (firstDiscSector + 2) * 2448 + 16 + 5;
  seekTo(*disc, writeOffset);
  disc->write(0xAB);
  check(disc->offset() == writeOffset + 1, "CHD write advances offset once");
  seekTo(*disc, writeOffset);
  check(disc->read() == 0xAB, "CHD write visible to read()");
  seekTo(*disc, writeOffset - 1);
  check(disc->read() == overlayImage[writeOffset - 1], "CHD write preserves preceding byte");
  seekTo(*disc, writeOffset + 1);
  check(disc->read() == overlayImage[writeOffset + 1], "CHD write preserves following byte");
  seekTo(*disc, writeOffset);
  disc->write(0xCD);  //write on already-materialized image
  seekTo(*disc, writeOffset);
  check(disc->read() == 0xCD, "CHD second write visible to read()");
  const u8* written = disc->data();
  check(written && written[writeOffset] == 0xCD, "CHD data() sees write");
  //out-of-range write is ignored and does not advance offset
  seekTo(*disc, disc->size());
  disc->write(0x11);
  check(disc->offset() == disc->size(), "CHD out-of-range write ignored");
}

// ---------------------------------------------------------------- DVD rejection

void testDvdRejected() {
  auto dir = tempRoot() / "dvd";
  std::error_code error;
  std::filesystem::create_directories(dir, error);
  auto path = dir / "disc.chd";
  std::vector<std::vector<u8>> frames;
  writeFile(path, buildChd(true, 4, 2, {}, frames));
  auto disc = nall::vfs::cdrom::open(asNall(path));
  check(!disc, "DVD CHD is rejected by cdrom::open");
}

// ---------------------------------------------------------------- wait()/loader stress

void testWaitStress() {
  auto dir = tempRoot() / "stress";
  std::error_code error;
  std::filesystem::create_directories(dir, error);
  constexpr int sectors = 1024;
  std::vector<u8> bin((size_t)sectors * 2048);
  for(int lba = 0; lba < sectors; lba++) {
    for(int n = 0; n < 2048; n++) bin[(size_t)lba * 2048 + n] = pattern(5, u64(lba) * 2048 + n);
  }
  writeFile(dir / "disc.bin", bin);
  auto cuePath = dir / "disc.cue";
  writeText(cuePath,
    "FILE \"disc.bin\" BINARY\n"
    "  TRACK 01 MODE1/2048\n"
    "    INDEX 01 00:00:00\n"
  );

  for(int pass = 0; pass < 3; pass++) {
    auto disc = nall::vfs::cdrom::open(asNall(cuePath));
    check(bool(disc), "stress CUE opens (pass %d)", pass);
    if(!disc) return;

    std::atomic<u32> readerErrors{0};
    std::atomic<u32> readerReads{0};
    std::atomic<u32> waitDone{0};
    u64 size = disc->size();
    u64 totalSectors = size / 2448;

    //reader waits for an offset and immediately reads it: catches lost wakeups returning before data is visible
    std::thread reader([&] {
      for(int iteration = 0; iteration < 400; iteration++) {
        int lba = (iteration * 37 + pass * 11) % sectors;
        int offset = (iteration * 53 + pass * 7) % 2048;
        u64 fileOffset = (firstDiscSector + lba) * 2448 + 16 + offset;
        disc->wait(fileOffset);
        seekTo(*disc, fileOffset);
        u8 got = disc->read();
        u8 want = pattern(5, u64(lba) * 2048 + offset);
        if(got != want) readerErrors++;
        readerReads++;
      }
    });

    //concurrent waiters across data and subchannel regions
    std::vector<std::thread> waiters;
    for(int threadID = 0; threadID < 4; threadID++) {
      waiters.emplace_back([&, threadID] {
        for(int iteration = 0; iteration < 2000; iteration++) {
          u64 sector = ((u64)iteration * 131 + (u64)threadID * 997 + pass * 17) % totalSectors;
          u32 within = (u32)(((u64)iteration * 59 + (u64)threadID * 31) % 2448);
          if(within >= 2352) within = within % 2352;
          disc->wait(sector * 2448 + within);
          waitDone++;
        }
        //data()'s wait(size()) path (force => wait for the final sector)
        disc->wait(disc->size());
        waitDone++;
      });
    }

    reader.join();
    for(auto& thread : waiters) thread.join();
    check(readerErrors == 0, "stress read-after-wait bytes match (pass %d, %u errors)", pass, readerErrors.load());
    check(readerReads == 400, "stress reader completed all reads (pass %d)", pass);
    check(waitDone == 4 * 2001, "stress waiters completed (pass %d)", pass);
    disc.reset();
  }

  //cancellation while the loader is running must join cleanly (ASan/UBSan exercise the teardown path)
  for(int pass = 0; pass < 3; pass++) {
    auto disc = nall::vfs::cdrom::open(asNall(cuePath));
    check(bool(disc), "stress cancellation opens (pass %d)", pass);
    if(!disc) return;
    //leave the loader work still ahead so the destructor sets _cancelled while it is active
    if(pass != 1) disc->wait((firstDiscSector + sectors / 2) * 2448);
    disc.reset();
    check(true, "stress cancellation joins (pass %d)", pass);
  }
}

}  // namespace

auto main() -> int {
  printf("vfs-cdrom:\n");
  testCue();
  testChd();
  testDvdRejected();
  testWaitStress();
  std::error_code error;
  std::filesystem::remove_all(tempRoot(), error);
  printf("vfs-cdrom: %u checks, %u failures\n", checks, failures);
  return failures ? 1 : 0;
}
