#pragma once

#include <bit>
#include <cstring>
#include <span>

//serializer: a class designed to save and restore the state of classes.
//
//benefits:
//- data() will be portable in size (it is not necessary to specify type sizes.)
//- data() will be portable in endianness (always stored internally as little-endian.)
//- one serialize function can both save and restore class states.
//
//caveats:
//- only plain-old-data can be stored. complex classes must provide serialize(serializer&);
//- floating-point usage is not portable across different implementations

#include <nall/platform.hpp>
#include <nall/array.hpp>
#include <nall/memory.hpp>
#include <nall/bit.hpp>
#include <nall/range.hpp>
#include <nall/stdint.hpp>
#include <nall/traits.hpp>
#include <nall/utility.hpp>

namespace nall {

struct serializer;

template<typename T>
struct has_serialize {
  template<typename C> static auto test(decltype(std::declval<C>().serialize(std::declval<serializer&>()))*) -> char;
  template<typename C> static auto test(...) -> long;
  static constexpr bool value = sizeof(test<T>(0)) == sizeof(char);
};
template<typename T> constexpr bool has_serialize_v = has_serialize<T>::value;

struct serializer {
  explicit operator bool() const {
    return _size;
  }

  auto reading() const -> bool {
    return _mode == 0;
  }

  auto writing() const -> bool {
    return _mode == 1;
  }

  auto setReading() -> void {
    _mode = 0;
    _size = 0;
    _source = nullptr;
    _sourceSize = 0;
  }

  // Zero-copy reading from another serializer's buffer (the run-ahead state snapshot): the buffer stays
  // owned by the writer serializer and must outlive the reads.
  auto setReadingFrom(const u8* data, u32 size) -> void {
    _mode = 0;
    _size = 0;
    _source = data;
    _sourceSize = size;
  }

  auto setWriting() -> void {
    _mode = 1;
    _size = 0;
    _source = nullptr;
    _sourceSize = 0;
  }

  auto data() const -> const u8* {
    return _data;
  }

  auto size() const -> u32 {
    return _size;
  }

  auto capacity() const -> u32 {
    return _source ? _sourceSize : _capacity;
  }

  auto reserve(u32 size) -> void {
    if(size > _capacity) {
      auto data = new u8[bit::round(size)]();
      memory::copy(data, _data, _capacity);
      delete[] _data;
      _data = data;
      _capacity = bit::round(size);
    }
  }

  template<typename T> auto operator()(T& value) -> serializer& {
    static_assert(has_serialize_v<T> || is_integral_v<T> || is_floating_point_v<T> || std::is_enum_v<T>);
    if constexpr(has_serialize_v<T>) {
      value.serialize(*this);
    } else if constexpr(is_integral_v<T>) {
      integer(value);
    } else if constexpr(is_floating_point_v<T>) {
      real(value);
    } else if constexpr(std::is_enum_v<T>) {
      auto tmp = (std::underlying_type_t<T>)value;
      integer(tmp);
      value = (T)tmp;
    }

    return *this;
  }

  template<typename T, s32 N> auto operator()(T (&array)[N]) -> serializer& {
    if constexpr(is_bulk_integral_v<T>) {
      if((u64)N * sizeof(T) <= ~u32(0)) return rawBytes(array, (u64)N * sizeof(T), sizeof(T));
    }
    for(auto& value : array) operator()(value);
    return *this;
  }

  template<typename T> auto operator()(std::span<T> array) -> serializer& {
    if constexpr(is_bulk_integral_v<T>) {
      if((u64)array.size() * sizeof(T) <= ~u32(0)) return rawBytes(array.data(), (u64)array.size() * sizeof(T), sizeof(T));
    }
    for(auto& value : array) operator()(value);
    return *this;
  }

  auto operator=(const serializer& s) -> serializer& {
    if(this == &s) return *this;
    if(_data) delete[] _data;

    _mode = s._mode;
    _data = new u8[s._capacity];
    _size = s._size;
    _capacity = s._capacity;
    _source = nullptr;
    _sourceSize = 0;

    memory::copy(_data, s._data, s._capacity);
    return *this;
  }

