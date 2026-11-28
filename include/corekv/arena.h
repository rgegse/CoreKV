// ============================================================================
// Arena：内存池分配器
//
// 为什么需要它：SkipList 会频繁地 new/delete 大量节点（每个节点是一个
// 小块）。逐次 malloc/free 有两个问题：
//   1. 性能开销：每次 malloc 都要进内核、维护堆元数据
//   2. 内存碎片：大量小对象反复分配释放，堆会碎成一片
//
// Arena 的思路：一次性向系统申请一大块内存（block），后续的小对象都从
// 这块里「切」出来（只移动一个指针）。所有对象随 Arena 一起释放，
// 不需要逐个 delete。缺点是「不能单独释放某个对象」，但 MemTable 里
// 的对象本来就是「要么全存活、要么随 MemTable 一起销毁」，正好匹配。
//
// 这是 LevelDB 的经典设计，也是面试常问的「内存池减少碎片」的标准答案。
// ============================================================================

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace corekv {

class Arena {
 public:
  Arena();
  ~Arena();

  Arena(const Arena&) = delete;
  Arena& operator=(const Arena&) = delete;

  // 分配 n 字节，返回指针（未对齐）
  char* Allocate(size_t bytes);

  // 分配 n 字节，并保证返回的指针按 align 对齐（align 必须是 2 的幂）
  char* AllocateAligned(size_t bytes);

  // 已分配的总字节数（用于统计，比如 MemTable 是否达到刷盘阈值）
  size_t MemoryUsage() const { return memory_usage_; }

 private:
  // 申请一块新 block（大小至少 block_bytes），并把 alloc_ptr_ 指向新块起点
  void AllocateNewBlock(size_t block_bytes);

  // 当前块空间不足时的兜底分配路径
  char* AllocateFallback(size_t block_bytes);

  // 当前块中剩余可用的内存
  char* alloc_ptr_;
  size_t alloc_bytes_remaining_;

  // 所有已申请的块（析构时统一释放）
  std::vector<char*> blocks_;

  // 累计分配总量
  size_t memory_usage_;

  static constexpr size_t kBlockSize = 4096;  // 每块 4KB
};

}  // namespace corekv
