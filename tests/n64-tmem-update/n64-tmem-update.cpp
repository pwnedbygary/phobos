// tests/n64-tmem-update: standalone desktop Vulkan differential test for
// tmem_update.comp (native bank) against upstream slangmosh (`spirv_bank[0..7362]`) on GPU and an independent CPU reference.
#include "volk.h"
#include "shaders/tmem_update_native.hpp"
#include "shaders/slangmosh.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <vector>

namespace {

constexpr int32_t kTmemWords = 2048;
constexpr size_t kVramBytes = 256 * 1024;
constexpr size_t kUploadInfosMax = 1000;
constexpr size_t kUploadInfoBytes = 64;

int checks = 0;
int failures = 0;

auto check(bool passed, const char *what, int line) -> void {
  checks++;
  if (passed) return;
  failures++;
  std::printf("n64-tmem-update.cpp:%d: %s\n", line, what);
}

#define CHECK(condition) check((condition), #condition, __LINE__)

// UploadInfo matching tmem_update.comp's std140 layout.
struct UploadInfo {
  int32_t width, height;
  float min_t_mod, max_t_mod;
  int32_t vram_addr;
  int32_t vram_width;
  int32_t vram_size;
  int32_t vram_effective_width;
  int32_t tmem_offset;
  int32_t tmem_stride_words;
  int32_t tmem_size;
  int32_t tmem_fmt;
  int32_t mode;
  float inv_tmem_stride_words;
  int32_t dxt;
  int32_t padding;
};
static_assert(sizeof(UploadInfo) == 64, "UploadInfo must be 64 bytes");

auto effective_width_for(int32_t width, int32_t vram_size, int32_t mode) -> int32_t {
  switch (vram_size) {
    case 1: return (width + 7) & ~7;
    case 2: return mode == 1 ? width : (width + 3) & ~3;
    case 3: return (width + 1) & ~1;
    default: return 0;
  }
}

auto make_upload(int32_t width, int32_t height, int32_t vram_addr,
                 int32_t vram_width, int32_t vram_size, int32_t tmem_offset,
                 int32_t tmem_stride_words, int32_t tmem_size, int32_t tmem_fmt,
                 int32_t mode, int32_t dxt, bool block_stride) -> UploadInfo {
  UploadInfo info{};
  info.width = width;
  info.height = height;
  info.min_t_mod = block_stride ? 1.0f / 16.0f : 0.0f;
  info.max_t_mod = block_stride ? 1.0f / 16.0f : 0.0f;
  info.vram_addr = vram_addr;
  info.vram_width = vram_width;
  info.vram_size = vram_size;
  info.vram_effective_width = effective_width_for(width, vram_size, mode);
  info.tmem_offset = tmem_offset;
  info.tmem_stride_words = tmem_stride_words;
  info.tmem_size = tmem_size;
  info.tmem_fmt = tmem_fmt;
  info.mode = mode;
  info.inv_tmem_stride_words = tmem_stride_words > 0 ? 1.0f / float(tmem_stride_words) : 0.0f;
  info.dxt = dxt;
  info.padding = 0;
  return info;
}

auto tile_upload(int32_t width, int32_t height, int32_t vram_addr, int32_t vram_size,
                 int32_t tmem_offset, int32_t tmem_stride_words, int32_t tmem_size,
                 int32_t tmem_fmt) -> UploadInfo {
  return make_upload(width, height, vram_addr, 64, vram_size, tmem_offset,
                     tmem_stride_words, tmem_size, tmem_fmt, 0, 0, false);
}

auto block_upload(int32_t width, int32_t vram_addr, int32_t vram_size, int32_t tmem_offset,
                  int32_t tmem_stride_words, int32_t tmem_size, int32_t tmem_fmt) -> UploadInfo {
  const int32_t eff = effective_width_for(width, vram_size, 2);
  return make_upload(width, 1, vram_addr, eff, vram_size, tmem_offset, tmem_stride_words,
                     tmem_size, tmem_fmt, 2, 32768, tmem_stride_words > 0);
}

auto lut_upload(int32_t width, int32_t vram_addr, int32_t tmem_offset) -> UploadInfo {
  return make_upload(width, 1, vram_addr, width, 2, tmem_offset, 0, 2, 0, 1, 0, false);
}

auto deterministic_vram() -> std::vector<uint8_t> {
  std::vector<uint8_t> vram(kVramBytes);
  uint32_t state = 0x12345u;
  for (size_t i = 0; i < vram.size(); i++) {
    state = state * 1664525u + 1013904223u;
    vram[i] = uint8_t((state >> 16) & 0xffu);
  }
  return vram;
}

auto deterministic_tmem() -> std::vector<uint16_t> {
  std::vector<uint16_t> tmem(kTmemWords);
  for (int32_t i = 0; i < kTmemWords; i++) {
    tmem[i] = uint16_t((uint32_t(i) * 0x9e37u + 0x1234u) & 0xffffu);
  }
  return tmem;
}

auto vram16_word(const uint8_t *vram, int32_t index) -> uint16_t {
  return uint16_t(uint32_t(vram[index * 2]) | (uint32_t(vram[index * 2 + 1]) << 8));
}

auto vram32_word(const uint8_t *vram, int32_t index) -> uint32_t {
  return uint32_t(vram[index * 4]) | (uint32_t(vram[index * 4 + 1]) << 8) |
         (uint32_t(vram[index * 4 + 2]) << 16) | (uint32_t(vram[index * 4 + 3]) << 24);
}

struct ReferenceState {
  uint32_t current = 0;
  bool dirty = false;
};

auto compute_upload_t(int32_t offset, float inv_stride) -> int32_t {
  return int32_t((float(offset) + 0.5f) * inv_stride);
}

auto update_tmem_32(ReferenceState &state, const UploadInfo &info, int32_t tmem16_index,
                    bool upper_tmem, bool yuv, const uint8_t *vram) -> void {
  const int32_t tmem16_offset = (info.tmem_offset & 0x7ff) >> 1;
  const int32_t tmem16_stride = info.tmem_stride_words;
  int32_t pixel_offset = (tmem16_index - tmem16_offset) & 0x3ff;
  int32_t upload_x = 0;
  int32_t upload_y = 0;
  int32_t upload_x_xor = 0;

  if (info.mode == 2) {
    const int32_t word_offset = pixel_offset >> 1;
    if (info.tmem_stride_words == 0) {
      const int32_t first_candidate = word_offset & ~1;
      const int32_t second_candidate = first_candidate + 1;
      const int32_t first_t = (first_candidate * info.dxt) >> 16;
      const int32_t second_t = (second_candidate * info.dxt) >> 16;
      if (first_t != second_t) {
        const int32_t first_write = first_candidate ^ (first_t & 1);
        const int32_t second_write = second_candidate ^ (second_t & 1);
        if (second_write == word_offset) {
          upload_x_xor = (second_t & 1) << 1;
        } else if (first_write == word_offset) {
          upload_x_xor = (first_t & 1) << 1;
        } else {
          return;
        }
      } else {
        upload_x_xor ^= (first_t & 1) << 1;
      }
    } else {
      int32_t min_t = compute_upload_t(word_offset & ~1, info.min_t_mod);
      int32_t max_t = compute_upload_t(word_offset | 1, info.max_t_mod);
      const int32_t max_word_candidate = (word_offset | 1) - tmem16_stride * min_t;
      const int32_t min_word_candidate = (word_offset & ~1) - tmem16_stride * max_t;
      min_t = std::max(min_t, (min_word_candidate * info.dxt) >> 16);
      max_t = std::min(max_t, (max_word_candidate * info.dxt) >> 16);
      bool found = false;
      for (int32_t t = max_t; t >= min_t; t--) {
        const int32_t cand_first = (word_offset & ~1) - tmem16_stride * t;
        const int32_t cand_second = (word_offset | 1) - tmem16_stride * t;
        const int32_t t_first = (cand_first * info.dxt) >> 16;
        const int32_t t_second = (cand_second * info.dxt) >> 16;
        if (((cand_second + t_second * tmem16_stride) ^ (t_second & 1)) == word_offset) {
          found = true;
          pixel_offset = (cand_second << 1) + (pixel_offset & 1);
          break;
        } else if (((cand_first + t_first * tmem16_stride) ^ (t_first & 1)) == word_offset) {
          found = true;
          pixel_offset = (cand_first << 1) + (pixel_offset & 1);
          break;
        }
      }
      if (!found) return;
    }
    upload_x = pixel_offset;
    upload_y = 0;
  } else if (tmem16_stride == 0) {
    upload_x = pixel_offset;
    upload_y = info.height - 1;
  } else {
    upload_y = compute_upload_t(pixel_offset, info.inv_tmem_stride_words);
    upload_x = pixel_offset - upload_y * tmem16_stride;
    if (upload_y >= info.height) {
      upload_x += tmem16_stride * (upload_y - info.height + 1);
      upload_y = info.height - 1;
    }
  }

  const int32_t last_line_x = upload_x ^ ((upload_y & 1) << 1);
  if (last_line_x >= info.width && upload_y > 0) {
    upload_y--;
    upload_x += tmem16_stride;
  }

  int32_t iteration_offset = 0;
  upload_x ^= ((upload_y & 1) << 1) | upload_x_xor;
  if (info.vram_size == 3 || yuv) {
    iteration_offset = 4 * (upload_x & ~1);
  } else if (info.vram_size == 2) {
    if ((upload_x & 2) != 0) {
      if (upload_y > 0) {
        upload_y--;
        upload_x += tmem16_stride;
        upload_x ^= 2;
      } else {
        return;
      }
    }
    iteration_offset = 2 * (upload_x & ~1);
  } else if (info.vram_size == 1) {
    for (int32_t i = 0; i < 4 && upload_y > 0 && (upload_x & 6) != 0; i++) {
      upload_y--;
      upload_x += tmem16_stride;
      upload_x ^= 2;
    }
    if ((upload_x & 6) != 0) return;
    iteration_offset = upload_x & ~1;
  }

  if (upload_x >= info.width) return;

  const int32_t line_rdram_addr =
      info.vram_addr + ((upload_y * info.vram_width) << (info.vram_size - 1));
  const int32_t rdram_addr = line_rdram_addr + iteration_offset + 4 * (upload_x & 1);
  uint32_t word;
  if ((rdram_addr & 3) == 0) {
    word = vram32_word(vram, rdram_addr >> 2);
  } else {
    word = (uint32_t(vram[rdram_addr ^ 3]) << 24) |
           (uint32_t(vram[(rdram_addr + 1) ^ 3]) << 16) |
           (uint32_t(vram[(rdram_addr + 2) ^ 3]) << 8) | uint32_t(vram[(rdram_addr + 3) ^ 3]);
  }
  if (yuv) {
    if (upper_tmem) {
      const uint32_t y0 = (word >> 16) & 0xffu;
      const uint32_t y1 = word & 0xffu;
      word = (y0 << 8) | y1;
    } else {
      const uint32_t u = (word >> 24) & 0xffu;
      const uint32_t v = (word >> 8) & 0xffu;
      word = (u << 8) | v;
    }
  } else {
    word >>= upper_tmem ? 0u : 16u;
    word &= 0xffffu;
  }
  state.current = word;
  state.dirty = true;
}

auto update_tmem_16(ReferenceState &state, const UploadInfo &info, int32_t tmem16_index,
                    const uint8_t *vram) -> void {
  const int32_t tmem16_offset = (info.tmem_offset & 0xfff) >> 1;
  const int32_t tmem16_stride = info.tmem_stride_words;
  int32_t pixel_offset = (tmem16_index - tmem16_offset) & 0x7ff;
  int32_t upload_x = 0;
  int32_t upload_y = 0;
  int32_t upload_x_xor = 0;

  if (info.mode == 2) {
    const int32_t word_offset = pixel_offset >> 2;
    if (info.tmem_stride_words == 0) {
      upload_x_xor = (((word_offset * info.dxt) >> 16) & 1) << 1;
    } else {
      int32_t min_t = compute_upload_t(word_offset, info.min_t_mod);
      int32_t max_t = compute_upload_t(word_offset, info.max_t_mod);
      const int32_t max_word_candidate = word_offset - tmem16_stride * min_t;
      const int32_t min_word_candidate = word_offset - tmem16_stride * max_t;
      min_t = std::max(min_t, (min_word_candidate * info.dxt) >> 16);
      max_t = std::min(max_t, (max_word_candidate * info.dxt) >> 16);
      bool found = false;
      for (int32_t t = max_t; t >= min_t; t--) {
        const int32_t candidate = word_offset - tmem16_stride * t;
        const int32_t computed_t = (candidate * info.dxt) >> 16;
        if (candidate + computed_t * tmem16_stride == word_offset) {
          found = true;
          upload_x_xor = (computed_t & 1) << 1;
          pixel_offset = (candidate << 2) + (pixel_offset & 3);
        }
      }
      if (!found) return;
    }
    upload_x = pixel_offset;
    upload_y = 0;
  } else if (tmem16_stride == 0) {
    upload_x = pixel_offset;
    upload_y = info.height - 1;
  } else {
    upload_y = compute_upload_t(pixel_offset, info.inv_tmem_stride_words);
    upload_x = pixel_offset - upload_y * tmem16_stride;
    if (upload_y >= info.height) {
      upload_x += tmem16_stride * (upload_y - info.height + 1);
      upload_y = info.height - 1;
    }
  }

  int32_t iteration_offset = 0;
  if (info.tmem_size != info.vram_size) {
    if (info.vram_size - info.tmem_size == 1) {
      iteration_offset = (upload_x & ~3) * 4;
      if ((upload_x & ~3) + 2 < (info.vram_effective_width >> (3 - info.vram_size))) {
        iteration_offset += 8;
      }
    } else if (info.tmem_size == 2 && info.vram_size == 1) {
      if ((upload_x & 4) != 0) {
        if ((tmem16_stride & 4) != 0 && upload_y > 0) {
          upload_y--;
          upload_x += tmem16_stride;
        } else {
          return;
        }
      }
      iteration_offset = upload_x & ~3;
    }
  } else {
    iteration_offset = (upload_x & ~3) * 2;
  }

  if (upload_x >= info.width) return;

  const int32_t line_rdram_addr =
      info.vram_addr + ((upload_y * info.vram_width) << (info.vram_size - 1));
  upload_x ^= ((upload_y & 1) << 1) | upload_x_xor;
  const int32_t rdram_addr = line_rdram_addr + iteration_offset + 2 * (upload_x & 3);
  uint32_t word;
  if ((rdram_addr & 1) == 0) {
    word = vram16_word(vram, (rdram_addr >> 1) ^ 1);
  } else {
    word = (uint32_t(vram[rdram_addr ^ 3]) << 8) | uint32_t(vram[(rdram_addr + 1) ^ 3]);
  }
  state.current = word;
  state.dirty = true;
}

auto update_tmem_lut(ReferenceState &state, const UploadInfo &info, int32_t tmem16_index,
                     const uint8_t *vram) -> void {
  const int32_t tmem16_offset = (info.tmem_offset & 0xfff) >> 1;
  const int32_t pixel_offset = (tmem16_index - tmem16_offset) & 0x7ff;
  int32_t splat = 0;
  if (info.vram_size - info.tmem_size == 2) {
    splat = pixel_offset >> 2;
    splat <<= info.vram_size - 2;
    if (splat >= info.vram_effective_width) return;
  } else if (info.vram_size - info.tmem_size == 1) {
    if ((pixel_offset & 4) == 0) {
      const int32_t shamt = info.tmem_size + (info.vram_size == 2 ? 2 : 0);
      splat = (pixel_offset & ~7) >> shamt;
      if (splat >= info.vram_effective_width) return;
    } else {
      return;
    }
  } else if (info.vram_size == info.tmem_size) {
    if ((pixel_offset & 0xc) == 0) {
      const int32_t shamt = info.tmem_size + (info.vram_size == 2 ? 2 : 0);
      splat = (pixel_offset & ~3) >> shamt;
      if (splat >= info.vram_effective_width) return;
    } else {
      return;
    }
  } else if (info.vram_size - info.tmem_size == -1) {
    if ((pixel_offset & 0x1c) == 0) {
      const int32_t shamt = info.tmem_size;
      splat = (pixel_offset >> shamt) & ~7;
      if (splat >= info.vram_effective_width) return;
    } else {
      return;
    }
  } else {
    int32_t span_iteration = pixel_offset >> 2;
    span_iteration *= 2;
    int32_t span_pixel = span_iteration * 2;
    if (span_pixel + 2 < info.vram_effective_width) span_pixel += 2;
    if (span_pixel >= info.vram_effective_width) return;
    splat = span_pixel;
  }
  int32_t rdram_addr = info.vram_addr + (splat << (info.vram_size - 1));
  rdram_addr += 2 * (rdram_addr & 1) * (pixel_offset & 3);
  uint32_t word;
  if ((rdram_addr & 1) == 0) {
    word = vram16_word(vram, (rdram_addr >> 1) ^ 1);
  } else {
    word = (uint32_t(vram[rdram_addr ^ 3]) << 8) | uint32_t(vram[(rdram_addr + 1) ^ 3]);
  }
  state.current = word;
  state.dirty = true;
}

auto apply_upload(ReferenceState &state, const UploadInfo &info, int32_t tmem16_index,
                  const uint8_t *vram) -> void {
  if (info.mode == 1) {
    update_tmem_lut(state, info, tmem16_index, vram);
  } else {
    const bool yuv = info.tmem_fmt == 1;
    if (info.tmem_size == 3 || yuv) {
      update_tmem_32(state, info, tmem16_index & 0x3ff, tmem16_index >= 0x400, yuv, vram);
    } else {
      update_tmem_16(state, info, tmem16_index, vram);
    }
  }
}

struct ReferenceResult {
  std::vector<uint16_t> final_tmem;
  std::vector<std::vector<uint16_t>> instances;
};

auto run_reference(const std::vector<uint16_t> &initial_tmem,
                   const std::vector<uint8_t> &vram,
                   const std::vector<UploadInfo> &uploads) -> ReferenceResult {
  ReferenceResult result;
  result.final_tmem.assign(kTmemWords, 0);
  result.instances.resize(uploads.size() + 1);
  for (auto &instance : result.instances) instance.assign(kTmemWords, 0);
  for (int32_t x = 0; x < kTmemWords; x++) {
    const int32_t tmem16_index = x ^ 1;
    ReferenceState state;
    state.current = initial_tmem[x];
    state.dirty = false;
    result.instances[0][x] = uint16_t(state.current);
    for (size_t i = 0; i < uploads.size(); i++) {
      apply_upload(state, uploads[i], tmem16_index, vram.data());
      result.instances[i + 1][x] = uint16_t(state.current);
    }
    result.final_tmem[x] = state.dirty ? uint16_t(state.current) : initial_tmem[x];
  }
  return result;
}

auto apply_single_upload_snapshot(const std::vector<uint16_t> &input,
                                  const UploadInfo &info,
                                  const std::vector<uint8_t> &vram) -> std::vector<uint16_t> {
  std::vector<uint16_t> output(kTmemWords);
  for (int32_t x = 0; x < kTmemWords; x++) {
    const int32_t tmem16_index = x ^ 1;
    ReferenceState state;
    state.current = input[x];
    state.dirty = false;
    apply_upload(state, info, tmem16_index, vram.data());
    output[x] = uint16_t(state.current);
  }
  return output;
}

auto arrays_equal(const std::vector<uint16_t> &a, const std::vector<uint16_t> &b) -> bool {
  return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(uint16_t)) == 0;
}

