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
