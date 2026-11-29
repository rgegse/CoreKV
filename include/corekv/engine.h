// ============================================================================
// Engine：KV 引擎的「总装车间」——把所有模块串成完整可用的存储引擎
//
// 前面写好的模块都是零件：
//   - MemTable + SkipList + Arena：内存里的有序表（最新数据）
//   - WAL：预写日志（崩溃恢复）
//   - SSTable：磁盘上的有序表（持久化 + 压缩）
//   - Manifest：SSTable 文件的元数据清单
//   - Compaction：多层级合并
//
// Engine 把它们协调起来，对外只暴露三个接口：Put / Get / Delete。
//
// ---------------------------------------------------------------------------
// 写入流程（Put / Delete）：
//   1. 先把操作追加到 WAL（崩溃后能恢复）
//   2. 写进当前 MemTable（内存，最新）
//   3. MemTable 内存超过阈值（kMemTableSize）→ flush 成 L0 的 SSTable，
//      并清空 WAL（数据已持久化到 SSTable，WAL 没用了）
//   4. L0 文件数 >= 4（Compaction::kL0Trigger）→ 触发合并到 L1
//
// 读取流程（Get）：
//   1. 先查 MemTable（最新数据在这）
//   2. 没命中 → 按 L0 → L1 的顺序查 SSTable（层级越小越新）
//   3. 遇到 tombstone（删除标记）→ 返回 NotFound
//
// 删除（Delete）：
//   不是真的删数据，而是写一个 tombstone（墓碑）。后续 Get 遇到它就返回
//   NotFound，真正的物理删除推迟到 compaction 时和旧数据一起清除。
//
// 崩溃恢复（构造函数里做）：
//   1. 重放 WAL，把没来得及 flush 的写入恢复到 MemTable
//   2. 读 Manifest，还原出当前所有 SSTable 文件的结构
// ============================================================================

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "corekv/compaction.h"
#include "corekv/manifest.h"
#include "corekv/memtable.h"
#include "corekv/sstable.h"
#include "corekv/status.h"
#include "corekv/wal.h"

namespace corekv {

class Engine {
 public:
  // 打开（或创建）一个 KV 数据库。
  //   - dir：数据目录（SSTable、WAL、Manifest 都放这里）
  //   - 构造函数里会做崩溃恢复：重放 WAL + 读 Manifest
  explicit Engine(const std::string& dir);

  ~Engine();

  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // 写入 / 更新一个 key。返回 OK 或底层错误。
  Status Put(const Slice& key, const Slice& value);

  // 删除一个 key（写 tombstone）。返回 OK 或底层错误。
  Status Delete(const Slice& key);

  // 读取 key。找到返回 OK 且 *value 有值；不存在返回 NotFound。
  Status Get(const Slice& key, std::string* value);

  // 手动触发一次 flush（把当前 MemTable 刷成 SSTable），可留空实现
  Status Flush();

 private:
  // 把当前 MemTable 刷成 L0 的 SSTable：
  //   1. 用 MemTable 迭代器收集所有 (key, value)（已有序 + 去重）
  //   2. 分配新 file_number，SSTable::Build 落盘到 dir/NNNN.sst
  //   3. 往 Manifest 加一条 level=0 的新文件记录
  //   4. 清空 WAL（新建一个空的 WAL 覆盖旧的），重置 MemTable
  //   5. 触发 Compaction（若 L0 达阈值）
  Status FlushMemTable();

  // 读某个 SSTable 文件（按 file_number），内部调 SSTable::Open
  // 返回值：找到 true 且写 *value；遇到 tombstone 或不存在 false
  bool GetFromSSTable(const FileMetaData& meta, const Slice& key,
                      std::string* value) const;

  // 内部工具：拼一个 SSTable 的磁盘路径
  std::string SSTablePath(uint64_t file_number) const;

  // 内部工具：确保目录存在后原样返回（构造期先建目录，避免 WAL/Manifest 打开失败）
  static std::string EnsureDir(const std::string& dir);

  std::string dir_;

  // 当前活跃的 MemTable（写都进这里）
  std::unique_ptr<MemTable> mem_;

  // 预写日志
  std::unique_ptr<WAL> wal_;

  // 元数据清单（记录所有 SSTable 的结构）
  Manifest manifest_;

  // 已打开的 SSTable 缓存：file_number -> SSTable（避免重复 Open）
  // mutable：GetFromSSTable 是 const 方法，但缓存属于惰性优化，逻辑上不改变
  // 引擎状态，故声明为 mutable 允许在 const 方法里更新
  mutable std::vector<std::pair<uint64_t, std::shared_ptr<SSTable>>> table_cache_;

  // tombstone 的哨兵值（Delete 时写这个，Get 时识别它）
  static const char* kTombstone;

  // MemTable 内存阈值，超过就 flush（字节）
  static const size_t kMemTableSize;
};

}  // namespace corekv
