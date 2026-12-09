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

    // 写 seq（8 字节小端）+ is_delete（1 字节）
    AppendUint64(&block, kvs[i].seq);
    block.push_back(kvs[i].is_delete ? '\1' : '\0');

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

  // 写 [index block][filter block][footer]
  uint64_t index_offset = file.size();
  file.append(index_block);

  // 构建布隆过滤器：把本表所有 key 的指纹记进位图。
  // 位图大小按 key 数量伸缩（kBloomBitsPerKey bit/key），避免 key 很多时
  // 位图被塞满导致误报率趋近 100%。
  BloomFilter filter(kBloomBitsPerKey, sorted_kvs.size());
  for (const KV& kv : sorted_kvs) {
    filter.Add(kv.key);
  }
  uint64_t filter_offset = file.size();
  const std::vector<uint8_t>& filter_data = filter.Data();
  // filter block：[bits 4B][位图 bytes...]
  // bits 必须显式落盘：读回时不能用 size*8 反推（字节数是向上取整的，
  // 反推出来的取模范围与构建时不一致，会让所有哈希位置错位）。
  AppendUint32(&file, filter.bits());
  file.append(reinterpret_cast<const char*>(filter_data.data()),
              filter_data.size());

  // Footer：[magic 8B][index_offset 8B][filter_offset 8B][filter_size 4B]
  // 共 28 字节。filter_offset 指向 filter block 起点（含 4B 的 bits 头）。
  file.append(kMagic, 8);
  AppendUint64(&file, index_offset);
  AppendUint64(&file, filter_offset);
  AppendUint32(&file, static_cast<uint32_t>(filter_data.size() + 4));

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

  // 3. 解析 Footer
  //    新格式 28 字节：[magic 8B][index_offset 8B][filter_offset 8B][filter_size 4B]
  //    老格式 16 字节：[magic 8B][index_offset 8B]（无 filter，退化为不查 filter）
  //
  //    判定顺序很重要：必须【先探新格式，再退回老格式】。
  //    若先按老格式读 size-16 处，新格式文件在那里是 index_offset 的中间字节，
  //    魔数校验会失败，导致整个文件被误判为非法。
  const char* file_end = table->file_content_.data() + size;
  const char* footer = nullptr;       // index block 的终点
  uint64_t index_offset = 0;
  uint64_t filter_offset = 0;
  uint32_t filter_size = 0;
  bool is_new_format = false;

  // 3a. 先尝试新格式（末尾 28 字节处应有 magic，且 filter 区域必须自洽）
  if (size >= 28) {
    const char* cand = file_end - 28;
    if (memcmp(cand, kMagic, 8) == 0) {
      uint64_t cand_index = ReadUint64(cand + 8);
      uint64_t cand_filter_off = ReadUint64(cand + 16);
      uint32_t cand_filter_size = ReadUint32(cand + 24);
      // 合法性：index 在数据区内、filter 紧跟 index 之后且不越过 footer
      if (cand_index < static_cast<uint64_t>(size - 28) &&
          cand_filter_off >= cand_index &&
          cand_filter_off + cand_filter_size <=
              static_cast<uint64_t>(size - 28)) {
        is_new_format = true;
        footer = cand;
        index_offset = cand_index;
        filter_offset = cand_filter_off;
        filter_size = cand_filter_size;
      }
    }
  }

  // 3b. 新格式不成立，退回老格式（末尾 16 字节处有 magic）
  if (!is_new_format) {
    const char* cand = file_end - 16;
    if (memcmp(cand, kMagic, 8) != 0) {
      return nullptr;  // 两种格式都不匹配，不是合法的 SSTable
    }
    footer = cand;
    index_offset = ReadUint64(cand + 8);
  }

  // 4. 解析 Index Block
  //    布局：[data blocks][index block][filter block][footer]
  //    所以 index 的终点是 filter_offset（新格式）或 footer（老格式）。
  //    若仍按老格式用 footer 当终点，会把 filter 区域当 index 解析，读出垃圾长度。
  const char* idx_ptr = table->file_content_.data() + index_offset;
  const char* idx_end = is_new_format
                            ? table->file_content_.data() + filter_offset
                            : footer;
  while (idx_ptr < idx_end) {
    uint32_t key_len = ReadUint32(idx_ptr);
    // 越界保护：key_len 必须能落在 idx_end 之内，否则文件已损坏
    if (idx_ptr + 4 + key_len + 8 > idx_end) {
      return nullptr;
    }
    idx_ptr += 4;
    std::string last_key(idx_ptr, key_len);
    idx_ptr += key_len;
    uint64_t offset = ReadUint64(idx_ptr);
    idx_ptr += 8;
    table->index_.push_back({last_key, static_cast<size_t>(offset)});
  }

  // 4b. 解析 Filter Block（老格式文件跳过，has_filter_ 保持 false）
  //     布局：[bits 4B][位图 bytes...]，filter_size 含 4B 头
  if (filter_size > 4) {
    const char* fp = table->file_content_.data() + filter_offset;
    uint32_t bits = ReadUint32(fp);
    table->filter_ = BloomFilter::FromData(
        kBloomBitsPerKey, bits,
        reinterpret_cast<const uint8_t*>(fp + 4), filter_size - 4);
    table->has_filter_ = true;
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

    // 读 seq（8 字节）+ is_delete（1 字节）
    if (p + 9 > data_end) {
      return Status::Corruption("SSTable block 缺少 seq/delete 字段");
    }
    uint64_t seq = ReadUint64(p);
    p += 8;
    bool is_delete = (*p != '\0');
    p += 1;

    out->keys.push_back(key);
    out->values.push_back(value);
    out->seqs.push_back(seq);
    out->is_deletes.push_back(is_delete);
    last_key = key;
  }
  return Status::OK();
}

