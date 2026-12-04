#include "corekv/engine.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <utility>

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

  // 启动后台 flush 线程
  flusher_ = std::thread(&Engine::FlusherLoop, this);
}

Engine::~Engine() {
  // 1. 通知后台线程退出，并等它把在途的 immutable 表全部刷完
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  cv_.notify_all();
  if (flusher_.joinable()) {
    flusher_.join();
  }

  // 2. 兜底：把当前 mutable 也刷掉，保证正常关闭数据不丢
  //    （此时后台线程已停，直接刷即可）
  //    注意：先把 mem_ 换成一张新的空表，再刷旧表——
  //    否则 FlushImmutable → MaybeClearWAL 会读到一个已被 move 走的空 mem_。
  if (mem_->ApproximateMemoryUsage() > 0) {
    std::unique_ptr<MemTable> to_flush = std::move(mem_);
    mem_ = std::make_unique<MemTable>();
    FlushImmutable(std::move(to_flush));
  }
}

Status Engine::Put(const Slice& key, const Slice& value) {
  // 分配全局版本号（原子，无需锁）
  uint64_t seq = seq_++;

  // 1. 先写 WAL（带 seq，崩溃恢复时还原顺序）
  //    WAL 自身有内部缓冲，Append 是线程安全的（单线程写者模型下由锁保证）
  Status s;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    s = wal_->Append(RecordType::kPut, key, value, seq);
    if (!s.ok()) {
      return s;
    }
    // 2. 再写 MemTable（内存，最新数据，带同一 seq）
    mem_->Put(key, value, seq);
    // 3. 内存超阈值则切换：旧表丢进 immutable，换新表，唤醒后台线程
    if (mem_->ApproximateMemoryUsage() >= kMemTableSize) {
      immutable_.push_back(std::move(mem_));
      mem_ = std::make_unique<MemTable>();
    }
  }
  // 锁外唤醒，避免持锁 notify 的额外调度开销
  cv_.notify_one();

  return Status::OK();
}

Status Engine::Delete(const Slice& key) {
  // 分配全局版本号
  uint64_t seq = seq_++;

  Status s;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    // 1. 先写 WAL（记录这是一次删除，带 seq）
    s = wal_->Append(RecordType::kDelete, key, Slice(), seq);
    if (!s.ok()) {
      return s;
    }
    // 2. 写 tombstone 进 MemTable（删除标记，带同一 seq）
    mem_->Put(key, Slice(kTombstone), seq);
    // 3. 同样判断是否切换
    if (mem_->ApproximateMemoryUsage() >= kMemTableSize) {
      immutable_.push_back(std::move(mem_));
      mem_ = std::make_unique<MemTable>();
    }
  }
  cv_.notify_one();

  return Status::OK();
}

Status Engine::Get(const Slice& key, std::string* value) {
  // 1. 锁内先查内存表（mutable → immutable，从新到旧）
  //    内存表的 Get 只读跳表，但仍要持锁，防止与后台线程并发改 immutable 队列
  {
    std::lock_guard<std::mutex> lock(mutex_);

    // 1a. 先查 mutable（最新）
    if (mem_->Get(key, value)) {
      if (*value == kTombstone) {
        return Status::NotFound("key 不存在（已删除）");
      }
      return Status::OK();
    }

    // 1b. 再查 immutable（从最新到最旧）
    for (auto it = immutable_.rbegin(); it != immutable_.rend(); ++it) {
      if ((*it)->Get(key, value)) {
        if (*value == kTombstone) {
          return Status::NotFound("key 不存在（已删除）");
        }
        return Status::OK();
      }
    }
  }

  // 2. 锁内查 SSTable（GetFromSSTable 会改 table_cache_，必须持锁）
  std::lock_guard<std::mutex> lock(mutex_);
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
  // 手动 flush，语义是同步的：Flush 返回时，之前所有写入的数据
  // 都已落盘成 SSTable（调用方可以安全地读到，或关闭进程）。
  //
  // 实现：把当前 mutable 切进 immutable，然后等后台线程把队列刷空。
  //   - 切表这一步在锁内做，与 Put/Delete 的切换互斥；
  //   - 等待用 cv_ + 谓词 immutable_.empty()，后台线程每刷完一张会 notify。
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (mem_->ApproximateMemoryUsage() == 0) {
      // 当前没数据，但可能有在途的 immutable 没刷完，仍需等它刷空
      // （见下面的等待逻辑，空表时直接落到等待即可，不提前返回）。
    } else {
      immutable_.push_back(std::move(mem_));
      mem_ = std::make_unique<MemTable>();
    }
  }
  cv_.notify_one();

  // 等待后台线程把队列刷空（同步语义的关键）
  {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [this] { return immutable_.empty(); });
  }

  return Status::OK();
}

