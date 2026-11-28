// ============================================================================
// MemTable 实现 —— 请你手搓
//
// 架构已定（见 include/corekv/memtable.h），你只需填业务逻辑函数体。
//
// 内部 key 编码格式（重要，所有读写都围绕它）：
//   [user_key_len(4) | user_key | seq(8，降序) | value_len(4) | value]
//   - seq 降序编码：存 ~seq，这样同一 user_key 里 seq 最大（最新）的排最前
//   - 查找时 Seek 到 [key_len|key] 前缀，命中的第一条就是最新版本
//
// 下面「基础工具函数」（匿名命名空间里）已为你保留，可直接用：
//   - Encode32(dst, v) / Decode32(p)：小端 4 字节编码/解码
//   - EncodeSeqDesc(dst, v) / DecodeSeqDesc(p)：seq 降序编码/解码
//
// 你要实现的业务函数（对照头文件）：
//   1. 构造函数：table_(&arena_) 初始化、sequence_ 置 0
//   2. EncodeKey(user_key, seq, value)：按上面格式拼出内部 key 字符串
//   3. Put(key, value)：EncodeKey(key, sequence_++, value) 后 table_.Insert
//   4. Get(key, *value)：构造 [key_len|key] 前缀，Seek 后校验是否匹配该 key，
//      匹配则跳过 seq 解析出 value 写入 *value 并返回 true，否则 false
//   5. ApproximateMemoryUsage()：返回 arena_.MemoryUsage()
//   6. 迭代器：构造时 SeekToFirst；Next 时跳过所有同 key 的旧版本；
//      key()/value() 从内部 key 里解析出 user_key 和 value
// ============================================================================

#include "corekv/memtable.h"

#include <cstring>

namespace corekv {

namespace {
inline void Encode32(std::string* dst, uint32_t v) {
  dst->push_back(static_cast<char>(v & 0xff));
  dst->push_back(static_cast<char>((v >> 8) & 0xff));
  dst->push_back(static_cast<char>((v >> 16) & 0xff));
  dst->push_back(static_cast<char>((v >> 24) & 0xff));
}

inline uint32_t Decode32(const char* p) {
  return (static_cast<uint32_t>(static_cast<unsigned char>(p[0]))) |
         (static_cast<uint32_t>(static_cast<unsigned char>(p[1])) << 8) |
         (static_cast<uint32_t>(static_cast<unsigned char>(p[2])) << 16) |
         (static_cast<uint32_t>(static_cast<unsigned char>(p[3])) << 24);
}

// 8 字节降序编码：存 ~v，保证 seq 大的排前面
inline void EncodeSeqDesc(std::string* dst, uint64_t v) {
  uint64_t x = ~v;
  for (int i = 0; i < 8; ++i) {
    dst->push_back(static_cast<char>((x >> (8 * i)) & 0xff));
  }
}

inline uint64_t DecodeSeqDesc(const char* p) {
  uint64_t x = 0;
  for (int i = 0; i < 8; ++i) {
    x |= static_cast<uint64_t>(static_cast<unsigned char>(p[i])) << (8 * i);
  }
  return ~x;
}
}  // namespace

MemTable::MemTable():table_(&arena_),sequence_ (0){

}

std::string MemTable::EncodeKey(const Slice& user_key, uint64_t seq,
                                const Slice& value) {
  std::string result;
  result.reserve(12 + user_key.size() + value.size());  // 预分配，减少重分配

  Encode32(&result, static_cast<uint32_t>(user_key.size()));  // [key_len(4)]
  result.append(user_key.data(), user_key.size());            // [key]
  EncodeSeqDesc(&result, seq);                                // [seq 降序(8)]
  Encode32(&result, static_cast<uint32_t>(value.size()));     // [value_len(4)]
  result.append(value.data(), value.size());                  // [value]

  return result;
}


void MemTable::Put(const Slice& key, const Slice& value) {
  std::string encoded = EncodeKey(key, sequence_++, value);
  table_.Insert(encoded);
}

bool MemTable::Get(const Slice& key, std::string* value) const {
  std::string prefix;
  Encode32(&prefix, static_cast<uint32_t>(key.size()));
  prefix.append(key.data(), key.size());

  SkipList::Iterator it(&table_);
  it.Seek(prefix);

  if (it.Valid()) {
    Slice encoded = it.key();  // 命中的内部 key（完整编码）
    if (encoded.size() >= 4) {
      uint32_t key_len = Decode32(encoded.data());  // 读出 key 长度
      // 长度一致，且 key 内容也一致，才算真正命中
      if (key_len == key.size() &&
          memcmp(encoded.data() + 4, key.data(), key.size()) == 0) {
        // 匹配：跳过 [4(key_len) + key_len(key) + 8(seq)] 后解析 value
        const char* p = encoded.data() + 4 + key_len + 8;
        uint32_t value_len = Decode32(p);
        *value = std::string(p + 4, value_len);
        return true;
      }
    }
  }
  return false;
}


size_t MemTable::ApproximateMemoryUsage() const {
  return arena_.MemoryUsage();
}

// ---------------------------------------------------------------------------
// MemTable 迭代器：遍历时同一 user_key 只输出最新版本（跳过旧版本）
// ---------------------------------------------------------------------------
MemTable::Iterator::Iterator(const MemTable* table)
    : iter_(&table->table_) {
  iter_.SeekToFirst();
}

bool MemTable::Iterator::Valid() const { return iter_.Valid(); }

void MemTable::Iterator::Next() {
  // 记录当前 key，然后前进，跳过所有同 key 的旧版本
  last_key_ = key().ToString();
  iter_.Next();
  while (iter_.Valid() && key().ToString() == last_key_) {
    iter_.Next();
  }
}

Slice MemTable::Iterator::key() const {
  Slice encoded = iter_.key();
  uint32_t key_len = Decode32(encoded.data());
  return Slice(encoded.data() + 4, key_len);
}

Slice MemTable::Iterator::value() const {
  Slice encoded = iter_.key();
  uint32_t key_len = Decode32(encoded.data());
  const char* p = encoded.data() + 4 + key_len + 8;  // 跳过 key_len + key + seq
  uint32_t value_len = Decode32(p);
  return Slice(p + 4, value_len);
}

}  // namespace corekv
