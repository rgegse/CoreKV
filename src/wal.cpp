// ============================================================================
// WAL 实现 —— 请你手搓
//
// 架构已定（见 include/corekv/wal.h），你只需填业务逻辑函数体。
//
// 记录编码格式（全部小端序）：
//   [CRC32: 4B][length: 4B][type: 1B][key_len: 4B][key][value_len: 4B][value]
//   - length = 1 + 4 + key_len + 4 + value_len（即 type 之后的字节数）
//   - CRC32 覆盖 length 及其之后的所有字节（不含 CRC 本身）
//
// 重要实现细节：
//   - 用 C 标准库 FILE*（本项目踩过坑：MSYS2 下 POSIX fd 读取异常，改用 FILE*）
//   - 写完后必须 fflush 落盘，保证崩溃时日志真正持久化
//
// 下面「基础工具函数」已为你保留，可直接用：
//   - Encode32(dst, v) / Decode32(src)：小端 4 字节编码/解码（匿名命名空间）
//   - WAL::Crc32(data, n)：查表法 CRC32（已实现好）
//
// 你要实现的业务函数（对照头文件）：
//   1. 构造函数：filename_ = filename，用 fopen(filename, "a+b") 打开
//      （读写 + 追加，不存在则创建），失败 file_ 为 nullptr
//   2. 析构函数：Close()
//   3. Append(type, key, value)：组装 body 和 CRC，写 [crc][length][body]，
//      最后 fflush；任一步失败返回 IOError
//   4. Replay(callback)：fseek 回开头，循环读每条记录，校验 CRC，
//      解析出 type/key/value 调 callback；尾部残缺记录丢弃，损坏返回 Corruption
//   5. Close()：fclose 并置 file_ 为 nullptr
// ============================================================================

#include "corekv/wal.h"

#include <cstring>

namespace corekv {

namespace {
// 编码 uint32 为小端 4 字节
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
}  // namespace

uint32_t WAL::Crc32(const char* data, size_t n) {
  // 查表法 CRC32（IEEE 802.3 多项式 0xEDB88320）
  static uint32_t table[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int j = 0; j < 8; ++j) {
        c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      }
      table[i] = c;
    }
    init = true;
  }
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; ++i) {
    crc = table[(crc ^ static_cast<unsigned char>(data[i])) & 0xff] ^
          (crc >> 8);
  }
  return crc ^ 0xFFFFFFFFu;
}

WAL::WAL(const std::string& filename) : filename_(filename), file_(nullptr) {
  // 以「读写 + 追加」方式打开；不存在则创建
  file_ = std::fopen(filename.c_str(), "a+b");
}

WAL::~WAL() {
  // 析构前把缓冲区里攒着还没落盘的批次刷掉，避免数据丢失
  Flush();
  Close();
}

Status WAL::Append(RecordType type, const Slice& key, const Slice& value) {
  // 1. 先把这条操作攒进批量缓冲区
  if (type == RecordType::kPut) {
    batch_.Put(key.ToString(), value.ToString());
  } else {
    batch_.Delete(key.ToString());
  }

  // 2. 缓冲区满（达到阈值）则落盘一批
  if (batch_.size() >= kBatchSize) {
    return Flush();
  }
  return Status::OK();
}

Status WAL::Flush() {
  // 缓冲区为空，无需刷盘
  if (batch_.size() == 0) {
    return Status::OK();
  }
  if (file_ == nullptr) {
    return Status::IOError("WAL 文件未打开: " + filename_);
  }

  // 逐条编码写入（数据先写进 FILE* 的缓冲区，很快）
  const std::vector<WriteBatch::Op>& ops = batch_.data();
  for (const auto& u : ops) {
    const uint32_t key_len = static_cast<uint32_t>(u.key.size());
    const uint32_t value_len = static_cast<uint32_t>(u.value.size());
    const uint32_t length = 1 + 4 + key_len + 4 + value_len;

    // 组装 body（type 之后的部分，供 CRC 校验）
    std::string body;
    body.resize(length);
    char* p = &body[0];
    p[0] = static_cast<char>(u.type);
    Encode32(p + 1, key_len);
    memcpy(p + 5, u.key.data(), key_len);
    Encode32(p + 5 + key_len, value_len);
    memcpy(p + 9 + key_len, u.value.data(), value_len);

    // CRC 覆盖 [length 字段 + body]
    char len_buf[4];
    Encode32(len_buf, length);
    std::string crc_input;
    crc_input.append(len_buf, 4);
    crc_input.append(body);
    uint32_t crc = Crc32(crc_input.data(), crc_input.size());

    // 写 [crc][length][body]
    char crc_buf[4];
    Encode32(crc_buf, crc);
    if (std::fwrite(crc_buf, 1, 4, file_) != 4 ||
        std::fwrite(len_buf, 1, 4, file_) != 4 ||
        std::fwrite(body.data(), 1, body.size(), file_) != body.size()) {
      return Status::IOError("WAL 写入失败");
    }
  }

  // 关键：fflush 落盘，保证崩溃时日志真正持久化（整批只刷一次）
  if (std::fflush(file_) != 0) {
    return Status::IOError("WAL flush 失败");
  }

  // 落盘成功后清空缓冲区（关键：否则会重复写已写过的数据）
  batch_.Clear();
  return Status::OK();
}

Status WAL::Replay(
    std::function<bool(RecordType, const Slice&, const Slice&)> callback) {
  if (file_ == nullptr) {
    return Status::OK();
  }
  // 回到文件开头读
  std::fseek(file_, 0, SEEK_SET);

  const size_t kHeaderSize = 8;
  char header[kHeaderSize];
  while (true) {
    size_t n = std::fread(header, 1, kHeaderSize, file_);
    if (n == 0) break;            // EOF
    if (n < kHeaderSize) break;   // 尾部不足完整头，丢弃

    uint32_t crc = Decode32(header);
    uint32_t length = Decode32(header + 4);
    if (length == 0 || length > 1u << 20) {
      return Status::Corruption("WAL 记录长度异常");
    }

    std::string body(length, '\0');
    size_t bn = std::fread(&body[0], 1, length, file_);
    if (bn < length) {
      break;  // 尾部记录不完整，丢弃
    }

    // 校验 CRC
    std::string crc_input;
    crc_input.append(header + 4, 4);
    crc_input.append(body);
    uint32_t expect = Crc32(crc_input.data(), crc_input.size());
    if (expect != crc) {
      return Status::Corruption("WAL CRC 校验失败");
    }

    // 解析字段
    RecordType type = static_cast<RecordType>(body[0]);
    uint32_t key_len = Decode32(body.data() + 1);
    uint32_t value_len = Decode32(body.data() + 5 + key_len);
    if (5 + key_len + 4 + value_len != length) {
      return Status::Corruption("WAL 记录字段不匹配");
    }
    Slice key(body.data() + 5, key_len);
    Slice value(body.data() + 9 + key_len, value_len);

    if (!callback(type, key, value)) {
      break;
    }
  }
  return Status::OK();
}

void WAL::Close() {
  if (file_ != nullptr) {
    std::fclose(file_);
    file_ = nullptr;
  }
}

}  // namespace corekv
