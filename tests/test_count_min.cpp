// ============================================================================
// CountMinSketch 单元测试
//
// 验收标准：
//   1. Estimate 只可能 >= 真实值（绝不低估）
//   2. 误差在合理范围内（depth=4 时误差率约 1/e^4 ≈ 1.8%，碰撞导致的偏大有限）
//   3. 高频 key 的估算值显著大于低频 key（能区分热度）
// ============================================================================

#include <string>

#include "corekv/count_min_sketch.h"
#include "test_framework.h"

using corekv::CountMinSketch;

TEST(CountMinSketch_Exact) {
  // 低碰撞场景：单个 key 出现多次，估算值应等于真实值
  CountMinSketch cms(8, 4096);
  for (int i = 0; i < 100; ++i) {
    cms.Add("apple");
  }
  CHECK_EQ(cms.Estimate("apple"), 100u);
}

TEST(CountMinSketch_NoUnderestimate) {
  // 绝不低估：任何 key 的估算值 >= 真实值
  CountMinSketch cms(4, 1024);
  int real[100] = {0};
  for (int i = 0; i < 100; ++i) {
    int cnt = (i % 7) + 1;  // 每个 key 出现 1~7 次
    for (int j = 0; j < cnt; ++j) {
      cms.Add("key_" + std::to_string(i));
    }
    real[i] = cnt;
  }
  for (int i = 0; i < 100; ++i) {
    CHECK(cms.Estimate("key_" + std::to_string(i)) >= static_cast<uint32_t>(real[i]));
  }
}

TEST(CountMinSketch_FrequencyRanking) {
  // 高频 key 的估算值应明显大于低频 key（区分热度）
  CountMinSketch cms(8, 4096);
  for (int i = 0; i < 1000; ++i) {
    cms.Add("hot_key");   // 高频：1000 次
  }
  for (int i = 0; i < 10; ++i) {
    cms.Add("cold_key");  // 低频：10 次
  }
  CHECK(cms.Estimate("hot_key") > cms.Estimate("cold_key"));
  // 高频 key 的估算值应接近 1000（允许碰撞导致轻微偏大）
  CHECK(cms.Estimate("hot_key") >= 1000u);
  CHECK(cms.Estimate("hot_key") < 1100u);
}

TEST(CountMinSketch_ChineseKey) {
  CountMinSketch cms(8, 4096);
  cms.Add("苹果");
  cms.Add("苹果");
  cms.Add("香蕉");
  CHECK(cms.Estimate("苹果") >= 2u);
  CHECK(cms.Estimate("香蕉") >= 1u);
  CHECK(cms.Estimate("橙子") == 0u);
}

TEST(CountMinSketch_TotalCount) {
  CountMinSketch cms(4, 1024);
  for (int i = 0; i < 50; ++i) {
    cms.Add("x");
  }
  CHECK_EQ(cms.total_count(), 50u);
}
