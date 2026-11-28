// ============================================================================
// 测试入口：运行所有注册的用例
// ============================================================================

#include "test_framework.h"

int RunAllTests() {
  int passed = 0;
  int total = static_cast<int>(testfw::Registry().size());
  std::printf("=== CoreKV 测试，共 %d 个用例 ===\n", total);
  for (auto& tc : testfw::Registry()) {
    testfw::g_checks = 0;
    int failures_before = testfw::g_failures;
    std::printf("\n[RUN ] %s\n", tc.name);
    tc.fn();
    if (testfw::g_failures == failures_before) {
      ++passed;
      std::printf("[ OK ] %s\n", tc.name);
    } else {
      std::printf("[FAIL] %s\n", tc.name);
    }
  }
  std::printf("\n=== 结果：%d/%d 通过，%d 个断言失败 ===\n", passed, total,
              testfw::g_failures);
  return testfw::g_failures == 0 ? 0 : 1;
}

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // 关闭缓冲，便于定位崩溃点
  return RunAllTests();
}
