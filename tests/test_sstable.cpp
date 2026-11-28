// ============================================================================
// SSTable 单元测试
// ============================================================================

#include <cstdio>
#include <string>
#include <vector>

#include "corekv/sstable.h"
#include "test_framework.h"

using corekv::SSTable;

static std::vector<SSTable::KV> MakeSortedKVs() {
  std::vector<SSTable::KV> kvs;
  for (int i = 0; i < 1000; ++i) {
    SSTable::KV kv;
    kv.key = "key_" + std::to_string(i);
    kv.value = "value_" + std::to_string(i);
    kvs.push_back(kv);
  }
  return kvs;
}

TEST(SSTable_BuildAndGet) {
  const std::string path = "test_sst.sst";
  std::remove(path.c_str());

  auto kvs = MakeSortedKVs();
  CHECK(SSTable::Build(path, kvs).ok());

  auto table = SSTable::Open(path);
  CHECK(table != nullptr);

  // 抽查
  std::string v;
  CHECK(table->Get("key_0", &v));
  CHECK_EQ(v, std::string("value_0"));
  CHECK(table->Get("key_999", &v));
  CHECK_EQ(v, std::string("value_999"));
  CHECK(table->Get("key_500", &v));
  CHECK_EQ(v, std::string("value_500"));
  CHECK(!table->Get("key_nonexistent", &v));

  std::remove(path.c_str());
}

TEST(SSTable_FirstLastKey) {
  const std::string path = "test_sst2.sst";
  std::remove(path.c_str());
  auto kvs = MakeSortedKVs();
  CHECK(SSTable::Build(path, kvs).ok());
  auto table = SSTable::Open(path);
  CHECK_EQ(table->FirstKey().ToString(), std::string("key_0"));
  CHECK_EQ(table->LastKey().ToString(), std::string("key_999"));
  std::remove(path.c_str());
}

TEST(SSTable_PrefixCompression) {
  // 测试前缀压缩：大量共享前缀的 key 能被正确编码和解码
  const std::string path = "test_sst3.sst";
  std::remove(path.c_str());

  std::vector<SSTable::KV> kvs;
  for (int i = 0; i < 500; ++i) {
    SSTable::KV kv;
    kv.key = "user:profile:data:" + std::to_string(i);  // 长共享前缀
    kv.value = "x";
    kvs.push_back(kv);
  }
  CHECK(SSTable::Build(path, kvs).ok());

  auto table = SSTable::Open(path);
  CHECK(table != nullptr);
  std::string v;
  CHECK(table->Get("user:profile:data:499", &v));
  CHECK_EQ(v, std::string("x"));
  CHECK(!table->Get("user:profile:data:999", &v));

  std::remove(path.c_str());
}

TEST(SSTable_Iterate) {
  const std::string path = "test_sst4.sst";
  std::remove(path.c_str());
  auto kvs = MakeSortedKVs();
  CHECK(SSTable::Build(path, kvs).ok());
  auto table = SSTable::Open(path);

  SSTable::Iterator it(table.get());
  int count = 0;
  std::string first, last;
  while (it.Valid()) {
    if (count == 0) first = it.key().ToString();
    last = it.key().ToString();
    ++count;
    it.Next();
  }
  CHECK_EQ(count, 1000);
  CHECK_EQ(first, std::string("key_0"));
  CHECK_EQ(last, std::string("key_999"));

  std::remove(path.c_str());
}

TEST(SSTable_ChineseKeys) {
  // 中文 key（验证任意字节都能正确存取）
  // 注意：SSTable 假设输入已按「字节序」排序，中文的字典序按 UTF-8 字节比较
  const std::string path = "test_sst5.sst";
  std::remove(path.c_str());
  std::vector<SSTable::KV> kvs;
  for (const char* k : {"橙子", "苹果", "葡萄", "香蕉"}) {  // 按字节序
    kvs.push_back({std::string(k), std::string("水果")});
  }
  CHECK(SSTable::Build(path, kvs).ok());
  auto table = SSTable::Open(path);
  std::string v;
  CHECK(table->Get("香蕉", &v));
  CHECK_EQ(v, std::string("水果"));
  CHECK(table->Get("苹果", &v));
  CHECK_EQ(v, std::string("水果"));
  CHECK(!table->Get("西瓜", &v));
  std::remove(path.c_str());
}
