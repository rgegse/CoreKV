// ============================================================================
// Manifest 实现 —— 请你手搓
//
// 架构已定（见 include/corekv/manifest.h），你只需填函数体。
//
// 记录编码格式（每条，全部小端）：
//   [op: 1B][level: 4B][file_number: 8B]
//   [smallest_len: 4B][smallest]
//   [largest_len: 4B][largest]
//
// 下面「基础工具函数」已为你保留，可直接用：
//   - Encode32(dst, v) / Decode32(src)：小端 4 字节编解码
//   - Encode64(dst, v) / Decode64(src)：小端 8 字节编解码
//
// 你要实现的业务函数（对照头文件）：
//   1. 构造函数：
//      - filename_ = filename
//      - 先用 fopen(filename, "r") 判断文件是否存在：
//        * 存在：关掉，再用 fopen(filename, "a+b") 打开（追加）
//        * 不存在：用 fopen(filename, "a+b") 创建
//      - 若 file_ 成功打开且文件已存在，调用 Recover() 恢复状态
//        （注意：Recover 前 file_ 必须已经是读写模式，因为 Recover 里要 fseek）
//   2. 析构函数：fclose(file_)
//   3. AppendOp(op, level, file_number, smallest, largest)：
//      组装一条记录，按上面格式 fwrite，再 fflush；失败返回 IOError
//   4. AddFile(meta)：更新 next_file_number_（取 max），调 AppendOp(kAdd, ...)
//   5. RemoveFile(file_number)：调 AppendOp(kRemove, level=0, ...)，key 范围留空
//   6. Recover()：fseek 回开头，循环读每条记录，根据 op 增删 files_，
//      并更新 next_file_number_；读到的尾部残缺记录丢弃，格式错返回 Corruption
//
// 关键提示：
//   - 每条记录的固定头是 1+4+8 = 13 字节，读这 13 字节才知道 smallest_len
//   - 用 fread 读，n==0 是 EOF，n < 期望字节数是尾部残缺（丢弃 break）
//   - RemoveFile 时从 files_ 里删掉 file_number 匹配的那条（用 erase）
// ============================================================================

#include "corekv/manifest.h"

#include <cstring>
#include <vector>

namespace corekv {

namespace {
// 小端 4 字节编解码
inline void Encode32(char* dst, uint32_t v) {
  dst[0] = static_cast<char>(v & 0xff);
  dst[1] = static_cast<char>((v >> 8) & 0xff);
  dst[2] = static_cast<char>((v >> 16) & 0xff);
  dst[3] = static_cast<char>((v >> 24) & 0xff);
}
inline uint32_t Decode32(const char* src) {
  return (static_cast<uint32_t>(static_cast<unsigned char>(src[0]))) |
         (static_cast<uint32_t>(static_cast<unsigned char>(src[1])) << 8) |
         (static_cast<uint32_t>(static_cast<unsigned char>(src[2])) << 16) |
         (static_cast<uint32_t>(static_cast<unsigned char>(src[3])) << 24);
}

// 小端 8 字节编解码
inline void Encode64(char* dst, uint64_t v) {
  for (int i = 0; i < 8; ++i) {
    dst[i] = static_cast<char>((v >> (8 * i)) & 0xff);
  }
}
inline uint64_t Decode64(const char* src) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) {
    v |= static_cast<uint64_t>(static_cast<unsigned char>(src[i])) << (8 * i);
  }
  return v;
}
}  // namespace

Manifest::Manifest(const std::string& filename) {
  filename_ = filename;
  FILE* probe = std::fopen(filename.c_str(), "r");
  const bool existed = (probe != nullptr);
  if (probe != nullptr) {
    std::fclose(probe);   // 探测完立即关掉，别占着文件
  }
  file_ = std::fopen(filename.c_str(), "a+b");

  // 3. 若文件原本就存在，恢复之前的状态
  if (existed) {
    Recover();
  }
}

Manifest::~Manifest() {
  if(file_ != nullptr)
  {
    std::fclose(file_);
    file_ = nullptr;
  }
}