auto count_differences(const std::vector<uint16_t> &a, const std::vector<uint16_t> &b) -> int {
  int count = 0;
  for (size_t i = 0; i < a.size() && i < b.size(); i++) {
    if (a[i] != b[i]) count++;
  }
  return count;
}

auto validate_spirv(const uint32_t *words, size_t count, int32_t &undef_count) -> bool {
  undef_count = 0;
  if (count < 5 || words[0] != 0x07230203u) return false;
  size_t offset = 5;
  while (offset < count) {
    const uint32_t word = words[offset];
    const uint32_t opcode = word & 0xffffu;
    const uint32_t instruction_words = word >> 16;
    if (instruction_words == 0 || offset + instruction_words > count) return false;
    if (opcode == 44u) undef_count++;
    offset += instruction_words;
  }
  return offset == count;
}

struct GpuResult {
  std::vector<uint16_t> final_tmem;
  std::vector<std::vector<uint16_t>> instances;
};

struct HostBuffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  bool coherent = false;
};

auto find_memory_type(const VkPhysicalDeviceMemoryProperties &mem_props, uint32_t type_bits,
                      const std::vector<uint32_t> &priority) -> int32_t {
  for (uint32_t flags : priority) {
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; i++) {
      if ((type_bits & (1u << i)) == 0) continue;
      if ((mem_props.memoryTypes[i].propertyFlags & flags) == flags) return int32_t(i);
    }
  }
  return -1;
}

