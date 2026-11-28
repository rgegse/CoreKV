// ============================================================================
// BloomFilter 单元测试
//
// 验收标准：
//   1. 已添加的 key，MayContain 必须返回 true（绝不漏报）
//   2. 未添加的 key，MayContain 大概率返回 false（允许少量误报）
//   3. 误报率在合理范围内（bits_per_key=10 时约 1%）
// ============================================================================

#include <cstdio>
#include <string>

#include "corekv/bloom_filter.h"
#include "test_framework.h"

using corekv::BloomFilter;

TEST(BloomFilter_NoFalseNegative) {
  // 绝不漏报：所有已插入的 key 都必须 MayContain == true
  BloomFilter bf(10);
  for (int i = 0; i < 1000; ++i) {
    bf.Add("key_" + std::to_string(i));
  }
  int misses = 0;
  for (int i = 0; i < 1000; ++i) {
    if (!bf.MayContain("key_" + std::to_string(i))) {
      ++misses;
    }
  }
  CHECK_EQ(misses, 0);  // 一个都不能漏
}

TEST(BloomFilter_LowFalsePositive) {
  // 误报率可控：未插入的 key，误报比例应小于某个阈值
  BloomFilter bf(10);
  for (int i = 0; i < 1000; ++i) {
    bf.Add("key_" + std::to_string(i));
  }

  int false_positives = 0;
  const int kTests = 10000;
  for (int i = 0; i < kTests; ++i) {
    if (bf.MayContain("nonexistent_" + std::to_string(i))) {
      ++false_positives;
    }
  }
  // bits_per_key=10 理论误报率约 0.8%，给 5% 的宽容阈值
  double rate = static_cast<double>(false_positives) / kTests;
  CHECK(rate < 0.05);
}

TEST(BloomFilter_SingleKey) {
  BloomFilter bf(10);
  bf.Add("hello");
  CHECK(bf.MayContain("hello"));
  CHECK(!bf.MayContain("world"));  // 单 key 时误报率极低，几乎必然 false
}

TEST(BloomFilter_ChineseKey) {
  BloomFilter bf(10);
  bf.Add("苹果");
  bf.Add("香蕉");
  CHECK(bf.MayContain("苹果"));
  CHECK(bf.MayContain("香蕉"));
  CHECK(!bf.MayContain("橙子"));
}