// 把一张 immutable 表刷成 SSTable（后台线程在锁外调用）。
//
// 锁粒度设计：manifest_ 是共享成员（AddFile 改 files_、Get 遍历 files()，
// next_file_number 读 next_file_number_），必须持锁访问。因此把「碰 manifest_」
// 的两步拆到锁内，只有纯磁盘 I/O（收集 KV + SSTable::Build）留在锁外：
//
//   锁内：拿 file_number + 登记 AddFile（快速，与 Get 的 files() 互斥）
//   锁外：遍历表收集 KV + SSTable::Build（耗时 I/O，不碰共享状态）
void Engine::FlushImmutable(std::unique_ptr<MemTable> table) {
  // 1. 用 MemTable 迭代器收集 (key, value)（已有序 + 去重）
  //    （锁外，只碰独占的表，不碰任何共享成员）
  std::vector<SSTable::KV> kvs;
  MemTable::Iterator it(table.get());
  while (it.Valid()) {
    SSTable::KV kv;
    kv.key = it.key().ToString();
    kv.value = it.value().ToString();
    kv.seq = it.seq();                        // 带上版本号
    kv.is_delete = (kv.value == kTombstone);  // 识别删除墓碑
    kvs.push_back(kv);
    it.Next();
  }
  if (kvs.empty()) {
    return;  // 空表无需刷盘（正常不会发生，防御一下）
  }

  // 2. 锁内拿号：分配新的 file_number 和输出路径
  uint64_t new_number;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    new_number = manifest_.next_file_number();
  }
  std::string path = SSTablePath(new_number);

  // 3. 锁外落盘：纯磁盘 I/O，写一个全新的 NNNN.sst，不碰共享状态
  Status s = SSTable::Build(path, kvs);
  if (!s.ok()) {
    return;
  }

  // 4. 锁内登记：往 Manifest 记一条 level=0 的新文件记录
  //    （AddFile 会改 files_ 并写 manifest.log，必须与 Get 的 files() 互斥）
  {
    std::lock_guard<std::mutex> lock(mutex_);
    FileMetaData meta;
    meta.level = 0;
    meta.file_number = new_number;
    meta.smallest = kvs.front().key;  // 首个 key
    meta.largest = kvs.back().key;    // 末个 key
    s = manifest_.AddFile(meta);
  }
  if (!s.ok()) {
    return;
  }

  // 5. 尝试清空 WAL（内部自己上锁，仅在 immutable 已空、mutable 也快满时）
  MaybeClearWAL();

  // 6. 触发合并（若 L0 达阈值）。MaybeScheduleCompact 内部会大量读写
  //    manifest_（files() 遍历、next_file_number、AddFile、RemoveFile），
  //    必须持锁与 Get 的 files() 遍历互斥。注意：它内部还有 Merge（磁盘
  //    I/O），所以这把锁会持有较久——这是当前「正确性优先」的取舍，
  //    若要进一步优化，应把 Merge 挪到锁外（需重构 Compaction 接口）。
  {
    std::lock_guard<std::mutex> lock(mutex_);
    Compaction::MaybeScheduleCompact(&manifest_, dir_);
  }
}

// 只在「immutable 队列已空、且当前 mutable 也接近满」时清空 WAL。
// 依据：此时所有早先的写都已经安全刷成 SSTable，WAL 里的记录不再需要。
void Engine::MaybeClearWAL() {
  // 整个判断 + 清空都在锁内完成：wal_->Clear() 内部会操作 WriteBatch（Flush
  // + Clear + 关文件重开），必须与 Put/Delete 里的 wal_->Append 互斥，否则
  // 两个线程并发读写同一个 batch_ 会数据竞争（实测会 segment fault）。
  std::lock_guard<std::mutex> lock(mutex_);
  // 队列空了，且 mutable 已接近阈值（意味着下一轮切换即将发生）
  if (immutable_.empty() &&
      mem_->ApproximateMemoryUsage() >= kMemTableSize / 2) {
    wal_->Clear();
  }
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


void Engine::FlusherLoop() {
  while (true) {
    std::unique_ptr<MemTable> to_flush;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait(lock, [this] { return stopping_ || !immutable_.empty(); });
      if (stopping_ && immutable_.empty()) return;
      to_flush = std::move(immutable_.front());
      immutable_.pop_front();
    }
    // 锁外执行真正的刷盘（收集 KV → Build → 写 Manifest → 清 WAL → 压缩）
    FlushImmutable(std::move(to_flush));

    // 每刷完一张就通知：让 Flush() 里「等队列空」的调用方有机会醒来检查
    cv_.notify_all();
  }
}

}  // namespace corekv



