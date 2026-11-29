// ============================================================================
// WriteBatch：批量写容器
//
// 原理：把多次写操作（Put/Delete）攒进一个批次，最后一次性落盘，
// 减少磁盘同步（fflush/fsync）的次数，从而大幅提升写吞吐。
//
// 一个 WriteBatch 里的操作是原子的：要么整批落盘生效，要么都不生效。
//
// 本实现采用「自动攒批次」策略：WriteBatch 内部累积操作，达到阈值后
// 由 WAL 一次性刷盘。
// ============================================================================

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace corekv {

// 记录类型（从 WAL 独立出来，避免 WAL 与 WriteBatch 循环依赖）
enum class RecordType {
  kPut = 1,     // 写入/更新
  kDelete = 2,  // 删除（tombstone）
};

class WriteBatch {
 public:
  // 一条操作
  struct Op {
    RecordType type;
    std::string key;
    std::string value;
  };

  WriteBatch() = default;

  // 往批次里加一条 Put
  void Put(const std::string& key, const std::string& value) {
    ops_.push_back({RecordType::kPut, key, value});
  }

  // 往批次里加一条 Delete
  void Delete(const std::string& key) {
    ops_.push_back({RecordType::kDelete, key, ""});
  }

  // 当前批次里的操作数
  size_t size() const { return ops_.size(); }

  // 只读访问所有操作（WAL 落盘时用）
  const std::vector<Op>& data() const { return ops_; }

  // 清空批次（落盘成功后调用）
  void Clear() { ops_.clear(); }

 private:
  std::vector<Op> ops_;
};

}  // namespace corekv
