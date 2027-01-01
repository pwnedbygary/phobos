//The PlayStation GPU's golden parity harness: the core's own GPU objects (phobos_core's objects; CMakeLists.txt's
//target ps1-gpu, which ctest runs), driven through their real paths with deterministic data. Each section folds the
//state it produces - full 1 MiB VRAM FNV-1a hashes, GPUREAD words, GPUSTAT and io.pcounter checkpoints, full raw
//frame-buffer hashes - into named golden hashes captured from the unmodified baseline. A --dump argument prints the
//hashes instead of checking them, for capturing a new baseline. No private paths or host state are used.
#include <ps1/ps1.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ares {
  //what the runner (android/app/src/main/cpp/PhobosRunner.cpp) gives the core, without the runner: a no-op platform
  //that keeps no frames and hands out no files.
  struct Ps1GpuTestPlatform : Platform {
    auto pak(Node::Object) -> std::shared_ptr<vfs::directory> override { return {}; }
  };
  static Ps1GpuTestPlatform testPlatform;
  Platform* platform = &testPlatform;
}

using namespace ares::PlayStation;

namespace {

u32 checks = 0;
u32 failures = 0;
bool dumpMode = false;
bool vulkanMode = false;

#define CHECK(condition, ...) do { \
  checks++; \
  if(!(condition)) { \
    failures++; \
    std::printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
    std::printf(__VA_ARGS__); \
    std::printf("\n"); \
  } \
} while(0)

u64 fnvBytes(const void* data, size_t size, u64 hash = 1469598103934665603ull) {
  auto bytes = (const u8*)data;
  for(size_t index = 0; index < size; index++) {
    hash ^= bytes[index];
    hash *= 1099511628211ull;
  }
  return hash;
}

u64 fnvVram() {
  gpu.vramSyncToHostIfDirty();
  return fnvBytes(gpu.vram.data, gpu.vram.size);
}

u64 fnvFrame(bool back = false) {
  auto pixels = gpu.screen->pixels(back ? 1 : 0);
  return fnvBytes(pixels.data(), pixels.size() * sizeof(u32));
}

struct Digest {
  u64 value = 1469598103934665603ull;

  auto addByte(u8 data) -> void {
    value ^= data;
    value *= 1099511628211ull;
  }
  auto addU64(u64 data) -> void {
    for(u32 index = 0; index < 8; index++) addByte(u8(data >> (index * 8)));
  }
  auto addU32(u32 data) -> void { addU64(data); }
  auto addBool(bool data) -> void { addByte(data ? 1 : 0); }
  auto addVram() -> void { addU64(fnvVram()); }
  auto addFrame(bool back = false) -> void { addU64(fnvFrame(back)); }
};

struct GoldenEntry {
  const char* name;
  u64 hash;
};

//Captured from the unmodified baseline (the first run of this harness on master, before the Tier 1a changes).
const GoldenEntry goldenEntries[] = {
    {"upload.normal.vram", 0xd10ad8e3711393ebull},
    {"upload.odd.vram", 0xe523b85368888a96ull},
    {"upload.partial.vram", 0x3266fef1e5ba38f1ull},
    {"upload.partial2.vram", 0x441710596d794a1aull},
    {"upload.mask.vram", 0x8b85e3bc71c8fdf3ull},
    {"upload.trace", 0x1eb44ecfe6de7c45ull},
    {"copy.normal.vram", 0x5d61bb37d2867fcbull},
    {"copy.overlap.vram", 0xa13c122feaa2baa3ull},
    {"copy.overlap2.vram", 0xc45a35f966d5879bull},
    {"copy.mask.vram", 0xe978a1e8866c6043ull},
    {"copy.trace", 0x2a941c251e0a81bfull},
    {"read.normal.trace", 0x103be8fd8348594aull},
    {"read.odd.trace", 0x50df096aeab0885eull},
    {"read.latch.trace", 0x83ae650dfce13edeull},
    {"read.fifo.trace", 0x0e38181948c17316ull},
    {"fill.normal.vram", 0x114a977fda73fb83ull},
    {"fill.wrap.vram", 0x10d871937cbfbc03ull},
    {"fill.width1024.vram", 0x6930751a23260383ull},
    {"fill.vertical.vram", 0xf8e7baec03350383ull},
    {"fill.interlaced.vram", 0x722c2c58f0cc8b43ull},
    {"fill.equivalence.normal", 0x393c5573f49d8836ull},
    {"fill.equivalence.restricted", 0x540c482f8c7bf775ull},
    {"fill.trace", 0x74c8253fb3808eb7ull},
    {"primitives.matrix.trace", 0xf7ee17f0bd4bf733ull},
    {"primitives.matrix.vram", 0x3018edd38320aac1ull},
    {"primitives.lines.trace", 0x9abb8f080f3e7c3cull},
    {"primitives.lines.vram", 0x458475e06ff23c61ull},
    {"primitives.rects.trace", 0x678a9ea0d473163full},
    {"primitives.rects.vram", 0x9367d0acd4e85768ull},
    {"primitives.texture.trace", 0x88f4042b7e27dfd9ull},
    {"primitives.texture.vram", 0x1afe9ef64367f2a3ull},
    {"primitives.dither.trace", 0x5491bd84512e398full},
    {"primitives.mask.trace", 0x9980b61712240a0bull},
    {"primitives.mask.vram", 0x10a84d4720832dcdull},
    {"primitives.clip.trace", 0x19fee351d6cbbf02ull},
    {"primitives.clip.vram", 0xbc3e0bdbe888b6ceull},
    {"primitives.degenerate.vram", 0x57faad67e45d0383ull},
    {"primitives.winding.vram", 0x8a79fdfff108e24bull},
    {"primitives.degenerate.trace", 0x7d61a34a16f2d373ull},
    {"primitives.renderToTexture.trace", 0x6d04a2f609d46049ull},
    {"primitives.renderToTexture.vram", 0xd6f21845ee17779dull},
    {"scanout.compact.trace", 0x479068ab8428750full},
    {"scanout.depth24.trace", 0xdbd2c28f50434b0cull},
    {"scanout.disabled.trace", 0x919492b5a34aff11ull},
    {"scanout.interlace.trace", 0x149a56db89a803bfull},
    {"scanout.expandMixed.trace", 0xa77b12ed62be9513ull},
    {"scanout.expandInterlace.trace", 0x9b55e5483d942c83ull},
    {"scanout.accurate15.trace", 0xc47dc085614923a3ull},
    {"scanout.accurate24.trace", 0xeccbd4f6db07d923ull},
    {"scanout.accurate15.fill", 0xd1608bdd90edffabull},
    {"scanout.accurate24.fill", 0x81177eb877681d8bull},
    {"scanout.queue.trace", 0x6e7eceec82da648dull},
    {"savestate.fill.frame", 0x098b814ff5cd6d73ull},
    {"savestate.fill.vram", 0xe51aa92913efa794ull},
    {"savestate.fill.scalars", 0x0c0b2bb4ef61ee96ull},
    {"savestate.upload.frame", 0x098b814ff5cd6d73ull},
    {"savestate.upload.vram", 0xf5c024241e64d930ull},
    {"savestate.upload.scalars", 0x245671ebd1eb5e2eull},
    {"savestate.trace", 0x928195c18346a8fdull},
    {"stress.frameA", 0x137f284f832d90acull},
    {"stress.frameB", 0x75c6e0e72e811834ull},
    {"stress.vram", 0xbea5f36a610e70dbull},
    {"stress.trace", 0xee1869bc69e961d2ull},
};

auto record(const char* name, u64 hash) -> void {
  checks++;
  //The 63 golden hashes are the Software (exact) reference. In the hardware Vulkan mode the renderer
  //intentionally uses analytical GPU timing and live hardware render-to-texture semantics, so the
  //hardware suite below checks Vulkan parity and hardware-specific behaviour directly instead.
  if(vulkanMode) return;
  if(dumpMode) {
    std::printf("    {\"%s\", 0x%016llxull},\n", name, (unsigned long long)hash);
    return;
  }
  for(auto& entry : goldenEntries) {
    if(entry.name && !std::strcmp(entry.name, name)) {
      if(entry.hash == hash) return;
      failures++;
      std::printf("  FAIL golden %s: actual=0x%016llx expected=0x%016llx\n",
        name, (unsigned long long)hash, (unsigned long long)entry.hash);
      return;
    }
  }
  failures++;
  std::printf("  FAIL golden %s: 0x%016llx missing from table\n", name, (unsigned long long)hash);
}

//Host VRAM accesses go through renderer-aware sync: before a direct CPU write block, GPU work is drained and its
//VRAM read back (so CPU writes don't race/lose GPU pixels); after writing, the rows are marked for upload.
auto hostVramBeginWrite() -> void { gpu.vramHostPrepareWrite(); }
auto hostVramEndWrite() -> void { gpu.vramHostModified(); }
auto syncVramForRead() -> void { gpu.vramSyncToHostIfDirty(); }

auto clearVram(u16 value = 0) -> void {
  hostVramBeginWrite();
  for(u32 y = 0; y < 512; y++) {
    for(u32 x = 0; x < 1024; x++) gpu.vram2D[y][x] = value;
  }
  hostVramEndWrite();
}

auto setVramPattern() -> void {
  hostVramBeginWrite();
  for(u32 y = 0; y < 512; y++) {
    for(u32 x = 0; x < 1024; x++) {
      u32 v = (x * 0x9e37u + y * 0x85ebu + ((x ^ y) * 0x1f3u)) & 0x7fffu;
      if(((x * 3 + y * 5) % 11) == 0) v |= 0x8000;
      gpu.vram2D[y][x] = u16(v);
    }
  }
  hostVramEndWrite();
}

auto clearScreen(u32 value = 0) -> void {
  auto front = gpu.screen->pixels(0);
  auto back = gpu.screen->pixels(1);
  std::fill(front.begin(), front.end(), value);
  std::fill(back.begin(), back.end(), value);
}

auto xyWord(s32 x, s32 y) -> u32 {
  return (u32(u16(x)) & 0xffff) | (u32(u16(y)) << 16);
}

auto colorWord(u32 r, u32 g, u32 b) -> u32 {
  return (r & 0xff) | ((g & 0xff) << 8) | ((b & 0xff) << 16);
}

auto texWord(u32 u, u32 v, u32 paletteX = 0, u32 paletteY = 0) -> u32 {
  return (u & 0xff) | ((v & 0xff) << 8) | ((paletteX & 0x3f) << 16) | ((paletteY & 0x1ff) << 22);
}

auto pageBits(u32 pageX, u32 pageY, u32 semi, u32 depth) -> u32 {
  return ((pageX & 15) << 16) | ((pageY & 1) << 20) | ((semi & 3) << 21) | ((depth & 3) << 23);
}

auto pageWord(u32 u, u32 v, u32 pageX, u32 pageY, u32 semi, u32 depth) -> u32 {
  return (u & 0xff) | ((v & 0xff) << 8) | pageBits(pageX, pageY, semi, depth);
}

//A deterministic GPU power-on: the core's own power(), with the GPU's libco thread left on the scheduler's list cleared
//(the harness steps GPU::step itself), safe hblank timing for those direct steps, and the renderer's un-serialized
//timing counters reset so a section's goldens do not depend on sections before it.
auto resetGpu(bool pixelAccuracy = false) -> void {
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  gpu.pixelAccuracySetting->setValue(pixelAccuracy);
  gpu.power(true);
  ares::scheduler.reset();
  ares::scheduler.setSynchronize(true);
  gpu.renderer.textureCycles = 0;
  gpu.renderer.textureBlendPixels = 0;
  gpu.io.hcounter = 0;
  gpu.io.hblankClock = ~0u;
  gpu.io.hblankFired = true;
  gpu.io.lineClocks = 3413;
  gpu.io.pcounter = 0;
  clearVram(0);
  clearScreen(0);
}

//Drains all queued GP0 work and pending timing through the GPU's own GPU::step, returning the emulated GPU clocks
//stepped. Avoids scanout lines: hblankClock is set high and hblankFired true by resetGpu().
auto pumpIdle(u64* clocksStepped = nullptr) -> void {
  u64 stepped = 0;
  for(u32 guard = 0; guard < 4000000; guard++) {
    if(gpu.io.mode != GPU::Mode::Normal) break;
    if(gpu.io.pcounter > 0) {
      u32 clocks = (u32)gpu.io.pcounter;
      gpu.step(clocks);
      stepped += clocks;
      continue;
    }
    if(gpu.pendingTextureTiming) {
      gpu.finishPendingRender();
      if(gpu.io.pcounter > 0) continue;
    }
    if(gpu.fill.active && gpu.fill.elapsed < gpu.fill.clocks) {
      u32 clocks = gpu.fill.clocks - gpu.fill.elapsed;
      gpu.step(clocks);
      stepped += clocks;
      continue;
    }
    if(!gpu.drawBusy() && (gpu.latch.ready || !gpu.fifo.empty())) {
      gpu.step(1);
      stepped += 1;
      continue;
    }
    if(gpu.ingress.length != 0 || gpu.latch.length != 0) break;
    break;
  }
  gpu.renderer.synchronize();
  if(clocksStepped) *clocksStepped = stepped;
}

struct CommandResult {
  u32 immediatePcounter = 0;
  u32 immediateGpustat = 0;
  bool pendingTexture = false;
  u32 finalPcounter = 0;
  u32 finalGpustat = 0;
  u32 textureCycles = 0;
  u32 textureBlendPixels = 0;
  u64 clocksStepped = 0;
};

auto submitWords(const std::vector<u32>& words) -> CommandResult {
  pumpIdle();
  for(u32 word : words) gpu.writeGP0(word);
  CommandResult result;
  result.immediatePcounter = (u32)gpu.io.pcounter;
  result.immediateGpustat = gpu.readGP1();
  result.pendingTexture = gpu.pendingTextureTiming;
  pumpIdle(&result.clocksStepped);
  result.finalPcounter = (u32)gpu.io.pcounter;
  result.finalGpustat = gpu.readGP1();
  result.textureCycles = gpu.renderer.textureCycles;
  result.textureBlendPixels = gpu.renderer.textureBlendPixels;
  return result;
}

auto submitInitializer(std::initializer_list<u32> words) -> CommandResult {
  return submitWords(std::vector<u32>(words));
}

auto writeGP1(u32 value) -> void {
  gpu.writeGP1(value);
}

auto setMaskBits(bool force, bool check) -> void {
  gpu.writeGP0(0xe6000000u | (force ? 1u : 0u) | (check ? 2u : 0u));
}

auto setDrawMode(u32 semi, u32 depth, bool dither, bool drawToDisplay = false,
                 bool flipX = false, bool flipY = false, u32 pageX = 0, u32 pageY = 0) -> void {
  u32 value = 0xe1000000u
    | (pageX & 15)
    | ((pageY & 1) << 4)
    | ((semi & 3) << 5)
    | ((depth & 3) << 7)
    | ((dither ? 1u : 0u) << 9)
    | ((drawToDisplay ? 1u : 0u) << 10)
    | ((flipX ? 1u : 0u) << 12)
    | ((flipY ? 1u : 0u) << 13);
  gpu.writeGP0(value);
  pumpIdle();
}

auto setTextureWindow(u32 maskX, u32 maskY, u32 offsetX, u32 offsetY) -> void {
  u32 value = 0xe2000000u
    | ((maskX & 0x1f) << 0)
    | ((maskY & 0x1f) << 5)
    | ((offsetX & 0x1f) << 10)
    | ((offsetY & 0x1f) << 15);
  gpu.writeGP0(value);
  pumpIdle();
}

auto setDrawArea(u32 x1, u32 y1, u32 x2, u32 y2) -> void {
  gpu.writeGP0(0xe3000000u | ((x1 & 0x3ff) << 0) | ((y1 & 0x3ff) << 10));
  gpu.writeGP0(0xe4000000u | ((x2 & 0x3ff) << 0) | ((y2 & 0x3ff) << 10));
  pumpIdle();
}

auto setDrawOffset(s32 x, s32 y) -> void {
  gpu.writeGP0(0xe5000000u | (u32(x) & 0x7ff) | ((u32(y) & 0x7ff) << 11));
  pumpIdle();
}

auto setDisplayMode(u32 horizontalResolution, bool verticalResolution, bool videoMode,
                    bool colorDepth, bool interlace, bool reverse = false) -> void {
  u32 data = (horizontalResolution & 3)
    | ((verticalResolution ? 1u : 0u) << 2)
    | ((videoMode ? 1u : 0u) << 3)
    | ((colorDepth ? 1u : 0u) << 4)
    | ((interlace ? 1u : 0u) << 5)
    | ((horizontalResolution & 4) ? (1u << 6) : 0u)
    | ((reverse ? 1u : 0u) << 7);
  writeGP1(0x08000000u | data);
  while(gpu.io.dividerClocks) gpu.advanceDivider();
}

//CPU-to-VRAM upload through GP0(a0), flattening the pixel list row-major the way the command consumes 32-bit words.
auto upload(u32 x, u32 y, u32 width, u32 height, const std::vector<u16>& pixels) -> void {
  CHECK(gpu.io.mode == GPU::Mode::Normal, "upload starts in normal mode");
  gpu.writeGP0(0xa0000000u);
  gpu.writeGP0(u32(x) | (u32(y) << 16));
  gpu.writeGP0((u32(width) & 0xffff) | ((u32(height) & 0xffff) << 16));
  for(size_t index = 0; index < pixels.size(); index += 2) {
    u32 low = pixels[index];
    u32 high = index + 1 < pixels.size() ? pixels[index + 1] : 0;
    gpu.writeGP0(low | (high << 16));
  }
  pumpIdle();
  CHECK(gpu.io.mode == GPU::Mode::Normal, "upload returns to normal mode");
}

auto readVramPixel(u32 x, u32 y) -> u16 {
  syncVramForRead();
  return gpu.vram2D[y & 511][x & 1023];
}

//---------------------------------------------------------------------------------------------------------------
//CPU to VRAM (GP0(a0))

auto testUpload() -> void {
  resetGpu();
  Digest trace;

  //normal even-width upload
  clearVram(0x1111);
  setMaskBits(false, false);
  std::vector<u16> normal;
  for(u32 index = 0; index < 8 * 3; index++) normal.push_back(u16(0x2000 + index * 3));
  upload(10, 5, 8, 3, normal);
  for(u32 y = 0; y < 3; y++) {
    for(u32 x = 0; x < 8; x++) {
      CHECK(readVramPixel(10 + x, 5 + y) == normal[y * 8 + x], "upload normal pixel (%u,%u)", x, y);
    }
  }
  CHECK(readVramPixel(9, 5) == 0x1111, "upload normal leaves left neighbor");
  CHECK(readVramPixel(18, 5) == 0x1111, "upload normal leaves right neighbor");
  record("upload.normal.vram", fnvVram());
  trace.addVram();
  trace.addU32((u32)gpu.io.pcounter);
  trace.addU32(gpu.readGP1());

  //odd width upload across rows, observing pendingHalf in progress
  resetGpu();
  clearVram(0x2222);
  std::vector<u16> odd;
  for(u32 index = 0; index < 5 * 2; index++) odd.push_back(u16(0x3000 + index));
  gpu.writeGP0(0xa0000000u);
  gpu.writeGP0(u32(4) | (u32(9) << 16));
  gpu.writeGP0(u32(5) | (u32(2) << 16));
  //first word: two pixels of row zero
  gpu.writeGP0(odd[0] | (u32(odd[1]) << 16));
  CHECK(gpu.io.copy.px == 2 && !gpu.io.copy.pendingHalf, "odd upload word 0 advances px to 2");
  gpu.writeGP0(odd[2] | (u32(odd[3]) << 16));
  CHECK(gpu.io.copy.px == 4 && !gpu.io.copy.pendingHalf, "odd upload word 1 advances px to 4");
  //third word: low half finishes row zero, high half becomes pendingHalf of row one
  gpu.writeGP0(odd[4] | (u32(odd[5]) << 16));
  CHECK(gpu.io.copy.px == 1 && gpu.io.copy.pendingHalf, "odd upload word 2 leaves pendingHalf on row one");
  CHECK(gpu.io.copy.py == 1, "odd upload word 2 finished row zero");
  for(u32 x = 0; x < 5; x++) CHECK(readVramPixel(4 + x, 9) == odd[x], "odd upload row zero pixel %u", x);
  CHECK(readVramPixel(4, 10) == 0x2222, "odd upload pendingHalf not flushed early");
  //finish row one
  gpu.writeGP0(odd[6] | (u32(odd[7]) << 16));
  CHECK(gpu.io.copy.px == 3 && !gpu.io.copy.pendingHalf, "odd upload word 3 advances row one");
  gpu.writeGP0(odd[8] | (u32(odd[9]) << 16));
  CHECK(gpu.io.mode == GPU::Mode::Normal, "odd upload completes");
  for(u32 y = 0; y < 2; y++) {
    for(u32 x = 0; x < 5; x++) {
      CHECK(readVramPixel(4 + x, 9 + y) == odd[y * 5 + x], "odd upload pixel (%u,%u)", x, y);
    }
  }
  pumpIdle();
  record("upload.odd.vram", fnvVram());
  trace.addVram();

  //GP1(01) partial row abort with pendingHalf: the partial next row's pending half must not be flushed
  resetGpu();
  clearVram(0x3333);
  gpu.writeGP0(0xa0000000u);
  gpu.writeGP0(u32(2) | (u32(6) << 16));
  gpu.writeGP0(u32(5) | (u32(2) << 16));
  for(u32 word = 0; word < 3; word++) {
    u16 low = u16(0x4000 + word * 2), high = u16(0x4001 + word * 2);
    gpu.writeGP0(low | (u32(high) << 16));
  }
  CHECK(gpu.io.copy.pendingHalf && gpu.io.copy.px == 1 && gpu.io.copy.py == 1, "partial upload pendingHalf state");
  writeGP1(0x01000000u);
  CHECK(gpu.io.mode == GPU::Mode::Normal, "GP1(01) cancels partial upload");
  CHECK(gpu.io.copy.px == 0 && gpu.io.copy.py == 0 && !gpu.io.copy.pendingHalf, "GP1(01) resets copy cursor");
  for(u32 x = 0; x < 5; x++) CHECK(readVramPixel(2 + x, 6) == u16(0x4000 + x), "partial abort row zero pixel %u", x);
  CHECK(readVramPixel(2, 7) == 0x3333, "partial abort pendingHalf pixel not written");
  record("upload.partial.vram", fnvVram());
  trace.addVram();

  //GP1(01) partial row abort without pendingHalf: the completed-but-unflushed pixels are flushed
  resetGpu();
  clearVram(0x3434);
  gpu.writeGP0(0xa0000000u);
  gpu.writeGP0(u32(7) | (u32(3) << 16));
  gpu.writeGP0(u32(4) | (u32(2) << 16));
  gpu.writeGP0(u32(0x5000) | (u32(0x5001) << 16));
  CHECK(gpu.io.copy.px == 2 && !gpu.io.copy.pendingHalf, "partial upload without half state");
  writeGP1(0x01000000u);
  CHECK(readVramPixel(7, 3) == 0x5000 && readVramPixel(8, 3) == 0x5001, "partial abort flushes completed pixels");
  CHECK(readVramPixel(9, 3) == 0x3434 && readVramPixel(10, 3) == 0x3434, "partial abort leaves rest of row");
  CHECK(readVramPixel(7, 4) == 0x3434, "partial abort leaves next row");
  record("upload.partial2.vram", fnvVram());

  //force/check mask bits on upload
  resetGpu();
  clearVram(0x6666);
  hostVramBeginWrite();
  gpu.vram2D[21][11] = 0x8123; //check bit set: protected
  gpu.vram2D[21][12] = 0x0456; //check bit clear: overwritten with force bit
  gpu.vram2D[21][13] = 0x8678; //protected
  gpu.vram2D[21][14] = 0x09ab; //overwritten
  hostVramEndWrite();
  setMaskBits(true, true);
  std::vector<u16> masked = {0x1001, 0x2002, 0x3003, 0x4004};
  upload(11, 21, 4, 1, masked);
  CHECK(readVramPixel(11, 21) == 0x8123, "upload check mask preserves bit-15 pixel");
  CHECK(readVramPixel(12, 21) == (0xa002 | 0x8000), "upload force mask sets bit 15");
  CHECK(readVramPixel(13, 21) == 0x8678, "upload check mask preserves second pixel");
  CHECK(readVramPixel(14, 21) == (0xc004 | 0x8000), "upload force mask sets bit 15 second");
  setMaskBits(false, false);
  pumpIdle();
  record("upload.mask.vram", fnvVram());
  trace.addVram();
  trace.addU32(gpu.readGP1());
  trace.addU32((u32)gpu.io.pcounter);
  record("upload.trace", trace.value);
}

//---------------------------------------------------------------------------------------------------------------
//VRAM to VRAM copy (GP0(80))

auto testVramCopy() -> void {
  resetGpu();
  Digest trace;
  setMaskBits(false, false);

  //non-overlapping copy, odd width
  clearVram(0x7777);
  setVramPattern();
  //save source region
  std::vector<u16> source;
  for(u32 y = 0; y < 4; y++)
    for(u32 x = 0; x < 13; x++) source.push_back(readVramPixel(5 + x, 5 + y));
  auto result = submitInitializer({
    0x80000000u,
    xyWord(5, 5),
    xyWord(40, 20),
    u32(13) | (u32(4) << 16),
  });
  for(u32 y = 0; y < 4; y++) {
    for(u32 x = 0; x < 13; x++) {
      CHECK(readVramPixel(40 + x, 20 + y) == source[y * 13 + x], "copy pixel (%u,%u)", x, y);
    }
  }
  CHECK(readVramPixel(39, 20) == u16((39 * 0x9e37u + 20 * 0x85ebu + ((39 ^ 20) * 0x1f3u)) & 0x7fffu),
    "copy leaves left neighbor");
  CHECK(result.immediatePcounter > 0 && result.finalPcounter == 0, "copy timing drains");
  trace.addU32(result.immediatePcounter);
  trace.addU32(result.immediateGpustat);
  trace.addU32(result.finalGpustat);
  trace.addVram();
  record("copy.normal.vram", fnvVram());

  //overlapping self-copy within one 128-pixel chunk
  clearVram(0);
  hostVramBeginWrite();
  for(u32 y = 0; y < 8; y++)
    for(u32 x = 0; x < 40; x++) gpu.vram2D[10 + y][10 + x] = u16(0x1000 + y * 64 + x);
  hostVramEndWrite();
  std::vector<u16> snapshot;
  for(u32 y = 0; y < 8; y++)
    for(u32 x = 0; x < 32; x++) snapshot.push_back(readVramPixel(10 + x, 10 + y));
  submitInitializer({
    0x80000000u,
    xyWord(10, 10),
    xyWord(14, 10),
    u32(32) | (u32(8) << 16),
  });
  for(u32 y = 0; y < 8; y++) {
    for(u32 x = 0; x < 32; x++) {
      CHECK(readVramPixel(14 + x, 10 + y) == snapshot[y * 32 + x], "overlap copy pixel (%u,%u)", x, y);
    }
  }
  record("copy.overlap.vram", fnvVram());
  trace.addVram();

  //overlapping self-copy across the 128-pixel chunk boundary and down rows: captures the core's exact read/write order
  clearVram(0);
  setVramPattern();
  submitInitializer({
    0x80000000u,
    xyWord(20, 10),
    xyWord(24, 12),
    u32(130) | (u32(6) << 16),
  });
  record("copy.overlap2.vram", fnvVram());
  trace.addVram();

  //force/check mask bits on copy
  resetGpu();
  clearVram(0);
  hostVramBeginWrite();
  for(u32 x = 0; x < 8; x++) gpu.vram2D[1][x] = u16(0x2000 + x);
  for(u32 x = 0; x < 8; x++) gpu.vram2D[3][x] = (x & 1) ? u16(0x8000 | x) : u16(0x0300 + x);
  hostVramEndWrite();
  setMaskBits(true, true);
  submitInitializer({
    0x80000000u,
    xyWord(0, 1),
    xyWord(0, 3),
    u32(8) | (u32(1) << 16),
  });
  for(u32 x = 0; x < 8; x++) {
    if(x & 1) CHECK(readVramPixel(x, 3) == u16(0x8000 | x), "copy check mask keeps destination %u", x);
    else CHECK(readVramPixel(x, 3) == u16((0x2000 + x) | 0x8000), "copy force mask writes %u", x);
  }
  setMaskBits(false, true);
  hostVramBeginWrite();
  for(u32 x = 0; x < 8; x += 2) gpu.vram2D[3][x] = u16(0x0300 + x); //clear bit 15 on unmasked destinations
  hostVramEndWrite();
  submitInitializer({
    0x80000000u,
    xyWord(0, 1),
    xyWord(0, 3),
    u32(8) | (u32(1) << 16),
  });
  for(u32 x = 0; x < 8; x++) {
    if(x & 1) CHECK(readVramPixel(x, 3) == u16(0x8000 | x), "copy check only keeps masked %u", x);
    else CHECK(readVramPixel(x, 3) == u16(0x2000 + x), "copy check only clears force bit %u", x);
  }
  setMaskBits(false, false);
  record("copy.mask.vram", fnvVram());
  trace.addVram();
  trace.addU32(gpu.readGP1());
  record("copy.trace", trace.value);
}

//---------------------------------------------------------------------------------------------------------------
//VRAM to CPU read (GP0(c0))

auto testVramRead() -> void {
  resetGpu();
  Digest trace;
  clearScreen(0);

  //normal read, latch behavior and GPUSTAT bits
  clearVram(0x1357);
  hostVramBeginWrite();
  for(u32 y = 0; y < 2; y++)
    for(u32 x = 0; x < 4; x++) gpu.vram2D[20 + y][10 + x] = u16(0x5000 + y * 16 + x);
  hostVramEndWrite();
  submitInitializer({
    0xc0000000u,
    xyWord(10, 20),
    u32(4) | (u32(2) << 16),
  });
  CHECK(gpu.io.mode == GPU::Mode::CopyFromVRAM, "read command enters CopyFromVRAM");
  u32 startStat = gpu.readGP1();
  CHECK((startStat >> 27) & 1, "GPUSTAT read-ready set");
  u32 words[4];
  for(u32 index = 0; index < 4; index++) {
    words[index] = gpu.readGP0();
    trace.addU32(words[index]);
    trace.addU32(gpu.readGP1());
  }
  CHECK(words[0] == (0x5000u | (0x5001u << 16)), "read word 0 packed pixels");
  CHECK(words[1] == (0x5002u | (0x5003u << 16)), "read word 1 packed pixels");
  CHECK(words[2] == (0x5010u | (0x5011u << 16)), "read word 2 packed pixels");
  CHECK(words[3] == (0x5012u | (0x5013u << 16)), "read word 3 packed pixels");
  CHECK(gpu.io.mode == GPU::Mode::Normal, "read transfer returns to normal mode");
  u32 latched = gpu.readGP0();
  CHECK(latched == words[0], "read latch keeps first read word");
  trace.addU32(latched);
  trace.addU32(gpu.readGP1());
  record("read.normal.trace", trace.value);

  //odd width: the last line's extra pixel is read from the following VRAM coordinate
  resetGpu();
  Digest oddTrace;
  clearVram(0);
  hostVramBeginWrite();
  for(u32 x = 0; x < 8; x++) gpu.vram2D[7][3 + x] = u16(0x6000 + x);
  hostVramEndWrite();
  submitInitializer({
    0xc0000000u,
    xyWord(3, 7),
    u32(3) | (u32(1) << 16),
  });
  u32 odd0 = gpu.readGP0();
  u32 odd1 = gpu.readGP0();
  CHECK(odd0 == (0x6000u | (0x6001u << 16)), "odd read word 0");
  CHECK(odd1 == (0x6002u | (0x6003u << 16)), "odd read word 1 includes extra pixel");
  CHECK(gpu.io.mode == GPU::Mode::Normal, "odd read completes");
  oddTrace.addU32(odd0);
  oddTrace.addU32(odd1);
  oddTrace.addU32(gpu.readGP0());
  oddTrace.addU32(gpu.readGP1());
  record("read.odd.trace", oddTrace.value);

  //read latch: two words, then GPUREAD keeps returning the first latched word
  resetGpu();
  Digest latchTrace;
  clearVram(0);
  hostVramBeginWrite();
  for(u32 x = 0; x < 4; x++) gpu.vram2D[5][5 + x] = u16(0x7000 + x);
  hostVramEndWrite();
  submitInitializer({
    0xc0000000u,
    xyWord(5, 5),
    u32(4) | (u32(1) << 16),
  });
  u32 latch0 = gpu.readGP0();
  u32 latch1 = gpu.readGP0();
  u32 latch2 = gpu.readGP0();
  CHECK(latch0 == (0x7000u | (0x7001u << 16)), "latch first word");
  CHECK(latch1 == (0x7002u | (0x7003u << 16)), "latch second word");
  CHECK(latch2 == latch0, "latch repeats first word");
  latchTrace.addU32(latch0);
  latchTrace.addU32(latch1);
  latchTrace.addU32(latch2);
  latchTrace.addU32(gpu.readGP1());
  record("read.latch.trace", latchTrace.value);

  //commands written while CopyFromVRAM are held in readTransferFifo and run once the read completes
  resetGpu();
  Digest fifoTrace;
  clearVram(0);
  hostVramBeginWrite();
  for(u32 x = 0; x < 4; x++) gpu.vram2D[2][2 + x] = u16(0x7400 + x);
  for(u32 x = 0; x < 4; x++) gpu.vram2D[9][9 + x] = u16(0x7800 + x);
  hostVramEndWrite();
  submitInitializer({
    0xc0000000u,
    xyWord(2, 2),
    u32(2) | (u32(1) << 16),
  });
  CHECK(gpu.io.mode == GPU::Mode::CopyFromVRAM, "fifo test read active");
  //queue another read command while the first transfer is still reading
  gpu.writeGP0(0xc0000000u);
  gpu.writeGP0(xyWord(9, 9));
  gpu.writeGP0(u32(4) | (u32(1) << 16));
  CHECK(gpu.io.readTransferFifoLength == 3, "transfer fifo held three words");
  u32 first = gpu.readGP0();
  CHECK(first == (0x7400u | (0x7401u << 16)), "fifo test first transfer word");
  CHECK(gpu.io.mode == GPU::Mode::CopyFromVRAM, "queued read started after first completed");
  u32 second0 = gpu.readGP0();
  u32 second1 = gpu.readGP0();
  CHECK(second0 == (0x7800u | (0x7801u << 16)), "fifo queued read word 0");
  CHECK(second1 == (0x7802u | (0x7803u << 16)), "fifo queued read word 1");
  CHECK(gpu.io.mode == GPU::Mode::Normal, "fifo queued read completed");
  fifoTrace.addU32(first);
  fifoTrace.addU32(second0);
  fifoTrace.addU32(second1);
  fifoTrace.addU32(gpu.readGP1());
  record("read.fifo.trace", fifoTrace.value);
}

//---------------------------------------------------------------------------------------------------------------
//VRAM fill (GP0(02))

auto testFillEquivalenceCase(u32 widthBits, u32 height, bool restricted, u32 vcounter = 0) -> u64 {
  resetGpu();
  clearVram(0x5a5a);
  setMaskBits(false, false);
  if(restricted) {
    setDisplayMode(0, true, false, false, true);
    gpu.io.vcounter = vcounter;
    gpu.io.drawToDisplay = 0;
    gpu.io.displayStartY = 0;
  }
  //schedule the fill through GP0(02): words 0..2 execute synchronously when idle, setting fill state + pcounter
  u32 x = 1008;
  u32 y = 500;
  u32 color = 0x02000000u | colorWord(0xf8, 0x40, 0x80);
  gpu.writeGP0(color);
  gpu.writeGP0(u32(x) | (u32(y) << 16));
  gpu.writeGP0(u32(widthBits) | (u32(height) << 16));
  GPU::FillState saved = gpu.fill;
  CHECK(saved.active, "fill scheduled");
  CHECK(saved.width == 96, "fill width rounded: %u", (u32)saved.width);
  CHECK(saved.restricted == restricted, "fill restricted matches mode");
  std::vector<u8> initialVram(gpu.vram.data, gpu.vram.data + gpu.vram.size);

  u32 clocks = saved.clocks;
  CHECK(clocks > 0, "fill clocks nonzero");

  //checkpoint schedule shared by both runs: chunk boundaries accumulate to fill.clocks
  std::vector<u32> checkpoints;
  u32 accumulated = 0;
  const u32 chunks[] = {1u, 2u, 5u, 17u, 64u, 193u, 509u};
  for(u32 chunk : chunks) {
    if(accumulated >= clocks) break;
    u32 step = std::min(chunk, clocks - accumulated);
    accumulated += step;
    checkpoints.push_back(accumulated);
  }
  while(accumulated < clocks) {
    u32 remaining = clocks - accumulated;
    u32 step = std::max<u32>(1u, std::min<u32>(remaining, clocks / 7 + 1));
    accumulated += step;
    checkpoints.push_back(accumulated);
    if(checkpoints.size() > 64) { checkpoints.push_back(clocks); break; }
  }
  if(checkpoints.empty() || checkpoints.back() != clocks) checkpoints.push_back(clocks);

  struct CheckpointState {
    u32 elapsed;
    u32 written;
    u64 vramHash;
    bool active;
  };
  std::vector<CheckpointState> reference;

  //run A: one clock at a time to every checkpoint
  std::memcpy(gpu.vram.data, initialVram.data(), gpu.vram.size);
  gpu.fill = saved;
  gpu.fill.active = true;
  u32 previous = 0;
  for(u32 target : checkpoints) {
    while(gpu.fill.elapsed < target) {
      u32 step = std::min<u32>(1u, target - gpu.fill.elapsed);
      gpu.stepFill(step);
    }
    CHECK(gpu.fill.elapsed == target, "step-by-step fill elapsed %u at checkpoint %u", (u32)gpu.fill.elapsed, target);
    u64 expectedTarget = (u64)saved.width * saved.height * target / clocks;
    CHECK(gpu.fill.written == expectedTarget, "fill written formula at %u: %u != %llu",
      target, (u32)gpu.fill.written, (unsigned long long)expectedTarget);
    reference.push_back({(u32)gpu.fill.elapsed, (u32)gpu.fill.written, fnvVram(), gpu.fill.active});
    previous = target;
  }
  (void)previous;
  CHECK(!gpu.fill.active && gpu.fill.elapsed == clocks, "step-by-step fill completes");

  //run B: chunked, landing exactly on each checkpoint
  std::memcpy(gpu.vram.data, initialVram.data(), gpu.vram.size);
  gpu.fill = saved;
  gpu.fill.active = true;
  u32 last = 0;
  Digest digest;
  for(size_t index = 0; index < checkpoints.size(); index++) {
    u32 target = checkpoints[index];
    gpu.stepFill(target - last);
    last = target;
    const auto& want = reference[index];
    CHECK(gpu.fill.elapsed == want.elapsed, "chunked fill elapsed at checkpoint %u", target);
    CHECK(gpu.fill.written == want.written, "chunked fill written at checkpoint %u", target);
    u64 hash = fnvVram();
    CHECK(hash == want.vramHash, "chunked fill VRAM hash at checkpoint %u", target);
    digest.addU32((u32)gpu.fill.elapsed);
    digest.addU32((u32)gpu.fill.written);
    digest.addU64(hash);
    digest.addBool(gpu.fill.active);
  }
  CHECK(!gpu.fill.active && gpu.fill.elapsed == clocks, "chunked fill completes");
  CHECK(gpu.fill.written == (u64)saved.width * saved.height, "chunked fill writes all pixels");
  digest.addU32(clocks);
  return digest.value;
}

auto testFill() -> void {
  resetGpu();
  Digest trace;

  //normal fill and horizontal/vertical wrapping through GP0(02)
  clearVram(0x2222);
  setMaskBits(false, false);
  submitInitializer({
    0x02000000u | colorWord(0xf8, 0x40, 0x80),
    xyWord(16, 10),
    u32(32) | (u32(4) << 16),
  });
  u16 expectedColor = u16(((0xf8 >> 3) << 0) | ((0x40 >> 3) << 5) | ((0x80 >> 3) << 10));
  for(u32 y = 0; y < 4; y++) {
    for(u32 x = 0; x < 32; x++) {
      CHECK(readVramPixel(16 + x, 10 + y) == expectedColor, "fill normal pixel (%u,%u)", x, y);
    }
  }
  CHECK(readVramPixel(15, 10) == 0x2222, "fill normal leaves left");
  CHECK(readVramPixel(48, 10) == 0x2222, "fill normal leaves right");
  record("fill.normal.vram", fnvVram());
  trace.addVram();

  //horizontal wrap: width 64 starting at x=1008 crosses the 1024-pixel edge
  resetGpu();
  clearVram(0x3333);
  submitInitializer({
    0x02000000u | colorWord(0x20, 0xe0, 0x60),
    xyWord(1008, 40),
    u32(64) | (u32(3) << 16),
  });
  u16 wrapColor = u16(((0x20 >> 3) << 0) | ((0xe0 >> 3) << 5) | ((0x60 >> 3) << 10));
  for(u32 y = 0; y < 3; y++) {
    for(u32 x = 0; x < 64; x++) {
      CHECK(readVramPixel((1008 + x) & 1023, 40 + y) == wrapColor, "fill horizontal wrap (%u,%u)", x, y);
    }
    CHECK(readVramPixel(1007, 40 + y) == 0x3333, "fill horizontal wrap leaves left");
    CHECK(readVramPixel(48, 40 + y) == 0x3333, "fill horizontal wrap leaves after");
  }
  record("fill.wrap.vram", fnvVram());

  //full 1024-pixel width fill wrapping across the edge (width bits 1023 round up to 1024)
  resetGpu();
  clearVram(0x3456);
  submitInitializer({
    0x02000000u | colorWord(0x00, 0x80, 0xf8),
    xyWord(1008, 60),
    u32(1023) | (u32(2) << 16),
  });
  u16 fullColor = u16(((0x00 >> 3) << 0) | ((0x80 >> 3) << 5) | ((0xf8 >> 3) << 10));
  for(u32 y = 0; y < 2; y++) {
    for(u32 x = 0; x < 1024; x++) {
      CHECK(readVramPixel(x, 60 + y) == fullColor, "fill 1024-wide pixel %u", x);
    }
  }
  CHECK(readVramPixel(0, 59) == 0x3456 && readVramPixel(0, 62) == 0x3456, "fill 1024-wide leaves rows");
  record("fill.width1024.vram", fnvVram());

  //vertical wrap: height 32 starting at y=500 crosses the 512-line edge
  resetGpu();
  clearVram(0x4567);
  submitInitializer({
    0x02000000u | colorWord(0xa0, 0x20, 0xc0),
    xyWord(32, 500),
    u32(32) | (u32(32) << 16),
  });
  u16 verticalColor = u16(((0xa0 >> 3) << 0) | ((0x20 >> 3) << 5) | ((0xc0 >> 3) << 10));
  for(u32 y = 0; y < 32; y++) {
    u32 vy = (500 + y) & 511;
    for(u32 x = 0; x < 32; x++) CHECK(readVramPixel(32 + x, vy) == verticalColor, "fill vertical wrap (%u,%u)", x, y);
  }
  CHECK(readVramPixel(32, 499) == 0x4567 && readVramPixel(32, 20) == 0x4567, "fill vertical wrap leaves rows");
  record("fill.vertical.vram", fnvVram());

  //interlaced line restriction: odd/even row parity skip
  resetGpu();
  clearVram(0x5678);
  setDisplayMode(0, true, false, false, true);
  gpu.io.vcounter = 0; //vblank, so displayLineLSB() is displayStartY & 1 == 0
  gpu.io.displayStartY = 0;
  gpu.io.drawToDisplay = 0;
  gpu.writeGP0(0x02000000u | colorWord(0x30, 0xc0, 0x50));
  gpu.writeGP0(xyWord(16, 20));
  gpu.writeGP0(u32(16) | (u32(5) << 16));
  CHECK(gpu.fill.active && gpu.fill.restricted, "interlaced fill is restricted");
  CHECK(gpu.fill.parity == 0, "interlaced fill parity from displayLineLSB");
  pumpIdle();
  u16 interlacedColor = u16(((0x30 >> 3) << 0) | ((0xc0 >> 3) << 5) | ((0x50 >> 3) << 10));
  for(u32 y = 0; y < 5; y++) {
    bool skip = ((20 + y) & 1) == 0;
    for(u32 x = 0; x < 16; x++) {
      u16 want = skip ? 0x5678 : interlacedColor;
      CHECK(readVramPixel(16 + x, 20 + y) == want, "interlaced fill row %u x %u", y, x);
    }
  }
  record("fill.interlaced.vram", fnvVram());
  trace.addVram();

  //step-by-step vs chunked fill equivalence over 1 MiB VRAM, fill.elapsed and fill.written at every checkpoint
  u64 eqNormal = testFillEquivalenceCase(96, 32, false);
  u64 eqRestricted = testFillEquivalenceCase(96, 32, true, 0);
  record("fill.equivalence.normal", eqNormal);
  record("fill.equivalence.restricted", eqRestricted);
  trace.addU64(eqNormal);
  trace.addU64(eqRestricted);
  record("fill.trace", trace.value);
}

auto foldCommand(Digest& digest, const std::vector<u32>& words) -> CommandResult {
  auto result = submitWords(words);
  digest.addU32(result.immediatePcounter);
  digest.addU32(result.immediateGpustat);
  digest.addBool(result.pendingTexture);
  digest.addU32(result.finalPcounter);
  digest.addU32(result.finalGpustat);
  digest.addU32(result.textureCycles);
  digest.addU32(result.textureBlendPixels);
  digest.addU64(result.clocksStepped);
  digest.addVram();
  return result;
}

auto lowUV(u32 u, u32 v) -> u32 {
  return (u & 0xff) | ((v & 0xff) << 8);
}

auto to16Color(u32 r, u32 g, u32 b) -> u16 {
  return u16(((r >> 3) & 31) | (((g >> 3) & 31) << 5) | (((b >> 3) & 31) << 10));
}

auto uploadTextureFixture() -> void {
  std::vector<u16> texture;
  for(u32 y = 0; y < 16; y++) {
    for(u32 x = 0; x < 256; x++) {
      u32 value = (x * 0x35u + y * 0x71u + x * y * 3u) & 0x7fffu;
      if(((x + y) % 7) == 0) value |= 0x8000;
      if((x % 19) == 0 && (y % 5) == 0) value = 0;
      texture.push_back(u16(value));
    }
  }
  upload(0, 0, 256, 16, texture);
  std::vector<u16> cluts;
  for(u32 index = 0; index < 256; index++) {
    u16 value = u16((index * 37u + 0x123u) & 0x7fffu);
    if((index % 4) == 0) value |= 0x8000;
    if((index % 29) == 0) value = 0;
    cluts.push_back(value);
  }
  upload(0, 400, 256, 1, cluts);
}

auto primitiveWords(u32 idx, bool shade, bool textured, bool quad, bool raw, bool alpha, u32 semi, u32 depth) -> std::vector<u32> {
  s32 x0 = 16 + (idx * 17) % 180;
  s32 y0 = 16 + (idx * 29) % 100;
  s32 x1 = x0 + 36 + (idx % 5);
  s32 y1 = y0 + 6 + (idx % 7);
  s32 x2 = x0 + 9 + (idx % 9);
  s32 y2 = y0 + 38 + (idx % 4);
  s32 x3 = x0 + 48 + (idx % 11);
  s32 y3 = y0 + 45 + (idx % 6);
  u32 cmd = 0x20
    | (raw ? 1u : 0u)
    | (alpha ? 2u : 0u)
    | (textured ? 4u : 0u)
    | (quad ? 8u : 0u)
    | (shade ? 0x10u : 0u);
  auto cw = [&](u32 seed) -> u32 {
    return colorWord((0x20 + seed * 37 + idx * 13) & 0xff,
                     (0x30 + seed * 29 + idx * 7) & 0xff,
                     (0x40 + seed * 23 + idx * 5) & 0xff);
  };
  auto uv = [&](u32 seed, u32 uo, u32 vo) -> std::pair<u32, u32> {
    return {(uo + seed * 19 + idx * 3) & 0xff, (vo + seed * 11 + idx * 5) & 0xff};
  };
  std::vector<u32> words;
  if(!textured) {
    if(!shade) {
      words.push_back((cmd << 24) | cw(0));
      words.push_back(xyWord(x0, y0));
      words.push_back(xyWord(x1, y1));
      words.push_back(xyWord(x2, y2));
      if(quad) words.push_back(xyWord(x3, y3));
    } else {
      words.push_back((cmd << 24) | cw(0)); words.push_back(xyWord(x0, y0));
      words.push_back(cw(1)); words.push_back(xyWord(x1, y1));
      words.push_back(cw(2)); words.push_back(xyWord(x2, y2));
      if(quad) { words.push_back(cw(3)); words.push_back(xyWord(x3, y3)); }
    }
  } else {
    auto [u0, v0] = uv(0, 0, 0);
    auto [u1, v1] = uv(1, 1, 2);
    auto [u2, v2] = uv(2, 3, 1);
    auto [u3, v3] = uv(3, 2, 3);
    if(!shade) {
      words.push_back((cmd << 24) | cw(0));
      words.push_back(xyWord(x0, y0)); words.push_back(texWord(u0, v0, 0, 400));
      words.push_back(xyWord(x1, y1)); words.push_back(pageWord(u1, v1, 0, 0, semi, depth));
      words.push_back(xyWord(x2, y2)); words.push_back(lowUV(u2, v2));
      if(quad) { words.push_back(xyWord(x3, y3)); words.push_back(lowUV(u3, v3)); }
    } else {
      words.push_back((cmd << 24) | cw(0)); words.push_back(xyWord(x0, y0)); words.push_back(texWord(u0, v0, 0, 400));
      words.push_back(cw(1)); words.push_back(xyWord(x1, y1)); words.push_back(pageWord(u1, v1, 0, 0, semi, depth));
      words.push_back(cw(2)); words.push_back(xyWord(x2, y2)); words.push_back(lowUV(u2, v2));
      if(quad) { words.push_back(cw(3)); words.push_back(xyWord(x3, y3)); words.push_back(lowUV(u3, v3)); }
    }
  }
  return words;
}

auto testPrimitiveMatrix() -> void {
  resetGpu();
  setVramPattern();
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);

  Digest trace;
  u32 idx = 0;
  for(bool shade : {false, true}) {
    for(bool quad : {false, true}) {
      for(bool alpha : {false, true}) {
        for(u32 semi = 0; semi <= (alpha ? 3u : 0u); semi++) {
          bool dither = (idx & 1) != 0;
          setDrawMode(semi, 0, dither);
          auto words = primitiveWords(idx, shade, false, quad, false, alpha, semi, 0);
          foldCommand(trace, words);
          idx++;
        }
      }
      for(bool raw : {false, true}) {
        for(bool alpha : {false, true}) {
          for(u32 semi = 0; semi <= (alpha ? 3u : 0u); semi++) {
            for(u32 depth = 0; depth < 3; depth++) {
              bool dither = (idx & 1) != 0;
              setDrawMode(semi, depth, dither);
              auto words = primitiveWords(idx, shade, true, quad, raw, alpha, semi, depth);
              foldCommand(trace, words);
              idx++;
            }
          }
        }
      }
    }
  }
  record("primitives.matrix.trace", trace.value);
  record("primitives.matrix.vram", fnvVram());
}

auto testLinesAndPolylines() -> void {
  resetGpu();
  clearVram(0x1111);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  Digest trace;

  //flat opaque horizontal line
  setDrawMode(0, 0, false);
  auto result = foldCommand(trace, {
    0x40000000u | colorWord(0xf8, 0x40, 0x80),
    xyWord(10, 20),
    xyWord(20, 20),
  });
  u16 expected = to16Color(0xf8, 0x40, 0x80);
  for(u32 x = 10; x <= 20; x++) CHECK(readVramPixel(x, 20) == expected, "line horizontal pixel %u", x);
  CHECK(readVramPixel(9, 20) == 0x1111 && readVramPixel(21, 20) == 0x1111, "line horizontal leaves neighbors");
  CHECK(result.immediatePcounter > 0 && result.finalPcounter == 0, "line timing drains");

  //flat opaque vertical line
  foldCommand(trace, {
    0x40000000u | colorWord(0x18, 0xd8, 0x68),
    xyWord(30, 10),
    xyWord(30, 25),
  });
  u16 verticalColor = to16Color(0x18, 0xd8, 0x68);
  for(u32 y = 10; y <= 25; y++) CHECK(readVramPixel(30, y) == verticalColor, "line vertical pixel %u", y);
  CHECK(readVramPixel(30, 9) == 0x1111 && readVramPixel(30, 26) == 0x1111, "line vertical leaves neighbors");

  //diagonal and shallow lines
  foldCommand(trace, {0x40000000u | colorWord(0xc8, 0x28, 0x38), xyWord(40, 10), xyWord(55, 27)});
  foldCommand(trace, {0x40000000u | colorWord(0x38, 0x28, 0xf8), xyWord(60, 40), xyWord(90, 35)});
  foldCommand(trace, {0x40000000u | colorWord(0xf8, 0xd8, 0x18), xyWord(70, 60), xyWord(72, 90)});

  //semi-transparent lines, modes 0..3
  for(u32 semi = 0; semi < 4; semi++) {
    setDrawMode(semi, 0, false);
    foldCommand(trace, {0x42000000u | colorWord(0xa0, 0x60, 0xe0), xyWord(20 + semi * 12, 70), xyWord(70 + semi * 12, 90)});
  }
  //shaded lines, opaque and semi-transparent
  setDrawMode(0, 0, false);
  foldCommand(trace, {
    0x50000000u | colorWord(0xf8, 0x20, 0x20), xyWord(10, 110),
    colorWord(0x20, 0xf8, 0x20), xyWord(120, 125),
  });
  setDrawMode(2, 0, false);
  foldCommand(trace, {
    0x52000000u | colorWord(0x20, 0x20, 0xf8), xyWord(10, 140),
    colorWord(0xf8, 0xf8, 0x20), xyWord(110, 150),
  });
  setDrawMode(0, 0, false);
  foldCommand(trace, {
    0x51000000u | colorWord(0xf8, 0x80, 0x20), xyWord(130, 110),
    colorWord(0x20, 0xf8, 0xf8), xyWord(135, 160),
  });

  //monochrome polyline, opaque and semi-transparent
  setDrawMode(0, 0, false);
  foldCommand(trace, {
    0x48000000u | colorWord(0xf8, 0x40, 0x80),
    xyWord(60, 20), xyWord(75, 25), xyWord(80, 40), xyWord(95, 45), xyWord(110, 30),
    0x50005000u,
  });
  CHECK(readVramPixel(60, 20) == expected, "polyline start point drawn");
  setDrawMode(1, 0, false);
  foldCommand(trace, {
    0x4a000000u | colorWord(0x40, 0xf8, 0x80),
    xyWord(100, 80), xyWord(115, 95), xyWord(130, 80), xyWord(145, 100),
    0x50005000u,
  });

  //shaded polyline, opaque and semi-transparent
  setDrawMode(0, 0, false);
  foldCommand(trace, {
    0x58000000u | colorWord(0xf8, 0x20, 0x20), xyWord(140, 20),
    colorWord(0x20, 0xf8, 0x20), xyWord(155, 30),
    colorWord(0x20, 0x20, 0xf8), xyWord(160, 45),
    colorWord(0xf8, 0xf8, 0x20), xyWord(180, 50),
    0x50005000u,
  });
  setDrawMode(3, 0, false);
  foldCommand(trace, {
    0x5a000000u | colorWord(0xf8, 0x80, 0x20), xyWord(170, 90),
    colorWord(0x20, 0xf8, 0xf8), xyWord(190, 100),
    colorWord(0xf8, 0x20, 0xf8), xyWord(205, 115),
    0x50005000u,
  });

  record("primitives.lines.trace", trace.value);
  record("primitives.lines.vram", fnvVram());
}

auto testRectangles() -> void {
  resetGpu();
  clearVram(0x2020);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  Digest trace;

  //untextured variable, 1x1, 8x8, 16x16
  const u32 monoCommands[4] = {0x60, 0x68, 0x70, 0x78};
  for(u32 index = 0; index < 4; index++) {
    setDrawMode(0, 0, false);
    u32 cmd = monoCommands[index];
    std::vector<u32> words;
    words.push_back((cmd << 24) | colorWord(0xf8, 0x40, 0x80));
    words.push_back(xyWord(20 + index * 40, 30 + index * 12));
    if(cmd == 0x60) words.push_back(u32(24) | (u32(10) << 16));
    foldCommand(trace, words);
  }
  u16 monoExpected = to16Color(0xf8, 0x40, 0x80);
  for(u32 y = 0; y < 10; y++)
    for(u32 x = 0; x < 24; x++) CHECK(readVramPixel(20 + x, 30 + y) == monoExpected, "rectangle mono variable (%u,%u)", x, y);
  CHECK(readVramPixel(19, 30) == 0x2020 && readVramPixel(44, 30) == 0x2020, "rectangle mono variable leaves edges");

  //untextured semi-transparent rectangles, modes 0..3
  for(u32 semi = 0; semi < 4; semi++) {
    setDrawMode(semi, 0, false);
    foldCommand(trace, {
      0x62000000u | colorWord(0x80, 0x40, 0x20),
      xyWord(200 + semi * 20, 30),
      u32(8) | (u32(12) << 16),
    });
    foldCommand(trace, {
      0x7a000000u | colorWord(0x20, 0x80, 0x40),
      xyWord(200 + semi * 20 + 4, 60),
    });
  }

  //textured rectangles for all four sizes, three depths, opaque and semi-transparent
  const u32 texCommands[4] = {0x64, 0x6c, 0x74, 0x7c};
  for(u32 depth = 0; depth < 3; depth++) {
    for(u32 size = 0; size < 4; size++) {
      for(bool alpha : {false, true}) {
        u32 semi = alpha ? (depth + size) % 4 : 0;
        bool dither = ((depth + size) & 1) != 0;
        setDrawMode(semi, depth, dither);
        u32 cmd = texCommands[size] | (alpha ? 2u : 0u);
        std::vector<u32> words;
        words.push_back((cmd << 24) | colorWord(0xc0, 0x80 + depth * 16, 0x40));
        words.push_back(xyWord(40 + size * 40 + depth * 13, 160 + size * 20 + depth * 11));
        words.push_back(texWord((size * 7 + depth * 3) & 0xff, (size * 5 + depth * 9) & 0xff, 0, 400));
        if((cmd & 0x78) == 0x60) words.push_back(u32(20 + size * 4) | (u32(14 + depth * 3) << 16));
        foldCommand(trace, words);
      }
    }
  }

  //textured raw rectangles
  for(u32 depth = 0; depth < 3; depth++) {
    setDrawMode(0, depth, false);
    std::vector<u32> words;
    words.push_back((0x65u << 24) | colorWord(0x40, 0xc0, 0xf8));
    words.push_back(xyWord(300, 200 + depth * 20));
    words.push_back(texWord(10 + depth, 4 + depth, 0, 400));
    words.push_back(u32(24) | (u32(10) << 16));
    foldCommand(trace, words);
  }

  record("primitives.rects.trace", trace.value);
  record("primitives.rects.vram", fnvVram());
}

auto testTextureWindowsAndFlips() -> void {
  resetGpu();
  setVramPattern();
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  Digest trace;

  struct Window { u32 maskX, maskY, offsetX, offsetY; };
  const Window windows[] = {
    {0, 0, 0, 0},
    {1, 1, 1, 0},
    {3, 2, 5, 3},
    {31, 31, 0, 0},
    {7, 15, 2, 1},
  };
  for(u32 depth = 0; depth < 3; depth++) {
    for(u32 windowIndex = 0; windowIndex < 5; windowIndex++) {
      const auto& window = windows[windowIndex];
      setTextureWindow(window.maskX, window.maskY, window.offsetX, window.offsetY);
      setDrawMode(0, depth, false);
      foldCommand(trace, {
        0x64000000u | colorWord(0xd0, 0x90, 0x50),
        xyWord(60 + windowIndex * 48, 100 + depth * 20),
        texWord(3 + windowIndex * 2, 1 + depth, 0, 400),
        u32(32) | (u32(12) << 16),
      });
    }
  }
  //semi-transparent textured rectangle with windows too
  setTextureWindow(3, 2, 5, 3);
  setDrawMode(2, 0, false);
  foldCommand(trace, {
    0x66000000u | colorWord(0x80, 0x40, 0xc0),
    xyWord(80, 170),
    texWord(5, 7, 0, 400),
    u32(36) | (u32(14) << 16),
  });

  //flips across depths and uv alignments (pawn error mask and rectangle texture coords)
  setTextureWindow(0, 0, 0, 0);
  for(u32 depth = 0; depth < 3; depth++) {
    for(u32 flip = 0; flip < 4; flip++) {
      bool flipX = (flip & 1) != 0;
      bool flipY = (flip & 2) != 0;
      setDrawMode(0, depth, false, false, flipX, flipY);
      foldCommand(trace, {
        0x64000000u | colorWord(0x90, 0xc0, 0x60),
        xyWord(60 + flip * 40, 220 + depth * 20),
        texWord(1 + (flip & 1), 2 + depth, 0, 400),
        u32(36) | (u32(16) << 16),
      });
    }
  }

  //textured triangle with window and flip interaction
  setTextureWindow(1, 1, 1, 0);
  for(u32 depth = 0; depth < 3; depth++) {
    setDrawMode(1, depth, true, false, depth == 1, depth == 2);
    foldCommand(trace, {
      0x26000000u | colorWord(0xc0, 0xc0, 0xc0),
      xyWord(300, 60), texWord(1, 1, 0, 400),
      xyWord(340, 70), pageWord(3, 2, 0, 0, 1, depth),
      xyWord(310, 110), lowUV(7, 5),
    });
  }

  record("primitives.texture.trace", trace.value);
  record("primitives.texture.vram", fnvVram());
}

auto testDithering() -> void {
  resetGpu();
  clearVram(0x4040);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  const std::vector<u32> triangle = {
    0x30000000u | colorWord(0x85, 0x43, 0x27), xyWord(50, 50),
    colorWord(0x9b, 0x77, 0x35), xyWord(130, 60),
    colorWord(0x63, 0x89, 0xab), xyWord(70, 140),
  };
  setDrawMode(0, 0, false);
  submitWords(triangle);
  u64 noDither = fnvVram();
  clearVram(0x4040);
  setDrawMode(0, 0, true);
  submitWords(triangle);
  u64 withDither = fnvVram();
  CHECK(noDither != withDither, "dithering changes shaded triangle");

  //dithering on a textured triangle too
  const std::vector<u32> texturedTriangle = {
    0x24000000u | colorWord(0x90, 0x70, 0x50),
    xyWord(80, 80), texWord(1, 2, 0, 400),
    xyWord(140, 90), pageWord(3, 2, 0, 0, 0, 0),
    xyWord(90, 150), lowUV(5, 4),
  };
  clearVram(0x4040);
  uploadTextureFixture();
  setDrawMode(0, 0, false);
  submitWords(texturedTriangle);
  u64 texNoDither = fnvVram();
  clearVram(0x4040);
  uploadTextureFixture();
  setDrawMode(0, 0, true);
  submitWords(texturedTriangle);
  u64 texWithDither = fnvVram();
  CHECK(texNoDither != texWithDither, "dithering changes textured triangle");

  Digest trace;
  trace.addU64(noDither);
  trace.addU64(withDither);
  trace.addU64(texNoDither);
  trace.addU64(texWithDither);
  record("primitives.dither.trace", trace.value);
}

auto testMaskBits() -> void {
  resetGpu();
  clearVram(0x5050);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  Digest trace;
  const u16 drawColor = to16Color(0x80, 0xc0, 0x40);
  for(u32 combo = 0; combo < 4; combo++) {
    bool force = (combo & 1) != 0;
    bool check = (combo & 2) != 0;
    //reset the mono target block at (40,40), 8x8 and the textured target block at (200,200), 8x8
    hostVramBeginWrite();
    for(u32 y = 0; y < 8; y++) {
      for(u32 x = 0; x < 8; x++) {
        gpu.vram2D[40 + y][40 + x] = u16((((x + y) & 1) ? 0x9000 : 0x1000) | x);
        gpu.vram2D[200 + y][200 + x] = u16((((x * 3 + y) & 1) ? 0x8800 : 0x0800) | y);
      }
    }
    hostVramEndWrite();
    setMaskBits(force, check);
    setDrawMode(0, 0, false);
    submitWords({
      0x70000000u | colorWord(0x80, 0xc0, 0x40),
      xyWord(40, 40),
    });
    for(u32 y = 0; y < 8; y++) {
      for(u32 x = 0; x < 8; x++) {
        u16 original = u16((((x + y) & 1) ? 0x9000 : 0x1000) | x);
        u16 want = (check && (original & 0x8000)) ? original : u16(drawColor | (force ? 0x8000 : 0));
        CHECK(readVramPixel(40 + x, 40 + y) == want, "mono mask combo %u pixel (%u,%u)", combo, x, y);
      }
    }
    setDrawMode(0, 0, false);
    submitWords({
      0x74000000u | colorWord(0x80, 0x80, 0x80),
      xyWord(200, 200),
      texWord(4, 4, 0, 400),
    });
    setMaskBits(false, false);
    trace.addVram();
    trace.addU32(gpu.readGP1());
  }
  //mask bits on a line and a textured triangle
  setMaskBits(true, true);
  setDrawMode(0, 0, false);
  foldCommand(trace, {0x40000000u | colorWord(0xf8, 0x80, 0x20), xyWord(40, 80), xyWord(70, 90)});
  setDrawMode(1, 0, false);
  foldCommand(trace, {
    0x26000000u | colorWord(0xa0, 0xa0, 0xa0),
    xyWord(250, 250), texWord(1, 1, 0, 400),
    xyWord(300, 260), pageWord(3, 3, 0, 0, 1, 0),
    xyWord(270, 300), lowUV(6, 4),
  });
  setMaskBits(false, false);
  record("primitives.mask.trace", trace.value);
  record("primitives.mask.vram", fnvVram());
}

auto testClipAndOffset() -> void {
  resetGpu();
  clearVram(0x6060);
  uploadTextureFixture();
  setMaskBits(false, false);
  setDrawArea(30, 20, 80, 70);
  setDrawOffset(7, 5);
  std::vector<u16> before;
  before.resize(512 * 1024);
  for(u32 y = 0; y < 512; y++)
    for(u32 x = 0; x < 1024; x++) before[y * 1024 + x] = readVramPixel(x, y);
  Digest trace;
  setDrawMode(0, 0, false);
  foldCommand(trace, {
    0x20000000u | colorWord(0xc0, 0x40, 0x40),
    xyWord(20, 10), xyWord(70, 18), xyWord(35, 60),
  });
  foldCommand(trace, {0x40000000u | colorWord(0x20, 0xc0, 0x40), xyWord(5, 5), xyWord(90, 90)});
  setDrawMode(0, 0, false);
  foldCommand(trace, {
    0x64000000u | colorWord(0x80, 0x80, 0xc0),
    xyWord(10, 10), texWord(2, 2, 0, 400),
    u32(60) | (u32(40) << 16),
  });
  //final opaque rectangle covers the clip area
  foldCommand(trace, {
    0x60000000u | colorWord(0x20, 0x40, 0xc0),
    xyWord(10, 10),
    u32(100) | (u32(80) << 16),
  });
  u32 outsideChanged = 0;
  for(u32 y = 0; y < 512; y++) {
    for(u32 x = 0; x < 1024; x++) {
      bool inside = x >= 30 && x <= 80 && y >= 20 && y <= 70;
      if(!inside && readVramPixel(x, y) != before[y * 1024 + x]) outsideChanged++;
    }
  }
  CHECK(outsideChanged == 0, "clip/offset leaves every pixel outside the drawing area (%u changed)", outsideChanged);
  u16 clipColor = to16Color(0x20, 0x40, 0xc0);
  CHECK(readVramPixel(30, 20) == clipColor, "clip top-left pixel drawn");
  CHECK(readVramPixel(80, 70) == clipColor, "clip bottom-right pixel drawn");
  record("primitives.clip.trace", trace.value);
  record("primitives.clip.vram", fnvVram());
}

auto testDegenerateAndWinding() -> void {
  resetGpu();
  clearVram(0x6060);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  Digest trace;

  //degenerate and out-of-range triangles/lines draw nothing
  u64 before = fnvVram();
  setDrawMode(0, 0, false);
  submitWords({0x20000000u | colorWord(0xf8, 0x40, 0x80), xyWord(10, 10), xyWord(20, 20), xyWord(30, 30)});
  submitWords({0x20000000u | colorWord(0xf8, 0x40, 0x80), xyWord(-500, 0), xyWord(600, 100), xyWord(0, 600)});
  submitWords({0x40000000u | colorWord(0xf8, 0x40, 0x80), xyWord(-1024, 0), xyWord(1023, 0)});
  CHECK(fnvVram() == before, "degenerate/out-of-range primitives draw nothing");
  record("primitives.degenerate.vram", fnvVram());
  trace.addVram();

  //wound triangles: both windings cover the same pixels for a flat color
  clearVram(0x6060);
  submitWords({0x20000000u | colorWord(0x60, 0xc0, 0x80), xyWord(100, 100), xyWord(160, 110), xyWord(120, 160)});
  u64 woundA = fnvVram();
  clearVram(0x6060);
  submitWords({0x20000000u | colorWord(0x60, 0xc0, 0x80), xyWord(120, 160), xyWord(160, 110), xyWord(100, 100)});
  u64 woundB = fnvVram();
  CHECK(woundA == woundB, "winding order yields the same flat triangle");
  record("primitives.winding.vram", fnvVram());
  trace.addU64(woundA);
  trace.addU64(woundB);
  record("primitives.degenerate.trace", trace.value);
}

auto testRenderToTextureLookahead() -> void {
  resetGpu();
  clearVram(0x1010);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  Digest trace;
  for(u32 depth = 0; depth < 3; depth++) {
    setDrawMode(0, depth, false);
    //destination rectangle overlaps the texture rows it samples, with widths across writeSpan's 17-pixel batches
    const u32 widths[] = {17, 18, 34, 40};
    for(u32 index = 0; index < 4; index++) {
      u32 x = (index & 1) ? 4 : 0;
      foldCommand(trace, {
        0x64000000u | colorWord(0x80, 0x80, 0x80),
        xyWord(x, 0),
        texWord(0, 0, 0, 400),
        u32(widths[index]) | (u32(4) << 16),
      });
    }
    //textured triangle's writeSpan over the same rows
    foldCommand(trace, {
      0x24000000u | colorWord(0x80, 0x80, 0x80),
      xyWord(0, 0), texWord(0, 0, 0, 400),
      xyWord(39, 0), pageWord(0, 3, 0, 0, 0, depth),
      xyWord(0, 3), lowUV(0, 3),
    });
  }
  record("primitives.renderToTexture.trace", trace.value);
  record("primitives.renderToTexture.vram", fnvVram());
}

//---------------------------------------------------------------------------------------------------------------
//Scanout (scanout.cpp)

auto scanoutLine(u32 signalY) -> void {
  gpu.io.vcounter = signalY;
  gpu.io.hcounter = 0;
  gpu.scanout.lineStart();
  if(!gpu.scanout.displayCountLatched && gpu.io.displayRangeX1 != 0) {
    gpu.scanout.clock(gpu.io.displayRangeX1);
  }
  gpu.scanout.lineEnd();
}

auto setupScanoutRegisters(u32 horizontalResolution, bool verticalResolution, bool videoMode,
                           bool colorDepth, bool interlace, bool disable, bool pixelAccuracy = false,
                           u32 startX = 0, u32 startY = 0,
                           u32 rangeX1 = 512, u32 rangeX2 = 3072,
                           u32 rangeY1 = 16, u32 rangeY2 = 256) -> void {
  resetGpu(pixelAccuracy);
  setDisplayMode(horizontalResolution, verticalResolution, videoMode, colorDepth, interlace);
  writeGP1(0x03000000u | (disable ? 1u : 0u));
  writeGP1(0x05000000u | ((startX & 0x3ff) & ~1u) | ((startY & 0x1ff) << 10));
  writeGP1(0x06000000u | (rangeX1 & 0xfff) | ((rangeX2 & 0xfff) << 12));
  writeGP1(0x07000000u | (rangeY1 & 0x3ff) | ((rangeY2 & 0x3ff) << 10));
  //what Scanout::queue() latches from the registers at the start of a frame
  gpu.scanout.interlace = gpu.io.interlace;
  gpu.scanout.interleaved = gpu.io.verticalResolution && gpu.io.interlace;
  gpu.scanout.pal = gpu.io.videoMode;
  gpu.scanout.rangeY1 = gpu.io.displayRangeY1;
  gpu.scanout.rangeY2 = gpu.io.displayRangeY2;
  gpu.io.field = 0;
  gpu.io.displayField = 0;
  gpu.io.vcounter = 16;
  gpu.io.hcounter = 0;
}

auto testScanoutCompactDividers() -> void {
  Digest trace;
  struct DividerCase { u32 hres; u32 divider; };
  const DividerCase cases[] = {{0, 10}, {1, 8}, {2, 5}, {3, 4}, {4, 7}};
  for(const auto& item : cases) {
    setupScanoutRegisters(item.hres, false, false, false, false, false, false, 0, 4);
    setVramPattern();
    clearScreen(0xdeadbeef);
    for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
    CHECK(gpu.scanout.compactEligible, "compact divider %u eligible", item.divider);
    CHECK(gpu.scanout.compactDivider == item.divider, "compact divider %u selected (got %u)", item.divider, (u32)gpu.scanout.compactDivider);
    auto front = gpu.screen->pixels(0);
    u32 firstX = gpu.io.displayRangeX1 - 488;
    u32 outX = firstX / item.divider;
    u32 expected0 = (1u << 24) | (gpu.vram2D[4][0] & 0x7fff);
    u32 expectedLast = (1u << 24) | (gpu.vram2D[243][0] & 0x7fff);
    CHECK(front[0 * ares::PlayStation::GPU::Scanout::OutputPitch + outX] == expected0,
      "compact divider %u first pixel", item.divider);
    CHECK(front[239 * ares::PlayStation::GPU::Scanout::OutputPitch + outX] == expectedLast,
      "compact divider %u last pixel", item.divider);
    trace.addU64(fnvFrame(false));
    trace.addU32(gpu.readGP1());
  }
  record("scanout.compact.trace", trace.value);
}

auto testScanoutDepth24() -> void {
  setupScanoutRegisters(0, false, false, true, false, false, false, 0, 4);
  setVramPattern();
  clearScreen(0xdeadbeef);
  for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
  auto front = gpu.screen->pixels(0);
  u32 firstX = gpu.io.displayRangeX1 - 488;
  u32 outX = firstX / 10;
  auto rgbAt = [&](u32 row) -> u32 {
    u32 base = row * 2048;
    return u32(gpu.vram.data[base + 0]) | (u32(gpu.vram.data[base + 1]) << 8) | (u32(gpu.vram.data[base + 2]) << 16);
  };
  CHECK(front[0 * ares::PlayStation::GPU::Scanout::OutputPitch + outX] == rgbAt(4), "24bpp first pixel");
  CHECK(front[239 * ares::PlayStation::GPU::Scanout::OutputPitch + outX] == rgbAt(243), "24bpp last pixel");
  record("scanout.depth24.trace", fnvFrame(false));
}

auto testScanoutDisplayDisable() -> void {
  Digest trace;
  //15bpp compact disabled after an enabled line established compactDivider
  setupScanoutRegisters(0, false, false, false, false, false);
  setVramPattern();
  clearScreen(0);
  scanoutLine(16);
  CHECK(gpu.scanout.compactDivider == 10, "disabled test compact divider established");
  clearScreen(0xdeadbeef);
  writeGP1(0x03000001u);
  scanoutLine(16);
  auto front = gpu.screen->pixels(0);
  CHECK(front[0 * ares::PlayStation::GPU::Scanout::OutputPitch + 2] == (1u << 24), "disabled compact 15bpp blank");
  CHECK(front[0 * ares::PlayStation::GPU::Scanout::OutputPitch + 1] == 0xdeadbeef, "disabled compact 15bpp leaves left");
  trace.addU64(fnvFrame(false));

  //24bpp compact disabled
  setupScanoutRegisters(0, false, false, true, false, false);
  setVramPattern();
  clearScreen(0);
  scanoutLine(16);
  CHECK(gpu.scanout.compactDivider == 10, "disabled 24bpp compact divider established");
  clearScreen(0xdeadbeef);
  writeGP1(0x03000001u);
  scanoutLine(16);
  front = gpu.screen->pixels(0);
  CHECK(front[0 * ares::PlayStation::GPU::Scanout::OutputPitch + 2] == 0u, "disabled compact 24bpp blank");
  CHECK(front[0 * ares::PlayStation::GPU::Scanout::OutputPitch + 1] == 0xdeadbeef, "disabled compact 24bpp leaves left");
  trace.addU64(fnvFrame(false));

  //full (non-compact) path disabled, reached by leaving compact mode through expandCompactToFull()
  setupScanoutRegisters(0, false, false, false, false, true);
  gpu.scanout.expandCompactToFull();
  CHECK(!gpu.scanout.compactEligible, "disabled full test leaves compact mode");
  setVramPattern();
  clearScreen(0xdeadbeef);
  scanoutLine(16);
  front = gpu.screen->pixels(0);
  CHECK(front[0 * ares::PlayStation::GPU::Scanout::OutputPitch + 24] == (1u << 24), "disabled full 15bpp blank");
  CHECK(front[0 * ares::PlayStation::GPU::Scanout::OutputPitch + 23] == 0xdeadbeef, "disabled full 15bpp leaves left");
  trace.addU64(fnvFrame(false));

  setupScanoutRegisters(0, false, false, true, false, true);
  gpu.scanout.expandCompactToFull();
  setVramPattern();
  clearScreen(0xdeadbeef);
  scanoutLine(16);
  front = gpu.screen->pixels(0);
  CHECK(front[0 * ares::PlayStation::GPU::Scanout::OutputPitch + 24] == 0u, "disabled full 24bpp blank");
  CHECK(front[0 * ares::PlayStation::GPU::Scanout::OutputPitch + 23] == 0xdeadbeef, "disabled full 24bpp leaves left");
  trace.addU64(fnvFrame(false));
  record("scanout.disabled.trace", trace.value);
}

auto testScanoutInterlaceFields() -> void {
  Digest trace;
  //interleaved fields: verticalResolution and interlace both set
  setupScanoutRegisters(0, true, false, false, true, false, false, 0, 2);
  setVramPattern();
  clearScreen(0xabcdef01);
  gpu.io.field = 0; gpu.io.displayField = 0;
  for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
  gpu.io.field = 1; gpu.io.displayField = 1;
  for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
  auto front = gpu.screen->pixels(0);
  u32 outX = (gpu.io.displayRangeX1 - 488) / 10;
  const u32 pitch = ares::PlayStation::GPU::Scanout::OutputPitch;
  CHECK(front[0 * pitch + outX] == ((1u << 24) | (gpu.vram2D[2][0] & 0x7fff)), "interlace field0 row0");
  CHECK(front[1 * pitch + outX] == ((1u << 24) | (gpu.vram2D[3][0] & 0x7fff)), "interlace field1 row1");
  CHECK(front[478 * pitch + outX] == ((1u << 24) | (gpu.vram2D[480][0] & 0x7fff)), "interlace field0 last");
  CHECK(front[479 * pitch + outX] == ((1u << 24) | (gpu.vram2D[481][0] & 0x7fff)), "interlace field1 last");
  trace.addU64(fnvFrame(false));

  //interlace with verticalResolution clear: not interleaved; both fields sample the same source rows
  setupScanoutRegisters(0, false, false, false, true, false, false, 0, 3);
  setVramPattern();
  clearScreen(0xabcdef02);
  gpu.io.field = 0; gpu.io.displayField = 0;
  for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
  gpu.io.field = 1; gpu.io.displayField = 1;
  for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
  front = gpu.screen->pixels(0);
  CHECK(front[0 * pitch + outX] == ((1u << 24) | (gpu.vram2D[3][0] & 0x7fff)), "interlace non-interleaved row0 field0");
  CHECK(front[1 * pitch + outX] == ((1u << 24) | (gpu.vram2D[3][0] & 0x7fff)), "interlace non-interleaved row1 field1");
  CHECK(front[478 * pitch + outX] == ((1u << 24) | (gpu.vram2D[242][0] & 0x7fff)), "interlace non-interleaved last field0");
  trace.addU64(fnvFrame(false));
  record("scanout.interlace.trace", trace.value);
}

auto testScanoutExpandMixed() -> void {
  setupScanoutRegisters(2, false, false, false, false, false, false, 0, 0);
  setVramPattern();
  clearScreen(0xfeedface);
  for(u32 signalY = 16; signalY < 24; signalY++) scanoutLine(signalY);
  CHECK(gpu.scanout.compactEligible, "mixed before expand compact eligible");
  CHECK(gpu.scanout.compactDivider == 5, "mixed before expand divider 5");
  CHECK(gpu.scanout.compactMaxY == 7, "mixed before expand maxY 7");

  //switch dividers mid-frame: renderLine calls expandCompactToFull() before drawing the new full row
  setDisplayMode(1, false, false, false, false);
  scanoutLine(24);
  CHECK(!gpu.scanout.compactEligible, "mixed after expand compact disabled");
  CHECK(gpu.scanout.compactDivider == 0 && gpu.scanout.compactMaxY == 0, "mixed after expand compact reset");
  auto front = gpu.screen->pixels(0);
  const u32 pitch = ares::PlayStation::GPU::Scanout::OutputPitch;
  for(u32 row = 0; row < 8; row++) {
    for(u32 sample : {0u, 1u, 7u, 100u, 511u}) {
      u32 color = (1u << 24) | (gpu.vram2D[row][sample] & 0x7fff);
      u32 compactX = (gpu.io.displayRangeX1 - 488) / 5 + sample;
      for(u32 j = 0; j < 5; j++) {
        CHECK(front[(row * 2) * pitch + compactX * 5 + j] == color, "mixed expand row %u pixel %u lane %u", row, sample, j);
        CHECK(front[(row * 2 + 1) * pitch + compactX * 5 + j] == color, "mixed expand duplicate row %u pixel %u lane %u", row, sample, j);
      }
    }
  }
  record("scanout.expandMixed.trace", fnvFrame(false));

  //interlace compact rows expand horizontally only
  setupScanoutRegisters(2, true, false, false, true, false, false, 0, 0);
  setVramPattern();
  clearScreen(0xfaceb00c);
  gpu.io.field = 0;
  gpu.io.displayField = 0;
  for(u32 signalY = 16; signalY < 20; signalY++) scanoutLine(signalY);
  CHECK(gpu.scanout.compactDivider == 5 && gpu.scanout.compactMaxY == 6, "interlace expand compact state");
  gpu.scanout.expandCompactToFull();
  CHECK(!gpu.scanout.compactEligible && gpu.scanout.compactDivider == 0, "interlace expand complete");
  front = gpu.screen->pixels(0);
  for(u32 row : {0u, 2u, 4u, 6u}) {
    for(u32 sample : {0u, 5u, 100u, 511u}) {
      u32 color = (1u << 24) | (gpu.vram2D[row][sample] & 0x7fff);
      u32 compactX = (gpu.io.displayRangeX1 - 488) / 5 + sample;
      for(u32 j = 0; j < 5; j++) {
        CHECK(front[row * pitch + compactX * 5 + j] == color, "interlace expand row %u pixel %u lane %u", row, sample, j);
      }
    }
  }
  CHECK(front[1 * pitch + 4 * 5] == 0xfaceb00c, "interlace expand leaves odd row");
  record("scanout.expandInterlace.trace", fnvFrame(false));
}

auto testScanoutAccurate() -> void {
  for(bool depth24 : {false, true}) {
    setupScanoutRegisters(0, false, false, depth24, false, false, true, 0, 4);
    setVramPattern();
    clearScreen(0x0badc0de);
    for(u32 signalY = 16; signalY < 24; signalY++) {
      u32 htotal = gpu.nextHtotal();
      u32 timerHblankClock = min(gpu.hblankStart(), htotal);
      gpu.io.hcounter = 0;
      gpu.io.dotcounter = 0;
      gpu.io.timerDotcounter = 0;
      gpu.io.hblankClock = timerHblankClock;
      gpu.io.lineClocks = htotal;
      gpu.io.hblankFired = timerHblankClock >= htotal;
      gpu.io.vcounter = signalY;
      gpu.scanout.lineStart();
      gpu.step(htotal);
      CHECK(gpu.io.hcounter == htotal, "accurate line clock completes (%u != %u)", (u32)gpu.io.hcounter, htotal);
      gpu.io.hcounter = htotal;
      gpu.scanout.lineEnd();
      timer.hsync(0);
      gpu.io.hcounter = 0;
    }
    auto front = gpu.screen->pixels(0);
    const u32 pitch = ares::PlayStation::GPU::Scanout::OutputPitch;
    u32 expected;
    if(!depth24) {
      expected = (1u << 24) | (gpu.vram2D[4][0] & 0x7fff);
    } else {
      u32 base = 4 * 2048;
      expected = u32(gpu.vram.data[base + 0]) | (u32(gpu.vram.data[base + 1]) << 8) | (u32(gpu.vram.data[base + 2]) << 16);
    }
    CHECK(front[0 * pitch + 24] == expected, "accurate 15/24 first flushed pixel");
    record(depth24 ? "scanout.accurate24.trace" : "scanout.accurate15.trace", fnvFrame(false));
  }

  //concurrent fill during accurate pixel stepping: the fill and scanout share VRAM row 8 on the visible line
  for(bool depth24 : {false, true}) {
    setupScanoutRegisters(0, false, false, depth24, false, false, true, 0, 0);
    setVramPattern();
    clearScreen(0x0badc0de);
    setMaskBits(false, false);
    gpu.writeGP0(0x02000000u | colorWord(0xe0, 0x40, 0x80));
    gpu.writeGP0(xyWord(0, 0));
    gpu.writeGP0(u32(1023) | (u32(511) << 16));
    CHECK(gpu.fill.active, "accurate concurrent fill scheduled");
    CHECK(!gpu.fill.restricted && gpu.fill.width == 1024 && gpu.fill.height == 511, "accurate concurrent fill bounds");
    const u32 signalY = 24; //source row 8 is filled while accurate scanout reads it
    const u32 htotal = gpu.nextHtotal();
    const u32 timerHblankClock = min(gpu.hblankStart(), htotal);
    gpu.io.hcounter = 0;
    gpu.io.dotcounter = 0;
    gpu.io.timerDotcounter = 0;
    gpu.io.hblankClock = timerHblankClock;
    gpu.io.lineClocks = htotal;
    gpu.io.hblankFired = timerHblankClock >= htotal;
    gpu.io.vcounter = signalY;
    //let the GPU step the whole line in large spans if not forced to 1-clock steps by accurate fill mode
    const u64 savedCpuClock = cpu.clock();
    const u64 savedDmaClock = dma.clock();
    const u64 savedSpuClock = spu.clock();
    const u64 savedMdecClock = mdec.clock();
    const u64 ahead = gpu.clock() + (u64)1000000 * gpu.scalar();
    cpu.setClock(ahead);
    dma.setClock(ahead);
    spu.setClock(ahead);
    mdec.setClock(ahead);
    gpu.scanout.lineStart();
    gpu.step(htotal);
    cpu.setClock(savedCpuClock);
    dma.setClock(savedDmaClock);
    spu.setClock(savedSpuClock);
    mdec.setClock(savedMdecClock);
    CHECK(gpu.io.hcounter == htotal, "accurate fill line clock completes (%u != %u)", (u32)gpu.io.hcounter, htotal);
    CHECK(gpu.fill.elapsed == htotal, "accurate fill elapsed tracks line clocks (%u != %u)", (u32)gpu.fill.elapsed, htotal);
    u64 expectedWritten = (u64)gpu.fill.width * gpu.fill.height * htotal / gpu.fill.clocks;
    CHECK(gpu.fill.written == expectedWritten, "accurate fill written formula (%u != %llu)",
      (u32)gpu.fill.written, (unsigned long long)expectedWritten);
    gpu.io.hcounter = htotal;
    gpu.scanout.lineEnd();
    timer.hsync(0);
    gpu.io.hcounter = 0;
    auto front = gpu.screen->pixels(0);
    const u32 pitch = ares::PlayStation::GPU::Scanout::OutputPitch;
    bool anyChanged = false;
    for(u32 x = 0; x < 2800; x++) {
      if(front[16 * pitch + x] != 0x0badc0de) {
        anyChanged = true;
        break;
      }
    }
    CHECK(anyChanged, "accurate concurrent fill line produced pixels");
    record(depth24 ? "scanout.accurate24.fill" : "scanout.accurate15.fill", fnvFrame(false));
  }
}

auto testScanoutMidlineTimerClock() -> void {
  setupScanoutRegisters(0, false, false, false, false, false, false, 0, 0);
  setVramPattern();
  clearScreen(0);
  timer.timers[0].clock = 0;
  timer.timers[0].counter = 0;
  timer.timers[0].resetPending = 0;
  timer.timers[0].wait = 0;

  const u32 signalY = 24;
  const u32 htotal = gpu.nextHtotal();
  const u32 timerHblankClock = min(gpu.hblankStart(), htotal);
  gpu.io.hcounter = 0;
  gpu.io.dotcounter = 0;
  gpu.io.timerDotcounter = 0;
  gpu.io.hblankClock = timerHblankClock;
  gpu.io.lineClocks = htotal;
  gpu.io.hblankFired = timerHblankClock >= htotal;
  gpu.io.vcounter = signalY;

  cpu.setClock(0);
  dma.setClock(0);
  spu.setClock(0);
  mdec.setClock(0);

  ares::scheduler.reset();
  ares::Thread runner;
  cothread_t hostHandle = co_active();
  bool toggled = false;
  runner.create(1.0, [&]() {
    if(!toggled) {
      toggled = true;
      timer.timers[0].clock = 1;
      co_switch(hostHandle);
    }
    runner.setClock(gpu.clock());
    co_switch(hostHandle);
  });

  gpu.scanout.lineStart();
  gpu.step(htotal);
  CHECK(gpu.io.hcounter == htotal, "mid-line timer clock line completes");
  CHECK(toggled, "mid-line timer clock toggle ran during synchronize");
  CHECK((u32)timer.timers[0].counter > 0, "mid-line Timer 0 clock change is observed after synchronize");
  gpu.io.hcounter = htotal;
  gpu.scanout.lineEnd();
  timer.hsync(0);
  gpu.io.hcounter = 0;

  ares::scheduler.reset();
  timer.power(true);
}

auto testReadTransferFifoTextured() -> void {
  const bool wasVulkan = vulkanMode;
  if(wasVulkan) ares::PlayStation::option("Renderer", "Software");
  resetGpu();
  clearVram(0x1010);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  pumpIdle();

  gpu.writeGP0(0xc0000000u);
  gpu.writeGP0(xyWord(200, 200));
  gpu.writeGP0(u32(4) | (u32(1) << 16));
  CHECK(gpu.io.mode == GPU::Mode::CopyFromVRAM, "read transfer active before queued textured commands");

  //hold two textured rectangles in readTransferFifo; both execute back-to-back at the end of the read
  gpu.writeGP0(0x64000000u | colorWord(0x80, 0x90, 0xa0));
  gpu.writeGP0(xyWord(64, 64));
  gpu.writeGP0(texWord(1, 1, 0, 400));
  gpu.writeGP0(u32(16) | (u32(8) << 16));
  gpu.writeGP0(0x64000000u | colorWord(0xc0, 0x60, 0x40));
  gpu.writeGP0(xyWord(96, 64));
  gpu.writeGP0(texWord(2, 3, 0, 400));
  gpu.writeGP0(u32(16) | (u32(8) << 16));
  CHECK(gpu.io.readTransferFifoLength == 8, "readTransferFifo holds both textured commands");

  u32 first = gpu.readGP0();
  u32 second = gpu.readGP0();
  CHECK(first == 0x10101010u && second == 0x10101010u, "read transferred background pixels");
  CHECK(gpu.io.mode == GPU::Mode::Normal, "read transfer ended after queued commands drained");
  CHECK(gpu.pendingTextureTiming, "second textured draw pending after back-to-back FIFO drain");
  pumpIdle();
  CHECK(!gpu.pendingTextureTiming, "back-to-back textured pending timing drained");
  CHECK(gpu.io.pcounter == 0, "back-to-back textured timing cleared");
  CHECK(gpu.renderer.fifo.empty(), "back-to-back textured renderer queue drained");
  CHECK(gpu.renderer.completedSequence.load(std::memory_order_acquire) >= gpu.renderer.workSequence.load(std::memory_order_acquire),
    "back-to-back textured renders completed");
  CHECK(gpu.renderer.textureCycles > 0, "back-to-back textured texture cycles accumulated");
  u32 changed1 = 0, changed2 = 0;
  for(u32 y = 0; y < 8; y++) {
    for(u32 x = 0; x < 16; x++) {
      changed1 += readVramPixel(64 + x, 64 + y) != 0x1010;
      changed2 += readVramPixel(96 + x, 64 + y) != 0x1010;
    }
  }
  CHECK(changed1 > 0 && changed2 > 0, "both back-to-back textured rectangles rendered");
  if(wasVulkan) ares::PlayStation::option("Renderer", "Vulkan");
}

auto runSchedulerCallback(const std::function<void()>& callback) -> void {
  ares::scheduler.reset();
  ares::Thread runner;
  runner.create(1.0, [&]() { callback(); });
  ares::scheduler.power(runner);
  ares::scheduler.setSynchronize(true);
  ares::scheduler.enter(ares::Scheduler::Mode::Run);
  ares::scheduler.reset();
}

auto testScanoutQueue() -> void {
  setupScanoutRegisters(0, false, false, false, false, false);
  setVramPattern();
  clearScreen(0);
  Digest trace;

  //first frame: no compact divider yet, so queue sets full-size geometry and swaps the frame
  runSchedulerCallback([&]() { gpu.scanout.queue(); });
  CHECK(gpu.screen->width() == 2800 && gpu.screen->height() == 480, "queue full frame size (%u x %u)",
    gpu.screen->width(), gpu.screen->height());
  CHECK(gpu.screen->viewportX() == 0 && gpu.screen->viewportY() == 0, "queue full viewport");
  CHECK(gpu.screen->scaleX() == 0.25 && gpu.screen->scaleY() == 1.0, "queue full scale");
  CHECK(gpu.scanout.compactEligible, "queue restores compact eligible");
  clearScreen(0);
  for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
  CHECK(gpu.scanout.compactDivider == 10, "queue frame chose compact divider");
  trace.addU64(fnvFrame(false));

  //second frame: compact divider known, so queue sets compact geometry and resets compact state
  runSchedulerCallback([&]() { gpu.scanout.queue(); });
  CHECK(gpu.screen->width() == 280 && gpu.screen->height() == 240, "queue compact frame size (%u x %u)",
    gpu.screen->width(), gpu.screen->height());
  CHECK(gpu.screen->viewportX() == 0 && gpu.screen->viewportY() == 0, "queue compact viewport");
  CHECK(gpu.screen->scaleX() == 2.5 && gpu.screen->scaleY() == 2.0, "queue compact scale");
  CHECK(gpu.scanout.compactDivider == 0 && gpu.scanout.compactMaxY == 0, "queue resets compact state");
  trace.addU32(gpu.readGP1());
  record("scanout.queue.trace", trace.value);
}

//---------------------------------------------------------------------------------------------------------------
//Mid-frame save-state round-trip

struct SaveStateHashes {
  u64 frame;
  u64 vram;
  u64 scalars;
};

auto saveStateScalarDigest() -> u64 {
  Digest digest;
  digest.addU32((u32)gpu.io.pcounter);
  digest.addU32(gpu.readGP1());
  digest.addU32(gpu.fill.elapsed);
  digest.addU32(gpu.fill.written);
  digest.addBool(gpu.fill.active);
  digest.addU32(gpu.io.copy.px);
  digest.addU32(gpu.io.copy.py);
  digest.addBool(gpu.io.copy.pendingHalf);
  digest.addU32((u32)gpu.io.mode);
  digest.addU32(gpu.io.vcounter);
  digest.addU32(gpu.io.hcounter);
  return digest.value;
}

auto testSaveStateRoundTrip() -> void {
  Digest trace;

  //case A: mid-frame scanout plus a partially elapsed fill
  resetGpu();
  setVramPattern();
  clearScreen(0);
  setDisplayMode(0, false, false, false, false);
  writeGP1(0x03000000u);
  writeGP1(0x05000000u | (2u << 10));
  for(u32 signalY = 16; signalY < 40; signalY++) scanoutLine(signalY);
  gpu.writeGP0(0x02000000u | colorWord(0xf0, 0x30, 0x90));
  gpu.writeGP0(xyWord(1008, 500));
  gpu.writeGP0(u32(96) | (u32(32) << 16));
  CHECK(gpu.fill.active, "savestate fill active before snapshot");
  gpu.stepFill(11);
  CHECK(gpu.fill.elapsed == 11, "savestate fill partial elapsed");
  u32 savedWritten = gpu.fill.written;
  std::vector<u32> savedFront;
  {
    auto front = gpu.screen->pixels(0);
    savedFront.assign(front.begin(), front.end());
  }
  serializer writer;
  gpu.serialize(writer);
  serializer reader(writer.data(), writer.size());

  auto continueFill = [&]() -> SaveStateHashes {
    for(u32 signalY = 40; signalY < 256; signalY++) scanoutLine(signalY);
    scanoutLine(256); //next line is not visible, leaving lineVisible clear for GPU::step
    pumpIdle();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 0, false);
    submitInitializer({
      0x60000000u | colorWord(0x30, 0x80, 0xf0),
      xyWord(120, 120),
      u32(24) | (u32(12) << 16),
    });
    return {fnvFrame(false), fnvVram(), saveStateScalarDigest()};
  };
  SaveStateHashes originalFill = continueFill();
  {
    auto front = gpu.screen->pixels(0);
    std::copy(savedFront.begin(), savedFront.end(), front.begin());
  }
  gpu.serialize(reader);
  CHECK(gpu.fill.active && gpu.fill.elapsed == 11 && gpu.fill.written == savedWritten,
    "savestate restored partial fill fields");
  SaveStateHashes restoredFill = continueFill();
  CHECK(originalFill.frame == restoredFill.frame, "savestate fill frame matches");
  CHECK(originalFill.vram == restoredFill.vram, "savestate fill vram matches");
  CHECK(originalFill.scalars == restoredFill.scalars, "savestate fill scalars match");
  record("savestate.fill.frame", originalFill.frame);
  record("savestate.fill.vram", originalFill.vram);
  record("savestate.fill.scalars", originalFill.scalars);
  trace.addU64(originalFill.frame);
  trace.addU64(originalFill.vram);

  //case B: mid-frame scanout plus a CPU-to-VRAM upload paused with pendingHalf
  resetGpu();
  setVramPattern();
  clearScreen(0);
  setDisplayMode(0, false, false, false, false);
  writeGP1(0x03000000u);
  writeGP1(0x05000000u | (2u << 10));
  for(u32 signalY = 16; signalY < 40; signalY++) scanoutLine(signalY);
  setMaskBits(false, false);
  std::vector<u16> oddPixels;
  for(u32 index = 0; index < 10; index++) oddPixels.push_back(u16(0x9000 + index * 7));
  gpu.writeGP0(0xa0000000u);
  gpu.writeGP0(xyWord(20, 300));
  gpu.writeGP0(u32(5) | (u32(2) << 16));
  for(u32 word = 0; word < 3; word++) {
    gpu.writeGP0(oddPixels[word * 2] | (u32(oddPixels[word * 2 + 1]) << 16));
  }
  CHECK(gpu.io.mode == GPU::Mode::CopyToVRAM && gpu.io.copy.pendingHalf && gpu.io.copy.px == 1 && gpu.io.copy.py == 1,
    "savestate upload pendingHalf before snapshot");
  savedFront.clear();
  {
    auto front = gpu.screen->pixels(0);
    savedFront.assign(front.begin(), front.end());
  }
  serializer uploadWriter;
  gpu.serialize(uploadWriter);
  serializer uploadReader(uploadWriter.data(), uploadWriter.size());
  auto continueUpload = [&]() -> SaveStateHashes {
    for(u32 word = 3; word < 5; word++) {
      gpu.writeGP0(oddPixels[word * 2] | (u32(oddPixels[word * 2 + 1]) << 16));
    }
    for(u32 signalY = 40; signalY < 256; signalY++) scanoutLine(signalY);
    scanoutLine(256);
    pumpIdle();
    submitInitializer({
      0x80000000u,
      xyWord(20, 300),
      xyWord(40, 300),
      u32(8) | (u32(2) << 16),
    });
    return {fnvFrame(false), fnvVram(), saveStateScalarDigest()};
  };
  SaveStateHashes originalUpload = continueUpload();
  CHECK(gpu.io.mode == GPU::Mode::Normal, "savestate upload continuation completes");
  {
    auto front = gpu.screen->pixels(0);
    std::copy(savedFront.begin(), savedFront.end(), front.begin());
  }
  gpu.serialize(uploadReader);
  CHECK(gpu.io.mode == GPU::Mode::CopyToVRAM && gpu.io.copy.pendingHalf && gpu.io.copy.px == 1 && gpu.io.copy.py == 1,
    "savestate restored upload pendingHalf fields");
  SaveStateHashes restoredUpload = continueUpload();
  CHECK(originalUpload.frame == restoredUpload.frame, "savestate upload frame matches");
  CHECK(originalUpload.vram == restoredUpload.vram, "savestate upload vram matches");
  CHECK(originalUpload.scalars == restoredUpload.scalars, "savestate upload scalars match");
  record("savestate.upload.frame", originalUpload.frame);
  record("savestate.upload.vram", originalUpload.vram);
  record("savestate.upload.scalars", originalUpload.scalars);
  trace.addU64(originalUpload.frame);
  trace.addU64(originalUpload.vram);
  record("savestate.trace", trace.value);
}

//---------------------------------------------------------------------------------------------------------------
//DMA::canSkipWait fast path: exact return value across all seven channels

auto testDmaCanSkipWait() -> void {
  pumpIdle();
  const bool savedBlocked = dma.blocked;
  const u8 savedRunning = dma.runningMask;
  const u8 savedEnabled = dma.enabledMask;
  const bool savedBusAccess = cpu.busAccess;
  const u32 savedDmaDirection = gpu.io.dmaDirection;
  bool savedTriggers[7];
  bool savedDirections[7];
  for(u32 id = 0; id < 7; id++) {
    savedTriggers[id] = (bool)dma.channels[id].trigger;
    savedDirections[id] = (bool)dma.channels[id].direction;
  }

  auto setTriggers = [&](bool value) {
    for(u32 id = 0; id < 7; id++) dma.channels[id].trigger = value ? 1 : 0;
  };
  auto setDirections = [&]() {
    //each channel's direction with no request asserted: unhandled cases, and GPU/SPU/expansion idle
    for(u32 id = 0; id < 7; id++) dma.channels[id].direction = (id == 1 || id == 3) ? 1 : 0;
  };

  setTriggers(false);
  setDirections();
  dma.enabledMask = 0x7f;
  gpu.io.dmaDirection = 0;
  dma.blocked = false;
  dma.runningMask = 0;
  cpu.busAccess = true;
  CHECK(!dma.canSkipWait(), "canSkipWait false when DMA not blocked");

  dma.blocked = true;
  dma.runningMask = 1;
  CHECK(!dma.canSkipWait(), "canSkipWait false when a channel runs");
  dma.runningMask = 0;

  cpu.busAccess = true;
  dma.enabledMask = 0;
  CHECK(dma.canSkipWait(), "canSkipWait true with CPU bus access and no enabled channels");
  cpu.busAccess = false;
  CHECK(!dma.canSkipWait(), "canSkipWait false with no enabled channels");

  //the GPU-only enabled mask special case
  dma.enabledMask = 1 << 2;
  gpu.io.dmaDirection = 0;
  dma.channels[2].trigger = 1;
  CHECK(!dma.canSkipWait(), "GPU-only mask honours trigger");
  dma.channels[2].trigger = 0;
  CHECK(dma.canSkipWait(), "GPU-only mask skips when GPU cannot write");
  gpu.io.dmaDirection = 1;
  CHECK(!dma.canSkipWait(), "GPU-only mask waits when GPU can write");
  gpu.io.dmaDirection = 0;
  dma.channels[2].direction = 0;

  //all seven channels together
  setTriggers(false);
  setDirections();
  dma.enabledMask = 0x7f;
  CHECK(dma.canSkipWait(), "all seven enabled with no request skips");
  for(u32 id = 0; id < 7; id++) {
    setTriggers(false);
    dma.enabledMask = 0x7f;
    dma.channels[id].trigger = 1;
    CHECK(!dma.canSkipWait(), "all-seven mask waits for channel %u request", id);
    dma.channels[id].trigger = 0;

    dma.enabledMask = 1 << id;
    dma.channels[id].trigger = 1;
    CHECK(!dma.canSkipWait(), "channel %u alone waits on its request", id);
    dma.channels[id].trigger = 0;
    CHECK(dma.canSkipWait(), "channel %u alone skips with no request", id);

    u32 other = (id + 1) % 7;
    dma.enabledMask = 1 << other;
    dma.channels[id].trigger = 1;
    CHECK(dma.canSkipWait(), "disabled channel %u request is ignored", id);
    dma.channels[id].trigger = 0;
  }

  for(u32 id = 0; id < 7; id++) {
    dma.channels[id].trigger = savedTriggers[id] ? 1 : 0;
    dma.channels[id].direction = savedDirections[id] ? 1 : 0;
  }
  dma.blocked = savedBlocked;
  dma.runningMask = savedRunning;
  dma.enabledMask = savedEnabled;
  cpu.busAccess = savedBusAccess;
  gpu.io.dmaDirection = savedDmaDirection;
}

//---------------------------------------------------------------------------------------------------------------
//Per-draw completion sequence: finishPendingRender waits only for its primitive, not later queued commands

auto testPerDrawCompletion() -> void {
  const bool wasVulkan = vulkanMode;
  if(wasVulkan) ares::PlayStation::option("Renderer", "Software");
  resetGpu();
  setVramPattern();
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  //a transparent CLUT makes every textured alpha pixel count in textureBlendPixels
  hostVramBeginWrite();
  for(u32 index = 0; index < 16; index++) gpu.vram2D[400][index] = u16(0x8000 | (0x100 + index * 11));
  hostVramEndWrite();
  pumpIdle();
  const u32 cyclesBefore = gpu.renderer.textureCycles;
  const u32 blendBefore = gpu.renderer.textureBlendPixels;
  CHECK(cyclesBefore == 0 && blendBefore == 0, "per-draw timing counters start clean");

  //schedule a semi-transparent textured rectangle without draining its timing
  gpu.writeGP0(0x66000000u | colorWord(0x80, 0x90, 0xa0));
  gpu.writeGP0(xyWord(64, 64));
  gpu.writeGP0(texWord(2, 3, 0, 400));
  gpu.writeGP0(u32(24) | (u32(16) << 16));
  CHECK(gpu.pendingTextureTiming, "per-draw textured draw pending");
  const u32 target = gpu.pendingTextureSequence;
  CHECK(target != 0, "per-draw target sequence recorded");
  const u32 basePcounter = (u32)gpu.io.pcounter;
  const u32 cyclesAtQueue = gpu.textureCyclesAtQueue;
  const u32 blendAtQueue = gpu.textureBlendPixelsAtQueue;
  CHECK(basePcounter > 0, "per-draw base draw timing recorded");

  //queue later renderer work directly: workSequence is now well past the draw's target
  for(u32 index = 0; index < 256; index++) {
    GPU::Render invalidation{};
    invalidation.command = 0x103;
    gpu.renderer.queue(invalidation);
  }
  CHECK(gpu.renderer.workSequence.load(std::memory_order_acquire) > target, "later commands queued beyond target");

  gpu.finishPendingRender();
  CHECK(!gpu.pendingTextureTiming, "finishPendingRender clears pending timing");
  CHECK(s32(gpu.renderer.completedSequence.load(std::memory_order_acquire) - target) >= 0,
    "target sequence completed before later commands necessarily finish");
  const u32 cyclesDelta = gpu.renderer.textureCycles - cyclesAtQueue;
  const u32 blendDelta = gpu.renderer.textureBlendPixels - blendAtQueue;
  CHECK(cyclesDelta > 0, "per-draw finish observed texture cycles (%u)", cyclesDelta);
  CHECK(blendDelta > 0, "per-draw finish observed blend pixels (%u)", blendDelta);
  const u32 expectedPcounter = basePcounter + cyclesDelta + (u32)(blendDelta * (1.298 - 0.858));
  CHECK((u32)gpu.io.pcounter == expectedPcounter, "per-draw finish adds exact texture timing (%u != %u)",
    (u32)gpu.io.pcounter, expectedPcounter);
  pumpIdle();
  CHECK(gpu.renderer.fifo.empty(), "per-draw renderer queue drained");
  CHECK(gpu.renderer.completedSequence.load(std::memory_order_acquire) >= gpu.renderer.workSequence.load(std::memory_order_acquire),
    "all later queued commands completed");
  if(wasVulkan) ares::PlayStation::option("Renderer", "Vulkan");
}

//---------------------------------------------------------------------------------------------------------------
//Threaded concurrency stress

auto testThreadedStress() -> void {
  resetGpu();
  setVramPattern();
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  clearScreen(0);

  std::atomic<bool> done{false};
  std::atomic<u64> progress{0};
  std::thread watchdog([&]() {
    u32 quiet = 0;
    u64 last = ~0ull;
    while(!done.load(std::memory_order_relaxed)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      u64 now = progress.load(std::memory_order_relaxed);
      if(now == last) {
        if(++quiet >= 300) {
          std::printf("  FAIL stress stalled (no progress for 30 s)\n");
          std::fflush(stdout);
          std::_Exit(1);
        }
      } else {
        quiet = 0;
        last = now;
      }
    }
  });

  Digest trace;
  auto flowWrite = [&](u32 word) {
    if(gpu.fifo.size() >= 12) pumpIdle();
    gpu.writeGP0(word);
  };

  //rapid textured draws and fills: destinations and fill regions are disjoint, so VRAM output is deterministic
  //regardless of the host scheduling between the GPU and renderer threads
  for(u32 iteration = 0; iteration < 240; iteration++) {
    u32 depth = iteration % 3;
    u32 semi = (iteration / 3) % 4;
    bool alpha = (iteration & 1) == 0;
    bool raw = (iteration % 3) == 1;
    bool dither = (iteration % 4) < 2;
    bool flipX = (iteration % 7) == 0;
    bool flipY = (iteration % 11) == 0;
    u32 e1 = 0xe1000000u
      | ((semi & 3) << 5)
      | ((depth & 3) << 7)
      | ((dither ? 1u : 0u) << 9)
      | ((flipX ? 1u : 0u) << 12)
      | ((flipY ? 1u : 0u) << 13);
    flowWrite(e1);
    u32 cmd = 0x64u | (raw ? 1u : 0u) | (alpha ? 2u : 0u);
    u32 x = 8 + (iteration * 17) % 180;
    u32 y = 8 + (iteration * 29) % 96;
    u32 width = ((iteration * 5) % 24) + 2;
    u32 height = ((iteration * 3) % 20) + 2;
    u32 color = colorWord(0x80 + ((iteration * 5) & 0x7f), 0x40 + ((iteration * 3) & 0x7f), 0xc0 - (iteration & 0x3f));
    flowWrite((cmd << 24) | color);
    flowWrite(xyWord(x, y));
    flowWrite(texWord((iteration * 11) & 0xff, (iteration * 7) & 0xff, 0, 400));
    flowWrite(width | (height << 16));
    if((iteration % 5) == 4) {
      u32 fillY = 300 + (iteration & 7);
      flowWrite(0x02000000u | colorWord(0x10 + (iteration & 0x7f), 0x80, 0xf0 - (iteration & 0x1f)));
      flowWrite(xyWord(1008, fillY));
      flowWrite(u32(16) | (u32(4 + (iteration % 5)) << 16));
    }
    if((iteration % 4) == 3) pumpIdle();
    if((iteration % 25) == 24) std::this_thread::yield();
    if((iteration % 60) == 59) std::this_thread::sleep_for(std::chrono::microseconds(200));
    progress.fetch_add(1, std::memory_order_relaxed);
  }
  pumpIdle();
  progress.fetch_add(1, std::memory_order_relaxed);

  //synthetic burst larger than a 4096-entry renderer queue: must yield/wait and drain, never drop or deadlock
  for(u32 iteration = 0; iteration < 20000; iteration++) {
    gpu.writeGP0(0x01000000u);
    if((iteration % 256) == 255) progress.fetch_add(1, std::memory_order_relaxed);
  }
  pumpIdle();
  CHECK(gpu.renderer.fifo.empty(), "stress renderer queue drained after burst");
  CHECK(gpu.renderer.completedSequence.load(std::memory_order_acquire) >= gpu.renderer.workSequence.load(std::memory_order_acquire),
    "stress every queued render completed");
  progress.fetch_add(1, std::memory_order_relaxed);

  //scanout queue path through the scheduler, then a rendered frame
  writeGP1(0x03000000u);
  setDisplayMode(0, false, false, false, false);
  clearScreen(0);
  runSchedulerCallback([&]() { gpu.scanout.queue(); });
  for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
  u64 stressFrameA = fnvFrame(false);
  progress.fetch_add(1, std::memory_order_relaxed);

  //VRAM transfers after syncing: upload, copy and readback inside the scanned display rectangle
  std::vector<u16> block;
  for(u32 index = 0; index < 16 * 4; index++) block.push_back(u16(0xa000 + index * 3));
  upload(64, 64, 16, 4, block);
  submitInitializer({
    0x80000000u,
    xyWord(64, 64),
    xyWord(96, 96),
    u32(16) | (u32(4) << 16),
  });
  submitInitializer({
    0xc0000000u,
    xyWord(96, 96),
    u32(4) | (u32(1) << 16),
  });
  u32 read0 = gpu.readGP0();
  u32 read1 = gpu.readGP0();
  CHECK(read0 == (u32(block[0]) | (u32(block[1]) << 16)), "stress readback word 0");
  CHECK(read1 == (u32(block[2]) | (u32(block[3]) << 16)), "stress readback word 1");
  progress.fetch_add(1, std::memory_order_relaxed);

  //final scanout frame after transfers
  clearScreen(0);
  runSchedulerCallback([&]() { gpu.scanout.queue(); });
  for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
  u64 stressFrameB = fnvFrame(false);
  CHECK(stressFrameA != stressFrameB, "stress transfer inside the display rectangle changes the scanned frame");
  progress.fetch_add(1, std::memory_order_relaxed);

  done.store(true, std::memory_order_relaxed);
  watchdog.join();

  trace.addU64(stressFrameA);
  trace.addU64(stressFrameB);
  trace.addVram();
  trace.addU32(gpu.readGP1());
  record("stress.frameA", stressFrameA);
  record("stress.frameB", stressFrameB);
  record("stress.vram", fnvVram());
  record("stress.trace", trace.value);
}

//---------------------------------------------------------------------------------------------------------------
//Tier 1b differential tests: independent reference models of the baseline rasterizer and scanout formulas.

struct RefColor { u8 r, g, b; };

struct RefVram {
  struct CacheEntry { u32 tag; u16 data[4]; };
  std::vector<u16> data;
  CacheEntry cache[256];
  u16 clut[256];
  u32 textureBlendPixels;

  auto invalidate() -> void {
    for(auto& entry : cache) entry.tag = ~0u;
    textureBlendPixels = 0;
  }
  auto row(u32 y) -> u16* { return data.data() + (y & 511) * 1024; }
  auto row(u32 y) const -> const u16* { return data.data() + (y & 511) * 1024; }
};

static alwaysinline auto refI11(s32 value) -> s32 {
  return ((value & 0x7ff) ^ 0x400) - 0x400;
}

static alwaysinline auto refClamp8(s64 value) -> u8 {
  return value < 0 ? u8(0) : value > 255 ? u8(255) : u8(value);
}

static alwaysinline auto refFromRGB(s32 r, s32 g, s32 b) -> RefColor {
  return {u8(std::clamp(r, 0, 255)), u8(std::clamp(g, 0, 255)), u8(std::clamp(b, 0, 255))};
}

static alwaysinline auto refFrom16(u16 data) -> RefColor {
  u32 r = data >> 0 & 31;
  u32 g = data >> 5 & 31;
  u32 b = data >> 10 & 31;
  return {u8(r << 3 | r >> 2), u8(g << 3 | g >> 2), u8(b << 3 | b >> 2)};
}

static alwaysinline auto refTo16(RefColor c) -> u16 {
  return u16((c.r >> 3) << 0 | (c.g >> 3) << 5 | (c.b >> 3) << 10);
}

static alwaysinline auto refModulate(RefColor texel, RefColor color) -> RefColor {
  texel.r = min(255, (color.r * (texel.r & 0xf8)) >> 7);
  texel.g = min(255, (color.g * (texel.g & 0xf8)) >> 7);
  texel.b = min(255, (color.b * (texel.b & 0xf8)) >> 7);
  return texel;
}

static alwaysinline auto refAlpha(u32 semiTransparency, u16 above, u16 below) -> u16 {
  switch(semiTransparency) {
  case 0: {
    below |= 0x8000;
    return ((above + below) - ((above ^ below) & 0x0421)) >> 1;
  }
  case 1: {
    below &= ~0x8000;
    u32 sum = above + below;
    u32 carry = (sum - ((above ^ below) & 0x8421)) & 0x8420;
    return (sum - carry) | (carry - (carry >> 5));
  }
  case 2: {
    below |= 0x8000;
    above &= ~0x8000;
    u32 diff = below - above + 0x108420;
    u32 borrow = (diff - ((below ^ above) & 0x108420)) & 0x108420;
    return (diff - borrow) & (borrow - (borrow >> 5));
  }
  case 3: {
    above = ((above >> 2) & 0x1ce7) | 0x8000;
    below &= ~0x8000;
    u32 sum = above + below;
    u32 carry = (sum - ((above ^ below) & 0x8421)) & 0x8420;
    return (sum - carry) | (carry - (carry >> 5));
  }
  }
  return above;
}

static alwaysinline auto refDither(RefColor c, s32 x, s32 y) -> RefColor {
  static constexpr s8 table[4][4] = {
    {-4, +0, -3, +1},
    {+2, -2, +3, -1},
    {-3, +1, -4, +0},
    {+3, -1, +2, -2},
  };
  s8 d = table[y & 3][x & 3];
  auto apply = [&](u8 value) -> u8 {
    s32 result = s32(value) + d;
    return u8(result < 0 ? 0 : result > 255 ? 255 : result);
  };
  c.r = apply(c.r);
  c.g = apply(c.g);
  c.b = apply(c.b);
  return c;
}

static void refLoadClut(RefVram& vram, const GPU::Render& cfg) {
  if(cfg.textureDepth >= 2) return;
  u32 count = cfg.textureDepth == 0 ? 16 : 256;
  u32 paletteY = cfg.texturePaletteY & 511;
  u32 paletteX = cfg.texturePaletteX;
  const u16* row = vram.row(paletteY);
  for(u32 index = 0; index < count; index++) {
    vram.clut[index] = row[(paletteX + index) & 1023];
  }
}

static alwaysinline auto refReadTexture(RefVram& vram, const GPU::Render& cfg, u32 byteX, u32 y) -> u16 {
  byteX &= 2047;
  u32 cacheIndex = cfg.textureDepth == 0
    ? ((byteX >> 3) & 0x03) | ((y << 2) & 0xfc)
    : ((byteX >> 3) & 0x07) | ((y << 3) & 0xf8);
  auto& entry = vram.cache[cacheIndex];
  u32 tag = (y << 11) | (byteX & 0x7f8);
  if(entry.tag != tag) {
    u32 base = byteX >> 1 & ~3u;
    if(tag >= 0x100000) {
      entry.data[0] = 0x7fff;
      entry.data[1] = 0x7fff;
      entry.data[2] = 0x7fff;
      entry.data[3] = 0x7fff;
    } else {
      const u16* row = vram.row(y) + base;
      entry.data[0] = row[0];
      entry.data[1] = row[1];
      entry.data[2] = row[2];
      entry.data[3] = row[3];
    }
    entry.tag = tag;
  }
  return entry.data[byteX >> 1 & 3];
}

static alwaysinline auto refTexel(RefVram& vram, const GPU::Render& cfg, s32 px, s32 py, bool checkError) -> u16 {
  u32 tx = u32(px) & 0xff;
  u32 ty = (u32(py) & 0xff) & cfg.texelMaskY | cfg.texelOffsetY;
  if(checkError) {
    if(cfg.texelErrorMask && (tx & cfg.texelErrorMask) == 0) {
      tx = (tx - 1) & 0xff;
      tx = (tx & cfg.texelMaskX | cfg.texelOffsetX) & 0xff;
      if(cfg.textureDepth == 0 && !(tx & 8)) tx = (tx + 1) & 0xff;
    } else {
      tx = (tx & cfg.texelMaskX | cfg.texelOffsetX) & 0xff;
    }
  } else {
    tx = (tx & cfg.texelMaskX | cfg.texelOffsetX) & 0xff;
  }
  if(cfg.textureDepth == 0) {
    u32 byteX = (tx >> 1) + (cfg.texturePageBaseX << 1);
    u16 index = refReadTexture(vram, cfg, byteX, ty + cfg.texturePageBaseY);
    u16 entry = index >> ((byteX & 1) * 8) >> ((tx & 1) * 4) & 15;
    return vram.clut[entry];
  }
  if(cfg.textureDepth == 1) {
    u32 byteX = tx + (cfg.texturePageBaseX << 1);
    u16 index = refReadTexture(vram, cfg, byteX, ty + cfg.texturePageBaseY);
    u16 entry = index >> (byteX & 1) * 8 & 255;
    return vram.clut[entry];
  }
  return refReadTexture(vram, cfg, (tx + cfg.texturePageBaseX) << 1, ty + cfg.texturePageBaseY);
}

static void refPixel(RefVram& vram, const GPU::Render& cfg, u32 flags, s32 x, s32 y,
                     s32 ux, s32 uy, RefColor rgb, u16* destination) {
  if(cfg.interlacedRendering && ((y & 1) == (cfg.activeLineLSB ? 1 : 0))) return;

  RefColor above;
  bool transparent;
  bool maskBit = cfg.forceMaskBit;

  if(flags & GPU::Texture) {
    u16 pixel = refTexel(vram, cfg, ux, uy, (flags & GPU::Rectangle) != 0);
    if(!pixel) return;
    transparent = (pixel >> 15) != 0;
    if((flags & GPU::Alpha) && (flags & GPU::Rectangle)) {
      if(transparent) vram.textureBlendPixels++;
    }
    maskBit = maskBit || transparent;
    if(flags & GPU::Raw) {
      above = refFrom16(pixel);
    } else {
      above = refModulate(refFrom16(pixel), rgb);
    }
  } else {
    transparent = true;
    above = rgb;
  }

  if((flags & GPU::Dither) && cfg.dithering) above = refDither(above, x, y);

  if(!destination) destination = vram.row(y) + (x & 1023);
  u16 input = *destination;
  u16 output = refTo16(above);

  if(flags & GPU::Alpha) {
    if(transparent) output = refAlpha(cfg.semiTransparency, u16(output | 0x8000), input);
  }
  if(!(flags & GPU::Texture)) output &= 0x7fff;

  if(cfg.checkMaskBit && (input & 0x8000)) return;
  *destination = u16(output | (maskBit ? 0x8000 : 0));
}

template<typename Draw>
static void refWriteSpan(RefVram& vram, s32 x, s32 y, s32 width, Draw&& draw) {
  u16 buffer[18];
  s32 pending = 0;
  s32 written = 0;
  s32 rendered = 0;
  s32 batch = 17;
  const s32 tail = (x & 1) ? 2 : 1;
  u16* row = vram.row(y);
  while(rendered < width) {
    s32 count = std::min(batch, width - rendered);
    for(s32 i = 0; i < count; i++) {
      buffer[pending + i] = row[(x + rendered + i) & 1023];
    }
    for(s32 i = 0; i < count; i++) {
      draw(x + rendered + i, &buffer[pending + i]);
    }
    rendered += count;
    pending += count;
    s32 drain = rendered == width ? pending : pending - tail;
    for(s32 i = 0; i < drain; i++) {
      row[(x + written++) & 1023] = buffer[i];
    }
    pending -= drain;
    for(s32 i = 0; i < pending; i++) buffer[i] = buffer[drain + i];
    batch = 16;
  }
}

struct RefDelta { s32 x, y; };

static alwaysinline auto refWeight(GPU::Point a, GPU::Point b, GPU::Point c) -> s32 {
  return (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
}

static alwaysinline auto refDrawableArea(GPU::Point a, GPU::Point b, GPU::Point c) -> s32 {
  GPU::Point vmin{std::min({a.x, b.x, c.x}), std::min({a.y, b.y, c.y})};
  GPU::Point vmax{std::max({a.x, b.x, c.x}), std::max({a.y, b.y, c.y})};
  if(vmax.x - vmin.x >= 1024 || vmax.y - vmin.y >= 512) return 0;
  return refWeight(a, b, c);
}

static auto refDelta(GPU::Point a, GPU::Point b, GPU::Point c, s32 d[3], s32 area) -> RefDelta {
  s64 x = s64(b.y - c.y) * d[0] + s64(c.y - a.y) * d[1] + s64(a.y - b.y) * d[2];
  s64 y = s64(c.x - b.x) * d[0] + s64(a.x - c.x) * d[1] + s64(b.x - a.x) * d[2];
  return {s32((x << 12) / area), s32((y << 12) / area)};
}

static void refTriangle(const GPU::Render& cfg, RefVram& vram, u32 Flags) {
  static constexpr s32 EdgeBits = 20;
  static constexpr s64 EdgeFraction = (1ll << EdgeBits) - 1;
  u32 Dithering = ((
    ((Flags & GPU::Shade) && !((Flags & GPU::Texture) && (Flags & GPU::Raw)))
    || ((Flags & GPU::Texture) && !(Flags & GPU::Raw))
  ) && !(Flags & GPU::Rectangle)) ? GPU::Dither : 0u;
  u32 DrawFlags = Flags | Dithering;

  if(Flags & GPU::Texture) refLoadClut(vram, cfg);

  auto g0 = cfg.v0;
  auto g1 = cfg.v1;
  auto g2 = cfg.v2;

  s32 signedArea = refDrawableArea(g0, g1, g2);
  s32 area = signedArea;
  if(area == 0) return;
  if(area < 0) std::swap(g1, g2), area = -area;

  RefDelta dr{}, dg{}, db{}, du{}, dv{};
  s64 rBase = s64(g0.r) << 12;
  s64 gBase = s64(g0.g) << 12;
  s64 bBase = s64(g0.b) << 12;
  s64 uBase = 0;
  s64 vBase = 0;

  if(Flags & GPU::Shade) {
    s32 r[3] = {g0.r, g1.r, g2.r};
    s32 g[3] = {g0.g, g1.g, g2.g};
    s32 b[3] = {g0.b, g1.b, g2.b};
    dr = refDelta(g0, g1, g2, r, area);
    dg = refDelta(g0, g1, g2, g, area);
    db = refDelta(g0, g1, g2, b, area);
  }

  if(Flags & GPU::Texture) {
    s32 u[3] = {g0.u, g1.u, g2.u};
    s32 v[3] = {g0.v, g1.v, g2.v};
    du = refDelta(g0, g1, g2, u, area);
    dv = refDelta(g0, g1, g2, v, area);
  }

  auto xs0 = cfg.v0, xs1 = cfg.v1, xs2 = cfg.v2;
  if(xs1.y < xs0.y) std::swap(xs0, xs1);
  if(xs2.y < xs1.y) std::swap(xs1, xs2);
  if(xs1.y < xs0.y) std::swap(xs0, xs1);
  if(signedArea < 0) std::swap(xs0, xs2);
  if(xs1.x < xs0.x) std::swap(xs0, xs1);
  if(xs2.x < xs1.x) std::swap(xs1, xs2);
  if(xs1.x < xs0.x) std::swap(xs0, xs1);

  if(Flags & GPU::Shade) {
    rBase = (s64(xs0.r) << 12) + (1 << 11);
    gBase = (s64(xs0.g) << 12) + (1 << 11);
    bBase = (s64(xs0.b) << 12) + (1 << 11);
  }
  if(Flags & GPU::Texture) {
    uBase = (s64(xs0.u) << 12) + (1 << 11);
    vBase = (s64(xs0.v) << 12) + (1 << 11);
  }

  struct Edge {
    s32 y0 = 0;
    s32 y1 = 0;
    s64 x = 0;
    s64 step = 0;
    bool active = false;
  };

  auto makeEdge = [&](GPU::Vertex from, GPU::Vertex to) -> Edge {
    Edge edge;
    if(from.y == to.y) return edge;
    s32 height = std::abs(to.y - from.y);
    edge.y0 = from.y;
    edge.y1 = to.y;
    edge.x = (s64(from.x) << EdgeBits) | EdgeFraction;
    edge.step = (s64(to.x - from.x) << EdgeBits) / height;
    if(edge.step < 0) edge.step--;
    if(to.y < from.y) edge.step = -edge.step;
    edge.active = true;
    return edge;
  };

  auto edgeXAt = [&](Edge edge, s32 y) -> s64 {
    return edge.x + edge.step * (y - edge.y0);
  };

  auto drawSpan = [&](s32 y, s32 xStart, s32 xEnd) -> u32 {
    if(xEnd <= xStart) return 0;
    s32 screenX = refI11(xStart + cfg.drawingAreaOffsetX);
    s32 screenY = refI11(xs0.y + cfg.drawingAreaOffsetY) + (y - xs0.y);
    s32 baseX = refI11(xs0.x + cfg.drawingAreaOffsetX);
    s32 baseY = refI11(xs0.y + cfg.drawingAreaOffsetY);
    s64 rPoint = rBase + s64(dr.x) * (screenX - baseX) + s64(dr.y) * (screenY - baseY);
    s64 gPoint = gBase + s64(dg.x) * (screenX - baseX) + s64(dg.y) * (screenY - baseY);
    s64 bPoint = bBase + s64(db.x) * (screenX - baseX) + s64(db.y) * (screenY - baseY);
    s64 uPoint = uBase + s64(du.x) * (screenX - baseX) + s64(du.y) * (screenY - baseY);
    s64 vPoint = vBase + s64(dv.x) * (screenX - baseX) + s64(dv.y) * (screenY - baseY);

    s32 skip = std::max(0, cfg.drawingAreaOriginX1 - screenX);
    s32 width = std::min(xEnd - xStart - skip, cfg.drawingAreaOriginX2 + 1 - (screenX + skip));
    if(width <= 0 || screenY < cfg.drawingAreaOriginY1 || screenY > cfg.drawingAreaOriginY2) return 0;
    screenX += skip;
    if(Flags & GPU::Shade) {
      rPoint += s64(dr.x) * skip, gPoint += s64(dg.x) * skip, bPoint += s64(db.x) * skip;
    }
    if(Flags & GPU::Texture) {
      uPoint += s64(du.x) * skip, vPoint += s64(dv.x) * skip;
    }
    RefColor flatColor = refFromRGB(g0.r, g0.g, g0.b);
    auto draw = [&](s32 x, u16* destination) {
      RefColor rgb{};
      s32 ux = 0, uy = 0;
      if constexpr(true) {
        if(Flags & GPU::Shade) {
          rgb = refFromRGB(
            refClamp8(rPoint >> 12),
            refClamp8(gPoint >> 12),
            refClamp8(bPoint >> 12)
          );
        } else {
          rgb = flatColor;
        }
      }
      if(Flags & GPU::Texture) {
        ux = s32(uPoint >> 12);
        uy = s32(vPoint >> 12);
      }
      refPixel(vram, cfg, DrawFlags, x, screenY, ux, uy, rgb, destination);
      if(Flags & GPU::Shade) {
        rPoint += dr.x, gPoint += dg.x, bPoint += db.x;
      }
      if(Flags & GPU::Texture) uPoint += du.x, vPoint += dv.x;
    };
    if(Flags & GPU::Texture) {
      refWriteSpan(vram, screenX, screenY, width, draw);
    } else {
      s32 first = screenX;
      for(s32 x = first; x < first + width; x++) draw(x, nullptr);
    }
    return (u32)width;
  };

  auto drawPart = [&](s32 yStart, s32 yEnd, Edge left, Edge right) -> u32 {
    if(yEnd == yStart) return 0;
    u32 pixels = 0;
    bool up = yEnd < yStart;
    s32 step = up ? -1 : 1;
    for(s32 row = yStart; row != yEnd; row += step) {
      s32 y = row - s32(up);
      s64 xa = edgeXAt(left, y);
      s64 xb = edgeXAt(right, y);
      if(xa < xb) {
        pixels += drawSpan(y, s32(xa >> EdgeBits), s32(xb >> EdgeBits));
      }
    }
    return pixels;
  };

  auto t0 = g0, t1 = g1, t2 = g2;
  if(t1.y < t0.y) std::swap(t0, t1);
  if(t2.y < t1.y) std::swap(t1, t2);
  if(t1.y < t0.y) std::swap(t0, t1);

  if(t0.y != t2.y) {
    bool minorLeft = refWeight(t0, t1, t2) < 0;
    auto part = [&](s32 start, s32 end, Edge minor, Edge major) {
      return minorLeft ? drawPart(start, end, minor, major) : drawPart(start, end, major, minor);
    };
    if(xs0.y == t0.y) {
      auto major = makeEdge(t0, t2);
      part(t0.y, t1.y, makeEdge(t0, t1), major);
      part(t1.y, t2.y, makeEdge(t1, t2), major);
    } else if(xs0.y == t2.y) {
      auto major = makeEdge(t2, t0);
      part(t2.y, t1.y, makeEdge(t2, t1), major);
      part(t1.y, t0.y, makeEdge(t1, t0), major);
    } else {
      auto major = makeEdge(t0, t2);
      part(t1.y, t2.y, makeEdge(t1, t2), major);
      part(t1.y, t0.y, makeEdge(t1, t0), major);
    }
  }
}

static void refRectangle(const GPU::Render& cfgIn, RefVram& vram, u32 Flags) {
  if(Flags & GPU::Texture) refLoadClut(vram, cfgIn);
  GPU::Render cfg = cfgIn;

  s32 x0 = refI11(cfg.v0.x + cfg.drawingAreaOffsetX);
  s32 y0 = refI11(cfg.v0.y + cfg.drawingAreaOffsetY);
  s32 x1 = x0 + cfg.size.w;
  s32 y1 = y0 + cfg.size.h;
  if(cfg.size.w == 0 || cfg.size.h == 0) return;
  if(x1 <= cfg.drawingAreaOriginX1 || y1 <= cfg.drawingAreaOriginY1) return;
  if(x0 > cfg.drawingAreaOriginX2 || y0 > cfg.drawingAreaOriginY2) return;

  s32 u = cfg.v0.u;
  s32 v = cfg.v0.v;
  s32 uinc = 1;
  s32 vinc = 1;
  if(Flags & GPU::Texture) {
    cfg.texelErrorMask = !cfg.textureFlipX && (cfg.v0.u & 1) ? (cfg.textureDepth < 2 ? 0x07 : 0x03) : 0;
    if(cfg.textureFlipX) {
      u = cfg.v0.u | 1;
      uinc = -1;
    }
    if(cfg.textureFlipY) {
      vinc = -1;
    }
  }

  s32 xStart = std::max(x0, cfg.drawingAreaOriginX1);
  s32 yStart = std::max(y0, cfg.drawingAreaOriginY1);
  s32 xEnd = std::min(x1, cfg.drawingAreaOriginX2 + 1);
  s32 yEnd = std::min(y1, cfg.drawingAreaOriginY2 + 1);
  if(Flags & GPU::Texture) {
    u += (xStart - x0) * uinc;
    v += (yStart - y0) * vinc;
  }

  RefColor rgb = refFromRGB(cfg.v0.r, cfg.v0.g, cfg.v0.b);
  u32 DrawFlags = Flags | GPU::Rectangle;
  for(s32 y = yStart; y < yEnd; y++) {
    s32 uLine = u;
    if(Flags & GPU::Texture) {
      auto draw = [&](s32 x, u16* destination) {
        refPixel(vram, cfg, DrawFlags, x, y, u8(uLine), u8(v), rgb, destination);
        uLine += uinc;
      };
      refWriteSpan(vram, xStart, y, xEnd - xStart, draw);
    } else {
      for(s32 x = xStart; x < xEnd; x++) {
        refPixel(vram, cfg, DrawFlags, x, y, 0, 0, rgb, nullptr);
      }
    }
    if(Flags & GPU::Texture) v += vinc;
  }
}

auto testColorFrom16Exhaustive() -> void {
  u32 mismatches = 0;
  for(u32 value = 0; value < 65536; value++) {
    u16 data = u16(value);
    u32 r = data >> 0 & 31;
    u32 g = data >> 5 & 31;
    u32 b = data >> 10 & 31;
    u8 expectedR = u8(r << 3 | r >> 2);
    u8 expectedG = u8(g << 3 | g >> 2);
    u8 expectedB = u8(b << 3 | b >> 2);
    GPU::Color color = GPU::Color::from16(data);
    if(color.r != expectedR || color.g != expectedG || color.b != expectedB) {
      mismatches++;
      if(mismatches <= 8) {
        std::printf("  FAIL Color::from16(0x%04x) = (%u,%u,%u), expected (%u,%u,%u)\n",
          value, color.r, color.g, color.b, expectedR, expectedG, expectedB);
      }
    }
  }
  CHECK(mismatches == 0, "Color::from16 matches the table formula for all 65536 inputs (%u mismatches)", mismatches);
  CHECK(GPU::Color::from16(0x0000).r == 0 && GPU::Color::from16(0x7fff).r == 255, "Color::from16 endpoint values");
  CHECK(GPU::Color::from16(0x8000).r == 0 && GPU::Color::from16(0xffff).r == 255, "Color::from16 ignores alpha bit");
}

auto testTier1bRasterizerDifferential() -> void {
  resetGpu();
  gpu.renderer.synchronize();
  hostVramBeginWrite();

  std::vector<u16> base(512 * 1024);
  for(u32 y = 0; y < 512; y++) {
    for(u32 x = 0; x < 1024; x++) {
      u32 v = (x * 0x9e37u + y * 0x85ebu + ((x ^ y) * 0x1f3u) + 0x5a5au) & 0x7fffu;
      if(((x + y * 3) % 7) == 0) v = 0;
      else if(((x * 5 + y * 3) % 13) == 0) v |= 0x8000;
      base[y * 1024 + x] = u16(v);
    }
  }
  std::memcpy(gpu.vram.data, base.data(), base.size() * sizeof(u16));
  RefVram ref;
  ref.data.resize(base.size());
  ref.invalidate();

  u32 differentialCases = 0;
  u32 differentialFailures = 0;

  auto runCase = [&](const char* label, const GPU::Render& cfg, u32 flags, bool rectangle) {
    std::memcpy(gpu.vram.data, base.data(), base.size() * sizeof(u16));
    std::memcpy(ref.data.data(), base.data(), base.size() * sizeof(u16));
    ref.invalidate();
    gpu.invalidateCache();
    gpu.renderer.textureCycles = 0;
    gpu.renderer.textureBlendPixels = 0;
    GPU::Render actual = cfg;
    actual.execute();
    u32 actualBlend = gpu.renderer.textureBlendPixels;
    if(rectangle) refRectangle(cfg, ref, flags);
    else refTriangle(cfg, ref, flags);
    differentialCases++;
    bool same = std::memcmp(gpu.vram.data, ref.data.data(), base.size() * sizeof(u16)) == 0;
    bool blendSame = actualBlend == ref.textureBlendPixels;
    if(!same || !blendSame) {
      differentialFailures++;
      if(differentialFailures <= 8) {
        std::printf("  FAIL Tier 1b differential %s (flags=0x%x rectangle=%d same=%d blend=%u/%u)\n",
          label, flags, rectangle ? 1 : 0, same ? 1 : 0, actualBlend, ref.textureBlendPixels);
        if(!same) {
          for(u32 y = 0; y < 512; y++) {
            for(u32 x = 0; x < 1024; x++) {
              u16 a = gpu.vram2D[y][x];
              u16 b = ref.row(y)[x];
              if(a != b) {
                std::printf("    first diff at (%u,%u): actual=0x%04x ref=0x%04x\n", x, y, a, b);
                y = 512;
                break;
              }
            }
          }
        }
      }
    }
  };

  auto makeConfig = [&](u32 command, u32 semi, u32 depth, bool dither,
                        bool force, bool check, bool flipX, bool flipY,
                        u32 maskX, u32 maskY, u32 offsetX, u32 offsetY) -> GPU::Render {
    GPU::Render cfg;
    cfg.command = command;
    cfg.dithering = dither;
    cfg.interlacedRendering = false;
    cfg.activeLineLSB = false;
    cfg.semiTransparency = semi;
    cfg.checkMaskBit = check;
    cfg.forceMaskBit = force;
    cfg.drawingAreaOriginX1 = 100;
    cfg.drawingAreaOriginY1 = 80;
    cfg.drawingAreaOriginX2 = 163;
    cfg.drawingAreaOriginY2 = 143;
    cfg.drawingAreaOffsetX = 0;
    cfg.drawingAreaOffsetY = 0;
    cfg.textureDepth = depth;
    cfg.texturePageBaseX = 0;
    cfg.texturePageBaseY = 0;
    cfg.texturePaletteX = 0;
    cfg.texturePaletteY = 400;
    cfg.texelMaskX = ~(maskX * 8u);
    cfg.texelMaskY = ~(maskY * 8u);
    cfg.texelOffsetX = (offsetX & maskX) * 8;
    cfg.texelOffsetY = (offsetY & maskY) * 8;
    cfg.texelErrorMask = 0;
    cfg.textureFlipX = flipX;
    cfg.textureFlipY = flipY;
    return cfg;
  };

  auto setTriangle = [&](GPU::Render& cfg, s32 x0, s32 y0, s32 x1, s32 y1, s32 x2, s32 y2) {
    cfg.v0.setPoint(x0, y0).setColor(0xf0, 0x80, 0x40).setTexel(3, 5);
    cfg.v1.setPoint(x1, y1).setColor(0x50, 0xe0, 0xb0).setTexel(61, 37);
    cfg.v2.setPoint(x2, y2).setColor(0x30, 0x70, 0xf0).setTexel(19, 113);
  };

  //Sweep A: full depth x semi-transparency x dither x mask x flip x window cross on a textured alpha triangle.
  struct WindowCase { u32 maskX, maskY, offsetX, offsetY; };
  const WindowCase windowCases[] = {
    {0, 0, 0, 0},
    {3, 2, 5, 3},
  };
  const bool ditherCases[] = {false, true};
  const bool bitCases[] = {false, true};
  for(u32 depth = 0; depth < 3; depth++) {
    for(u32 semi = 0; semi < 4; semi++) {
      for(bool dither : ditherCases) {
        for(u32 maskCombo = 0; maskCombo < 4; maskCombo++) {
          for(u32 flip = 0; flip < 4; flip++) {
            for(u32 wi = 0; wi < 2; wi++) {
              auto cfg = makeConfig(0x26, semi, depth, dither,
                maskCombo & 1, maskCombo & 2, flip & 1, flip & 2,
                windowCases[wi].maskX, windowCases[wi].maskY,
                windowCases[wi].offsetX, windowCases[wi].offsetY);
              cfg.texturePageBaseX = (depth == 2 ? 3 : 0) << 6;
              cfg.texturePageBaseY = (depth == 1 ? 1 : 0) << 8;
              setTriangle(cfg, 96, 76, 178, 96, 118, 158);
              char label[96];
              std::snprintf(label, sizeof(label), "sweepA d%u s%u dith%u m%u f%u w%u",
                depth, semi, dither ? 1u : 0u, maskCombo, flip, wi);
              runCase(label, cfg, GPU::Texture | GPU::Alpha, false);
            }
          }
        }
      }
    }
  }

  //Sweep B: every triangle command flags combination across depths, semi modes, dither and mask bits.
  const u32 triangleCommands[] = {
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
    0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37,
  };
  for(u32 command : triangleCommands) {
    u32 flags = command & 0x7;
    if(command & 0x10) flags |= GPU::Shade;
    bool textured = (flags & GPU::Texture) != 0;
    for(u32 depth = 0; depth < (textured ? 3u : 1u); depth++) {
      for(u32 semi = 0; semi < 4; semi++) {
        for(bool dither : ditherCases) {
          for(u32 maskCombo = 0; maskCombo < 4; maskCombo++) {
            auto cfg = makeConfig(command, semi, depth, dither,
              maskCombo & 1, maskCombo & 2, false, false, 1, 1, 1, 0);
            setTriangle(cfg, 102, 79, 169, 92, 112, 149);
            char label[96];
            std::snprintf(label, sizeof(label), "sweepB cmd%02x d%u s%u dith%u m%u",
              command, depth, semi, dither ? 1u : 0u, maskCombo);
            runCase(label, cfg, flags, false);
          }
        }
      }
    }
  }

  //Sweep C: every rectangle command flags combination across depths, semi modes, masks and flips.
  for(u32 command = 0x60; command <= 0x67; command++) {
    u32 flags = command & 0x7;
    bool textured = (flags & GPU::Texture) != 0;
    for(u32 depth = 0; depth < (textured ? 3u : 1u); depth++) {
      for(u32 semi = 0; semi < 4; semi++) {
        for(u32 maskCombo = 0; maskCombo < 4; maskCombo++) {
          for(u32 flip = 0; flip < (textured ? 4u : 1u); flip++) {
            auto cfg = makeConfig(command, semi, depth, false,
              maskCombo & 1, maskCombo & 2, flip & 1, flip & 2, 3, 2, 5, 3);
            cfg.v0.setPoint(103, 83).setColor(0xc0, 0x60, 0x30).setTexel(5, 7);
            cfg.v1.setPoint(0, 0);
            cfg.v2.setPoint(0, 0);
            cfg.v3.setPoint(0, 0);
            cfg.size.w = 43;
            cfg.size.h = 37;
            char label[96];
            std::snprintf(label, sizeof(label), "sweepC cmd%02x d%u s%u m%u f%u",
              command, depth, semi, maskCombo, flip);
            runCase(label, cfg, flags, true);
          }
        }
      }
    }
  }

  //Sweep D: render-to-texture 17-pixel lookahead boundaries (odd/even x and widths around 17/16 batches).
  const u32 lookaheadWidths[] = {1, 2, 17, 18, 33, 34, 35, 40};
  for(u32 depth = 0; depth < 3; depth++) {
    for(u32 x : {0u, 1u, 2u, 3u, 4u}) {
      for(u32 width : lookaheadWidths) {
        auto cfg = makeConfig(0x66, 2, depth, false, false, false, false, false, 0, 0, 0, 0);
        cfg.drawingAreaOriginX1 = 0;
        cfg.drawingAreaOriginY1 = 0;
        cfg.drawingAreaOriginX2 = 1023;
        cfg.drawingAreaOriginY2 = 511;
        cfg.texturePageBaseX = 0;
        cfg.texturePageBaseY = 0;
        cfg.texturePaletteY = 400;
        cfg.v0.setPoint(s32(x), 0).setColor(0x90, 0xa0, 0xb0).setTexel(0, 0);
        cfg.v1.setPoint(0, 0);
        cfg.v2.setPoint(0, 0);
        cfg.v3.setPoint(0, 0);
        cfg.size.w = width;
        cfg.size.h = 4;
        char label[96];
        std::snprintf(label, sizeof(label), "lookahead d%u x%u w%u", depth, x, width);
        runCase(label, cfg, GPU::Texture | GPU::Alpha, true);
      }
    }
  }

  //Sweep E: edge-wrapping spans at x=1024 and y=512 boundaries, including i11 vertex/offset wrap.
  for(u32 depth = 0; depth < 3; depth++) {
    for(u32 semi = 0; semi < 4; semi++) {
      for(bool dither : ditherCases) {
        for(u32 maskCombo = 0; maskCombo < 4; maskCombo++) {
          for(u32 flip = 0; flip < 4; flip++) {
            auto cfg = makeConfig(0x26, semi, depth, dither,
              maskCombo & 1, maskCombo & 2, flip & 1, flip & 2, 3, 5, 2, 7);
            cfg.drawingAreaOriginX1 = 980;
            cfg.drawingAreaOriginY1 = 480;
            cfg.drawingAreaOriginX2 = 1023;
            cfg.drawingAreaOriginY2 = 560;
            cfg.drawingAreaOffsetX = 17;
            cfg.drawingAreaOffsetY = 29;
            cfg.texturePageBaseX = 12 << 6;
            cfg.texturePageBaseY = (depth == 2 ? 2 : 1) << 8;
            setTriangle(cfg, 300, 270, 1020, 300, 340, 590);
            char label[96];
            std::snprintf(label, sizeof(label), "edgewrap tri d%u s%u dith%u m%u f%u",
              depth, semi, dither ? 1u : 0u, maskCombo, flip);
            runCase(label, cfg, GPU::Texture | GPU::Alpha, false);
          }
        }
      }
    }
  }
  for(u32 depth = 0; depth < 3; depth++) {
    for(u32 semi = 0; semi < 4; semi++) {
      for(u32 maskCombo = 0; maskCombo < 4; maskCombo++) {
        for(u32 flip = 0; flip < 4; flip++) {
          auto rect = makeConfig(0x66, semi, depth, false,
            maskCombo & 1, maskCombo & 2, flip & 1, flip & 2, 3, 5, 2, 7);
          rect.drawingAreaOriginX1 = 990;
          rect.drawingAreaOriginY1 = 500;
          rect.drawingAreaOriginX2 = 1023;
          rect.drawingAreaOriginY2 = 560;
          rect.drawingAreaOffsetX = 0;
          rect.drawingAreaOffsetY = 0;
          rect.v0.setPoint(1004, 498).setColor(0x70, 0x90, 0xc0).setTexel(7, 9);
          rect.v1.setPoint(0, 0);
          rect.v2.setPoint(0, 0);
          rect.v3.setPoint(0, 0);
          rect.size.w = 40;
          rect.size.h = 70;
          char label[96];
          std::snprintf(label, sizeof(label), "edgewrap rect d%u s%u m%u f%u", depth, semi, maskCombo, flip);
          runCase(label, rect, GPU::Texture | GPU::Alpha, true);
        }
      }
    }
  }

  CHECK(differentialCases > 2000, "Tier 1b differential coverage (%u cases)", differentialCases);
  CHECK(differentialFailures == 0, "Tier 1b differential rasterizer parity (%u/%u mismatches)",
    differentialFailures, differentialCases);

  //Steep, wide, negative-slope and degenerate triangles checked against the multiplying edge reference.
  struct EdgeTriangleCase { s32 x0, y0, x1, y1, x2, y2; u32 command; };
  const EdgeTriangleCase edgeCases[] = {
    {100, 10, 101, 500, 102, 200, 0x20},       //steep narrow, upward/downward edges
    {100, 10, 102, 500, 1000, 250, 0x30},      //wide + steep combination, shaded
    {10, 100, 1010, 120, 500, 130, 0x20},      //wide shallow
    {500, 300, 10, 100, 900, 20, 0x20},        //negative slopes, all windings
    {900, 20, 10, 100, 500, 300, 0x30},        //opposite winding, shaded
    {200, 200, 200, 10, 200, 500, 0x20},       //degenerate colinear
    {50, 50, 50, 50, 50, 50, 0x20},            //degenerate point
    {100, 100, 300, 100, 500, 100, 0x20},      //horizontal degenerate
    {20, 300, 1000, 400, 500, 20, 0x20},       //xs0.y == t0.y branch with wide span
    {20, 20, 1000, 400, 500, 300, 0x20},       //other vertex order
    {-1024, 0, 0, 511, 1023, 511, 0x20},       //drawableArea rejects x span >= 1024
  };
  for(const auto& item : edgeCases) {
    for(bool shaded : {false}) {
      (void)shaded;
      auto cfg = makeConfig(item.command, 0, 0, false, false, false, false, false, 0, 0, 0, 0);
      cfg.drawingAreaOriginX1 = 0;
      cfg.drawingAreaOriginY1 = 0;
      cfg.drawingAreaOriginX2 = 1023;
      cfg.drawingAreaOriginY2 = 511;
      setTriangle(cfg, item.x0, item.y0, item.x1, item.y1, item.x2, item.y2);
      u32 flags = (item.command & 0x10) ? GPU::Shade : 0u;
      char label[64];
      std::snprintf(label, sizeof(label), "edges cmd%02x (%d,%d)-(%d,%d)-(%d,%d)",
        item.command, item.x0, item.y0, item.x1, item.y1, item.x2, item.y2);
      runCase(label, cfg, flags, false);
    }
  }

  CHECK(differentialFailures == 0, "Tier 1b edge stepping differential parity (%u failures)", differentialFailures);
  (void)gpu.renderer.textureCycles;
  hostVramEndWrite();
}

auto testScanoutWrapAndExpand() -> void {
  const u32 pitch = GPU::Scanout::OutputPitch;
  const u32 height = GPU::Scanout::OutputHeight;
  const u32 sentinel = 0xdeadbeefu;
  const u32 dividerCases[] = {10, 8, 5, 4, 7};

  auto color15 = [&](u32 sourceY, u32 sourceX) -> u32 {
    return (1u << 24) | (gpu.vram2D[sourceY & 511][(sourceX >> 1) & 1023] & 0x7fff);
  };
  auto color24 = [&](u32 sourceY, u32 sourceX) -> u32 {
    const u8* row = gpu.vram.data + (sourceY & 511) * 2048;
    sourceX &= 2047;
    return u32(row[sourceX]) | u32(row[(sourceX + 1) & 2047]) << 8 | u32(row[(sourceX + 2) & 2047]) << 16;
  };

  for(bool depth24 : {false, true}) {
    for(u32 hr = 0; hr < 5; hr++) {
      for(bool compact : {false, true}) {
        setupScanoutRegisters(hr, false, false, depth24, false, false, false, 1022, 4);
        setVramPattern();
        clearScreen(sentinel);
        if(!compact) gpu.scanout.compactEligible = false;
        for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);

        auto front = gpu.screen->pixels(0);
        std::vector<u32> expected(front.size(), sentinel);
        u32 divider = dividerCases[hr];
        u32 firstX = 512 - 488;
        u32 lastX = 3288 - 488;
        u32 pixelBytes = depth24 ? 3 : 2;
        u32 remaining = (((3072 - 512) / divider) + 2) & ~3u;
        u32 phase0 = 512 % divider;
        for(u32 signalY = 16; signalY < 256; signalY++) {
          u32 sourceY = (4 + (signalY - 16)) & 511;
          u32 targetY = (signalY - 16) * (compact ? 1 : 2);
          if(compact) {
            u32 outX = firstX / divider;
            u32 outEnd = lastX / divider;
            u32 sourcePixel = 0;
            u32 sourceX = (1022 * 2) & 2047;
            while(outX < outEnd && sourcePixel < remaining) {
              expected[targetY * pitch + outX++] = depth24 ? color24(sourceY, sourceX) : color15(sourceY, sourceX);
              sourcePixel++;
              sourceX = (sourceX + pixelBytes) & 2047;
            }
          } else {
            u32 x = firstX;
            u32 sourcePixel = 0;
            u32 sourceX = (1022 * 2) & 2047;
            u32 phase = phase0;
            while(x < lastX && sourcePixel < remaining) {
              u32 color = depth24 ? color24(sourceY, sourceX) : color15(sourceY, sourceX);
              if(phase == 0 && x + divider <= lastX) {
                for(u32 i = 0; i < divider; i++) expected[targetY * pitch + x + i] = color;
                x += divider;
                sourcePixel++;
                sourceX = (sourceX + pixelBytes) & 2047;
                continue;
              }
              u32 run = std::min(divider - phase, lastX - x);
              for(u32 i = 0; i < run; i++) expected[targetY * pitch + x + i] = color;
              x += run;
              phase += run;
              if(phase >= divider) {
                phase -= divider;
                sourcePixel++;
                sourceX = (sourceX + pixelBytes) & 2047;
              }
            }
            if(targetY + 1 < height && x > firstX) {
              std::memcpy(&expected[(targetY + 1) * pitch + firstX],
                &expected[targetY * pitch + firstX], (x - firstX) * sizeof(u32));
            }
          }
        }
        bool same = std::equal(front.begin(), front.end(), expected.begin());
        CHECK(same, "scanout wrap %s divider %u compact=%d", depth24 ? "24bpp" : "15bpp", divider, compact ? 1 : 0);
      }
    }
  }

  //Non-compact divider expansion for every compact divider, progressive and interlace.
  for(u32 hr = 0; hr < 5; hr++) {
    for(bool interlace : {false, true}) {
      u32 divider = dividerCases[hr];
      setupScanoutRegisters(hr, interlace, false, false, interlace, false, false, 1000, 4);
      setVramPattern();
      clearScreen(sentinel);
      gpu.io.field = 0;
      gpu.io.displayField = 0;
      u32 lastY = interlace ? 22 : 247;
      for(u32 signalY = 16; signalY < lastY; signalY++) scanoutLine(signalY);
      auto front = gpu.screen->pixels(0);
      std::vector<u32> compact(front.begin(), front.end());
      u32 compactMaxY = gpu.scanout.compactMaxY;
      gpu.scanout.expandCompactToFull();
      u32 activeWidth = 3288 - 488;
      u32 compactWidth = activeWidth / divider;
      std::vector<u32> expected(front.size(), sentinel);
      if(interlace) {
        for(u32 y = 0; y <= compactMaxY; y++) {
          if(y & 1) continue;
          const u32* src = &compact[y * pitch];
          u32* dst = &expected[y * pitch];
          for(u32 x = 0; x < compactWidth; x++) {
            u32 color = src[x];
            for(u32 i = 0; i < divider; i++) dst[x * divider + i] = color;
          }
        }
      } else {
        for(u32 y = 0; y <= compactMaxY; y++) {
          const u32* src = &compact[y * pitch];
          u32 dstY = y * 2;
          if(dstY >= height) continue;
          u32* dst = &expected[dstY * pitch];
          for(u32 x = 0; x < compactWidth; x++) {
            u32 color = src[x];
            for(u32 i = 0; i < divider; i++) dst[x * divider + i] = color;
          }
          if(dstY + 1 < height) {
            std::memcpy(&expected[(dstY + 1) * pitch], dst, activeWidth * sizeof(u32));
          }
        }
      }
      bool same = std::equal(front.begin(), front.end(), expected.begin());
      CHECK(same, "expandCompactToFull divider %u interlace=%d", divider, interlace ? 1 : 0);
    }
  }
}

//---------------------------------------------------------------------------------------------------------------
//Optional host microbenchmark (PHOBOS_PS1_GPU_BENCH=1): rasterizer triangles and compact scanout.

auto benchCaptureRender(u32 command) -> ares::PlayStation::GPU::Render {
  auto& io = gpu.io;
  ares::PlayStation::GPU::Render render;
  render.command = command;
  render.dithering = io.dithering;
  render.interlacedRendering = io.verticalResolution && io.interlace && !io.drawToDisplay;
  render.activeLineLSB = gpu.displayLineLSB();
  render.semiTransparency = io.semiTransparency;
  render.checkMaskBit = io.checkMaskBit;
  render.forceMaskBit = io.forceMaskBit;
  render.drawingAreaOriginX1 = io.drawingAreaOriginX1;
  render.drawingAreaOriginY1 = io.drawingAreaOriginY1;
  render.drawingAreaOriginX2 = io.drawingAreaOriginX2;
  render.drawingAreaOriginY2 = io.drawingAreaOriginY2;
  render.drawingAreaOffsetX = io.drawingAreaOffsetX;
  render.drawingAreaOffsetY = io.drawingAreaOffsetY;
  render.textureDepth = io.textureDepth;
  render.texturePageBaseX = io.texturePageBaseX << 6;
  render.texturePageBaseY = io.texturePageBaseY << 8 | io.texturePageBaseY2 << 9;
  render.texturePaletteX = io.texturePaletteX << 4;
  render.texturePaletteY = io.texturePaletteY << 0;
  render.texelMaskX = ~(io.textureWindowMaskX * 8);
  render.texelMaskY = ~(io.textureWindowMaskY * 8);
  render.texelOffsetX = (io.textureWindowOffsetX & io.textureWindowMaskX) * 8;
  render.texelOffsetY = (io.textureWindowOffsetY & io.textureWindowMaskY) * 8;
  render.textureFlipX = io.textureFlipX;
  render.textureFlipY = io.textureFlipY;
  return render;
}

auto runHostBenchmark() -> void {
  auto now = []() { return std::chrono::steady_clock::now(); };
  auto elapsedMs = [](auto start, auto end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
  };

  resetGpu();
  clearVram(0x1010);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  gpu.io.texturePaletteX = 0;
  gpu.io.texturePaletteY = 400;
  gpu.io.texturePageBaseX = 0;
  gpu.io.texturePageBaseY = 0;
  gpu.io.texturePageBaseY2 = 0;
  setTextureWindow(0, 0, 0, 0);
  gpu.renderer.synchronize();

  ares::PlayStation::GPU::Vertex a, b, c;
  a.setPoint(40, 20).setColor(0xff, 0x80, 0x40).setTexel(0, 0);
  b.setPoint(980, 120).setColor(0x60, 0xff, 0xc0).setTexel(250, 15);
  c.setPoint(300, 470).setColor(0x40, 0x80, 0xff).setTexel(100, 7);

  const double area = std::abs(double((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y))) * 0.5;

  auto benchTriangle = [&](const char* name, u32 command, u32 semi, u32 depth, bool dither) {
    setDrawMode(semi, depth, dither);
    auto render = benchCaptureRender(command);
    render.v0 = a; render.v1 = b; render.v2 = c;
    const u32 draws = 200;
    gpu.renderer.synchronize();
    double best = 1e30;
    for(u32 trial = 0; trial < 3; trial++) {
      auto start = now();
      for(u32 index = 0; index < draws; index++) gpu.renderer.queue(render);
      gpu.renderer.synchronize();
      auto end = now();
      best = std::min(best, elapsedMs(start, end));
    }
    double nsPerPixel = best * 1.0e6 / (area * draws);
    std::printf("BENCH %-22s %7.2f ms  %6.2f ns/pixel  (%u draws, %.0f px/draw)\n",
      name, best, nsPerPixel, draws, area);
  };

  benchTriangle("triangle<12> 4bpp", 0x34, 0, 0, false);
  benchTriangle("triangle<12> 8bpp", 0x34, 0, 1, false);
  benchTriangle("triangle<12> 15bpp", 0x34, 0, 2, false);
  benchTriangle("triangle<6> 4bpp", 0x26, 0, 0, false);
  benchTriangle("triangle<8> shade", 0x30, 0, 0, false);
  benchTriangle("triangle<8> dither", 0x30, 0, 0, true);

  auto benchScanout = [&](const char* name, bool depth24) {
    setupScanoutRegisters(0, false, false, depth24, false, false, false, 1000, 4);
    setVramPattern();
    clearScreen(0);
    for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
    const u32 frames = 60;
    double best = 1e30;
    for(u32 trial = 0; trial < 3; trial++) {
      auto start = now();
      for(u32 frame = 0; frame < frames; frame++)
        for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
      auto end = now();
      best = std::min(best, elapsedMs(start, end));
    }
    double msPerFrame = best / frames;
    std::printf("BENCH %-22s %7.2f ms  %6.3f ms/frame  (%u frames x 240 lines)\n",
      name, best, msPerFrame, frames);
  };

  benchScanout("scanout 15bpp compact", false);
  benchScanout("scanout 24bpp compact", true);

  //Track 4b GPU-completed mixed-scene throughput (disjoint + overlapping + textured + alphaRect + mid-frame
  //1-row CPU uploads), reporting exact submits/renderPasses/barriers/uploadKB for Software and Vulkan 1x/2x/4x.
  auto mixedScene = [&]() {
    std::vector<ares::PlayStation::GPU::Render> scene;
    scene.reserve(2400);
    auto configureIo = [&](u32 semi, u32 depth, bool dither) {
      gpu.io.semiTransparency = semi;
      gpu.io.textureDepth = depth;
      gpu.io.dithering = dither ? 1 : 0;
      gpu.io.texturePageBaseX = 0;
      gpu.io.texturePageBaseY = 0;
      gpu.io.texturePageBaseY2 = 0;
      gpu.io.textureFlipX = 0;
      gpu.io.textureFlipY = 0;
      gpu.io.texturePaletteX = 0;
      gpu.io.texturePaletteY = 440;
    };
    configureIo(0, 0, false);
    for(u32 i = 0; i < 800; i++) {
      u32 cx = i % 40, cy = i / 40;
      s32 x = 12 + (s32)cx * 24, y = 8 + (s32)cy * 15;
      auto render = benchCaptureRender(0x20);
      u8 cr = u8((20 + cx * 5) & 0xff), cg = u8((40 + cy * 7) & 0xff), cb = u8((80 + i) & 0xff);
      render.v0 = ares::PlayStation::GPU::Vertex().setColor(cr, cg, cb).setPoint(x, y);
      render.v1 = render.v0; render.v1.setPoint(x + 10 + (s32)(i % 5), y + 3 + (s32)(i % 3));
      render.v2 = render.v0; render.v2.setPoint(x + 3 + (s32)(i % 4), y + 9 + (s32)(i % 5));
      scene.push_back(render);
    }
    configureIo(0, 0, false);
    for(u32 i = 0; i < 500; i++) {
      u32 cx = i % 30, cy = i / 30;
      s32 x = 18 + (s32)cx * 30, y = 18 + (s32)cy * 18;
      auto render = benchCaptureRender(0x30);
      render.v0 = ares::PlayStation::GPU::Vertex().setColor(0x90, 0x40, 0x30).setPoint(x, y);
      render.v1 = ares::PlayStation::GPU::Vertex().setColor(0x30, 0x90, 0x40).setPoint(x + 12 + (s32)(i % 6), y + 4);
      render.v2 = ares::PlayStation::GPU::Vertex().setColor(0x40, 0x30, 0xa0).setPoint(x + 5, y + 12 + (s32)(i % 4));
      scene.push_back(render);
    }
    for(u32 i = 0; i < 500; i++) {
      u32 depth = i % 3;
      configureIo(0, depth, false);
      u32 cx = i % 25, cy = i / 25;
      s32 x = 24 + (s32)cx * 36, y = 30 + (s32)cy * 20;
      auto render = benchCaptureRender(0x24);
      render.v0 = ares::PlayStation::GPU::Vertex().setColor(0xc0, 0x90, 0x50)
        .setPoint(x, y).setTexel(1 + (i % 7) * 11, 1 + (i % 4) * 3);
      render.v1 = render.v0; render.v1.setPoint(x + 16 + (s32)(i % 5), y + 2);
        render.v1.setTexel(120 + (i % 5) * 17, 2 + (i % 5) * 2);
      render.v2 = render.v0; render.v2.setPoint(x + 4, y + 14 + (s32)(i % 5));
        render.v2.setTexel(20 + (i % 7) * 9, 12);
      scene.push_back(render);
    }
    for(u32 i = 0; i < 100; i++) {
      configureIo(0, i % 3, false);
      u32 cx = i % 10, cy = i / 10;
      s32 x = 40 + (s32)cx * 60, y = 30 + (s32)cy * 40;
      auto render = benchCaptureRender(0x2c);
      render.v0 = ares::PlayStation::GPU::Vertex().setColor(0x80, 0xc0, 0x60)
        .setPoint(x, y).setTexel(2, 2);
      render.v1 = render.v0; render.v1.setPoint(x + 22, y + 3).setTexel(100, 3);
      render.v2 = render.v0; render.v2.setPoint(x + 20, y + 19).setTexel(100, 12);
      render.v3 = render.v0; render.v3.setPoint(x + 1, y + 17).setTexel(4, 14);
      scene.push_back(render);
    }
    for(u32 i = 0; i < 64; i++) {
      configureIo(i % 4, 0, false);
      auto render = benchCaptureRender(0x62);
      u8 cr = u8(0x30 + i * 3), cg = u8(0x80 + (i % 7) * 9), cb = u8(0xc0 - i * 2);
      render.v0 = ares::PlayStation::GPU::Vertex().setColor(cr, cg, cb)
        .setPoint(180 + (s32)(i % 8) * 12, 130 + (s32)(i / 8) * 8);
      render.size = ares::PlayStation::GPU::Size().setSize(64, 48);
      scene.push_back(render);
    }
    for(u32 i = 0; i < 32; i++) {
      configureIo(1 + (i % 2), i % 3, false);
      auto render = benchCaptureRender(0x66);
      render.v0 = ares::PlayStation::GPU::Vertex()
        .setColor(0xa0, 0x60 + (i % 5) * 10, 0xe0 - i * 3)
        .setPoint(200 + (s32)(i % 8) * 10, 140 + (s32)(i / 8) * 6)
        .setTexel(1 + (i % 5), 2 + (i % 3));
      render.size = ares::PlayStation::GPU::Size().setSize(48, 32);
      scene.push_back(render);
    }
    return scene;
  };
  auto runMixedMode = [&](const char* label, bool vulkan, u32 scale) {
    ares::PlayStation::option("Internal Resolution", nall::string{scale});
    resetGpu();
    clearVram(0);
    uploadTextureFixture();
    {
      //Keep the mixed scene's palette clear of its draw bounding boxes (y<=427): the benchmark is
      //about mixed geometry/fill/upload throughput; deliberate render-to-texture/CLUT hazards are
      //covered by the hardware feature suite.
      std::vector<u16> cluts;
      for(u32 x = 0; x < 256; x++) cluts.push_back(gpu.vram2D[400][x]);
      upload(0, 440, 256, 1, cluts);
    }
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setTextureWindow(0, 0, 0, 0);
    gpu.io.texturePaletteX = 0;
    gpu.io.texturePaletteY = 440;
    auto scene = mixedScene();
    const size_t split = 800;  //mid-frame 1-row host texture upload after the flat triangle pass
    gpu.renderer.synchronize();
    auto runFrame = [&]() {
      for(size_t i = 0; i < split; i++) gpu.renderer.queue(scene[i]);
      gpu.vramHostPrepareWrite(0, 480, 1024, 1);
      for(u32 x = 0; x < 1024; x++) gpu.vram2D[480][x] = u16((x * 0x1357u + 0x2468u) & 0x7fff);
      gpu.vramHostModifiedRect(0, 480, 1024, 1);
      for(size_t i = split; i < scene.size(); i++) gpu.renderer.queue(scene[i]);
      if(vulkan) gpu.vulkanWaitAllSubmitted();
      else gpu.renderer.synchronize();
    };
    for(u32 warm = 0; warm < 2; warm++) runFrame();
    if(vulkan) gpu.vulkanResetStats();
    const u32 frames = 20;
    auto start = now();
    for(u32 frame = 0; frame < frames; frame++) runFrame();
    auto end = now();
    double totalMs = elapsedMs(start, end);
    double msPerFrame = totalMs / frames;
    double fps = msPerFrame > 0 ? 1000.0 / msPerFrame : 0.0;
    if(vulkan) {
      auto st = gpu.vulkanStats();
      std::printf("BENCH %-22s %7.2f ms/frame %6.1f FPS  (%u frames) submits=%llu renderPasses=%llu barriers=%llu uploadKB=%llu "
                  "fenceWaitUs=%llu hostSyncs=%llu fullUploads=%llu rowUploads=%llu alphaFlushes=%llu swFallbacks=%llu\n",
                  label, msPerFrame, fps, frames,
                  (unsigned long long)st.submits, (unsigned long long)st.renderPasses,
                  (unsigned long long)st.barriers, (unsigned long long)st.uploadKB,
                  (unsigned long long)st.fenceWaitUs, (unsigned long long)st.hostSyncs,
                  (unsigned long long)st.fullUploads, (unsigned long long)st.rowUploads,
                  (unsigned long long)st.alphaFlushes, (unsigned long long)st.swFallbacks);
    } else {
      std::printf("BENCH %-22s %7.2f ms/frame %6.1f FPS  (%u frames) submits=0 renderPasses=0 barriers=0 uploadKB=0\n",
                  label, msPerFrame, fps, frames);
    }
  };
  if(gpu.rendererVulkanActive()) {
    runMixedMode("mixed Vulkan 1x", true, 1);
    runMixedMode("mixed Vulkan 2x", true, 2);
    runMixedMode("mixed Vulkan 4x", true, 4);
    if(const char* filterBench = std::getenv("PHOBOS_PS1_GPU_BENCH_FILTER"); filterBench && filterBench[0] && filterBench[0] != '0') {
      ares::PlayStation::setTextureFiltering(1, 0);
      runMixedMode("mixed VK 4x Bilinear", true, 4);
      for(u32 cap : {4u, 8u, 16u}) {
        char label[48];
        std::snprintf(label, sizeof(label), "mixed VK 4x Aniso %ux", cap);
        ares::PlayStation::setTextureFiltering(1, cap);
        runMixedMode(label, true, 4);
      }
      ares::PlayStation::setTextureFiltering(0, 0);
    }
    ares::PlayStation::option("Internal Resolution", nall::string{1});
  } else {
    runMixedMode("mixed Software 1x", false, 1);
  }
}


//---------------------------------------------------------------------------------------------------------------
//Dedicated Vulkan backend tests (run in Vulkan mode): feature parity vs Software, GPU scanout parity, save-state
//wire/cross-load parity, Run-Ahead automatic Software fallback, device-lost and forced-init-failure fallbacks.

auto setRenderer(bool vulkan) -> void {
  ares::PlayStation::option("Renderer", vulkan ? "Vulkan" : "Software");
}

auto featureScenario(u32 kind) -> void {
  clearVram(0x1010);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  if(kind == 0) {
    //All four semi-transparency modes, 4/8/15bpp CLUTs, textured alpha rectangles, untextured alpha rects,
    //and force/check mask bits.
    for(u32 semi = 0; semi < 4; semi++) {
      u32 depth = semi % 3;
      setDrawMode(semi, depth, false);
      submitWords({0x66000000u | colorWord(0x80 + semi * 16, 0x40, 0xc0 - semi * 16),
        xyWord(30 + semi * 34, 120 + depth * 18), texWord(2 + semi, 3 + semi), u32(26) | (u32(16) << 16)});
      submitWords({0x62000000u | colorWord(0x20, 0x80 + semi * 12, 0x40),
        xyWord(200 + semi * 28, 80), u32(9) | (u32(13) << 16)});
      submitWords({0x7a000000u | colorWord(0x40, 0x60, 0xc0),
        xyWord(220 + semi * 20, 130 + semi * 7)});
    }
    setMaskBits(true, true);
    setDrawMode(0, 0, false);
    submitWords({0x66000000u | colorWord(0xa0, 0x80, 0x50), xyWord(48, 200), texWord(5, 4), u32(28) | (u32(14) << 16)});
    submitWords({0x60000000u | colorWord(0x50, 0xc0, 0xa0), xyWord(120, 200), u32(20) | (u32(10) << 16)});
    setMaskBits(true, false);
    submitWords({0x74000000u | colorWord(0x90, 0x30, 0xf0), xyWord(48, 220), texWord(1, 2)});
    setMaskBits(false, true);
    submitWords({0x64000000u | colorWord(0x30, 0xa0, 0x90), xyWord(80, 240), texWord(7, 6), u32(22) | (u32(12) << 16)});
    setMaskBits(false, false);
  } else if(kind == 1) {
    //Gouraud modulation + 4x4 dithering on shaded triangles/quads and textured triangles (4/8/15bpp).
    for(bool dither : {false, true}) {
      setDrawMode(0, 0, dither);
      submitWords({0x30000000u | colorWord(0x85, 0x43, 0x27), xyWord(40, 40),
        colorWord(0x9b, 0x77, 0x35), xyWord(150, 55), colorWord(0x63, 0x89, 0xab), xyWord(70, 150)});
      submitWords({0x38000000u | colorWord(0x90, 0x20, 0x30), xyWord(180, 180),
        colorWord(0x20, 0x90, 0x40), xyWord(300, 190), colorWord(0x30, 0x40, 0xa0), xyWord(200, 280),
        colorWord(0xa0, 0x90, 0x20), xyWord(320, 270)});
      for(u32 depth = 0; depth < 3; depth++) {
        setDrawMode(depth % 4, depth, dither);
        submitWords({0x36000000u | colorWord(0x90, 0x70, 0x50), xyWord(80, 80), texWord(1, 2),
          colorWord(0xa0, 0x80, 0x60), xyWord(150, 95), pageWord(3, 2, 0, 0, depth % 4, depth),
          colorWord(0x50, 0x90, 0x70), xyWord(95, 165), (5) | (4 << 8)});
      }
    }
  } else if(kind == 2) {
    //Texture windows, flips, error masks, raw/modulated 4/8/15bpp rectangles.
    setVramPattern();
    uploadTextureFixture();
    const u32 windows[3][4] = {{0, 0, 0, 0}, {3, 2, 5, 3}, {31, 31, 0, 0}};
    for(u32 depth = 0; depth < 3; depth++) {
      for(u32 w = 0; w < 3; w++) {
        setTextureWindow(windows[w][0], windows[w][1], windows[w][2], windows[w][3]);
        for(u32 flip = 0; flip < 4; flip++) {
          bool fx = flip & 1, fy = flip & 2;
          setDrawMode((depth + flip) % 4, depth, false, false, fx, fy);
          u32 cmd = (flip & 2) ? 0x65000000u : 0x64000000u;  //raw / modulated textured rectangle
          submitWords({cmd | colorWord(0x90, 0xc0, 0x60),
            xyWord(40 + w * 30 + flip * 16, 160 + depth * 22 + w * 8),
            texWord(1 + (flip & 1) + w * 5, 2 + depth + w * 3), u32(22 + w * 4) | (u32(12 + depth * 2) << 16)});
          submitWords({0x66000000u | colorWord(0x80 - w * 10, 0x60 + depth * 20, 0xc0),
            xyWord(260 + w * 36 + flip * 7, 180 + depth * 24),
            texWord(3 + flip * 3, 1 + w * 4), u32(18) | (u32(10) << 16)});
        }
      }
    }
    setTextureWindow(0, 0, 0, 0);
  } else if(kind == 3) {
    //Self-referential render-to-texture across the 17-pixel lookahead batches (software fallback path).
    for(u32 depth = 0; depth < 3; depth++) {
      setDrawMode(0, depth, false);
      for(u32 width : {17u, 18u, 34u, 40u}) {
        submitWords({0x64000000u | colorWord(0x80, 0x80, 0x80), xyWord(0, 0), texWord(0, 0),
          width | (u32(4) << 16)});
      }
      submitWords({0x26000000u | colorWord(0x80, 0x80, 0x80), xyWord(0, 0), texWord(0, 0),
        xyWord(39, 0), pageWord(0, 3, 0, 0, 0, depth), xyWord(0, 3), lowUV(0, 3)});
    }
  } else if(kind == 4) {
    //Lines, polylines, clipped shaded quads and primitive variants.
    setDrawMode(0, 0, false);
    submitWords({0x40000000u | colorWord(0xf8, 0x40, 0x80), xyWord(10, 20), xyWord(120, 20)});
    submitWords({0x50000000u | colorWord(0xf8, 0x20, 0x20), xyWord(10, 60),
      colorWord(0x20, 0xf8, 0x20), xyWord(140, 85)});
    for(u32 semi = 0; semi < 4; semi++) {
      setDrawMode(semi, 0, false);
      submitWords({0x4a000000u | colorWord(0x40, 0xf8, 0x80), xyWord(100, 100 + semi * 16),
        xyWord(140, 112 + semi * 16), xyWord(180, 100 + semi * 16), 0x50005000u});
    }
    setDrawArea(30, 20, 180, 140);
    setDrawOffset(7, 5);
    setDrawMode(2, 0, true);
    submitWords({0x3a000000u | colorWord(0x90, 0x70, 0x50), xyWord(20, 200),
      colorWord(0xa0, 0x80, 0x60), xyWord(150, 210), colorWord(0x50, 0x90, 0x70), xyWord(60, 300),
      colorWord(0x20, 0x50, 0xa0), xyWord(180, 280)});
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
  }
  pumpIdle();
}

auto featureHash() -> u64 {
  gpu.vramSyncToHostIfDirty();
  Digest digest;
  digest.addVram();
  digest.addU32((u32)gpu.io.pcounter);
  digest.addU32(gpu.readGP1());
  digest.addU32(gpu.renderer.textureCycles);
  digest.addU32(gpu.renderer.textureBlendPixels);
  return digest.value;
}

auto featureVramHash() -> u64 {
  gpu.vramSyncToHostIfDirty();
  Digest digest;
  digest.addVram();
  return digest.value;
}

auto runFeatureMode(bool vulkan, u32 kind) -> u64 {
  setRenderer(vulkan);
  resetGpu();
  featureScenario(kind);
  return featureHash();
}


auto testVulkanFeatureParity() -> void {
  CHECK(gpu.rendererVulkanActive(), "Vulkan feature tests run with the Vulkan backend active");
  const char* labels[5] = {"semi-0..3/mask/CLUT 4-8-15bpp", "Gouraud+dither", "texture windows/flips/error mask/raw",
                           "render-to-texture overlap fallback", "lines/polylines/clipped quads"};
  for(u32 kind = 0; kind < 5; kind++) {
    if(kind == 3) {
      //Kind 3 exercises same-draw VRAM aliasing; hardware color-attachment semantics intentionally follow
      //the live resolved VRAM rather than Software's stale texture-cache lines. It is covered by
      //testVulkanHardwareRenderToTextureHazard() instead.
      continue;
    }
    setRenderer(true); resetGpu(); featureScenario(kind);
    u64 vkHash = featureVramHash();
    CHECK(gpu.rendererVulkanActive(), "kind %u ran on Vulkan", kind);
    setRenderer(false); resetGpu(); featureScenario(kind);
    u64 swHash = featureVramHash();
    CHECK(vkHash == swHash, "Vulkan vs Software feature VRAM parity (%s): 0x%016llx != 0x%016llx",
      labels[kind], (unsigned long long)vkHash, (unsigned long long)swHash);
    setRenderer(true);
  }
}

auto scanoutGpuSetup(u32 hres, bool vres, bool vm, bool depth24, bool interlace, bool disabled, u32 startY) -> void {
  resetGpu();
  u32 data = (hres & 3) | ((vres ? 1u : 0u) << 2) | ((vm ? 1u : 0u) << 3) | ((depth24 ? 1u : 0u) << 4) |
             ((interlace ? 1u : 0u) << 5) | ((hres & 4) ? (1u << 6) : 0u);
  writeGP1(0x08000000u | data);
  while(gpu.io.dividerClocks) gpu.advanceDivider();
  writeGP1(0x03000000u | (disabled ? 1u : 0u));
  writeGP1(0x05000000u | (u32(startY) << 10));
  writeGP1(0x06000000u | 512u | (3072u << 12));
  writeGP1(0x07000000u | 16u | (256u << 10));
  gpu.scanout.interlace = gpu.io.interlace;
  gpu.scanout.interleaved = gpu.io.verticalResolution && gpu.io.interlace;
  gpu.scanout.pal = gpu.io.videoMode;
  gpu.scanout.rangeY1 = gpu.io.displayRangeY1;
  gpu.scanout.rangeY2 = gpu.io.displayRangeY2;
  gpu.io.field = 0;
  gpu.io.displayField = 0;
  gpu.io.vcounter = 16;
  gpu.io.hcounter = 0;
  gpu.scanout.compactEligible = false;
  gpu.scanout.compactDivider = 0;
  gpu.scanout.compactMaxY = 0;
}

auto setPs1Scale(u32 scale) -> void;

//Comprehensive hardware-feature parity and hazard suite (Track 5). Scenarios avoid Software's
//stale texture-cache aliasing so Vulkan's hardware colour-attachment results are directly comparable.
auto testVulkanHardwareParitySuite() -> void {
  auto parity = [&](const char* name, const std::function<void()>& setup) -> u64 {
    setRenderer(false);
    resetGpu();
    setup();
    pumpIdle();
    u64 sw = featureVramHash();
    setRenderer(true);
    resetGpu();
    setup();
    pumpIdle();
    CHECK(gpu.rendererVulkanActive(), "%s: ran on Vulkan", name);
    u64 vk = featureVramHash();
    CHECK(vk == sw, "%s: Vulkan VRAM matches Software (0x%016llx != 0x%016llx)", name,
          (unsigned long long)vk, (unsigned long long)sw);
    return vk;
  };

  //Flat/Gouraud triangles and quads, 4x4 dithering on triangles/quads and never on rectangles,
  //adjacent-triangle zero-seam and >1023/>511 degenerate discards.
  parity("flat/Gouraud triangles+quads+dither", []() {
    clearVram(0x2020);
    uploadTextureFixture();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(1, 2);
    setMaskBits(false, false);
    setDrawMode(0, 0, false);
    submitWords({0x20000000u | colorWord(0xf8, 0x20, 0x40), xyWord(10, 10), xyWord(120, 20), xyWord(40, 110)});
    submitWords({0x30000000u | colorWord(0xf8, 0x20, 0x40), xyWord(150, 20),
      colorWord(0x20, 0xf8, 0x40), xyWord(260, 35), colorWord(0x20, 0x40, 0xf8), xyWord(170, 120)});
    submitWords({0x28000000u | colorWord(0x80, 0xc0, 0xf0), xyWord(300, 30), xyWord(380, 40),
      xyWord(320, 110), xyWord(400, 120)});
    setDrawMode(0, 0, true);
    submitWords({0x38000000u | colorWord(0x90, 0x20, 0x30), xyWord(430, 30),
      colorWord(0x20, 0x90, 0x40), xyWord(540, 45), colorWord(0x30, 0x40, 0xa0), xyWord(450, 130),
      colorWord(0xa0, 0x90, 0x20), xyWord(560, 140)});
    //Rectangles ignore the dithering bit.
    submitWords({0x60000000u | colorWord(0x85, 0x43, 0x27), xyWord(600, 30), u32(16) | (u32(16) << 16)});
    //Wound/adjacent triangles forming a quad with no seam and matching Software.
    clearVram(0x4040);
    setDrawMode(0, 0, false);
    submitWords({0x20000000u | colorWord(0x20, 0x60, 0xc0), xyWord(100, 100), xyWord(160, 100), xyWord(160, 160)});
    submitWords({0x20000000u | colorWord(0x20, 0x60, 0xc0), xyWord(100, 100), xyWord(160, 160), xyWord(100, 160)});
    //Oversized primitives are discarded (>1023 horizontal / >511 vertical).
    u64 before = featureVramHash();
    submitWords({0x20000000u | colorWord(0xf8, 0xf8, 0x20), xyWord(-10, 0), xyWord(1020, 0), xyWord(0, 400)});
    submitWords({0x40000000u | colorWord(0xf8, 0x28, 0xf8), xyWord(-1024, 10), xyWord(1000, 10)});
    CHECK(featureVramHash() == before, ">1023/>511 primitives leave VRAM untouched");
  });
  //Explicit seam check: the two triangles cover the whole 60x60 square.
  {
    setRenderer(true); resetGpu(); clearVram(0x4040);
    setDrawArea(0, 0, 1023, 511); setDrawOffset(0, 0); setMaskBits(false, false); setDrawMode(0, 0, false);
    submitWords({0x20000000u | colorWord(0x20, 0x60, 0xc0), xyWord(100, 100), xyWord(160, 100), xyWord(160, 160)});
    submitWords({0x20000000u | colorWord(0x20, 0x60, 0xc0), xyWord(100, 100), xyWord(160, 160), xyWord(100, 160)});
    pumpIdle();
    u16 want = to16Color(0x20, 0x60, 0xc0);
    u32 holes = 0;
    for(u32 y = 100; y < 160; y++) for(u32 x = 100; x < 160; x++) if(readVramPixel(x, y) != want) holes++;
    CHECK(holes == 0, "adjacent triangles have no seam (%u holes)", holes);
  }

  //All four semi-transparency modes, textured with mixed stp=0/opaque and stp=1/semi texels,
  //untextured semi rectangles, and mask bits with check/force and blend preservation.
  parity("semi0..3 textured mixed stp + untextured + mask bits", []() {
    clearVram(0x1010);
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    //Texture page 0: 16x16 15bpp with opaque, transparent (bit15) and 0x0000 discard texels.
    hostVramBeginWrite();
    for(u32 y = 0; y < 16; y++)
      for(u32 x = 0; x < 16; x++) {
        u16 p = to16Color((x * 13 + 24) & 0xf8, (y * 17 + 16) & 0xf8, ((x + y) * 11 + 32) & 0xf8);
        if((x + y) % 7 == 0) p = 0;
        else if((x + y) % 3 == 0) p |= 0x8000;
        gpu.vram2D[y][x] = p;
      }
    for(u32 i = 0; i < 256; i++) gpu.vram2D[400][i] = u16((i * 37 + 0x123) & 0x7fff);
    hostVramEndWrite();
    pumpIdle();
    for(u32 semi = 0; semi < 4; semi++) {
      setDrawMode(semi, 2, false, false, false, false, 0, 0);
      //Backdrop then mixed-stp textured rectangle.
      setMaskBits(false, false);
      if(semi == 0) {
        setDrawMode(0, 0, false);
        submitWords({0x60000000u | colorWord(0x40, 0x80, 0xc0), xyWord(20, 20), u32(40) | (u32(40) << 16)});
        setDrawMode(0, 2, false, false, false, false, 0, 0);
      }
      submitWords({0x66000000u | colorWord(0xa0, 0x70, 0x50), xyWord(30, 30), texWord(0, 0, 0, 400),
        u32(20) | (u32(20) << 16)});
      //Untextured semi-transparent rectangle over a solid background.
      setDrawMode(semi, 0, false);
      submitWords({0x62000000u | colorWord(0x20, 0x80, 0x40), xyWord(120 + semi * 24, 30),
        u32(16) | (u32(12) << 16)});
      //Mask bit: force mask, then check-mask draw must preserve masked pixels and write unmasked.
      setMaskBits(true, true);
      setDrawMode(0, 0, false);
      submitWords({0x60000000u | colorWord(0xf8, 0x20, 0x20), xyWord(220 + semi * 18, 60), u32(8) | (u32(8) << 16)});
      setMaskBits(false, true);
      submitWords({0x60000000u | colorWord(0x20, 0xf8, 0x20), xyWord(222 + semi * 18, 62), u32(16) | (u32(16) << 16)});
      setMaskBits(true, true);
      submitWords({0x66000000u | colorWord(0x30, 0xa0, 0x90), xyWord(100 + semi * 20, 140),
        texWord(4, 5, 0, 400), u32(16) | (u32(16) << 16)});
      setMaskBits(false, false);
      //Mask preservation during alpha blend: an existing destination mask=1 must survive check.
      setDrawMode(0, 0, false);
      submitWords({0x62000000u | colorWord(0x80, 0x40, 0x20), xyWord(300, 160), u32(16) | (u32(8) << 16)});
    }
  });

  //Texture windows/flips/error mask/raw vs modulated 4/8/15bpp and 0x0000 texel discard.
  parity("textures 4/8/15bpp windows flips raw/modulated", []() {
    clearVram(0x3030);
    uploadTextureFixture();
    setVramPattern();
    uploadTextureFixture();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    for(u32 depth = 0; depth < 3; depth++) {
      for(u32 w = 0; w < 2; w++) {
        const u32 windows[2][4] = {{0, 0, 0, 0}, {3, 2, 5, 3}};
        setTextureWindow(windows[w][0], windows[w][1], windows[w][2], windows[w][3]);
        for(bool raw : {false, true}) {
          setDrawMode(depth % 4, depth, w != 0, false, (w ^ depth) & 1, (w + depth) & 1, 0, 0);
          submitWords({(raw ? 0x65000000u : 0x64000000u) | colorWord(0xc0, 0x90, 0x50),
            xyWord(40 + depth * 30 + w * 20, 100 + raw * 40 + w * 10),
            texWord(1 + w + depth * 3, 2 + depth + w * 2, 0, 400),
            u32(22) | (u32(12) << 16)});
        }
      }
    }
    setTextureWindow(0, 0, 0, 0);
  });

  //Lines, polylines, clipping and offset with hardware quads.
  parity("lines/polylines/clipping/offset", []() {
    clearVram(0x1111);
    setDrawArea(30, 20, 180, 140);
    setDrawOffset(7, 5);
    setMaskBits(false, false);
    setDrawMode(0, 0, false);
    submitWords({0x40000000u | colorWord(0xf8, 0x40, 0x80), xyWord(5, 5), xyWord(150, 40)});
    submitWords({0x50000000u | colorWord(0xf8, 0x20, 0x20), xyWord(10, 60),
      colorWord(0x20, 0xf8, 0x20), xyWord(150, 80)});
    for(u32 semi = 0; semi < 4; semi++) {
      setDrawMode(semi, 0, false);
      submitWords({0x4a000000u | colorWord(0x40, 0xf8, 0x80), xyWord(80, 30 + semi * 16),
        xyWord(120, 42 + semi * 16), xyWord(160, 30 + semi * 16), 0x50005000u});
    }
    setDrawMode(2, 0, true);
    submitWords({0x3a000000u | colorWord(0x90, 0x70, 0x50), xyWord(20, 200),
      colorWord(0xa0, 0x80, 0x60), xyWord(150, 210), colorWord(0x50, 0x90, 0x70), xyWord(60, 300),
      colorWord(0x20, 0x50, 0xa0), xyWord(180, 280)});
  });

  //Fill 02h cross/vertical wrap, copy 80h incl. GPU-drawn source and palette/index/4bpp copy,
  //A0 host upload wraparound and C0 readback.
  parity("fill/copy/upload/readback", []() {
    clearVram(0x2222);
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    submitInitializer({0x02000000u | colorWord(0xf8, 0x40, 0x80), xyWord(1008, 40), u32(64) | (u32(3) << 16)});
    submitInitializer({0x02000000u | colorWord(0x20, 0xe0, 0x60), xyWord(32, 500), u32(32) | (u32(32) << 16)});
    setDrawMode(0, 0, false);
    submitWords({0x60000000u | colorWord(0x30, 0x80, 0xf0), xyWord(10, 10), u32(16) | (u32(16) << 16)});
    submitInitializer({0x80000000u, xyWord(10, 10), xyWord(100, 100), u32(16) | (u32(16) << 16)});
    //A0 upload with horizontal wraparound.
    std::vector<u16> uploadPixels;
    for(u32 i = 0; i < 64 * 2; i++) uploadPixels.push_back(u16((0x4000 + i * 7) & 0x7fff));
    upload(1008, 300, 64, 2, uploadPixels);
    //C0 readback across wrap.
    submitInitializer({0xc0000000u, xyWord(1008, 300), u32(4) | (u32(1) << 16)});
    (void)gpu.readGP0();
    (void)gpu.readGP0();
  });
  //Explicit GPU copy/readback checks and raw palette/index copy exactness.
  {
    setRenderer(true); resetGpu(); clearVram(0);
    setDrawArea(0, 0, 1023, 511); setDrawOffset(0, 0); setMaskBits(false, false);
    //GPU-drawn source copied by 80h.
    setDrawMode(0, 0, false);
    submitWords({0x60000000u | colorWord(0x30, 0x80, 0xf0), xyWord(10, 10), u32(16) | (u32(16) << 16)});
    submitInitializer({0x80000000u, xyWord(10, 10), xyWord(100, 100), u32(16) | (u32(16) << 16)});
    pumpIdle();
    u16 want = to16Color(0x30, 0x80, 0xf0);
    bool copied = true;
    for(u32 y = 100; y < 116; y++) for(u32 x = 100; x < 116; x++) if(readVramPixel(x, y) != want) copied = false;
    CHECK(copied, "80h copy of a GPU-drawn source is exact");
    //Raw 4bpp/CLUT region copy preserves full 16-bit words bit-exactly.
    hostVramBeginWrite();
    for(u32 y = 0; y < 8; y++) for(u32 x = 0; x < 64; x++) gpu.vram2D[y][x] = u16(0x8000 | ((y * 0x111 + x * 0x21) & 0x7fff));
    hostVramEndWrite();
    pumpIdle();
    submitInitializer({0x80000000u, xyWord(0, 0), xyWord(128, 200), u32(64) | (u32(8) << 16)});
    pumpIdle();
    bool rawCopy = true;
    for(u32 y = 0; y < 8; y++) for(u32 x = 0; x < 64; x++)
      if(readVramPixel(128 + x, 200 + y) != gpu.vram2D[y][x]) rawCopy = false;
    CHECK(rawCopy, "80h raw 4bpp/index region copy preserves 16-bit words");
    //Self-overlapping copy falls back to the exact Software chunk-order reference.
    hostVramBeginWrite();
    for(u32 y = 0; y < 8; y++) for(u32 x = 0; x < 64; x++) gpu.vram2D[10 + y][10 + x] = u16(0x1000 + y * 64 + x);
    hostVramEndWrite();
    pumpIdle();
    submitInitializer({0x80000000u, xyWord(10, 10), xyWord(14, 10), u32(32) | (u32(8) << 16)});
    pumpIdle();
    bool selfOk = true;
    for(u32 y = 0; y < 8; y++) for(u32 x = 0; x < 32; x++)
      if(readVramPixel(14 + x, 10 + y) != u16(0x1000 + y * 64 + x)) selfOk = false;
    CHECK(selfOk, "80h self-overlap copy matches Software chunk order");
    //A0 host upload wraparound readback.
    std::vector<u16> wrapPixels;
    for(u32 i = 0; i < 64 * 2; i++) wrapPixels.push_back(u16((0x4000 + i * 7) & 0x7fff));
    upload(1008, 320, 64, 2, wrapPixels);
    bool wrapOk = true;
    for(u32 y = 0; y < 2; y++) for(u32 x = 0; x < 64; x++)
      if(readVramPixel((1008 + x) & 1023, 320 + y) != wrapPixels[y * 64 + x]) wrapOk = false;
    CHECK(wrapOk, "A0 host upload horizontal wraparound");
  }

  //Render-to-texture hazard auto-resolve: a GPU draw overwrites texture/CLUT VRAM after upload,
  //then a later draw samples it. Software's cache was never warmed for this page, so both agree.
  parity("render-to-texture hazard auto-resolve", []() {
    clearVram(0);
    uploadTextureFixture();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    //Fill a 16x16 region in VRAM texture page (x=0..15,y=0..15) with a flat color via a rectangle,
    //then sample it back with raw 15bpp addressing.
    setDrawMode(0, 0, false);
    submitWords({0x60000000u | colorWord(0xf8, 0x40, 0x20), xyWord(0, 0), u32(16) | (u32(16) << 16)});
    //Now sample from page0 via raw 15bpp (depth2), palette ignored; pulse hazard resolution.
    setDrawMode(0, 2, false, false, false, false, 0, 0);
    submitWords({0x65000000u | colorWord(0xff, 0xff, 0xff), xyWord(100, 100), texWord(0, 0, 0, 400),
      u32(16) | (u32(16) << 16)});
  });
  {
    setRenderer(true); resetGpu(); clearVram(0);
    setDrawArea(0, 0, 1023, 511); setDrawOffset(0, 0); setMaskBits(false, false);
    submitWords({0x60000000u | colorWord(0xf8, 0x40, 0x20), xyWord(0, 0), u32(16) | (u32(16) << 16)});
    setDrawMode(0, 2, false, false, false, false, 0, 0);
    submitWords({0x65000000u | colorWord(0xff, 0xff, 0xff), xyWord(100, 100), texWord(0, 0, 0, 400),
      u32(16) | (u32(16) << 16)});
    pumpIdle();
    u16 want = to16Color(0xf8, 0x40, 0x20);
    CHECK(readVramPixel(110, 110) == want, "render-to-texture sampled the freshly drawn VRAM pixels");
  }
}

auto testVulkanCopySourceWraparound() -> void {
  setRenderer(true);
  setPs1Scale(1);
  resetGpu();
  setMaskBits(false, false);
  struct CopyCase { u32 srcX, srcY, dstX, dstY, width, height; const char* name; };
  const CopyCase cases[] = {
    {1000, 100, 200, 200, 64, 16, "source horizontal wraparound"},
    {100, 500, 300, 300, 64, 16, "source vertical wraparound"},
    {1000, 500, 100, 496, 64, 32, "source x+y and destination y wraparound"},
  };
  for(const auto& c : cases) {
    resetGpu();
    setMaskBits(false, false);
    hostVramBeginWrite();
    for(u32 y = 0; y < 512; y++)
      for(u32 x = 0; x < 1024; x++)
        gpu.vram2D[y][x] = u16(((x * 0x37u + y * 0x123u + ((x ^ y) * 0x51u)) & 0x7fffu) |
                                (((x + y) & 1) ? 0x8000 : 0));
    hostVramEndWrite();
    std::vector<u16> expected;
    expected.reserve((size_t)c.width * c.height);
    for(u32 y = 0; y < c.height; y++)
      for(u32 x = 0; x < c.width; x++)
        expected.push_back(gpu.vram2D[(c.srcY + y) & 511][(c.srcX + x) & 1023]);
    submitInitializer({
      0x80000000u,
      xyWord((s32)c.srcX, (s32)c.srcY),
      xyWord((s32)c.dstX, (s32)c.dstY),
      c.width | (c.height << 16),
    });
    u32 mismatches = 0;
    for(u32 y = 0; y < c.height; y++)
      for(u32 x = 0; x < c.width; x++)
        if(readVramPixel(c.dstX + x, (c.dstY + y) & 511) != expected[(size_t)y * c.width + x]) mismatches++;
    CHECK(mismatches == 0, "80h raw copy %s is exact (%u mismatches)", c.name, mismatches);
  }
}

auto testVulkanHiResTemporalRenderToTexture() -> void {
  for(u32 scale : {2u, 4u}) {
    setRenderer(true);
    setPs1Scale(scale);
    resetGpu();
    clearVram(0);
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 2, false, false, false, false, 0, 0);
    setTextureWindow(0, 0, 0, 0);
    auto flatRect = [&](s32 x, s32 y, u8 r, u8 g, u8 b) {
      auto render = benchCaptureRender(0x60);
      render.v0 = ares::PlayStation::GPU::Vertex().setColor(r, g, b).setPoint(x, y);
      render.size = ares::PlayStation::GPU::Size().setSize(16, 16);
      return render;
    };
    auto rawRect = [&](s32 x, s32 y) {
      auto render = benchCaptureRender(0x65);
      render.v0 = ares::PlayStation::GPU::Vertex().setColor(0xff, 0xff, 0xff).setPoint(x, y).setTexel(0, 0);
      render.size = ares::PlayStation::GPU::Size().setSize(16, 16);
      return render;
    };
    //All four draws must land in one Vulkan batch: write page P=A, sample P into Q, overwrite
    //P=B, then sample P again into R. Q must keep A while R sees B in both canonical and hi-res targets.
    auto d1 = flatRect(0, 0, 0xf8, 0x40, 0x20);
    auto d2 = rawRect(100, 100);
    auto d3 = flatRect(0, 0, 0x20, 0xe0, 0x20);
    auto d4 = rawRect(120, 100);
    gpu.renderer.queue(d1);
    gpu.renderer.queue(d2);
    gpu.renderer.queue(d3);
    gpu.renderer.queue(d4);
    gpu.renderer.synchronize();
    u16 colorA = to16Color(0xf8, 0x40, 0x20);
    u16 colorB = to16Color(0x20, 0xe0, 0x20);
    gpu.vramSyncToHostIfDirty();
    CHECK((gpu.vram2D[0][0] & 0x7fff) == colorB, "%ux RTT canonical page P ends at B (0x%04x)",
          scale, gpu.vram2D[0][0] & 0x7fff);
    CHECK((gpu.vram2D[100][100] & 0x7fff) == colorA, "%ux RTT canonical Q keeps A (0x%04x)",
          scale, gpu.vram2D[100][100] & 0x7fff);
    CHECK((gpu.vram2D[100][120] & 0x7fff) == colorB, "%ux RTT canonical R sees B (0x%04x)",
          scale, gpu.vram2D[100][120] & 0x7fff);
    std::vector<u32> hi;
    CHECK(gpu.vulkanReadHiResPixels(hi), "%ux RTT read hi-res target", scale);
    u32 tw = 1024 * scale, th = 512 * scale;
    CHECK(hi.size() == (size_t)tw * th, "%ux RTT hi-res size", scale);
    if(hi.size() == (size_t)tw * th) {
      auto regionAll = [&](u32 x0, u32 y0, u16 want, const char* label) {
        u32 diffs = 0;
        for(u32 y = 0; y < 16 * scale; y++)
          for(u32 x = 0; x < 16 * scale; x++) {
            u32 hx = x0 * scale + x, hy = y0 * scale + y;
            if((hi[(size_t)hy * tw + hx] & 0x7fff) != want) diffs++;
          }
        CHECK(diffs == 0, "%ux RTT hi-res %s matches expected (0x%04x, %u mismatches)",
              scale, label, want, diffs);
      };
      regionAll(0, 0, colorB, "page P");
      regionAll(100, 100, colorA, "Q before overwrite");
      regionAll(120, 100, colorB, "R after overwrite");
    }
  }
  setPs1Scale(1);
}

auto testVulkanScanoutParity() -> void {
  const u32 pitch = ares::PlayStation::GPU::Scanout::OutputPitch;
  const u32 height = ares::PlayStation::GPU::Scanout::OutputHeight;
  struct Case { u32 hres; bool vres; bool vm; bool depth24; bool interlace; bool disabled; const char* name; };
  const Case cases[] = {
    {0, false, false, false, false, false, "15bpp divider 10 full frame"},
    {0, false, false, true, false, false, "24bpp divider 10 full frame"},
    {1, false, false, false, false, false, "15bpp divider 8"},
    {2, false, false, false, false, false, "15bpp divider 5"},
    {3, false, false, false, false, false, "15bpp divider 4"},
    {4, false, false, false, false, false, "15bpp divider 7"},
    {0, false, false, false, false, true, "15bpp display disabled blank"},
    {0, false, false, true, false, true, "24bpp display disabled blank"},
    {0, true, false, false, true, false, "15bpp interlace fields"},
    {2, true, false, true, true, false, "24bpp interlace fields divider 5"},
  };
  u32 index = 0;
  for(auto& c : cases) {
    scanoutGpuSetup(c.hres, c.vres, c.vm, c.depth24, c.interlace, c.disabled, 4);
    setVramPattern();
    clearScreen(0);
    CHECK(gpu.vulkanClearScanout(0), "%s: clear scan canvas", c.name);
    if(c.interlace) {
      gpu.io.field = 0; gpu.io.displayField = 0;
      for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
      CHECK(gpu.vulkanRenderScanoutOffscreen(), "%s: render field 0", c.name);
      gpu.io.field = 1; gpu.io.displayField = 1;
      for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
      CHECK(gpu.vulkanRenderScanoutOffscreen(), "%s: render field 1", c.name);
    } else {
      for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
      CHECK(gpu.vulkanRenderScanoutOffscreen(), "%s: render scanout", c.name);
    }
    std::vector<u32> pixels;
    CHECK(gpu.vulkanReadScanoutPixels(pixels), "%s: read scan canvas", c.name);
    auto front = gpu.screen->pixels(0);
    CHECK(pixels.size() == (size_t)pitch * height, "%s: canvas size", c.name);
    if(pixels.size() == (size_t)pitch * height) {
      u32 diffs = 0;
      for(u32 y = 0; y < height; y++) {
        for(u32 x = 0; x < pitch; x++) {
          u32 a = front[y * pitch + x];
          u32 b = pixels[y * pitch + x];
          if(a != b) {
            if(diffs < 4) std::printf("  scanout diff case %u (%s) at (%u,%u): sw=0x%08x gpu=0x%08x\n",
                                      index, c.name, x, y, a, b);
            diffs++;
          }
        }
      }
      CHECK(diffs == 0, "%s: GPU scanout differs from software in %u pixels", c.name, diffs);
    }
    index++;
  }
}

auto clearCacheStateForTest() -> void {
  for(u32 i = 0; i < 256; i++) {
    gpu.textureCache[i].tag = ~0u;
    for(u32 k = 0; k < 4; k++) gpu.textureCache[i].data[k] = 0;
    gpu.clutCache[i] = 0;
  }
  gpu.clutCacheTag4 = ~0u;
  gpu.clutCacheTag8 = ~0u;
}

auto buildCrossScenario() -> void {
  resetGpu();
  clearCacheStateForTest();
  clearVram(0x2468);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(5, 7);
  setMaskBits(false, false);
  setDrawMode(2, 0, true);
  submitWords({0x66000000u | colorWord(0x88, 0x40, 0xc0), xyWord(40, 90), texWord(3, 2),
    u32(24) | (u32(16) << 16)});
  submitWords({0x34000000u | colorWord(0x90, 0x70, 0x50), xyWord(80, 60), texWord(1, 2),
    colorWord(0xa0, 0x80, 0x60), xyWord(170, 75), pageWord(3, 2, 0, 0, 2, 0),
    colorWord(0x50, 0x90, 0x70), xyWord(95, 150), (5) | (4 << 8)});
  pumpIdle();
}

auto continueCrossState() -> u64 {
  gpu.renderer.textureCycles = 0;
  gpu.renderer.textureBlendPixels = 0;
  setDrawMode(1, 1, false);
  submitWords({0x66000000u | colorWord(0x60, 0xa0, 0xf0), xyWord(210, 210), texWord(7, 4),
    u32(20) | (u32(12) << 16)});
  setDrawMode(3, 0, true);
  submitWords({0x30000000u | colorWord(0xf0, 0x30, 0x60), xyWord(50, 250),
    colorWord(0x20, 0xf0, 0x80), xyWord(160, 260), colorWord(0x40, 0x60, 0xf0), xyWord(90, 340)});
  pumpIdle();
  gpu.vramSyncToHostIfDirty();
  Digest digest;
  digest.addVram();
  digest.addU32((u32)gpu.io.pcounter);
  digest.addU32(gpu.readGP1());
  digest.addU32(gpu.renderer.textureCycles);
  digest.addU32(gpu.renderer.textureBlendPixels);
  digest.addU32((u32)gpu.io.mode);
  return digest.value;
}

auto restoreGpuState(serializer& source) -> void {
  serializer reader(source.data(), source.size());
  gpu.serialize(reader);
}

//Cache-independent scenario: untextured primitives only, exercising the full hardware pipeline
//without touching the Software texture/CLUT cache simulation. Used for byte-exact wire parity.
auto buildWireExactScenario() -> void {
  resetGpu();
  clearCacheStateForTest();
  clearVram(0x2468);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(5, 7);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  submitWords({0x30000000u | colorWord(0x90, 0x70, 0x50), xyWord(36, 56),
    colorWord(0xa0, 0x80, 0x60), xyWord(150, 70), colorWord(0x50, 0x90, 0x70), xyWord(70, 150)});
  submitWords({0x38000000u | colorWord(0x90, 0x20, 0x30), xyWord(180, 180),
    colorWord(0x20, 0x90, 0x40), xyWord(300, 190), colorWord(0x30, 0x40, 0xa0), xyWord(200, 280),
    colorWord(0xa0, 0x90, 0x20), xyWord(320, 270)});
  submitWords({0x60000000u | colorWord(0x60, 0xa0, 0xf0), xyWord(120, 180),
    u32(24) | (u32(16) << 16)});
  submitInitializer({0x02000000u | colorWord(0x30, 0xc0, 0x50), xyWord(112, 104),
    u32(32) | (u32(8) << 16)});
  pumpIdle();
}

auto continueWireExactState() -> u64 {
  setDrawMode(1, 0, false);
  submitWords({0x62000000u | colorWord(0x60, 0xa0, 0xf0), xyWord(210, 210),
    u32(20) | (u32(12) << 16)});
  setDrawMode(3, 0, true);
  submitWords({0x30000000u | colorWord(0xf0, 0x30, 0x60), xyWord(50, 250),
    colorWord(0x20, 0xf0, 0x80), xyWord(160, 260), colorWord(0x40, 0x60, 0xf0), xyWord(90, 340)});
  pumpIdle();
  gpu.vramSyncToHostIfDirty();
  Digest digest;
  digest.addVram();
  digest.addU32((u32)gpu.io.pcounter);
  digest.addU32(gpu.readGP1());
  digest.addU32((u32)gpu.io.mode);
  return digest.value;
}

auto continueCrossVram() -> u64 {
  setDrawMode(1, 1, false);
  submitWords({0x66000000u | colorWord(0x60, 0xa0, 0xf0), xyWord(210, 210), texWord(7, 4),
    u32(20) | (u32(12) << 16)});
  setDrawMode(3, 0, true);
  submitWords({0x30000000u | colorWord(0xf0, 0x30, 0x60), xyWord(50, 250),
    colorWord(0x20, 0xf0, 0x80), xyWord(160, 260), colorWord(0x40, 0x60, 0xf0), xyWord(90, 340)});
  pumpIdle();
  gpu.vramSyncToHostIfDirty();
  Digest digest;
  digest.addVram();
  return digest.value;
}

auto testVulkanSaveStateCrossLoad() -> void {
  //Part A: byte-exact wire and cross-load with cache-independent untextured hardware primitives.
  setRenderer(true);
  resetGpu();
  buildWireExactScenario();
  serializer writerVulkan;
  gpu.serialize(writerVulkan);
  CHECK(writerVulkan.size() > 1_MiB, "Vulkan GPU snapshot size sane (%u)", (u32)writerVulkan.size());
  restoreGpuState(writerVulkan);
  u64 vkFromVk = continueWireExactState();

  setRenderer(false);
  resetGpu();
  restoreGpuState(writerVulkan);
  u64 swFromVk = continueWireExactState();
  CHECK(swFromVk == vkFromVk, "Software loading Vulkan serialized state matches Vulkan continuation (0x%016llx != 0x%016llx)",
    (unsigned long long)swFromVk, (unsigned long long)vkFromVk);

  resetGpu();
  buildWireExactScenario();
  serializer writerSoftware;
  gpu.serialize(writerSoftware);
  CHECK(writerSoftware.size() == writerVulkan.size(), "save-state wire size identical (%u vs %u)",
    (u32)writerSoftware.size(), (u32)writerVulkan.size());
  bool sameBytes = writerSoftware.size() == writerVulkan.size();
  if(sameBytes) {
    sameBytes = std::memcmp(writerSoftware.data(), writerVulkan.data(), writerSoftware.size()) == 0;
    if(!sameBytes) {
      for(size_t i = 0; i < writerSoftware.size(); i++) {
        if(writerSoftware.data()[i] != writerVulkan.data()[i]) {
          std::printf("  save-state wire first diff at byte %zu: sw=%02x vk=%02x\n", i,
            writerSoftware.data()[i], writerVulkan.data()[i]);
          break;
        }
      }
    }
  }
  CHECK(sameBytes, "Vulkan and Software save-state wire bytes identical (untextured hardware scenario)");
  restoreGpuState(writerSoftware);
  u64 swFromSw = continueWireExactState();
  CHECK(swFromSw == vkFromVk, "Software and Software-serialized state continuation matches Vulkan (0x%016llx != 0x%016llx)",
    (unsigned long long)swFromSw, (unsigned long long)vkFromVk);

  setRenderer(true);
  resetGpu();
  restoreGpuState(writerSoftware);
  u64 vkFromSw = continueWireExactState();
  CHECK(vkFromSw == swFromSw, "Vulkan loading Software serialized state matches Software continuation (0x%016llx != 0x%016llx)",
    (unsigned long long)vkFromSw, (unsigned long long)swFromSw);
  CHECK(vkFromSw == vkFromVk, "both cross-load directions agree");

  //Part B: textured cross-load restores canonical VRAM identically across renderers (the hardware
  //mode intentionally does not simulate Software's texture/CLUT cache tags).
  setRenderer(true);
  resetGpu();
  buildCrossScenario();
  serializer texturedVulkan;
  gpu.serialize(texturedVulkan);
  restoreGpuState(texturedVulkan);
  u64 tvV = continueCrossVram();
  setRenderer(false);
  resetGpu();
  restoreGpuState(texturedVulkan);
  u64 tsV = continueCrossVram();
  CHECK(tsV == tvV, "textured Software-from-Vulkan VRAM continuation matches Vulkan (0x%016llx != 0x%016llx)",
    (unsigned long long)tsV, (unsigned long long)tvV);
  resetGpu();
  buildCrossScenario();
  serializer texturedSoftware;
  gpu.serialize(texturedSoftware);
  restoreGpuState(texturedSoftware);
  u64 tsS = continueCrossVram();
  CHECK(tsS == tvV, "textured Software-from-Software VRAM continuation matches Vulkan (0x%016llx != 0x%016llx)",
    (unsigned long long)tsS, (unsigned long long)tvV);
  setRenderer(true);
  resetGpu();
  restoreGpuState(texturedSoftware);
  u64 tvS = continueCrossVram();
  CHECK(tvS == tsS, "textured Vulkan-from-Software VRAM continuation matches Software (0x%016llx != 0x%016llx)",
    (unsigned long long)tvS, (unsigned long long)tsS);
}

auto testVulkanRunAheadFallback() -> void {
  auto scenario = []() -> u64 {
    resetGpu();
    featureScenario(1);
    return featureVramHash();
  };
  setRenderer(true);
  ares::PlayStation::setRunAhead(1);
  resetGpu();
  CHECK(!gpu.rendererVulkanActive(), "Run-Ahead=1 suspends the Vulkan backend");
  CHECK(!gpu.rendererVulkanPresenting(), "Run-Ahead=1 disables Vulkan direct presenting");
  u64 ra1Hash = scenario();
  CHECK(!gpu.rendererVulkanActive(), "Run-Ahead=1 draws on Software");

  ares::PlayStation::setRunAhead(2);
  resetGpu();
  CHECK(!gpu.rendererVulkanActive(), "Run-Ahead=2 keeps the Vulkan backend suspended");
  u64 ra2Hash = scenario();
  CHECK(ra2Hash == ra1Hash, "Run-Ahead=2 and Run-Ahead=1 produce the same Software frames");

  setRenderer(false);
  ares::PlayStation::setRunAhead(0);
  u64 softwareHash = scenario();

  setRenderer(true);
  ares::PlayStation::setRunAhead(0);
  resetGpu();
  CHECK(gpu.rendererVulkanActive(), "Run-Ahead=0 re-enables the Vulkan backend");
  u64 resumedHash = scenario();
  CHECK(resumedHash == softwareHash, "resumed Vulkan matches Software (0x%016llx != 0x%016llx)",
    (unsigned long long)resumedHash, (unsigned long long)softwareHash);
  CHECK(ra1Hash == softwareHash, "Run-Ahead Software fallback matches plain Software");
}

auto recordFailureScenario(bool vulkan, bool injectFailure) -> u64 {
  setRenderer(vulkan);
  resetGpu();
  clearCacheStateForTest();
  clearVram(0x2468);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(2, 0, true);
  //First textured semi-transparent rectangle populates cache tags/timing through the selected renderer.
  submitWords({0x66000000u | colorWord(0x88, 0x40, 0xc0), xyWord(40, 90), texWord(3, 2),
    u32(24) | (u32(16) << 16)});
  if(injectFailure) gpu.vulkanSimulateRecordFailure();
  //Second textured semi-transparent rectangle: Vulkan's recording is made to fail and falls back to Software.
  submitWords({0x66000000u | colorWord(0x60, 0xa0, 0xf0), xyWord(100, 130), texWord(7, 4),
    u32(20) | (u32(12) << 16)});
  //Third draw uses the GPU again after the recovered fallback.
  setDrawMode(1, 1, false);
  submitWords({0x30000000u | colorWord(0xf0, 0x30, 0x60), xyWord(50, 250),
    colorWord(0x20, 0xf0, 0x80), xyWord(160, 260), colorWord(0x40, 0x60, 0xf0), xyWord(90, 340)});
  pumpIdle();
  gpu.vramSyncToHostIfDirty();
  Digest digest;
  digest.addVram();
  return digest.value;
}

auto testVulkanRecordFailureRollback() -> void {
  setRenderer(true);
  u64 expected = recordFailureScenario(false, false);
  const u32 failuresBefore = gpu.vulkanTestRecordFailureCount();
  u64 actual = recordFailureScenario(true, true);
  CHECK(gpu.vulkanTestRecordFailureCount() == failuresBefore + 1, "injected recording failure was exercised");
  CHECK(gpu.rendererVulkanActive(), "recording failure fallback keeps Vulkan active for later draws");
  CHECK(actual == expected, "recording failure rollback matches Software state (0x%016llx != 0x%016llx)",
    (unsigned long long)actual, (unsigned long long)expected);
  //The failed draw must not leave a pending blend entry or stale active batch behind.
  setRenderer(true);
  resetGpu();
  CHECK(gpu.rendererVulkanActive(), "backend active after rollback test reset");
}

auto testVulkanSynchronizeWaitsFlush() -> void {
  setRenderer(true);
  resetGpu();
  CHECK(gpu.rendererVulkanActive(), "synchronize test runs with Vulkan active");
  pumpIdle();
  const u32 target = gpu.renderer.completedSequence.load(std::memory_order_acquire);
  const u32 savedFlushed = gpu.renderer.flushedSequence.load(std::memory_order_acquire);
  //Simulate the fast path observing completedSequence == target while the worker's batch flush is still pending.
  gpu.renderer.flushedSequence.store(target - 1, std::memory_order_release);
  std::atomic<bool> returned{false};
  std::thread waiter([&]() {
    gpu.renderer.synchronize(target);
    returned.store(true, std::memory_order_release);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  const bool blockedBeforeFlush = !returned.load(std::memory_order_acquire);
  gpu.renderer.flushedSequence.store(target, std::memory_order_release);
  gpu.renderer.flushedSequence.notify_all();
  waiter.join();
  const bool returnedAfterFlush = returned.load(std::memory_order_acquire);
  gpu.renderer.flushedSequence.store(savedFlushed, std::memory_order_release);
  gpu.renderer.flushedSequence.notify_all();
  CHECK(blockedBeforeFlush, "synchronize fast path waits for flushedSequence");
  CHECK(returnedAfterFlush, "synchronize completes after flushedSequence reaches target");
}

auto testVulkanDeviceLostFallback() -> void {
  setRenderer(true);
  ares::PlayStation::setRunAhead(0);
  resetGpu();
  CHECK(gpu.rendererVulkanActive(), "backend active before simulated device loss");
  gpu.vulkanSimulateDeviceLost();
  CHECK(!gpu.rendererVulkanActive(), "simulated device loss deactivates the Vulkan renderer");
  CHECK(gpu.rendererVulkanNotice().size() > 0, "device loss reports a notice");
  resetGpu();
  clearVram(0x1111);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  submitWords({0x60000000u | colorWord(0xf8, 0x40, 0x80), xyWord(40, 40), u32(8) | (u32(8) << 16)});
  pumpIdle();
  u16 want = to16Color(0xf8, 0x40, 0x80);
  bool written = true;
  for(u32 y = 40; y < 48; y++) for(u32 x = 40; x < 48; x++) if(readVramPixel(x, y) != want) written = false;
  CHECK(written, "software fallback draws correctly after simulated device loss");
  CHECK(readVramPixel(39, 40) == 0x1111, "software fallback leaves neighbors after device loss");
  CHECK(!gpu.rendererVulkanActive(), "backend stays on Software after device loss");
}


//---------------------------------------------------------------------------------------------------------------
//Phase 2b: 2x-4x dual-resolution upscaling, tile ownership, compositing and live switching.

auto setPs1Scale(u32 scale) -> void {
  ares::PlayStation::option("Internal Resolution", nall::string{scale});
}

auto canonicalDigest() -> u64 {
  gpu.vramSyncToHostIfDirty();
  Digest digest;
  digest.addVram();
  digest.addU32((u32)gpu.io.pcounter);
  digest.addU32(gpu.readGP1());
  digest.addU32(gpu.renderer.textureCycles);
  digest.addU32(gpu.renderer.textureBlendPixels);
  return digest.value;
}

auto hiScanoutSetup(u32 hres, bool depth24, bool disabled = false) -> void {
  scanoutGpuSetup(hres, false, false, depth24, false, disabled, 0);
  clearScreen(0);
  CHECK(gpu.vulkanClearScanout(0), "hi scanout clear");
}

auto renderHiScanout() -> std::vector<u32> {
  CHECK(gpu.vulkanRenderScanoutOffscreen(), "hi scanout render");
  std::vector<u32> pixels;
  CHECK(gpu.vulkanReadScanoutPixels(pixels), "hi scanout read");
  return pixels;
}

auto testVulkanHiResCanonicalExactness() -> void {
  CHECK(gpu.rendererVulkanActive(), "hi-res canonical test on Vulkan");
  //Canonical 1x VRAM and simulation counters stay byte-identical to Software at 2x/3x/4x.
  for(u32 scale : {2u, 3u, 4u}) {
    setPs1Scale(scale);
    for(u32 kind : {0u, 1u, 2u, 4u}) {
      setRenderer(false);
      setPs1Scale(1);
      resetGpu();
      featureScenario(kind);
      u64 sw = featureVramHash();
      setRenderer(true);
      setPs1Scale(scale);
      resetGpu();
      featureScenario(kind);
      u64 vk = featureVramHash();
      CHECK(gpu.vulkanInternalScale() == scale, "scale %u effective", scale);
      CHECK(vk == sw, "canonical VRAM parity at %ux kind %u: 0x%016llx != 0x%016llx", scale, kind,
            (unsigned long long)vk, (unsigned long long)sw);
    }
  }
  //Save-state wire format parity at 2x/4x and ownership cleared on restore (cache-independent scenario).
  for(u32 scale : {2u, 4u}) {
    setRenderer(false);
    setPs1Scale(1);
    resetGpu();
    buildWireExactScenario();
    serializer software;
    gpu.serialize(software);
    setRenderer(true);
    setPs1Scale(scale);
    resetGpu();
    buildWireExactScenario();
    CHECK(gpu.vulkanHiResOwnedAny(), "scale %u drew into high-resolution tiles", scale);
    serializer vulkan;
    gpu.serialize(vulkan);
    CHECK(vulkan.size() == software.size(), "scale %u save-state size %u == %u", scale,
          (u32)vulkan.size(), (u32)software.size());
    bool same = vulkan.size() == software.size() &&
      std::memcmp(vulkan.data(), software.data(), software.size()) == 0;
    CHECK(same, "scale %u save-state wire identical to Software", scale);
    restoreGpuState(vulkan);
    CHECK(!gpu.vulkanHiResOwnedAny(), "scale %u restore clears high-resolution tile ownership", scale);
  }
  setPs1Scale(1);
}

auto testVulkanHiResCrispEdges() -> void {
  for(u32 scale : {2u, 3u, 4u}) {
    setRenderer(true);
    setPs1Scale(scale);
    resetGpu();
    clearVram(0);
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 0, false);
    //Large diagonal triangle: right edge x == y at 1x; N-times rasterization must resolve steps inside 1x pixels.
    submitWords({0x20000000u | colorWord(0xf8, 0xf8, 0xf8), xyWord(10, 10), xyWord(10, 210), xyWord(210, 210)});
    pumpIdle();
    CHECK(gpu.vulkanInternalScale() == scale, "crisp edge test at %ux", scale);
    std::vector<u32> hi;
    CHECK(gpu.vulkanReadHiResPixels(hi), "read %ux target", scale);
    u32 tw = 1024 * scale, th = 512 * scale;
    CHECK(hi.size() == (size_t)tw * th, "%ux target size", scale);
    if(hi.size() == (size_t)tw * th) {
      s32 maxHx = (s32)(260 * scale);
      auto edgeAt = [&](int hy) -> int {
        for(int hx = maxHx; hx >= 0; hx--) {
          if((hi[(size_t)hy * tw + hx] & 0x7fff) != 0) return hx;
        }
        return -1;
      };
      u32 changes = 0, total = 0;
      s32 previous = -1;
      for(int hy = 60 * (int)scale; hy < 160 * (int)scale; hy++) {
        s32 edge = edgeAt(hy);
        CHECK(edge >= 0, "%ux triangle edge found row %d", scale, hy);
        if(previous >= 0) {
          total++;
          if(edge != previous) changes++;
        }
        previous = edge;
      }
      //A nearest-upscaled 1x staircase would change only once per N hi-res rows (1/N); true N-times
      //slope-1 geometry changes nearly every hi-res row.
      CHECK(total > 0 && changes * 100 >= total * 80, "%ux diagonal edge resolves subpixel steps (%u/%u changes)",
            scale, changes, total);
      u32 inside = (u32)(100 * scale + scale / 2);
      CHECK((hi[(size_t)(inside) * tw + (u32)(40 * scale + scale / 2)] & 0x7fff) != 0,
            "%ux triangle interior lit", scale);
      CHECK((hi[(size_t)(inside) * tw + (u32)(200 * scale)] & 0x7fff) == 0,
            "%ux triangle exterior dark", scale);
    }
  }
  //Canonical 1x remains software-identical at 4x.
  setRenderer(false); setPs1Scale(1); resetGpu();
  clearVram(0); setDrawArea(0,0,1023,511); setDrawOffset(0,0); setMaskBits(false,false); setDrawMode(0,0,false);
  submitWords({0x20000000u | colorWord(0xf8, 0xf8, 0xf8), xyWord(10, 10), xyWord(10, 210), xyWord(210, 210)});
  pumpIdle();
  u64 sw = canonicalDigest();
  setRenderer(true); setPs1Scale(4); resetGpu();
  clearVram(0); setDrawArea(0,0,1023,511); setDrawOffset(0,0); setMaskBits(false,false); setDrawMode(0,0,false);
  submitWords({0x20000000u | colorWord(0xf8, 0xf8, 0xf8), xyWord(10, 10), xyWord(10, 210), xyWord(210, 210)});
  pumpIdle();
  u64 vk = canonicalDigest();
  CHECK(vk == sw, "4x canonical triangle VRAM matches Software (0x%016llx != 0x%016llx)",
        (unsigned long long)vk, (unsigned long long)sw);
  setPs1Scale(1);
}

struct HiScanProbe {
  u32 outW = 0, outH = 0;
  u32 divider = 1, startPixel = 0;
  u32 viewX1 = 408, viewX2 = 3168, viewY1 = 24, rangeY1 = 16;
  u32 startX = 0, startY = 0;
  u32 scale = 1;

  auto build() -> void {
    u32 pal = gpu.io.videoMode ? 1 : 0;
    bool over = gpu.screen->overscan();
    viewX1 = over ? 488 : 608;
    viewX2 = over ? (pal ? 3300 : 3288) : 3168;
    viewY1 = over ? (pal ? 20 : 16) : (pal ? 31 : 24);
    u32 viewY2 = over ? (pal ? 308 : 256) : (pal ? 295 : 248);
    divider = std::max<u32>(1, gpu.dotclockDivider());
    startPixel = gpu.io.displayRangeX1 / divider;
    rangeY1 = gpu.io.displayRangeY1;
    startX = gpu.io.displayStartX;
    startY = gpu.io.displayStartY;
    scale = std::clamp<u32>(gpu.internalScale, 1, 4);
    outW = std::max<u32>(1, (u32)std::llround((double)(viewX2 - viewX1) * scale / divider));
    outH = std::max<u32>(1, (viewY2 > viewY1 ? viewY2 - viewY1 : 0) * scale * (gpu.io.interlace ? 2u : 1u));
  }

  auto probe(const std::vector<u32>& scan, u32 vx, u32 vy) const -> u32 {
    int srcIndex = int((vx - startX) & 1023);
    double hclock = (double)(srcIndex + startPixel + 0.5) * divider;
    int ox = (int)std::floor((hclock - viewX1) * outW / (double)(viewX2 - viewX1));
    int rowIndex = int((vy - startY) & 511) + (rangeY1 - viewY1);
    int oy = (int)std::floor((double)rowIndex * scale + scale * 0.5);
    ox = std::clamp(ox, 0, (int)outW - 1);
    oy = std::clamp(oy, 0, (int)outH - 1);
    if(scan.size() < (size_t)outW * outH) return 0;
    return scan[(size_t)oy * outW + ox];
  }
};

auto testVulkanHiResUploadOverlayFillCopy() -> void {
  setRenderer(true);
  setPs1Scale(2);
  //15bpp 320x240 non-compact display, 2x view output.
  gpu.screen->setOverscan(false);
  scanoutGpuSetup(1, false, false, false, false, false, 0);
  gpu.screen->setOverscan(false);
  HiScanProbe p;
  p.build();
  u32 outW = p.outW, outH = p.outH;
  CHECK(outW == 640 && outH == 448, "2x 320x224 output size (%u x %u)", outW, outH);
  //CPU upload a 1x solid block (red) at VRAM (100,100), 64x48.
  clearVram(0);
  std::vector<u16> red(64 * 48, to16Color(0xf8, 0x20, 0x20));
  upload(100, 100, 64, 48, red);
  //A 3D flat blue rectangle drawn on top over (120,110)-(32x24).
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  submitWords({0x60000000u | colorWord(0x20, 0x40, 0xf8), xyWord(120, 110), u32(32) | (u32(24) << 16)});
  pumpIdle();
  CHECK(gpu.vulkanHiResOwnedAny(), "overlay draw claims high-resolution tiles");
  auto scan = renderHiScanout();
  CHECK(scan.size() == (size_t)outW * outH, "2x scan size");
  auto raw15 = [](u32 raw) -> u32 { return raw & 0x7fffu; };
  CHECK(raw15(p.probe(scan, 105, 105)) == to16Color(0xf8, 0x20, 0x20), "uploaded 1x block visible at 2x outside overlay");
  CHECK(raw15(p.probe(scan, 130, 120)) == to16Color(0x20, 0x40, 0xf8), "hi-res overlay visible over upload");
  //shot() returns clean RGBA screenshots at the high-resolution output size.
  {
    std::vector<u32> shot;
    u32 shotW = 0, shotH = 0;
    CHECK(gpu.vulkanShot(shot, shotW, shotH), "shot at 2x");
    CHECK(shotW == outW && shotH == outH, "2x shot size (%u x %u)", shotW, shotH);
    CHECK(shot.size() == (size_t)shotW * shotH, "2x shot pixel count");
    if(shot.size() == (size_t)shotW * shotH) {
      //Pick the pixel corresponding to the overlay probe and check RGBA channel order.
      u32 probeRaw = p.probe(scan, 130, 120);
      CHECK(probeRaw == ((1u << 24) | to16Color(0x20, 0x40, 0xf8)), "overlay raw screen value");
      auto expand5 = [](u32 v) -> u32 { return (v << 3) | (v >> 2); };
      u32 wr = expand5(0x20 >> 3), wg = expand5(0x40 >> 3), wb = expand5(0xf8 >> 3);
      u32 wanted = 0xFF000000u | (wb << 16) | (wg << 8) | wr;
      bool found = false;
      for(u32 pidx : shot) if(pidx == wanted) { found = true; break; }
      CHECK(found, "2x shot contains converted RGBA pixels");
    }
  }
  //CPU A0 upload over the overlay region invalidates ownership; no stale hi-res ghost remains.
  std::vector<u16> green(32 * 24, to16Color(0x20, 0xf8, 0x40));
  upload(120, 110, 32, 24, green);
  auto scan2 = renderHiScanout();
  CHECK(raw15(p.probe(scan2, 130, 120)) == to16Color(0x20, 0xf8, 0x40), "A0 upload replaces hi-res overlay without ghost");
  //Redraw overlay, then fill 02h clears it and invalidates hi-res ownership.
  submitWords({0x60000000u | colorWord(0x20, 0x40, 0xf8), xyWord(120, 110), u32(32) | (u32(24) << 16)});
  pumpIdle();
  auto scanOverlay = renderHiScanout();
  CHECK(raw15(p.probe(scanOverlay, 130, 120)) == to16Color(0x20, 0x40, 0xf8), "redraw overlay");
  submitInitializer({0x02000000u | colorWord(0x80, 0x80, 0x80), xyWord(112, 104), u32(48) | (u32(32) << 16)});
  auto scan3 = renderHiScanout();
  CHECK(raw15(p.probe(scan3, 130, 120)) == to16Color(0x80, 0x80, 0x80), "fill clears hi-res overlay to fill colour");
  //Draw hi-res content at (180,150), then copy 80h over it; canonical copy propagates cleanly (no ghost).
  submitWords({0x60000000u | colorWord(0x20, 0x40, 0xf8), xyWord(180, 150), u32(32) | (u32(32) << 16)});
  pumpIdle();
  submitInitializer({0x80000000u, xyWord(100, 100), xyWord(180, 150), u32(32) | (u32(32) << 16)});
  auto scan4 = renderHiScanout();
  CHECK(raw15(p.probe(scan4, 190, 160)) == to16Color(0xf8, 0x20, 0x20), "VRAM copy invalidates hi-res target and shows copied canonical");
  //3x and 4x compositing still work over the same upload.
  for(u32 scale : {3u, 4u}) {
    setPs1Scale(scale);
    auto scanN = renderHiScanout();
    gpu.vulkanScanoutExtent(outW, outH);
    p.build();
    CHECK(scanN.size() == (size_t)outW * outH, "scale %u hi scan size", scale);
    CHECK(raw15(p.probe(scanN, 190, 160)) == to16Color(0xf8, 0x20, 0x20), "scale %u canonical upload probe", scale);
  }
  gpu.screen->setOverscan(true);
  setPs1Scale(1);
}

auto testVulkanHiResTexturedSemiMask() -> void {
  setRenderer(true);
  setPs1Scale(2);
  resetGpu();
  clearVram(0x2020);
  //15bpp texture page 0: deterministic 16x16 pixels with opaque and transparent entries.
  hostVramBeginWrite();
  for(u32 y = 0; y < 16; y++) {
    for(u32 x = 0; x < 16; x++) {
      u16 pixel = to16Color((x * 17 + 8) & 0xf8, (y * 29 + 16) & 0xf8, ((x + y) * 13 + 24) & 0xf8);
      if((x + y) % 9 == 0) pixel = 0;
      gpu.vram2D[y][x] = pixel;
    }
  }
  hostVramEndWrite();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  //Raw 15bpp textured rectangle over a background fill, then a semi-transparent untextured rectangle.
  setDrawMode(0, 2, false, false, false, false, 0, 0);
  submitWords({0x65000000u | colorWord(0xf8, 0xf8, 0xf8), xyWord(20, 20), texWord(0, 0, 0, 0),
               u32(16) | (u32(16) << 16)});
  setDrawMode(0, 0, false);
  submitWords({0x60000000u | colorWord(0x20, 0x60, 0xc0), xyWord(40, 20), u32(16) | (u32(16) << 16)});
  setDrawMode(0, 0, false);
  submitWords({0x62000000u | colorWord(0xf0, 0x40, 0x60), xyWord(44, 24), u32(8) | (u32(8) << 16)});
  pumpIdle();
  gpu.vramSyncToHostIfDirty();
  std::vector<u32> hi;
  CHECK(gpu.vulkanReadHiResPixels(hi), "read 2x target for textured/semi test");
  if(hi.size() == (size_t)2048 * 1024) {
    auto checkBlock = [&](u32 x0, u32 y0, u32 w, u32 h, const char* label) {
      u32 diffs = 0;
      for(u32 y = 0; y < h * 2; y++) {
        for(u32 x = 0; x < w * 2; x++) {
          u32 hx = x0 * 2 + x, hy = y0 * 2 + y;
          u16 hiPixel = (u16)(hi[(size_t)hy * 2048 + hx] & 0xffff);
          u16 canonical = gpu.vram2D[(y0 + y / 2) & 511][(x0 + x / 2) & 1023];
          if((hiPixel & 0x7fff) != (canonical & 0x7fff)) diffs++;
        }
      }
      CHECK(diffs == 0, "hi-res %s matches canonical block (%u differing subpixels)", label, diffs);
    };
    checkBlock(20, 20, 16, 16, "raw textured rectangle");
    checkBlock(40, 20, 16, 16, "opaque solid rectangle");
    checkBlock(44, 24, 8, 8, "semi-transparent rectangle");
  }
  //Mask bit: a protected destination pixel rejects the next draw in both canonical and hi-res.
  setMaskBits(true, true);
  setDrawMode(0, 0, false);
  submitWords({0x60000000u | colorWord(0xf8, 0x20, 0x20), xyWord(52, 28), u32(4) | (u32(4) << 16)});
  setMaskBits(false, false);
  pumpIdle();
  gpu.vramSyncToHostIfDirty();
  CHECK(gpu.vulkanReadHiResPixels(hi), "read 2x target for mask test");
  if(hi.size() == (size_t)2048 * 1024) {
    bool same = true;
    for(u32 y = 0; y < 8; y++) {
      for(u32 x = 0; x < 8; x++) {
        u16 hiPixel = (u16)(hi[(size_t)(28 * 2 + y) * 2048 + 52 * 2 + x] & 0x7fff);
        u16 canonical = gpu.vram2D[28 + y / 2][52 + x / 2] & 0x7fff;
        if(hiPixel != canonical) same = false;
      }
    }
    CHECK(same, "mask bit protected region matches canonical in hi-res target");
  }
  setPs1Scale(1);
}

auto testVulkanHiRes24bppAndLiveSwitch() -> void {
  setRenderer(true);
  setPs1Scale(2);
  //24bpp display mode always scans canonical 1x VRAM even while hi-res tiles are owned.
  gpu.screen->setOverscan(true);
  scanoutGpuSetup(1, false, false, true, false, false, 0);
  HiScanProbe p;
  p.build();
  clearVram(0);
  //24bpp pattern in VRAM row 20.
  hostVramBeginWrite();
  for(u32 i = 0; i < 1024 * 3; i++) gpu.vram.data[20 * 2048 + i] = u8((i * 7) & 0xff);
  hostVramEndWrite();
  //Own a hi-res tile at row 40 (outside the 24bpp row inspected), so ownership is exercised.
  setDrawArea(0, 0, 1023, 511); setDrawOffset(0, 0); setMaskBits(false, false); setDrawMode(0, 0, false);
  submitWords({0x60000000u | colorWord(0xf8, 0xf8, 0xf8), xyWord(100, 40), u32(32) | (u32(16) << 16)});
  pumpIdle();
  CHECK(gpu.vulkanHiResOwnedAny(), "hi-res tile owned before 24bpp scan");
  auto scan = renderHiScanout();
  u32 outW = 0, outH = 0;
  gpu.vulkanScanoutExtent(outW, outH);
  CHECK(gpu.vulkanInternalScale() == 2 && gpu.io.colorDepth == 1, "24bpp hi scan params");
  CHECK(scan.size() == (size_t)outW * outH, "24bpp hi scan size");
  u32 expected24 = u32(gpu.vram.data[20 * 2048 + 130 * 3]) |
                   (u32(gpu.vram.data[20 * 2048 + 130 * 3 + 1]) << 8) |
                   (u32(gpu.vram.data[20 * 2048 + 130 * 3 + 2]) << 16);
  if(scan.size() == (size_t)outW * outH) {
    CHECK((p.probe(scan, 130, 20) & 0xffffffu) == expected24, "24bpp hi scan reads canonical VRAM");
  }
  //Live scale switching 1x -> 2x -> 4x -> 1x preserves canonical VRAM.
  setRenderer(true);
  setPs1Scale(1);
  resetGpu();
  clearVram(0);
  setDrawArea(0, 0, 1023, 511); setDrawOffset(0, 0); setMaskBits(false, false); setDrawMode(0, 0, false);
  submitWords({0x60000000u | colorWord(0x88, 0x40, 0xc0), xyWord(40, 40), u32(16) | (u32(16) << 16)});
  pumpIdle();
  u64 before = fnvVram();
  CHECK(gpu.vulkanInternalScale() == 1, "starts at 1x");
  setPs1Scale(2);
  CHECK(gpu.vulkanInternalScale() == 2, "live switch to 2x");
  CHECK(fnvVram() == before, "canonical VRAM preserved switching to 2x");
  setPs1Scale(4);
  CHECK(gpu.vulkanInternalScale() == 4, "live switch to 4x");
  CHECK(fnvVram() == before, "canonical VRAM preserved switching to 4x");
  setPs1Scale(1);
  CHECK(gpu.vulkanInternalScale() == 1, "live switch back to 1x");
  CHECK(fnvVram() == before, "canonical VRAM preserved switching back to 1x");
  //Scale clamping and device limits.
  setPs1Scale(9);
  CHECK(gpu.vulkanInternalScale() >= 2 && gpu.vulkanInternalScale() <= 4, "scale >4 clamped to device range");
  u32 maxScale = gpu.vulkanMaxInternalScale();
  CHECK(gpu.vulkanInternalScale() == std::min(4u, maxScale), "scale clamped to max (max=%u)", maxScale);
  setPs1Scale(0);
  CHECK(gpu.vulkanInternalScale() == 1, "scale 0 clamps to 1x");
  //Software <-> Vulkan live switching preserves canonical VRAM and backend state.
  setPs1Scale(2);
  setRenderer(false);
  CHECK(!gpu.rendererVulkanActive(), "live software switch");
  setDrawArea(0, 0, 1023, 511); setDrawOffset(0, 0); setMaskBits(false, false); setDrawMode(0, 0, false);
  submitWords({0x60000000u | colorWord(0x30, 0xf0, 0x60), xyWord(80, 80), u32(20) | (u32(20) << 16)});
  pumpIdle();
  u64 swVram = fnvVram();
  setRenderer(true);
  CHECK(gpu.rendererVulkanActive(), "live Vulkan switch");
  CHECK(gpu.vulkanInternalScale() == 2, "Vulkan switch keeps selected scale");
  CHECK(fnvVram() == swVram, "software->Vulkan preserves canonical VRAM");
  //Run-Ahead safety gate still suspends Vulkan at any scale.
  ares::PlayStation::setRunAhead(1);
  CHECK(!gpu.rendererVulkanActive(), "Run-Ahead=1 suspends Vulkan at 2x");
  ares::PlayStation::setRunAhead(0);
  CHECK(gpu.rendererVulkanActive(), "Run-Ahead=0 resumes Vulkan at 2x");
  setPs1Scale(1);
}

auto testVulkanHiResR2Regressions() -> void {
  //maxInternalScale clamps against PAL 480i interlaced scanout height (576*N rows), not just the 512*N target.
  CHECK(gpu.vulkanMaxInternalScaleForLimits(16384, 16384, 2048, 16384, 16384) == 3,
        "PAL 576-row clamp: maxFramebufferHeight 2048 -> 3x");
  CHECK(gpu.vulkanMaxInternalScaleForLimits(2048, 16384, 16384, 16384, 16384) == 2,
        "maxImageDimension2D 2048 also clamps the 1024*N width to 2x");
  CHECK(gpu.vulkanMaxInternalScaleForLimits(16384, 16384, 4096, 16384, 16384) == 4,
        "PAL 576-row clamp: maxFramebufferHeight 4096 -> 4x");
  CHECK(gpu.vulkanMaxInternalScaleForLimits(16384, 16384, 16384, 16384, 2048) == 3,
        "PAL 576-row clamp: maxViewportHeight 2048 -> 3x");
  CHECK(gpu.vulkanMaxInternalScaleForLimits(16384, 16384, 1024, 16384, 16384) == 1,
        "hardware limits below 2x degrade to 1x");

  //Vulkan 4x -> Software frees the hi-res target (storing desired scale) and Software -> Vulkan restores 4x.
  setRenderer(true);
  setPs1Scale(4);
  resetGpu();
  clearVram(0);
  setDrawArea(0, 0, 1023, 511); setDrawOffset(0, 0); setMaskBits(false, false); setDrawMode(0, 0, false);
  submitWords({0x60000000u | colorWord(0x88, 0x40, 0xc0), xyWord(40, 40), u32(16) | (u32(16) << 16)});
  pumpIdle();
  u64 savedVram = fnvVram();
  CHECK(gpu.vulkanInternalScale() == 4 && gpu.vulkanHiResTargetActive(), "4x target active before Software switch");
  setRenderer(false);
  CHECK(!gpu.rendererVulkanActive(), "Software live after 4x switch");
  CHECK(!gpu.vulkanHiResTargetActive(), "Vulkan -> Software frees the hi-res target");
  CHECK(gpu.vulkanInternalScale() == 1, "effective scale is 1 while Software");
  CHECK(fnvVram() == savedVram, "4x -> Software preserves canonical VRAM");
  setRenderer(true);
  CHECK(gpu.rendererVulkanActive(), "Vulkan live after Software switch");
  CHECK(gpu.vulkanInternalScale() == 4 && gpu.vulkanHiResTargetActive(), "Software -> Vulkan restores 4x target");
  CHECK(fnvVram() == savedVram, "Software -> Vulkan restores without VRAM loss");
  {
    std::vector<u32> hi;
    CHECK(gpu.vulkanReadHiResPixels(hi) && hi.size() == (size_t)4096 * 2048, "restored 4x target readable");
  }

  //Run-Ahead > 0 frees the target and stores resolution changes without allocating until Vulkan resumes.
  ares::PlayStation::setRunAhead(1);
  CHECK(!gpu.rendererVulkanActive() && !gpu.vulkanHiResTargetActive(), "Run-Ahead=1 frees and suspends the 4x target");
  setPs1Scale(3);
  CHECK(!gpu.vulkanHiResTargetActive() && gpu.vulkanInternalScale() == 1,
        "resolution change while suspended stores desired scale without allocating");
  ares::PlayStation::setRunAhead(0);
  CHECK(gpu.rendererVulkanActive(), "Run-Ahead=0 resumes Vulkan");
  CHECK(gpu.vulkanInternalScale() == 3 && gpu.vulkanHiResTargetActive(), "Run-Ahead=0 restores stored 3x target");

  //Transactional ensureScanExtent failure keeps the previous scan target valid and never permanently disables scanout.
  gpu.screen->setOverscan(true);
  setRenderer(true);
  setPs1Scale(2);
  scanoutGpuSetup(1, false, false, false, false, false, 0);
  clearScreen(0);
  CHECK(gpu.vulkanClearScanout(0), "scan extent recovery: clear 2x");
  CHECK(gpu.vulkanRenderScanoutOffscreen(), "scan extent recovery: render 2x");
  u32 oldW = 0, oldH = 0;
  gpu.vulkanScanoutExtent(oldW, oldH);
  std::vector<u32> oldPixels;
  CHECK(gpu.vulkanReadScanoutPixels(oldPixels) && oldPixels.size() == (size_t)oldW * oldH,
        "scan extent recovery: old 2x scan readable");
  setPs1Scale(4);
  gpu.vulkanSimulateScanExtentFailure();
  CHECK(!gpu.vulkanRenderScanoutOffscreen(), "scan extent recovery: injected hi-res extent failure returns false");
  u32 keptW = 0, keptH = 0;
  gpu.vulkanScanoutExtent(keptW, keptH);
  CHECK(keptW == oldW && keptH == oldH, "scan extent recovery: old scan extent preserved after failure");
  std::vector<u32> keptPixels;
  CHECK(gpu.vulkanReadScanoutPixels(keptPixels) && keptPixels.size() == (size_t)oldW * oldH,
        "scan extent recovery: old scan target remains readable after failure");
  CHECK(gpu.vulkanRenderScanoutOffscreen(), "scan extent recovery: next 4x render succeeds after transient failure");
  u32 newW = 0, newH = 0;
  gpu.vulkanScanoutExtent(newW, newH);
  CHECK(newW == oldW * 2 && newH == oldH * 2, "scan extent recovery: 4x extent allocated on retry (%u x %u -> %u x %u)",
        oldW, oldH, newW, newH);
  setPs1Scale(1);
  CHECK(gpu.vulkanRenderScanoutOffscreen(), "scan extent recovery: drop back to 1x succeeds");
  u32 oneW = 0, oneH = 0;
  gpu.vulkanScanoutExtent(oneW, oneH);
  CHECK(oneW == 2812 && oneH == 576, "scan extent recovery: 1x extent restored (%u x %u)", oneW, oneH);
  setPs1Scale(1);
}

//---------------------------------------------------------------------------------------------------------------
//Track 4b host tests: 1x present geometry, row-granular uploads/readbacks, batched alphaRect counters and
//hazard-tracked unified-pass barriers.

auto testVulkanPresentAspect1x() -> void {
  setRenderer(true);
  setPs1Scale(1);
  resetGpu();
  gpu.screen->setOverscan(false);
  scanoutGpuSetup(1, false, false, false, false, false, 0);
  gpu.screen->setOverscan(false);
  auto g = gpu.vulkanPresentGeometry(1920, 1080);
  CHECK(g.srcWidth == 2560 && g.srcHeight == 448, "1x source region is the 2560x448 scan canvas (%u x %u)",
        g.srcWidth, g.srcHeight);
  CHECK(g.dstWidth == 1440 && g.dstHeight == 1080 && g.dstX == 240 && g.dstY == 0,
        "1x 1920x1080 presents 1440x1080 at (240,0), got %ux%u at (%u,%u)",
        g.dstWidth, g.dstHeight, g.dstX, g.dstY);
  CHECK((u64)g.dstWidth * 3 == (u64)g.dstHeight * 4, "1x 1920x1080 viewport is 4:3");
  CHECK(!(g.dstWidth <= 1450 && g.dstHeight <= 300), "1x is not a squashed strip");
  auto g2 = gpu.vulkanPresentGeometry(1440, 1080);
  CHECK(g2.dstWidth == 1440 && g2.dstHeight == 1080 && g2.dstX == 0 && g2.dstY == 0,
        "1x 1440x1080 fills the 4:3 extent, got %ux%u at (%u,%u)",
        g2.dstWidth, g2.dstHeight, g2.dstX, g2.dstY);
  //2x and 4x must keep the same 4:3 presentation rectangle (no 16:9 stretch).
  for(u32 scale : {2u, 4u}) {
    setPs1Scale(scale);
    scanoutGpuSetup(1, false, false, false, false, false, 0);
    gpu.screen->setOverscan(false);
    auto hiWide = gpu.vulkanPresentGeometry(1920, 1080);
    CHECK(hiWide.stretch == 0 && hiWide.dstWidth == 1440 && hiWide.dstHeight == 1080 &&
          hiWide.dstX == 240 && hiWide.dstY == 0,
          "%ux 1920x1080 presents 4:3 1440x1080 at (240,0), got %ux%u at (%u,%u) stretch=%u",
          scale, hiWide.dstWidth, hiWide.dstHeight, hiWide.dstX, hiWide.dstY, hiWide.stretch);
    auto hi43 = gpu.vulkanPresentGeometry(1440, 1080);
    CHECK(hi43.stretch == 0 && hi43.dstWidth == 1440 && hi43.dstHeight == 1080 &&
          hi43.dstX == 0 && hi43.dstY == 0,
          "%ux 1440x1080 fills the 4:3 extent, got %ux%u at (%u,%u)",
          scale, hi43.dstWidth, hi43.dstHeight, hi43.dstX, hi43.dstY);
  }

  //480i present.frag regression: both fields must weave every output scanline from VRAM with no
  //black inactive-field lines (a fresh swapchain image has no previous field to retain).
  setPs1Scale(1);
  scanoutGpuSetup(0, true, false, false, true, false, 4);
  gpu.screen->setOverscan(true);
  hostVramBeginWrite();
  for(u32 row = 0; row < 512; row++) {
    u16 word = u16((0x0410u + row * 0x0d1u) & 0x7fff);
    for(u32 x = 0; x < 1024; x++) gpu.vram2D[row][x] = word;
  }
  hostVramEndWrite();
  auto expand5 = [](u32 v) -> u32 { return (v << 3) | (v >> 2); };
  auto expectedRgb = [&](u32 row) -> u32 {
    u16 word = gpu.vram2D[row & 511][0] & 0x7fff;
    u32 r = expand5(word & 31u), g = expand5((word >> 5u) & 31u), b = expand5((word >> 10u) & 31u);
    return r | (g << 8) | (b << 16);
  };
  for(u32 field = 0; field < 2; field++) {
    gpu.io.field = field;
    gpu.io.displayField = field;
    std::vector<u32> pixels;
    CHECK(gpu.vulkanPresentOffscreenPixels(pixels, 640, 480), "480i field %u present render", field);
    CHECK(pixels.size() == 640u * 480u, "480i field %u present size", field);
    u32 blackRows = 0, mismatches = 0;
    if(pixels.size() == 640u * 480u) {
      for(u32 y = 0; y < 480; y++) {
        u32 got = pixels[(size_t)y * 640 + 320];
        if((got & 0xffffffu) == 0) blackRows++;
        if((got & 0xffffffu) != expectedRgb(4 + y)) mismatches++;
      }
    }
    CHECK(blackRows == 0, "480i field %u has no black scanlines (%u black rows)", field, blackRows);
    CHECK(mismatches == 0, "480i field %u weaves source rows exactly (%u mismatches)", field, mismatches);
  }
  //2x interlaced present also has no black inactive-field scanlines.
  setPs1Scale(2);
  scanoutGpuSetup(0, true, false, false, true, false, 4);
  gpu.screen->setOverscan(true);
  hostVramBeginWrite();
  for(u32 row = 0; row < 512; row++) {
    u16 word = u16((0x0820u + row * 0x0c1u) & 0x7fff);
    for(u32 x = 0; x < 1024; x++) gpu.vram2D[row][x] = word;
  }
  hostVramEndWrite();
  for(u32 field = 0; field < 2; field++) {
    gpu.io.field = field;
    gpu.io.displayField = field;
    std::vector<u32> pixels;
    CHECK(gpu.vulkanPresentOffscreenPixels(pixels, 640, 480), "2x 480i field %u present render", field);
    u32 blackRows = 0;
    if(pixels.size() == 640u * 480u) {
      for(u32 y = 0; y < 480; y++) {
        if((pixels[(size_t)y * 640 + 320] & 0xffffffu) == 0) blackRows++;
      }
    }
    CHECK(pixels.size() == 640u * 480u && blackRows == 0,
          "2x 480i field %u has no black scanlines (%u black rows)", field, blackRows);
  }
  setPs1Scale(1);
  gpu.screen->setOverscan(true);
}

auto testVulkanPresent1xBitExact() -> void {
  setRenderer(true);
  setPs1Scale(1);
  gpu.screen->setOverscan(false);
  scanoutGpuSetup(1, false, false, false, false, false, 0);
  gpu.screen->setOverscan(false);
  hostVramBeginWrite();
  for(u32 y = 0; y < 512; y++) {
    for(u32 x = 0; x < 1024; x++) {
      u32 v = (x * 0x137u + y * 0x7d3u + ((x ^ y) * 0x5bu)) & 0x7fffu;
      if(((x * 5 + y * 3) & 1) == 0) v |= 0x8000u;
      gpu.vram2D[y][x] = u16(v);
    }
  }
  hostVramEndWrite();
  std::vector<u32> pixels;
  constexpr u32 extentW = 640, extentH = 480;
  CHECK(gpu.vulkanPresentOffscreenPixels(pixels, extentW, extentH), "1x bit-exact present render");
  CHECK(pixels.size() == (size_t)extentW * extentH, "1x bit-exact present size");
  auto g = gpu.vulkanPresentGeometry(extentW, extentH);
  const u32 divider = std::max<u32>(1, gpu.dotclockDivider());
  const u32 startPixel = gpu.io.displayRangeX1 / divider;
  const bool pal = gpu.io.videoMode != 0;
  const u32 viewX1 = gpu.screen->overscan() ? 488u : 608u;
  const u32 viewX2 = gpu.screen->overscan() ? (pal ? 3300u : 3288u) : 3168u;
  const u32 viewY1 = gpu.screen->overscan() ? (pal ? 20u : 16u) : (pal ? 31u : 24u);
  const u32 viewY2 = gpu.screen->overscan() ? (pal ? 308u : 256u) : (pal ? 295u : 248u);
  const u32 activeY1 = pal ? 20u : 16u;
  const u32 activeY2 = pal ? 308u : 256u;
  const u32 remaining = (((gpu.io.displayRangeX2 - gpu.io.displayRangeX1) / divider) + 2) & ~3u;
  auto expand5 = [](u32 v) -> u32 { return (v << 3) | (v >> 2); };
  u32 mismatches = 0;
  u32 firstX = 0, firstY = 0, firstGot = 0, firstWant = 0;
  if(pixels.size() == (size_t)extentW * extentH) {
    for(u32 py = 0; py < extentH; py++) {
      for(u32 px = 0; px < extentW; px++) {
        u32 want = 0;
        float fragX = (float)px + 0.5f, fragY = (float)py + 0.5f;
        if(fragX >= (float)g.dstX && fragY >= (float)g.dstY &&
           fragX < (float)(g.dstX + g.dstWidth) && fragY < (float)(g.dstY + g.dstHeight)) {
          float nx = (fragX - (float)g.dstX) / (float)g.dstWidth;
          float ny = (fragY - (float)g.dstY) / (float)g.dstHeight;
          int ox = std::clamp((int)std::floor(nx * (float)g.srcWidth), 0, (int)g.srcWidth - 1);
          int oy = std::clamp((int)std::floor(ny * (float)g.srcHeight), 0, (int)g.srcHeight - 1);
          int hclock = (int)viewX1 + ox;
          int sourcePixel = hclock / (int)divider - (int)startPixel;
          int yCanvas = ((int)viewY1 - (int)activeY1) * 2 + oy;
          int signalY = (int)activeY1 + yCanvas / 2;
          if(sourcePixel >= 0 && sourcePixel < (int)remaining &&
             signalY >= (int)gpu.io.displayRangeY1 && signalY < (int)gpu.io.displayRangeY2 &&
             signalY < 512 && signalY >= (int)activeY1 && signalY < (int)activeY2) {
            int rowIndex = signalY - (int)gpu.io.displayRangeY1;
            int sourceRow = (int)gpu.io.displayStartY + rowIndex;
            sourceRow &= 511;
            int vramX = ((int)gpu.io.displayStartX + sourcePixel) & 1023;
            u32 word = gpu.vram2D[sourceRow][vramX] & 0x7fffu;
            u32 r = expand5(word & 31u), gg = expand5((word >> 5u) & 31u), b = expand5((word >> 10u) & 31u);
            want = r | (gg << 8) | (b << 16);
          }
        }
        u32 got = pixels[(size_t)py * extentW + px] & 0xffffffu;
        if(got != want) {
          if(mismatches == 0) { firstX = px; firstY = py; firstGot = got; firstWant = want; }
          mismatches++;
        }
      }
    }
  }
  CHECK(mismatches == 0, "1x present is bit-exact canonical VRAM (%u mismatches; first at %u,%u got 0x%06x want 0x%06x)",
        mismatches, firstX, firstY, firstGot, firstWant);
  setPs1Scale(1);
  gpu.screen->setOverscan(true);
}

auto testVulkanPresentHiResFiltered() -> void {
  const u32 bgRgb = 0x00ff0000u;  // r=0, g=0, b=255 (low byte r, then g, b)
  const u32 fgRgb = 0x00ffffffu;
  for(u32 scale : {2u, 3u, 4u}) {
    setRenderer(true);
    setPs1Scale(scale);
    gpu.screen->setOverscan(false);
    scanoutGpuSetup(3, false, false, false, false, false, 0);
    gpu.screen->setOverscan(false);
    clearVram(to16Color(0x00, 0x00, 0xf8));
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 0, false);
    //Diagonal edge across the displayed 640x240 region (non-integer 2560->720 x downsample,
    //896->540 y upscale at 4x; 2x/3x are also non-integer).
    submitWords({0x20000000u | colorWord(0xf8, 0xf8, 0xf8),
                 xyWord(60, 20), xyWord(60, 220), xyWord(560, 220)});
    pumpIdle();
    std::vector<u32> pixels;
    constexpr u32 extentW = 720, extentH = 540;
    CHECK(gpu.vulkanPresentOffscreenPixels(pixels, extentW, extentH), "%ux filtered present render", scale);
    CHECK(pixels.size() == (size_t)extentW * extentH, "%ux filtered present size", scale);
    u32 intermediates = 0, intermediateRows = 0;
    u32 interiorWrong = 0, exteriorWrong = 0;
    if(pixels.size() == (size_t)extentW * extentH) {
      auto px = [&](u32 x, u32 y) -> u32 { return pixels[(size_t)y * extentW + x] & 0xffffffu; };
      for(u32 y = 20; y < 525; y++) {
        bool rowHasIntermediate = false;
        for(u32 x = 30; x < 630; x++) {
          u32 c = px(x, y);
          if(c != bgRgb && c != fgRgb) {
            intermediates++;
            rowHasIntermediate = true;
          }
        }
        if(rowHasIntermediate) intermediateRows++;
      }
      //Interior of the triangle stays exact foreground; exterior stays exact background.
      for(u32 y = 450; y < 470; y++)
        for(u32 x = 120; x < 140; x++)
          if(px(x, y) != fgRgb) interiorWrong++;
      for(u32 y = 40; y < 60; y++)
        for(u32 x = 480; x < 520; x++)
          if(px(x, y) != bgRgb) exteriorWrong++;
      CHECK(interiorWrong == 0, "%ux triangle interior stays exact (%u wrong)", scale, interiorWrong);
      CHECK(exteriorWrong == 0, "%ux triangle exterior stays exact (%u wrong)", scale, exteriorWrong);
      CHECK(intermediates > 80, "%ux diagonal edge resolves intermediate pixels (%u)", scale, intermediates);
      CHECK(intermediateRows > 60, "%ux diagonal edge smooths across rows (%u rows)", scale, intermediateRows);
    }
  }
  setPs1Scale(1);
  gpu.screen->setOverscan(true);
}

auto testVulkanPresentHiResBorderClamp() -> void {
  setRenderer(true);
  setPs1Scale(4);
  gpu.screen->setOverscan(false);
  scanoutGpuSetup(3, false, false, false, false, false, 0);
  gpu.screen->setOverscan(false);
  const u16 bright = to16Color(0xf8, 0xf8, 0x00);
  const u16 dark = to16Color(0x00, 0x00, 0xf8);
  clearVram(bright);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  //The displayed native source rect is x 24..639, y 8..231; adjacent VRAM outside it stays bright.
  submitWords({0x60000000u | colorWord(0x00, 0x00, 0xf8), xyWord(24, 8),
               u32(616) | (u32(224) << 16)});
  pumpIdle();
  std::vector<u32> hi;
  CHECK(gpu.vulkanReadHiResPixels(hi), "4x border clamp hi target read");
  const u32 tw = 4096;
  if(hi.size() == (size_t)tw * 2048) {
    auto hw = [&](u32 x, u32 y) -> u32 { return hi[(size_t)y * tw + x] & 0x7fffu; };
    CHECK(hw(95, 40) == (bright & 0x7fff) && hw(96, 40) == (dark & 0x7fff),
          "4x border fixture left dark/bright split");
    CHECK(hw(2559, 40) == (dark & 0x7fff) && hw(2560, 40) == (bright & 0x7fff),
          "4x border fixture right dark/bright split");
    CHECK(hw(120, 31) == (bright & 0x7fff) && hw(120, 32) == (dark & 0x7fff),
          "4x border fixture top dark/bright split");
    CHECK(hw(120, 927) == (dark & 0x7fff) && hw(120, 928) == (bright & 0x7fff),
          "4x border fixture bottom dark/bright split");
  }
  std::vector<u32> pixels;
  constexpr u32 extentW = 1440, extentH = 1080;
  CHECK(gpu.vulkanPresentOffscreenPixels(pixels, extentW, extentH), "4x border clamp present render");
  CHECK(pixels.size() == (size_t)extentW * extentH, "4x border clamp present size");
  const u32 darkRgb = 0x00ff0000u; // r=0, g=0, b=255 (low byte r)
  if(pixels.size() == (size_t)extentW * extentH) {
    auto px = [&](u32 x, u32 y) -> u32 { return pixels[(size_t)y * extentW + x] & 0xffffffu; };
    CHECK(px(720, 0) == darkRgb, "4x top border does not bleed bright VRAM (0x%06x)", px(720, 0));
    CHECK(px(720, extentH - 1) == darkRgb, "4x bottom border does not bleed bright VRAM (0x%06x)",
          px(720, extentH - 1));
    CHECK(px(0, 540) == darkRgb, "4x left border does not bleed bright VRAM (0x%06x)", px(0, 540));
    CHECK(px(1385, 540) == darkRgb, "4x right valid edge does not bleed bright VRAM (0x%06x)",
          px(1385, 540));
    CHECK(px(720, 540) == darkRgb, "4x interior stays exact dark (0x%06x)", px(720, 540));
  }
  setPs1Scale(1);
  gpu.screen->setOverscan(true);
}

auto testVulkanRowUploadTargeted() -> void {
  setRenderer(true);
  setPs1Scale(1);
  resetGpu();
  clearVram(0);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  //Consume the initial full upload and leave GPU-dirty rows 100..115.
  submitWords({0x60000000u | colorWord(0xf8, 0x40, 0x80), xyWord(40, 100), u32(16) | (u32(16) << 16)});
  pumpIdle();
  gpu.vulkanResetStats();

  //Disjoint 1-row host upload: zero GPU wait, zero readback, exactly one 4 KiB row uploaded.
  gpu.vramHostPrepareWrite(400, 300, 16, 1);
  auto st = gpu.vulkanStats();
  CHECK(st.hostSyncs == 0 && st.hostSyncKB == 0, "disjoint 1-row prepare does no GPU readback (%llu, %llu KB)",
        (unsigned long long)st.hostSyncs, (unsigned long long)st.hostSyncKB);
  CHECK(st.fullUploads == 0 && st.rowUploads == 0 && st.uploadKB == 0, "disjoint prepare uploads nothing yet");
  const u16 uploaded = to16Color(0xf8, 0x20, 0x20);
  for(u32 x = 0; x < 16; x++) gpu.vram2D[300][400 + x] = uploaded;
  gpu.vramHostModifiedRect(400, 300, 16, 1);
  //A 15bpp textured rectangle samples the uploaded row from GPU device VRAM.
  setDrawMode(0, 2, false, false, false, false, 6, 1);  //pageBaseX=384, pageBaseY=256
  submitWords({0x65000000u | colorWord(0xff, 0xff, 0xff), xyWord(60, 60), texWord(16, 44),
               u32(16) | (u32(1) << 16)});
  pumpIdle();
  st = gpu.vulkanStats();
  CHECK(st.fullUploads == 0, "1-row upload is not a full upload (%llu)", (unsigned long long)st.fullUploads);
  CHECK(st.rowUploads == 1, "1-row upload issues exactly one row upload (%llu)", (unsigned long long)st.rowUploads);
  CHECK(st.uploadKB == 2, "1-row upload is 2 KiB, not 1 MiB (%llu KB)", (unsigned long long)st.uploadKB);
  CHECK(st.hostSyncs == 0, "disjoint upload frame performs no GPU readback (%llu)", (unsigned long long)st.hostSyncs);
  CHECK(readVramPixel(60, 60) == uploaded, "GPU samples the uploaded row byte-exactly");

  //Fresh GPU-dirty rows 120..135, then a 1-row host write overlapping only row 120.
  submitWords({0x60000000u | colorWord(0xf8, 0x40, 0x80), xyWord(40, 120), u32(16) | (u32(16) << 16)});
  pumpIdle();
  const u16 drawn = to16Color(0xf8, 0x40, 0x80);
  gpu.vulkanResetStats();
  gpu.vramHostPrepareWrite(500, 120, 4, 1);
  st = gpu.vulkanStats();
  CHECK(st.hostSyncs == 1, "overlapping prepare performs one coalesced row readback (%llu)",
        (unsigned long long)st.hostSyncs);
  CHECK(st.hostSyncKB == 2, "overlapping prepare reads back only the intersecting 2 KiB row (%llu KB)",
        (unsigned long long)st.hostSyncKB);
  CHECK(gpu.vram2D[120][40] == drawn, "targeted readback preserves the GPU-drawn pixel in row 120");
  CHECK(gpu.vram2D[121][40] == 0, "non-intersecting GPU-dirty row 121 is not read back yet");
  const u16 replacement = to16Color(0x20, 0xf8, 0x40);
  for(u32 x = 0; x < 4; x++) gpu.vram2D[120][500 + x] = replacement;
  gpu.vramHostModifiedRect(500, 120, 4, 1);
  gpu.vulkanResetStats();
  setDrawMode(0, 2, false, false, false, false, 7, 0);  //pageBaseX=448, pageBaseY=0
  submitWords({0x65000000u | colorWord(0xff, 0xff, 0xff), xyWord(80, 70), texWord(52, 120),
               u32(4) | (u32(1) << 16)});
  pumpIdle();
  st = gpu.vulkanStats();
  CHECK(st.fullUploads == 0 && st.rowUploads == 1 && st.uploadKB == 2,
        "overlapping 1-row write uploads only its row (%llu full, %llu rows, %llu KB)",
        (unsigned long long)st.fullUploads, (unsigned long long)st.rowUploads, (unsigned long long)st.uploadKB);
  CHECK(readVramPixel(80, 70) == replacement, "GPU sees the targeted overlapping row upload");
  CHECK(readVramPixel(40, 121) == drawn, "other GPU-dirty rows remain byte-exact after targeted sync");
  setPs1Scale(1);
}

auto testVulkanBatchedAlphaRect() -> void {
  auto runBatch = [&](bool vulkan) -> std::pair<u64, u32> {
    setRenderer(vulkan);
    setPs1Scale(1);
    resetGpu();
    clearVram(0);
    uploadTextureFixture();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(3, 0, false, false, false, false, 0, 0);
    setTextureWindow(0, 0, 0, 0);
    gpu.io.texturePaletteX = 0;
    gpu.io.texturePaletteY = 400;
    gpu.renderer.textureBlendPixels = 0;
    gpu.renderer.textureCycles = 0;
    std::vector<u32> sequences;
    for(u32 i = 0; i < 12; i++) {
      auto render = benchCaptureRender(0x66);
      render.v0 = ares::PlayStation::GPU::Vertex()
        .setColor(0x80 + i * 5, 0x60, 0xc0 - i * 4)
        .setPoint(40 + (i % 4) * 7, 80 + (i / 4) * 5)
        .setTexel(1 + (i % 5), 2 + (i % 3));
      render.size = ares::PlayStation::GPU::Size().setSize(20, 12);
      sequences.push_back(gpu.renderer.queue(render));
    }
    gpu.renderer.synchronize();
    gpu.vramSyncToHostIfDirty();
    Digest digest;
    digest.addVram();
    return {digest.value, gpu.renderer.textureBlendPixels};
  };
  auto sw = runBatch(false);
  auto vk = runBatch(true);
  CHECK(vk.first == sw.first, "batched alphaRect VRAM matches Software (0x%016llx != 0x%016llx)",
        (unsigned long long)vk.first, (unsigned long long)sw.first);
  CHECK(vk.second > 0, "Vulkan analytical blended-pixel estimate is nonzero (%u)", vk.second);
  CHECK(gpu.renderer.textureCycles > 0, "Vulkan analytical texture-cycle estimate is nonzero");

  //Counters batch into one submission/render pass with zero per-alphaRect flushes.
  setRenderer(true);
  setPs1Scale(1);
  resetGpu();
  clearVram(0);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(3, 0, false, false, false, false, 0, 0);
  setTextureWindow(0, 0, 0, 0);
  gpu.io.texturePaletteX = 0;
  gpu.io.texturePaletteY = 400;
  submitWords({0x60000000u | colorWord(0, 0, 0), xyWord(900, 500), u32(1) | (u32(1) << 16)});
  pumpIdle();
  gpu.vulkanResetStats();
  for(u32 i = 0; i < 12; i++) {
    auto render = benchCaptureRender(0x66);
    render.v0 = ares::PlayStation::GPU::Vertex()
      .setColor(0x80 + i * 5, 0x60, 0xc0 - i * 4)
      .setPoint(40 + (i % 4) * 7, 80 + (i / 4) * 5)
      .setTexel(1 + (i % 5), 2 + (i % 3));
    render.size = ares::PlayStation::GPU::Size().setSize(20, 12);
    gpu.renderer.queue(render);
  }
  gpu.renderer.synchronize();
  auto st = gpu.vulkanStats();
  CHECK(st.submits == 1, "12 batched alphaRects submit once (%llu)", (unsigned long long)st.submits);
  CHECK(st.renderPasses == 1, "12 batched alphaRects use one render pass (%llu)", (unsigned long long)st.renderPasses);
  CHECK(st.alphaFlushes == 0, "alphaRect counter array did not fill/flush (%llu)", (unsigned long long)st.alphaFlushes);
  setPs1Scale(1);
}

auto testVulkanHazardBarriersAndUnifiedPass() -> void {
  auto makeFlat = [&](s32 x, s32 y, u32 r, u32 g, u32 b) -> ares::PlayStation::GPU::Render {
    auto render = benchCaptureRender(0x60);
    render.v0 = ares::PlayStation::GPU::Vertex().setColor(r, g, b).setPoint(x, y);
    render.size = ares::PlayStation::GPU::Size().setSize(8, 8);
    return render;
  };
  setRenderer(true);
  setPs1Scale(1);
  resetGpu();
  clearVram(0);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  //Consume the initial upload so the measured batch only holds draws.
  submitWords({0x60000000u | colorWord(1, 2, 3), xyWord(0, 0), u32(1) | (u32(1) << 16)});
  pumpIdle();
  gpu.vulkanResetStats();
  for(u32 i = 0; i < 16; i++) {
    auto render = makeFlat((s32)((i % 8) * 96 + 8), (s32)((i / 8) * 64 + 8), 0x40 + i * 8, 0x80, 0xc0);
    gpu.renderer.queue(render);
  }
  gpu.renderer.synchronize();
  auto st = gpu.vulkanStats();
  CHECK(st.submits == 1, "disjoint primitives batch into one submit (%llu)", (unsigned long long)st.submits);
  CHECK(st.renderPasses == 1, "disjoint primitives use one render pass (%llu)", (unsigned long long)st.renderPasses);
  CHECK(st.barriers == 0, "disjoint primitives need no explicit barriers (%llu)",
        (unsigned long long)st.barriers);

  //Overlapping primitives must still order exactly and emit hazards.
  auto overlappingDigest = [&](bool vulkan) -> u64 {
    setRenderer(vulkan);
    setPs1Scale(1);
    resetGpu();
    clearVram(0);
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 0, false);
    for(u32 i = 0; i < 8; i++) {
      auto render = makeFlat(40 + (s32)i * 2, 60 + (s32)i * 2, 0x20 + i * 24, 0x90 - i * 8, 0xf0 - i * 12);
      gpu.renderer.queue(render);
    }
    gpu.renderer.synchronize();
    return fnvVram();
  };
  u64 swOverlap = overlappingDigest(false);
  u64 vkOverlap = overlappingDigest(true);
  CHECK(vkOverlap == swOverlap, "overlapping draws stay byte-exact under hazard barriers (0x%016llx != 0x%016llx)",
        (unsigned long long)vkOverlap, (unsigned long long)swOverlap);

  //Mixed 1x and 2x ops in one frame stay exact and share one unified render pass.
  auto mixedDigest = [&](bool vulkan, u32 scale, u64* barriersOut = nullptr) -> u64 {
    setRenderer(vulkan);
    setPs1Scale(scale);
    resetGpu();
    clearVram(0);
    uploadTextureFixture();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 0, true, false, false, false, 0, 0);
    setTextureWindow(0, 0, 0, 0);
    gpu.io.texturePaletteX = 0;
    gpu.io.texturePaletteY = 400;
    //Consume the initial full upload.
    submitWords({0x60000000u | colorWord(0, 0, 0), xyWord(0, 0), u32(1) | (u32(1) << 16)});
    pumpIdle();
    if(vulkan) gpu.vulkanResetStats();
    for(u32 i = 0; i < 6; i++) {
      auto textured = benchCaptureRender(0x64);
      textured.v0 = ares::PlayStation::GPU::Vertex()
        .setColor(0x90, 0xc0, 0x60)
        .setPoint(60 + (s32)i * 6, 90 + (s32)i * 4)
        .setTexel(1 + i, 2 + (i % 3));
      textured.size = ares::PlayStation::GPU::Size().setSize(24, 16);
      gpu.renderer.queue(textured);
      auto flat = makeFlat(70 + (s32)i * 5, 110 + (s32)i * 3, 0x40 + i * 20, 0x80, 0xc0);
      gpu.renderer.queue(flat);
    }
    gpu.renderer.synchronize();
    if(vulkan) {
      auto st = gpu.vulkanStats();
      CHECK(st.renderPasses <= 3, "mixed 1x/%ux ops use at most 3 passes (%llu)", scale,
            (unsigned long long)st.renderPasses);
      CHECK(st.submits == 1, "mixed 1x/%ux ops submit once (%llu)", scale, (unsigned long long)st.submits);
      if(barriersOut) *barriersOut = st.barriers;
    }
    gpu.vramSyncToHostIfDirty();
    Digest digest;
    digest.addVram();
    return digest.value;
  };
  u64 swMixed = mixedDigest(false, 1);
  u64 vkMixed2 = mixedDigest(true, 2);
  CHECK(vkMixed2 == swMixed, "mixed textured/flat batch at 2x matches Software canonical state (0x%016llx != 0x%016llx)",
        (unsigned long long)vkMixed2, (unsigned long long)swMixed);
  u64 vkMixed4 = mixedDigest(true, 4);
  CHECK(vkMixed4 == swMixed, "mixed textured/flat batch at 4x matches Software canonical state (0x%016llx != 0x%016llx)",
        (unsigned long long)vkMixed4, (unsigned long long)swMixed);
  setPs1Scale(1);
}

auto setTestEnv(const char* name, const char* value) -> void {
#if defined(_WIN32)
  _putenv_s(name, value ? value : "");
#else
  if(value) setenv(name, value, 1);
  else unsetenv(name);
#endif
}

auto unsetTestEnv(const char* name) -> void {
#if defined(_WIN32)
  _putenv_s(name, "");
#else
  unsetenv(name);
#endif
}

auto testVulkanNoDualSrcBlendFallback() -> void {
  setTestEnv("PHOBOS_PS1_VK_NO_DUAL_SRC", "1");
  ares::PlayStation::option("Renderer", "Vulkan");
  ares::PlayStation::option("Renderer Check", "Pass");
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  ares::Node::Object root = std::make_shared<ares::Core::Object>("ps1-gpu-nodual");
  gpu.load(root);
  resetGpu();
  CHECK(gpu.rendererVulkanActive(), "no-dual-source test runs on Vulkan");
  CHECK(!gpu.vulkanDualSrcBlendActive(), "dual-source blend is disabled for the fallback test");
  auto scenario = []() {
    clearVram(0x1010);
    uploadTextureFixture();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setTextureWindow(0, 0, 0, 0);
    for(u32 semi = 0; semi < 4; semi++) {
      setDrawMode(semi, 0, false);
      submitWords({0x66000000u | colorWord(0xa0, 0x70, 0x50), xyWord(30 + (s32)semi * 28, 30),
        texWord(0, 0, 0, 400), u32(16) | (u32(16) << 16)});
      setDrawMode(semi, 0, false);
      submitWords({0x62000000u | colorWord(0x40, 0x90, 0xc0), xyWord(140 + (s32)semi * 20, 50),
        u32(16) | (u32(12) << 16)});
    }
  };
  setRenderer(false);
  resetGpu();
  scenario();
  u64 sw = featureVramHash();
  setRenderer(true);
  resetGpu();
  CHECK(gpu.rendererVulkanActive() && !gpu.vulkanDualSrcBlendActive(),
        "no-dual-source return to Vulkan keeps the fallback pipelines");
  scenario();
  u64 vk = featureVramHash();
  CHECK(vk == sw, "non-dual-source 2-pass semi fallback matches Software VRAM (0x%016llx != 0x%016llx)",
        (unsigned long long)vk, (unsigned long long)sw);
  gpu.unload();
  root.reset();
  unsetTestEnv("PHOBOS_PS1_VK_NO_DUAL_SRC");
  ares::PlayStation::option("Renderer", "Vulkan");
}

auto testVulkanFilterNoDualSrcSTP() -> void {
  setTestEnv("PHOBOS_PS1_VK_NO_DUAL_SRC", "1");
  ares::PlayStation::option("Renderer", "Vulkan");
  ares::PlayStation::option("Renderer Check", "Pass");
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  ares::Node::Object root = std::make_shared<ares::Core::Object>("ps1-gpu-filter-nodual");
  gpu.load(root);
  resetGpu();
  CHECK(gpu.rendererVulkanActive(), "filter NO_DUAL_SRC test runs on Vulkan");
  CHECK(!gpu.vulkanDualSrcBlendActive(), "dual-source blend disabled for filter NO_DUAL_SRC test");
  //Software canonical reference for a textured-alpha/STP scenario.
  setRenderer(false);
  ares::PlayStation::setTextureFiltering(0, 0);
  resetGpu();
  featureScenario(0);
  u64 swHash = featureVramHash();
  setRenderer(true);
  ares::PlayStation::setTextureFiltering(1, 4);
  resetGpu();
  CHECK(gpu.vulkanFilterTargetActive(), "Bilinear activates the MRT filter target with NO_DUAL_SRC");
  featureScenario(0);
  pumpIdle();
  u64 vkHash = featureVramHash();
  CHECK(vkHash == swHash, "NO_DUAL_SRC filtered alpha/STP canonical VRAM matches Software (0x%016llx != 0x%016llx)",
        (unsigned long long)vkHash, (unsigned long long)swHash);
  std::vector<u32> fp;
  CHECK(gpu.vulkanReadFilterPixels(fp), "NO_DUAL_SRC filter read");
  u32 badAlpha = 0, lit = 0;
  for(auto p : fp) {
    u32 a = (p >> 24) & 0xff;
    if(a != 0 && a != 255) badAlpha++;
    if(p & 0xffffffu) lit++;
  }
  CHECK(lit > 0, "NO_DUAL_SRC filtered target drew textured pixels");
  CHECK(badAlpha == 0, "NO_DUAL_SRC filtered target alpha stays binary STP/mask (%u non-binary)", badAlpha);
  ares::PlayStation::setTextureFiltering(0, 0);
  CHECK(!gpu.vulkanFilterTargetActive(), "NO_DUAL_SRC Nearest switch frees the filter target");
  gpu.unload();
  root.reset();
  unsetTestEnv("PHOBOS_PS1_VK_NO_DUAL_SRC");
  ares::PlayStation::option("Renderer", "Vulkan");
}

auto testVulkanForcedInitFailureFallback() -> void {
  ares::PlayStation::option("Renderer", "Vulkan");
  ares::PlayStation::option("Renderer Check", "Fail");
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  ares::Node::Object fallbackRoot = std::make_shared<ares::Core::Object>("ps1-gpu-fallback");
  gpu.load(fallbackRoot);
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  gpu.pixelAccuracySetting->setValue(false);
  gpu.power(true);
  ares::scheduler.reset();
  ares::scheduler.setSynchronize(true);
  CHECK(!gpu.rendererVulkanActive(), "forced renderer check failure falls back to Software");
  CHECK(gpu.rendererVulkanNotice().size() > 0, "forced renderer check failure has a notice");
  hostVramBeginWrite();
  for(u32 y = 0; y < 512; y++) for(u32 x = 0; x < 1024; x++) gpu.vram2D[y][x] = 0x2222;
  hostVramEndWrite();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  submitWords({0x60000000u | colorWord(0x20, 0xf8, 0x60), xyWord(20, 20), u32(6) | (u32(6) << 16)});
  pumpIdle();
  u16 want = to16Color(0x20, 0xf8, 0x60);
  CHECK(readVramPixel(20, 20) == want && readVramPixel(25, 25) == want, "fallback Software renders after forced check failure");
  CHECK(readVramPixel(19, 20) == 0x2222, "fallback Software leaves neighbors");
  gpu.unload();
  fallbackRoot.reset();
  ares::PlayStation::option("Renderer Check", "Pass");
}


//---------------------------------------------------------------------------------------------------------------
//Track 7: optional Vulkan display-space bilinear/anisotropic texture filtering and lazy MRT target.

auto ps1SetFilter(u32 mode, u32 aniso) -> void {
  ares::PlayStation::setTextureFiltering(mode, aniso);
}

auto ps1FilterPixels(std::vector<u32>& pixels) -> bool {
  return gpu.vulkanReadFilterPixels(pixels);
}

auto ps1Px(const std::vector<u32>& p, u32 stride, u32 x, u32 y) -> u32 {
  return p[(size_t)y * stride + x];
}
auto ps1R(u32 v) -> u32 { return v & 0xff; }
auto ps1G(u32 v) -> u32 { return (v >> 8) & 0xff; }
auto ps1B(u32 v) -> u32 { return (v >> 16) & 0xff; }
auto ps1A(u32 v) -> u32 { return (v >> 24) & 0xff; }
auto ps1Expand5(u32 c5) -> u32 { return (c5 << 3) | (c5 >> 2); }

auto ps1DrawTexturedQuad(u32 command, u32 depth, s32 x0, s32 y0, s32 x1, s32 y1,
                         u32 u0, u32 v0, u32 u1, u32 v1, u32 u2, u32 v2, u32 u3, u32 v3,
                         u32 semi = 0, u32 paletteX = 0, u32 paletteY = 0,
                         u32 pageX = 0, u32 pageY = 0) -> void {
  submitWords({
    (command << 24) | colorWord(0x80, 0x80, 0x80),
    xyWord(x0, y0), texWord(u0, v0, paletteX, paletteY),
    xyWord(x1, y0), pageWord(u1, v1, pageX, pageY, semi, depth),
    xyWord(x0, y1), lowUV(u2, v2),
    xyWord(x1, y1), lowUV(u3, v3),
  });
}

auto ps1DrawTexturedTriangle(u32 command, u32 depth, s32 x0, s32 y0, s32 x1, s32 y1, s32 x2, s32 y2,
                             u32 u0, u32 v0, u32 u1, u32 v1, u32 u2, u32 v2,
                             u32 semi = 0, u32 paletteX = 0, u32 paletteY = 0,
                             u32 pageX = 0, u32 pageY = 0) -> void {
  submitWords({
    (command << 24) | colorWord(0x80, 0x80, 0x80),
    xyWord(x0, y0), texWord(u0, v0, paletteX, paletteY),
    xyWord(x1, y1), pageWord(u1, v1, pageX, pageY, semi, depth),
    xyWord(x2, y2), lowUV(u2, v2),
  });
}

auto ps1DefaultDrawState() -> void {
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setTextureWindow(0, 0, 0, 0);
}

auto testVulkanFilterDefaultAndCanonicalInvariance() -> void {
  setRenderer(true);
  setPs1Scale(1);
  ps1SetFilter(0, 0);
  resetGpu();
  CHECK(!gpu.vulkanFilterTargetActive(), "default Nearest/Off allocates no filter target");
  clearVram(0);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 2, false);
  submitWords({0x65000000u | colorWord(0x80, 0x80, 0x80), xyWord(20, 20), texWord(0, 0),
               u32(16) | (u32(16) << 16)});
  pumpIdle();
  CHECK(!gpu.vulkanFilterTargetActive(), "Nearest/Off keeps the lazy filter target unallocated after draws");

  //Canonical 1x VRAM and hi-res readbacks stay byte-identical to Nearest (and Software) while
  //Bilinear / Bilinear (3D Only) / every anisotropy cap run.
  setRenderer(false); setPs1Scale(1); ps1SetFilter(0, 0);
  resetGpu(); featureScenario(0); u64 swCanonical = featureVramHash();
  setRenderer(true); setPs1Scale(2); ps1SetFilter(0, 0);
  resetGpu(); featureScenario(0); u64 nearestVram = featureVramHash();
  CHECK(nearestVram == swCanonical, "2x Nearest canonical VRAM matches Software (0x%016llx != 0x%016llx)",
        (unsigned long long)nearestVram, (unsigned long long)swCanonical);
  std::vector<u32> nearestHi;
  CHECK(gpu.vulkanReadHiResPixels(nearestHi), "2x Nearest hi read");
  u64 nearestHiHash = fnvBytes(nearestHi.data(), nearestHi.size() * sizeof(u32));
  struct FilterCase { u32 mode; u32 aniso; };
  const FilterCase cases[] = {{1,0}, {1,2}, {1,4}, {1,8}, {1,16}, {2,0}, {2,4}, {2,16}};
  for(auto c : cases) {
    setRenderer(true); setPs1Scale(2); ps1SetFilter(c.mode, c.aniso);
    resetGpu(); featureScenario(0); pumpIdle();
    CHECK(gpu.vulkanFilterTargetActive(), "filter target active for mode %u aniso %u", c.mode, c.aniso);
    u64 vram = featureVramHash();
    CHECK(vram == swCanonical, "mode %u aniso %u canonical VRAM matches Software (0x%016llx != 0x%016llx)",
          c.mode, c.aniso, (unsigned long long)vram, (unsigned long long)swCanonical);
    std::vector<u32> hi;
    CHECK(gpu.vulkanReadHiResPixels(hi), "mode %u aniso %u hi read", c.mode, c.aniso);
    u64 hiHash = fnvBytes(hi.data(), hi.size() * sizeof(u32));
    CHECK(hiHash == nearestHiHash, "mode %u aniso %u hi-res pixels stay canonical (0x%016llx != 0x%016llx)",
          c.mode, c.aniso, (unsigned long long)hiHash, (unsigned long long)nearestHiHash);
  }
  ps1SetFilter(0, 0);
  setPs1Scale(1);
  CHECK(!gpu.vulkanFilterTargetActive(), "switching back to Nearest frees the lazy filter target");
}

auto testVulkanBilinearTextureTypesAndPresent() -> void {
  setRenderer(true);
  setPs1Scale(1);
  ps1SetFilter(1, 0);
  resetGpu();
  CHECK(gpu.vulkanFilterTargetActive(), "Bilinear activates the lazy MRT target");

  //15bpp: two texels (r5=1, r5=31) magnified across 64 px must give smooth 8-bit values.
  clearVram(0);
  upload(0, 0, 2, 1, {u16(1), u16(31)});
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 2, false);
  ps1DrawTexturedQuad(0x2d, 2, 20, 20, 84, 84, 0, 0, 1, 0, 0, 0, 1, 0);
  pumpIdle();
  std::vector<u32> fp;
  CHECK(ps1FilterPixels(fp), "15bpp filter read");
  CHECK(fp.size() == (size_t)1024 * 512, "15bpp filter size");
  if(fp.size() == (size_t)1024 * 512) {
    u32 unique = 0;
    bool seen[256] = {};
    u32 nonExpansion = 0;
    bool isExp[256] = {};
    for(u32 c5 = 0; c5 < 32; c5++) isExp[ps1Expand5(c5)] = true;
    u32 minR = 255, maxR = 0;
    for(u32 x = 24; x < 80; x++) {
      u32 r = ps1R(ps1Px(fp, 1024, x, 50));
      if(!seen[r]) { seen[r] = true; unique++; if(!isExp[r]) nonExpansion++; }
      minR = std::min(minR, r); maxR = std::max(maxR, r);
    }
    CHECK(unique >= 20, "15bpp bilinear yields a smooth 8-bit gradient (%u unique red values)", unique);
    CHECK(nonExpansion >= 5, "15bpp bilinear values are 8-bit smooth, not re-crushed to 5-bit (%u non-expansion)", nonExpansion);
    CHECK(minR <= 30 && maxR >= 225, "15bpp bilinear spans dark to bright (%u..%u)", minR, maxR);
    u32 canonicalMin = 255, canonicalMax = 0;
    //Canonical attachment remains the exact 2-level nearest result; sample subpixel-0 at 1x via resolve.
    gpu.vramSyncToHostIfDirty();
    canonicalMin = std::min(ps1Expand5(gpu.vram2D[50][21] & 31), ps1Expand5(gpu.vram2D[50][70] & 31));
    canonicalMax = std::max(ps1Expand5(gpu.vram2D[50][21] & 31), ps1Expand5(gpu.vram2D[50][70] & 31));
    CHECK(canonicalMin == 8 && canonicalMax == 255, "15bpp canonical VRAM stays the exact two nearest texels (%u,%u)",
          canonicalMin, canonicalMax);
  }

  //4bpp CLUT: red -> green -> blue -> yellow nibbles across one word.
  clearVram(0);
  upload(0, 450, 4, 1, {u16(0x001f), u16(0x03e0), u16(0x7c00), u16(0x03ff)});
  upload(0, 0, 1, 1, {u16(0x3210)});
  setDrawMode(0, 0, false);
  ps1DrawTexturedQuad(0x2d, 0, 20, 20, 84, 84, 0, 0, 3, 0, 0, 0, 3, 0, 0, 0, 450);
  pumpIdle();
  CHECK(ps1FilterPixels(fp), "4bpp filter read");
  if(fp.size() == (size_t)1024 * 512) {
    bool sawExact = false, sawBlend = false;
    for(u32 x = 20; x < 84; x++) {
      u32 p = ps1Px(fp, 1024, x, 50);
      if(ps1R(p) > 150 && ps1G(p) < 80 && ps1B(p) < 40) sawExact = true;  // red-dominant texel
      if(ps1R(p) > 60 && ps1R(p) < 200 && ps1G(p) > 60 && ps1G(p) < 200 && ps1B(p) < 20) sawBlend = true;
    }
    CHECK(sawExact && sawBlend, "4bpp CLUT bilinear blends CLUT entries (exact=%d blend=%d)", sawExact, sawBlend);
  }

  //8bpp CLUT: two indices per word across two words.
  clearVram(0);
  upload(0, 460, 4, 1, {u16(0x001f), u16(0x03e0), u16(0x7c00), u16(0x03ff)});
  upload(0, 0, 2, 1, {u16(0x0100), u16(0x0302)});
  setDrawMode(0, 1, false);
  ps1DrawTexturedQuad(0x2d, 1, 20, 20, 84, 84, 0, 0, 3, 0, 0, 0, 3, 0, 0, 0, 460);
  pumpIdle();
  CHECK(ps1FilterPixels(fp), "8bpp filter read");
  if(fp.size() == (size_t)1024 * 512) {
    bool sawExact = false, sawBlend = false;
    for(u32 x = 20; x < 84; x++) {
      u32 p = ps1Px(fp, 1024, x, 50);
      if(ps1G(p) > 150 && ps1R(p) < 80 && ps1B(p) < 40) sawExact = true;
      if(ps1R(p) > 60 && ps1R(p) < 200 && ps1G(p) > 60 && ps1G(p) < 200 && ps1B(p) < 20) sawBlend = true;
    }
    CHECK(sawExact && sawBlend, "8bpp CLUT bilinear blends CLUT entries (exact=%d blend=%d)", sawExact, sawBlend);
  }

  //Texture window: coordinates wrap through window mask/offset after bounds clamping.
  clearVram(0);
  std::vector<u16> winTex(16, u16(0x7fff));  //bright sentinel everywhere
  for(u32 x = 8; x < 12; x++) winTex[x] = u16(0x0421);  //dark c5=1 gray
  upload(0, 0, 16, 1, winTex);
  setTextureWindow(31, 0, 1, 0);
  setDrawMode(0, 2, false);
  ps1DrawTexturedQuad(0x2d, 2, 20, 20, 84, 84, 0, 0, 3, 0, 0, 0, 3, 0);
  pumpIdle();
  CHECK(ps1FilterPixels(fp), "texWindow filter read");
  if(fp.size() == (size_t)1024 * 512) {
    u32 maxR = 0, drawn = 0;
    for(u32 y = 30; y < 70; y++) for(u32 x = 30; x < 70; x++) {
      u32 p = ps1Px(fp, 1024, x, y);
      if((p & 0xffffffu) != 0) drawn++;
      maxR = std::max(maxR, ps1R(p));
    }
    CHECK(drawn > 200, "texWindow draw wrote pixels (%u)", drawn);
    CHECK(maxR <= 20, "texWindow maps taps into the masked/offset window only (maxR=%u)", maxR);
  }
  setTextureWindow(0, 0, 0, 0);

  //F_ERROR draws fall back to the exact canonical path (outFiltered == outColor).
  clearVram(0);
  upload(0, 0, 16, 1, {u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),
                         u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),u16(1),u16(31)});
  std::vector<u32> errorNearest;
  ps1SetFilter(0, 0);
  resetGpu();
  ps1DefaultDrawState();
  clearVram(0);
  upload(0, 0, 16, 1, {u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),
                       u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),u16(1),u16(31)});
  setDrawMode(0, 2, false);
  submitWords({0x65000000u | colorWord(0x80, 0x80, 0x80), xyWord(20, 20), texWord(3, 0),
               u32(16) | (u32(16) << 16)});
  pumpIdle();
  CHECK(ps1FilterPixels(errorNearest), "F_ERROR nearest read");
  ps1SetFilter(1, 0);
  resetGpu();
  ps1DefaultDrawState();
  clearVram(0);
  upload(0, 0, 16, 1, {u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),
                       u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),u16(1),u16(31)});
  setDrawMode(0, 2, false);
  submitWords({0x65000000u | colorWord(0x80, 0x80, 0x80), xyWord(20, 20), texWord(3, 0),
               u32(16) | (u32(16) << 16)});
  pumpIdle();
  std::vector<u32> errorFiltered;
  CHECK(ps1FilterPixels(errorFiltered), "F_ERROR filtered read");
  CHECK(errorNearest == errorFiltered, "F_ERROR draw keeps outFiltered byte-identical to canonical nearest");

  //Present smooth 8-bit at 1x and 4x: the display path must not re-quantise through 5-bit decode5.
  for(u32 scale : {1u, 4u}) {
    ps1SetFilter(1, 0);
    setPs1Scale(scale);
    gpu.screen->setOverscan(false);
    scanoutGpuSetup(1, false, false, false, false, false, 0);
    gpu.screen->setOverscan(false);
    ps1SetFilter(1, 0);
    clearVram(0);
    upload(0, 0, 2, 1, {u16(1), u16(31)});
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 2, false);
    ps1DrawTexturedQuad(0x2d, 2, 0, 0, 1023, 511, 0, 0, 1, 0, 0, 0, 1, 0);
    pumpIdle();
    std::vector<u32> present;
    constexpr u32 extentW = 640, extentH = 480;
    CHECK(gpu.vulkanPresentOffscreenPixels(present, extentW, extentH), "%ux filter present render", scale);
    CHECK(present.size() == (size_t)extentW * extentH, "%ux filter present size", scale);
    if(present.size() == (size_t)extentW * extentH) {
      bool isExp[256] = {};
      for(u32 c5 = 0; c5 < 32; c5++) isExp[ps1Expand5(c5)] = true;
      u32 nonExpansion = 0, guessed = 0;
      for(u32 y = 100; y < 380; y++) for(u32 x = 100; x < 540; x++) {
        u32 p = present[(size_t)y * extentW + x];
        if(!isExp[p & 0xff] || !isExp[(p >> 8) & 0xff]) nonExpansion++;
        if(p & 0xffffffu) guessed++;
      }
      CHECK(guessed > 10000, "%ux filtered present drew the gradient (%u lit)", scale, guessed);
      CHECK(nonExpansion > 1000, "%ux filtered present outputs smooth 8-bit without 5-bit re-quantising (%u)",
            scale, nonExpansion);
    }
  }
  gpu.screen->setOverscan(true);
  setPs1Scale(1);
  ps1SetFilter(0, 0);
}

auto testVulkanFilterTransparencyAndSTP() -> void {
  setRenderer(true);
  setPs1Scale(1);
  ps1SetFilter(1, 0);
  resetGpu();
  clearVram(0);
  upload(0, 0, 2, 1, {u16(0x7fff), u16(0x0000)});
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 2, false);
  ps1DrawTexturedQuad(0x2d, 2, 20, 20, 84, 84, 0, 0, 1, 0, 0, 0, 1, 0);
  pumpIdle();
  std::vector<u32> fp;
  CHECK(ps1FilterPixels(fp), "transparent boundary filter read");
  if(fp.size() == (size_t)1024 * 512) {
    u32 minR = 255, minG = 255, minB = 255, drawn = 0;
    for(u32 y = 30; y < 70; y++) for(u32 x = 24; x < 78; x++) {
      u32 p = ps1Px(fp, 1024, x, y);
      if((p & 0xffffffu) == 0) continue;
      drawn++;
      minR = std::min(minR, ps1R(p)); minG = std::min(minG, ps1G(p)); minB = std::min(minB, ps1B(p));
    }
    CHECK(drawn > 100, "transparent boundary drew opaque texel region (%u)", drawn);
    CHECK(minR >= 250 && minG >= 250 && minB >= 250,
          "0x0000 transparent texel is skipped with no dark fringe (%u,%u,%u)", minR, minG, minB);
  }

  //All-transparent texture discards; the filtered target stays untouched.
  clearVram(0);
  ps1SetFilter(0, 0);
  resetGpu();
  ps1DefaultDrawState();
  upload(0, 0, 2, 1, {u16(0), u16(0)});
  ps1SetFilter(1, 0);
  setDrawMode(0, 2, false);
  ps1DrawTexturedQuad(0x2d, 2, 20, 20, 84, 84, 0, 0, 1, 0, 0, 0, 1, 0);
  pumpIdle();
  CHECK(ps1FilterPixels(fp), "all-transparent filter read");
  if(fp.size() == (size_t)1024 * 512) {
    u32 lit = 0;
    for(auto p : fp) if((p & 0xffffffffu) != 0) lit++;
    CHECK(lit == 0, "all-transparent textured draw leaves the filtered target untouched (%u pixels)", lit);
  }

  //Binary STP/mask: all filtered pixels have alpha 0 or 255 even under two-pass semi blending.
  clearVram(0);
  ps1SetFilter(0, 0);
  resetGpu();
  ps1DefaultDrawState();
  uploadTextureFixture();
  ps1SetFilter(1, 4);
  for(u32 semi = 0; semi < 4; semi++) {
    setDrawMode(semi, 0, false);
    ps1DrawTexturedQuad(0x2e, 0, 30 + (s32)semi * 30, 120, 46 + (s32)semi * 30, 140,
                        0, 0, 8, 4, 2, 6, 10, 10, semi, 0, 400);
  }
  pumpIdle();
  CHECK(ps1FilterPixels(fp), "STP filter read");
  if(fp.size() == (size_t)1024 * 512) {
    u32 badAlpha = 0;
    for(auto p : fp) { u32 a = ps1A(p); if(a != 0 && a != 255) badAlpha++; }
    CHECK(badAlpha == 0, "filtered target alpha stays binary STP/mask (%u non-binary)", badAlpha);
  }
  ps1SetFilter(0, 0);
}

auto testVulkanFilterSemiModesAndModulation() -> void {
  setRenderer(true);
  setPs1Scale(1);
  ps1SetFilter(1, 0);
  //Background flat c5=16 (stored 132), foreground raw 15bpp texel c5=8 (stored 66) with STP=1.
  const u16 bgWord = to16Color(0x80, 0x80, 0x80);
  const u16 fgWord = u16((8) | (8 << 5) | (8 << 10) | 0x8000);
  for(u32 semi = 0; semi < 4; semi++) {
    resetGpu();
    ps1DefaultDrawState();
    clearVram(0);
    setMaskBits(false, false);
    setDrawMode(semi, 2, false);
    //Background untextured rectangle.
    submitWords({0x60000000u | colorWord(0x80, 0x80, 0x80), xyWord(20, 20), u32(16) | (u32(16) << 16)});
    upload(0, 0, 1, 1, {fgWord});
    setDrawMode(semi, 2, false);
    //Foreground 1x1 textured alpha raw rectangle sampling the STP texel over the background.
    submitWords({0x6f000000u | colorWord(0x80, 0x80, 0x80), xyWord(24, 24), texWord(0, 0)});
    pumpIdle();
    std::vector<u32> fp;
    CHECK(ps1FilterPixels(fp), "semi mode %u filter read", semi);
    if(fp.size() == (size_t)1024 * 512) {
      u32 p = ps1Px(fp, 1024, 24, 24);
      u32 r = ps1R(p), g = ps1G(p), b = ps1B(p);
      u32 want = semi == 0 ? 99 : (semi == 1 ? 198 : (semi == 2 ? 66 : 148));
      CHECK(std::abs((s32)r - (s32)want) <= 3 && std::abs((s32)g - (s32)want) <= 3 &&
            std::abs((s32)b - (s32)want) <= 3,
            "filtered semi mode %u RGB matches PS1 blend (got %u,%u,%u want ~%u)", semi, r, g, b, want);
      if(semi == 3) {
        CHECK(r < 170 && r > 135, "semi=3 outFiltered uses B + F/4, not B + F (%u)", r);
      }
    }
  }
  //Untextured semi modes 0..3: outFiltered == outColor with canonical blend/scaling behavior.
  for(u32 semi = 0; semi < 4; semi++) {
    resetGpu();
    ps1DefaultDrawState();
    clearVram(0);
    setMaskBits(false, false);
    setDrawMode(0, 2, false);
    submitWords({0x60000000u | colorWord(0x80, 0x80, 0x80), xyWord(20, 20), u32(16) | (u32(16) << 16)});
    setDrawMode(semi, 2, false);
    submitWords({0x62000000u | colorWord(0x80, 0x80, 0x80), xyWord(20, 20), u32(16) | (u32(16) << 16)});
    pumpIdle();
    std::vector<u32> fp;
    CHECK(ps1FilterPixels(fp), "untextured semi=%u filter read", semi);
    if(fp.size() == (size_t)1024 * 512) {
      u32 p = ps1Px(fp, 1024, 24, 24);
      u32 want = semi == 0 ? 132 : (semi == 1 ? 255 : (semi == 2 ? 0 : 165));
      CHECK(std::abs((s32)ps1R(p) - (s32)want) <= 3 && std::abs((s32)ps1G(p) - (s32)want) <= 3 &&
            std::abs((s32)ps1B(p) - (s32)want) <= 3,
            "untextured semi=%u outFiltered matches canonical blend (got %u,%u,%u want ~%u)",
            semi, ps1R(p), ps1G(p), ps1B(p), want);
    }
  }
  //Modulated solid texture (c5=15, white vertex color): canonical PS1 modulation uses c5*8.
  {
    resetGpu();
    ps1DefaultDrawState();
    clearVram(0);
    upload(0, 0, 1, 1, {u16(15 | (15 << 5) | (15 << 10))});
    setDrawMode(0, 2, false);
    submitWords({0x6c000000u | colorWord(0xff, 0xff, 0xff), xyWord(24, 24), texWord(0, 0)});
    pumpIdle();
    std::vector<u32> fp;
    CHECK(ps1FilterPixels(fp), "modulated brightness filter read");
    if(fp.size() == (size_t)1024 * 512) {
      u32 p = ps1Px(fp, 1024, 24, 24);
      CHECK(ps1R(p) == 239 && ps1G(p) == 239 && ps1B(p) == 239,
            "modulated filtered solid texture matches canonical c5*8 brightness (got %u,%u,%u want 239)",
            ps1R(p), ps1G(p), ps1B(p));
    }
  }
  ps1SetFilter(0, 0);
}

auto testVulkanFilterRectBilinearMagnification() -> void {
  const u16 sentinel = to16Color(0x00, 0xf8, 0x00);  //green atlas border outside sprite bounds
  const u16 darkRed = u16(4);
  const u16 brightRed = u16(31);
  (void)sentinel;
  for(u32 scale : {2u, 4u}) {
    //Mode 1 (Bilinear): magnified textured rectangle must produce smooth subpixel intermediates,
    //clamped to the sprite's UV bounds (no green atlas-border bleed), canonical outColor exact.
    auto run = [&](u32 mode, std::vector<u32>& fp, u64& canonicalHash) -> void {
      setRenderer(true);
      setPs1Scale(scale);
      ps1SetFilter(mode, 0);
      resetGpu();
      ps1DefaultDrawState();
      clearVram(0);
      std::vector<u16> tex(16 * 16, to16Color(0x00, 0xf8, 0x00));
      for(u32 y = 4; y < 8; y++) {
        for(u32 x = 4; x < 8; x++) tex[(size_t)y * 16 + x] = (x & 1u) ? brightRed : darkRed;
      }
      //Place the same 16x16 atlas at the page origin (x/y 0..15, page base 0,0).
      upload(0, 0, 16, 16, tex);
      //Repair the atlas: uploadTexture path writes rows 0..15; the helper above uploads 16x16 from (0,0).
      setDrawMode(0, 2, false);
      submitWords({0x65000000u | colorWord(0x80, 0x80, 0x80), xyWord(20, 20), texWord(4, 4),
                   u32(4) | (u32(4) << 16)});
      pumpIdle();
      CHECK(ps1FilterPixels(fp), "rect bilinear mode %u scale %u filter read", mode, scale);
      gpu.vramSyncToHostIfDirty();
      canonicalHash = fnvBytes(gpu.vram.data, gpu.vram.size);
      //Canonical outColor at 1x pixels 20..23 equals the exact sampled sprite texels.
      for(u32 dy = 0; dy < 4; dy++) for(u32 dx = 0; dx < 4; dx++) {
        u16 want = ((4 + dx) & 1u) ? brightRed : darkRed;
        CHECK(readVramPixel(20 + dx, 20 + dy) == want,
              "rect mode %u scale %u canonical pixel (%u,%u)=0x%04x want 0x%04x",
              mode, scale, 20 + dx, 20 + dy, readVramPixel(20 + dx, 20 + dy), want);
      }
    };
    std::vector<u32> fpBilinear, fp3D;
    u64 canonBilinear = 0, canon3D = 0;
    run(1, fpBilinear, canonBilinear);
    run(2, fp3D, canon3D);
    CHECK(canonBilinear == canon3D, "rect Bilinear and 3D-Only keep identical canonical VRAM");
    const u32 stride = 1024 * scale;
    if(fpBilinear.size() == (size_t)stride * (512 * scale) && fp3D.size() == fpBilinear.size()) {
      u32 intermediates = 0, unique = 0;
      bool seen[256] = {};
      u32 bleed = 0, wrong3D = 0;
      for(u32 sy = 0; sy < 4 * scale; sy++) for(u32 sx = 0; sx < 4 * scale; sx++) {
        u32 x = 20 * scale + sx, y = 20 * scale + sy;
        u32 pb = ps1Px(fpBilinear, stride, x, y);
        u32 p3 = ps1Px(fp3D, stride, x, y);
        if(ps1G(pb) != 0 || ps1B(pb) != 0) bleed++;
        u32 r = ps1R(pb);
        if(!seen[r]) { seen[r] = true; unique++; }
        if(r > 45 && r < 245) intermediates++;
        u16 texX = 4 + sx / scale;
        u16 wantWord = (texX & 1u) ? brightRed : darkRed;
        u32 wantR = ps1Expand5(wantWord & 31u);
        if(ps1R(p3) != wantR) wrong3D++;
      }
      CHECK(bleed == 0, "rect Bilinear scale %u does not bleed green atlas border (%u pixels)", scale, bleed);
      CHECK(unique >= 4 && intermediates > 10 * scale,
            "rect Bilinear scale %u produces smooth subpixel intermediates (unique=%u mid=%u)",
            scale, unique, intermediates);
      CHECK(wrong3D == 0, "rect Bilinear 3D-Only scale %u keeps blocks pixel-exact (%u wrong)", scale, wrong3D);
    }
    //3D-Only: every pixel inside each scale x scale block is exactly the sampled texel color.
    for(u32 dy = 0; dy < 4; dy++) for(u32 dx = 0; dx < 4; dx++) {
      u16 wantWord = ((4 + dx) & 1u) ? brightRed : darkRed;
      u32 wantR = ps1Expand5(wantWord & 31u);
      for(u32 sy = 0; sy < scale; sy++) for(u32 sx = 0; sx < scale; sx++) {
        u32 p = ps1Px(fp3D, stride, (20 + dx) * scale + sx, (20 + dy) * scale + sy);
        CHECK(ps1R(p) == wantR && ps1G(p) == 0 && ps1B(p) == 0,
              "rect 3D-Only scale %u block (%u,%u) exact (got %u,%u,%u want %u)",
              scale, dx, dy, ps1R(p), ps1G(p), ps1B(p), wantR);
      }
    }
  }
  ps1SetFilter(0, 0);
  setPs1Scale(1);
}

auto testVulkanFilterPartialUploadPreservesFiltered() -> void {
  for(u32 scale : {2u, 4u}) {
    setRenderer(true);
    setPs1Scale(scale);
    ps1SetFilter(1, 0);
    resetGpu();
    ps1DefaultDrawState();
    clearVram(0);
    upload(0, 0, 2, 1, {u16(1), u16(31)});
    setDrawMode(0, 2, false);
    //Smooth filtered geometry in VRAM rows 20..84.
    ps1DrawTexturedQuad(0x2d, 2, 20, 20, 84, 84, 0, 0, 1, 0, 0, 0, 1, 0);
    pumpIdle();
    std::vector<u32> before, after;
    CHECK(ps1FilterPixels(before), "partial upload before read scale %u", scale);
    const u32 stride = 1024 * scale;
    const size_t fullSize = (size_t)stride * (512 * scale);
    CHECK(before.size() == fullSize, "partial upload before size scale %u", scale);
    if(before.size() != fullSize) continue;
    //Region A: interior of the smooth filtered geometry.
    const u32 ax0 = 26 * scale, ax1 = 78 * scale, ay0 = 30 * scale, ay1 = 70 * scale;
    u32 smooth = 0;
    bool isExp[256] = {};
    for(u32 c5 = 0; c5 < 32; c5++) isExp[ps1Expand5(c5)] = true;
    for(u32 y = ay0; y < ay1; y++) for(u32 x = ax0; x < ax1; x++) {
      if(!isExp[ps1R(ps1Px(before, stride, x, y))]) smooth++;
    }
    CHECK(smooth > 1000, "partial upload fixture has smooth filtered region A (scale %u: %u)", scale, smooth);
    //Dirty GP0(A0h) host upload into disjoint rows 200..201 (x 100..103 only).
    std::vector<u16> uploadRow(4 * 2, u16(0x7fff));
    upload(100, 200, 4, 2, uploadRow);
    CHECK(ps1FilterPixels(after), "partial upload after read scale %u", scale);
    if(after.size() != fullSize) continue;
    //Region A must preserve its smooth filtered pixels (a full-target mirror would revert them).
    u32 changedA = 0;
    for(u32 y = ay0; y < ay1; y++) for(u32 x = ax0; x < ax1; x++) {
      if(ps1Px(before, stride, x, y) != ps1Px(after, stride, x, y)) changedA++;
    }
    CHECK(changedA == 0, "disjoint row upload preserves filtered geometry in region A (scale %u: %u changed)",
          scale, changedA);
    //Region B must reflect the newly uploaded bright texels at the target subpixels.
    u32 litB = 0;
    for(u32 sy = 0; sy < 2 * scale; sy++) for(u32 sx = 0; sx < 4 * scale; sx++) {
      u32 p = ps1Px(after, stride, 100 * scale + sx, 200 * scale + sy);
      if(ps1R(p) == 255 && ps1G(p) == 255 && ps1B(p) == 255) litB++;
    }
    CHECK(litB == 2 * scale * 4 * scale,
          "disjoint row upload mirrors into filtered target region B (scale %u: %u/%u)",
          scale, litB, 2 * scale * 4 * scale);
    //Canonical host VRAM also sees the upload.
    CHECK(readVramPixel(100, 200) == 0x7fff, "partial upload reflects in canonical VRAM scale %u", scale);
  }
  ps1SetFilter(0, 0);
  setPs1Scale(1);
}

auto testVulkanFilterBoundsAnd3DOnly() -> void {
  setRenderer(true);
  setPs1Scale(1);
  ps1SetFilter(1, 0);
  resetGpu();
  //Triangle UV bounds: dark valid texels 0..3, bright sentinel 4..7 must never bleed in.
  clearVram(0);
  std::vector<u16> tex(8, u16(0x7fff));
  for(u32 i = 0; i < 4; i++) tex[i] = u16(0x1084);  //c5=4 gray
  upload(0, 0, 8, 1, tex);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 2, false);
  ps1DrawTexturedTriangle(0x25, 2, 20, 20, 100, 20, 60, 100, 0, 0, 3, 0, 1, 0);
  pumpIdle();
  std::vector<u32> fp;
  CHECK(ps1FilterPixels(fp), "triangle bounds filter read");
  if(fp.size() == (size_t)1024 * 512) {
    u32 maxR = 0, drawn = 0;
    for(u32 y = 18; y < 105; y++) for(u32 x = 18; x < 105; x++) {
      u32 p = ps1Px(fp, 1024, x, y);
      if(ps1A(p) || (p & 0xffffffu)) drawn++;
      maxR = std::max(maxR, ps1R(p));
    }
    CHECK(drawn > 300, "triangle bounds draw wrote pixels (%u)", drawn);
    CHECK(maxR <= 40, "triangle UV bounds reject bright sentinel texels outside vertices (maxR=%u)", maxR);
  }

  //Wrapped rectangle parameter-space bounds: u=250 width 8 wraps to 250..255,0,1; sentinel 2/249 stay out.
  clearVram(0);
  std::vector<u16> row(256, u16(0x7fff));
  for(u32 i : {250u, 251u, 252u, 253u, 254u, 255u, 0u, 1u}) row[i] = u16(0x1084);
  std::vector<u16> rows16;
  for(u32 y = 0; y < 16; y++) rows16.insert(rows16.end(), row.begin(), row.end());
  upload(0, 0, 256, 16, rows16);
  setDrawMode(0, 2, false);
  submitWords({0x65000000u | colorWord(0x80, 0x80, 0x80), xyWord(20, 20), texWord(250, 0),
               u32(8) | (u32(16) << 16)});
  pumpIdle();
  CHECK(ps1FilterPixels(fp), "wrapped rect bounds read");
  if(fp.size() == (size_t)1024 * 512) {
    u32 maxR = 0, dark = 0;
    for(u32 y = 20; y < 36; y++) for(u32 x = 20; x < 28; x++) {
      u32 p = ps1Px(fp, 1024, x, y);
      if(ps1R(p) > 20 && ps1R(p) < 50) dark++;
      maxR = std::max(maxR, ps1R(p));
    }
    CHECK(dark == 8 * 16, "wrapped rect samples wrapped texels 250..255,0,1 (%u/128)", dark);
    CHECK(maxR <= 40, "wrapped rect bounds reject bright sentinel texels (%u)", maxR);
  }

  //Bilinear (3D Only): F_RECT stays byte-identical to Nearest; triangles filter.
  std::vector<u32> rectNearest;
  ps1SetFilter(0, 0);
  resetGpu();
  ps1DefaultDrawState();
  clearVram(0);
  upload(0, 0, 16, 1, {u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),
                       u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),u16(1),u16(31)});
  setDrawMode(0, 2, false);
  submitWords({0x65000000u | colorWord(0x80, 0x80, 0x80), xyWord(20, 20), texWord(0, 0),
               u32(16) | (u32(16) << 16)});
  pumpIdle();
  CHECK(ps1FilterPixels(rectNearest), "3D-only rect nearest read");

  ps1SetFilter(2, 16);
  resetGpu();
  ps1DefaultDrawState();
  clearVram(0);
  upload(0, 0, 16, 1, {u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),
                       u16(1),u16(31),u16(1),u16(31),u16(1),u16(31),u16(1),u16(31)});
  setDrawMode(0, 2, false);
  submitWords({0x65000000u | colorWord(0x80, 0x80, 0x80), xyWord(20, 20), texWord(0, 0),
               u32(16) | (u32(16) << 16)});
  pumpIdle();
  std::vector<u32> rect3d;
  CHECK(ps1FilterPixels(rect3d), "3D-only rect filtered read");
  CHECK(rectNearest == rect3d, "Bilinear (3D Only) leaves F_RECT byte-identical to Nearest");

  clearVram(0);
  ps1SetFilter(0, 0); resetGpu();
  ps1DefaultDrawState();
  clearVram(0); upload(0, 0, 2, 1, {u16(1), u16(31)});
  ps1SetFilter(2, 16);
  setDrawMode(0, 2, false);
  ps1DrawTexturedQuad(0x2d, 2, 20, 20, 84, 84, 0, 0, 1, 0, 0, 0, 1, 0);
  pumpIdle();
  std::vector<u32> tri3d;
  CHECK(ps1FilterPixels(tri3d), "3D-only quad filtered read");
  if(tri3d.size() == (size_t)1024 * 512) {
    bool smooth = false;
    for(u32 x = 24; x < 80; x++) {
      u32 r = ps1R(ps1Px(tri3d, 1024, x, 50));
      if(r > 30 && r < 230) smooth = true;
    }
    CHECK(smooth, "Bilinear (3D Only) filters textured geometry (non-rect primitives)");
  }
  ps1SetFilter(0, 0);
}

auto testVulkanAnisotropicFiltering() -> void {
  setRenderer(true);
  setPs1Scale(1);
  ps1SetFilter(0, 0);
  resetGpu();
  clearVram(0);
  //Oblique/minified high-frequency floor texture: v stripes (minor-axis detail) with per-u noise.
  const u32 texW = 256, texH = 32;
  std::vector<u16> tex((size_t)texW * texH);
  for(u32 y = 0; y < texH; y++) {
    for(u32 x = 0; x < texW; x++) {
      s32 stripe = (((y / 4) & 1) != 0) ? 24 : 8;
      s32 noise = (s32)((x * 7 + (x * x) % 5) % 9) - 4;
      s32 c = std::clamp(stripe + noise, 1, 31);
      tex[(size_t)y * texW + x] = (u16)(c | (c << 5) | (c << 10));
    }
  }
  upload(0, 0, texW, texH, tex);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 2, false);
  //Screen 32x80 px spans u 0..192 (du/dx=6) and v 0..20 (dv/dy=0.25): strongly anisotropic.
  auto drawFloor = [&]() {
    ps1DrawTexturedQuad(0x2d, 2, 40, 40, 72, 120, 0, 0, 192, 0, 0, 20, 192, 20);
  };
  auto measure = [&](std::vector<u32>& fp, u64* vramHash, double& ratio, double& contrast, double& noise) {
    clearVram(0);
    resetGpu();
    ps1DefaultDrawState();
    clearVram(0);
    upload(0, 0, texW, texH, tex);
    setDrawMode(0, 2, false);
    drawFloor();
    pumpIdle();
    *vramHash = fnvVram();
    CHECK(ps1FilterPixels(fp), "aniso filter read");
    const u32 rx0 = 46, rx1 = 66, ry0 = 50, ry1 = 110;
    std::vector<double> rowMean;
    for(u32 y = ry0; y < ry1; y++) {
      double sum = 0;
      for(u32 x = rx0; x < rx1; x++) sum += ps1R(ps1Px(fp, 1024, x, y));
      rowMean.push_back(sum / (double)(rx1 - rx0));
    }
    double meanAll = 0;
    for(double m : rowMean) meanAll += m;
    meanAll /= (double)rowMean.size();
    double varY = 0;
    for(double m : rowMean) varY += (m - meanAll) * (m - meanAll);
    contrast = std::sqrt(varY / (double)rowMean.size());
    double err = 0;
    u32 count = 0;
    for(u32 y = ry0; y < ry1; y++) {
      double m = rowMean[y - ry0];
      for(u32 x = rx0; x < rx1; x++) {
        double d = (double)ps1R(ps1Px(fp, 1024, x, y)) - m;
        err += d * d;
        count++;
      }
    }
    noise = std::sqrt(err / (double)count);
    ratio = contrast / (noise + 1.0);
  };
  double nearestRatio = 0, bilinearRatio = 0;
  double nearestC = 0, nearestN = 0, bilinearC = 0, bilinearN = 0;
  std::vector<u32> fpNearest, fpBilinear, fp;
  u64 nearestVram = 0, bilinearVram = 0, anisoVram = 0;
  measure(fpNearest, &nearestVram, nearestRatio, nearestC, nearestN);
  ps1SetFilter(1, 0);
  measure(fpBilinear, &bilinearVram, bilinearRatio, bilinearC, bilinearN);
  CHECK(nearestVram == bilinearVram, "Nearest and Bilinear canonical floor VRAM identical");
  double ratios[4] = {};
  u32 ri = 0;
  for(u32 cap : {2u, 4u, 8u, 16u}) {
    ps1SetFilter(1, cap);
    double ratio = 0, c = 0, n = 0;
    measure(fp, &anisoVram, ratio, c, n);
    ratios[ri++] = ratio;
    CHECK(anisoVram == nearestVram, "aniso %ux canonical floor VRAM stays untouched", cap);
    CHECK(ratio > bilinearRatio * 1.02,
          "aniso %ux preserves more minor-axis stripe detail than Bilinear (ratio %.3f vs %.3f, contrast %.2f noise %.2f)",
          cap, ratio, bilinearRatio, c, n);
  }
  bool best = ratios[3] >= ratios[0] && ratios[3] >= ratios[1] && ratios[3] >= ratios[2];
  CHECK(best, "16x anisotropic detail is the strongest cap (bilinear %.3f, 2x %.3f, 4x %.3f, 8x %.3f, 16x %.3f)",
        bilinearRatio, ratios[0], ratios[1], ratios[2], ratios[3]);
  CHECK(fpNearest.size() == (size_t)1024 * 512, "aniso nearest target size");
  ps1SetFilter(0, 0);
}

auto testVulkanFilterLiveSwitching() -> void {
  setRenderer(true);
  setPs1Scale(1);
  ps1SetFilter(0, 0);
  resetGpu();
  //Software reference canonical hash for a mixed textured/untextured scenario.
  setRenderer(false); ps1SetFilter(0, 0); setPs1Scale(1);
  resetGpu(); featureScenario(1); u64 swHash = featureVramHash();
  setRenderer(true);
  struct Config { u32 mode; u32 aniso; };
  const Config configs[] = {{1,0}, {2,0}, {1,2}, {1,4}, {1,8}, {1,16}, {2,8}, {0,0}};
  for(u32 scale : {1u, 2u, 4u}) {
    setPs1Scale(scale);
    for(auto c : configs) {
      ps1SetFilter(c.mode, c.aniso);
      resetGpu();
      featureScenario(1);
      pumpIdle();
      CHECK(gpu.vulkanFilterTargetActive() == (c.mode != 0),
            "live switch scale %ux mode %u aniso %u filter active=%d", scale, c.mode, c.aniso,
            gpu.vulkanFilterTargetActive() ? 1 : 0);
      u64 hash = featureVramHash();
      CHECK(hash == swHash, "live switch scale %ux mode %u aniso %u canonical VRAM matches Software",
            scale, c.mode, c.aniso);
      std::vector<u32> fp;
      CHECK(ps1FilterPixels(fp), "live switch read scale %ux mode %u", scale, c.mode);
      CHECK(fp.size() == (size_t)(1024 * scale) * (512 * scale), "live switch filter target extent at %ux", scale);
    }
  }
  //Host upload mirroring while Bilinear is live at 4x: modify a VRAM row and sample it textured.
  setPs1Scale(4);
  ps1SetFilter(1, 4);
  resetGpu();
  clearVram(0);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 2, false);
  //Consume the initial full upload with a draw far from the fixture.
  submitWords({0x65000000u | colorWord(0x80, 0x80, 0x80), xyWord(0, 0), texWord(0, 0),
               u32(1) | (u32(1) << 16)});
  pumpIdle();
  //Upload a 1x1 bright row element through the normal host-upload path.
  gpu.vramHostPrepareWrite(500, 300, 1, 1);
  gpu.vram2D[300][500] = u16(0x7fff);
  gpu.vramHostModifiedRect(500, 300, 1, 1);
  //page base X=7 (448) + u=52 -> VRAM x=500; pageY=1 (256) + v=44 -> row 300.
  gpu.io.texturePageBaseX = 7;
  gpu.io.texturePageBaseY = 1;
  gpu.io.texturePageBaseY2 = 0;
  setDrawMode(0, 2, false, false, false, false, 7, 1);
  submitWords({0x65000000u | colorWord(0x80, 0x80, 0x80), xyWord(20, 20), texWord(52, 44),
               u32(8) | (u32(8) << 16)});
  pumpIdle();
  std::vector<u32> fp;
  CHECK(ps1FilterPixels(fp), "upload mirror filter read");
  const u32 scale = 4, stride = 1024 * scale;
  if(fp.size() == (size_t)stride * (512 * scale)) {
    u32 lit = 0;
    for(u32 sy = 0; sy < scale; sy++) for(u32 sx = 0; sx < scale; sx++) {
      u32 p = ps1Px(fp, stride, 20 * scale + sx, 20 * scale + sy);
      if(ps1R(p) > 240) lit++;
    }
    CHECK(lit == scale * scale, "host upload mirrors into the filtered target at 4x (%u/%u)", lit, scale * scale);
  }
  ps1SetFilter(0, 0);
  setPs1Scale(1);
  resetGpu();
  CHECK(!gpu.vulkanFilterTargetActive(), "final Nearest switch leaves no filter target active");
}

} //namespace

//---------------------------------------------------------------------------------------------------------------
//Track 5b: single-target Nx rendering, exact Nx->1x resolve and hi-res filter-state regressions.

auto testVulkanHiResExactResolve() -> void {
  //The single Nx colour target resolves back to exact canonical 1x VRAM (subpixel 0,0 of every
  //Nx block matches the canonical word) for all feature scenarios, including Gouraud+dither.
  for(u32 scale : {2u, 3u, 4u}) {
    for(u32 kind : {0u, 1u, 2u, 4u}) {
      setRenderer(true);
      setPs1Scale(scale);
      resetGpu();
      featureScenario(kind);
      pumpIdle();
      std::vector<u32> hi;
      CHECK(gpu.vulkanReadHiResPixels(hi), "%ux kind %u read hi target", scale, kind);
      gpu.vramSyncToHostIfDirty();
      const u32 tw = 1024 * scale;
      if(hi.size() != (size_t)tw * (512 * scale)) continue;
      u32 mm = 0;
      s32 fx = -1, fy = -1;
      for(u32 y = 0; y < 512; y++) for(u32 x = 0; x < 1024; x++) {
        u32 got = hi[(size_t)(y * scale) * tw + (x * scale)] & 0xffff;
        u32 want = gpu.vram2D[y][x] & 0xffff;
        if(got != want) { if(mm == 0) { fx = (s32)x; fy = (s32)y; } mm++; }
      }
      CHECK(mm == 0, "%ux kind %u hi-res subpixel(0,0) matches canonical VRAM (%u mismatches, first %d,%d)",
            scale, kind, mm, fx, fy);
    }
  }
  setPs1Scale(1);
}

auto testVulkanHiResSingleTargetCounts() -> void {
  //At N>1 the single target must draw the batch once (no canonical+hi dual rendering) and use the
  //same render-pass/draw counts as 1x, while every rectangle block stays exact.
  auto runBatch = [&](u32 scale, u64* drawsOut, u64* passesOut) -> u32 {
    setRenderer(true);
    setPs1Scale(scale);
    resetGpu();
    clearVram(0x1010);
    uploadTextureFixture();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 2, false, false, false, false, 0, 0);
    setTextureWindow(0, 0, 0, 0);
    gpu.io.texturePaletteX = 0;
    gpu.io.texturePaletteY = 400;
    //Consume the initial full upload.
    submitWords({0x60000000u | colorWord(0, 0, 0), xyWord(0, 0), u32(1) | (u32(1) << 16)});
    pumpIdle();
    gpu.vulkanResetStats();
    for(u32 i = 0; i < 10; i++) {
      auto flat = benchCaptureRender(0x62);
      flat.v0 = ares::PlayStation::GPU::Vertex().setColor(0x30 + i * 16, 0x80, 0x40).setPoint(20 + (s32)i * 4, 30);
      flat.size = ares::PlayStation::GPU::Size().setSize(24, 12);
      gpu.renderer.queue(flat);
      auto tex = benchCaptureRender(0x64);
      tex.v0 = ares::PlayStation::GPU::Vertex().setColor(0x90, 0xc0, 0x60).setPoint(30 + (s32)i * 4, 60)
        .setTexel(1 + i, 2 + (i % 3));
      tex.size = ares::PlayStation::GPU::Size().setSize(24, 16);
      gpu.renderer.queue(tex);
    }
    gpu.renderer.synchronize();
    auto st = gpu.vulkanStats();
    if(drawsOut) *drawsOut = st.draws;
    if(passesOut) *passesOut = st.renderPasses;
    gpu.vramSyncToHostIfDirty();
    if(scale == 1) return 0;
    std::vector<u32> hi;
    if(!gpu.vulkanReadHiResPixels(hi)) return 1;
    const u32 tw = 1024 * scale;
    for(u32 y = 0; y < 512; y++) for(u32 x = 0; x < 1024; x++) {
      u32 want = gpu.vram2D[y][x] & 0xffff;
      for(u32 sy = 0; sy < scale; sy++) for(u32 sx = 0; sx < scale; sx++)
        if((hi[(size_t)(y * scale + sy) * tw + (x * scale + sx)] & 0xffff) != want) return 2;
    }
    return 0;
  };
  u64 d1 = 0, p1 = 0, d2 = 0, p2 = 0, d4 = 0, p4 = 0;
  CHECK(runBatch(1, &d1, &p1) == 0, "1x single-target batch");
  CHECK(runBatch(2, &d2, &p2) == 0, "2x block-exact batch");
  CHECK(runBatch(4, &d4, &p4) == 0, "4x block-exact batch");
  CHECK(d2 == d1 && d4 == d1, "Nx draws once like 1x (1x=%llu 2x=%llu 4x=%llu)",
        (unsigned long long)d1, (unsigned long long)d2, (unsigned long long)d4);
  CHECK(p2 == p1 && p4 == p1, "Nx render passes match 1x (1x=%llu 2x=%llu 4x=%llu)",
        (unsigned long long)p1, (unsigned long long)p2, (unsigned long long)p4);
  setPs1Scale(1);
}

auto testVulkanHiResFilterStateRegression() -> void {
  //A single-pass hi-res draw (passFilter 0) right after a two-pass draw (passB passFilter 2) must
  //not reuse stale push constants: the stale filter discarded every non-STP texel (black holes).
  for(u32 scale : {2u, 4u}) {
    setRenderer(true);
    setPs1Scale(scale);
    resetGpu();
    clearVram(0);
    uploadTextureFixture();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setTextureWindow(0, 0, 0, 0);
    gpu.io.texturePaletteX = 0;
    gpu.io.texturePaletteY = 400;
    gpu.io.texturePageBaseX = 0;
    gpu.io.texturePageBaseY = 0;
    gpu.io.texturePageBaseY2 = 0;
    auto texturedRect = [&](u32 command, u32 semi, s32 x, s32 y, u8 u, u8 v) {
      gpu.io.semiTransparency = semi;
      gpu.io.textureDepth = 2;
      auto render = benchCaptureRender(command);
      render.v0 = ares::PlayStation::GPU::Vertex().setColor(0xff, 0xff, 0xff).setPoint(x, y).setTexel(u, v);
      render.size = ares::PlayStation::GPU::Size().setSize(16, 16);
      gpu.renderer.queue(render);
    };
    //First: two-pass textured semi-transparent (semi=2) draw -> passB pushes passFilter=2 at Nx.
    texturedRect(0x66, 2, 40, 40, 1, 0);
    //Second: single-pass textured raw draw (filter 0) sampling an opaque non-zero fixture texel.
    texturedRect(0x65, 0, 80, 40, 1, 0);
    gpu.renderer.synchronize();
    gpu.vramSyncToHostIfDirty();
    std::vector<u32> hi;
    CHECK(gpu.vulkanReadHiResPixels(hi), "%ux filter-state read hi target", scale);
    const u32 tw = 1024 * scale;
    if(hi.size() == (size_t)tw * (512 * scale)) {
      u32 want = gpu.vram2D[48][88] & 0xffff;
      CHECK(want != 0, "%ux filter-state fixture texel is non-zero (0x%04x)", scale, want);
      u32 diffs = 0;
      for(u32 y = 40; y < 56; y++) for(u32 x = 80; x < 96; x++) {
        u32 pixelWant = gpu.vram2D[y][x] & 0xffff;
        for(u32 sy = 0; sy < scale; sy++) for(u32 sx = 0; sx < scale; sx++)
          if((hi[(size_t)(y * scale + sy) * tw + (x * scale + sx)] & 0xffff) != pixelWant) diffs++;
      }
      CHECK(diffs == 0, "%ux single-pass hi draw after two-pass draw is not discarded (%u mismatches)",
            scale, diffs);
    }
  }
  setPs1Scale(1);
}

auto testVulkanHiResSingleTargetFuzz() -> void {
  //Deterministic mixed rect/mask/semi/RTT batches: with one Nx target every rectangle block must
  //equal the canonical 1x word (stale filter/stencil/ordering state would show as black holes).
  u32 seed = 0x5b1f2026;
  auto rnd = [&]() -> u32 { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
  u32 totalMismatch = 0;
  for(u32 scale : {2u, 4u}) {
    setRenderer(true);
    setPs1Scale(scale);
    for(u32 trial = 0; trial < 6 && totalMismatch == 0; trial++) {
      resetGpu();
      clearVram(0);
      uploadTextureFixture();
      for(u32 frame = 0; frame < 2 && totalMismatch == 0; frame++) {
        for(u32 k = 0; k < 20; k++) {
          bool textured = (rnd() & 2) != 0;
          bool raw = (rnd() & 1) != 0;
          bool alpha = (rnd() & 1) != 0;
          bool dither = (rnd() & 3) == 0;
          u32 depth = (rnd() & 1) ? 2 : 0;
          u32 semi = rnd() & 3;
          u32 pageX = rnd() & 3;
          if(textured && (rnd() & 3) == 0) depth = 1;
          gpu.io.semiTransparency = semi;
          gpu.io.textureDepth = depth;
          gpu.io.dithering = dither;
          gpu.io.drawToDisplay = false;
          gpu.io.texturePageBaseX = pageX * 4;
          gpu.io.texturePageBaseY = 0;
          gpu.io.texturePageBaseY2 = 0;
          gpu.io.texturePageBaseY2Enable = 0;
          gpu.io.textureFlipX = false;
          gpu.io.textureFlipY = false;
          gpu.io.texturePaletteX = (rnd() & 3) * 16;
          gpu.io.texturePaletteY = 400;
          gpu.io.textureWindowMaskX = 0;
          gpu.io.textureWindowMaskY = 0;
          gpu.io.textureWindowOffsetX = 0;
          gpu.io.textureWindowOffsetY = 0;
          gpu.io.forceMaskBit = (rnd() & 3) == 0;
          gpu.io.checkMaskBit = (rnd() & 3) == 0;
          gpu.io.drawingAreaOriginX1 = 0;
          gpu.io.drawingAreaOriginY1 = 0;
          gpu.io.drawingAreaOriginX2 = 1023;
          gpu.io.drawingAreaOriginY2 = 511;
          gpu.io.drawingAreaOffsetX = 0;
          gpu.io.drawingAreaOffsetY = 0;
          //Sometimes render into the palette row the textured draws sample (RTT hazard).
          if((rnd() & 7) == 0) {
            gpu.io.texturePageBaseX = 48;
            auto fillPal = benchCaptureRender(0x60);
            u32 col = (rnd() & 0xf8);
            fillPal.v0 = ares::PlayStation::GPU::Vertex()
              .setColor(col, (rnd() & 0xf8), (rnd() & 0xf8)).setPoint(768, 400);
            fillPal.size = ares::PlayStation::GPU::Size().setSize(8, 1);
            gpu.renderer.queue(fillPal);
            gpu.io.texturePageBaseX = pageX * 4;
          }
          u32 cmd = 0x60u | (raw ? 1u : 0u) | (alpha ? 2u : 0u) | (textured ? 4u : 0u);
          auto render = benchCaptureRender(cmd);
          s32 x = (s32)(rnd() % 900);
          s32 y = (s32)(rnd() % 400);
          u32 w = 1 + (rnd() % 100);
          u32 h = 1 + (rnd() % 100);
          render.v0 = ares::PlayStation::GPU::Vertex()
            .setColor(rnd() & 0xf8, rnd() & 0xf8, rnd() & 0xf8).setPoint(x, y);
          if(textured) render.v0.setTexel(rnd() & 0xff, rnd() & 0xff);
          render.size = ares::PlayStation::GPU::Size().setSize(w, h);
          gpu.renderer.queue(render);
        }
      }
      gpu.renderer.synchronize();
      gpu.vramSyncToHostIfDirty();
      std::vector<u32> hi;
      if(!gpu.vulkanReadHiResPixels(hi)) { CHECK(false, "single-target fuzz read hi"); continue; }
      const u32 tw = 1024 * scale;
      u32 mm = 0;
      s32 fx = -1, fy = -1;
      for(u32 y = 0; y < 512; y++) for(u32 x = 0; x < 1024; x++) {
        u32 want = gpu.vram2D[y][x] & 0xffff;
        for(u32 sy = 0; sy < scale; sy++) for(u32 sx = 0; sx < scale; sx++)
          if((hi[(size_t)(y * scale + sy) * tw + (x * scale + sx)] & 0xffff) != want) {
            if(mm == 0) { fx = (s32)x; fy = (s32)y; }
            mm++;
          }
      }
      if(mm) {
        totalMismatch += mm;
        std::printf("  FUZZ %ux trial %u mismatches %u first (%d,%d)\n", scale, trial, mm, fx, fy);
      }
    }
  }
  CHECK(totalMismatch == 0, "single-target Nx fuzz matches canonical VRAM (%u mismatches)", totalMismatch);
  setPs1Scale(1);
}


//---------------------------------------------------------------------------------------------------------------
//Track 6 host regressions: FillRect without host readback, swapchain policy, scanout sync, Run-Ahead hooks,
//pipeline cache round trip.

struct FillParityResult {
  u64 vram = 0;
  u32 c0[4] = {};
  u64 hiSample = 0;
  u32 hiMismatch = 0;
};

auto runFillParityScenario(bool vulkan, u32 scale, bool* hostSyncZero) -> FillParityResult {
  setRenderer(vulkan);
  setPs1Scale(scale);
  resetGpu();
  clearVram(0x2222);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  //GPU draw on the same rows the fills will overwrite (leaves GPU-dirty rows before the fill).
  submitWords({0x60000000u | colorWord(0xf0, 0x20, 0x40), xyWord(980, 30), u32(32) | (u32(24) << 16)});
  pumpIdle();
  if(vulkan) gpu.vulkanResetStats();
  //Horizontal wraparound fill at (1008,40) 64x4 (covers x 1008..1023 and 0..47, rows 40..43).
  setDrawMode(0, 2, false, false, false, false, 15, 0);
  submitInitializer({0x02000000u | colorWord(0x20, 0xe0, 0x60), xyWord(1008, 40), u32(64) | (u32(4) << 16)});
  //Vertical wraparound fill at (32,508) 32x8 (covers rows 508..511 and 0..3).
  submitInitializer({0x02000000u | colorWord(0xa0, 0x20, 0xc0), xyWord(32, 508), u32(32) | (u32(8) << 16)});
  if(vulkan && hostSyncZero) {
    auto st = gpu.vulkanStats();
    *hostSyncZero = st.hostSyncs == 0;
  }
  FillParityResult out{};
  //GP0(C0h) readback of the filled wrapped region.
  submitInitializer({0xc0000000u, xyWord(1008, 40), u32(4) | (u32(2) << 16)});
  for(u32 i = 0; i < 4; i++) out.c0[i] = gpu.readGP0();
  //Raw 15bpp textured rectangle sampling the filled VRAM at x=1008..1023, rows 40..43.
  submitWords({0x65000000u | colorWord(0xff, 0xff, 0xff), xyWord(100, 100), texWord(48, 40, 15, 0),
               u32(16) | (u32(4) << 16)});
  pumpIdle();
  gpu.vramSyncToHostIfDirty();
  out.vram = fnvVram();
  if(vulkan && scale > 1) {
    std::vector<u32> hi;
    if(gpu.vulkanReadHiResPixels(hi) && hi.size() == (size_t)(1024 * scale) * (512 * scale)) {
      u16 fillColor = to16Color(0x20, 0xe0, 0x60);
      u32 tw = 1024 * scale;
      for(u32 y = 40; y < 44; y++) {
        for(u32 x = 1008; x < 1024; x++) {
          for(u32 sy = 0; sy < scale; sy++)
            for(u32 sx = 0; sx < scale; sx++)
              if((hi[(size_t)(y * scale + sy) * tw + x * scale + sx] & 0x7fff) != fillColor) out.hiMismatch++;
        }
      }
      out.hiSample = hi[(size_t)(40 * scale) * tw + 1008 * scale];
    }
  }
  setPs1Scale(1);
  return out;
}

auto testVulkanFillRectNoReadback() -> void {
  bool swZero = false;
  FillParityResult sw = runFillParityScenario(false, 1, &swZero);
  CHECK(sw.c0[0] != 0, "fill scenario C0 readback is non-zero");
  u16 fillColor = to16Color(0x20, 0xe0, 0x60);
  CHECK((sw.c0[0] & 0xffff) == fillColor, "fill C0 readback returns the fill color");
  for(u32 scale : {1u, 2u, 4u}) {
    bool hostSyncZero = false;
    FillParityResult vk = runFillParityScenario(true, scale, &hostSyncZero);
    CHECK(hostSyncZero, "%ux GP0(02h) FillRect itself performs no GPU->CPU readback (hostSyncs != 0)", scale);
    CHECK(vk.vram == sw.vram, "%ux fill scenario canonical VRAM matches Software (0x%016llx != 0x%016llx)",
          scale, (unsigned long long)vk.vram, (unsigned long long)sw.vram);
    bool c0Same = true;
    for(u32 i = 0; i < 4; i++) if(vk.c0[i] != sw.c0[i]) c0Same = false;
    CHECK(c0Same, "%ux fill C0 readback matches Software", scale);
    if(scale > 1) {
      CHECK(vk.hiMismatch == 0, "%ux fill covers the full Nx block exactly (%u mismatches)", scale, vk.hiMismatch);
    }
  }

  //Mid-fill serialization after a GPU draw: snapshot + restore must continue identically and keep the
  //already-written partial fill pixels across the save-state sync.
  setRenderer(true);
  setPs1Scale(1);
  resetGpu();
  clearVram(0x5a5a);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  submitWords({0x60000000u | colorWord(0x30, 0x80, 0xf0), xyWord(16, 20), u32(512) | (u32(16) << 16)});
  pumpIdle();
  gpu.writeGP0(0x02000000u | colorWord(0xf0, 0x30, 0x90));
  gpu.writeGP0(xyWord(16, 20));
  gpu.writeGP0(u32(512) | (u32(64) << 16));
  CHECK(gpu.fill.active, "Vulkan partial-fill savestate fill active");
  gpu.stepFill(23);
  u32 partialWritten = (u32)gpu.fill.written;
  CHECK(partialWritten > 0 && partialWritten < (u32)(gpu.fill.width * gpu.fill.height),
        "Vulkan partial-fill savestate has partial progress (%u)", partialWritten);
  serializer writer;
  gpu.serialize(writer);
  auto continueFill = [&]() -> std::pair<u64, u32> {
    pumpIdle();
    gpu.vramSyncToHostIfDirty();
    return {fnvVram(), (u32)gpu.fill.active};
  };
  auto original = continueFill();
  serializer reader(writer.data(), writer.size());
  gpu.serialize(reader);
  CHECK(gpu.fill.active && gpu.fill.written == partialWritten,
        "Vulkan partial-fill savestate restores partial progress (%u != %u)", (u32)gpu.fill.written, partialWritten);
  auto restored = continueFill();
  CHECK(original.first == restored.first, "Vulkan partial-fill savestate continuation VRAM matches");
  //Filled pixels are the fill color after continuation.
  CHECK((gpu.vram2D[20][16] & 0x7fff) == to16Color(0xf0, 0x30, 0x90),
        "Vulkan partial-fill continuation writes the fill color");
  CHECK((gpu.vram2D[20][16] & 0x8000) == 0, "Vulkan fill clears bit 15");

  //A GP0(C0h) read queued while the fill is active runs after it and reads the filled color.
  setRenderer(false);
  resetGpu();
  clearVram(0);
  gpu.writeGP0(0x02000000u | colorWord(0x20, 0xe0, 0x60));
  gpu.writeGP0(xyWord(100, 200));
  gpu.writeGP0(u32(32) | (u32(16) << 16));
  gpu.writeGP0(0xc0000000u);
  gpu.writeGP0(xyWord(100, 200));
  gpu.writeGP0(u32(4) | (u32(1) << 16));
  pumpIdle();
  u32 swC0 = gpu.readGP0();
  setRenderer(true);
  resetGpu();
  clearVram(0);
  gpu.writeGP0(0x02000000u | colorWord(0x20, 0xe0, 0x60));
  gpu.writeGP0(xyWord(100, 200));
  gpu.writeGP0(u32(32) | (u32(16) << 16));
  gpu.writeGP0(0xc0000000u);
  gpu.writeGP0(xyWord(100, 200));
  gpu.writeGP0(u32(4) | (u32(1) << 16));
  pumpIdle();
  u32 vkC0 = gpu.readGP0();
  CHECK(vkC0 == swC0, "GP0(C0h) queued during a Vulkan fill reads the filled pixels (0x%08x != 0x%08x)", vkC0, swC0);
  setRenderer(false);
  setPs1Scale(1);
}


auto readVramRectC0(u32 x, u32 y, u32 width, u32 height) -> std::vector<u32> {
  submitInitializer({0xc0000000u, xyWord((s32)x, (s32)y), (width & 0xffff) | ((height & 0xffff) << 16)});
  size_t words = ((size_t)width * height + 1) / 2;
  std::vector<u32> out;
  out.reserve(words);
  for(size_t i = 0; i < words; i++) out.push_back(gpu.readGP0());
  return out;
}

auto writeUploadNoPump(u32 x, u32 y, u32 width, u32 height, const std::vector<u16>& pixels) -> void {
  gpu.writeGP0(0xa0000000u);
  gpu.writeGP0(u32(x) | (u32(y) << 16));
  gpu.writeGP0((width & 0xffff) | ((height & 0xffff) << 16));
  for(size_t i = 0; i < pixels.size(); i += 2) {
    u32 low = pixels[i];
    u32 high = i + 1 < pixels.size() ? pixels[i + 1] : 0;
    gpu.writeGP0(low | (high << 16));
  }
}

auto testVulkanFillRestrictedPartialAndCancel() -> void {
  auto setupRestricted = [&]() {
    resetGpu();
    clearVram(0x2468);
    setDisplayMode(0, true, false, false, true);
    gpu.io.vcounter = 0;
    gpu.io.drawToDisplay = 0;
    gpu.io.displayStartY = 0;
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 0, false);
    //Prior GPU draw (with drawToDisplay set so the interlaced rectangle covers every row) keeps
    //rows 18..49 GPU-dirty before the restricted fill.
    gpu.io.drawToDisplay = 1;
    submitWords({0x60000000u | colorWord(0x30, 0x80, 0xf0), xyWord(0, 18), u32(512) | (u32(32) << 16)});
    pumpIdle();
    gpu.io.drawToDisplay = 0;
    gpu.writeGP0(0x02000000u | colorWord(0xf0, 0x30, 0x90));
    gpu.writeGP0(xyWord(64, 20));
    gpu.writeGP0(u32(128) | (u32(24) << 16));
    CHECK(gpu.fill.active && gpu.fill.restricted && gpu.fill.parity == 0, "restricted fill setup (parity 0)");
  };
  auto runPartial = [&](bool vulkan, bool useReadbackSync) -> u64 {
    setRenderer(vulkan);
    setPs1Scale(1);
    setupRestricted();
    gpu.stepFill(std::max<u32>(1u, gpu.fill.clocks / 2));
    CHECK(gpu.fill.active && gpu.fill.written > 0 && gpu.fill.written < (u64)128 * 24,
          "restricted partial fill progress (%u)", (u32)gpu.fill.written);
    if(useReadbackSync) {
      //Mid-fill host reads force syncToHost/readback + applyPartialFillToHost with GPU-dirty rows.
      u16 evenRow = readVramPixel(64, 20);
      u16 oddRow = readVramPixel(64, 21);
      Digest digest;
      digest.addU32(evenRow);
      digest.addU32(oddRow);
      digest.addU32(readVramPixel(64 + 120, 20));
      digest.addU32(readVramPixel(64 + 120, 21));
      digest.addVram();
      return digest.value;
    }
    serializer writer;
    gpu.serialize(writer);
    Digest digest;
    digest.addVram();
    return digest.value;
  };
  u64 swPartial = runPartial(false, false);
  u64 vkPartial = runPartial(true, false);
  CHECK(vkPartial == swPartial, "restricted partial-fill save-state VRAM matches Software (0x%016llx != 0x%016llx)",
        (unsigned long long)vkPartial, (unsigned long long)swPartial);
  u64 swRead = runPartial(false, true);
  u64 vkRead = runPartial(true, true);
  CHECK(vkRead == swRead, "restricted partial-fill mid-fill readback matches Software (0x%016llx != 0x%016llx)",
        (unsigned long long)vkRead, (unsigned long long)swRead);
  //Even (parity) rows stay background; written odd rows get the fill colour.
  {
    setRenderer(true);
    setupRestricted();
    gpu.stepFill(std::max<u32>(1u, gpu.fill.clocks / 2));
    gpu.vramSyncToHostIfDirty();
    u16 bg = to16Color(0x30, 0x80, 0xf0);
    u16 fill = to16Color(0xf0, 0x30, 0x90);
    u16 got20 = readVramPixel(64, 20), got21 = readVramPixel(64, 21);
    CHECK(got20 == bg, "restricted partial overlay keeps skipped even row 20 background (got 0x%04x want 0x%04x)",
          got20, bg);
    CHECK(got21 == fill, "restricted partial overlay writes odd row 21 fill colour (got 0x%04x want 0x%04x)",
          got21, fill);
  }

  //GP1(01)-cancelled restricted fill: incomplete-fill readback + overlay must preserve parity rows.
  auto runCancel = [&](bool vulkan) -> u64 {
    setRenderer(vulkan);
    setPs1Scale(1);
    setupRestricted();
    gpu.stepFill(std::max<u32>(1u, gpu.fill.clocks / 2));
    CHECK(gpu.fill.active && gpu.fill.written > 0 && gpu.fill.written < (u64)128 * 24,
          "restricted cancel partial progress");
    gpu.writeGP1(0x01000000u);
    CHECK(!gpu.fill.active, "GP1(01) cancels restricted fill");
    pumpIdle();
    gpu.vramSyncToHostIfDirty();
    Digest digest;
    digest.addVram();
    digest.addU32(readVramPixel(64, 20));
    digest.addU32(readVramPixel(64, 21));
    digest.addU32(readVramPixel(180, 26));
    digest.addU32(readVramPixel(180, 27));
    return digest.value;
  };
  u64 swCancel = runCancel(false);
  u64 vkCancel = runCancel(true);
  CHECK(vkCancel == swCancel, "restricted cancelled fill matches Software (0x%016llx != 0x%016llx)",
        (unsigned long long)vkCancel, (unsigned long long)swCancel);
  {
    setRenderer(true);
    setupRestricted();
    gpu.stepFill(std::max<u32>(1u, gpu.fill.clocks / 2));
    gpu.writeGP1(0x01000000u);
    pumpIdle();
    gpu.vramSyncToHostIfDirty();
    u16 bg = to16Color(0x30, 0x80, 0xf0);
    u16 fill = to16Color(0xf0, 0x30, 0x90);
    u16 got20 = readVramPixel(64, 20), got21 = readVramPixel(64, 21);
    CHECK(got20 == bg, "cancelled restricted fill keeps skipped even row 20 background (got 0x%04x want 0x%04x)", got20, bg);
    CHECK(got21 == fill, "cancelled restricted fill keeps written odd row 21 fill (got 0x%04x want 0x%04x)", got21, fill);
  }
  setRenderer(false);
  setPs1Scale(1);
}

struct UploadFillOrderResult {
  u64 digest = 0;
  bool oddSkippedParityOk = true;
  bool fillInsideOk = true;
};

auto runUploadFillOrderScenario(bool vulkan, u32 scale, bool interlaced) -> UploadFillOrderResult {
  setRenderer(vulkan);
  setPs1Scale(scale);
  resetGpu();
  clearVram(0x2222);
  if(interlaced) {
    setDisplayMode(0, true, false, false, true);
    gpu.io.vcounter = 0;
    gpu.io.drawToDisplay = 0;
    gpu.io.displayStartY = 0;
  }
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  std::vector<u16> uploadPixels;
  for(u32 y = 0; y < 16; y++)
    for(u32 x = 0; x < 64; x++) uploadPixels.push_back(u16((0x4000 + ((y * 64 + x) * 7) + 1) & 0x7fff));
  //A0h upload on [x=0..63,y=10..25], immediately followed by 02h fill on [x=128..191,y=10..25]
  //with NO intervening pump/flush.
  writeUploadNoPump(0, 10, 64, 16, uploadPixels);
  std::vector<u16> skippedParityPixels;
  if(interlaced) {
    for(u32 y = 0; y < 4; y++)
      for(u32 x = 0; x < 16; x++)
        skippedParityPixels.push_back(u16((0x6000 + ((y * 16 + x) * 11) + 1) & 0x7fff));
    //Inside the fill's X range on rows 10..13: even rows 10/12 are skipped by a restricted fill.
    writeUploadNoPump(160, 10, 16, 4, skippedParityPixels);
  }
  gpu.writeGP0(0x02000000u | colorWord(0x20, 0xe0, 0x60));
  gpu.writeGP0(xyWord(128, 10));
  gpu.writeGP0(u32(64) | (u32(16) << 16));
  pumpIdle();
  gpu.vramSyncToHostIfDirty();
  UploadFillOrderResult out{};
  auto c0A = readVramRectC0(0, 10, 16, 2);
  auto c0F = readVramRectC0(128, 10, 16, 2);
  std::vector<u32> c0Skip;
  if(interlaced) c0Skip = readVramRectC0(160, 10, 16, 1);
  //Raw 15bpp textured draws sampling the A0h upload, the fill region, and (interlaced) the
  //interlace-skipped parity row inside the fill rectangle.
  setDrawMode(0, 2, false, false, false, false, 0, 0);
  submitWords({0x65000000u | colorWord(0xff, 0xff, 0xff), xyWord(200, 200), texWord(0, 10, 0, 0),
               u32(16) | (u32(4) << 16)});
  setDrawMode(0, 2, false, false, false, false, 2, 0);
  submitWords({0x65000000u | colorWord(0xff, 0xff, 0xff), xyWord(220, 200), texWord(0, 10, 2, 0),
               u32(16) | (u32(4) << 16)});
  if(interlaced) {
    setDrawMode(0, 2, false, false, false, false, 2, 0);
    submitWords({0x65000000u | colorWord(0xff, 0xff, 0xff), xyWord(240, 200), texWord(32, 10, 2, 0),
                 u32(16) | (u32(4) << 16)});
  }
  pumpIdle();
  gpu.vramSyncToHostIfDirty();
  Digest digest;
  digest.addVram();
  for(u32 w : c0A) digest.addU32(w);
  for(u32 w : c0F) digest.addU32(w);
  for(u32 w : c0Skip) digest.addU32(w);
  for(u32 y = 200; y < 212; y++) {
    for(u32 x = 200; x < 272; x++) digest.addU32(gpu.vram2D[y][x]);
  }
  out.digest = digest.value;
  u16 fillColor = to16Color(0x20, 0xe0, 0x60);
  //For an interlace-restricted fill, row 10 (even) is skipped and rows 11/25 (odd) are filled.
  out.fillInsideOk = (gpu.vram2D[11][128] & 0x7fff) == fillColor && (gpu.vram2D[25][191] & 0x7fff) == fillColor &&
                     (!interlaced || (gpu.vram2D[10][128] & 0x7fff) != fillColor);
  if(interlaced) {
    //Skipped even rows inside the fill rectangle keep the A0h pixels; odd rows are filled.
    for(u32 x = 0; x < 16; x++) {
      if(gpu.vram2D[10][160 + x] != skippedParityPixels[x]) out.oddSkippedParityOk = false;
      if((gpu.vram2D[11][160 + x] & 0x7fff) != fillColor) out.oddSkippedParityOk = false;
      if(gpu.vram2D[12][160 + x] != skippedParityPixels[32 + x]) out.oddSkippedParityOk = false;
      if((gpu.vram2D[13][160 + x] & 0x7fff) != fillColor) out.oddSkippedParityOk = false;
    }
  }
  setPs1Scale(1);
  return out;
}

auto testVulkanFillAfterUploadDisjointRows() -> void {
  for(bool interlaced : {false, true}) {
    UploadFillOrderResult sw = runUploadFillOrderScenario(false, 1, interlaced);
    CHECK(sw.fillInsideOk, "upload+fill Software %s fill pixels", interlaced ? "interlaced" : "normal");
    CHECK(sw.oddSkippedParityOk, "upload+fill Software interlaced skipped-parity A0h pixels");
    for(u32 scale : {1u, 2u, 4u}) {
      UploadFillOrderResult vk = runUploadFillOrderScenario(true, scale, interlaced);
      CHECK(vk.digest == sw.digest, "upload+fill %s %ux: A0h + fill + C0h + textured match Software (0x%016llx != 0x%016llx)",
            interlaced ? "interlaced" : "normal", scale,
            (unsigned long long)vk.digest, (unsigned long long)sw.digest);
      CHECK(vk.fillInsideOk, "upload+fill %s %ux fill pixels preserved", interlaced ? "interlaced" : "normal", scale);
      CHECK(vk.oddSkippedParityOk, "upload+fill %s %ux skipped parity A0h preserved",
            interlaced ? "interlaced" : "normal", scale);
    }
  }
  setRenderer(false);
  setPs1Scale(1);
}

auto testPs1DisplayTimingPolicy() -> void {
  //Mode parsing: case-insensitive 0/off/false disables; unset/empty/1/on/true and any other
  //value keep the default active raw now + 0.5 ms timestamp.
  CHECK(ps1DisplayTimingModeFromEnv(nullptr) == 1, "display timing unset defaults active");
  CHECK(ps1DisplayTimingModeFromEnv("") == 1, "display timing empty defaults active");
  CHECK(ps1DisplayTimingModeFromEnv("0") == 0, "display timing 0 disables");
  CHECK(ps1DisplayTimingModeFromEnv("OFF") == 0, "display timing OFF disables");
  CHECK(ps1DisplayTimingModeFromEnv("False") == 0, "display timing False disables");
  CHECK(ps1DisplayTimingModeFromEnv("1") == 1, "display timing 1 selects active");
  CHECK(ps1DisplayTimingModeFromEnv("ON") == 1, "display timing ON selects active");
  CHECK(ps1DisplayTimingModeFromEnv("True") == 1, "display timing True selects active");
  CHECK(ps1DisplayTimingModeFromEnv("anything") == 1, "display timing unknown value keeps active");

  const u64 now = 1'000'000'000'000ull;
  CHECK(ps1DisplayTimingDesiredPresentTimeNs(now, false) == 0,
        "display timing disabled reports 0");
  CHECK(ps1DisplayTimingDesiredPresentTimeNs(now, true) == now + 500'000ull,
        "display timing enabled uses raw now + 0.5 ms");

  //presentID is a non-zero uint32 counter; it wraps UINT32_MAX to 1, never 0.
  u32 id = 0;
  CHECK(ps1NextDisplayTimingPresentId(id) == 1 && id == 1, "presentID starts at 1");
  CHECK(ps1NextDisplayTimingPresentId(id) == 2 && id == 2, "presentID increments");
  id = 0xfffffffeu;
  CHECK(ps1NextDisplayTimingPresentId(id) == 0xffffffffu && id == 0xffffffffu,
        "presentID reaches UINT32_MAX");
  CHECK(ps1NextDisplayTimingPresentId(id) == 1 && id == 1,
        "presentID wraparound skips 0 and resumes at 1");
  id = 0xffffffffu;
  CHECK(ps1NextDisplayTimingPresentId(id) == 1 && id == 1,
        "presentID from UINT32_MAX wraps to 1");
}

auto testVulkanSwapchainPolicy() -> void {
  Ps1SwapchainStaleInfo info{};
  info.swapchainValid = true;
  info.surfaceValid = true;
  info.capabilitiesValid = true;
  info.currentExtentWidth = 1440; info.currentExtentHeight = 1080;
  info.swapExtentWidth = 1440; info.swapExtentHeight = 1080;
  info.formatMatches = true;
  info.currentTransform = 1;
  info.supportedTransforms = 0;
  CHECK(!ps1SwapchainIsStale(info), "transform-only suboptimal surface is not stale");
  info.swapExtentWidth = 1280;
  CHECK(ps1SwapchainIsStale(info), "extent change is stale");
  info.swapExtentWidth = 1440;
  info.formatMatches = false;
  CHECK(ps1SwapchainIsStale(info), "format change is stale");
  info.singleUndefinedFormat = true;
  CHECK(!ps1SwapchainIsStale(info), "single undefined format accepts any swapchain format");
  info.singleUndefinedFormat = false; info.formatMatches = true;
  CHECK(!ps1SuboptimalSwapchainRebuild(false, 0), "non-stale suboptimal does not rebuild");
  CHECK(ps1SuboptimalSwapchainRebuild(true, 0), "stale suboptimal rebuilds");
  info.currentExtentWidth = 0;
  CHECK(ps1SwapchainIsStale(info), "zero current extent is stale");
  info.currentExtentWidth = 1440;
  u32 rebuilds = 0;
  u32 triggered = 0;
  for(u32 i = 0; i < 12; i++) {
    if(ps1SuboptimalSwapchainRebuild(true, rebuilds, 8)) { rebuilds++; triggered++; }
  }
  CHECK(triggered == 8 && rebuilds == 8, "suboptimal rebuild limit caps repeated remakes at 8 (%u)", triggered);

  //Fast-path policy: transform-only VK_SUBOPTIMAL_KHR latches so later frames query zero
  //capabilities/formats and rebuild nothing; window/swapchain/OUT_OF_DATE/success reset it.
  Ps1SuboptimalPolicy policy;
  CHECK(policy.needsStaleQuery(8), "policy initially queries stale state");
  CHECK(!policy.observe(false, 8), "transform-only suboptimal does not rebuild");
  CHECK(policy.transformOnly, "transform-only suboptimal latches");
  CHECK(!policy.needsStaleQuery(8), "latched transform-only skips all later stale queries");
  u32 extraQueries = 0;
  for(u32 i = 0; i < 100; i++) {
    if(policy.needsStaleQuery(8)) {
      extraQueries++;
      policy.observe(false, 8);
    }
  }
  CHECK(extraQueries == 0, "latched transform-only fast path performs zero stale queries (%u)", extraQueries);
  policy.onSwapchainChange();
  CHECK(policy.needsStaleQuery(8) && !policy.transformOnly, "swapchain change clears the latch");
  policy.observe(false, 8);
  CHECK(policy.transformOnly, "latch re-engages after swapchain change");
  policy.onOutOfDate();
  CHECK(policy.needsStaleQuery(8) && !policy.transformOnly, "OUT_OF_DATE clears the latch");
  policy.observe(false, 8);
  policy.onWindowChange();
  CHECK(policy.needsStaleQuery(8) && policy.rebuilds == 0 && !policy.transformOnly,
        "window change clears latch and rebuild count");
  CHECK(policy.observe(true, 8) && policy.rebuilds == 1, "stale suboptimal increments rebuild count");
  policy.onSuccess();
  CHECK(policy.needsStaleQuery(8) && policy.rebuilds == 0 && !policy.transformOnly,
        "success clears latch and rebuild count");
  u32 capped = 0;
  for(u32 i = 0; i < 12; i++) {
    if(policy.needsStaleQuery(8) && policy.observe(true, 8)) capped++;
  }
  CHECK(capped == 8 && policy.rebuilds == 8, "policy caps repeated stale rebuilds at 8 (%u)", capped);
  CHECK(!policy.needsStaleQuery(8), "policy stops stale queries once capped");
}

auto testVulkanScanoutSingleSyncPerFrame() -> void {
  setRenderer(true);
  setPs1Scale(1);
  setupScanoutRegisters(0, false, false, false, false, false);
  setVramPattern();
  u64 before = gpu.scanoutSyncCount;
  for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
  CHECK(gpu.scanoutSyncCount - before == 1, "Vulkan CPU-scanout path syncs once per frame, not per line (%llu)",
        (unsigned long long)(gpu.scanoutSyncCount - before));
  //Frame boundary resets the per-frame flag.
  runSchedulerCallback([&]() { gpu.scanout.queue(); });
  u64 mid = gpu.scanoutSyncCount;
  for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
  CHECK(gpu.scanoutSyncCount - mid == 1, "next frame syncs once again (%llu)",
        (unsigned long long)(gpu.scanoutSyncCount - mid));
  setRenderer(false);
  setupScanoutRegisters(0, false, false, false, false, false);
  setVramPattern();
  u64 swBefore = gpu.scanoutSyncCount;
  for(u32 signalY = 16; signalY < 256; signalY++) scanoutLine(signalY);
  CHECK(gpu.scanoutSyncCount == swBefore, "Software scanout performs no Vulkan sync");
}

auto testVulkanRunAheadSerializeNoop() -> void {
  setRenderer(true);
  setPs1Scale(1);
  ares::PlayStation::setRunAhead(1);
  resetGpu();
  CHECK(!gpu.rendererVulkanActive(), "Run-Ahead=1 suspends Vulkan for serialize no-op test");
  u64 beforeSer = gpu.vulkanBeforeSerializeCount;
  u64 beforeRest = gpu.vulkanAfterRestoreCount;
  serializer saved;
  for(u32 i = 0; i < 3; i++) {
    gpu.serialize(saved);
    serializer reader(saved.data(), saved.size());
    gpu.serialize(reader);
  }
  CHECK(gpu.vulkanBeforeSerializeCount == beforeSer && gpu.vulkanAfterRestoreCount == beforeRest,
        "Run-Ahead suspended before/after serialize are no-ops");
  ares::PlayStation::setRunAhead(0);
  resetGpu();
  CHECK(gpu.rendererVulkanActive(), "Run-Ahead=0 resumes Vulkan");
  serializer writer;
  gpu.serialize(writer);
  CHECK(gpu.vulkanBeforeSerializeCount == beforeSer + 1, "active Vulkan before-serialize runs once");
  serializer reader(writer.data(), writer.size());
  gpu.serialize(reader);
  CHECK(gpu.vulkanAfterRestoreCount == beforeRest + 1, "active Vulkan after-restore runs once");
  ares::PlayStation::setRunAhead(0);
}

auto testVulkanPipelineCacheRoundTrip() -> void {
  namespace fs = std::filesystem;
  std::error_code ec;
  static std::atomic<u64> cacheSerial{0};
  const u64 stamp = (u64)std::chrono::steady_clock::now().time_since_epoch().count();
  const u64 serial = cacheSerial.fetch_add(1, std::memory_order_relaxed);
  auto path = fs::temp_directory_path(ec) /
    ("phobos-ps1-pipeline-cache-test-" + std::to_string(stamp) + "-" + std::to_string(serial) + ".bin");
  fs::remove(path, ec);
  auto removeCache = [&]() {
    std::error_code rm;
    fs::remove(path, rm);
    fs::remove(fs::path{path.string() + ".new"}, rm);
  };
  ares::PlayStation::option("Renderer", "Vulkan");
  ares::PlayStation::option("Renderer Check", "Pass");
  ares::PlayStation::option("Pipeline Cache", nall::string{path.string().c_str()});
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  ares::Node::Object root = std::make_shared<ares::Core::Object>("ps1-gpu-pipeline-cache");
  gpu.load(root);
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  gpu.pixelAccuracySetting->setValue(false);
  gpu.power(true);
  ares::scheduler.reset();
  ares::scheduler.setSynchronize(true);
  CHECK(gpu.rendererVulkanActive(), "pipeline cache test: first load uses Vulkan");
  CHECK(gpu.vulkanPipelineCacheLoadedBytes() == 0, "pipeline cache test: no cache loaded on first run");
  gpu.unload();
  root.reset();
  CHECK(fs::exists(path, ec), "pipeline cache test: cache file written on unload");
  auto size1 = fs::exists(path, ec) ? fs::file_size(path, ec) : 0;
  CHECK(!ec && size1 > 48, "pipeline cache test: cache blob non-empty (%llu bytes)", (unsigned long long)size1);

  //Reload: the valid cache is loaded, and init stays clean.
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  root = std::make_shared<ares::Core::Object>("ps1-gpu-pipeline-cache-2");
  gpu.load(root);
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  gpu.pixelAccuracySetting->setValue(false);
  gpu.power(true);
  ares::scheduler.reset();
  ares::scheduler.setSynchronize(true);
  CHECK(gpu.rendererVulkanActive(), "pipeline cache test: reload uses Vulkan");
  CHECK(gpu.vulkanPipelineCacheLoadedBytes() > 0, "pipeline cache test: reloaded cache blob (%llu bytes)",
        (unsigned long long)gpu.vulkanPipelineCacheLoadedBytes());
  gpu.unload();
  root.reset();

  //Corrupted and truncated cache files are ignored safely without failing init.
  {
    std::ofstream bad(path, std::ios::binary | std::ios::trunc);
    const char junk[] = "not a valid pipeline cache";
    bad.write(junk, (std::streamsize)sizeof(junk));
  }
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  root = std::make_shared<ares::Core::Object>("ps1-gpu-pipeline-cache-3");
  gpu.load(root);
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  gpu.pixelAccuracySetting->setValue(false);
  gpu.power(true);
  ares::scheduler.reset();
  ares::scheduler.setSynchronize(true);
  CHECK(gpu.rendererVulkanActive(), "pipeline cache test: corrupted cache does not fail init");
  CHECK(gpu.vulkanPipelineCacheLoadedBytes() == 0, "pipeline cache test: corrupted cache rejected");
  gpu.unload();
  root.reset();
  {
    std::ofstream trunc(path, std::ios::binary | std::ios::trunc);
    const char partial[8] = {'P', 'S', 'V', '1', 1, 0, 0, 0};
    trunc.write(partial, 8);
  }
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  root = std::make_shared<ares::Core::Object>("ps1-gpu-pipeline-cache-4");
  gpu.load(root);
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  gpu.pixelAccuracySetting->setValue(false);
  gpu.power(true);
  ares::scheduler.reset();
  ares::scheduler.setSynchronize(true);
  CHECK(gpu.rendererVulkanActive(), "pipeline cache test: truncated cache does not fail init");
  CHECK(gpu.vulkanPipelineCacheLoadedBytes() == 0, "pipeline cache test: truncated cache rejected");
  gpu.unload();
  root.reset();
  removeCache();
  ares::PlayStation::option("Pipeline Cache", "");
  ares::PlayStation::option("Renderer", "Vulkan");
  ares::PlayStation::option("Renderer Check", "Pass");
}

auto testGpuStatsPeriodic() -> void {
  const bool wasEnabled = gpu.stats.enabled.load(std::memory_order_relaxed);
  const u64 gpuHz = ares::PlayStation::system.gpuFrequency() ? ares::PlayStation::system.gpuFrequency() : 53'693'175u;
  CHECK(gpuHz > 50'000'000 && gpuHz < 60'000'000,
        "periodic GPU stats: GPU dot clock is a real ~53.69M Hz count (%llu)", (unsigned long long)gpuHz);
  CHECK(gpuHz != (u64)ares::Thread::Second, "periodic GPU stats: threshold is not the scheduler sentinel");
  gpu.stats.reset();
  gpu.stats.enabled.store(true, std::memory_order_relaxed);
  gpu.statsAdvance(gpuHz - 1);
  CHECK(gpu.stats.periodicReports.load() == 0, "periodic GPU stats: no report before one second of dot clocks");
  gpu.statsAdvance(1);
  CHECK(gpu.stats.periodicReports.load() == 1, "periodic GPU stats: first report after one second of dot clocks");
  CHECK(gpu.stats.elapsedClocks == 0, "periodic GPU stats: elapsed clocks reset after report");
  gpu.statsAdvance(64);
  gpu.statsAdvance(gpuHz - 65);
  CHECK(gpu.stats.periodicReports.load() == 1, "periodic GPU stats: no report before the next full second");
  gpu.statsAdvance(1);
  CHECK(gpu.stats.periodicReports.load() == 2, "periodic GPU stats: second report after one more second of dot clocks");
  CHECK(gpu.stats.elapsedClocks == 0, "periodic GPU stats: elapsed clocks reset after second report");
  gpu.stats.enabled.store(false, std::memory_order_relaxed);
  gpu.stats.elapsedClocks = 123;
  gpu.statsAdvance(gpuHz);
  CHECK(gpu.stats.elapsedClocks == 123 && gpu.stats.periodicReports.load() == 2,
        "periodic GPU stats: disabled counters do not advance");
  gpu.stats.enabled.store(wasEnabled, std::memory_order_relaxed);
  gpu.stats.reset();
}

//Wave 1 regressions: bounded draw renderArea, partial texture-hazard resolves and partial stencil sync.
auto testVulkanBoundedDrawRenderArea() -> void {
  for(u32 scale : {1u, 4u}) {
    for(u32 filter : {0u, 1u}) {
      setRenderer(true);
      setPs1Scale(scale);
      ps1SetFilter(filter, 0);
      resetGpu();
      const u16 bg = to16Color(0x20, 0x40, 0x60);
      clearVram(bg);
      setDrawArea(0, 0, 1023, 511);
      setDrawOffset(0, 0);
      setMaskBits(false, false);
      setDrawMode(0, 0, false);
      //Consume the full host upload and seed every attachment with the background sentinel.
      submitWords({0x60000000u | colorWord(0x20, 0x40, 0x60), xyWord(0, 0), u32(1) | (u32(1) << 16)});
      pumpIdle();
      auto makeRect = [&](s32 x, s32 y, u32 w, u32 h, u32 r, u32 g, u32 b) {
        auto render = benchCaptureRender(0x60);
        render.v0 = ares::PlayStation::GPU::Vertex().setColor(r, g, b).setPoint(x, y);
        render.size = ares::PlayStation::GPU::Size().setSize(w, h);
        return render;
      };
      gpu.vulkanResetStats();
      //Two disjoint rectangles in one batch: the renderArea is their clamped union, not full.
      auto firstRect = makeRect(40, 30, 32, 24, 0xf8, 0x20, 0x20);
      auto secondRect = makeRect(700, 400, 24, 16, 0x20, 0xf8, 0x40);
      gpu.renderer.queue(firstRect);
      gpu.renderer.queue(secondRect);
      gpu.renderer.synchronize();
      auto st = gpu.vulkanStats();
      CHECK(st.submits == 1, "bounded renderArea batch submits once (%llu)", (unsigned long long)st.submits);
      CHECK(st.renderPasses == 1, "bounded renderArea batch uses one pass (%llu)",
            (unsigned long long)st.renderPasses);
      gpu.vramSyncToHostIfDirty();
      const u16 red = to16Color(0xf8, 0x20, 0x20);
      const u16 green = to16Color(0x20, 0xf8, 0x40);
      CHECK(readVramPixel(0, 0) == bg && readVramPixel(1023, 511) == bg,
            "bounded renderArea preserves canvas corners at %ux filter %u", scale, filter);
      CHECK(readVramPixel(500, 250) == bg && readVramPixel(950, 200) == bg,
            "bounded renderArea preserves outside pixels at %ux filter %u", scale, filter);
      bool insideOk = true;
      for(s32 y = 30; y < 54; y++) for(s32 x = 40; x < 72; x++)
        if(readVramPixel((u32)x, (u32)y) != red) insideOk = false;
      for(s32 y = 400; y < 416; y++) for(s32 x = 700; x < 724; x++)
        if(readVramPixel((u32)x, (u32)y) != green) insideOk = false;
      CHECK(insideOk, "bounded renderArea union covers both disjoint draws at %ux filter %u",
            scale, filter);
      if(filter != 0) {
        std::vector<u32> fp;
        CHECK(ps1FilterPixels(fp), "bounded renderArea filtered read %ux", scale);
        const u32 stride = 1024 * scale;
        if(fp.size() == (size_t)stride * (512 * scale)) {
          auto at = [&](u32 rawX, u32 rawY, u32 sx, u32 sy) -> u32 {
            return ps1Px(fp, stride, rawX * scale + sx, rawY * scale + sy);
          };
          auto checkPixel = [&](u32 rawX, u32 rawY, u32 r, u32 g, u32 b) -> bool {
            for(u32 sy = 0; sy < scale; sy++) for(u32 sx = 0; sx < scale; sx++) {
              u32 p = at(rawX, rawY, sx, sy);
              if(ps1R(p) != r || ps1G(p) != g || ps1B(p) != b) return false;
            }
            return true;
          };
          const u32 bgR = ps1Expand5(0x20 >> 3), bgG = ps1Expand5(0x40 >> 3), bgB = ps1Expand5(0x60 >> 3);
          CHECK(checkPixel(500, 250, bgR, bgG, bgB) &&
                checkPixel(950, 200, bgR, bgG, bgB) &&
                checkPixel(0, 0, bgR, bgG, bgB),
                "filtered MRT preserves outside-area pixels at %ux (%u,%u,%u)",
                scale, bgR, bgG, bgB);
          CHECK(checkPixel(50, 40, ps1Expand5(0xf8 >> 3), ps1Expand5(0x20 >> 3), ps1Expand5(0x20 >> 3)) &&
                checkPixel(710, 405, ps1Expand5(0x20 >> 3), ps1Expand5(0xf8 >> 3), ps1Expand5(0x40 >> 3)),
                "filtered MRT draws both bounded rectangles at %ux", scale);
        }
      }
      //Clamped edge draw (rect extends past the canvas): scissor/renderArea must clip cleanly.
      auto edgeRect = makeRect(1000, 490, 40, 40, 0xf8, 0xf8, 0x20);
      gpu.renderer.queue(edgeRect);
      gpu.renderer.synchronize();
      const u16 yellow = to16Color(0xf8, 0xf8, 0x20);
      CHECK(readVramPixel(1000, 490) == yellow && readVramPixel(1023, 511) == yellow,
            "clamped renderArea draws to the bottom-right edge at %ux", scale);
      CHECK(readVramPixel(999, 511) == bg && readVramPixel(1000, 489) == bg,
            "clamped renderArea leaves neighboring pixels untouched at %ux", scale);
    }
  }
  ps1SetFilter(0, 0);
  setPs1Scale(1);
  resetGpu();
}

auto testVulkanPartialTextureHazardResolve() -> void {
  setRenderer(true);
  setPs1Scale(1);
  ps1SetFilter(0, 0);
  resetGpu();
  clearVram(0);
  //Seed page B (400..415,300..315) with a known 15bpp word; page B stays clean.
  hostVramBeginWrite();
  for(u32 y = 300; y < 316; y++) for(u32 x = 400; x < 416; x++) gpu.vram2D[y][x] = u16(0x03e0);
  hostVramEndWrite();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 2, false);
  //GPU-dirty page A (red) and unrelated GPU-dirty page C (blue).
  submitWords({0x60000000u | colorWord(0xf8, 0x00, 0x00), xyWord(64, 64), u32(16) | (u32(16) << 16)});
  submitWords({0x60000000u | colorWord(0x00, 0x00, 0xf8), xyWord(800, 400), u32(16) | (u32(16) << 16)});
  auto sampleRaw = [&](s32 srcX, s32 srcY, s32 dstX, s32 dstY) {
    const u32 pageX = (u32)srcX >> 6;
    const u32 pageY = ((u32)srcY >> 8) & 1u;
    setDrawMode(0, 2, false, false, false, false, pageX, pageY);
    const u32 u = (u32)srcX & 63u, v = (u32)srcY & 255u;
    submitWords({0x65000000u | colorWord(0xff, 0xff, 0xff), xyWord(dstX, dstY), texWord(u, v, 0, 0),
                 u32(16) | (u32(16) << 16)});
  };
  //Sample A: resolves only A. Sample B: clean, no resolve. Sample C: C must still be pending and
  //resolve correctly (a wrong all-page clear or resolve-all-but-clear-all would leave C stale).
  sampleRaw(64, 64, 200, 200);
  sampleRaw(400, 300, 250, 200);
  sampleRaw(800, 400, 300, 200);
  bool destOk = true;
  for(u32 y = 0; y < 16; y++) for(u32 x = 0; x < 16; x++) {
    if(readVramPixel(200 + x, 200 + y) != 0x001f) destOk = false;
    if(readVramPixel(250 + x, 200 + y) != 0x03e0) destOk = false;
    if(readVramPixel(300 + x, 200 + y) != 0x7c00) destOk = false;
  }
  CHECK(destOk, "partial texture-hazard resolve samples A, clean B and pending C exactly");
  const u16 gotA = readVramPixel(72, 72), gotC = readVramPixel(810, 410);
  CHECK(gotA == 0x001f && gotC == 0x7c00,
        "partial texture-hazard resolve preserves dirty source pages A and C (got 0x%04x,0x%04x)",
        gotA, gotC);

  //Wraparound: dirty pages on the vertical wrap (column page 63, rows 63 and 0), then a GPU copy
  //whose wrapped source spans x=1008..1023,0..15 and y=504..511,0..7.
  resetGpu();
  clearVram(0);
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 2, false);
  submitWords({0x60000000u | colorWord(0xf8, 0x20, 0x20), xyWord(1008, 504), u32(16) | (u32(8) << 16)});
  submitWords({0x60000000u | colorWord(0x20, 0x20, 0xf8), xyWord(1008, 0), u32(16) | (u32(8) << 16)});
  submitWords({0x80000000u, xyWord(1008, 504), xyWord(200, 200), u32(32) | (u32(16) << 16)});
  bool wrapOk = true;
  u32 badX = 0, badY = 0;
  u16 badGot = 0, badWant = 0;
  const u16 wrapRed = to16Color(0xf8, 0x20, 0x20);
  const u16 wrapBlue = to16Color(0x20, 0x20, 0xf8);
  for(u32 y = 0; y < 16; y++) for(u32 x = 0; x < 32; x++) {
    u16 want = 0;
    if(x < 16) want = y < 8 ? wrapRed : wrapBlue;
    u16 got = readVramPixel(200 + x, 200 + y);
    if(got != want) { wrapOk = false; badX = x; badY = y; badGot = got; badWant = want; }
  }
  CHECK(wrapOk, "partial texture-hazard resolve with wrapped source pages copies the wrap exactly (at %u,%u got 0x%04x want 0x%04x)",
        badX, badY, badGot, badWant);
  resetGpu();
}

auto testVulkanPartialStencilDirtySync() -> void {
  auto checkPixel = [&](u32 x, u32 y, u16 want, const char* label, u32 scale, u32 kind) {
    const u16 got = readVramPixel(x, y);
    CHECK(got == want, "%s (scale %u kind %u at %u,%u: got 0x%04x want 0x%04x)",
          label, scale, kind, x, y, got, want);
  };
  const u16 red = to16Color(0xf8, 0x20, 0x20);
  const u16 green = to16Color(0x20, 0xf8, 0x20);
  const u16 bg = to16Color(0x20, 0x40, 0x60);
  for(u32 scale : {1u, 4u}) {
    for(u32 kind = 0; kind < 3; kind++) {
      setRenderer(true);
      setPs1Scale(scale);
      ps1SetFilter(0, 0);
      resetGpu();
      clearVram(0);
      setDrawArea(0, 0, 1023, 511);
      setDrawOffset(0, 0);
      setDrawMode(0, 2, false);
      //Force+check mask red rectangles in disjoint regions A and B (sets stencil=1 and color mask=1).
      setMaskBits(true, true);
      submitWords({0x60000000u | colorWord(0xf8, 0x20, 0x20), xyWord(64, 64), u32(32) | (u32(32) << 16)});
      submitWords({0x60000000u | colorWord(0xf8, 0x20, 0x20), xyWord(400, 300), u32(32) | (u32(32) << 16)});
      checkPixel(80, 80, red | 0x8000, "force-mask A initially red+masked", scale, kind);
      checkPixel(416, 316, red | 0x8000, "force-mask B initially red+masked", scale, kind);
      //Invalidate only B's stencil over its pages:
      //kind 0: GP0(02h) fill (clears colour + mask bit), kind 1: non-mask GPO rectangle,
      //kind 2: host GP0(A0h) upload with mask bit clear.
      if(kind == 0) {
        submitWords({0x02000000u | colorWord(0x20, 0x40, 0x60), xyWord(400, 300),
                     u32(32) | (u32(32) << 16)});
      } else if(kind == 1) {
        setMaskBits(false, false);
        submitWords({0x60000000u | colorWord(0x20, 0x40, 0x60), xyWord(400, 300),
                     u32(32) | (u32(32) << 16)});
      } else {
        setMaskBits(false, false);
        upload(400, 300, 16, 16, std::vector<u16>(16 * 16, bg));
      }
      //Check-mask-only green draw over B: must sync B's dirty stencil pages from colour alpha,
      //clearing B's mask so green writes, while leaving A's valid stencil (mask=1) intact.
      setMaskBits(false, true);
      submitWords({0x60000000u | colorWord(0x20, 0xf8, 0x20), xyWord(400, 300),
                   u32(32) | (u32(32) << 16)});
      if(kind == 2) {
        //Only the uploaded 16x16 subregion cleared its mask bit; the rest of B stays masked.
        checkPixel(408, 308, green, "upload-dirty B subregion accepts check-mask green", scale, kind);
        checkPixel(424, 308, red | 0x8000, "upload-clean B area still blocks check-mask green", scale, kind);
        checkPixel(408, 324, red | 0x8000, "upload-clean lower B area still blocks green", scale, kind);
      } else {
        checkPixel(416, 316, green, "dirty B accepts check-mask green after partial sync", scale, kind);
        checkPixel(408, 308, green, "dirty B upper-left accepts check-mask green", scale, kind);
      }
      //A must still reject the check-mask draw (stencil=1 preserved outside B's sync renderArea).
      submitWords({0x60000000u | colorWord(0x20, 0xf8, 0x20), xyWord(64, 64), u32(32) | (u32(32) << 16)});
      checkPixel(80, 80, red | 0x8000, "disjoint A keeps its mask-bit stencil after B resync", scale, kind);
      checkPixel(68, 70, red | 0x8000, "disjoint A corner keeps its mask-bit stencil", scale, kind);
    }

    //m1a: a clean masked page between two dirty pages inside the sync bounding rect must survive.
    {
      setRenderer(true);
      setPs1Scale(scale);
      ps1SetFilter(0, 0);
      resetGpu();
      clearVram(0);
      setDrawArea(0, 0, 1023, 511);
      setDrawOffset(0, 0);
      setDrawMode(0, 2, false);
      const u16 blue = to16Color(0x20, 0x20, 0xf8);
      setMaskBits(true, true);
      //Three page-aligned 16x8 rows: L col4, clean C col6, R col8.
      submitWords({0x60000000u | colorWord(0xf8, 0x20, 0x20), xyWord(64, 96), u32(16) | (u32(8) << 16)});
      submitWords({0x60000000u | colorWord(0x20, 0x20, 0xf8), xyWord(96, 96), u32(16) | (u32(8) << 16)});
      submitWords({0x60000000u | colorWord(0xf8, 0x20, 0x20), xyWord(128, 96), u32(16) | (u32(8) << 16)});
      checkPixel(104, 100, blue | 0x8000, "clean middle page starts masked blue", scale, 10);
      //Invalidate only L and R colour+mask via non-mask background draws; C stays valid.
      setMaskBits(false, false);
      submitWords({0x60000000u | colorWord(0x20, 0x40, 0x60), xyWord(64, 96), u32(16) | (u32(8) << 16)});
      submitWords({0x60000000u | colorWord(0x20, 0x40, 0x60), xyWord(128, 96), u32(16) | (u32(8) << 16)});
      //One check-mask draw spans L..R, so its dirty-page bbox also covers clean C.
      setMaskBits(false, true);
      submitWords({0x60000000u | colorWord(0x20, 0xf8, 0x20), xyWord(64, 96), u32(80) | (u32(8) << 16)});
      checkPixel(72, 100, green, "dirty left page accepts check-mask green", scale, 10);
      checkPixel(136, 100, green, "dirty right page accepts check-mask green", scale, 10);
      checkPixel(104, 100, blue | 0x8000,
                 "clean page between dirty pages keeps its mask stencil inside sync bbox", scale, 10);
      checkPixel(100, 98, blue | 0x8000, "clean middle page corner keeps mask stencil", scale, 10);
    }

    //m1b: masked copy (checkMask on, forceMask off) whose source has bit 15 set, with the
    //destination pages invalidated by a host upload that must resync partial stencil first.
    {
      setRenderer(true);
      setPs1Scale(scale);
      ps1SetFilter(0, 0);
      resetGpu();
      clearVram(0);
      setDrawArea(0, 0, 1023, 511);
      setDrawOffset(0, 0);
      setDrawMode(0, 2, false);
      const u16 blue = to16Color(0x20, 0x20, 0xf8);
      //Source 16x16 all masked red.
      upload(32, 32, 16, 16, std::vector<u16>(16 * 16, u16(red | 0x8000)));
      //Destination 16x16 at (208,200): left half masked blue; right half cleared by host upload.
      setMaskBits(true, true);
      submitWords({0x60000000u | colorWord(0x20, 0x20, 0xf8), xyWord(208, 200), u32(8) | (u32(16) << 16)});
      setMaskBits(false, false);
      upload(216, 200, 8, 16, std::vector<u16>(8 * 16, 0));
      setMaskBits(false, true);
      //GPU copy 80h from masked source over destination; masked destination left must stay blue.
      submitWords({0x80000000u, xyWord(32, 32), xyWord(208, 200), u32(16) | (u32(16) << 16)});
      checkPixel(210, 208, blue | 0x8000, "masked copy preserves pre-masked destination left", scale, 11);
      checkPixel(220, 208, red | 0x8000, "masked copy applies bit-15 source to unmasked destination", scale, 11);
      checkPixel(210, 214, blue | 0x8000, "masked copy preserves masked destination bottom left", scale, 11);
      checkPixel(220, 214, red | 0x8000, "masked copy writes unmasked destination bottom right", scale, 11);
      //A later check-mask draw is blocked across the whole destination (both halves mask=1).
      setMaskBits(false, true);
      submitWords({0x60000000u | colorWord(0x20, 0xf8, 0x20), xyWord(208, 200), u32(16) | (u32(16) << 16)});
      checkPixel(210, 208, blue | 0x8000, "masked copy destination left still blocks check-mask", scale, 11);
      checkPixel(220, 208, red | 0x8000, "masked copy destination right blocks check-mask", scale, 11);
      //Cross-check Software parity for masked copy with forceMask off and bit-15-set source.
      if(scale == 1) {
        setRenderer(false);
        resetGpu();
        clearVram(0);
        setDrawArea(0, 0, 1023, 511);
        setDrawOffset(0, 0);
        setDrawMode(0, 2, false);
        upload(32, 32, 16, 16, std::vector<u16>(16 * 16, u16(red | 0x8000)));
        setMaskBits(true, true);
        submitWords({0x60000000u | colorWord(0x20, 0x20, 0xf8), xyWord(208, 200), u32(8) | (u32(16) << 16)});
        setMaskBits(false, false);
        upload(216, 200, 8, 16, std::vector<u16>(8 * 16, 0));
        setMaskBits(false, true);
        submitWords({0x80000000u, xyWord(32, 32), xyWord(208, 200), u32(16) | (u32(16) << 16)});
        checkPixel(210, 208, blue | 0x8000, "software masked copy preserves masked left", scale, 11);
        checkPixel(220, 208, red | 0x8000, "software masked copy writes bit-15 source right", scale, 11);
        setRenderer(true);
      }
    }

    //m1c: GP0(A0h) upload immediately followed by a check-mask draw in one submitted batch.
    {
      setRenderer(true);
      setPs1Scale(scale);
      ps1SetFilter(0, 0);
      resetGpu();
      clearVram(0);
      setDrawArea(0, 0, 1023, 511);
      setDrawOffset(0, 0);
      setDrawMode(0, 2, false);
      setMaskBits(true, true);
      submitWords({0x60000000u | colorWord(0xf8, 0x20, 0x20), xyWord(400, 300), u32(32) | (u32(32) << 16)});
      submitWords({0x60000000u | colorWord(0xf8, 0x20, 0x20), xyWord(64, 64), u32(32) | (u32(32) << 16)});
      pumpIdle();
      gpu.vulkanResetStats();
      //Feed A0h upload words directly (no pump), then the checkMask draw words, then one pump.
      setMaskBits(false, false);
      gpu.writeGP0(0xa0000000u);
      gpu.writeGP0(u32(400) | (u32(300) << 16));
      gpu.writeGP0(u32(16) | (u32(16) << 16));
      const std::vector<u16> uploadPixels(16 * 16, bg);
      for(size_t i = 0; i < uploadPixels.size(); i += 2) {
        const u32 low = uploadPixels[i];
        const u32 high = i + 1 < uploadPixels.size() ? uploadPixels[i + 1] : 0;
        gpu.writeGP0(low | (high << 16));
      }
      setMaskBits(false, true);
      gpu.writeGP0(0x60000000u | colorWord(0x20, 0xf8, 0x20));
      gpu.writeGP0(xyWord(400, 300));
      gpu.writeGP0(u32(32) | (u32(32) << 16));
      pumpIdle();
      CHECK(gpu.vulkanStats().submits == 1,
            "same-batch A0 upload + check-mask draw submits once (scale %u got %llu)",
            scale, (unsigned long long)gpu.vulkanStats().submits);
      checkPixel(408, 308, green, "same-batch A0 upload subregion accepts check-mask green", scale, 12);
      checkPixel(424, 308, red | 0x8000, "same-batch A0 unmodified region stays masked", scale, 12);
      checkPixel(408, 324, red | 0x8000, "same-batch A0 lower unmodified region stays masked", scale, 12);
      checkPixel(80, 80, red | 0x8000, "same-batch A0 disjoint masked region survives resync", scale, 12);
    }
  }
  setPs1Scale(1);
  resetGpu();
}

//Wave 2b regression: GP0(02h) fill and non-overlapping GP0(80h) copy stay in one Vulkan batch.
auto testVulkanFillAndCopySingleBatch() -> void {
  auto runSequence = [&](bool vulkan, u32 scale, bool overlapCopy, u64& outSubmits) -> u64 {
    setRenderer(vulkan);
    setPs1Scale(scale);
    ps1SetFilter(0, 0);
    resetGpu();
    clearVram(0x1111);
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 2, false);
    //Flush initial full clear upload so the measured sequence starts with no pending host upload.
    submitWords({0x60000000u | colorWord(0x10, 0x10, 0x10), xyWord(0, 0), u32(1) | (u32(1) << 16)});
    pumpIdle();
    outSubmits = 0;
    if(vulkan) gpu.vulkanResetStats();

    auto writeCmd = [&](std::initializer_list<u32> words) {
      for(u32 w : words) gpu.writeGP0(w);
    };
    //1. Untextured rectangle
    writeCmd({0x60000000u | colorWord(0xf8, 0x20, 0x20), xyWord(16, 16), u32(32) | (u32(32) << 16)});
    //2. GP0(02h) fill (disjoint region, no pending host uploads)
    writeCmd({0x02000000u | colorWord(0x20, 0xe0, 0x40), xyWord(128, 32), u32(48) | (u32(32) << 16)});
    //3. Raw 15bpp textured draw sampling the filled region (triggers stepFill completion)
    writeCmd({0xe1000000u | 2u | (2u << 7)});
    writeCmd({0x65000000u | colorWord(0xff, 0xff, 0xff), xyWord(200, 120), texWord(0, 32, 2, 0),
              u32(32) | (u32(24) << 16)});
    //4. GP0(80h) VRAM-to-VRAM copy (non-overlapping in main check; self-overlapping fallback check)
    if(overlapCopy) {
      writeCmd({0x80000000u, xyWord(128, 32), xyWord(136, 40), u32(32) | (u32(24) << 16)});
    } else {
      writeCmd({0x80000000u, xyWord(128, 32), xyWord(320, 160), u32(48) | (u32(32) << 16)});
    }
    //5. Trailing untextured rectangle
    writeCmd({0x60000000u | colorWord(0x20, 0x40, 0xf8), xyWord(400, 200), u32(24) | (u32(24) << 16)});
    pumpIdle();
    if(vulkan) outSubmits = gpu.vulkanStats().submits;
    gpu.vramSyncToHostIfDirty();
    Digest d;
    d.addVram();
    return d.value;
  };

  for(u32 scale : {1u, 4u}) {
    u64 swSub = 0, vkSub = 0;
    const u64 swHash = runSequence(false, 1, false, swSub);
    const u64 vkHash = runSequence(true, scale, false, vkSub);
    CHECK(vkSub == 1,
          "fill + non-overlapping copy stay in 1 Vulkan submit at %ux (got %llu)",
          scale, (unsigned long long)vkSub);
    CHECK(vkHash == swHash,
          "fill + non-overlapping copy single batch matches Software at %ux (0x%016llx != 0x%016llx)",
          scale, (unsigned long long)vkHash, (unsigned long long)swHash);

    const u64 swOv = runSequence(false, 1, true, swSub);
    const u64 vkOv = runSequence(true, scale, true, vkSub);
    CHECK(vkOv == swOv,
          "self-overlapping copy fallback matches Software at %ux (0x%016llx != 0x%016llx)",
          scale, (unsigned long long)vkOv, (unsigned long long)swOv);
  }
  setPs1Scale(1);
  resetGpu();
}

//Wave 2 regressions: non-blocking Vulkan analytical timing and filtered specialization/passthrough.
auto testVulkanPerDrawTimingNoWait() -> void {
  setRenderer(true);
  setPs1Scale(1);
  ps1SetFilter(0, 0);
  resetGpu();
  clearVram(0);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  pumpIdle();

  const bool prevStats = gpu.stats.enabled.load(std::memory_order_relaxed);
  gpu.stats.reset();
  gpu.stats.enabled.store(true, std::memory_order_relaxed);
  const u32 cyclesStart = gpu.renderer.textureCycles;
  const u32 blendStart = gpu.renderer.textureBlendPixels;

  for(u32 i = 0; i < 4; i++) {
    gpu.io.pcounter = 0;
    gpu.writeGP0(0x2e000000u | colorWord(0x80, 0x80, 0x80));
    gpu.writeGP0(xyWord(20 + (s32)i * 10, 20));
    gpu.writeGP0(texWord(0, 0, 0, 400));
    gpu.writeGP0(xyWord(80 + (s32)i * 10, 20));
    gpu.writeGP0(texWord(31, 0, 0, 0));
    gpu.writeGP0(xyWord(20 + (s32)i * 10, 80));
    gpu.writeGP0(texWord(0, 31, 0, 0));
    gpu.writeGP0(xyWord(80 + (s32)i * 10, 80));
    gpu.writeGP0(texWord(31, 31, 0, 0));
    CHECK(!gpu.pendingTextureTiming, "active Vulkan textured quad sets no pendingTextureTiming");
    CHECK(gpu.io.pcounter > 0, "active Vulkan textured quad charges io.pcounter immediately");
    CHECK(gpu.stats.finishWaitCount.load(std::memory_order_relaxed) == 0,
          "active Vulkan textured quad does not block in finishPendingRender");
    gpu.io.pcounter = 0;
    gpu.writeGP0(0x66000000u | colorWord(0x80, 0x80, 0x80));
    gpu.writeGP0(xyWord(100 + (s32)i * 12, 100));
    gpu.writeGP0(texWord(0, 0, 0, 400));
    gpu.writeGP0(u32(24) | (u32(16) << 16));
    CHECK(!gpu.pendingTextureTiming, "active Vulkan textured rect sets no pendingTextureTiming");
    CHECK(gpu.io.pcounter > 0, "active Vulkan textured rect charges io.pcounter immediately");
    CHECK(gpu.stats.finishWaitCount.load(std::memory_order_relaxed) == 0,
          "active Vulkan textured rect does not block in finishPendingRender");
  }
  CHECK(gpu.renderer.textureCycles > cyclesStart, "active Vulkan updates textureCycles synchronously");
  CHECK(gpu.renderer.textureBlendPixels > blendStart, "active Vulkan updates textureBlendPixels synchronously");
  pumpIdle();

  //Software must still use pendingTextureTiming and increment finishWaitCount.
  setRenderer(false);
  resetGpu();
  clearVram(0);
  uploadTextureFixture();
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 0, false);
  pumpIdle();
  gpu.stats.reset();
  gpu.stats.enabled.store(true, std::memory_order_relaxed);
  gpu.io.pcounter = 0;
  gpu.writeGP0(0x66000000u | colorWord(0x80, 0x80, 0x80));
  gpu.writeGP0(xyWord(40, 40));
  gpu.writeGP0(texWord(0, 0, 0, 400));
  gpu.writeGP0(u32(24) | (u32(16) << 16));
  CHECK(gpu.pendingTextureTiming, "Software textured rect still sets pendingTextureTiming");
  gpu.finishPendingRender();
  CHECK(gpu.stats.finishWaitCount.load(std::memory_order_relaxed) == 1,
        "Software finishPendingRender still counts waits (%llu)",
        (unsigned long long)gpu.stats.finishWaitCount.load(std::memory_order_relaxed));
  pumpIdle();

  //No double-counting on Vulkan record-failure fallback to Software.
  auto runRect = [&](bool injectFailure, u32& outCycles, u32& outBlend, u32& outPcounter) {
    setRenderer(true);
    resetGpu();
    clearVram(0);
    uploadTextureFixture();
    hostVramBeginWrite();
    for(u32 i = 0; i < 16; i++) gpu.vram2D[400][i] = u16(0x8000 | (0x100 + i * 11));
    hostVramEndWrite();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 0, false);
    pumpIdle();
    const u32 c0 = gpu.renderer.textureCycles;
    const u32 b0 = gpu.renderer.textureBlendPixels;
    gpu.io.pcounter = 0;
    if(injectFailure) gpu.vulkanSimulateRecordFailure();
    gpu.writeGP0(0x66000000u | colorWord(0x80, 0x80, 0x80));
    gpu.writeGP0(xyWord(64, 64));
    gpu.writeGP0(texWord(2, 3, 0, 400));
    gpu.writeGP0(u32(24) | (u32(16) << 16));
    outPcounter = (u32)gpu.io.pcounter;
    pumpIdle();
    outCycles = gpu.renderer.textureCycles - c0;
    outBlend = gpu.renderer.textureBlendPixels - b0;
  };
  u32 cleanCycles = 0, cleanBlend = 0, cleanPcounter = 0;
  u32 fbCycles = 0, fbBlend = 0, fbPcounter = 0;
  runRect(false, cleanCycles, cleanBlend, cleanPcounter);
  const u32 failuresBefore = gpu.vulkanTestRecordFailureCount();
  runRect(true, fbCycles, fbBlend, fbPcounter);
  CHECK(gpu.vulkanTestRecordFailureCount() == failuresBefore + 1,
        "timing fallback test triggered injected record failure");
  CHECK(fbCycles == cleanCycles,
        "fallback draw does not double-count textureCycles (%u != %u)", fbCycles, cleanCycles);
  CHECK(fbBlend == cleanBlend,
        "fallback draw does not double-count textureBlendPixels (%u != %u)", fbBlend, cleanBlend);
  CHECK(fbPcounter == cleanPcounter,
        "fallback draw charges identical io.pcounter (%u != %u)", fbPcounter, cleanPcounter);

  //Post-worker-fallback pending reset consumes cleanly on the next Vulkan textured draw.
  CHECK(gpu.vulkanTimingClutResetPending.load(std::memory_order_relaxed),
        "worker-thread prepareForSoftware arms GPU timing CLUT pending reset");
  const u32 postFbBefore = gpu.renderer.textureCycles;
  gpu.io.pcounter = 0;
  gpu.writeGP0(0x66000000u | colorWord(0x80, 0x80, 0x80));
  gpu.writeGP0(xyWord(64, 64));
  gpu.writeGP0(texWord(2, 3, 0, 400));
  gpu.writeGP0(u32(24) | (u32(16) << 16));
  const u32 postFbCycles = gpu.renderer.textureCycles - postFbBefore;
  CHECK(!gpu.vulkanTimingClutResetPending.load(std::memory_order_relaxed),
        "next Vulkan textured draw consumes GPU timing CLUT pending reset");
  CHECK(postFbCycles == cleanCycles,
        "post-fallback Vulkan textured draw re-charges CLUT load (%u != %u)", postFbCycles,
        cleanCycles);
  pumpIdle();

  //Major #1 regression: GPU-thread timing CLUT tags reset on synchronous host-write and
  //before-serialize paths, and a worker-thread prepareForSoftware() arms a pending reset that
  //the next active-Vulkan textured draw consumes on the GPU thread.
  const u32 clut4Cycles = (u32)(16.0 * (53'693'175.0 / 33'868'800.0));
  auto setupVulkanTexturedDraw = [&]() -> void {
    setRenderer(true);
    setPs1Scale(1);
    ps1SetFilter(0, 0);
    resetGpu();
    clearVram(0);
    uploadTextureFixture();
    hostVramBeginWrite();
    for(u32 i = 0; i < 16; i++) gpu.vram2D[400][i] = u16(0x8000 | (0x100 + i * 11));
    hostVramEndWrite();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 0, false);
    pumpIdle();
  };
  auto drawTimedRect = [&]() -> u32 {
    const u32 before = gpu.renderer.textureCycles;
    gpu.io.pcounter = 0;
    gpu.writeGP0(0x66000000u | colorWord(0x80, 0x80, 0x80));
    gpu.writeGP0(xyWord(64, 64));
    gpu.writeGP0(texWord(2, 3, 0, 400));
    gpu.writeGP0(u32(24) | (u32(16) << 16));
    return gpu.renderer.textureCycles - before;
  };

  setupVulkanTexturedDraw();
  const u32 hostFresh = drawTimedRect();
  CHECK(gpu.vulkanTimingClutTag4 != ~0u, "active Vulkan textured draw sets GPU timing CLUT tag4");
  const u32 hostReuse = drawTimedRect();
  CHECK(hostReuse > 0 && hostReuse < hostFresh,
        "repeated textured draw reuses GPU timing CLUT tag (%u !< %u)", hostReuse, hostFresh);
  gpu.vramHostPrepareWrite();
  CHECK(gpu.vulkanTimingClutTag4 == ~0u && gpu.vulkanTimingClutTag8 == ~0u,
        "vramHostPrepareWrite resets GPU timing CLUT tags immediately (%08x/%08x)",
        gpu.vulkanTimingClutTag4, gpu.vulkanTimingClutTag8);
  const u32 hostRecharged = drawTimedRect();
  CHECK(hostRecharged == hostFresh,
        "textured draw after vramHostPrepareWrite re-charges CLUT load (%u != %u)", hostRecharged,
        hostFresh);
  CHECK(hostRecharged - hostReuse == clut4Cycles,
        "vramHostPrepareWrite re-charged CLUT load delta matches 16-entry cost (%u != %u)",
        hostRecharged - hostReuse, clut4Cycles);

  setupVulkanTexturedDraw();
  const u32 serFresh = drawTimedRect();
  CHECK(gpu.vulkanTimingClutTag4 != ~0u,
        "active Vulkan textured draw sets GPU timing CLUT tag4 before serialize");
  const u32 serReuse = drawTimedRect();
  CHECK(serReuse > 0 && serReuse < serFresh,
        "repeated textured draw reuses GPU timing CLUT tag before serialize (%u !< %u)", serReuse,
        serFresh);
  gpu.vulkanBeforeSerialize();
  CHECK(gpu.vulkanTimingClutTag4 == ~0u && gpu.vulkanTimingClutTag8 == ~0u,
        "vulkanBeforeSerialize resets GPU timing CLUT tags immediately (%08x/%08x)",
        gpu.vulkanTimingClutTag4, gpu.vulkanTimingClutTag8);
  const u32 serRecharged = drawTimedRect();
  CHECK(serRecharged == serFresh,
        "textured draw after vulkanBeforeSerialize re-charges CLUT load (%u != %u)", serRecharged,
        serFresh);
  CHECK(serRecharged - serReuse == clut4Cycles,
        "vulkanBeforeSerialize re-charged CLUT load delta matches 16-entry cost (%u != %u)",
        serRecharged - serReuse, clut4Cycles);
  pumpIdle();

  gpu.stats.enabled.store(prevStats, std::memory_order_relaxed);
  gpu.stats.reset();
}

auto testVulkanFilterPassthroughAndSpecialization() -> void {
  auto drawMixedScene = [&]() {
    clearVram(0);
    //2-texel 15bpp gradient for smooth filtering and alternating stripe for F_ERROR.
    upload(0, 0, 16, 1, {u16(1), u16(31), u16(1), u16(31), u16(1), u16(31), u16(1), u16(31),
                         u16(1), u16(31), u16(1), u16(31), u16(1), u16(31), u16(1), u16(31)});
    //Oblique/minified texture at row 16..47 for aniso 16x vs 0 distinction.
    std::vector<u16> oblique(256 * 32);
    for(u32 y = 0; y < 32; y++) for(u32 x = 0; x < 256; x++) {
      s32 stripe = (((y / 4) & 1) != 0) ? 24 : 8;
      s32 noise = (s32)((x * 7 + (x * x) % 5) % 9) - 4;
      s32 c = std::clamp(stripe + noise, 1, 31);
      oblique[(size_t)y * 256 + x] = (u16)(c | (c << 5) | (c << 10));
    }
    upload(0, 16, 256, 32, oblique);
    //Source patch for GP0(80h) copy.
    upload(800, 16, 16, 16, std::vector<u16>(16 * 16, to16Color(0x20, 0xd0, 0xf0)));
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 2, false);
    //1. GP0(02h) fill
    submitWords({0x02000000u | colorWord(0x30, 0x60, 0x90), xyWord(20, 60), u32(32) | (u32(24) << 16)});
    //2. GP0(80h) VRAM copy
    submitWords({0x80000000u, xyWord(800, 16), xyWord(70, 60), u32(16) | (u32(16) << 16)});
    //3. Untextured rectangle
    submitWords({0x60000000u | colorWord(0xe0, 0x40, 0x20), xyWord(110, 60), u32(24) | (u32(24) << 16)});
    //4. Untextured shaded triangle
    submitWords({0x30000000u | colorWord(0xf0, 0x20, 0x20), xyWord(160, 60),
                 colorWord(0x20, 0xf0, 0x20), xyWord(200, 60),
                 colorWord(0x20, 0x20, 0xf0), xyWord(180, 100)});
    //5. F_ERROR textured rectangle (odd u=3, flipX=0)
    submitWords({0x65000000u | colorWord(0x80, 0x80, 0x80), xyWord(220, 60), texWord(3, 0),
                 u32(16) | (u32(16) << 16)});
    //6. Normal textured rectangle (even u=0)
    submitWords({0x65000000u | colorWord(0x80, 0x80, 0x80), xyWord(260, 60), texWord(0, 0),
                 u32(16) | (u32(16) << 16)});
    //7. Smooth 3D textured quad
    ps1DrawTexturedQuad(0x2d, 2, 20, 120, 100, 200, 0, 0, 1, 0, 0, 0, 1, 0);
    //8. Oblique anisotropic 3D textured quad
    ps1DrawTexturedQuad(0x2d, 2, 140, 120, 172, 200, 0, 16, 192, 16, 0, 36, 192, 36);
    pumpIdle();
  };

  setRenderer(false);
  setPs1Scale(1);
  ps1SetFilter(0, 0);
  resetGpu();
  drawMixedScene();
  const u64 swHash = fnvVram();

  std::vector<u32> fpNearest;
  setRenderer(true);
  setPs1Scale(1);
  ps1SetFilter(0, 0);
  resetGpu();
  drawMixedScene();
  CHECK(ps1FilterPixels(fpNearest), "mixed scene nearest read");
  gpu.vramSyncToHostIfDirty();

  auto checkExactBlock = [&](const std::vector<u32>& fp, u32 x0, u32 y0, u32 w, u32 h, const char* label) {
    u32 bad = 0;
    u32 bx = 0, by = 0, bgot = 0, bwant = 0;
    u16 braw = 0;
    for(u32 y = y0; y < y0 + h; y++) for(u32 x = x0; x < x0 + w; x++) {
      u32 got = ps1Px(fp, 1024, x, y);
      u32 want = ps1Px(fpNearest, 1024, x, y);
      if(got != want) {
        if(!bad) { bx = x; by = y; bgot = got; bwant = want; braw = gpu.vram2D[y][x]; }
        bad++;
      }
    }
    CHECK(bad == 0,
          "%s keeps outFiltered byte-identical to canonical (%u bad, first @%u,%u got=0x%08x want=0x%08x vram=0x%04x)",
          label, bad, bx, by, bgot, bwant, braw);
  };

  struct Cfg { u32 mode; u32 aniso; };
  std::vector<u32> fpBilin, fp3D, fpAniso16;
  setRenderer(true);
  setPs1Scale(1);
  for(Cfg cfg : {Cfg{1, 0}, Cfg{2, 0}, Cfg{1, 16}}) {
    ps1SetFilter(cfg.mode, cfg.aniso);
    resetGpu();
    drawMixedScene();
    gpu.vramSyncToHostIfDirty();
    const u64 vkHash = fnvVram();
    CHECK(vkHash == swHash, "mixed filtered scene canonical VRAM matches Software (mode %u aniso %u)",
          cfg.mode, cfg.aniso);
    std::vector<u32> fp;
    CHECK(ps1FilterPixels(fp), "mixed scene filter read (mode %u aniso %u)", cfg.mode, cfg.aniso);
    checkExactBlock(fp, 20, 60, 32, 24, "passthrough fill");
    checkExactBlock(fp, 70, 60, 16, 16, "passthrough copy");
    checkExactBlock(fp, 110, 60, 24, 24, "passthrough untextured rect");
    checkExactBlock(fp, 165, 62, 30, 14, "passthrough untextured shaded tri");
    checkExactBlock(fp, 220, 60, 16, 16, "passthrough F_ERROR rect");
    if(cfg.mode == 2) {
      checkExactBlock(fp, 260, 60, 16, 16, "mode-2 passthrough textured rect");
    }
    bool isExp[256] = {};
    for(u32 c5 = 0; c5 < 32; c5++) isExp[ps1Expand5(c5)] = true;
    u32 smooth3D = 0;
    for(u32 y = 130; y < 190; y++) for(u32 x = 30; x < 90; x++) {
      if(!isExp[ps1R(ps1Px(fp, 1024, x, y))]) smooth3D++;
    }
    CHECK(smooth3D > 200, "3D quad remains smoothly filtered (mode %u aniso %u: %u)",
          cfg.mode, cfg.aniso, smooth3D);
    if(cfg.mode == 1 && cfg.aniso == 0) fpBilin = fp;
    else if(cfg.mode == 2 && cfg.aniso == 0) fp3D = fp;
    else if(cfg.mode == 1 && cfg.aniso == 16) fpAniso16 = fp;
  }
  u32 anisoDiff = 0;
  for(u32 y = 130; y < 190; y++) for(u32 x = 146; x < 166; x++) {
    if(ps1Px(fpBilin, 1024, x, y) != ps1Px(fpAniso16, 1024, x, y)) anisoDiff++;
  }
  CHECK(anisoDiff > 50, "specialized aniso=16 differs from aniso=0 on oblique quad (%u px)", anisoDiff);

  //Live mode/cap switches without reset preserve existing colorFilterImage pixels outside new draws.
  ps1SetFilter(1, 0);
  resetGpu();
  clearVram(0);
  upload(0, 0, 2, 1, {u16(1), u16(31)});
  setDrawArea(0, 0, 1023, 511);
  setDrawOffset(0, 0);
  setMaskBits(false, false);
  setDrawMode(0, 2, false);
  ps1DrawTexturedQuad(0x2d, 2, 20, 20, 84, 84, 0, 0, 1, 0, 0, 0, 1, 0);
  pumpIdle();
  std::vector<u32> baseFiltered;
  CHECK(ps1FilterPixels(baseFiltered), "live specialization base read");
  const Cfg seq[] = {{2, 0}, {1, 16}, {2, 4}, {0, 0}, {1, 8}};
  for(Cfg cfg : seq) {
    ps1SetFilter(cfg.mode, cfg.aniso);
    submitWords({0x60000000u | colorWord(0x20, 0xf0, 0x20), xyWord(400, 300), u32(8) | (u32(8) << 16)});
    pumpIdle();
    if(cfg.mode != 0) {
      std::vector<u32> cur;
      CHECK(ps1FilterPixels(cur), "live specialization read mode %u aniso %u", cfg.mode, cfg.aniso);
      if(cfg.mode == 2 && cfg.aniso == 0) {
        u32 changed = 0;
        for(u32 y = 24; y < 80; y++) for(u32 x = 24; x < 80; x++) {
          if(ps1Px(cur, 1024, x, y) != ps1Px(baseFiltered, 1024, x, y)) changed++;
        }
        CHECK(changed == 0, "live 1/0->2/0 pipeline rebuild preserves filtered target (%u changed)", changed);
      }
      if(cfg.mode == 1 && cfg.aniso == 16) {
        u32 changed = 0;
        for(u32 y = 24; y < 80; y++) for(u32 x = 24; x < 80; x++) {
          if(ps1Px(cur, 1024, x, y) != ps1Px(baseFiltered, 1024, x, y)) changed++;
        }
        CHECK(changed == 0, "live 2/0->1/16 pipeline rebuild preserves filtered target (%u changed)", changed);
      }
      CHECK(gpu.vulkanFilterTargetActive(), "filter target stays active across live switch (%u/%u)",
            cfg.mode, cfg.aniso);
    } else {
      CHECK(!gpu.vulkanFilterTargetActive(), "Nearest disables filter target in live sequence");
    }
  }
  ps1SetFilter(0, 0);
  setPs1Scale(1);
}

int main(int argc, char** argv) {
  for(int index = 1; index < argc; index++) {
    if(!std::strcmp(argv[index], "--dump")) dumpMode = true;
  }

  bool useVulkan = false;
  if(const char* renderer = std::getenv("PHOBOS_PS1_GPU_RENDERER")) {
    if(!std::strcmp(renderer, "vulkan") || !std::strcmp(renderer, "Vulkan")) useVulkan = true;
  }
  for(int index = 1; index < argc; index++) {
    if(!std::strcmp(argv[index], "--vulkan")) useVulkan = true;
  }
  vulkanMode = useVulkan;
  if(useVulkan) ares::PlayStation::option("Renderer", "Vulkan");
  ares::PlayStation::random.entropy(ares::Random::Entropy::None);
  ares::Node::Object root = std::make_shared<ares::Core::Object>("ps1-gpu-test");
  gpu.load(root);
  if(gpu.screen) gpu.screen->quit(); //stop the video thread: the harness reads the raw frame buffers

  const bool benchOnly = std::getenv("PHOBOS_PS1_BENCH_ONLY") && *std::getenv("PHOBOS_PS1_BENCH_ONLY");
  if(!benchOnly) {
  testUpload();
  testVramCopy();
  testVramRead();
  testFill();
  testPrimitiveMatrix();
  testLinesAndPolylines();
  testRectangles();
  testTextureWindowsAndFlips();
  testDithering();
  testMaskBits();
  testClipAndOffset();
  testDegenerateAndWinding();
  testRenderToTextureLookahead();
  testScanoutCompactDividers();
  testScanoutDepth24();
  testScanoutDisplayDisable();
  testScanoutInterlaceFields();
  testScanoutExpandMixed();
  testScanoutAccurate();
  testScanoutMidlineTimerClock();
  testScanoutQueue();
  testSaveStateRoundTrip();
  testReadTransferFifoTextured();
  testThreadedStress();
  testDmaCanSkipWait();
  testPerDrawCompletion();
  testColorFrom16Exhaustive();
  testTier1bRasterizerDifferential();
  testScanoutWrapAndExpand();
  testGpuStatsPeriodic();
  testPs1DisplayTimingPolicy();

  //7. Vulkan textured timing calibration: clipped area + depth-scaled cache miss estimate (not bbox * 2)
  //   and textureBlendPixels restricted to textured semi-transparent rectangles only (matching Software).
  auto testVulkanTexturedTimingCalibration = [&]() -> void {
    resetGpu();
    setVramPattern();
    uploadTextureFixture();
    setDrawArea(0, 0, 1023, 511);
    setDrawOffset(0, 0);
    setMaskBits(false, false);
    setDrawMode(0, 0, false);
    pumpIdle();

    //Semi-transparent 4bpp textured quad (0x2e): must accumulate realistic textureCycles (well below
    //raw bbox*2 = 200*100*2 = 40,000) and ZERO textureBlendPixels (Software only counts rectangles).
    const u32 cyclesBefore = gpu.renderer.textureCycles;
    const u32 blendBefore = gpu.renderer.textureBlendPixels;
    gpu.writeGP0(0x2e000000u | colorWord(0x80, 0x80, 0x80));
    gpu.writeGP0(xyWord(20, 20));
    gpu.writeGP0(texWord(0, 0, 0, 400));
    gpu.writeGP0(xyWord(220, 20));
    gpu.writeGP0(texWord(63, 0, 0, 0) | (0u << 16));  //tpage 0, 4bpp
    gpu.writeGP0(xyWord(20, 120));
    gpu.writeGP0(texWord(0, 63, 0, 0));
    gpu.writeGP0(xyWord(220, 120));
    gpu.writeGP0(texWord(63, 63, 0, 0));
    gpu.finishPendingRender();
    const u32 quadCycles = gpu.renderer.textureCycles - cyclesBefore;
    const u32 quadBlend = gpu.renderer.textureBlendPixels - blendBefore;
    CHECK(quadCycles > 0 && quadCycles < 20000,
      "vulkan 4bpp textured quad textureCycles calibrated (got %u, must be 1..19999)", quadCycles);
    CHECK(quadBlend == 0, "vulkan textured polygon must not increment textureBlendPixels (got %u)", quadBlend);
    pumpIdle();

    //Semi-transparent textured rectangle (0x66): DOES increment textureBlendPixels.
    const u32 rectCyclesBefore = gpu.renderer.textureCycles;
    const u32 rectBlendBefore = gpu.renderer.textureBlendPixels;
    gpu.writeGP0(0x66000000u | colorWord(0x80, 0x80, 0x80));
    gpu.writeGP0(xyWord(30, 30));
    gpu.writeGP0(texWord(0, 0, 0, 400));
    gpu.writeGP0(u32(32) | (u32(16) << 16));
    gpu.finishPendingRender();
    const u32 rectCycles = gpu.renderer.textureCycles - rectCyclesBefore;
    const u32 rectBlend = gpu.renderer.textureBlendPixels - rectBlendBefore;
    CHECK(rectCycles > 0 && rectCycles < 1000,
      "vulkan 4bpp textured rect textureCycles calibrated (got %u)", rectCycles);
    CHECK(rectBlend > 0 && rectBlend <= 512,
      "vulkan semi-transparent textured rect increments textureBlendPixels (got %u)", rectBlend);
    pumpIdle();

    //CLUT timing-tag lifecycle parity with Software (renderer.cpp loadCLUTCache/invalidateCache):
    //clipped/degenerate and invalid-draw-area textured draws still update/charge the CLUT tags, and
    //cache invalidation paths (0x103, VRAM host writes) reset them.
    const u32 clut4Cycles = (u32)(16.0 * (53'693'175.0 / 33'868'800.0));
    const u32 clut8Cycles = (u32)(256.0 * (53'693'175.0 / 33'868'800.0));
    setDrawArea(0, 0, 10, 10);
    setDrawMode(0, 0, false);
    auto clippedRectCycles = [&](u32 paletteY, u32 depth) -> u32 {
      setDrawMode(0, depth, false);
      const u32 before = gpu.renderer.textureCycles;
      gpu.writeGP0(0x64000000u | colorWord(0x80, 0x80, 0x80));
      gpu.writeGP0(xyWord(200, 200));
      gpu.writeGP0(texWord(0, 0, 0, paletteY));
      gpu.writeGP0(u32(8) | (u32(8) << 16));
      gpu.finishPendingRender();
      pumpIdle();
      return gpu.renderer.textureCycles - before;
    };
    //Fully clipped 4bpp rect: charges one 16-entry CLUT load, then reuses the tag.
    const u32 clipped4 = clippedRectCycles(401, 0);
    CHECK(clipped4 == clut4Cycles,
      "vulkan clipped 4bpp textured rect charges CLUT load (got %u expected %u)", clipped4, clut4Cycles);
    const u32 clipped4Reuse = clippedRectCycles(401, 0);
    CHECK(clipped4Reuse == 0,
      "vulkan clipped textured rect updates CLUT tag (second draw got %u)", clipped4Reuse);
    //Degenerate (collinear) textured triangle still updates the CLUT tag like Software.
    {
      setDrawMode(0, 0, false);
      const u32 before = gpu.renderer.textureCycles;
      gpu.writeGP0(0x24000000u | colorWord(0x80, 0x80, 0x80));
      gpu.writeGP0(xyWord(20, 20));
      gpu.writeGP0(texWord(0, 0, 0, 403));
      gpu.writeGP0(xyWord(30, 30));
      gpu.writeGP0(texWord(0, 1, 0, 0));
      gpu.writeGP0(xyWord(40, 40));
      gpu.writeGP0(texWord(0, 2, 0, 0));
      gpu.finishPendingRender();
      pumpIdle();
      const u32 degenerate = gpu.renderer.textureCycles - before;
      CHECK(degenerate == clut4Cycles,
        "vulkan degenerate textured triangle charges CLUT load (got %u expected %u)", degenerate,
        clut4Cycles);
      const u32 afterDegenerate = clippedRectCycles(403, 0);
      CHECK(afterDegenerate == 0,
        "vulkan degenerate textured triangle updates CLUT tag (got %u)", afterDegenerate);
    }
    //Invalid drawing area early-out still accounts Software's loadCLUTCache().
    {
      setDrawArea(100, 100, 50, 50);
      const u32 cycles = clippedRectCycles(404, 0);
      CHECK(cycles == clut4Cycles,
        "vulkan invalid-draw-area textured rect charges CLUT load (got %u expected %u)", cycles, clut4Cycles);
      setDrawArea(0, 0, 10, 10);
    }
    //8bpp miss loads 256 entries and sets both tags; a following 4bpp draw with the same tag hits.
    const u32 clipped8 = clippedRectCycles(405, 1);
    CHECK(clipped8 == clut8Cycles,
      "vulkan clipped 8bpp textured rect charges 256-entry CLUT load (got %u expected %u)", clipped8,
      clut8Cycles);
    const u32 after8bpp = clippedRectCycles(405, 0);
    CHECK(after8bpp == 0,
      "vulkan 8bpp CLUT load sets tag4 for following 4bpp draw (got %u)", after8bpp);
    //0x103 (clear cache) resets timing CLUT tags.
    gpu.writeGP0(0x01000000u);
    pumpIdle();
    const u32 afterClear = clippedRectCycles(405, 0);
    CHECK(afterClear == clut4Cycles,
      "vulkan 0x103 cache invalidation resets timing CLUT tags (got %u expected %u)", afterClear,
      clut4Cycles);
    //Host VRAM modification invalidation (vramHostModifiedRect via upload) resets timing CLUT tags.
    upload(0, 401, 2, 1, std::vector<u16>{0, 0});
    const u32 afterUpload = clippedRectCycles(405, 0);
    CHECK(afterUpload == clut4Cycles,
      "vulkan VRAM upload invalidation resets timing CLUT tags (got %u expected %u)", afterUpload,
      clut4Cycles);
    setDrawArea(0, 0, 1023, 511);
    pumpIdle();
  };

  if(useVulkan && !benchOnly) {
    testVulkanTexturedTimingCalibration();
    testVulkanPerDrawTimingNoWait();
    testVulkanFeatureParity();
    testVulkanHardwareParitySuite();
    testVulkanCopySourceWraparound();
    testVulkanHiResTemporalRenderToTexture();
    testVulkanHiResExactResolve();
    testVulkanHiResSingleTargetCounts();
    testVulkanHiResFilterStateRegression();
    testVulkanHiResSingleTargetFuzz();
    testVulkanScanoutParity();
    testVulkanSaveStateCrossLoad();
    testVulkanRunAheadFallback();
    testVulkanSynchronizeWaitsFlush();
    testVulkanRecordFailureRollback();
    testVulkanHiResCanonicalExactness();
    testVulkanHiResCrispEdges();
    testVulkanHiResUploadOverlayFillCopy();
    testVulkanHiResTexturedSemiMask();
    testVulkanHiRes24bppAndLiveSwitch();
    testVulkanHiResR2Regressions();
    testVulkanPresentAspect1x();
    testVulkanPresent1xBitExact();
    testVulkanPresentHiResFiltered();
    testVulkanPresentHiResBorderClamp();
    testVulkanRowUploadTargeted();
    testVulkanBatchedAlphaRect();
    testVulkanHazardBarriersAndUnifiedPass();
    testVulkanBoundedDrawRenderArea();
    testVulkanPartialTextureHazardResolve();
    testVulkanPartialStencilDirtySync();
    testVulkanFillAndCopySingleBatch();
    testVulkanFillRectNoReadback();
    testVulkanFillRestrictedPartialAndCancel();
    testVulkanFillAfterUploadDisjointRows();
    testVulkanSwapchainPolicy();
    testVulkanScanoutSingleSyncPerFrame();
    testVulkanRunAheadSerializeNoop();
    testVulkanFilterDefaultAndCanonicalInvariance();
    testVulkanBilinearTextureTypesAndPresent();
    testVulkanFilterTransparencyAndSTP();
    testVulkanFilterBoundsAnd3DOnly();
    testVulkanFilterSemiModesAndModulation();
    testVulkanFilterRectBilinearMagnification();
    testVulkanFilterPartialUploadPreservesFiltered();
    testVulkanAnisotropicFiltering();
    testVulkanFilterLiveSwitching();
    testVulkanFilterPassthroughAndSpecialization();
    testVulkanDeviceLostFallback();
  }

  }
  gpu.unload();
  root.reset();

  //Forced start-up check failure fallback is checked with a fresh load (Vulkan-mode runs), then state restored.
  if(useVulkan && !benchOnly) {
    testVulkanNoDualSrcBlendFallback();
    testVulkanFilterNoDualSrcSTP();
    testVulkanForcedInitFailureFallback();
    testVulkanPipelineCacheRoundTrip();
    ares::PlayStation::option("Renderer", "Vulkan");
    ares::PlayStation::option("Renderer Check", "Pass");
  }

  const char* benchSetting = std::getenv("PHOBOS_PS1_GPU_BENCH");
  if(benchSetting && benchSetting[0] && benchSetting[0] != '0') {
    //re-load a clean GPU instance for the host benchmark (the checks above already unloaded it)
    ares::PlayStation::random.entropy(ares::Random::Entropy::None);
    root = std::make_shared<ares::Core::Object>("ps1-gpu-bench");
    gpu.load(root);
    if(gpu.screen) gpu.screen->quit();
    runHostBenchmark();
    gpu.unload();
    root.reset();
  }

  std::printf("ps1-gpu: %u checks, %u failed\n", checks, failures);
  return failures ? 1 : 0;
}
