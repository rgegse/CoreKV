// ============================================================================
// Slice：一段不可变的字节串视图（类似 LevelDB 的 Slice）
//
// 存储引擎里 key / value 都是原始字节（不一定是字符串），所以用「指针 +
// 长度」来表示一段内存，而不是 std::string（避免不必要的拷贝）。
// Slice 不拥有内存，只引用外部已有的字节序列。
// ============================================================================

#pragma once

#include <cassert>
#include <cstddef>
#include <cstring>
#include <string>

namespace corekv {

class Slice {
 public:
  Slice() : data_(""), size_(0) {}
  Slice(const char* d, size_t n) : data_(d), size_(n) {}

  // 从 std::string 构造（data() 返回的是底层缓冲，生命周期由调用方保证）
  Slice(const std::string& s) : data_(s.data()), size_(s.size()) {}
  Slice(const char* s) : data_(s), size_(strlen(s)) {}

  const char* data() const { return data_; }
  size_t size() const { return size_; }
  bool empty() const { return size_ == 0; }

  char operator[](size_t n) const {
    assert(n < size_);
    return data_[n];
  }

  void clear() {
    data_ = "";
    size_ = 0;
  }

  // 去掉前 n 个字节（指针前移，不拷贝）
  void remove_prefix(size_t n) {
    assert(n <= size_);
    data_ += n;
    size_ -= n;
  }

  std::string ToString() const { return std::string(data_, size_); }

  // 字典序比较：用于 key 的排序（SkipList / SSTable 都依赖它）
  int compare(const Slice& b) const;

  bool starts_with(const Slice& x) const {
    return size_ >= x.size_ && memcmp(data_, x.data_, x.size_) == 0;
  }

 private:
  const char* data_;
  size_t size_;
};

inline bool operator==(const Slice& x, const Slice& y) {
  return x.size() == y.size() &&
         memcmp(x.data(), y.data(), x.size()) == 0;
}

inline bool operator!=(const Slice& x, const Slice& y) { return !(x == y); }

inline int Slice::compare(const Slice& b) const {
  const size_t min_len = (size_ < b.size_) ? size_ : b.size_;
  int r = memcmp(data_, b.data_, min_len);
  if (r == 0) {
    if (size_ < b.size_)
      r = -1;
    else if (size_ > b.size_)
      r = +1;
  }
  return r;
}

}  // namespace corekv
