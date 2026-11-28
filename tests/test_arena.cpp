// ============================================================================
// Arena 单元测试
// ============================================================================

#include "corekv/arena.h"
#include "test_framework.h"

using corekv::Arena;

TEST(Arena_BasicAllocate) {
  Arena arena;
  char* p1 = arena.Allocate(100);
  char* p2 = arena.Allocate(200);
  CHECK(p1 != nullptr);
  CHECK(p2 != nullptr);
  CHECK(p1 != p2);  // 两块内存不重叠
  // 写入并读回，验证内存可用
  p1[0] = 'a';
  p2[0] = 'b';
  CHECK(p1[0] == 'a');
  CHECK(p2[0] == 'b');
}

TEST(Arena_AlignedAllocate) {
  Arena arena;
  char* p = arena.AllocateAligned(16);
  // 指针地址必须是 8 的倍数（对齐）
  CHECK(reinterpret_cast<uintptr_t>(p) % 8 == 0);

  // 多次对齐分配后依然对齐
  for (int i = 0; i < 100; ++i) {
    char* q = arena.AllocateAligned(3);  // 奇数大小，测试对齐补偿
    CHECK(reinterpret_cast<uintptr_t>(q) % 8 == 0);
  }
}

TEST(Arena_LargeAllocationAcrossBlocks) {
  Arena arena;
  // 一次分配超过一个 block(4KB)，触发多块分配
  char* big = arena.Allocate(10000);
  CHECK(big != nullptr);
  big[9999] = 'x';
  CHECK(big[9999] == 'x');
  // 大分配后仍能正常小分配
  char* small = arena.Allocate(10);
  CHECK(small != nullptr);
}

TEST(Arena_MemoryUsage) {
  Arena arena;
  size_t before = arena.MemoryUsage();
  arena.Allocate(1000);
  size_t after = arena.MemoryUsage();
  CHECK(after >= before + 1000);
}