auto write_host_buffer(VkDevice device, const VkPhysicalDeviceMemoryProperties &mem_props,
                       HostBuffer &host_buffer, VkBufferUsageFlags usage, const void *data) -> bool {
  VkBufferCreateInfo buffer_info{};
  buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  buffer_info.usage = usage;
  buffer_info.size = host_buffer.size;
  if (vkCreateBuffer(device, &buffer_info, nullptr, &host_buffer.buffer) != VK_SUCCESS) return false;
  VkMemoryRequirements requirements{};
  vkGetBufferMemoryRequirements(device, host_buffer.buffer, &requirements);
  const std::vector<uint32_t> priority = {
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
  };
  const int32_t type_index = find_memory_type(mem_props, requirements.memoryTypeBits, priority);
  if (type_index < 0) return false;
  host_buffer.coherent = (mem_props.memoryTypes[type_index].propertyFlags &
                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
  VkMemoryAllocateInfo alloc_info{};
  alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  alloc_info.allocationSize = requirements.size;
  alloc_info.memoryTypeIndex = uint32_t(type_index);
  if (vkAllocateMemory(device, &alloc_info, nullptr, &host_buffer.memory) != VK_SUCCESS) return false;
  if (vkBindBufferMemory(device, host_buffer.buffer, host_buffer.memory, 0) != VK_SUCCESS) return false;
  void *mapped = nullptr;
  if (vkMapMemory(device, host_buffer.memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) return false;
  std::memcpy(mapped, data, size_t(host_buffer.size));
  if (!host_buffer.coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = host_buffer.memory;
    range.offset = 0;
    range.size = VK_WHOLE_SIZE;
    vkFlushMappedMemoryRanges(device, 1, &range);
  }
  vkUnmapMemory(device, host_buffer.memory);
  return true;
}

auto read_host_buffer(VkDevice device, HostBuffer &host_buffer, void *destination) -> bool {
  void *mapped = nullptr;
  if (vkMapMemory(device, host_buffer.memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) return false;
  if (!host_buffer.coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = host_buffer.memory;
    range.offset = 0;
    range.size = VK_WHOLE_SIZE;
    vkInvalidateMappedMemoryRanges(device, 1, &range);
  }
  std::memcpy(destination, mapped, size_t(host_buffer.size));
  vkUnmapMemory(device, host_buffer.memory);
  return true;
}

auto destroy_host_buffer(VkDevice device, HostBuffer &host_buffer) -> void {
  if (host_buffer.memory != VK_NULL_HANDLE) vkFreeMemory(device, host_buffer.memory, nullptr);
  if (host_buffer.buffer != VK_NULL_HANDLE) vkDestroyBuffer(device, host_buffer.buffer, nullptr);
  host_buffer.memory = VK_NULL_HANDLE;
  host_buffer.buffer = VK_NULL_HANDLE;
}

struct Harness {
  VkInstance instance = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  VkPhysicalDeviceMemoryProperties mem_props{};
  int32_t compute_family = -1;
  bool ready = false;

  auto init() -> bool {
    if (volkInitialize() != VK_SUCCESS) return false;
    VkApplicationInfo app_info{};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = nullptr;
    app_info.applicationVersion = 0;
    app_info.pEngineName = nullptr;
    app_info.engineVersion = 0;
    app_info.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo instance_info{};
    instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_info.pApplicationInfo = &app_info;
    instance_info.enabledExtensionCount = 0;
    instance_info.enabledLayerCount = 0;
    instance_info.ppEnabledLayerNames = nullptr;
    instance_info.ppEnabledExtensionNames = nullptr;
    if (vkCreateInstance(&instance_info, nullptr, &instance) != VK_SUCCESS) return false;
    volkLoadInstance(instance);

    uint32_t device_count = 0;
    if (vkEnumeratePhysicalDevices(instance, &device_count, nullptr) != VK_SUCCESS || device_count == 0) {
      return false;
    }
    std::vector<VkPhysicalDevice> devices(device_count);
    if (vkEnumeratePhysicalDevices(instance, &device_count, devices.data()) != VK_SUCCESS) return false;

    VkPhysicalDevice chosen = VK_NULL_HANDLE;
    int32_t compute_family = -1;
    for (VkPhysicalDevice candidate : devices) {
      VkPhysicalDeviceProperties props{};
      vkGetPhysicalDeviceProperties(candidate, &props);
      if (props.apiVersion < VK_API_VERSION_1_1 || props.limits.maxUniformBufferRange < 64000) continue;
      uint32_t family_count = 0;
      vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, nullptr);
      if (family_count == 0) continue;
      std::vector<VkQueueFamilyProperties> families(family_count);
      vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, families.data());
      int32_t family = -1;
      for (uint32_t i = 0; i < family_count; i++) {
        if ((families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0 && families[i].queueCount > 0) {
          family = int32_t(i);
          break;
        }
      }
      if (family < 0) continue;
      VkPhysicalDeviceFeatures2 features2{};
      features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
      VkPhysicalDevice8BitStorageFeatures eight_bit{};
      eight_bit.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES;
      VkPhysicalDevice16BitStorageFeatures sixteen_bit{};
      sixteen_bit.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
      eight_bit.pNext = &sixteen_bit;
      features2.pNext = &eight_bit;
      vkGetPhysicalDeviceFeatures2(candidate, &features2);
      if (eight_bit.storageBuffer8BitAccess != VK_TRUE || sixteen_bit.storageBuffer16BitAccess != VK_TRUE) {
        continue;
      }
      chosen = candidate;
      compute_family = family;
      mem_props = {};
      vkGetPhysicalDeviceMemoryProperties(candidate, &mem_props);
      break;
    }
    if (chosen == VK_NULL_HANDLE) return false;

    uint32_t extension_count = 0;
    vkEnumerateDeviceExtensionProperties(chosen, nullptr, &extension_count, nullptr);
    std::vector<VkExtensionProperties> extensions(extension_count);
    if (extension_count > 0) {
      vkEnumerateDeviceExtensionProperties(chosen, nullptr, &extension_count, extensions.data());
    }
    std::vector<const char *> enabled_extensions;
    for (const auto &extension : extensions) {
      if (std::strcmp(extension.extensionName, VK_KHR_8BIT_STORAGE_EXTENSION_NAME) == 0 ||
          std::strcmp(extension.extensionName, VK_KHR_16BIT_STORAGE_EXTENSION_NAME) == 0) {
        enabled_extensions.push_back(extension.extensionName);
      }
    }

    VkDeviceQueueCreateInfo queue_info{};
    queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = uint32_t(compute_family);
    queue_info.queueCount = 1;
    float queue_priority = 0.0f;
    queue_info.pQueuePriorities = &queue_priority;

    VkPhysicalDeviceFeatures2 features2{};
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    VkPhysicalDevice8BitStorageFeatures eight_bit{};
    eight_bit.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES;
    VkPhysicalDevice16BitStorageFeatures sixteen_bit{};
    sixteen_bit.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
    eight_bit.pNext = &sixteen_bit;
    features2.pNext = &eight_bit;
    vkGetPhysicalDeviceFeatures2(chosen, &features2);

    VkDeviceCreateInfo device_info{};
    device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_info.pNext = &features2;
    device_info.queueCreateInfoCount = 1;
    device_info.pQueueCreateInfos = &queue_info;
    device_info.enabledExtensionCount = uint32_t(enabled_extensions.size());
    device_info.ppEnabledExtensionNames = enabled_extensions.empty() ? nullptr : enabled_extensions.data();
    device_info.pEnabledFeatures = nullptr;
    if (vkCreateDevice(chosen, &device_info, nullptr, &device) != VK_SUCCESS) return false;
    volkLoadDevice(device);
    this->compute_family = compute_family;
    vkGetDeviceQueue(device, uint32_t(compute_family), 0, &queue);
    ready = queue != VK_NULL_HANDLE;
    return ready;
  }

  auto run(const uint32_t *spirv_words, size_t spirv_bytes, size_t ubo_max_uploads,
           const std::vector<uint16_t> &initial_tmem, const std::vector<uint8_t> &vram,
           const std::vector<UploadInfo> &uploads, GpuResult &result) -> bool {
    result.final_tmem.assign(kTmemWords, 0);
    result.instances.resize(uploads.size() + 1);
    for (auto &instance : result.instances) instance.assign(kTmemWords, 0);

    HostBuffer vram_buffer;
    vram_buffer.size = kVramBytes;
    if (!write_host_buffer(device, mem_props, vram_buffer, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vram.data())) {
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    std::vector<uint16_t> initial_copy = initial_tmem;
    HostBuffer tmem_buffer;
    tmem_buffer.size = kTmemWords * sizeof(uint16_t);
    if (!write_host_buffer(device, mem_props, tmem_buffer, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                           initial_copy.data())) {
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    const size_t instance_bytes = (uploads.size() + 1) * kTmemWords * sizeof(uint16_t);
    std::vector<uint8_t> instance_zero(instance_bytes, 0);
    HostBuffer instances_buffer;
    instances_buffer.size = instance_bytes;
    if (!write_host_buffer(device, mem_props, instances_buffer, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                           instance_zero.data())) {
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    std::vector<uint8_t> upload_table(ubo_max_uploads * kUploadInfoBytes, 0);
    for (size_t i = 0; i < uploads.size(); i++) {
      std::memcpy(upload_table.data() + i * kUploadInfoBytes, &uploads[i], kUploadInfoBytes);
    }
    HostBuffer upload_buffer;
    upload_buffer.size = ubo_max_uploads * kUploadInfoBytes;
    if (!write_host_buffer(device, mem_props, upload_buffer, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                           upload_table.data())) {
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }

    VkDescriptorSetLayoutBinding set0_bindings[3]{};
    set0_bindings[0].binding = 0;
    set0_bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    set0_bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    set0_bindings[0].descriptorCount = 1;
    set0_bindings[1].binding = 1;
    set0_bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    set0_bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    set0_bindings[1].descriptorCount = 1;
    set0_bindings[2].binding = 2;
    set0_bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    set0_bindings[2].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    set0_bindings[2].descriptorCount = 1;
    VkDescriptorSetLayoutCreateInfo set0_layout{};
    set0_layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    set0_layout.bindingCount = 3;
    set0_layout.pBindings = set0_bindings;
    VkDescriptorSetLayout set0 = VK_NULL_HANDLE;
    if (vkCreateDescriptorSetLayout(device, &set0_layout, nullptr, &set0) != VK_SUCCESS) {
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    VkDescriptorSetLayoutBinding set1_binding{};
    set1_binding.binding = 0;
    set1_binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    set1_binding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    set1_binding.descriptorCount = 1;
    VkDescriptorSetLayoutCreateInfo set1_layout{};
    set1_layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    set1_layout.bindingCount = 1;
    set1_layout.pBindings = &set1_binding;
    VkDescriptorSetLayout set1 = VK_NULL_HANDLE;
    if (vkCreateDescriptorSetLayout(device, &set1_layout, nullptr, &set1) != VK_SUCCESS) {
      vkDestroyDescriptorSetLayout(device, set0, nullptr);
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    const VkDescriptorSetLayout layouts[2] = {set0, set1};
    VkPipelineLayoutCreateInfo pipeline_layout_info{};
    pipeline_layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline_layout_info.setLayoutCount = 2;
    pipeline_layout_info.pSetLayouts = layouts;
    VkPushConstantRange push_range{};
    push_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    push_range.offset = 0;
    push_range.size = 4;
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges = &push_range;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    if (vkCreatePipelineLayout(device, &pipeline_layout_info, nullptr, &pipeline_layout) != VK_SUCCESS) {
      vkDestroyDescriptorSetLayout(device, set1, nullptr);
      vkDestroyDescriptorSetLayout(device, set0, nullptr);
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }

    uint32_t local_size_x = 64;
    VkSpecializationMapEntry spec_entry{};
    spec_entry.constantID = 0;
    spec_entry.offset = 0;
    spec_entry.size = sizeof(uint32_t);
    VkSpecializationInfo spec_info{};
    spec_info.mapEntryCount = 1;
    spec_info.pMapEntries = &spec_entry;
    spec_info.dataSize = sizeof(uint32_t);
    spec_info.pData = &local_size_x;
    VkShaderModuleCreateInfo module_info{};
    module_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    module_info.codeSize = spirv_bytes;
    module_info.pCode = spirv_words;
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &module_info, nullptr, &module) != VK_SUCCESS) {
      vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
      vkDestroyDescriptorSetLayout(device, set1, nullptr);
      vkDestroyDescriptorSetLayout(device, set0, nullptr);
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    VkPipelineShaderStageCreateInfo stage{};
    stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stage.module = module;
    stage.pName = "main";
    stage.pSpecializationInfo = &spec_info;
    VkComputePipelineCreateInfo pipeline_info{};
    pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipeline_info.stage = stage;
    pipeline_info.layout = pipeline_layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline) != VK_SUCCESS) {
      vkDestroyShaderModule(device, module, nullptr);
      vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
      vkDestroyDescriptorSetLayout(device, set1, nullptr);
      vkDestroyDescriptorSetLayout(device, set0, nullptr);
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }

    VkDescriptorPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    VkDescriptorPoolSize pool_sizes[2]{};
    pool_sizes[0].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    pool_sizes[0].descriptorCount = 3;
    pool_sizes[1].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    pool_sizes[1].descriptorCount = 1;
    pool_info.poolSizeCount = 2;
    pool_info.pPoolSizes = pool_sizes;
    pool_info.maxSets = 2;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(device, &pool_info, nullptr, &pool) != VK_SUCCESS) {
      vkDestroyPipeline(device, pipeline, nullptr);
      vkDestroyShaderModule(device, module, nullptr);
      vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
      vkDestroyDescriptorSetLayout(device, set1, nullptr);
      vkDestroyDescriptorSetLayout(device, set0, nullptr);
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    VkDescriptorSetAllocateInfo alloc_info{};
    alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc_info.descriptorPool = pool;
    alloc_info.descriptorSetCount = 2;
    alloc_info.pSetLayouts = layouts;
    VkDescriptorSet sets[2]{};
    if (vkAllocateDescriptorSets(device, &alloc_info, sets) != VK_SUCCESS) {
      vkDestroyDescriptorPool(device, pool, nullptr);
      vkDestroyPipeline(device, pipeline, nullptr);
      vkDestroyShaderModule(device, module, nullptr);
      vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
      vkDestroyDescriptorSetLayout(device, set1, nullptr);
      vkDestroyDescriptorSetLayout(device, set0, nullptr);
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    VkDescriptorBufferInfo vram_info{};
    vram_info.buffer = vram_buffer.buffer;
    vram_info.offset = 0;
    vram_info.range = vram_buffer.size;
    VkDescriptorBufferInfo tmem_info{};
    tmem_info.buffer = tmem_buffer.buffer;
    tmem_info.offset = 0;
    tmem_info.range = tmem_buffer.size;
    VkDescriptorBufferInfo instances_info{};
    instances_info.buffer = instances_buffer.buffer;
    instances_info.offset = 0;
    instances_info.range = instances_buffer.size;
    VkDescriptorBufferInfo upload_info_desc{};
    upload_info_desc.buffer = upload_buffer.buffer;
    upload_info_desc.offset = 0;
    upload_info_desc.range = upload_buffer.size;
    VkWriteDescriptorSet writes[4]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = sets[0];
    writes[0].dstBinding = 0;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[0].descriptorCount = 1;
    writes[0].pBufferInfo = &vram_info;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = sets[0];
    writes[1].dstBinding = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[1].descriptorCount = 1;
    writes[1].pBufferInfo = &tmem_info;
    writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[2].dstSet = sets[0];
    writes[2].dstBinding = 2;
    writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[2].descriptorCount = 1;
    writes[2].pBufferInfo = &instances_info;
    writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[3].dstSet = sets[1];
    writes[3].dstBinding = 0;
    writes[3].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[3].descriptorCount = 1;
    writes[3].pBufferInfo = &upload_info_desc;
    vkUpdateDescriptorSets(device, 4, writes, 0, nullptr);

    VkCommandPoolCreateInfo command_pool_info{};
    command_pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    command_pool_info.queueFamilyIndex = uint32_t(compute_family);
    VkCommandPool command_pool = VK_NULL_HANDLE;
    if (vkCreateCommandPool(device, &command_pool_info, nullptr, &command_pool) != VK_SUCCESS) {
      vkDestroyDescriptorPool(device, pool, nullptr);
      vkDestroyPipeline(device, pipeline, nullptr);
      vkDestroyShaderModule(device, module, nullptr);
      vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
      vkDestroyDescriptorSetLayout(device, set1, nullptr);
      vkDestroyDescriptorSetLayout(device, set0, nullptr);
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    VkCommandBufferAllocateInfo command_alloc{};
    command_alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    command_alloc.commandPool = command_pool;
    command_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_alloc.commandBufferCount = 1;
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device, &command_alloc, &command_buffer) != VK_SUCCESS) {
      vkDestroyCommandPool(device, command_pool, nullptr);
      vkDestroyDescriptorPool(device, pool, nullptr);
      vkDestroyPipeline(device, pipeline, nullptr);
      vkDestroyShaderModule(device, module, nullptr);
      vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
      vkDestroyDescriptorSetLayout(device, set1, nullptr);
      vkDestroyDescriptorSetLayout(device, set0, nullptr);
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    if (vkBeginCommandBuffer(command_buffer, &begin) != VK_SUCCESS) {
      vkFreeCommandBuffers(device, command_pool, 1, &command_buffer);
      vkDestroyCommandPool(device, command_pool, nullptr);
      vkDestroyDescriptorPool(device, pool, nullptr);
      vkDestroyPipeline(device, pipeline, nullptr);
      vkDestroyShaderModule(device, module, nullptr);
      vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
      vkDestroyDescriptorSetLayout(device, set1, nullptr);
      vkDestroyDescriptorSetLayout(device, set0, nullptr);
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 2, sets, 0, nullptr);
    int32_t num_uploads = int32_t(uploads.size());
    vkCmdPushConstants(command_buffer, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &num_uploads);
    vkCmdDispatch(command_buffer, 32, 1, 1);
    VkMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                         &barrier, 0, nullptr, 0, nullptr);
    if (vkEndCommandBuffer(command_buffer) != VK_SUCCESS) {
      vkFreeCommandBuffers(device, command_pool, 1, &command_buffer);
      vkDestroyCommandPool(device, command_pool, nullptr);
      vkDestroyDescriptorPool(device, pool, nullptr);
      vkDestroyPipeline(device, pipeline, nullptr);
      vkDestroyShaderModule(device, module, nullptr);
      vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
      vkDestroyDescriptorSetLayout(device, set1, nullptr);
      vkDestroyDescriptorSetLayout(device, set0, nullptr);
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command_buffer;
    if (vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE) != VK_SUCCESS) {
      vkFreeCommandBuffers(device, command_pool, 1, &command_buffer);
      vkDestroyCommandPool(device, command_pool, nullptr);
      vkDestroyDescriptorPool(device, pool, nullptr);
      vkDestroyPipeline(device, pipeline, nullptr);
      vkDestroyShaderModule(device, module, nullptr);
      vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
      vkDestroyDescriptorSetLayout(device, set1, nullptr);
      vkDestroyDescriptorSetLayout(device, set0, nullptr);
      destroy_host_buffer(device, upload_buffer);
      destroy_host_buffer(device, instances_buffer);
      destroy_host_buffer(device, tmem_buffer);
      destroy_host_buffer(device, vram_buffer);
      return false;
    }
    vkQueueWaitIdle(queue);
    std::vector<uint16_t> flat_instances((uploads.size() + 1) * kTmemWords);
    bool ok = read_host_buffer(device, tmem_buffer, result.final_tmem.data()) &&
              read_host_buffer(device, instances_buffer, flat_instances.data());
    if (ok) {
      for (size_t i = 0; i < result.instances.size(); i++) {
        std::memcpy(result.instances[i].data(), flat_instances.data() + i * kTmemWords,
                    kTmemWords * sizeof(uint16_t));
      }
    }
    vkFreeCommandBuffers(device, command_pool, 1, &command_buffer);
    vkDestroyCommandPool(device, command_pool, nullptr);
    vkDestroyDescriptorPool(device, pool, nullptr);
    vkDestroyPipeline(device, pipeline, nullptr);
    vkDestroyShaderModule(device, module, nullptr);
    vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
    vkDestroyDescriptorSetLayout(device, set1, nullptr);
    vkDestroyDescriptorSetLayout(device, set0, nullptr);
    destroy_host_buffer(device, upload_buffer);
    destroy_host_buffer(device, instances_buffer);
    destroy_host_buffer(device, tmem_buffer);
    destroy_host_buffer(device, vram_buffer);
    return ok;
  }

  auto shutdown() -> void {
    if (device != VK_NULL_HANDLE) vkDestroyDevice(device, nullptr);
    if (instance != VK_NULL_HANDLE) vkDestroyInstance(instance, nullptr);
    device = VK_NULL_HANDLE;
    instance = VK_NULL_HANDLE;
    queue = VK_NULL_HANDLE;
    ready = false;
  }
};

auto run_dispatch(Harness &harness, const std::vector<UploadInfo> &uploads, const char *label) -> void {
  const auto initial_tmem = deterministic_tmem();
  const auto vram = deterministic_vram();
  GpuResult native_gpu;
  GpuResult upstream_gpu;
  if (!harness.run(RDP::tmem_update_native_spirv, sizeof(RDP::tmem_update_native_spirv), 1000,
                   initial_tmem, vram, uploads, native_gpu) ||
      !harness.run(RDP::spirv_bank, 29448, 256, initial_tmem, vram, uploads, upstream_gpu)) {
    CHECK(false);
    std::printf("n64-tmem-update: dispatch failed (%s)\n", label);
    return;
  }
  const ReferenceResult reference = run_reference(initial_tmem, vram, uploads);
  CHECK(arrays_equal(native_gpu.final_tmem, upstream_gpu.final_tmem));
  for (size_t i = 0; i < reference.instances.size(); i++) {
    CHECK(arrays_equal(native_gpu.instances[i], upstream_gpu.instances[i]));
  }
  CHECK(arrays_equal(native_gpu.final_tmem, reference.final_tmem));
  for (size_t i = 0; i < reference.instances.size(); i++) {
    CHECK(arrays_equal(native_gpu.instances[i], reference.instances[i]));
  }
  CHECK(count_differences(native_gpu.final_tmem, initial_tmem) > 0);
}

auto run_fallthrough(Harness &harness, const UploadInfo &second) -> void {
  const UploadInfo first_a = tile_upload(32, 4, 0, 2, 0, 16, 2, 0);
  const UploadInfo first_b = tile_upload(32, 4, 64, 3, 0, 16, 3, 0);
  const std::vector<UploadInfo> uploads_a = {first_a, second};
  const std::vector<UploadInfo> uploads_b = {first_b, second};
  const auto initial_tmem = deterministic_tmem();
  const auto vram = deterministic_vram();
  GpuResult gpu_a;
  GpuResult gpu_b;
  if (!harness.run(RDP::tmem_update_native_spirv, sizeof(RDP::tmem_update_native_spirv), 1000,
                   initial_tmem, vram, uploads_a, gpu_a) ||
      !harness.run(RDP::tmem_update_native_spirv, sizeof(RDP::tmem_update_native_spirv), 1000,
                   initial_tmem, vram, uploads_b, gpu_b)) {
    CHECK(false);
    std::printf("n64-tmem-update: fallthrough dispatch failed\n");
    return;
  }
  const ReferenceResult reference_a = run_reference(initial_tmem, vram, uploads_a);
  const ReferenceResult reference_b = run_reference(initial_tmem, vram, uploads_b);
  CHECK(arrays_equal(gpu_a.final_tmem, reference_a.final_tmem));
  CHECK(arrays_equal(gpu_a.instances[1], reference_a.instances[1]));
  CHECK(arrays_equal(gpu_a.instances[2], reference_a.instances[2]));
  CHECK(arrays_equal(gpu_b.final_tmem, reference_b.final_tmem));
  CHECK(arrays_equal(gpu_b.instances[1], reference_b.instances[1]));
  CHECK(arrays_equal(gpu_b.instances[2], reference_b.instances[2]));
  CHECK(count_differences(gpu_a.instances[2], gpu_a.instances[1]) > 0);
  bool second_matches = true;
  for (size_t x = 0; x < reference_a.instances[2].size(); x++) {
    if (reference_a.instances[2][x] != reference_a.instances[1][x] &&
        gpu_a.instances[2][x] != gpu_b.instances[2][x]) {
      second_matches = false;
    }
  }
  CHECK(second_matches);
  const auto expected_second = apply_single_upload_snapshot(reference_a.instances[1], second, vram);
  CHECK(arrays_equal(gpu_a.instances[2], expected_second));
}

}  // namespace

auto main() -> int {
  // Subtest A: native layout and SPIR-V validity.
  CHECK(RDP::tmem_update_native_layout_offset == 0);
  CHECK(RDP::tmem_update_native_layout_size == 348);
  int32_t native_undef = -1;
  CHECK(validate_spirv(RDP::tmem_update_native_spirv,
                       sizeof(RDP::tmem_update_native_spirv) / sizeof(uint32_t), native_undef));
  CHECK(native_undef == 0);
  int32_t upstream_undef = -1;
  CHECK(validate_spirv(RDP::spirv_bank, 7362, upstream_undef));

  const char *require_env = std::getenv("PHOBOS_REQUIRE_VK");
  const bool require_vk = require_env != nullptr && std::strcmp(require_env, "1") == 0;
  Harness harness;
  if (!harness.init()) {
    if (require_vk) {
      std::printf("n64-tmem-update: no suitable Vulkan device\n");
      CHECK(false);
    } else {
      std::printf("n64-tmem-update: skipping GPU subtests (no suitable Vulkan device)\n");
      std::printf("n64-tmem-update: %d checks, %d failed\n", checks, failures);
      return failures != 0 ? 1 : 0;
    }
  }
  if (!harness.ready) {
    std::printf("n64-tmem-update: %d checks, %d failed\n", checks, failures);
    return 1;
  }

  // Subtest B: differential GPU runs.
  // 1) update_tmem_32 TILE, vram_size=3, aligned/unaligned, stride > 0 and == 0.
  run_dispatch(harness, {tile_upload(128, 8, 32, 3, 0, 16, 3, 0)}, "32 vram 3 aligned stride");
  run_dispatch(harness, {tile_upload(128, 8, 33, 3, 0, 16, 3, 0)}, "32 vram 3 unaligned stride");
  run_dispatch(harness, {tile_upload(128, 8, 32, 3, 0, 0, 3, 0)}, "32 vram 3 aligned stride 0");
  run_dispatch(harness, {tile_upload(128, 8, 33, 3, 0, 0, 3, 0)}, "32 vram 3 unaligned stride 0");
  // 2) TILE vram_size=2 multi-row interleaving.
  run_dispatch(harness, {tile_upload(128, 8, 32, 2, 0, 16, 3, 0)}, "32 vram 2");
  // 3) TILE vram_size=1 multi-row mirrors.
  run_dispatch(harness, {tile_upload(128, 8, 32, 1, 0, 16, 3, 0)}, "32 vram 1");
  // 4) YUV.
  run_dispatch(harness, {tile_upload(128, 8, 32, 2, 0, 16, 2, 1)}, "YUV");
  // 5) BLOCK update_tmem_32.
  run_dispatch(harness, {block_upload(256, 0, 3, 0, 0, 3, 0)}, "BLOCK 32 stride 0");
  run_dispatch(harness, {block_upload(256, 0, 3, 0, 16, 3, 0)}, "BLOCK 32 stride");
  // 6) update_tmem_16 TILE aligned pairs, aligned and odd vram_addr.
  run_dispatch(harness, {tile_upload(128, 8, 32, 1, 0, 16, 1, 0)}, "16 aligned 1/1");
  run_dispatch(harness, {tile_upload(128, 8, 1, 1, 0, 16, 1, 0)}, "16 odd 1/1");
  run_dispatch(harness, {tile_upload(128, 8, 32, 2, 0, 16, 2, 0)}, "16 aligned 2/2");
  run_dispatch(harness, {tile_upload(128, 8, 33, 2, 0, 16, 2, 0)}, "16 odd 2/2");
  // 7) BLOCK update_tmem_16.
  run_dispatch(harness, {block_upload(512, 0, 2, 0, 0, 2, 0)}, "BLOCK 16 stride 0");
  run_dispatch(harness, {block_upload(512, 0, 2, 0, 16, 2, 0)}, "BLOCK 16 stride");
  // 8) Mismatched vram_size - tmem_size == 1.
  run_dispatch(harness, {tile_upload(128, 8, 32, 1, 0, 16, 0, 0)}, "mismatch 0/1");
  run_dispatch(harness, {tile_upload(128, 8, 32, 2, 0, 16, 1, 0)}, "mismatch 1/2");
  run_dispatch(harness, {tile_upload(128, 8, 32, 3, 0, 16, 2, 0)}, "mismatch 2/3");
  // 9) Mismatched (tmem_size=2, vram_size=1), stride & 4 != 0 and == 0.
  run_dispatch(harness, {tile_upload(128, 8, 32, 1, 0, 12, 2, 0)}, "mismatch 2/1 stride 12");
  run_dispatch(harness, {tile_upload(128, 8, 32, 1, 0, 16, 2, 0)}, "mismatch 2/1 stride 16");
  // 10) update_tmem_lut.
  run_dispatch(harness, {lut_upload(64, 0, 0)}, "TLUT aligned");
  run_dispatch(harness, {lut_upload(64, 1, 0)}, "TLUT unaligned");
  // 11) Multi-upload loop chain mixing all paths.
  const std::vector<UploadInfo> chain = {
      tile_upload(128, 8, 0, 1, 0, 16, 1, 0),
      tile_upload(128, 8, 32, 3, 512, 16, 3, 0),
      tile_upload(128, 8, 32, 2, 1024, 16, 2, 1),
      lut_upload(64, 0, 1536),
      block_upload(512, 0, 2, 256, 0, 2, 0),
      block_upload(256, 0, 3, 768, 16, 3, 0),
      tile_upload(128, 8, 32, 2, 128, 16, 1, 0),
      tile_upload(128, 8, 32, 2, 1792, 16, 2, 0),
  };
  run_dispatch(harness, chain, "multi-upload chain");

  // Subtest C: rdp_renderer.cpp:3710-3747 rejects vram_size == 0 (Bpp4) and
  // non-TLUT pairs (0,2), (0,3), (1,3) before dispatch. vram_size == 0 must not
  // be passed: << (0 - 1) is negative-shift UB at tmem_update.comp:274,443.
  // The fallthrough pairs exercise iteration_offset == 0 in update_tmem_16.
  run_fallthrough(harness, tile_upload(128, 8, 32, 2, 512, 16, 0, 0));
  run_fallthrough(harness, tile_upload(128, 8, 33, 2, 512, 16, 0, 0));
  run_fallthrough(harness, tile_upload(128, 8, 32, 3, 512, 16, 0, 0));
  run_fallthrough(harness, tile_upload(128, 8, 33, 3, 512, 16, 0, 0));
  run_fallthrough(harness, tile_upload(128, 8, 32, 3, 512, 16, 1, 0));
  run_fallthrough(harness, tile_upload(128, 8, 33, 3, 512, 16, 1, 0));

  harness.shutdown();
  std::printf("n64-tmem-update: %d checks, %d failed\n", checks, failures);
  return failures != 0;
}
