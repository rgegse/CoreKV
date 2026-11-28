// ============================================================================
// 极简测试框架：不依赖 gtest，用宏实现断言 + 用例注册
// ============================================================================

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace testfw {

struct TestCase {
  const char* name;
  std::function<void()> fn;
};

inline std::vector<TestCase>& Registry() {
  static std::vector<TestCase> reg;
  return reg;
}

struct Registrar {
  Registrar(const char* name, std::function<void()> fn) {
    Registry().push_back({name, std::move(fn)});
  }
};

inline int g_failures = 0;
inline int g_checks = 0;

}  // namespace testfw

// 注册一个测试用例
#define TEST(name)                                                       \
  static void test_##name();                                             \
  static testfw::Registrar reg_##name(#name, test_##name);               \
  static void test_##name()

// 断言：失败时打印并计数，但不中断（继续跑其它断言）
#define CHECK(cond)                                                     \
  do {                                                                  \
    ++testfw::g_checks;                                                 \
    if (!(cond)) {                                                      \
      ++testfw::g_failures;                                             \
      std::printf("  [FAIL] %s:%d  %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                   \
  } while (0)

#define CHECK_EQ(a, b)                                                  \
  do {                                                                  \
    ++testfw::g_checks;                                                 \
    if (!((a) == (b))) {                                                \
      ++testfw::g_failures;                                             \
      std::printf("  [FAIL] %s:%d  CHECK_EQ(%s, %s)\n", __FILE__,      \
                  __LINE__, #a, #b);                                    \
    }                                                                   \
  } while (0)

int RunAllTests();