Status Manifest::AppendOp(OpType op, int level, uint64_t file_number,
                          const std::string& smallest,
                          const std::string& largest) {
  if (file_ == nullptr) {
  return Status::IOError("Manifest 文件未打开: " + filename_);
  }
  char buf[8];
  std::string record;
// op
  record.push_back(static_cast<char>(op));

// level
  Encode32(buf, static_cast<uint32_t>(level));
  record.append(buf, 4);

// file_number
  Encode64(buf, file_number);
  record.append(buf, 8);

// smallest_len + smallest
  Encode32(buf, static_cast<uint32_t>(smallest.size()));
  record.append(buf, 4);
  record.append(smallest);   // string 直接 append 另一个 string

// largest_len + largest
  Encode32(buf, static_cast<uint32_t>(largest.size()));
  record.append(buf, 4);
  record.append(largest);

  size_t written = std::fwrite(record.data(), 1, record.size(), file_);
  if (written != record.size()) {
    return Status::IOError("Manifest 写入失败");
  }
  if (std::fflush(file_) != 0) {
  return Status::IOError("Manifest flush 失败");
  }
  return Status::OK();
}

Status Manifest::AddFile(const FileMetaData& meta) {
  // 1. 更新下一个可用编号（保证单调递增、不重号）
  if (meta.file_number + 1 > next_file_number_) {
    next_file_number_ = meta.file_number + 1;
  }

  // 2. 先写盘
  Status s = AppendOp(kAdd, meta.level, meta.file_number, meta.smallest,
                      meta.largest);
  if (!s.ok()) {
    return s;
  }

  // 3. 写盘成功，才更新内存（保持内存与磁盘一致）
  files_.push_back(meta);
  return Status::OK();
}

Status Manifest::RemoveFile(uint64_t file_number) {
  // 1. 先写盘
  Status s = AppendOp(kRemove, 0, file_number, "", "");
  if (!s.ok()) {
    return s;
  }

  // 2. 写盘成功，从内存里删掉匹配的那条
  for (auto it = files_.begin(); it != files_.end(); ++it) {
    if (it->file_number == file_number) {
      files_.erase(it);
      break;
    }
  }
  return Status::OK();
}

Status Manifest::Recover() {
  if( file_ == nullptr)
  {
    return Status::OK();
  }
  fseek(file_, 0, SEEK_SET);
  while(1)
  {
    // 读固定头 13 字节 [op 1B][level 4B][file_number 8B]
    char h[13];
    size_t n = std::fread(h, 1, 13, file_);
    if(n == 0)
    {
      break;          // EOF：正常读完
    }
    else if(n < 13)
    {
      break;          // 尾部残缺：头都没读全，丢弃
    }

    // 解析头里的三个定长字段
    uint8_t op = static_cast<uint8_t>(h[0]);
    uint32_t level = Decode32(h + 1);
    uint64_t file_number = Decode64(h + 5);

    // 读 smallest_len(4) + smallest
    char len_buf[4];
    if (std::fread(len_buf, 1, 4, file_) < 4) {
      break;          // 尾部残缺
    }
    uint32_t smallest_len = Decode32(len_buf);
    std::string smallest(smallest_len, '\0');
    if (smallest_len > 0 &&
        std::fread(&smallest[0], 1, smallest_len, file_) < smallest_len) {
      break;          // 尾部残缺
    }

    // 读 largest_len(4) + largest
    if (std::fread(len_buf, 1, 4, file_) < 4) {
      break;          // 尾部残缺
    }
    uint32_t largest_len = Decode32(len_buf);
    std::string largest(largest_len, '\0');
    if (largest_len > 0 &&
        std::fread(&largest[0], 1, largest_len, file_) < largest_len) {
      break;          // 尾部残缺
    }
    if (op == kAdd) {
    FileMetaData mod;
    mod.level = static_cast<int>(level);
    mod.file_number = file_number;
    mod.smallest = smallest;
    mod.largest = largest;
    files_.push_back(mod);
    // 更新 next_file_number_
    if (file_number + 1 > next_file_number_) {
      next_file_number_ = file_number + 1;
    }
    }else if (op == kRemove) {
      for (auto it = files_.begin(); it != files_.end(); ++it) {
        if (it->file_number == file_number) {
          files_.erase(it);
          break;
        }
      }
    } else {
      return Status::Corruption("Manifest 记录 op 非法");
    }

    }
  return Status::OK();
}

}  // namespace corekv
