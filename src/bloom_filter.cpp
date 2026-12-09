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

BloomFilter::BloomFilter(int bits_per_key, size_t key_count)
    : bits_per_key_(bits_per_key) {
  k_ = static_cast<int>(bits_per_key * 0.69);
  k_ = std::min(30, std::max(1, k_));
  // 位图 bit 数 = bits_per_key * key_count，随 key 数量伸缩。
  // 至少 64 bit：避免 key 极少时位图太矮、几次哈希就把所有位置 1。
  uint64_t total_bits = static_cast<uint64_t>(bits_per_key) *
                        static_cast<uint64_t>(std::max<size_t>(key_count, 1));
  total_bits = std::max<uint64_t>(total_bits, 64);
  // 上限保护：避免 key_count 异常巨大时溢出 uint32_t（bits_ 是 uint32_t）
  bits_ = static_cast<uint32_t>(std::min<uint64_t>(total_bits, 0x7fffffffULL));
  bytes_.resize((bits_ + 7) / 8, 0);
}

BloomFilter BloomFilter::FromData(int bits_per_key, uint32_t bits,
                                  const uint8_t* data, size_t size) {
  // 先用一个占位 key_count 构造出合法对象，再整体覆盖内部状态。
  // 注意 bits_ 必须用传入值，不能用 size*8 反推：位图字节数是向上取整的，
  // size*8 通常大于真实 bits_，取模范围不一致会让所有哈希位置错位。
  BloomFilter bf(bits_per_key, 1);
  bf.k_ = static_cast<int>(bits_per_key * 0.69);
  bf.k_ = std::min(30, std::max(1, bf.k_));
  bf.bits_ = bits;
  bf.bytes_.assign(data, data + size);
  return bf;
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
