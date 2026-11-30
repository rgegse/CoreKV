#pragma once

#include <cstdint>
#include <vector>

#include "corekv/slice.h"

namespace corekv {

class CountMinSketch {
 public:
  // depth：哈希函数个数（= 行数 D），默认 4，误差率约 1/e^depth
  // width：每行计数器个数（= 列数 W），默认 1024，越大越准
  explicit CountMinSketch(int depth = 4, int width = 1024);

  // 记录 key 出现一次
  void Add(const Slice& key);

  // 估算 key 的频率（只可能 >= 真实值）
  uint32_t Estimate(const Slice& key) const;

  // 累计计数了多少次（用于调试 / 统计总量）
  uint64_t total_count() const { return total_count_; }

 private:
  int depth_;   // 行数 D
  int width_;   // 每行宽度 W
  std::vector<std::vector<uint32_t>> table_;  // D 行 × W 列
  uint64_t total_count_;                      // 累计 Add 次数

  // 第 i 个哈希（i 用于区分不同的行，每行用不同 seed）
  uint32_t Hash(const Slice& key, int i) const;
};

}  // namespace corekv
