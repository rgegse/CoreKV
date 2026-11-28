// ============================================================================
// CountMinSketch：Count-Min Sketch 频率统计
//
// 作用：快速估算「一个 key 出现了多少次」（频率），只高估、不低估。
//   估算值 >= 真实值，误差单向偏大，且误差大小可控。
//
// 原理：一个 D 行 × W 列的二维计数器表 + D 个哈希函数。
//   加一次：算 D 个哈希，把每行对应格子的计数器 +1
//   查询：算同样 D 个哈希，读出 D 个计数器的值，取最小值
//
// 为什么取最小：哈希碰撞只会让某个格子被别的 key 污染而「偏大」，
//   绝不会「偏小」。所以 min 是最接近真实值的。
//
// 与布隆过滤器的关系：两者都是「哈希 + 数组、牺牲精确换空间」的概率结构。
//   布隆过滤器回答「在不在」（一维位图，只存 0/1）
//   Count-Min Sketch 回答「多少次」（二维计数器表）
//
// 在 LSM-Tree 里的用途：估算 key 的访问热度，用于缓存淘汰、热点统计等。
// ============================================================================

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
