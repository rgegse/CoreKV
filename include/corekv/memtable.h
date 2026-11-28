// ============================================================================
// MemTable：内存表（封装 SkipList，提供 key→value 语义）
//
// 关键设计：SkipList 只存「内部 key」，value 也编码进内部 key 里。
// 内部 key 的编码格式（模仿 LevelDB 的 InternalKey 思想，但简化）：
//
//   [user_key_len(4) | user_key | seq(8，降序编码) | value_len(4) | value]
//
// 其中 seq 是单调递增的版本号。写入时 seq 越大越「新」。编码时把 seq 按
// 降序存（用 ~seq），这样字典序排序时，同一 user_key 的记录里「seq 最大
// （最新）」的那条排在前面。查找时 Seek 到 [key_len|key] 前缀，命中的
// 第一条就是这个 key 的最新版本——旧版本自然被新版本「遮蔽」，实现了覆盖。
// ============================================================================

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
