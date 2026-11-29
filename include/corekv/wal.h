// ============================================================================
// WAL：Write-Ahead Log（预写日志）
//
// 为什么需要它：写入流程是「先写 MemTable（内存）→ 满了才刷成 SSTable（磁盘）」。
// 如果进程在「内存有数据、但还没刷盘」时崩溃，这些数据就丢了。WAL 解决这个：
//   - 每次写 MemTable 之前，先把这条操作追加到 WAL 日志文件里
//   - 崩溃重启后，重放 WAL 日志，把丢失的写入恢复到 MemTable
//   - 只有当 MemTable 成功刷成 SSTable 后，对应的 WAL 才可删除
//
// 关键细节：
//   - 写 WAL 必须 fflush 落盘（否则系统崩溃时日志也在 page cache 里丢了）
//   - 每条记录格式：[CRC32(4) | 长度(4) | 类型(1) | key_len(4) | key | value_len(4) | value]
//   - 本实现用 CRC32 校验完整性（损坏的尾部记录直接丢弃，视为未提交）
//   - 支持批量写：内部用 WriteBatch 攒操作，达到阈值后一次性落盘，
//     减少 fflush 次数，提升写吞吐
// ============================================================================

#pragma once

#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>

#include "corekv/slice.h"
#include "corekv/status.h"
#include "corekv/writebatch.h"

namespace corekv {

class WAL {
 public:
  explicit WAL(const std::string& filename);
  ~WAL();

  WAL(const WAL&) = delete;
  WAL& operator=(const WAL&) = delete;

  // 追加一条记录到批量缓冲区；当缓冲区达到阈值时自动落盘（fflush）。
  // 返回 Status：kOk 表示已缓存（或已随批次落盘）。
  Status Append(RecordType type, const Slice& key, const Slice& value);

  // 读取并重放所有记录。callback 每条有效记录调用一次：
  //   callback(type, key, value) -> 返回 false 表示提前停止
  // 返回 Status：kOk 表示全部重放完成，kCorruption 表示日志损坏
  Status Replay(std::function<bool(RecordType, const Slice&, const Slice&)>
                    callback);

  // 强制把当前缓冲区里攒着的批次立即落盘（Engine flush 前调用）
  Status Flush();

  // 关闭文件（析构时也会调用）
  void Close();

 private:
  std::string filename_;
  FILE* file_;         // 用 C 标准库 FILE*（MSYS2 下比 POSIX fd 更可靠）
  WriteBatch batch_;   // 批量写缓冲区：攒操作，够一批再落盘

  // 计算 CRC32（用标准多项式）
  static uint32_t Crc32(const char* data, size_t n);

  // 批次大小阈值：攒满这么多个操作就自动落盘
  static const size_t kBatchSize = 100000;
};

}  // namespace corekv
