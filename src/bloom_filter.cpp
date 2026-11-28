// ============================================================================
// BloomFilter 实现 —— 请你手搓
//
// 架构已定（见 include/corekv/bloom_filter.h），你只需填函数体。
//
// 设计要点：
//   1. 构造函数：
//      - k_ = 哈希函数个数，经验公式 k ≈ bits_per_key * 0.69（0.69 = ln2，
//        这是误报率最低的最优 k）。至少 1，至多 30。
//      - bits_ = 位图总 bit 数。教学简化：构造函数不知道元素个数，就按
//        一个固定预算分配，如 bits_ = bits_per_key * 1024。
//      - bytes_ = 分配 (bits_ + 7) / 8 个字节，初始化为 0。
//   2. Add(key)：对 i = 0..k_-1，算 pos = Hash(key, i)，把第 pos 位置 1。
//      置位：bytes_[pos / 8] |= (1 << (pos % 8))
//   3. MayContain(key)：对 i = 0..k_-1，算 pos，检查第 pos 位。
//      只要有一个是 0 就返回 false；全 1 返回 true。
//      检查：bytes_[pos / 8] & (1 << (pos % 8))
//   4. Hash(key, i)：双重哈希。
//      先算两个 32 位基础哈希 h1、h2（用下面的 Hash32，换不同 seed），
//      第 i 个哈希 = (h1 + i * h2) % bits_
//
// 下面已给你一个现成的 32 位哈希函数 Hash32（MurmurHash 简化版），
// 直接调用即可：
//   uint32_t h1 = Hash32(key.data(), key.size(), 0xbc9f1d34);
//   uint32_t h2 = Hash32(key.data(), key.size(), 0x9e3779b9);
// ============================================================================

#include <algorithm>

#include "corekv/bloom_filter.h"

namespace corekv {

namespace {
// MurmurHash2 (32-bit) 标准实现（A. Appleby 原版，seed 可换）
uint32_t Hash32(const char* data, size_t n, uint32_t seed) {
  const uint32_t m = 0x5bd1e995;  // 乘法常量
  const int r = 24;               // 右移位数

  uint32_t h = seed ^ static_cast<uint32_t>(n);

  // 按 4 字节一块处理主循环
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

  // 处理尾部不足 4 字节的部分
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

  // finalization：让高位也参与混淆，散列更均匀
  h ^= h >> 13;
  h *= m;
  h ^= h >> 15;

  return h;
}
}  // namespace

BloomFilter::BloomFilter(int bits_per_key) {
  k_ = static_cast<int>(bits_per_key * 0.69);  
  k_ = std::min(30, std::max(1, k_));          
  bits_ = bits_per_key * 1024;
  bytes_.resize((bits_ + 7) / 8,0);
}

void BloomFilter::Add(const Slice& key) {
  for(int i = 0;i < k_; i++)
  {
      std::size_t pos = Hash(key, i);
      bytes_[pos/8] |= (1 << (pos%8));
  }
}

bool BloomFilter::MayContain(const Slice& key) const {
  for(int i = 0;i < k_; i++)
  {
    std::size_t pos = Hash(key, i);
    if ((bytes_[pos/8] & (1 << (pos%8))) == 0)
    {
      return false;
    }
  }
  return true;
}

uint32_t BloomFilter::Hash(const Slice& key, int i) const {
  uint32_t h1 = Hash32(key.data(), key.size(), 0xbc9f1d34);
  uint32_t h2 = Hash32(key.data(), key.size(), 0x9e3779b9);
  return (h1 + i * h2) % bits_;
}

}  // namespace corekv
