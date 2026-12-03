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
  // 重放 WAL：把崩溃前没来得及刷盘的写入恢复到 MemTable，并还原全局 seq
  wal_->Replay([this](RecordType type, const Slice& key, const Slice& value,
                      uint64_t seq) {
    if (type == RecordType::kPut) {
      mem_->Put(key, value);
    } else if (type == RecordType::kDelete) {
      mem_->Put(key, Slice(kTombstone));
    }
    // 还原全局 seq：保证重启后新写入的 seq 不会比已恢复的小
    if (seq >= seq_) {
      seq_ = seq + 1;
    }
    return true;  // 继续处理下一条记录
  });
}

Engine::~Engine() {
  // 可选：析构时 flush 一次，保证数据不丢（教学版可以留空）
}

Status Engine::Put(const Slice& key, const Slice& value) {
  std::lock_guard<std::mutex> lock(mutex_);
  // 分配全局版本号
  uint64_t seq = seq_++;
  // 1. 先写 WAL（带 seq，崩溃恢复时还原顺序）
  Status s = wal_->Append(RecordType::kPut, key, value, seq);
  if (!s.ok()) {
    return s;
  }
  // 2. 再写 MemTable（内存，最新数据，带同一 seq）
  mem_->Put(key, value, seq);
  // 3. 内存超阈值则刷盘
  if (mem_->ApproximateMemoryUsage() >= kMemTableSize) {
    return FlushMemTable();
  }
  return Status::OK();
}

Status Engine::Delete(const Slice& key) {
  std::lock_guard<std::mutex> lock(mutex_);
  // 分配全局版本号
  uint64_t seq = seq_++;
  // 1. 先写 WAL（记录这是一次删除，带 seq）
  Status s = wal_->Append(RecordType::kDelete, key, Slice(), seq);
  if (!s.ok()) {
    return s;
  }
  // 2. 写 tombstone 进 MemTable（删除标记，带同一 seq）
  mem_->Put(key, Slice(kTombstone), seq);
  // 3. 同样判断是否刷盘
  if (mem_->ApproximateMemoryUsage() >= kMemTableSize) {
    return FlushMemTable();
  }
  return Status::OK();
}

Status Engine::Get(const Slice& key, std::string* value) {
  std::lock_guard<std::mutex> lock(mutex_);
  // 1. 先查 MemTable（最新数据在这，且永远比 SSTable 新）
  if (mem_->Get(key, value)) {
    // 命中：但若是 tombstone，说明这个 key 已删除
    if (*value == kTombstone) {
      return Status::NotFound("key 不存在（已删除）");
    }
    return Status::OK();
  }

  // 2. 遍历所有 SSTable，记录 seq 最大的命中（区分新旧版本）
  //    关键：删除墓碑也是一个「版本」，读到它要能阻止继续翻旧文件。
  const auto& files = manifest_.files();
  bool found = false;
  uint64_t best_seq = 0;
  std::string best_value;
  bool best_is_delete = false;

  for (const auto& meta : files) {
    std::string v;
    uint64_t seq = 0;
    bool is_delete = false;
    if (GetFromSSTable(meta, key, &v, &seq, &is_delete)) {
      // 只有 seq 更大的才更新（同 key 多个版本，保留最新）
      if (!found || seq > best_seq) {
        found = true;
        best_seq = seq;
        best_value = std::move(v);
        best_is_delete = is_delete;
      }
    }
  }

  if (found) {
    if (best_is_delete) {
      return Status::NotFound("key 不存在（已删除）");
    }
    *value = best_value;
    return Status::OK();
  }

  // 3. 全没命中
  return Status::NotFound("key 不存在");
}

Status Engine::Flush() {
  std::lock_guard<std::mutex> lock(mutex_);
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
    kv.seq = it.seq();                          // 带上版本号
    kv.is_delete = (kv.value == kTombstone);    // 识别删除墓碑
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

  // 5. 重置：先刷掉 WAL 缓冲区里攒着的批次，再清空 WAL 文件（数据已进 SSTable，
  //    旧记录不再需要，否则会无限膨胀、重启时全量重放），最后重置 MemTable
  Status clear_s = wal_->Clear();
  if (!clear_s.ok()) {
    return clear_s;
  }
  mem_ = std::make_unique<MemTable>();

  // 6. 触发合并（若 L0 达阈值）
  return Compaction::MaybeScheduleCompact(&manifest_, dir_);
}

bool Engine::GetFromSSTable(const FileMetaData& meta, const Slice& key,
                            std::string* value, uint64_t* seq,
                            bool* is_delete) const {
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

  // 2. 查找 key（带 seq 和删除标记）
  return table->Get(key, value, seq, is_delete);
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
