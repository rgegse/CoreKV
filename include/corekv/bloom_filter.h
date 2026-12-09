#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "corekv/slice.h"

namespace corekv {

class BloomFilter {
 public:
  // bits_per_key：为每个 key 预留多少 bit（越大误报率越低，但占内存越多）
  // 常见取值 10（误报率约 1%）。k 个哈希函数数量由 bits_per_key 推导。
  // key_count：预期插入的 key 数量，决定位图大小。
  //   位图 bit 数 = bits_per_key * key_count（至少 64 bit，避免小表退化成全 1）。
  //   注意：位图大小必须随 key 数量伸缩——若位图固定、key 很多，
  //   位图会被塞满，误报率趋近 100%，过滤器彻底失效。
  explicit BloomFilter(int bits_per_key = 10, size_t key_count = 1024);

  // 从已序列化的位图重建过滤器（用于 SSTable::Open 读回 filter）。
  // bits_per_key 必须与构建时一致（决定 k_），bits 必须与构建时一致（决定
  // 取模范围）——这两者都不可从字节数反推，必须由调用方显式传入。
  static BloomFilter FromData(int bits_per_key, uint32_t bits,
                              const uint8_t* data, size_t size);

  // 位图总 bit 数（序列化时要一并写出，读回时靠它还原取模范围）
  uint32_t bits() const { return bits_; }

  // 添加一个 key
  void Add(const Slice& key);

  // 判断 key 是否【可能】存在
  // 返回 false：一定不存在（可安全跳过整个文件）
  // 返回 true ：可能存在（需继续查文件；存在假阳性）
  bool MayContain(const Slice& key) const;

  // 返回位图大小（字节），用于序列化到 SSTable 尾部
  size_t Size() const { return bytes_.size(); }
  const std::vector<uint8_t>& Data() const { return bytes_; }
  // 构建时使用的 bits_per_key（反序列化时要靠它还原 k_）
  int bits_per_key() const { return bits_per_key_; }

 private:
  // 构建时的 bits_per_key（k_ 由它推导，序列化后需原样读回）
  int bits_per_key_;
  // 哈希函数数量 k
  int k_;
  // 位图（每字节 8 个 bit）
  std::vector<uint8_t> bytes_;
  // 位图总 bit 数
  uint32_t bits_;

  // 计算第 i 个哈希位置（双重哈希：用两个基础哈希派生）
  uint32_t Hash(const Slice& key, int i) const;
};

}  // namespace corekv
