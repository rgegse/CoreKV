#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "corekv/slice.h"

namespace corekv {

class BloomFilter {
 public:
  // bits_per_key：为每个 key 预留多少 bit（越大误报率越低，但占内存越多）
  // 常见取值 10（误报率约 1%）。k 个哈希函数数量由 bits_per_key 推导。
  explicit BloomFilter(int bits_per_key = 10);

  // 添加一个 key
  void Add(const Slice& key);

  // 判断 key 是否【可能】存在
  bool MayContain(const Slice& key) const;

  // 返回位图大小（字节），用于序列化到 SSTable 尾部
  size_t Size() const { return bytes_.size(); }
  const std::vector<uint8_t>& Data() const { return bytes_; }

 private:
  // 哈希函数数量 k
  int k_;
  // 位图（每字节 8 个 bit）
  std::vector<uint8_t> bytes_;
  // 位图总 bit 数
  uint32_t bits_;

  // 计算第 i 个哈希位置（双重哈希：用两个基础哈希派生）
  uint32_t Hash(const Slice& key, int i) const;
};

}  // namespace corekv
