#pragma once

#include <cstdint>
#include <string>

#include "corekv/arena.h"
#include "corekv/skiplist.h"
#include "corekv/slice.h"

namespace corekv {

class MemTable {
 public:
  MemTable();

  // 插入或更新一个 key（覆盖旧值，旧版本保留但被遮蔽）
  void Put(const Slice& key, const Slice& value);

  // 插入或更新一个 key，并显式指定版本号（Engine 用全局 seq 时调用）
  void Put(const Slice& key, const Slice& value, uint64_t seq);

  // 查找 key，返回是否找到；找到时 *value 写入结果
  bool Get(const Slice& key, std::string* value) const;

  // 返回占用的内存大小
  size_t ApproximateMemoryUsage() const;

  // 迭代所有 kv（用于刷成 SSTable），从小到大，且同一 key 只出现最新版本
  class Iterator {
   public:
    explicit Iterator(const MemTable* table);
    bool Valid() const;
    void Next();
    Slice key() const;
    Slice value() const;
    uint64_t seq() const;  // 当前条目的版本号

   private:
    SkipList::Iterator iter_;
    std::string last_key_;  // 上一个输出的 user_key，用于跳过去重
  };

 private:
  Arena arena_;
  SkipList table_;
  uint64_t sequence_;  // 递增版本号

  // 编码内部 key（seq 降序存储）
  static std::string EncodeKey(const Slice& user_key, uint64_t seq,
                               const Slice& value);
};

}  // namespace corekv
