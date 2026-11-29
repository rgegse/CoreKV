// ============================================================================
// Engine 实现 —— 请你手搓
//
// 架构已定（见 include/corekv/engine.h），你只需填函数体。
//
// 你可直接使用的工具（都已实现）：
//   - MemTable：mem_->Put(key, value) / mem_->Get(key, *value)
//     mem_->ApproximateMemoryUsage() 查内存占用
//     MemTable::Iterator it(mem_.get()) 遍历（已有序 + 去重）
//   - WAL：wal_->Append(WAL::kPut/kDelete, key, value) / wal_->Replay(callback)
//   - SSTable：SSTable::Build(path, kvs) / SSTable::Open(path) / table->Get(key, *value)
//   - Manifest：manifest_.AddFile(meta) / RemoveFile(n) / files() / next_file_number()
//   - Compaction：Compaction::MaybeScheduleCompact(&manifest_, dir_)
//
// 关键设计（写代码前先想清楚）：
//   - 删除用 tombstone：Delete 就是 Put 一个哨兵值（kTombstone），Get 时
//     读到这个值就当作「不存在」。真正的物理删除留给 compaction。
//   - 读顺序：MemTable → L0 → L1（层级越小越新），命中就停。
//   - flush：MemTable 内存 >= kMemTableSize 时刷成 SSTable，并清空 WAL。
//   - 恢复：构造函数里先重放 WAL 到 MemTable，Manifest 自动 Recover。
//
// 文件路径约定（都在 dir_ 下）：
//   - WAL：    dir_ + "/wal.log"
//   - Manifest：dir_ + "/manifest.log"（文件名可自定义）
//   - SSTable：dir_ + "/" + std::to_string(n) + ".sst"
// ============================================================================

#include "corekv/engine.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace corekv {

const char* Engine::kTombstone = "\0__TOMBSTONE__";
const size_t Engine::kMemTableSize = 1u << 20;  // 1 MB 阈值

Engine::Engine(const std::string& dir)
    : dir_(EnsureDir(dir)),
      mem_(std::make_unique<MemTable>()),
      wal_(std::make_unique<WAL>(dir_ + "/wal.log")),
      manifest_(dir_ + "/manifest.log") {
  // 重放 WAL：把崩溃前没来得及刷盘的写入恢复到 MemTable
  wal_->Replay([this](RecordType type, const Slice& key, const Slice& value) {
    if (type == RecordType::kPut) {
      mem_->Put(key, value);
    } else if (type == RecordType::kDelete) {
      mem_->Put(key, Slice(kTombstone));
    }
    return true;  // 继续处理下一条记录
  });
}

Engine::~Engine() {
  // 可选：析构时 flush 一次，保证数据不丢（教学版可以留空）
}

Status Engine::Put(const Slice& key, const Slice& value) {
  // 1. 先写 WAL（攒进批量缓冲区，够一批才真正落盘）
  Status s = wal_->Append(RecordType::kPut, key, value);
  if (!s.ok()) {
    return s;
  }
  // 2. 再写 MemTable（内存，最新数据）
  mem_->Put(key, value);
  // 3. 内存超阈值则刷盘
  if (mem_->ApproximateMemoryUsage() >= kMemTableSize) {
    return FlushMemTable();
  }
  return Status::OK();
}

Status Engine::Delete(const Slice& key) {
  // 1. 先写 WAL（记录这是一次删除，攒进批量缓冲区）
  Status s = wal_->Append(RecordType::kDelete, key, Slice());
  if (!s.ok()) {
    return s;
  }
  // 2. 写 tombstone 进 MemTable（删除标记，不是真删数据）
  mem_->Put(key, Slice(kTombstone));
  // 3. 同样判断是否刷盘
  if (mem_->ApproximateMemoryUsage() >= kMemTableSize) {
    return FlushMemTable();
  }
  return Status::OK();
}

