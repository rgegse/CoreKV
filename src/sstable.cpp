// ============================================================================
// SSTable 实现 —— 请你手搓
//
// 架构已定（见 include/corekv/sstable.h），你只需填业务逻辑函数体。
//
// 编码细节（全部小端序）：
//
// 【Data Block 布局】
//   每条记录：[shared_len: varint32][non_shared_len: varint32]
//            [value_len: varint32][key_suffix: non_shared_len 字节]
//            [value: value_len 字节]
//   块末尾：[restart_count: uint32][restarts: uint32 × restart_count]
//           （每个重启点记录其记录在块内的字节偏移）
//
// 【Index Block 布局】（简化：直接存每个 block 的 [last_key_len][last_key][offset]）
//
// 【Footer】末尾固定 16 字节：
//   [magic: 8B "COREKV01"][index_block_offset: uint64]
//
// 前缀压缩：写每条记录时，和「上一条完整 key」比较，算出共同前缀长度
// shared_len；重启点处 shared_len 强制为 0（key 完整存）。
//
// 下面「基础工具函数」已为你保留，可直接用：
//   - AppendVarint32(dst, v) / GetVarint32(p, limit, &v)：varint 编解码
//   - AppendUint32/AppendUint64/ReadUint32/ReadUint64：定长整型编解码
//   - kRestartInterval = 16（每 16 条记录一个重启点）
//   - kMagic = "COREKV01"（Footer 魔数）
//
// 你要实现的业务函数（对照头文件）：
//   1. EncodeBlock(kvs, begin, end)：编码一个 Data Block（前缀压缩 + 重启点）
//   2. Build(filename, sorted_kvs, block_size)：切分记录 → 逐块编码 →
//      生成 Index Block → 拼 Footer → 落盘
//   3. Open(filename)：读入整个文件 → 解析 Footer → 解析 Index → 解码所有 Block
//   4. DecodeBlock(block_data, *out)：解析一个 Data Block 的所有记录
//   5. Get(key, *value)：二分定位 block → block 内查找 key
//   6. FirstKey()/LastKey()
//   7. 迭代器：遍历所有 block 的所有 key/value
// ============================================================================

#include "corekv/sstable.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace corekv {

namespace {

// ---------- varint32 编码（类似 protobuf，减少小整数占用） ----------
void AppendVarint32(std::string* dst, uint32_t v) {
  while (v >= 0x80) {
    dst->push_back(static_cast<char>((v & 0x7f) | 0x80));
    v >>= 7;
  }
  dst->push_back(static_cast<char>(v));
}

const char* GetVarint32(const char* p, const char* limit, uint32_t* value) {
  uint32_t result = 0;
  for (uint32_t shift = 0; shift <= 28 && p < limit; shift += 7) {
    uint32_t byte = static_cast<unsigned char>(*p);
    p++;
    if (byte & 0x80) {
      result |= ((byte & 0x7f) << shift);
    } else {
      result |= (byte << shift);
      *value = result;
      return p;
    }
  }
  return nullptr;  // 解析失败
}

void AppendUint32(std::string* dst, uint32_t v) {
  dst->push_back(static_cast<char>(v & 0xff));
  dst->push_back(static_cast<char>((v >> 8) & 0xff));
  dst->push_back(static_cast<char>((v >> 16) & 0xff));
  dst->push_back(static_cast<char>((v >> 24) & 0xff));
}

void AppendUint64(std::string* dst, uint64_t v) {
  for (int i = 0; i < 8; ++i) {
    dst->push_back(static_cast<char>((v >> (8 * i)) & 0xff));
  }
}

uint32_t ReadUint32(const char* p) {
  return (static_cast<uint32_t>(static_cast<unsigned char>(p[0]))) |
         (static_cast<uint32_t>(static_cast<unsigned char>(p[1])) << 8) |
         (static_cast<uint32_t>(static_cast<unsigned char>(p[2])) << 16) |
         (static_cast<uint32_t>(static_cast<unsigned char>(p[3])) << 24);
}

uint64_t ReadUint64(const char* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) {
    v |= static_cast<uint64_t>(static_cast<unsigned char>(p[i])) << (8 * i);
  }
  return v;
}

constexpr int kRestartInterval = 16;  // 每 16 条记录设一个重启点
const char kMagic[8] = {'C', 'O', 'R', 'E', 'K', 'V', '0', '1'};

}  // namespace

