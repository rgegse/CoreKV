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