bool SSTable::Get(const Slice& key, std::string* value) const {
  uint64_t seq;
  bool is_delete;
  return Get(key, value, &seq, &is_delete);
}

bool SSTable::Get(const Slice& key, std::string* value, uint64_t* seq,
                  bool* is_delete) const {
  // 0. 先查布隆过滤器：filter 说「一定没有」就直接返回 false，
  //    省掉后续的二分定位 + 块内线性扫描（读放大的主要来源）。
  //    布隆过滤器没有假阴性：filter 说不存在，就一定不存在，可安全跳过。
  //    假阳性（filter 说可能有、实际没有）只会多走一次正常查找，不影响正确性。
  //    老格式文件没有 filter（has_filter_ == false），跳过这一步。
  if (has_filter_ && !filter_.MayContain(key)) {
    return false;
  }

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
      if (seq) *seq = block.seqs[i];
      if (is_delete) *is_delete = block.is_deletes[i];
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
  seq_ = table_->blocks_[0].seqs[0];
  is_delete_ = table_->blocks_[0].is_deletes[0];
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
    seq_ = table_->blocks_[block_idx_].seqs[offset_in_block_];
    is_delete_ = table_->blocks_[block_idx_].is_deletes[offset_in_block_];
  } else {
    // 当前块结束，进入下一块
    ++block_idx_;
    offset_in_block_ = 0;
    if (Valid()) {
      key_ = table_->blocks_[block_idx_].keys[0];
      value_ = table_->blocks_[block_idx_].values[0];
      seq_ = table_->blocks_[block_idx_].seqs[0];
      is_delete_ = table_->blocks_[block_idx_].is_deletes[0];
    }
  }
}

Slice SSTable::Iterator::key() const { return Slice(key_); }
Slice SSTable::Iterator::value() const { return Slice(value_); }
uint64_t SSTable::Iterator::seq() const { return seq_; }
bool SSTable::Iterator::is_delete() const { return is_delete_; }

}  // namespace corekv
