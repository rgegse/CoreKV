// ============================================================================
// CountMinSketch 实现
//
// 核心：
//   Add(key)：对每行 i，算 pos = Hash(key, i)，把 table_[i][pos] += 1
//   Estimate(key)：对每行 i，算 pos，取 min(table_[i][pos])
//
// 哈希复用 MurmurHash2（与 bloom_filter 相同的实现，用不同 seed 区分行）
// ============================================================================

#include <algorithm>

#include "corekv/count_min_sketch.h"

namespace corekv {

namespace {
// MurmurHash2 (32-bit) 标准实现（与 bloom_filter.cpp 相同）
uint32_t Hash32(const char* data, size_t n, uint32_t seed) {
  const uint32_t m = 0x5bd1e995;
  const int r = 24;

  uint32_t h = seed ^ static_cast<uint32_t>(n);

  const char* end = data + (n & ~static_cast<size_t>(3));
  while (data != end) {
    uint32_t k = static_cast<uint32_t>(static_cast<unsigned char>(data[0])) |
                 (static_cast<uint32_t>(static_cast<unsigned char>(data[1])) << 8) |
                 (static_cast<uint32_t>(static_cast<unsigned char>(data[2])) << 16) |
                 (static_cast<uint32_t>(static_cast<unsigned char>(data[3])) << 24);

    k *= m;
    k ^= k >> r;
    k *= m;

    h *= m;
    h ^= k;

    data += 4;
  }

  switch (n & 3) {
    case 3:
      h ^= static_cast<uint32_t>(static_cast<unsigned char>(data[2])) << 16;
      [[fallthrough]];
    case 2:
      h ^= static_cast<uint32_t>(static_cast<unsigned char>(data[1])) << 8;
      [[fallthrough]];
    case 1:
      h ^= static_cast<uint32_t>(static_cast<unsigned char>(data[0]));
      h *= m;
      break;
    default:
      break;
  }

  h ^= h >> 13;
  h *= m;
  h ^= h >> 15;

  return h;
}
}  // namespace

CountMinSketch::CountMinSketch(int depth, int width)
    : depth_(std::max(1, depth)),
      width_(std::max(1, width)),
      table_(depth_, std::vector<uint32_t>(width_, 0)),
      total_count_(0) {}

void CountMinSketch::Add(const Slice& key) {
  for (int i = 0; i < depth_; ++i) {
    uint32_t pos = Hash(key, i);
    ++table_[i][pos];
  }
  ++total_count_;
}

uint32_t CountMinSketch::Estimate(const Slice& key) const {
  uint32_t result = UINT32_MAX;  // 先设成最大值，逐个取更小
  for (int i = 0; i < depth_; ++i) {
    uint32_t pos = Hash(key, i);
    result = std::min(result, table_[i][pos]);
  }
  return result;
}

uint32_t CountMinSketch::Hash(const Slice& key, int i) const {
  // 每行用不同 seed，保证各行哈希独立
  uint32_t seed = 0x9747b28c + static_cast<uint32_t>(i) * 0x9e3779b9;
  return Hash32(key.data(), key.size(), seed) % static_cast<uint32_t>(width_);
}

}  // namespace corekv
