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
  // seq 为版本号，崩溃恢复时用于还原写入顺序。
  // 返回 Status：kOk 表示已缓存（或已随批次落盘）。
  Status Append(RecordType type, const Slice& key, const Slice& value,
                uint64_t seq);

  // 读取并重放所有记录。callback 每条有效记录调用一次：
  //   callback(type, key, value, seq) -> 返回 false 表示提前停止
  // 返回 Status：kOk 表示全部重放完成，kCorruption 表示日志损坏
  Status Replay(
      std::function<bool(RecordType, const Slice&, const Slice&, uint64_t)>
          callback);

  // 强制把当前缓冲区里攒着的批次立即落盘（Engine flush 前调用）
  Status Flush();

  // 清空日志：先刷掉缓冲区残留，再把文件截断到 0 字节并重新打开。
  // 用于 flush 之后——数据已持久化到 SSTable，WAL 里的记录不再需要。
  Status Clear();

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
