// ============================================================================
// SSTable：磁盘上的有序字符串表（Sorted String Table）
//
// 结构：一个 SSTable 文件由多个「数据块(Data Block)」组成，末尾有一个
// 「索引块(Index Block)」+ Footer 记录元信息。每个数据块内部是若干条
// 有序的 key/value 记录。
//
// 文件布局（从前往后）：
//   [Data Block 0][Data Block 1]...[Data Block N-1][Index Block][Footer]
//
// Data Block 内部（前缀压缩 + 重启点）：
//   记录 = [shared_len][non_shared_len][value_len][key_suffix][value]
//   - shared_len：与上一条 key 共享的前缀长度
//   - non_shared_len：本 key 独有的后缀长度
//   - 每隔 kRestartInterval 条记录设一个「重启点」，重启点的 shared_len=0
//     （不依赖前一条），这样能快速二分定位，平衡压缩率与查询速度
//
// 为什么前缀压缩：相邻的 key 往往共享长前缀（如 "user:1001", "user:1002"），
// 只存后缀能大幅减小文件体积。重启点则是「牺牲一点压缩率换查询速度」——
// 查找时先二分定位到重启点，再线性扫到目标 key，避免从头扫到尾。
// ============================================================================

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <cmath>

#include "corekv/slice.h"
#include "corekv/status.h"

namespace corekv {

class SSTable {
 public:
  SSTable() = default;

  // 构建 SSTable：把有序的 kv 对写入文件
  struct KV {
    std::string key;
    std::string value;
  };

  // 从一组「已排序」的 kv 构建 SSTable 文件
  static Status Build(const std::string& filename,
                      const std::vector<KV>& sorted_kvs,
                      size_t block_size = 4096);

  // 打开一个已存在的 SSTable（读取元信息 + 索引）
  static std::shared_ptr<SSTable> Open(const std::string& filename);

  // 查找 key，命中则写入 *value
  bool Get(const Slice& key, std::string* value) const;

  // 迭代整个表（从小到大）
  class Iterator {
   public:
    explicit Iterator(const SSTable* table);
    bool Valid() const;
    void Next();
    Slice key() const;
    Slice value() const;

   private:
    const SSTable* table_;
    size_t block_idx_;
    size_t offset_in_block_;
    std::string key_;
    std::string value_;
  };

  // 第一个 key（用于层间合并时判断范围）
  Slice FirstKey() const;
  // 最后一个 key
  Slice LastKey() const;

 private:
  struct Block {
    std::vector<std::string> keys;
    std::vector<std::string> values;
  };

  // 解码一个数据块
  static Status DecodeBlock(const Slice& block_data, Block* out);

  // 文件整体内容（Open 时一次性读入内存，教学实现简化）
  std::string file_content_;
  std::vector<std::pair<std::string, size_t>> index_;  // 每个 block 的起始 key + 偏移
  std::vector<Block> blocks_;                           // 解码后的所有块
  std::string first_key_;
  std::string last_key_;
};

}  // namespace corekv
