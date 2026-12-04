#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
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
  // 把一张 immutable MemTable 刷成 L0 的 SSTable（后台线程在锁外调用）。
  //   1. 用 MemTable 迭代器收集所有 (key, value)（已有序 + 去重）
  //   2. 分配新 file_number，SSTable::Build 落盘到 dir/NNNN.sst
  //   3. 往 Manifest 加一条 level=0 的新文件记录
  //   4. 触发 Compaction（若 L0 达阈值）
  // 注意：不在这里清 WAL——WAL 的清空由 MaybeClearWAL 统一在
  //   「immutable 队列已空」时处理，避免多张在途表互相破坏恢复顺序。
  void FlushImmutable(std::unique_ptr<MemTable> table);

  // 后台线程主循环：等 immutable 队列非空，取出一张刷盘。
  void FlusherLoop();

  // 尝试清空 WAL。只在「immutable 队列已空、且当前 mutable 也接近满」
  // 时执行，保证刷盘进度领先于 WAL 截断，崩溃恢复不丢数据。
  void MaybeClearWAL();

  // 读某个 SSTable 文件（按 file_number），内部调 SSTable::Open
  // 返回值：找到 true 且写 *value/*seq/*is_delete；不存在 false
  bool GetFromSSTable(const FileMetaData& meta, const Slice& key,
                      std::string* value, uint64_t* seq,
                      bool* is_delete) const;

  // 内部工具：拼一个 SSTable 的磁盘路径
  std::string SSTablePath(uint64_t file_number) const;

  // 内部工具：确保目录存在后原样返回（构造期先建目录，避免 WAL/Manifest 打开失败）
  static std::string EnsureDir(const std::string& dir);

  std::string dir_;

  // mutable：当前写入目标，Put/Delete 都进这里
  std::unique_ptr<MemTable> mem_;

  // immutable 队列：写满切下来的表，按「先满先刷」顺序由后台线程消费
  std::deque<std::unique_ptr<MemTable>> immutable_;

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

  // 全局递增版本号（单一事实源）：每次 Put/Delete 分配一个，越大越新。
  // 刷盘时随 KV 一起写进 SSTable，用于跨文件/跨层判断同 key 的新旧。
  std::atomic<uint64_t> seq_ = 0;

  // 一把大锁：串行化所有对 Engine 状态的访问。
  // 公开方法（Put/Delete/Get/Flush）在函数第一行用 lock_guard 上锁，
  // 私有方法（FlushMemTable/GetFromSSTable）不再加锁（调用者已持锁）。
  // mutable：Get 是 const 方法，但需要上锁。
  mutable std::mutex mutex_;

  // 后台 flush 线程（构造时启动，析构时 join）
  std::thread flusher_;
  // 通知后台线程「有 immutable 表可刷」或「该退出了」
  std::condition_variable cv_;
  // 析构时置 true，通知后台线程退出
  bool stopping_ = false;

  // MemTable 内存阈值，超过就 flush（字节）
  static const size_t kMemTableSize;
};

}  // namespace corekv
