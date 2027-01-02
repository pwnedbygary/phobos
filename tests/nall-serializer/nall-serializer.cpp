// tests/nall-serializer: nall::serializer bounds-checked reads for owned
// (serializer(data, capacity)) and borrowed (setReadingFrom) readers:
// scalar round-trips, fixed arrays, spans, exact-boundary, straddling
// mid-element truncation, completely past-end reads, capacity parity,
// zero-length buffers and moved-from safety.
#include <nall/serializer.hpp>

#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

namespace {

int checks = 0;
int failures = 0;

auto check(bool passed, const char* what, int line) -> void {
  checks++;
  if(passed) return;
  failures++;
  std::printf("nall-serializer.cpp:%d: %s\n", line, what);
}

#define CHECK(condition) check((condition), #condition, __LINE__)

enum class TestEnum : uint8_t { First = 1, Second = 42, Third = 200 };

auto snapshot(nall::serializer& writer) -> std::vector<uint8_t> {
  return std::vector<uint8_t>(writer.data(), writer.data() + writer.size());
}

auto writeScalars(nall::serializer& s) -> void {
  uint8_t a = 0xAB;
  uint16_t b = 0xCDEF;
  uint32_t c = 0x12345678u;
  uint64_t d = 0x1122334455667788ull;
  int32_t e = -123456;
  bool f = true;
  float g = 3.25f;
  double h = -1234.5;
  TestEnum i = TestEnum::Second;
  s(a); s(b); s(c); s(d); s(e); s(f); s(g); s(h); s(i);
}

auto readScalars(nall::serializer& s, uint8_t& a, uint16_t& b, uint32_t& c, uint64_t& d,
                 int32_t& e, bool& f, float& g, double& h, TestEnum& i) -> void {
  s(a); s(b); s(c); s(d); s(e); s(f); s(g); s(h); s(i);
}

auto scalarRoundTrips() -> void {
  nall::serializer writer;
  writeScalars(writer);
  const auto bytes = snapshot(writer);

  // Borrowed reader.
  {
    nall::serializer reader;
    reader.setReadingFrom(bytes.data(), static_cast<uint32_t>(bytes.size()));
    uint8_t a = 0; uint16_t b = 0; uint32_t c = 0; uint64_t d = 0;
    int32_t e = 0; bool f = false; float g = 0.0f; double h = 0.0; TestEnum i = TestEnum::First;
    readScalars(reader, a, b, c, d, e, f, g, h, i);
    CHECK(a == 0xAB);
    CHECK(b == 0xCDEF);
    CHECK(c == 0x12345678u);
    CHECK(d == 0x1122334455667788ull);
    CHECK(e == -123456);
    CHECK(f == true);
    CHECK(g == 3.25f);
    CHECK(h == -1234.5);
    CHECK(i == TestEnum::Second);
    CHECK(reader.size() == bytes.size());
  }
  // Owned reader.
  {
    nall::serializer reader(bytes.data(), static_cast<uint32_t>(bytes.size()));
    uint8_t a = 0; uint16_t b = 0; uint32_t c = 0; uint64_t d = 0;
    int32_t e = 0; bool f = false; float g = 0.0f; double h = 0.0; TestEnum i = TestEnum::First;
    readScalars(reader, a, b, c, d, e, f, g, h, i);
    CHECK(a == 0xAB);
    CHECK(b == 0xCDEF);
    CHECK(c == 0x12345678u);
    CHECK(d == 0x1122334455667788ull);
    CHECK(e == -123456);
    CHECK(f == true);
    CHECK(g == 3.25f);
    CHECK(h == -1234.5);
    CHECK(i == TestEnum::Second);
    CHECK(reader.size() == bytes.size());
  }
}

auto arrayRoundTrips() -> void {
  nall::serializer writer;
  uint32_t u32Arr[2] = {0x11111111u, 0x22222222u};
  uint8_t u8Arr[7] = {1, 2, 3, 4, 5, 6, 7};
  uint16_t u16Arr[5] = {0x1001, 0x2002, 0x3003, 0x4004, 0x5005};
  writer(u32Arr); writer(u8Arr); writer(u16Arr);
  const auto bytes = snapshot(writer);

  for(int mode = 0; mode < 2; mode++) {
    nall::serializer reader;
    if(mode == 0) reader.setReadingFrom(bytes.data(), static_cast<uint32_t>(bytes.size()));
    else reader = nall::serializer(bytes.data(), static_cast<uint32_t>(bytes.size()));
    uint32_t got32[2] = {0, 0};
    uint8_t got8[7] = {};
    uint16_t got16[5] = {};
    reader(got32); reader(got8); reader(got16);
    CHECK(got32[0] == 0x11111111u && got32[1] == 0x22222222u);
    CHECK(got8[0] == 1 && got8[1] == 2 && got8[2] == 3 && got8[3] == 4 &&
          got8[4] == 5 && got8[5] == 6 && got8[6] == 7);
    CHECK(got16[0] == 0x1001 && got16[1] == 0x2002 && got16[2] == 0x3003 &&
          got16[3] == 0x4004 && got16[4] == 0x5005);
    CHECK(reader.size() == bytes.size());
  }
}

auto spanRoundTrips() -> void {
  nall::serializer writer;
  uint8_t u8Backing[4] = {9, 8, 7, 6};
  uint32_t u32Backing[3] = {0xAAAAAAA0u, 0xBBBBBBB0u, 0xCCCCCCC0u};
  writer(std::span<uint8_t>{u8Backing, 4});
  writer(std::span<uint32_t>{u32Backing, 3});
  const auto bytes = snapshot(writer);

  for(int mode = 0; mode < 2; mode++) {
    nall::serializer reader;
    if(mode == 0) reader.setReadingFrom(bytes.data(), static_cast<uint32_t>(bytes.size()));
    else reader = nall::serializer(bytes.data(), static_cast<uint32_t>(bytes.size()));
    uint8_t got8[4] = {};
    uint32_t got32[3] = {};
    reader(std::span<uint8_t>{got8, 4});
    reader(std::span<uint32_t>{got32, 3});
    CHECK(got8[0] == 9 && got8[1] == 8 && got8[2] == 7 && got8[3] == 6);
    CHECK(got32[0] == 0xAAAAAAA0u && got32[1] == 0xBBBBBBB0u && got32[2] == 0xCCCCCCC0u);
    CHECK(reader.size() == bytes.size());
  }
}

auto exactBoundary() -> void {
  // A u32 array (8 bytes) read from a buffer of exactly 8 bytes.
  nall::serializer writer;
  uint32_t arr[2] = {0xDEADBEEFu, 0xCAFEBABEu};
  writer(arr);
  const auto bytes = snapshot(writer);
  CHECK(bytes.size() == 8);
  for(int mode = 0; mode < 2; mode++) {
    nall::serializer reader;
    if(mode == 0) reader.setReadingFrom(bytes.data(), 8);
    else reader = nall::serializer(bytes.data(), 8);
    uint32_t got[2] = {0, 0};
    reader(got);
    CHECK(got[0] == 0xDEADBEEFu && got[1] == 0xCAFEBABEu);
    CHECK(reader.size() == 8);
  }
  // A scalar read ending exactly at the end.
  nall::serializer w2;
  uint32_t v = 0x12345678u;
  w2(v);
  const auto b2 = snapshot(w2);
  nall::serializer r2(b2.data(), static_cast<uint32_t>(b2.size()));
  uint32_t got = 0;
  r2(got);
  CHECK(got == 0x12345678u);
  CHECK(r2.size() == 4);
}

auto straddlingTruncation() -> void {
  // u16[5] with only 5 bytes available: first two elements intact,
  // the straddling third and the rest zeroed (whole-element).
  {
    nall::serializer writer;
    uint16_t arr[5] = {0x1111, 0x2222, 0x3333, 0x4444, 0x5555};
    writer(arr);
    const auto bytes = snapshot(writer);
    for(int mode = 0; mode < 2; mode++) {
      nall::serializer reader;
      if(mode == 0) reader.setReadingFrom(bytes.data(), 5);
      else reader = nall::serializer(bytes.data(), 5);
      uint16_t got[5] = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
      reader(got);
      CHECK(got[0] == 0x1111 && got[1] == 0x2222);
      CHECK(got[2] == 0 && got[3] == 0 && got[4] == 0);
      CHECK(reader.size() == 10);
    }
  }
  // u32[2] with only 5 bytes: first element intact, second zeroed.
  {
    nall::serializer writer;
    uint32_t arr[2] = {0x11111111u, 0x22222222u};
    writer(arr);
    const auto bytes = snapshot(writer);
    for(int mode = 0; mode < 2; mode++) {
      nall::serializer reader;
      if(mode == 0) reader.setReadingFrom(bytes.data(), 5);
      else reader = nall::serializer(bytes.data(), 5);
      uint32_t got[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
      reader(got);
      CHECK(got[0] == 0x11111111u && got[1] == 0);
      CHECK(reader.size() == 8);
    }
  }
  // u8[7] with only 3 bytes: first three intact, rest zeroed.
  {
    nall::serializer writer;
    uint8_t arr[7] = {11, 22, 33, 44, 55, 66, 77};
    writer(arr);
    const auto bytes = snapshot(writer);
    for(int mode = 0; mode < 2; mode++) {
      nall::serializer reader;
      if(mode == 0) reader.setReadingFrom(bytes.data(), 3);
      else reader = nall::serializer(bytes.data(), 3);
      uint8_t got[7] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
      reader(got);
      CHECK(got[0] == 11 && got[1] == 22 && got[2] == 33);
      CHECK(got[3] == 0 && got[4] == 0 && got[5] == 0 && got[6] == 0);
      CHECK(reader.size() == 7);
    }
  }
  // Scalar u32 straddling (2 bytes of 4): zeroed, size advanced.
  {
    nall::serializer writer;
    uint32_t v = 0x12345678u;
    writer(v);
    const auto bytes = snapshot(writer);
    for(int mode = 0; mode < 2; mode++) {
      nall::serializer reader;
      if(mode == 0) reader.setReadingFrom(bytes.data(), 2);
      else reader = nall::serializer(bytes.data(), 2);
      uint32_t got = 0xFFFFFFFFu;
      reader(got);
      CHECK(got == 0);
      CHECK(reader.size() == 4);
    }
  }
  // f32 straddling (2 bytes of 4): zeroed, size advanced.
  {
    nall::serializer writer;
    float v = 2.5f;
    writer(v);
    const auto bytes = snapshot(writer);
    for(int mode = 0; mode < 2; mode++) {
      nall::serializer reader;
      if(mode == 0) reader.setReadingFrom(bytes.data(), 2);
      else reader = nall::serializer(bytes.data(), 2);
      float got = 9.0f;
      reader(got);
      CHECK(got == 0.0f);
      CHECK(reader.size() == 4);
    }
  }
}

auto pastEnd() -> void {
  // After consuming a 4-byte buffer, further scalar and array reads
  // zero the output and advance _size, on both reader modes.
  nall::serializer writer;
  uint32_t v = 0x12345678u;
  writer(v);
  const auto bytes = snapshot(writer);
  for(int mode = 0; mode < 2; mode++) {
    nall::serializer reader;
    if(mode == 0) reader.setReadingFrom(bytes.data(), static_cast<uint32_t>(bytes.size()));
    else reader = nall::serializer(bytes.data(), static_cast<uint32_t>(bytes.size()));
    uint32_t first = 0;
    reader(first);
    CHECK(first == 0x12345678u);
    CHECK(reader.size() == 4);
    uint32_t past = 0xFFFFFFFFu;
    reader(past);
    CHECK(past == 0);
    CHECK(reader.size() == 8);
    uint32_t pastAgain = 0xFFFFFFFFu;
    reader(pastAgain);
    CHECK(pastAgain == 0);
    CHECK(reader.size() == 12);
    uint32_t arr[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
    reader(arr);
    CHECK(arr[0] == 0 && arr[1] == 0);
    CHECK(reader.size() == 20);
  }
  // Past-end float read.
  nall::serializer w2;
  double d = 1.5;
  w2(d);
  const auto b2 = snapshot(w2);
  nall::serializer r2(b2.data(), static_cast<uint32_t>(b2.size()));
  double gotD = 0.0;
  r2(gotD);
  CHECK(gotD == 1.5);
  double pastD = 7.25;
  r2(pastD);
  CHECK(pastD == 0.0);
  CHECK(r2.size() == 16);
}

auto capacityParity() -> void {
  nall::serializer writer;
  writeScalars(writer);
  const auto bytes = snapshot(writer);
  // Borrowed: capacity reports the given size, not the writer's _capacity.
  {
    nall::serializer reader;
    reader.setReadingFrom(bytes.data(), static_cast<uint32_t>(bytes.size()));
    CHECK(reader.capacity() == bytes.size());
    CHECK(reader.capacity() != writer.capacity());
  }
  // Owned: capacity reports the given capacity.
  {
    nall::serializer reader(bytes.data(), static_cast<uint32_t>(bytes.size()));
    CHECK(reader.capacity() == bytes.size());
  }
  // Borrowed with a non-zero size smaller than the buffer.
  {
    nall::serializer reader;
    reader.setReadingFrom(bytes.data(), 4);
    CHECK(reader.capacity() == 4);
  }
}

auto zeroLength() -> void {
  // Owned zero-length.
  {
    nall::serializer reader(nullptr, 0);
    CHECK(reader.capacity() == 0);
    uint32_t got = 0xFFFFFFFFu;
    reader(got);
    CHECK(got == 0);
    CHECK(reader.size() == 4);
    uint32_t arr[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
    reader(arr);
    CHECK(arr[0] == 0 && arr[1] == 0);
    CHECK(reader.size() == 12);
  }
  // Borrowed zero-length (non-null pointer, size 0).
  {
    uint8_t dummy = 0;
    nall::serializer reader;
    reader.setReadingFrom(&dummy, 0);
    CHECK(reader.capacity() == 0);
    uint32_t got = 0xFFFFFFFFu;
    reader(got);
    CHECK(got == 0);
    CHECK(reader.size() == 4);
    float f = 1.5f;
    reader(f);
    CHECK(f == 0.0f);
    CHECK(reader.size() == 8);
  }
}

auto movedFrom() -> void {
  nall::serializer source;
  writeScalars(source);
  const auto bytes = snapshot(source);
  nall::serializer dest;
  dest = std::move(source);
  CHECK(dest.size() == bytes.size());
  // The moved-from serializer has _data == nullptr; reading from it
  // must zero output and advance _size without dereferencing null.
  source.setReading();
  uint32_t got = 0xFFFFFFFFu;
  source(got);
  CHECK(got == 0);
  CHECK(source.size() == 4);
  uint32_t arr[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
  source(arr);
  CHECK(arr[0] == 0 && arr[1] == 0);
  CHECK(source.size() == 12);
}

}  // namespace

auto main() -> int {
  scalarRoundTrips();
  arrayRoundTrips();
  spanRoundTrips();
  exactBoundary();
  straddlingTruncation();
  pastEnd();
  capacityParity();
  zeroLength();
  movedFrom();
  std::printf("nall-serializer: %d checks, %d failures\n", checks, failures);
  return failures != 0;
}
