// ============================================================================
// BloomFilter：布隆过滤器
//
// 作用：快速判断「一个 key 是否【可能】在这个集合里」。
//   - 返回 false：key 一定不在（绝不漏报）
//   - 返回 true：key 可能在（可能误报，概率可控）
//
// 原理：一个位图（bit array）+ k 个哈希函数。
//   插入：算 k 个哈希，把位图对应位置全部置 1
//   查询：算同样 k 个哈希，只要有一个位置是 0，就确定不存在
//
// 在 LSM-Tree 里的用途：每个 SSTable 附带一个布隆过滤器。读一个 key 时，
// 先用布隆过滤器快速判断「这个 key 是否可能在这个 SSTable 里」，如果
// 一定不在，就直接跳过这个 SSTable 的磁盘读取，大幅减少读放大。
// ============================================================================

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
