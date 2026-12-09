#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <cmath>

#include "corekv/slice.h"
#include "corekv/status.h"
#include "corekv/bloom_filter.h"

namespace corekv {

class SSTable {
 public:
  SSTable() = default;

  // 构建 SSTable：把有序的 kv 对写入文件
  struct KV {
    std::string key;
    std::string value;
    uint64_t seq = 0;      // 版本号（越大越新，用于区分同 key 的新旧）
    bool is_delete = false; // 是否为删除墓碑
  };

  // 每个 key 预留的布隆过滤器 bit 数（10 ≈ 误报率 1%）
  static constexpr int kBloomBitsPerKey = 10;

  // 从一组「已排序」的 kv 构建 SSTable 文件
  static Status Build(const std::string& filename,
                      const std::vector<KV>& sorted_kvs,
                      size_t block_size = 4096);

  // 打开一个已存在的 SSTable（读取元信息 + 索引）
  static std::shared_ptr<SSTable> Open(const std::string& filename);

  // 查找 key，命中则写入 *value
  bool Get(const Slice& key, std::string* value) const;

  // 查找 key，命中则写入 *value，并输出该条目的 seq 与删除标记
  bool Get(const Slice& key, std::string* value, uint64_t* seq,
           bool* is_delete) const;

  // 迭代整个表（从小到大）
  class Iterator {
   public:
    explicit Iterator(const SSTable* table);
    bool Valid() const;
    void Next();
    Slice key() const;
    Slice value() const;
    uint64_t seq() const;        // 当前条目的版本号
    bool is_delete() const;      // 当前条目是否删除墓碑

   private:
    const SSTable* table_;
    size_t block_idx_;
    size_t offset_in_block_;
    std::string key_;
    std::string value_;
    uint64_t seq_ = 0;
    bool is_delete_ = false;
  };

  // 第一个 key（用于层间合并时判断范围）
  Slice FirstKey() const;
  // 最后一个 key
  Slice LastKey() const;

 private:
  struct Block {
    std::vector<std::string> keys;
    std::vector<std::string> values;
    std::vector<uint64_t> seqs;       // 每条 key 的版本号
    std::vector<bool> is_deletes;     // 每条 key 是否删除墓碑
  };

  // 解码一个数据块
  static Status DecodeBlock(const Slice& block_data, Block* out);

  // 文件整体内容（Open 时一次性读入内存，教学实现简化）
  std::string file_content_;
  std::vector<std::pair<std::string, size_t>> index_;  // 每个 block 的起始 key + 偏移
  std::vector<Block> blocks_;                           // 解码后的所有块
  std::string first_key_;
  std::string last_key_;

  // 布隆过滤器：记录本表所有 key 的指纹，用于快速排除「一定不含该 key」的查询。
  // has_filter_ 为 false 时（老格式文件）退化为不查 filter，行为与接入前一致。
  bool has_filter_ = false;
  BloomFilter filter_{kBloomBitsPerKey, 1};
};

}  // namespace corekv
