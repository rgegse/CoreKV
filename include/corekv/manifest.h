// ============================================================================
// Manifest：元数据清单（管理 SSTable 文件的结构信息）
//
// 为什么需要它：一个 LSM 数据库有多个 SSTable 文件，分属不同层级（L0/L1/...）。
// 进程崩溃重启后，光扫目录只能看到一堆 .sst 文件，但不知道：
//   - 每个文件属于哪一层
//   - L0 里文件的先后顺序（L0 文件 key 范围可能重叠，顺序很关键）
//   - 哪些文件是活跃的、哪些已被 compaction 合并该删除
// Manifest 就是把这些「结构信息」持久化下来，让数据库能精确还原存储结构。
//
// 工作机制（与 WAL 同思路，都是「追加写 + 回放」）：
//   - 每次结构变化，往 Manifest 文件尾部追加一条记录（新增/删除一个文件）
//   - 崩溃重启后，从头回放所有记录，还原出「当前最新的存储结构」
//   - WAL 管「数据」（put/delete 某个 key），Manifest 管「结构」（增删 SSTable）
//
// 记录编码格式（每条，全部小端）：
//   [op: 1B][level: 4B][file_number: 8B]
//   [smallest_len: 4B][smallest]
//   [largest_len: 4B][largest]
//   - op：1 = 新增（kAdd），2 = 删除（kRemove）
//   - smallest / largest：该文件的 key 范围（用于 compaction 时判断重叠）
// ============================================================================

#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "corekv/status.h"

namespace corekv {

// 一个 SSTable 文件的元数据
struct FileMetaData {
  int level = 0;         // 所属层级（L0、L1、L2 ...）
  uint64_t file_number = 0;  // 文件编号（对应 NNNN.sst）
  std::string smallest;  // 最小 key
  std::string largest;   // 最大 key
};

class Manifest {
 public:
  // 操作类型：新增 / 删除一个 SSTable 文件
  enum OpType {
    kAdd = 1,     // 新增文件
    kRemove = 2,  // 删除文件
  };

  // 构造时打开（或创建）manifest 文件，并可选地执行恢复
  // 若 manifest 文件已存在，会自动 Recover 出当前的文件列表
  explicit Manifest(const std::string& filename);

  ~Manifest();

  Manifest(const Manifest&) = delete;
  Manifest& operator=(const Manifest&) = delete;

  // 追加一条「新增文件」记录并落盘
  Status AddFile(const FileMetaData& meta);

  // 追加一条「删除文件」记录并落盘
  Status RemoveFile(uint64_t file_number);

  // 从头回放 manifest 文件，重建 file list 和 next_file_number
  // （内部会用 callback 逐条应用，你把解析逻辑写在这里）
  Status Recover();

  // 当前所有活跃的 SSTable 元数据（恢复后有效）
  const std::vector<FileMetaData>& files() const { return files_; }

  // 下一个可用的文件编号（恢复后有效）
  uint64_t next_file_number() const { return next_file_number_; }

 private:
  std::string filename_;
  FILE* file_;

  // 恢复出来的内存状态
  std::vector<FileMetaData> files_;
  uint64_t next_file_number_ = 1;

  // 追加一条原始操作记录（AddFile / RemoveFile 都会调用它）
  Status AppendOp(OpType op, int level, uint64_t file_number,
                  const std::string& smallest, const std::string& largest);
};

}  // namespace corekv