  auto operator=(serializer&& s) -> serializer& {
    if(this == &s) return *this;
    if(_data) delete[] _data;

    _mode = s._mode;
    _data = s._data;
    _size = s._size;
    _capacity = s._capacity;
    _source = nullptr;
    _sourceSize = 0;

    s._data = nullptr;
    return *this;
  }

  serializer(const serializer& s) { operator=(s); }
  serializer(serializer&& s) { operator=(std::move(s)); }

  serializer() {
    setWriting();
    _data = new u8[1024 * 1024]();
    _size = 0;
    _capacity = 1024 * 1024;
  }

  serializer(const u8* data, u32 capacity) {
    setReading();
    _data = new u8[capacity]();
    _size = 0;
    _capacity = capacity;
    if(capacity) memory::copy(_data, data, capacity);
  }

  ~serializer() {
    if(_data) delete[] _data;
  }

private:
  template<typename T>
  static constexpr bool is_bulk_integral_v =
    std::endian::native == std::endian::little
    && std::is_integral_v<T>
    && !std::is_const_v<T>
    && !std::is_volatile_v<T>
    && !std::is_same_v<T, bool>
    && !has_serialize_v<T>;

  auto rawBytes(void* values, u64 byteCount, u32 elemSize) -> serializer& {
    if(byteCount == 0) return *this;
    u32 size = (u32)byteCount;
    if(writing()) {
      reserve(_size + size);
      std::memcpy(_data + _size, values, size);
      _size += size;
    } else if(reading()) {
      const u8* src = _source ? _source : _data;
      u32 srcSize = _source ? _sourceSize : (_data ? _capacity : 0);
      if((u64)_size + size <= srcSize) {
        std::memcpy(values, src + _size, size);
      } else {
        // Match integer()'s per-element truncation contract: any element straddling or past
        // srcSize is zeroed in full rather than keeping a partial low-byte prefix.
        u32 avail = (_size < srcSize && srcSize - _size < size) ? (srcSize - _size) : 0;
        u32 wholeBytes = (avail / elemSize) * elemSize;
        if(wholeBytes) std::memcpy(values, src + _size, wholeBytes);
        std::memset((u8*)values + wholeBytes, 0, size - wholeBytes);
      }
      _size += size;
    }
    return *this;
  }

  template<typename T> auto integer(T& value) -> serializer& {
    enum : u32 { size = std::is_same<bool, T>::value ? 1 : sizeof(T) };
    if(writing()) {
      reserve(_size + size);
      for(u32 n : range(size)) _data[_size++] = value >> (n << 3);
    } else if(reading()) {
      value = 0;
      const u8* src = _source ? _source : _data;
      u32 srcSize = _source ? _sourceSize : (_data ? _capacity : 0);
      if((u64)_size + size <= srcSize) {
        for(u32 n : range(size)) value |= (T)src[_size++] << (n << 3);
      } else {
        _size += size;  //truncated input: leave the field zeroed
      }
    }
    return *this;
  }

  template<typename T> auto real(T& value) -> serializer& {
    enum : u32 { size = sizeof(T) };
    //this is rather dangerous, and not cross-platform safe;
    //but there is no standardized way to export floating point values
    auto p = (u8*)&value;
    if(writing()) {
      reserve(_size + size);
      for(u32 n : range(size)) _data[_size++] = p[n];
    } else if(reading()) {
      const u8* src = _source ? _source : _data;
      u32 srcSize = _source ? _sourceSize : (_data ? _capacity : 0);
      if((u64)_size + size <= srcSize) {
        for(u32 n : range(size)) p[n] = src[_size++];
      } else {
        _size += size;  //truncated input: leave the field zeroed
        for(u32 n : range(size)) p[n] = 0;
      }
    }
    return *this;
  }

  bool _mode = 0;
  u8* _data = nullptr;
  const u8* _source = nullptr;
  u32 _size = 0;
  u32 _capacity = 0;
  u32 _sourceSize = 0;
};

}