// 编码一个 Data Block（含前缀压缩 + 重启点），返回编码后的字节串
static std::string EncodeBlock(const std::vector<SSTable::KV>& kvs,
                               size_t begin, size_t end) {
  std::string block;
  std::string last_key;            // 上一条完整 key（用于计算共享前缀）
  std::vector<uint32_t> restarts;  // 记录每个重启点的字节偏移

  for (size_t i = begin; i < end; ++i) {
    // 每 kRestartInterval 条设一个重启点
    const bool is_restart = ((i - begin) % kRestartInterval == 0);
    if (is_restart) {
      restarts.push_back(static_cast<uint32_t>(block.size()));
    }

    const std::string& key = kvs[i].key;
    const std::string& value = kvs[i].value;

    // 计算与上一条 key 的共享前缀长度
    size_t shared = 0;
    if (!is_restart) {
      size_t max_shared = std::min(key.size(), last_key.size());
      while (shared < max_shared && key[shared] == last_key[shared]) {
        ++shared;
      }
    }

    size_t non_shared = key.size() - shared;

    // 写三个 varint 长度 + 后缀 + value
    AppendVarint32(&block, static_cast<uint32_t>(shared));
    AppendVarint32(&block, static_cast<uint32_t>(non_shared));
    AppendVarint32(&block, static_cast<uint32_t>(value.size()));
    block.append(key.data() + shared, non_shared);  // 只存后缀
    block.append(value.data(), value.size());

    last_key = key;  // 更新"上一条 key"供下次比较
  }

  // 块末尾：写各重启点偏移，最后写重启点数量（count 放最后，与解码端一致）
  for (uint32_t r : restarts) {
    AppendUint32(&block, r);
  }
  AppendUint32(&block, static_cast<uint32_t>(restarts.size()));

  return block;
}


Status SSTable::Build(const std::string& filename,
                      const std::vector<KV>& sorted_kvs, size_t block_size) {
  if (sorted_kvs.empty()) {
    return Status::InvalidArgument("SSTable: 空数据无法构建");
  }

  std::string file;          // ← 内存缓冲区，累积所有内容
  std::string index_block;   // 累积索引条目
  std::string last_key_of_block;

  size_t i = 0;
  while (i < sorted_kvs.size()) {
    size_t approx_count = std::max<size_t>(1, block_size / 64);
    size_t end = std::min(i + approx_count, sorted_kvs.size());

    std::string block = EncodeBlock(sorted_kvs, i, end);

    // 记录本块的起始偏移和 last key 到 index
    uint64_t offset = file.size();
    last_key_of_block = sorted_kvs[end - 1].key;

    // index 条目：[last_key_len(4)][last_key][block_offset(8)]
    std::string idx_entry;
    AppendUint32(&idx_entry, static_cast<uint32_t>(last_key_of_block.size()));
    idx_entry.append(last_key_of_block);
    AppendUint64(&idx_entry, offset);
    index_block.append(idx_entry);

    file.append(block);   // ← 改成往 file 里 append，不是 filename
    i = end;
  }

  // 写 [index block][footer]
  uint64_t index_offset = file.size();
  file.append(index_block);

  // Footer：[magic 8B][index_offset 8B]
  file.append(kMagic, 8);
  AppendUint64(&file, index_offset);

  // 最后才用 filename 打开文件写入
  FILE* f = std::fopen(filename.c_str(), "wb");
  if (f == nullptr) {
    return Status::IOError("SSTable: 无法创建文件 " + filename);
  }
  size_t written = std::fwrite(file.data(), 1, file.size(), f);
  std::fclose(f);
  if (written != file.size()) {
    return Status::IOError("SSTable: 写入不完整");
  }
  return Status::OK();
}


std::shared_ptr<SSTable> SSTable::Open(const std::string& filename) {
  // 1. 打开文件（只读二进制）
  FILE* f = std::fopen(filename.c_str(), "rb");
  if (f == nullptr) {
    return nullptr;
  }

  // 2. 读整个文件到内存
  std::fseek(f, 0, SEEK_END);
  long size = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  std::string content(size, '\0');
  size_t n = std::fread(&content[0], 1, size, f);
  std::fclose(f);

  if (n != static_cast<size_t>(size) || size < 16) {
    return nullptr;  // 读失败或文件太小（连 Footer 都没有）
  }

  auto table = std::make_shared<SSTable>();
  table->file_content_ = std::move(content);

  // 3. 解析 Footer（末尾 16 字节）
  const char* footer = table->file_content_.data() + size - 16;
  if (memcmp(footer, kMagic, 8) != 0) {
    return nullptr;  // 魔数不匹配，不是合法的 SSTable
  }
  uint64_t index_offset = ReadUint64(footer + 8);

  // 4. 解析 Index Block
  const char* idx_ptr = table->file_content_.data() + index_offset;
  const char* idx_end = footer;  // index block 到 footer 为止
  while (idx_ptr < idx_end) {
    uint32_t key_len = ReadUint32(idx_ptr);
    idx_ptr += 4;
    std::string last_key(idx_ptr, key_len);
    idx_ptr += key_len;
    uint64_t offset = ReadUint64(idx_ptr);
    idx_ptr += 8;
    table->index_.push_back({last_key, static_cast<size_t>(offset)});
  }

  // 5. 解码所有 Data Block
  for (size_t b = 0; b < table->index_.size(); ++b) {
    size_t block_begin = table->index_[b].second;
    size_t block_end = (b + 1 < table->index_.size())
                           ? table->index_[b + 1].second
                           : index_offset;
    Slice block_data(table->file_content_.data() + block_begin,
                     block_end - block_begin);
    Block block;
    if (!DecodeBlock(block_data, &block).ok()) {
      return nullptr;
    }
    table->blocks_.push_back(std::move(block));
  }

  // 6. 记录首尾 key
  if (!table->blocks_.empty() && !table->blocks_[0].keys.empty()) {
    table->first_key_ = table->blocks_[0].keys[0];
    table->last_key_ = table->blocks_.back().keys.back();
  }
  return table;
}


