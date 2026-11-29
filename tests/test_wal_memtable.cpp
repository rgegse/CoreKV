// ============================================================================
// WAL 与 MemTable 单元测试
// ============================================================================

#include <cstdio>
#include <string>

#include "corekv/memtable.h"
#include "corekv/wal.h"
#include "test_framework.h"

using corekv::MemTable;
using corekv::RecordType;
using corekv::Slice;
using corekv::WAL;

// ---------------------------------------------------------------------------
// MemTable 测试
// ---------------------------------------------------------------------------
TEST(MemTable_PutGet) {
  MemTable table;
  table.Put("name", "Alice");
  table.Put("age", "25");

  std::string v;
  CHECK(table.Get("name", &v));
  CHECK_EQ(v, std::string("Alice"));
  CHECK(table.Get("age", &v));
  CHECK_EQ(v, std::string("25"));
  CHECK(!table.Get("notexist", &v));
}

TEST(MemTable_Overwrite) {
  MemTable table;
  table.Put("key", "v1");
  table.Put("key", "v2");  // 覆盖
  std::string v;
  CHECK(table.Get("key", &v));
  CHECK_EQ(v, std::string("v2"));
}

TEST(MemTable_Iterate) {
  MemTable table;
  table.Put("b", "2");
  table.Put("a", "1");
  table.Put("c", "3");

  MemTable::Iterator it(&table);
  CHECK(it.Valid());
  CHECK_EQ(it.key().ToString(), std::string("a"));
  CHECK_EQ(it.value().ToString(), std::string("1"));
  it.Next();
  CHECK_EQ(it.key().ToString(), std::string("b"));
  it.Next();
  CHECK_EQ(it.key().ToString(), std::string("c"));
  it.Next();
  CHECK(!it.Valid());
}

// ---------------------------------------------------------------------------
// WAL 测试
// ---------------------------------------------------------------------------
TEST(WAL_AppendAndReplay) {
  const std::string path = "test_wal.log";
  std::remove(path.c_str());

  {
    WAL wal(path);
    CHECK(wal.Append(RecordType::kPut, "k1", "v1").ok());
    CHECK(wal.Append(RecordType::kPut, "k2", "v2").ok());
    CHECK(wal.Append(RecordType::kDelete, "k3", "").ok());
  }  // 析构关闭文件

  // 重放
  WAL wal(path);
  int count = 0;
  std::string last_key, last_value;
  RecordType last_type = RecordType::kPut;
  auto cb = [&](RecordType t, const Slice& k, const Slice& v) {
    ++count;
    last_type = t;
    last_key = k.ToString();
    last_value = v.ToString();
    return true;
  };
  CHECK(wal.Replay(cb).ok());
  CHECK_EQ(count, 3);
  CHECK_EQ(last_type, RecordType::kDelete);
  CHECK_EQ(last_key, std::string("k3"));

  std::remove(path.c_str());
}

TEST(WAL_EmptyFile) {
  const std::string path = "test_wal_empty.log";
  std::remove(path.c_str());
  { WAL wal(path); }  // 创建空文件

  WAL wal(path);
  int count = 0;
  auto cb = [&](RecordType, const Slice&, const Slice&) {
    ++count;
    return true;
  };
  CHECK(wal.Replay(cb).ok());
  CHECK_EQ(count, 0);

  std::remove(path.c_str());
}