Status Engine::Get(const Slice& key, std::string* value) {
  // 1. 先查 MemTable（最新数据在这）
  if (mem_->Get(key, value)) {
    // 命中：但若是 tombstone，说明这个 key 已删除
    if (*value == kTombstone) {
      return Status::NotFound("key 不存在（已删除）");
    }
    return Status::OK();
  }

  // 2. 按 level 从小到大（0 先于 1）遍历 SSTable
  //    manifest_.files() 已按加入顺序排列，这里显式按 level 排序保证顺序正确
  const auto& files = manifest_.files();
  std::vector<FileMetaData> sorted(files.begin(), files.end());
  std::sort(sorted.begin(), sorted.end(),
            [](const FileMetaData& a, const FileMetaData& b) {
              return a.level < b.level;
            });

  for (const auto& meta : sorted) {
    std::string v;
    if (GetFromSSTable(meta, key, &v)) {
      *value = v;
      return Status::OK();
    }
  }

  // 3. 全没命中
  return Status::NotFound("key 不存在");
}

Status Engine::Flush() {
  return FlushMemTable();
}

Status Engine::FlushMemTable() {
  // 空表无需刷盘
  if (mem_->ApproximateMemoryUsage() == 0) {
    return Status::OK();
  }

  // 1. 分配新编号和输出路径
  uint64_t new_number = manifest_.next_file_number();
  std::string path = SSTablePath(new_number);

  // 2. 用 MemTable 迭代器收集 (key, value)（已有序 + 去重）
  std::vector<SSTable::KV> kvs;
  MemTable::Iterator it(mem_.get());
  while (it.Valid()) {
    SSTable::KV kv;
    kv.key = it.key().ToString();
    kv.value = it.value().ToString();
    kvs.push_back(kv);
    it.Next();
  }

  // 3. 落盘成 SSTable
  Status s = SSTable::Build(path, kvs);
  if (!s.ok()) {
    return s;
  }

  // 4. 记录到 Manifest（level=0）
  FileMetaData meta;
  meta.level = 0;
  meta.file_number = new_number;
  meta.smallest = kvs.front().key;   // 首个 key
  meta.largest = kvs.back().key;     // 末个 key
  s = manifest_.AddFile(meta);
  if (!s.ok()) {
    return s;
  }

  // 5. 重置：先刷掉 WAL 缓冲区里攒着的批次，再新建空 WAL + 新 MemTable
  Status flush_s = wal_->Flush();
  if (!flush_s.ok()) {
    return flush_s;
  }
  wal_ = std::make_unique<WAL>(dir_ + "/wal.log");
  mem_ = std::make_unique<MemTable>();

  // 6. 触发合并（若 L0 达阈值）
  return Compaction::MaybeScheduleCompact(&manifest_, dir_);
}

bool Engine::GetFromSSTable(const FileMetaData& meta, const Slice& key,
                            std::string* value) const {
  // 1. 先查缓存：命中则复用，避免每次重复读文件 + 解码
  std::shared_ptr<SSTable> table;
  for (const auto& entry : table_cache_) {
    if (entry.first == meta.file_number) {
      table = entry.second;
      break;
    }
  }
  // 缓存未命中，才真正打开（一次读入 + 解码，之后都复用）
  if (table == nullptr) {
    table = SSTable::Open(SSTablePath(meta.file_number));
    if (table == nullptr) {
      return false;
    }
    table_cache_.push_back({meta.file_number, table});
  }

  // 2. 查找 key
  if (table->Get(key, value)) {
    // 命中但值是 tombstone → 视为不存在
    if (*value == kTombstone) {
      return false;
    }
    return true;
  }
  return false;
}

std::string Engine::SSTablePath(uint64_t file_number) const {
  return dir_ + "/" + std::to_string(file_number) + ".sst";
}

std::string Engine::EnsureDir(const std::string& dir) {
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  return dir;
}

}  // namespace corekv