Status SSTable::DecodeBlock(const Slice& block_data, Block* out) {
  const char* p = block_data.data();
  const char* limit = block_data.data() + block_data.size();

  // 先读块末尾的重启点信息
  if (block_data.size() < 4) {
    return Status::Corruption("SSTable block 过短");
  }
  const char* footer = limit - 4;
  uint32_t restart_count = ReadUint32(footer);
  // 重启点数组紧邻 restart_count 之前
  const char* restart_start = footer - 4 * restart_count;
  if (restart_start < p) {
    return Status::Corruption("SSTable block 重启点越界");
  }
  // 数据区：[p, restart_start)
  const char* data_end = restart_start;

  std::string last_key;
  while (p < data_end) {
    uint32_t shared, non_shared, value_len;
    p = GetVarint32(p, data_end, &shared);
    if (p == nullptr) break;
    p = GetVarint32(p, data_end, &non_shared);
    if (p == nullptr) break;
    p = GetVarint32(p, data_end, &value_len);
    if (p == nullptr) break;

    if (p + non_shared + value_len > data_end) {
      return Status::Corruption("SSTable block 记录越界");
    }

    // key = 上一条 key 的前 shared 字节 + 本条后缀
    std::string key = last_key.substr(0, shared);
    key.append(p, non_shared);
    p += non_shared;
    std::string value(p, value_len);
    p += value_len;

    out->keys.push_back(key);
    out->values.push_back(value);
    last_key = key;
  }
  return Status::OK();
}

bool SSTable::Get(const Slice& key, std::string* value) const {
  // 二分定位到第一个 last_key >= key 的块
  auto it = std::lower_bound(
      index_.begin(), index_.end(), key,
      [](const std::pair<std::string, size_t>& elem, const Slice& k) {
        return elem.first < k.ToString();  // last_key < 目标 key
      });

  if (it == index_.end()) {
    return false;  // 目标 key 比所有块的 last_key 都大，不存在
  }

  size_t block_idx = it - index_.begin();
  const Block& block = blocks_[block_idx];

  // 在目标块内线性查找
  for (size_t i = 0; i < block.keys.size(); ++i) {
    if (block.keys[i] == key.ToString()) {
      *value = block.values[i];
      return true;
    }
  }
  return false;
}


Slice SSTable::FirstKey() const {
  return Slice(first_key_);
}

Slice SSTable::LastKey() const {
  return Slice(last_key_);
}

// ---------------------------------------------------------------------------
// 迭代器
// ---------------------------------------------------------------------------
SSTable::Iterator::Iterator(const SSTable* table)
    : table_(table), block_idx_(0), offset_in_block_(0) {
  if (table_->blocks_.empty()) {
    block_idx_ = table_->blocks_.size();  // 空表
    return;
  }
  key_ = table_->blocks_[0].keys[0];
  value_ = table_->blocks_[0].values[0];
}

bool SSTable::Iterator::Valid() const {
  return block_idx_ < table_->blocks_.size();
}

void SSTable::Iterator::Next() {
  if (!Valid()) return;
  ++offset_in_block_;
  if (offset_in_block_ < table_->blocks_[block_idx_].keys.size()) {
    key_ = table_->blocks_[block_idx_].keys[offset_in_block_];
    value_ = table_->blocks_[block_idx_].values[offset_in_block_];
  } else {
    // 当前块结束，进入下一块
    ++block_idx_;
    offset_in_block_ = 0;
    if (Valid()) {
      key_ = table_->blocks_[block_idx_].keys[0];
      value_ = table_->blocks_[block_idx_].values[0];
    }
  }
}

Slice SSTable::Iterator::key() const { return Slice(key_); }
Slice SSTable::Iterator::value() const { return Slice(value_); }

}  // namespace corekv
