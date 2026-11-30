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
