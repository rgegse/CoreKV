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

Status WAL::Append(RecordType type, const Slice& key, const Slice& value,
                   uint64_t seq) {
  // 1. 先把这条操作攒进批量缓冲区
  if (type == RecordType::kPut) {
    batch_.Put(key.ToString(), value.ToString(), seq);
  } else {
    batch_.Delete(key.ToString(), seq);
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
    // body = [type(1)][key_len(4)][key][value_len(4)][value][seq(8)]
    const uint32_t length = 1 + 4 + key_len + 4 + value_len + 8;

    // 组装 body（type 之后的部分，供 CRC 校验）
    std::string body;
    body.resize(length);
    char* p = &body[0];
    p[0] = static_cast<char>(u.type);
    Encode32(p + 1, key_len);
    memcpy(p + 5, u.key.data(), key_len);
    Encode32(p + 5 + key_len, value_len);
    memcpy(p + 9 + key_len, u.value.data(), value_len);
    // seq 用 8 字节小端编码，写在 value 之后
    uint64_t seq = u.seq;
    char* sp = p + 9 + key_len + value_len;
    for (int i = 0; i < 8; ++i) {
      sp[i] = static_cast<char>((seq >> (8 * i)) & 0xff);
    }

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
    std::function<bool(RecordType, const Slice&, const Slice&, uint64_t)>
        callback) {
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
    // body = [type][key_len][key][value_len][value][seq(8)]
    if (5 + key_len + 4 + value_len + 8 != length) {
      return Status::Corruption("WAL 记录字段不匹配");
    }
    Slice key(body.data() + 5, key_len);
    Slice value(body.data() + 9 + key_len, value_len);
    // 解析 seq（8 字节小端）
    const char* sp = body.data() + 9 + key_len + value_len;
    uint64_t seq = 0;
    for (int i = 0; i < 8; ++i) {
      seq |= static_cast<uint64_t>(static_cast<unsigned char>(sp[i]))
             << (8 * i);
    }

    if (!callback(type, key, value, seq)) {
      break;
    }
  }
  return Status::OK();
}

Status WAL::Clear() {
  // 1. 先刷掉缓冲区里攒着还没落盘的批次（保证不丢最后一次写入）
  Status s = Flush();
  if (!s.ok()) {
    return s;
  }
  // 2. 清空缓冲区（Flush 成功后已经 Clear 过，这里防御性再清一次）
  batch_.Clear();
  // 3. 关闭旧文件，再用 "w+b" 截断重开（内容清空，file_ 保持可用）
  Close();
  file_ = std::fopen(filename_.c_str(), "w+b");
  if (file_ == nullptr) {
    return Status::IOError("WAL 清空后重开失败: " + filename_);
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
