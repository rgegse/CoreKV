// ============================================================================
// Arena 实现 —— 请你手搓
//
// 架构已定（见 include/corekv/arena.h），你只需填函数体。
//
// 设计要点回顾：
//   - Arena 维护「当前块」：alloc_ptr_ 指向当前块里下一个可分配位置，
//     alloc_bytes_remaining_ 记录当前块还剩多少字节。
//   - 分配时，如果当前块剩余空间足够，就把指针往后移，直接「切」一块出去；
//     不够则调用 AllocateFallback 申请新块。
//   - 所有块存进 blocks_，析构时统一 delete[]（对象随 Arena 一起销毁）。
//   - kBlockSize = 4096（每块 4KB），已在头文件里定义为 static constexpr。
//
// 你要实现的函数（对照头文件）：
//   1. 构造函数：把 alloc_ptr_ 置空、alloc_bytes_remaining_ 置 0、memory_usage_ 置 0
//   2. 析构函数：遍历 blocks_，逐个 delete[]
//   3. AllocateNewBlock(block_bytes)：new 一块 char[block_bytes]，
//      压入 blocks_，更新 memory_usage_，并把 alloc_ptr_ 指向新块起点、
//      alloc_bytes_remaining_ 设为 block_bytes
//   4. AllocateFallback(block_bytes)：先保证 block_bytes 至少 kBlockSize/4
//      （避免频繁申请小块），然后 AllocateNewBlock，再从新块里切出
//      block_bytes 返回（移动指针、扣减剩余）
//   5. Allocate(bytes)：剩余空间够就切，不够走 AllocateFallback
//   6. AllocateAligned(bytes)：把指针向上对齐到 8 字节边界再切，
//      不够则申请新块（新块本身已 8 字节对齐）
// ============================================================================

#include "corekv/arena.h"

#include <cassert>

namespace corekv {

Arena::Arena() {
  alloc_ptr_ = nullptr;
  alloc_bytes_remaining_ = 0;
  memory_usage_ = 0;
}

Arena::~Arena() {
  for(char* ch:blocks_)
  {
    delete[] ch;
  }
}

void Arena::AllocateNewBlock(size_t block_bytes) {
  char* block = new char[block_bytes];
  blocks_.push_back(block);
  memory_usage_ += block_bytes + sizeof(char*);
  alloc_ptr_ = block;
  alloc_bytes_remaining_ = block_bytes;
}

char* Arena::AllocateFallback(size_t block_bytes) {
  if (block_bytes < kBlockSize / 4) {
  block_bytes = kBlockSize / 4;   // 把请求抬上去
}
  AllocateNewBlock(block_bytes);    // 用统一的 block_bytes 申请
  char* result = alloc_ptr_;
  alloc_ptr_ += block_bytes;
  alloc_bytes_remaining_ -= block_bytes;
  return result;

}

char* Arena::Allocate(size_t bytes) {
  assert(bytes > 0);
  if (bytes <= alloc_bytes_remaining_){
    char* result = alloc_ptr_;
    alloc_ptr_ += bytes;
    alloc_bytes_remaining_ -= bytes;
    return result;
  }
  else{
    return AllocateFallback(bytes);
  }
}

char* Arena::AllocateAligned(size_t bytes) {
  constexpr size_t align = (sizeof(void*) > 8) ? sizeof(void*) : 8;
  size_t current_mod = reinterpret_cast<uintptr_t>(alloc_ptr_) & (align - 1);  // 当前地址除以8的余数
  size_t slop = (current_mod == 0) ? 0 : (align - current_mod);  // 需要往上补多少
  size_t needed = bytes + slop;  // 真正要消耗的空间 = 用户要的 + 补齐的
  char* result;
  if (needed <= alloc_bytes_remaining_) {
    result = alloc_ptr_ + slop;   // 对齐后的地址
    alloc_ptr_ += needed;
    alloc_bytes_remaining_ -= needed;
  } else {
    AllocateNewBlock(needed);     // 新块起点本身就是对齐的
    result = alloc_ptr_;
    alloc_ptr_ += needed;
    alloc_bytes_remaining_ -= needed;
  }
  assert((reinterpret_cast<uintptr_t>(result) & (align - 1)) == 0);
  return result;
}

}  // namespace corekv
